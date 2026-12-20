/*
 * MelfasTrackpad: read the Melfas panel and publish the pointer and the trackpad.
 *
 * The driver matches the touch IOHIDInterface (USB 1fd2:6102, report 0x10).
 * One finger is an absolute HID pointer. Two or more fingers go to a virtual
 * Magic Trackpad 2 so macOS runs its own gesture engine.
 * The report descriptor, feature reports, and finger packet follow acidanthera/VoodooInput.
 * Product 0x0265 is the USB Magic Trackpad 2, which an iMac treats as an external trackpad.
 * Multi-finger contacts are offset to the gesture centroid and scaled 1 mm on the glass
 * to 1 mm on the Magic Trackpad sensor.
 */
#include "MelfasTrackpadShared.h"

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/hid/IOHIDInterface.h>
#include <IOKit/hid/IOHIDUsageTables.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSNumber.h>
#include <string.h>

#define MT2_MAX_X 8134
#define MT2_MAX_Y 5206
/* Magic Trackpad 2 sensor surface, 0.01 mm. Same values VoodooInput puts in report 0xD9. */
#define MT2_PHYS_X 15600
#define MT2_PHYS_Y 11040
#define PANEL_MAX 4095
/* HP AIO panel. The HID descriptor says physical max 5270 x 2965 with unit exponent -2
 * and unit centimeter, so those numbers are 0.01 cm = 0.1 mm. In the 0.01 mm units used
 * by the Magic Trackpad report, the panel is 52700 x 29650. */
#define PANEL_PHYS_X 52700
#define PANEL_PHYS_Y 29650
/* Built-in panel. The 8 px drag slop from the old userspace driver is measured on this display. */
#define SCREEN_W 1920
#define SCREEN_H 1080
#define CHORD_MS 80
#define DRAG_PX 8
/* 8 mm, in 0.01 mm. Panel logical units are not square: 4095 covers 527.0 mm
 * in X and 296.5 mm in Y. A two-finger tap that stays inside this radius is
 * reported at the landing points, so macOS sees a tap and not a short scroll. */
#define TAP_SLOP_001MM 800
#define PANEL_REPORT_ID 0x10
#define PANEL_REPORT_LEN 34
/* Magic Trackpad 2 USB. TrackpadEmbedded is false, so an iMac shows Trackpad settings.
 * 0x0281 is the MacBookAir10,1 built-in pad and stays hidden on this SMBIOS. */
#define MT2_USB_PRODUCT 0x0265

#define MT2_TOUCH_STATE_BIT_TRANSITION 0x1
#define MT2_TOUCH_STATE_BIT_NEAR (0x1 << 1)
#define MT2_TOUCH_STATE_BIT_CONTACT (0x1 << 2)

enum TouchStates {
    kTouchStateInactive = 0x0,
    kTouchStateStart = MT2_TOUCH_STATE_BIT_NEAR | MT2_TOUCH_STATE_BIT_TRANSITION,
    kTouchStateActive = MT2_TOUCH_STATE_BIT_CONTACT,
    kTouchStateStop = MT2_TOUCH_STATE_BIT_CONTACT | MT2_TOUCH_STATE_BIT_NEAR | MT2_TOUCH_STATE_BIT_TRANSITION
};

enum {
    kMT2FingerTypeUndefined = 0,
    kMT2FingerTypeThumb,
    kMT2FingerTypeIndexFinger,
    kMT2FingerTypeMiddleFinger,
    kMT2FingerTypeRingFinger,
    kMT2FingerTypeLittleFinger
};

struct __attribute__((__packed__)) MAGIC_TRACKPAD_INPUT_REPORT_FINGER {
    SInt16 X: 13;
    SInt16 Y: 13;
    UInt8 Finger: 3;
    UInt8 State: 3;
    UInt8 Touch_Major;
    UInt8 Touch_Minor;
    UInt8 Size;
    UInt8 Pressure;
    UInt8 Identifier: 4;
    UInt8 : 1;
    UInt8 Angle: 3;
};

struct __attribute__((__packed__)) MAGIC_TRACKPAD_INPUT_REPORT {
    UInt8 ReportID;
    UInt8 Button;
    UInt8 Unused[5];
    UInt8 TouchActive;
    UInt8 multitouch_report_id;
    UInt8 timestamp_buffer[3];
    MAGIC_TRACKPAD_INPUT_REPORT_FINGER FINGERS[];
};

static_assert(sizeof(MAGIC_TRACKPAD_INPUT_REPORT) == 12, "MT2 header");
static_assert(sizeof(MAGIC_TRACKPAD_INPUT_REPORT_FINGER) == 9, "MT2 finger");

/* Same descriptor VoodooInput publishes for the Magic Trackpad 2 simulator. */
static const unsigned char report_descriptor[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03,
    0x15, 0x00, 0x25, 0x01, 0x85, 0x02, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05,
    0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x02,
    0x81, 0x06, 0x95, 0x04, 0x75, 0x08, 0x81, 0x01, 0xc0, 0xc0, 0x05, 0x0d, 0x09, 0x05, 0xa1, 0x01,
    0x06, 0x00, 0xff, 0x09, 0x0c, 0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x10, 0x85, 0x3f,
    0x81, 0x22, 0xc0, 0x06, 0x00, 0xff, 0x09, 0x0c, 0xa1, 0x01, 0x06, 0x00, 0xff, 0x09, 0x0c, 0x15,
    0x00, 0x26, 0xff, 0x00, 0x85, 0x44, 0x75, 0x08, 0x96, 0x6b, 0x05, 0x81, 0x00, 0xc0
};

struct SavedContact {
    bool used;
    bool down;
    uint8_t id;
    uint16_t x;
    uint16_t y;
};

class MelfasTrackpadDevice : public IOHIDDevice {
    OSDeclareDefaultStructors(MelfasTrackpadDevice);

public:
    virtual bool handleStart(IOService *provider) override;
    virtual void handleStop(IOService *provider) override;

    virtual IOReturn newReportDescriptor(IOMemoryDescriptor **descriptor) const override;
    virtual IOReturn getReport(IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits options) override;
    virtual IOReturn setReport(IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits options) override;

