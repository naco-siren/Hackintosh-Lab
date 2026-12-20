/*
 * Touch engine for the Melfas panel (USB 1fd2:6102).
 * One finger is an absolute pointer. Two or more fingers go to MelfasTrackpad,
 * which presents a Magic Trackpad 2 so macOS runs the standard gestures.
 * Logs to ~/Library/Logs/MelfasTouch.log.
 */
#include "TouchEngine.h"
#include "Kext/MelfasTrackpadShared.h"

#include <ApplicationServices/ApplicationServices.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/hid/IOHIDManager.h>
#include <mach/mach.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    kChordMs = 80,
    kDragPx = 8,
    kDoubleClickMs = 400
};

static uint8_t report_buf[64];
static FILE *logfile;
static char status_text[128] = "Starting";
static void (*status_handler)(const char *status);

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

static io_connect_t trackpad_conn;
static int trackpad_ready;
static int trackpad_submit_failed;

static CFAbsoluteTime last_click_time;
static CGPoint last_click_pt;
static int last_click_state;

static IOHIDManagerRef hid_mgr;

static void set_status(const char *text) {
    if (strcmp(status_text, text) == 0) return;
    snprintf(status_text, sizeof status_text, "%s", text);
    if (status_handler) status_handler(status_text);
}

const char *TouchEngineStatus(void) {
    return status_text;
}

void TouchEngineSetStatusHandler(void (*handler)(const char *status)) {
    status_handler = handler;
}

static void logmsg(const char *fmt, ...) {
    if (!logfile) return;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char stamp[32];
    strftime(stamp, sizeof stamp, "%H:%M:%S", &tm);
    fprintf(logfile, "%s ", stamp);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(logfile, fmt, ap);
    va_end(ap);
    fflush(logfile);
}

static void open_logfile(void) {
    const char *home = getenv("HOME");
    if (!home) return;
    char dir[512], path[560];
    snprintf(dir, sizeof dir, "%s/Library/Logs", home);
    /* mkdir is unnecessary if the directory already exists, which it does on macOS. */
    snprintf(path, sizeof path, "%s/MelfasTouch.log", dir);
    logfile = fopen(path, "a");
    logmsg("---- start ----\n");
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
    if (!e) return;
    if (click_state > 0)
        CGEventSetIntegerValueField(e, kCGMouseEventClickState, click_state);
    CGEventPost(kCGHIDEventTap, e);
    CFRelease(e);
}

static void close_trackpad(void) {
    if (!trackpad_conn) return;
    IOServiceClose(trackpad_conn);
    trackpad_conn = 0;
    trackpad_ready = 0;
}

static void open_trackpad(void) {
    if (trackpad_ready) return;
    close_trackpad();
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault,
                                                   IOServiceMatching(MELFAS_TRACKPAD_SERVICE));
    if (!svc) {
        logmsg("MelfasTrackpad missing\n");
        return;
    }
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), 0, &trackpad_conn);
    IOObjectRelease(svc);
    logmsg("trackpad open 0x%x\n", kr);
    trackpad_ready = (kr == KERN_SUCCESS);
    if (!trackpad_ready) trackpad_conn = 0;
}

static int slot_live(const uint8_t *slot) {
    if (slot[0] & 1) return 1;
    unsigned x = slot[2] | (slot[3] << 8);
    unsigned y = slot[4] | (slot[5] << 8);
    return slot[1] || x || y;
}

static void send_trackpad(const uint8_t *report) {
    if (!trackpad_ready) open_trackpad();
    if (!trackpad_ready) return;

    MelfasTrackpadFrame frame;
    memset(&frame, 0, sizeof frame);
    for (int c = 0; c < 5 && frame.count < MELFAS_TRACKPAD_MAX_CONTACTS; c++) {
        const uint8_t *slot = report + 1 + c * 6;
        if (!slot_live(slot)) continue;
        MelfasTrackpadContact *dst = &frame.contacts[frame.count++];
        dst->id = slot[1];
        dst->down = (slot[0] & 1) ? 1 : 0;
        dst->x = (uint16_t)(slot[2] | (slot[3] << 8));
        dst->y = (uint16_t)(slot[4] | (slot[5] << 8));
    }

    kern_return_t kr = IOConnectCallStructMethod(trackpad_conn, MELFAS_TRACKPAD_SUBMIT,
                                                 &frame, sizeof frame, NULL, NULL);
    if (kr != KERN_SUCCESS && !trackpad_submit_failed) {
        trackpad_submit_failed = 1;
        logmsg("trackpad submit 0x%x\n", kr);
    }
}

