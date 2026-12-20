/*
 * Turn the Melfas touchscreen (USB 1fd2:6102) into a mouse.
 *
 * Live reports (2026-12-19) match the descriptor: input report 0x10, 34 bytes, up to 5 contacts.
 * One finger moves the pointer. The left button goes down only after the finger stays alone for
 * 80 ms, or moves far enough to be a drag. A quick tap clicks on lift. Fingers in a multi-touch
 * gesture usually land one report apart, so an immediate click would hit the window under the first finger.
 * Two or more fingers lock the pointer until every finger is up.
 *
 * Contact count in the report includes a finger that just lifted (tip switch 0). Use the tip bit.
 * X and Y are logical 0..4095, origin top-left, same as the display.
 *
 * Needs Input Monitoring (to read the panel) and Accessibility (to post mouse events).
 * Writes a short log to touch-mouse-YYYYMMDD-HHMMSS.txt in . or $HOME.
 *
 * Build:
 *   clang -O2 -framework IOKit -framework CoreFoundation -framework ApplicationServices \
 *     -o touch-mouse touch-mouse.c
 * Run on the AIO, then touch with one finger. Ctrl-C to stop.
 *   ./touch-mouse
 */
#include <ApplicationServices/ApplicationServices.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDManager.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint8_t report_buf[64];
static FILE *logfile;
static int mouse_down;
static int active_id = -1;
static CGPoint last_pt;
static int report_count;
static int move_logs;
static int multi_lock;
static int multi_tips;
static int multi_peak;
static int pending;
static int pending_id = -1;
static CGPoint pending_pt;
static CGPoint pending_origin;
static unsigned pending_tx, pending_ty;
static CFRunLoopTimerRef chord_timer;

enum { kChordMs = 80, kDragPx = 8 };

static void logmsg(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    if (logfile) {
        va_start(ap, fmt);
        vfprintf(logfile, fmt, ap);
        va_end(ap);
        fflush(logfile);
    }
    fflush(stdout);
}

static FILE *open_log(const char *prefix, char *path, size_t path_sz) {
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char stamp[32];
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);

    snprintf(path, path_sz, "./%s-%s.txt", prefix, stamp);
    FILE *f = fopen(path, "w");
    if (f) return f;

    const char *home = getenv("HOME");
    if (home && home[0]) {
        snprintf(path, path_sz, "%s/%s-%s.txt", home, prefix, stamp);
        f = fopen(path, "w");
        if (f) return f;
    }
    path[0] = 0;
    return NULL;
}

static void post_mouse(CGEventType type, CGPoint pt) {
    CGEventRef e = CGEventCreateMouseEvent(NULL, type, pt, kCGMouseButtonLeft);
    if (!e) {
        logmsg("CGEventCreateMouseEvent failed\n");
        return;
    }
    CGEventPost(kCGHIDEventTap, e);
    CFRelease(e);
}

static CGPoint map_point(unsigned tx, unsigned ty) {
    CGRect b = CGDisplayBounds(CGMainDisplayID());
    CGPoint p;
    p.x = b.origin.x + (tx / 4095.0) * b.size.width;
    p.y = b.origin.y + (ty / 4095.0) * b.size.height;
    return p;
}

static void release_mouse(void) {
    if (!mouse_down) return;
    post_mouse(kCGEventLeftMouseUp, last_pt);
    logmsg("up    id=%d  %.0f,%.0f\n", active_id, last_pt.x, last_pt.y);
    mouse_down = 0;
    active_id = -1;
}

static void cancel_chord_timer(void) {
    if (!chord_timer) return;
    CFRunLoopTimerInvalidate(chord_timer);
    CFRelease(chord_timer);
    chord_timer = NULL;
}

static void begin_click(int tip_id, CGPoint pt, unsigned tx, unsigned ty) {
    last_pt = pt;
    post_mouse(kCGEventMouseMoved, pt);
    post_mouse(kCGEventLeftMouseDown, pt);
    mouse_down = 1;
    active_id = tip_id;
    move_logs = 0;
    logmsg("down  id=%d  touch %u,%u  screen %.0f,%.0f\n", tip_id, tx, ty, pt.x, pt.y);
}

static void commit_pending(void) {
    if (!pending) return;
    int tip_id = pending_id;
    CGPoint pt = pending_pt;
    unsigned tx = pending_tx, ty = pending_ty;
    pending = 0;
    pending_id = -1;
    cancel_chord_timer();
    begin_click(tip_id, pt, tx, ty);
}