    virtual OSNumber *newVendorIDNumber() const override;
    virtual OSNumber *newProductIDNumber() const override;
    virtual OSNumber *newVersionNumber() const override;
    virtual OSString *newTransportString() const override;
    virtual OSString *newManufacturerString() const override;
    virtual OSNumber *newPrimaryUsageNumber() const override;
    virtual OSNumber *newPrimaryUsagePageNumber() const override;
    virtual OSString *newProductString() const override;
    virtual OSString *newSerialNumberString() const override;
    virtual OSNumber *newLocationIDNumber() const override;

    IOReturn submitFrame(const MelfasTrackpadFrame *frame);
    void releaseContacts();
    bool tapClickPoint(uint16_t *x, uint16_t *y);

private:
    bool ready;
    uint64_t start_ms;
    IOLock *lock;
    IOBufferMemoryDescriptor *input_report_buffer;
    MAGIC_TRACKPAD_INPUT_REPORT *input_report;
    OSData *pending_get;
    bool touch_active[15];
    SavedContact saved[MELFAS_TRACKPAD_MAX_CONTACTS];
    bool anchored;
    int32_t anchor_x;
    int32_t anchor_y;
    bool tap_hold;
    bool tap_moved;
    int tap_peak;
    SavedContact tap_origin[MELFAS_TRACKPAD_MAX_CONTACTS];

    uint64_t nowMs() const;
    void holdTap(MelfasTrackpadContact *live, int live_count);
    void stamp(uint64_t ms);
    void sendReport(vm_size_t length);
    void emitLift(vm_size_t finger_bytes, uint64_t ms);
    static uint8_t fingerType(int index, int count);
    static int32_t clampi(int32_t value, int32_t lo, int32_t hi);
    void mapToTrackpad(uint16_t x, uint16_t y, int32_t *scaled_x, int32_t *scaled_y) const;
};

/* Absolute pointer. Logical 0..4095 matches the panel, and macOS maps that range onto the display. */
static const unsigned char pointer_descriptor[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,
    0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x26, 0xff, 0x0f,
    0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
    0xc0, 0xc0
};

struct __attribute__((__packed__)) PointerReport {
    UInt8 buttons;
    UInt16 x;
    UInt16 y;
};

class MelfasPointerDevice : public IOHIDDevice {
    OSDeclareDefaultStructors(MelfasPointerDevice);

public:
    virtual bool handleStart(IOService *provider) override;
    virtual void handleStop(IOService *provider) override;
    virtual IOReturn newReportDescriptor(IOMemoryDescriptor **descriptor) const override;
    virtual IOReturn getReport(IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits options) override;

    virtual OSNumber *newVendorIDNumber() const override;
    virtual OSNumber *newProductIDNumber() const override;
    virtual OSString *newTransportString() const override;
    virtual OSString *newManufacturerString() const override;
    virtual OSNumber *newPrimaryUsageNumber() const override;
    virtual OSNumber *newPrimaryUsagePageNumber() const override;
    virtual OSString *newProductString() const override;
    virtual OSString *newSerialNumberString() const override;
    virtual OSNumber *newLocationIDNumber() const override;

    void post(uint16_t x, uint16_t y, bool down);

private:
    bool ready;
    IOBufferMemoryDescriptor *input_report_buffer;
    PointerReport *input_report;
};

class MelfasTrackpad : public IOService {
    OSDeclareDefaultStructors(MelfasTrackpad);

public:
    virtual bool start(IOService *provider) override;
    virtual void stop(IOService *provider) override;

private:
    IOHIDInterface *panel;
    MelfasTrackpadDevice *trackpad;
    MelfasPointerDevice *pointer;
    IOLock *lock;
    thread_call_t chord_call;
    bool opened;

    bool mouse_down;
    int active_id;
    uint16_t last_x;
    uint16_t last_y;
    bool pending;
    int pending_id;
    uint16_t pending_x;
    uint16_t pending_y;
    uint16_t pending_origin_x;
    uint16_t pending_origin_y;
    bool multi_lock;
    bool logged_report;

    void releaseHardware();
    bool configurePanel();
    void handlePanelReport(IOMemoryDescriptor *report, IOHIDReportType type, UInt32 reportID);
    void handleContacts(const uint8_t *report, IOByteCount length);
    void sendTrackpad(const uint8_t *body);
    void postPointer(uint16_t x, uint16_t y, bool down);
    void releaseMouse();
    void cancelPending();
    void commitPending();
    void startPending(int tip_id, uint16_t x, uint16_t y);
    void tapPending();
    void chordExpired();
    static bool draggedPastSlop(uint16_t x, uint16_t y, uint16_t origin_x, uint16_t origin_y);
    static void reportThunk(OSObject *target, AbsoluteTime timestamp, IOMemoryDescriptor *report,
                            IOHIDReportType type, UInt32 reportID, void *refcon);
    static void chordThunk(thread_call_param_t param0, thread_call_param_t param1);
};

OSDefineMetaClassAndStructors(MelfasTrackpadDevice, IOHIDDevice);
OSDefineMetaClassAndStructors(MelfasPointerDevice, IOHIDDevice);
OSDefineMetaClassAndStructors(MelfasTrackpad, IOService);

static uint64_t uptimeMs() {
    AbsoluteTime now;
    uint64_t ns = 0;
    clock_get_uptime(&now);
    absolutetime_to_nanoseconds(now, &ns);
    return ns / 1000000ULL;
}

uint64_t MelfasTrackpadDevice::nowMs() const {
    uint64_t now = uptimeMs();
    return now >= start_ms ? now - start_ms : 0;
}

void MelfasTrackpadDevice::stamp(uint64_t ms) {
    input_report->timestamp_buffer[0] = (UInt8)((ms << 3) | 0x4);
    input_report->timestamp_buffer[1] = (UInt8)((ms >> 5) & 0xFF);
    input_report->timestamp_buffer[2] = (UInt8)((ms >> 13) & 0xFF);
}

void MelfasTrackpadDevice::sendReport(vm_size_t length) {
    input_report_buffer->setLength(length);
    handleReport(input_report_buffer, kIOHIDReportTypeInput);
}