static void release_mouse(void) {
    if (!mouse_down) return;
    post_mouse(kCGEventLeftMouseUp, last_pt, last_click_state);
    logmsg("up id=%d %.0f,%.0f\n", active_id, last_pt.x, last_pt.y);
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
    logmsg("down id=%d click=%d %.0f,%.0f\n", tip_id, state, pt.x, pt.y);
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
    cancel_chord_timer();
    chord_timer = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent() + kChordMs / 1000.0,
                                       0, 0, 0, on_chord, NULL);
    CFRunLoopAddTimer(CFRunLoopGetMain(), chord_timer, kCFRunLoopCommonModes);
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
    logmsg("tap id=%d click=%d %.0f,%.0f\n", tip_id, state, pt.x, pt.y);
}

static void on_report(void *ctx, IOReturn result, void *sender, IOHIDReportType type,
                      uint32_t reportID, uint8_t *report, CFIndex length) {
    (void)ctx; (void)sender; (void)type; (void)reportID;
    if (result != kIOReturnSuccess || length < 34 || report[0] != 0x10) return;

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
            multi_tips = tips;
            if (tips > multi_peak) multi_peak = tips;
        }
        send_trackpad(report);
        if (tips == 0) {
            multi_lock = 0;
            logmsg("multi-touch ended peak %d\n", multi_peak);
        }
        return;
    }

    if (tips >= 2) {
        cancel_pending();
        release_mouse();
        multi_lock = 1;
        multi_tips = tips;
        multi_peak = tips;
        logmsg("multi-touch %d\n", tips);
        send_trackpad(report);
        return;
    }

    if (tips == 0) {
        if (pending) tap_pending();
        else release_mouse();
        return;
    }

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
    logmsg("panel matched\n");
    open_trackpad();
    set_status(trackpad_ready ? "Panel connected" : "Trackpad driver missing");

    uint8_t cert[257];
    CFIndex cert_len = sizeof(cert);
    IOHIDDeviceGetReport(dev, kIOHIDReportTypeFeature, 0x44, cert, &cert_len);

    uint8_t mode[3] = {0x07, 0x02, 0x00};
    IOHIDDeviceSetReport(dev, kIOHIDReportTypeFeature, 0x07, mode, sizeof(mode));

    IOHIDDeviceRegisterInputReportCallback(dev, report_buf, sizeof(report_buf), on_report, NULL);
}

static void on_remove(void *ctx, IOReturn result, void *sender, IOHIDDeviceRef dev) {
    (void)ctx; (void)result; (void)sender; (void)dev;
    logmsg("panel removed\n");
    set_status("Waiting for panel");
}

void TouchEngineStart(void) {
    open_logfile();

    const void *keys_ax[] = { kAXTrustedCheckOptionPrompt };
    const void *vals_ax[] = { kCFBooleanTrue };
    CFDictionaryRef opts = CFDictionaryCreate(NULL, keys_ax, vals_ax, 1,
                                             &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    Boolean trusted = AXIsProcessTrustedWithOptions(opts);
    CFRelease(opts);
    logmsg("accessibility %s\n", trusted ? "yes" : "no");
    if (!trusted) set_status("Allow Accessibility");

    hid_mgr = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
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
    IOHIDManagerSetDeviceMatching(hid_mgr, match);
    IOHIDManagerRegisterDeviceMatchingCallback(hid_mgr, on_match, NULL);
    IOHIDManagerRegisterDeviceRemovalCallback(hid_mgr, on_remove, NULL);
    IOHIDManagerScheduleWithRunLoop(hid_mgr, CFRunLoopGetMain(), kCFRunLoopCommonModes);

    IOReturn r = IOHIDManagerOpen(hid_mgr, kIOHIDOptionsTypeNone);
    logmsg("IOHIDManagerOpen 0x%x\n", r);
    if (r != kIOReturnSuccess) {
        set_status("Allow Input Monitoring");
        return;
    }
    open_trackpad();
    if (trusted) set_status(trackpad_ready ? "Waiting for panel" : "Trackpad driver missing");
}

void TouchEngineStop(void) {
    cancel_pending();
    release_mouse();
    if (multi_lock && trackpad_ready) {
        MelfasTrackpadFrame empty;
        memset(&empty, 0, sizeof empty);
        IOConnectCallStructMethod(trackpad_conn, MELFAS_TRACKPAD_SUBMIT, &empty, sizeof empty, NULL, NULL);
        multi_lock = 0;
    }
    close_trackpad();
    if (hid_mgr) {
        IOHIDManagerClose(hid_mgr, kIOHIDOptionsTypeNone);
        CFRelease(hid_mgr);
        hid_mgr = NULL;
    }
    logmsg("---- stop ----\n");
    if (logfile) {
        fclose(logfile);
        logfile = NULL;
    }
}
