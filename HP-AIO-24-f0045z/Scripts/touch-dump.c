/*
 * Dump raw HID reports from the Melfas touchscreen (USB 1fd2:6102) for 15 seconds.
 *
 * The report descriptor (ioreg IOHIDInterface, 405 bytes) says input report 0x10 is 34 bytes:
 *   [0]      report ID 0x10
 *   [1..30]  5 contacts x 6 bytes: tip switch (bit 0) + 7 pad bits, contact ID, X u16 LE, Y u16 LE
 *            X/Y logical 0..4095; physical 5270 x 2965 (0.01 mm units, a 24" 16:9 panel)
 *   [31]     contact count
 *   [32..33] scan time u16 LE
 * Feature report 0x44 (vendor page 0xFF00, usage 0xC5, 256 bytes) is the Windows digitizer
 * certification report. Some panels send no touch reports until the host reads it; macOS does not.
 * Feature report 0x07 is Input Mode (usage 0x52) + Device Index (0x53). Mode 2 = touchscreen.
 *
 * Build (on a Mac with clang):
 *   clang -O2 -framework IOKit -framework CoreFoundation -o touch-dump touch-dump.c
 * Run on the AIO, then touch and drag on the panel:
 *   ./touch-dump
 * If macOS asks, allow Input Monitoring for the terminal, then run it again.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDManager.h>
#include <stdio.h>
#include <string.h>

static uint8_t report_buf[64];
static int report_count;

static void on_report(void *ctx, IOReturn result, void *sender, IOHIDReportType type,
                      uint32_t reportID, uint8_t *report, CFIndex length) {
    (void)ctx; (void)sender; (void)type; (void)reportID;
    if (result != kIOReturnSuccess) {
        printf("report error 0x%x\n", result);
        return;
    }
    report_count++;
    printf("report %2ld:", (long)length);
    for (CFIndex i = 0; i < length; i++) printf(" %02x", report[i]);
    /* Decode when the buffer starts with report ID 0x10 and is long enough. */
    if (length >= 34 && report[0] == 0x10) {
        printf("  count=%u", report[31]);
        for (int c = 0; c < 5; c++) {
            const uint8_t *s = report + 1 + c * 6;
            unsigned x = s[2] | (s[3] << 8);
            unsigned y = s[4] | (s[5] << 8);
            printf("  [%d tip=%u id=%u x=%u y=%u]", c, s[0] & 1, s[1], x, y);
        }
    }
    printf("\n");
    fflush(stdout);
}

static void on_match(void *ctx, IOReturn result, void *sender, IOHIDDeviceRef dev) {
    (void)ctx; (void)result; (void)sender;
    printf("device matched\n");

    uint8_t cert[257];
    CFIndex cert_len = sizeof(cert);
    IOReturn r = IOHIDDeviceGetReport(dev, kIOHIDReportTypeFeature, 0x44, cert, &cert_len);
    printf("get feature 0x44 (certification): 0x%x, %ld bytes\n", r, (long)cert_len);

    uint8_t mode[3] = {0x07, 0x02, 0x00};
    r = IOHIDDeviceSetReport(dev, kIOHIDReportTypeFeature, 0x07, mode, sizeof(mode));
    printf("set feature 0x07 (input mode = touchscreen): 0x%x\n", r);

    uint8_t maxc[2] = {0x08, 0x00};
    CFIndex maxc_len = sizeof(maxc);
    r = IOHIDDeviceGetReport(dev, kIOHIDReportTypeFeature, 0x08, maxc, &maxc_len);
    printf("get feature 0x08 (contact count max): 0x%x, value %u\n", r, maxc_len > 1 ? maxc[1] : maxc[0]);

    IOHIDDeviceRegisterInputReportCallback(dev, report_buf, sizeof(report_buf), on_report, NULL);
    fflush(stdout);
}

int main(void) {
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
    printf("IOHIDManagerOpen: 0x%x\n", r);
    if (r != kIOReturnSuccess) {
        printf("open failed. If this is 0xe00002e2, allow Input Monitoring for this terminal and retry.\n");
        return 1;
    }
    printf("touch and drag on the panel for 15 seconds...\n");
    fflush(stdout);
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 15.0, false);
    printf("done, %d reports\n", report_count);
    return report_count ? 0 : 2;
}