int32_t MelfasTrackpadDevice::clampi(int32_t value, int32_t lo, int32_t hi) {
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

void MelfasTrackpadDevice::holdTap(MelfasTrackpadContact *live, int live_count) {
    int down_n = 0;
    for (int i = 0; i < live_count; i++) {
        if (live[i].down) down_n++;
    }
    if (down_n == 0) {
        tap_hold = false;
        tap_moved = false;
        tap_peak = 0;
        memset(tap_origin, 0, sizeof tap_origin);
        return;
    }
    if (down_n > tap_peak) tap_peak = down_n;
    if (tap_moved) return;

    for (int i = 0; i < live_count; i++) {
        if (!live[i].down) continue;
        bool known = false;
        for (int s = 0; s < MELFAS_TRACKPAD_MAX_CONTACTS; s++) {
            if (tap_origin[s].used && tap_origin[s].id == live[i].id) { known = true; break; }
        }
        if (known) continue;
        for (int s = 0; s < MELFAS_TRACKPAD_MAX_CONTACTS; s++) {
            if (tap_origin[s].used) continue;
            tap_origin[s].used = true;
            tap_origin[s].down = true;
            tap_origin[s].id = live[i].id;
            tap_origin[s].x = live[i].x;
            tap_origin[s].y = live[i].y;
            break;
        }
    }

    if (down_n >= 2) tap_hold = true;
    if (!tap_hold) return;

    for (int i = 0; i < live_count; i++) {
        if (!live[i].down) continue;
        for (int s = 0; s < MELFAS_TRACKPAD_MAX_CONTACTS; s++) {
            if (!tap_origin[s].used || tap_origin[s].id != live[i].id) continue;
            int dx = ((int)live[i].x - (int)tap_origin[s].x) * PANEL_PHYS_X / PANEL_MAX;
            int dy = ((int)live[i].y - (int)tap_origin[s].y) * PANEL_PHYS_Y / PANEL_MAX;
            if (dx * dx + dy * dy > TAP_SLOP_001MM * TAP_SLOP_001MM) {
                tap_hold = false;
                tap_moved = true;
                return;
            }
            break;
        }
    }

    for (int i = 0; i < live_count; i++) {
        if (!live[i].down) continue;
        for (int s = 0; s < MELFAS_TRACKPAD_MAX_CONTACTS; s++) {
            if (!tap_origin[s].used || tap_origin[s].id != live[i].id) continue;
            live[i].x = tap_origin[s].x;
            live[i].y = tap_origin[s].y;
            break;
        }
    }
}

bool MelfasTrackpadDevice::tapClickPoint(uint16_t *x, uint16_t *y) {
    if (!tap_hold || tap_moved || tap_peak < 2 || tap_peak > 3 || !x || !y) return false;
    int32_t sum_x = 0, sum_y = 0, n = 0;
    for (int s = 0; s < MELFAS_TRACKPAD_MAX_CONTACTS; s++) {
        if (!tap_origin[s].used) continue;
        sum_x += tap_origin[s].x;
        sum_y += tap_origin[s].y;
        n++;
    }
    if (n < 2) return false;
    *x = (uint16_t)(sum_x / n);
    *y = (uint16_t)(sum_y / n);
    return true;
}

void MelfasTrackpadDevice::mapToTrackpad(uint16_t x, uint16_t y, int32_t *scaled_x, int32_t *scaled_y) const {
    /* Offset from the gesture centroid, then 1 mm on the glass -> 1 mm on the Magic Trackpad.
     * The start centroid sits at the centre of the virtual pad, so the gesture does not depend
     * on where the hand landed on the 24-inch screen. */
    int32_t dx = (int32_t)x - anchor_x;
    int32_t dy = (int32_t)y - anchor_y;
    int32_t sx = MT2_MAX_X / 2 + (int32_t)((int64_t)dx * PANEL_PHYS_X * MT2_MAX_X / ((int64_t)PANEL_MAX * MT2_PHYS_X));
    int32_t sy = MT2_MAX_Y / 2 + (int32_t)((int64_t)dy * PANEL_PHYS_Y * MT2_MAX_Y / ((int64_t)PANEL_MAX * MT2_PHYS_Y));
    *scaled_x = clampi(sx, 0, MT2_MAX_X);
    *scaled_y = clampi(sy, 0, MT2_MAX_Y);
}

uint8_t MelfasTrackpadDevice::fingerType(int index, int count) {
    /* Left to right. Four or five contacts label the leftmost as the thumb,
     * which is the hand shape Show Desktop and Launchpad expect. */
    if (count >= 4) {
        static const uint8_t five[] = {
            kMT2FingerTypeThumb, kMT2FingerTypeIndexFinger, kMT2FingerTypeMiddleFinger,
            kMT2FingerTypeRingFinger, kMT2FingerTypeLittleFinger
        };
        if (index < 0) index = 0;
        if (index > 4) index = 4;
        return five[index];
    }
    static const uint8_t few[] = {
        kMT2FingerTypeIndexFinger, kMT2FingerTypeMiddleFinger, kMT2FingerTypeRingFinger
    };
    if (index < 0) index = 0;
    if (index > 2) index = 2;
    return few[index];
}

bool MelfasTrackpadDevice::handleStart(IOService *provider) {
    if (!IOHIDDevice::handleStart(provider)) return false;
    ready = false;
    pending_get = nullptr;
    input_report_buffer = nullptr;
    input_report = nullptr;
    lock = nullptr;
    memset(touch_active, 0, sizeof touch_active);
    memset(saved, 0, sizeof saved);
    anchored = false;
    anchor_x = 0;
    anchor_y = 0;
    tap_hold = false;
    tap_moved = false;
    tap_peak = 0;
    memset(tap_origin, 0, sizeof tap_origin);

    lock = IOLockAlloc();
    if (!lock) return false;

    input_report_buffer = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task, 0,
        sizeof(MAGIC_TRACKPAD_INPUT_REPORT) +
            sizeof(MAGIC_TRACKPAD_INPUT_REPORT_FINGER) * MELFAS_TRACKPAD_MAX_CONTACTS);
    if (!input_report_buffer) {
        IOLockFree(lock);
        lock = nullptr;
        return false;
    }
    input_report = (MAGIC_TRACKPAD_INPUT_REPORT *)input_report_buffer->getBytesNoCopy();
    start_ms = uptimeMs();
    ready = true;
    IOLog("MelfasTrackpad: Magic Trackpad 2 attached\n");
    return true;
}

void MelfasTrackpadDevice::handleStop(IOService *provider) {
    ready = false;
    if (pending_get) {
        pending_get->release();
        pending_get = nullptr;
    }
    if (input_report_buffer) {
        input_report_buffer->release();
        input_report_buffer = nullptr;
        input_report = nullptr;
    }
    if (lock) {
        IOLockFree(lock);
        lock = nullptr;
    }
    IOHIDDevice::handleStop(provider);
}