static void on_chord(CFRunLoopTimerRef timer, void *info) {
    (void)timer; (void)info;
    commit_pending();
}

static void arm_chord_timer(void) {
    cancel_chord_timer();
    chord_timer = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent() + kChordMs / 1000.0,
                                       0, 0, 0, on_chord, NULL);
    CFRunLoopAddTimer(CFRunLoopGetCurrent(), chord_timer, kCFRunLoopDefaultMode);
}

static void start_pending(int tip_id, CGPoint pt, unsigned tx, unsigned ty) {
    pending = 1;
    pending_id = tip_id;
    pending_pt = pt;
    pending_origin = pt;
    pending_tx = tx;
    pending_ty = ty;
    last_pt = pt;
    post_mouse(kCGEventMouseMoved, pt);
    logmsg("pending id=%d  screen %.0f,%.0f\n", tip_id, pt.x, pt.y);
    arm_chord_timer();
}

static void cancel_pending(void) {
    if (!pending) return;
    pending = 0;
    pending_id = -1;
    cancel_chord_timer();
}

static void tap_pending(void) {
    if (!pending) return;
    CGPoint pt = pending_pt;
    int tip_id = pending_id;
    cancel_pending();
    post_mouse(kCGEventMouseMoved, pt);
    post_mouse(kCGEventLeftMouseDown, pt);
    post_mouse(kCGEventLeftMouseUp, pt);
    logmsg("tap   id=%d  screen %.0f,%.0f\n", tip_id, pt.x, pt.y);
}

static int moved_far(CGPoint a, CGPoint b) {
    double dx = a.x - b.x, dy = a.y - b.y;
    return dx * dx + dy * dy >= (double)kDragPx * kDragPx;
}

static void on_report(void *ctx, IOReturn result, void *sender, IOHIDReportType type,
                      uint32_t reportID, uint8_t *report, CFIndex length) {
    (void)ctx; (void)sender; (void)type; (void)reportID;
    if (result != kIOReturnSuccess) {
        logmsg("report error 0x%x\n", result);
        return;
    }
    if (length < 34 || report[0] != 0x10) return;
    report_count++;

    int tips = 0;
    int tip_id = -1;
    unsigned tip_x = 0, tip_y = 0;
    for (int c = 0; c < 5; c++) {
        const uint8_t *s = report + 1 + c * 6;
        if ((s[0] & 1) == 0) continue;
        tips++;
        if (tip_id < 0) {
            tip_id = s[1];
            tip_x = s[2] | (s[3] << 8);
            tip_y = s[4] | (s[5] << 8);
        }
    }

    if (multi_lock) {
        if (tips != multi_tips) {
            logmsg("multi-touch tips %d -> %d\n", multi_tips, tips);
            multi_tips = tips;
            if (tips > multi_peak) multi_peak = tips;
        }
        if (tips == 0) {
            multi_lock = 0;
            logmsg("multi-touch ended, peak %d\n", multi_peak);
        }
        return;
    }
    if (tips >= 2) {
        cancel_pending();
        multi_lock = 1;
        multi_tips = tips;
        multi_peak = tips;
        logmsg("multi-touch (%d), pointer locked until all fingers lift\n", tips);
        release_mouse();
        return;
    }
    if (tips == 0) {
        if (pending) tap_pending();
        else release_mouse();
        return;
    }

    CGPoint pt = map_point(tip_x, tip_y);
    if (pending) {
        if (tip_id != pending_id) {
            tap_pending();
            start_pending(tip_id, pt, tip_x, tip_y);
            return;
        }
        pending_pt = pt;
        pending_tx = tip_x;
        pending_ty = tip_y;
        last_pt = pt;
        post_mouse(kCGEventMouseMoved, pt);
        if (moved_far(pt, pending_origin)) commit_pending();
        return;
    }
    if (!mouse_down) {
        start_pending(tip_id, pt, tip_x, tip_y);
        return;
    }
    if (active_id != tip_id) {
        release_mouse();
        start_pending(tip_id, pt, tip_x, tip_y);
        return;
    }
    last_pt = pt;
    post_mouse(kCGEventLeftMouseDragged, pt);
    if (move_logs < 3) {
        logmsg("drag  id=%d  touch %u,%u  screen %.0f,%.0f\n", tip_id, tip_x, tip_y, pt.x, pt.y);
        move_logs++;
    }
}

