/*
 * MelfasTrackpad: publish a Magic Trackpad 2 so macOS runs its own gesture engine.
 *
 * The report descriptor, feature reports, finger packet, and product identity follow
 * acidanthera/VoodooInput's simulator (MacBookAir10,1 id 0x0281 on Monterey and later).
 * MelfasTouch keeps one-finger absolute pointing and sends two or more contacts here.
 */
#include "MelfasTrackpadShared.h"

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/hid/IOHIDUsageTables.h>
#include <kern/clock.h>
#include <libkern/c++/OSData.h>
#include <string.h>

#define MT2_MAX_X 8134
#define MT2_MAX_Y 5206
#define PANEL_MAX 4095
#define PANEL_PHYS_X 5270
#define PANEL_PHYS_Y 2965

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

private:
    bool ready;
    uint64_t start_ms;
    IOLock *lock;
    IOBufferMemoryDescriptor *input_report_buffer;
    MAGIC_TRACKPAD_INPUT_REPORT *input_report;
    OSData *pending_get;
    bool touch_active[15];
    SavedContact saved[MELFAS_TRACKPAD_MAX_CONTACTS];

    uint64_t nowMs() const;
    void stamp(uint64_t ms);
    void sendReport(vm_size_t length);
    void emitLift(vm_size_t finger_bytes, uint64_t ms);
    static uint8_t fingerType(int index, int count);
};

class MelfasTrackpad : public IOService {
    OSDeclareDefaultStructors(MelfasTrackpad);

public:
    virtual bool start(IOService *provider) override;
    virtual void stop(IOService *provider) override;

    IOReturn submitFrame(const MelfasTrackpadFrame *frame);
    void releaseContacts();
    bool claimClient();
    void dropClient();

private:
    MelfasTrackpadDevice *hid;
    IOLock *client_lock;
    bool client_claimed;
};

class MelfasTrackpadUserClient : public IOUserClient {
    OSDeclareDefaultStructors(MelfasTrackpadUserClient);

public:
    virtual bool start(IOService *provider) override;
    virtual IOReturn clientClose() override;
    virtual IOReturn clientDied() override;
    virtual IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *arguments,
                                    IOExternalMethodDispatch *dispatch, OSObject *target,
                                    void *reference) override;

private:
    MelfasTrackpad *owner;
    bool claimed;
    IOReturn submit(const MelfasTrackpadFrame *frame);
    static IOReturn sSubmit(OSObject *target, void *reference, IOExternalMethodArguments *arguments);
};

OSDefineMetaClassAndStructors(MelfasTrackpadDevice, IOHIDDevice);
OSDefineMetaClassAndStructors(MelfasTrackpad, IOService);
OSDefineMetaClassAndStructors(MelfasTrackpadUserClient, IOUserClient);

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

        uint32_t scaled_x = ((uint32_t)live[i].x * MT2_MAX_X) / PANEL_MAX;
        uint32_t scaled_y = ((uint32_t)live[i].y * MT2_MAX_Y) / PANEL_MAX;
        /* Panel Y grows downward. After the MT2 centering, invert so a swipe
         * toward the top of the screen is a swipe toward the top of the trackpad. */
        finger.X = (SInt16)((int)scaled_x - (MT2_MAX_X / 2));
        finger.Y = (SInt16)(((int)scaled_y - (MT2_MAX_Y / 2)) * -1);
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

    memset(saved, 0, sizeof saved);
    int slot = 0;
    for (int i = 0; i < frame->count && slot < MELFAS_TRACKPAD_MAX_CONTACTS; i++) {
        if (!frame->contacts[i].down) continue;
        saved[slot].used = true;
        saved[slot].down = true;
        saved[slot].id = frame->contacts[i].id;
        saved[slot].x = frame->contacts[i].x;
        saved[slot].y = frame->contacts[i].y;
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
    uint8_t w0 = PANEL_PHYS_X & 0xff, w1 = (PANEL_PHYS_X >> 8) & 0xff;
    uint8_t h0 = PANEL_PHYS_Y & 0xff, h1 = (PANEL_PHYS_Y >> 8) & 0xff;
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
        uint8_t w0 = PANEL_PHYS_X & 0xff, w1 = (PANEL_PHYS_X >> 8) & 0xff;
        uint8_t h0 = PANEL_PHYS_Y & 0xff, h1 = (PANEL_PHYS_Y >> 8) & 0xff;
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
    return OSNumber::withNumber(0x0281, 32); /* MacBookAir10,1, VoodooInput on macOS 12+ */
}
OSString *MelfasTrackpadDevice::newProductString() const {
    return OSString::withCString("Magic Trackpad 2");
}
OSString *MelfasTrackpadDevice::newSerialNumberString() const {
    return OSString::withCString("Melfas Magic Trackpad 2");
}
OSString *MelfasTrackpadDevice::newTransportString() const {
    return OSString::withCString("I2C");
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

bool MelfasTrackpad::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
    hid = nullptr;
    client_claimed = false;
    client_lock = IOLockAlloc();
    if (!client_lock) return false;

    hid = OSTypeAlloc(MelfasTrackpadDevice);
    if (!hid || !hid->init()) {
        IOLog("MelfasTrackpad: HID device init failed\n");
        IOLockFree(client_lock);
        client_lock = nullptr;
        return false;
    }
    if (!hid->attach(this) || !hid->start(this)) {
        IOLog("MelfasTrackpad: HID device start failed\n");
        hid->detach(this);
        hid->release();
        hid = nullptr;
        IOLockFree(client_lock);
        client_lock = nullptr;
        return false;
    }

    setName(MELFAS_TRACKPAD_SERVICE);
    registerService();
    IOLog("MelfasTrackpad: ready\n");
    return true;
}