void MelfasTrackpadDevice::emitLift(vm_size_t finger_bytes, uint64_t ms) {
    vm_size_t total = sizeof(MAGIC_TRACKPAD_INPUT_REPORT) + finger_bytes;
    if (finger_bytes >= sizeof(MAGIC_TRACKPAD_INPUT_REPORT_FINGER)) {
        input_report->FINGERS[0].Size = 0;
        input_report->FINGERS[0].Pressure = 0;
        input_report->FINGERS[0].Touch_Major = 0;
        input_report->FINGERS[0].Touch_Minor = 0;
    }
    ms += 10;
    stamp(ms);
    sendReport(total);

    if (finger_bytes >= sizeof(MAGIC_TRACKPAD_INPUT_REPORT_FINGER)) {
        input_report->FINGERS[0].Finger = kMT2FingerTypeUndefined;
        input_report->FINGERS[0].State = kTouchStateInactive;
    }
    sendReport(total);

    ms += 10;
    stamp(ms);
    input_report->TouchActive = 0x2;
    sendReport(sizeof(MAGIC_TRACKPAD_INPUT_REPORT));
    memset(touch_active, 0, sizeof touch_active);
}

IOReturn MelfasTrackpadDevice::submitFrame(const MelfasTrackpadFrame *frame) {
    if (!ready || !frame || frame->count > MELFAS_TRACKPAD_MAX_CONTACTS)
        return kIOReturnBadArgument;

    IOLockLock(lock);

    MelfasTrackpadContact live[MELFAS_TRACKPAD_MAX_CONTACTS];
    int live_count = 0;
    for (int i = 0; i < frame->count; i++) {
        live[live_count++] = frame->contacts[i];
    }

    /* A contact that vanished without a tip-up report still has to lift. */
    for (int s = 0; s < MELFAS_TRACKPAD_MAX_CONTACTS; s++) {
        if (!saved[s].used || !saved[s].down) continue;
        bool present = false;
        for (int i = 0; i < live_count; i++) {
            if (live[i].id == saved[s].id) { present = true; break; }
        }
        if (!present && live_count < MELFAS_TRACKPAD_MAX_CONTACTS) {
            live[live_count].id = saved[s].id;
            live[live_count].down = 0;
            live[live_count].x = saved[s].x;
            live[live_count].y = saved[s].y;
            live_count++;
        }
    }

    holdTap(live, live_count);

    if (!anchored) {
        int32_t sum_x = 0, sum_y = 0, down_n = 0;
        for (int i = 0; i < live_count; i++) {
            if (!live[i].down) continue;
            sum_x += live[i].x;
            sum_y += live[i].y;
            down_n++;
        }
        if (down_n > 0) {
            anchor_x = sum_x / down_n;
            anchor_y = sum_y / down_n;
            anchored = true;
        }
    }

    /* Left to right, so finger labels follow the hand. */
    for (int i = 0; i < live_count; i++) {
        for (int j = i + 1; j < live_count; j++) {
            if (live[j].x < live[i].x) {
                MelfasTrackpadContact tmp = live[i];
                live[i] = live[j];
                live[j] = tmp;
            }
        }
    }

    memset(input_report, 0, sizeof(MAGIC_TRACKPAD_INPUT_REPORT) +
           sizeof(MAGIC_TRACKPAD_INPUT_REPORT_FINGER) * MELFAS_TRACKPAD_MAX_CONTACTS);
    input_report->ReportID = 0x02;
    input_report->multitouch_report_id = 0x31;
    uint64_t ms = nowMs();
    stamp(ms);

    bool any_down = false;
    for (int i = 0; i < live_count; i++) {
        uint16_t touch_id = live[i].id % 15;
        MAGIC_TRACKPAD_INPUT_REPORT_FINGER &finger = input_report->FINGERS[i];

        int32_t scaled_x = MT2_MAX_X / 2;
        int32_t scaled_y = MT2_MAX_Y / 2;
        if (anchored)
            mapToTrackpad(live[i].x, live[i].y, &scaled_x, &scaled_y);
        /* Panel Y grows downward. After the MT2 centering, invert so a swipe
         * toward the top of the screen is a swipe toward the top of the trackpad. */
        finger.X = (SInt16)(scaled_x - (MT2_MAX_X / 2));
        finger.Y = (SInt16)((scaled_y - (MT2_MAX_Y / 2)) * -1);
        finger.Finger = fingerType(i, live_count);
        finger.Angle = 0x4;
        finger.Identifier = (UInt8)(touch_id + 1);

        if (live[i].down) {
            finger.State = touch_active[touch_id] ? kTouchStateActive : kTouchStateStart;
            touch_active[touch_id] = true;
            finger.Pressure = 5;
            finger.Size = 10;
            finger.Touch_Major = 20;
            finger.Touch_Minor = 20;
            any_down = true;
        } else {
            finger.State = kTouchStateStop;
            touch_active[touch_id] = false;
        }
    }

    input_report->TouchActive = any_down ? 0x3 : 0x2;
    vm_size_t finger_bytes = sizeof(MAGIC_TRACKPAD_INPUT_REPORT_FINGER) * (vm_size_t)live_count;
    if (live_count > 0)
        sendReport(sizeof(MAGIC_TRACKPAD_INPUT_REPORT) + finger_bytes);

    if (!any_down && live_count > 0)
        emitLift(finger_bytes, ms);
    else if (!any_down && live_count == 0) {
        /* Nothing to lift. Still clear the active flags. */
        memset(touch_active, 0, sizeof touch_active);
    }
    if (!any_down)
        anchored = false;

    memset(saved, 0, sizeof saved);
    int slot = 0;
    for (int i = 0; i < live_count && slot < MELFAS_TRACKPAD_MAX_CONTACTS; i++) {
        if (!live[i].down) continue;
        saved[slot].used = true;
        saved[slot].down = true;
        saved[slot].id = live[i].id;
        saved[slot].x = live[i].x;
        saved[slot].y = live[i].y;
        slot++;
    }

    IOLockUnlock(lock);
    return kIOReturnSuccess;
}

void MelfasTrackpadDevice::releaseContacts() {
    if (!ready) return;
    MelfasTrackpadFrame empty;
    memset(&empty, 0, sizeof empty);
    submitFrame(&empty);
}

