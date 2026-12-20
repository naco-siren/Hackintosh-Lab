/*
 * Userspace driver for the Melfas touchscreen (USB 1fd2:6102) on the HP AIO 24-f0045z.
 *
 * macOS enumerates the panel and attaches a HID driver, but it does not turn these USB
 * touchscreen reports into pointer events. This program reads report 0x10 and posts mouse
 * and scroll events.
 *
 * Report 0x10, 34 bytes:
 *   [0]      report ID
 *   [1..30]  5 contacts x 6 bytes: tip switch bit 0, contact ID, X u16 LE, Y u16 LE
 *   [31]     contact count, including a finger whose tip switch just went to 0
 *   [32..33] scan time
 * X and Y are logical 0..4095, origin top-left.
 *
 * One finger: the pointer follows immediately. The left button goes down after the finger
 * stays alone for 80 ms, or after it moves 8 px. A shorter touch clicks on lift. A second
 * tap within 400 ms and 8 px is a double-click.
 * Two fingers: the pointer moves to the midpoint, then the content follows the fingers.
 * Three or more fingers: the pointer stays put until every finger lifts.
 *
 * Needs Input Monitoring and Accessibility. Allow this binary, not only the terminal.
 * Writes melfas-touch-YYYYMMDD-HHMMSS.txt in . or $HOME.
 *
 * Build:
 *   clang -O2 -framework IOKit -framework CoreFoundation -framework ApplicationServices \
 *     -o melfas-touch melfas-touch.c
 * Run on the AIO. Ctrl-C to stop.
 *   ./melfas-touch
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

enum {
    kChordMs = 80,
    kDragPx = 8,
    kDoubleClickMs = 400,
    kScrollStartPx = 4,
    kScrollStepPx = 80
};

static uint8_t report_buf[64];
static FILE *logfile;
static int report_count;

static int mouse_down;
static int active_id = -1;
static CGPoint last_pt;

static int pending;
static int pending_id = -1;
static CGPoint pending_pt;
static CGPoint pending_origin;
static CFRunLoopTimerRef chord_timer;

static int multi_lock;
static int multi_tips;
static int multi_peak;

static int scroll_live;
static int scroll_started;
static CGPoint scroll_last;
static CGPoint scroll_origin;

static CFAbsoluteTime last_click_time;
static CGPoint last_click_pt;
static int last_click_state;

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

static CGPoint map_point(unsigned tx, unsigned ty) {
    CGRect b = CGDisplayBounds(CGMainDisplayID());
    CGPoint p;
    p.x = b.origin.x + (tx / 4095.0) * b.size.width;
    p.y = b.origin.y + (ty / 4095.0) * b.size.height;
    return p;
}

static int dist2_ge(CGPoint a, CGPoint b, int px) {
    double dx = a.x - b.x, dy = a.y - b.y;
    return dx * dx + dy * dy >= (double)px * px;
}

static int click_state_for(CGPoint pt) {
    CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
    int state = 1;
    if (last_click_time > 0 &&
        (now - last_click_time) * 1000.0 <= kDoubleClickMs &&
        !dist2_ge(pt, last_click_pt, kDragPx)) {
        state = last_click_state + 1;
        if (state > 2) state = 2;
    }
    last_click_time = now;
    last_click_pt = pt;
    last_click_state = state;
    return state;
}

static void post_mouse(CGEventType type, CGPoint pt, int click_state) {
    CGEventRef e = CGEventCreateMouseEvent(NULL, type, pt, kCGMouseButtonLeft);
    if (!e) {
        logmsg("CGEventCreateMouseEvent failed\n");
        return;
    }
    if (click_state > 0)
        CGEventSetIntegerValueField(e, kCGMouseEventClickState, click_state);
    CGEventPost(kCGHIDEventTap, e);
    CFRelease(e);
}

static void post_scroll(CGPoint at, int wheel_v, int wheel_h) {
    if (wheel_v == 0 && wheel_h == 0) return;
    CGEventRef e = CGEventCreateScrollWheelEvent(NULL, kCGScrollEventUnitPixel, 2, wheel_v, wheel_h);
    if (!e) {
        logmsg("CGEventCreateScrollWheelEvent failed\n");
        return;
    }
    CGEventSetLocation(e, at);
    CGEventPost(kCGHIDEventTap, e);
    CFRelease(e);
}

static void release_mouse(void) {
    if (!mouse_down) return;
    post_mouse(kCGEventLeftMouseUp, last_pt, last_click_state);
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

static void begin_click(int tip_id, CGPoint pt) {
    int state = click_state_for(pt);
    last_pt = pt;
    post_mouse(kCGEventMouseMoved, pt, 0);
    post_mouse(kCGEventLeftMouseDown, pt, state);
    mouse_down = 1;
    active_id = tip_id;
    logmsg("down  id=%d  click=%d  screen %.0f,%.0f\n", tip_id, state, pt.x, pt.y);
}

static void cancel_pending(void) {
    if (!pending) return;
    pending = 0;
    pending_id = -1;
    cancel_chord_timer();
}

static void commit_pending(void) {
    if (!pending) return;
    int tip_id = pending_id;
    CGPoint pt = pending_pt;
    pending = 0;
    pending_id = -1;
    cancel_chord_timer();
    begin_click(tip_id, pt);
}

static void on_chord(CFRunLoopTimerRef timer, void *info) {
    (void)timer; (void)info;
    commit_pending();
}

static void start_pending(int tip_id, CGPoint pt) {
    pending = 1;
    pending_id = tip_id;
    pending_pt = pt;
    pending_origin = pt;
    last_pt = pt;
    post_mouse(kCGEventMouseMoved, pt, 0);
    logmsg("pending id=%d  screen %.0f,%.0f\n", tip_id, pt.x, pt.y);
    cancel_chord_timer();
    chord_timer = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent() + kChordMs / 1000.0,
                                       0, 0, 0, on_chord, NULL);
    CFRunLoopAddTimer(CFRunLoopGetCurrent(), chord_timer, kCFRunLoopDefaultMode);
}

static void tap_pending(void) {
    if (!pending) return;
    CGPoint pt = pending_pt;
    int tip_id = pending_id;
    int state = click_state_for(pt);
    cancel_pending();
    post_mouse(kCGEventMouseMoved, pt, 0);
    post_mouse(kCGEventLeftMouseDown, pt, state);
    post_mouse(kCGEventLeftMouseUp, pt, state);
    logmsg("tap   id=%d  click=%d  screen %.0f,%.0f\n", tip_id, state, pt.x, pt.y);
}

static void stop_scroll(void) {
    if (scroll_live) logmsg("scroll ended\n");
    scroll_live = 0;
    scroll_started = 0;
}

static void update_scroll(CGPoint a, CGPoint b) {
    CGPoint mid = CGPointMake((a.x + b.x) / 2.0, (a.y + b.y) / 2.0);
    if (!scroll_live) {
        scroll_live = 1;
        scroll_started = 0;
        scroll_last = mid;
        scroll_origin = mid;
        post_mouse(kCGEventMouseMoved, mid, 0);
        logmsg("scroll ready  screen %.0f,%.0f\n", mid.x, mid.y);
        return;
    }
    if (!scroll_started) {
        if (!dist2_ge(mid, scroll_origin, kScrollStartPx)) {
            scroll_last = mid;
            return;
        }
        scroll_started = 1;
    }
    int dx = (int)(mid.x - scroll_last.x);
    int dy = (int)(mid.y - scroll_last.y);
    scroll_last = mid;
    if (dx > kScrollStepPx) dx = kScrollStepPx;
    if (dx < -kScrollStepPx) dx = -kScrollStepPx;
    if (dy > kScrollStepPx) dy = kScrollStepPx;
    if (dy < -kScrollStepPx) dy = -kScrollStepPx;
    /* Natural direction: content follows the fingers.
     * CGEvent positive wheel1 scrolls content up; positive wheel2 scrolls content left.
     * Synthetic events ignore the Natural Scrolling preference. */
    post_scroll(mid, -dy, -dx);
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

    CGPoint pts[5];
    int ids[5];
    int tips = 0;
    for (int c = 0; c < 5; c++) {
        const uint8_t *s = report + 1 + c * 6;
        if ((s[0] & 1) == 0) continue;
        unsigned x = s[2] | (s[3] << 8);
        unsigned y = s[4] | (s[5] << 8);
        ids[tips] = s[1];
        pts[tips] = map_point(x, y);
        tips++;
    }

    if (multi_lock) {
        if (tips != multi_tips) {
            logmsg("multi-touch tips %d -> %d\n", multi_tips, tips);
            multi_tips = tips;
            if (tips > multi_peak) multi_peak = tips;
        }
        if (multi_peak <= 2 && tips == 2) update_scroll(pts[0], pts[1]);
        else if (scroll_live) stop_scroll();
        if (tips == 0) {
            stop_scroll();
            multi_lock = 0;
            logmsg("multi-touch ended, peak %d\n", multi_peak);
        }
        return;
    }

    if (tips >= 2) {
        cancel_pending();
        release_mouse();
        multi_lock = 1;
        multi_tips = tips;
        multi_peak = tips;
        logmsg("multi-touch (%d)\n", tips);
        if (tips == 2) update_scroll(pts[0], pts[1]);
        return;
    }

    if (tips == 0) {
        if (pending) tap_pending();
        else release_mouse();
        return;
    }

    /* tips == 1 */
    if (pending) {
        if (ids[0] != pending_id) {
            tap_pending();
            start_pending(ids[0], pts[0]);
            return;
        }
        pending_pt = pts[0];
        last_pt = pts[0];
        post_mouse(kCGEventMouseMoved, pts[0], 0);
        if (dist2_ge(pts[0], pending_origin, kDragPx)) commit_pending();
        return;
    }
    if (!mouse_down) {
        start_pending(ids[0], pts[0]);
        return;
    }
    if (active_id != ids[0]) {
        release_mouse();
        start_pending(ids[0], pts[0]);
        return;
    }
    last_pt = pts[0];
    post_mouse(kCGEventLeftMouseDragged, pts[0], last_click_state);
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
    logfile = open_log("melfas-touch", logpath, sizeof logpath);
    if (logfile) logmsg("log: %s\n", logpath);
    else logmsg("log: could not write a file in . or $HOME; terminal only\n");

    const void *keys_ax[] = { kAXTrustedCheckOptionPrompt };
    const void *vals_ax[] = { kCFBooleanTrue };
    CFDictionaryRef opts = CFDictionaryCreate(NULL, keys_ax, vals_ax, 1,
                                             &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    Boolean trusted = AXIsProcessTrustedWithOptions(opts);
    CFRelease(opts);
    logmsg("Accessibility trusted: %s\n", trusted ? "yes" : "no");
    if (!trusted)
        logmsg("allow melfas-touch in System Settings > Privacy & Security > Accessibility, then run it again.\n");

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
        logmsg("open failed. If this is 0xe00002e2, allow Input Monitoring and retry.\n");
        if (logfile) fclose(logfile);
        return 1;
    }

    signal(SIGINT, on_sigint);
    logmsg("one finger: tap, drag, double-click. two fingers: scroll. three or more: ignored.\n");
    logmsg("Ctrl-C to stop.\n");
    CFRunLoopRun();
    cancel_pending();
    release_mouse();
    stop_scroll();
    logmsg("stopped, %d reports\n", report_count);
    if (logfile) {
        logmsg("wrote %s\n", logpath);
        fclose(logfile);
    }
    return 0;
}