void MelfasTrackpad::stop(IOService *provider) {
    if (hid) {
        hid->stop(this);
        hid->detach(this);
        hid->release();
        hid = nullptr;
    }
    if (client_lock) {
        IOLockFree(client_lock);
        client_lock = nullptr;
    }
    IOService::stop(provider);
}

IOReturn MelfasTrackpad::submitFrame(const MelfasTrackpadFrame *frame) {
    if (!hid) return kIOReturnNotReady;
    return hid->submitFrame(frame);
}

void MelfasTrackpad::releaseContacts() {
    if (hid) hid->releaseContacts();
}

bool MelfasTrackpad::claimClient() {
    IOLockLock(client_lock);
    bool ok = !client_claimed;
    if (ok) client_claimed = true;
    IOLockUnlock(client_lock);
    return ok;
}

void MelfasTrackpad::dropClient() {
    IOLockLock(client_lock);
    client_claimed = false;
    IOLockUnlock(client_lock);
}

bool MelfasTrackpadUserClient::start(IOService *provider) {
    if (!IOUserClient::start(provider)) return false;
    owner = OSDynamicCast(MelfasTrackpad, provider);
    claimed = false;
    if (!owner) return false;
    if (!owner->claimClient()) return false;
    claimed = true;
    return true;
}

IOReturn MelfasTrackpadUserClient::clientClose() {
    if (claimed && owner) {
        owner->releaseContacts();
        owner->dropClient();
        claimed = false;
    }
    terminate();
    return kIOReturnSuccess;
}

IOReturn MelfasTrackpadUserClient::clientDied() {
    return clientClose();
}

IOReturn MelfasTrackpadUserClient::submit(const MelfasTrackpadFrame *frame) {
    if (!owner) return kIOReturnNotAttached;
    return owner->submitFrame(frame);
}

IOReturn MelfasTrackpadUserClient::sSubmit(OSObject *target, void *reference, IOExternalMethodArguments *arguments) {
    (void)reference;
    MelfasTrackpadUserClient *client = OSDynamicCast(MelfasTrackpadUserClient, target);
    if (!client || !arguments || !arguments->structureInput ||
        arguments->structureInputSize != sizeof(MelfasTrackpadFrame))
        return kIOReturnBadArgument;
    return client->submit((const MelfasTrackpadFrame *)arguments->structureInput);
}

IOReturn MelfasTrackpadUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *arguments,
                                                  IOExternalMethodDispatch *dispatch, OSObject *target,
                                                  void *reference) {
    (void)dispatch;
    (void)target;
    (void)reference;
    static IOExternalMethodDispatch methods[] = {
        { (IOExternalMethodAction)&MelfasTrackpadUserClient::sSubmit, 0, sizeof(MelfasTrackpadFrame), 0, 0 },
    };
    if (selector >= 1) return kIOReturnBadArgument;
    return IOUserClient::externalMethod(selector, arguments, &methods[selector], this, nullptr);
}