static void on_match(void *ctx, IOReturn result, void *sender, IOHIDDeviceRef dev) {
    (void)ctx; (void)result; (void)sender;
    logmsg("device matched\n");

    uint8_t cert[257];
    CFIndex cert_len = sizeof(cert);
    IOReturn r = IOHIDDeviceGetReport(dev, kIOHIDReportTypeFeature, 0x44, cert, &cert_len);
    logmsg("get feature 0x44 (certification): 0x%x, %ld bytes\n", r, (long)cert_len);

    uint8_t mode[3] = {0x07, 0x02, 0x00};
    r = IOHIDDeviceSetReport(dev, kIOHIDReportTypeFeature, 0x07, mode, sizeof(mode));
    logmsg("set feature 0x07 (input mode = touchscreen): 0x%x\n", r);

    IOHIDDeviceRegisterInputReportCallback(dev, report_buf, sizeof(report_buf), on_report, NULL);
}

static void on_sigint(int sig) {
    (void)sig;
    CFRunLoopStop(CFRunLoopGetMain());
}

int main(void) {
    char logpath[512];
    logfile = open_log("touch-mouse", logpath, sizeof logpath);
    if (logfile) logmsg("log: %s\n", logpath);
    else logmsg("log: could not write a file in . or $HOME; terminal only\n");

    const void *keys_ax[] = { kAXTrustedCheckOptionPrompt };
    const void *vals_ax[] = { kCFBooleanTrue };
    CFDictionaryRef opts = CFDictionaryCreate(NULL, keys_ax, vals_ax, 1,
                                             &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    Boolean trusted = AXIsProcessTrustedWithOptions(opts);
    CFRelease(opts);
    logmsg("Accessibility trusted: %s\n", trusted ? "yes" : "no");
    if (!trusted) {
        logmsg("allow this program in System Settings > Privacy & Security > Accessibility, then run it again.\n");
    }

    CGRect bounds = CGDisplayBounds(CGMainDisplayID());
    logmsg("display: %.0fx%.0f at %.0f,%.0f\n", bounds.size.width, bounds.size.height,
           bounds.origin.x, bounds.origin.y);

    IOHIDManagerRef mgr = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    int vid = 0x1fd2, pid = 0x6102, page = 0x0d, usage = 0x04;
    CFNumberRef nvid = CFNumberCreate(NULL, kCFNumberIntType, &vid);
    CFNumberRef npid = CFNumberCreate(NULL, kCFNumberIntType, &pid);
    CFNumberRef npage = CFNumberCreate(NULL, kCFNumberIntType, &page);
    CFNumberRef nusage = CFNumberCreate(NULL, kCFNumberIntType, &usage);
    const void *keys[] = { CFSTR(kIOHIDVendorIDKey), CFSTR(kIOHIDProductIDKey),
                           CFSTR(kIOHIDPrimaryUsagePageKey), CFSTR(kIOHIDPrimaryUsageKey) };
    const void *vals[] = { nvid, npid, npage, nusage };
    CFDictionaryRef match = CFDictionaryCreate(NULL, keys, vals, 4,
                                              &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    IOHIDManagerSetDeviceMatching(mgr, match);
    IOHIDManagerRegisterDeviceMatchingCallback(mgr, on_match, NULL);
    IOHIDManagerScheduleWithRunLoop(mgr, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);

    IOReturn r = IOHIDManagerOpen(mgr, kIOHIDOptionsTypeNone);
    logmsg("IOHIDManagerOpen: 0x%x\n", r);
    if (r != kIOReturnSuccess) {
        logmsg("open failed. If this is 0xe00002e2, allow Input Monitoring for this terminal and retry.\n");
        if (logfile) fclose(logfile);
        return 1;
    }

    signal(SIGINT, on_sigint);
    logmsg("one finger moves and clicks. two or more fingers lock the pointer until all lift. Ctrl-C to stop.\n");
    logmsg("a single finger waits 80 ms before the click, unless it moves first.\n");
    CFRunLoopRun();
    release_mouse();
    logmsg("stopped, %d reports\n", report_count);
    if (logfile) {
        logmsg("wrote %s\n", logpath);
        fclose(logfile);
    }
    return 0;
}