IOReturn MelfasTrackpadDevice::newReportDescriptor(IOMemoryDescriptor **descriptor) const {
    IOBufferMemoryDescriptor *buffer =
        IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, 0, sizeof report_descriptor);
    if (!buffer) return kIOReturnNoResources;
    buffer->writeBytes(0, report_descriptor, sizeof report_descriptor);
    *descriptor = buffer;
    return kIOReturnSuccess;
}

static void appendSurface(OSData *data, bool with_id_prefix) {
    uint8_t w0 = MT2_PHYS_X & 0xff, w1 = (MT2_PHYS_X >> 8) & 0xff;
    uint8_t h0 = MT2_PHYS_Y & 0xff, h1 = (MT2_PHYS_Y >> 8) & 0xff;
    if (with_id_prefix) {
        unsigned char prefix[] = {0x1, 0xD9, 0x00, 0x11, 0x00};
        data->appendBytes(prefix, sizeof prefix);
    }
    unsigned char buffer[] = {
        0xD9, w0, w1, 0x00, 0x00, h0, h1, 0x00, 0x00,
        0x44, 0xE3, 0x52, 0xFF, 0xBD, 0x1E, 0xE4, 0x26
    };
    data->appendBytes(buffer, sizeof buffer);
}

IOReturn MelfasTrackpadDevice::setReport(IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits options) {
    (void)reportType;
    UInt32 report_id = options & 0xFF;
    if (report_id != 0x1 || !report) return kIOReturnSuccess;

    IOByteCount length = report->getLength();
    if (length < 2) return kIOReturnSuccess;
    uint8_t raw[16];
    if (length > sizeof raw) length = sizeof raw;
    report->prepare();
    report->readBytes(0, raw, length);
    report->complete();

    if (pending_get) {
        pending_get->release();
        pending_get = nullptr;
    }
    pending_get = OSData::withCapacity(1);
    if (!pending_get) return kIOReturnNoResources;

    uint8_t value = raw[1];
    if (value == 0xDB) {
        unsigned char buffer[] = {0x1, 0xDB, 0x00, 0x49, 0x00};
        pending_get->appendBytes(buffer, sizeof buffer);
    } else if (value == 0xD1) {
        unsigned char buffer[] = {0x1, 0xD1, 0x00, 0x01, 0x00};
        pending_get->appendBytes(buffer, sizeof buffer);
    } else if (value == 0xD3) {
        unsigned char buffer[] = {0x1, 0xD3, 0x00, 0x0C, 0x00};
        pending_get->appendBytes(buffer, sizeof buffer);
    } else if (value == 0xD0) {
        unsigned char buffer[] = {0x1, 0xD0, 0x00, 0x0F, 0x00};
        pending_get->appendBytes(buffer, sizeof buffer);
    } else if (value == 0xA1) {
        unsigned char buffer[] = {0x1, 0xA1, 0x00, 0x06, 0x00};
        pending_get->appendBytes(buffer, sizeof buffer);
    } else if (value == 0xD9) {
        appendSurface(pending_get, true);
    } else if (value == 0x7F) {
        unsigned char buffer[] = {0x1, 0x7F, 0x00, 0x04, 0x00};
        pending_get->appendBytes(buffer, sizeof buffer);
    } else if (value == 0xC8) {
        unsigned char buffer[] = {0x1, 0xC8, 0x00, 0x01, 0x00};
        pending_get->appendBytes(buffer, sizeof buffer);
    }
    return kIOReturnSuccess;
}

IOReturn MelfasTrackpadDevice::getReport(IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits options) {
    (void)reportType;
    if (!report) return kIOReturnBadArgument;
    UInt32 report_id = options & 0xFF;
    OSData *buffer = OSData::withCapacity(1);
    bool owned = true;
    if (!buffer) return kIOReturnNoResources;
    if (report_id == 0x1 && !pending_get) {
        buffer->release();
        return kIOReturnNoResources;
    }

    if (report_id == 0x0) {
        unsigned char bytes[] = {0x0, 0x01};
        buffer->appendBytes(bytes, sizeof bytes);
    } else if (report_id == 0x1) {
        buffer->release();
        buffer = pending_get;
        owned = false;
    } else if (report_id == 0xD1) {
        unsigned char bytes[] = {0xD1, 0x81};
        buffer->appendBytes(bytes, sizeof bytes);
    } else if (report_id == 0xD3) {
        unsigned char bytes[] = {0xD3, 0x01, 0x16, 0x1E, 0x03, 0x95, 0x00, 0x14, 0x1E, 0x62, 0x05, 0x00, 0x00};
        buffer->appendBytes(bytes, sizeof bytes);
    } else if (report_id == 0xD0) {
        unsigned char bytes[] = {0xD0, 0x02, 0x01, 0x00, 0x14, 0x01, 0x00, 0x1E, 0x00, 0x02, 0x14, 0x02, 0x01, 0x0E, 0x02, 0x00};
        buffer->appendBytes(bytes, sizeof bytes);
    } else if (report_id == 0xA1) {
        unsigned char bytes[] = {0xA1, 0x00, 0x00, 0x05, 0x00, 0xFC, 0x01};
        buffer->appendBytes(bytes, sizeof bytes);
    } else if (report_id == 0xD9) {
        appendSurface(buffer, false);
    } else if (report_id == 0x7F) {
        unsigned char bytes[] = {0x7F, 0x00, 0x00, 0x00, 0x00};
        buffer->appendBytes(bytes, sizeof bytes);
    } else if (report_id == 0xC8) {
        unsigned char bytes[] = {0xC8, 0x08};
        buffer->appendBytes(bytes, sizeof bytes);
    } else if (report_id == 0x2) {
        unsigned char bytes[] = {0x02, 0x01};
        buffer->appendBytes(bytes, sizeof bytes);
    } else if (report_id == 0xDB) {
        uint8_t w0 = MT2_PHYS_X & 0xff, w1 = (MT2_PHYS_X >> 8) & 0xff;
        uint8_t h0 = MT2_PHYS_Y & 0xff, h1 = (MT2_PHYS_Y >> 8) & 0xff;
        unsigned char bytes[] = {
            0xDB, 0x01, 0x02, 0x00,
            0xD1, 0x81,
            0x0D, 0x00,
            0xD3, 0x01, 0x16, 0x1E, 0x03, 0x95, 0x00, 0x14, 0x1E, 0x62, 0x05, 0x00, 0x00,
            0x10, 0x00,
            0xD0, 0x02, 0x01, 0x00, 0x14, 0x01, 0x00, 0x1E, 0x00, 0x02, 0x14, 0x02, 0x01, 0x0E, 0x02, 0x00,
            0x07, 0x00,
            0xA1, 0x00, 0x00, 0x05, 0x00, 0xFC, 0x01,
            0x11, 0x00,
            0xD9, w0, w1, 0x00, 0x00, h0, h1, 0x00, 0x00, 0x44, 0xE3, 0x52, 0xFF, 0xBD, 0x1E, 0xE4, 0x26,
            0x7F, 0x00, 0x00, 0x00, 0x00
        };
        buffer->appendBytes(bytes, sizeof bytes);
    }

    IOByteCount want = buffer->getLength();
    IOByteCount have = report->getLength();
    if (want > have) want = have;
    if (want) report->writeBytes(0, buffer->getBytesNoCopy(), want);
    if (owned) buffer->release();
    return kIOReturnSuccess;
}

OSString *MelfasTrackpadDevice::newManufacturerString() const {
    return OSString::withCString("Apple Inc.");
}
OSNumber *MelfasTrackpadDevice::newPrimaryUsageNumber() const {
    return OSNumber::withNumber(kHIDUsage_GD_Mouse, 32);
}
OSNumber *MelfasTrackpadDevice::newPrimaryUsagePageNumber() const {
    return OSNumber::withNumber(kHIDPage_GenericDesktop, 32);
}
OSNumber *MelfasTrackpadDevice::newProductIDNumber() const {
    return OSNumber::withNumber(MT2_USB_PRODUCT, 32);
}
OSString *MelfasTrackpadDevice::newProductString() const {
    return OSString::withCString("Magic Trackpad 2");
}
OSString *MelfasTrackpadDevice::newSerialNumberString() const {
    return OSString::withCString("Melfas Magic Trackpad 2");
}
OSString *MelfasTrackpadDevice::newTransportString() const {
    return OSString::withCString("USB");
}
OSNumber *MelfasTrackpadDevice::newVendorIDNumber() const {
    return OSNumber::withNumber(0x05AC, 16);
}
OSNumber *MelfasTrackpadDevice::newLocationIDNumber() const {
    return OSNumber::withNumber(0x14400000, 32);
}
OSNumber *MelfasTrackpadDevice::newVersionNumber() const {
    return OSNumber::withNumber(0x804, 32);
}

bool MelfasPointerDevice::handleStart(IOService *provider) {
    if (!IOHIDDevice::handleStart(provider)) return false;
    ready = false;
    input_report_buffer = nullptr;
    input_report = nullptr;
    input_report_buffer = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task, 0, sizeof(PointerReport));
    if (!input_report_buffer) return false;
    input_report = (PointerReport *)input_report_buffer->getBytesNoCopy();
    memset(input_report, 0, sizeof(PointerReport));
    ready = true;
    IOLog("MelfasTrackpad: absolute pointer attached\n");
    return true;
}

void MelfasPointerDevice::handleStop(IOService *provider) {
    ready = false;
    if (input_report_buffer) {
        input_report_buffer->release();
        input_report_buffer = nullptr;
        input_report = nullptr;
    }
    IOHIDDevice::handleStop(provider);
}

IOReturn MelfasPointerDevice::newReportDescriptor(IOMemoryDescriptor **descriptor) const {
    IOBufferMemoryDescriptor *buffer =
        IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, 0, sizeof pointer_descriptor);
    if (!buffer) return kIOReturnNoResources;
    buffer->writeBytes(0, pointer_descriptor, sizeof pointer_descriptor);
    *descriptor = buffer;
    return kIOReturnSuccess;
}

IOReturn MelfasPointerDevice::getReport(IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits options) {
    (void)reportType;
    (void)options;
    if (!report || !ready || !input_report) return kIOReturnNotReady;
    IOByteCount want = sizeof(PointerReport);
    IOByteCount have = report->getLength();
    if (want > have) want = have;
    if (want) report->writeBytes(0, input_report, want);
    return kIOReturnSuccess;
}

void MelfasPointerDevice::post(uint16_t x, uint16_t y, bool down) {
    if (!ready || !input_report || !input_report_buffer) return;
    input_report->buttons = down ? 1 : 0;
    input_report->x = x;
    input_report->y = y;
    input_report_buffer->setLength(sizeof(PointerReport));
    handleReport(input_report_buffer, kIOHIDReportTypeInput);
}

OSNumber *MelfasPointerDevice::newVendorIDNumber() const {
    return OSNumber::withNumber(0x1FD2, 32);
}
OSNumber *MelfasPointerDevice::newProductIDNumber() const {
    return OSNumber::withNumber(0x0001, 32);
}
OSString *MelfasPointerDevice::newTransportString() const {
    return OSString::withCString("USB");
}
OSString *MelfasPointerDevice::newManufacturerString() const {
    return OSString::withCString("Melfas");
}
OSNumber *MelfasPointerDevice::newPrimaryUsageNumber() const {
    return OSNumber::withNumber(kHIDUsage_GD_Mouse, 32);
}
OSNumber *MelfasPointerDevice::newPrimaryUsagePageNumber() const {
    return OSNumber::withNumber(kHIDPage_GenericDesktop, 32);
}
OSString *MelfasPointerDevice::newProductString() const {
    return OSString::withCString("Melfas Touch Pointer");
}
OSString *MelfasPointerDevice::newSerialNumberString() const {
    return OSString::withCString("Melfas Touch Pointer");
}
OSNumber *MelfasPointerDevice::newLocationIDNumber() const {
    return OSNumber::withNumber(0x14400001, 32);
}

static bool attachHID(IOService *owner, IOHIDDevice *device) {
    if (!device || !device->init()) return false;
    if (!device->attach(owner) || !device->start(owner)) {
        device->detach(owner);
        device->release();
        return false;
    }
    return true;
}

static void detachHID(IOService *owner, IOHIDDevice *device) {
    if (!device) return;
    device->stop(owner);
    device->detach(owner);
    device->release();
}

void MelfasTrackpad::releaseHardware() {
    if (chord_call) {
        thread_call_cancel_wait(chord_call);
        thread_call_free(chord_call);
        chord_call = nullptr;
    }
    if (opened && panel) {
        panel->close(this);
        opened = false;
    }
    if (trackpad) {
        trackpad->releaseContacts();
        detachHID(this, trackpad);
        trackpad = nullptr;
    }
    if (pointer) {
        detachHID(this, pointer);
        pointer = nullptr;
    }
    if (lock) {
        IOLockFree(lock);
        lock = nullptr;
    }
    panel = nullptr;
}

bool MelfasTrackpad::configurePanel() {
    uint8_t cert[257];
    memset(cert, 0, sizeof cert);
    cert[0] = 0x44;
    IOBufferMemoryDescriptor *in = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task, kIODirectionIn, sizeof cert);
    if (in) {
        in->writeBytes(0, cert, sizeof cert);
        IOReturn gr = panel->getReport(in, kIOHIDReportTypeFeature, 0x44);
        IOLog("MelfasTrackpad: feature 0x44 get 0x%x\n", gr);
        in->release();
    }

    uint8_t mode[3] = {0x07, 0x02, 0x00};
    IOBufferMemoryDescriptor *out = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task, kIODirectionOut, sizeof mode);
    if (!out) return false;
    out->writeBytes(0, mode, sizeof mode);
    IOReturn sr = panel->setReport(out, kIOHIDReportTypeFeature, 0x07);
    out->release();
    IOLog("MelfasTrackpad: feature 0x07 set 0x%x\n", sr);
    return sr == kIOReturnSuccess;
}

bool MelfasTrackpad::start(IOService *provider) {
    panel = nullptr;
    trackpad = nullptr;
    pointer = nullptr;
    lock = nullptr;
    chord_call = nullptr;
    opened = false;
    mouse_down = false;
    active_id = -1;
    last_x = last_y = 0;
    pending = false;
    pending_id = -1;
    pending_x = pending_y = 0;
    pending_origin_x = pending_origin_y = 0;
    multi_lock = false;
    logged_report = false;

    if (!IOService::start(provider)) return false;

    panel = OSDynamicCast(IOHIDInterface, provider);
    if (!panel) {
        IOService::stop(provider);
        return false;
    }

    IOByteCount max_in = panel->getMaxReportSize(kIOHIDReportTypeInput);
    OSNumber *page = OSDynamicCast(OSNumber, provider->getProperty("PrimaryUsagePage"));
    OSNumber *usage = OSDynamicCast(OSNumber, provider->getProperty("PrimaryUsage"));
    IOLog("MelfasTrackpad: interface max input %u usage %u:%u\n",
          (unsigned)max_in,
          page ? page->unsigned32BitValue() : 0,
          usage ? usage->unsigned32BitValue() : 0);
    /* Interface 1 is vendor-defined, 64-byte reports. The touch interface is 34 bytes. */
    if (max_in != PANEL_REPORT_LEN && max_in != PANEL_REPORT_LEN - 1) {
        IOService::stop(provider);
        panel = nullptr;
        return false;
    }
    if (page && page->unsigned32BitValue() != 0x0d) {
        IOService::stop(provider);
        panel = nullptr;
        return false;
    }

    lock = IOLockAlloc();
    if (!lock) {
        IOService::stop(provider);
        panel = nullptr;
        return false;
    }

    trackpad = OSTypeAlloc(MelfasTrackpadDevice);
    pointer = OSTypeAlloc(MelfasPointerDevice);
    if (!attachHID(this, trackpad)) {
        IOLog("MelfasTrackpad: Magic Trackpad 2 start failed\n");
        trackpad = nullptr;
        releaseHardware();
        IOService::stop(provider);
        return false;
    }
    if (!attachHID(this, pointer)) {
        IOLog("MelfasTrackpad: pointer start failed\n");
        pointer = nullptr;
        releaseHardware();
        IOService::stop(provider);
        return false;
    }

    chord_call = thread_call_allocate(&MelfasTrackpad::chordThunk, this);
    if (!chord_call) {
        releaseHardware();
        IOService::stop(provider);
        return false;
    }

    if (!panel->open(this, 0, &MelfasTrackpad::reportThunk, nullptr)) {
        IOLog("MelfasTrackpad: panel open failed\n");
        releaseHardware();
        IOService::stop(provider);
        return false;
    }
    opened = true;
    configurePanel();

    setName(MELFAS_TRACKPAD_SERVICE);
    registerService();
    IOLog("MelfasTrackpad: ready\n");
    return true;
}

void MelfasTrackpad::stop(IOService *provider) {
    if (lock) IOLockLock(lock);
    cancelPending();
    releaseMouse();
    if (multi_lock && trackpad) trackpad->releaseContacts();
    multi_lock = false;
    if (lock) IOLockUnlock(lock);
    releaseHardware();
    IOService::stop(provider);
}

void MelfasTrackpad::reportThunk(OSObject *target, AbsoluteTime timestamp, IOMemoryDescriptor *report,
                                 IOHIDReportType type, UInt32 reportID, void *refcon) {
    (void)timestamp;
    (void)refcon;
    MelfasTrackpad *self = OSDynamicCast(MelfasTrackpad, target);
    if (self) self->handlePanelReport(report, type, reportID);
}

void MelfasTrackpad::chordThunk(thread_call_param_t param0, thread_call_param_t param1) {
    (void)param1;
    MelfasTrackpad *self = (MelfasTrackpad *)param0;
    if (self) self->chordExpired();
}

void MelfasTrackpad::handlePanelReport(IOMemoryDescriptor *report, IOHIDReportType type, UInt32 reportID) {
    if (!report || type != kIOHIDReportTypeInput) return;
    uint8_t bytes[64];
    IOByteCount length = report->getLength();
    if (length > sizeof bytes) length = sizeof bytes;
    if (length < PANEL_REPORT_LEN - 1) return;
    report->prepare();
    report->readBytes(0, bytes, length);
    report->complete();

    const uint8_t *body = nullptr;
    IOByteCount body_len = 0;
    if (length >= PANEL_REPORT_LEN && bytes[0] == PANEL_REPORT_ID) {
        body = bytes;
        body_len = length;
    } else if (reportID == PANEL_REPORT_ID && length >= PANEL_REPORT_LEN - 1) {
        /* Some stacks strip the report ID and pass it separately. */
        uint8_t rebuilt[PANEL_REPORT_LEN];
        rebuilt[0] = PANEL_REPORT_ID;
        memcpy(rebuilt + 1, bytes, PANEL_REPORT_LEN - 1);
        if (!logged_report) {
            logged_report = true;
            IOLog("MelfasTrackpad: panel report id 0x%x length %u, ID was separate\n",
                  reportID, (unsigned)length);
        }
        handleContacts(rebuilt, PANEL_REPORT_LEN);
        return;
    } else {
        return;
    }

    if (!logged_report) {
        logged_report = true;
        IOLog("MelfasTrackpad: panel report id 0x%x length %u\n", bytes[0], (unsigned)body_len);
    }
    handleContacts(body, body_len);
}

void MelfasTrackpad::sendTrackpad(const uint8_t *report) {
    if (!trackpad) return;
    MelfasTrackpadFrame frame;
    memset(&frame, 0, sizeof frame);
    for (int c = 0; c < 5 && frame.count < MELFAS_TRACKPAD_MAX_CONTACTS; c++) {
        const uint8_t *slot = report + 1 + c * 6;
        uint16_t x = (uint16_t)(slot[2] | (slot[3] << 8));
        uint16_t y = (uint16_t)(slot[4] | (slot[5] << 8));
        bool live = (slot[0] & 1) || slot[1] || x || y;
        if (!live) continue;
        MelfasTrackpadContact *dst = &frame.contacts[frame.count++];
        dst->id = slot[1];
        dst->down = (slot[0] & 1) ? 1 : 0;
        dst->x = x;
        dst->y = y;
    }
    trackpad->submitFrame(&frame);
}

void MelfasTrackpad::postPointer(uint16_t x, uint16_t y, bool down) {
    if (pointer) pointer->post(x, y, down);
}

void MelfasTrackpad::releaseMouse() {
    if (!mouse_down) return;
    postPointer(last_x, last_y, false);
    mouse_down = false;
    active_id = -1;
}

void MelfasTrackpad::cancelPending() {
    if (!pending) return;
    pending = false;
    pending_id = -1;
    if (chord_call) thread_call_cancel(chord_call);
}

void MelfasTrackpad::commitPending() {
    if (!pending) return;
    int tip_id = pending_id;
    uint16_t x = pending_x;
    uint16_t y = pending_y;
    pending = false;
    pending_id = -1;
    if (chord_call) thread_call_cancel(chord_call);
    last_x = x;
    last_y = y;
    postPointer(x, y, true);
    mouse_down = true;
    active_id = tip_id;
}

void MelfasTrackpad::startPending(int tip_id, uint16_t x, uint16_t y) {
    pending = true;
    pending_id = tip_id;
    pending_x = x;
    pending_y = y;
    pending_origin_x = x;
    pending_origin_y = y;
    last_x = x;
    last_y = y;
    postPointer(x, y, false);
    if (chord_call) {
        uint64_t deadline = 0;
        clock_interval_to_deadline(CHORD_MS, kMillisecondScale, &deadline);
        thread_call_enter_delayed(chord_call, deadline);
    }
}

void MelfasTrackpad::tapPending() {
    if (!pending) return;
    uint16_t x = pending_x;
    uint16_t y = pending_y;
    cancelPending();
    postPointer(x, y, false);
    postPointer(x, y, true);
    postPointer(x, y, false);
}

void MelfasTrackpad::chordExpired() {
    if (!lock) return;
    IOLockLock(lock);
    commitPending();
    IOLockUnlock(lock);
}

bool MelfasTrackpad::draggedPastSlop(uint16_t x, uint16_t y, uint16_t origin_x, uint16_t origin_y) {
    int dx = (int)x - (int)origin_x;
    int dy = (int)y - (int)origin_y;
    int px = dx * SCREEN_W / PANEL_MAX;
    int py = dy * SCREEN_H / PANEL_MAX;
    return px * px + py * py >= DRAG_PX * DRAG_PX;
}

void MelfasTrackpad::handleContacts(const uint8_t *report, IOByteCount length) {
    if (length < PANEL_REPORT_LEN || !lock) return;

    uint16_t xs[5];
    uint16_t ys[5];
    int ids[5];
    int tips = 0;
    for (int c = 0; c < 5; c++) {
        const uint8_t *slot = report + 1 + c * 6;
        if ((slot[0] & 1) == 0) continue;
        ids[tips] = slot[1];
        xs[tips] = (uint16_t)(slot[2] | (slot[3] << 8));
        ys[tips] = (uint16_t)(slot[4] | (slot[5] << 8));
        tips++;
    }

    IOLockLock(lock);

    if (multi_lock) {
        /* A trackpad tap clicks at the cursor. Move the absolute pointer to the
         * finger centroid before the lift report, so the click lands where the
         * fingers were. Two- and three-finger taps only, and only if the hold
         * never turned into a scroll. */
        if (tips == 0 && trackpad) {
            uint16_t cx = 0, cy = 0;
            if (trackpad->tapClickPoint(&cx, &cy)) {
                last_x = cx;
                last_y = cy;
                postPointer(cx, cy, false);
            }
        }
        sendTrackpad(report);
        if (tips == 0) multi_lock = false;
        IOLockUnlock(lock);
        return;
    }

    if (tips >= 2) {
        cancelPending();
        releaseMouse();
        multi_lock = true;
        sendTrackpad(report);
        IOLockUnlock(lock);
        return;
    }

    if (tips == 0) {
        if (pending) tapPending();
        else releaseMouse();
        IOLockUnlock(lock);
        return;
    }

    if (pending) {
        if (ids[0] != pending_id) {
            tapPending();
            startPending(ids[0], xs[0], ys[0]);
            IOLockUnlock(lock);
            return;
        }
        pending_x = xs[0];
        pending_y = ys[0];
        last_x = xs[0];
        last_y = ys[0];
        postPointer(xs[0], ys[0], false);
        if (draggedPastSlop(xs[0], ys[0], pending_origin_x, pending_origin_y))
            commitPending();
        IOLockUnlock(lock);
        return;
    }

    if (!mouse_down) {
        startPending(ids[0], xs[0], ys[0]);
        IOLockUnlock(lock);
        return;
    }
    if (active_id != ids[0]) {
        releaseMouse();
        startPending(ids[0], xs[0], ys[0]);
        IOLockUnlock(lock);
        return;
    }
    last_x = xs[0];
    last_y = ys[0];
    postPointer(xs[0], ys[0], true);
    IOLockUnlock(lock);
}
