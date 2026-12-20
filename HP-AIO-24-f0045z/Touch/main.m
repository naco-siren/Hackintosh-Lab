/*
 * MelfasTouch: menu bar app for the HP AIO touchscreen.
 * No Dock icon. The menu shows status, login-item control, and Quit.
 */
#import <Cocoa/Cocoa.h>
#import <ServiceManagement/ServiceManagement.h>
#include "TouchEngine.h"

@interface AppDelegate : NSObject <NSApplicationDelegate>
@property (strong) NSStatusItem *statusItem;
@property (strong) NSMenuItem *statusLine;
@property (strong) NSMenuItem *loginItem;
@end

@implementation AppDelegate

static AppDelegate *gDelegate;

static void statusChanged(const char *status) {
    NSString *text = [NSString stringWithUTF8String:status];
    dispatch_async(dispatch_get_main_queue(), ^{
        gDelegate.statusLine.title = text;
        gDelegate.statusItem.button.toolTip = [NSString stringWithFormat:@"MelfasTouch: %@", text];
    });
}

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    gDelegate = self;

    /* One copy only. A second launch would fight over the same HID device. */
    NSString *bid = NSBundle.mainBundle.bundleIdentifier;
    NSArray *running = [NSRunningApplication runningApplicationsWithBundleIdentifier:bid];
    if (running.count > 1) {
        [NSApp terminate:nil];
        return;
    }

    self.statusItem = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
    NSImage *icon = [NSImage imageWithSystemSymbolName:@"hand.tap" accessibilityDescription:@"MelfasTouch"];
    if (icon) {
        icon.template = YES;
        self.statusItem.button.image = icon;
    } else {
        self.statusItem.button.title = @"Touch";
    }

    NSMenu *menu = [[NSMenu alloc] init];
    self.statusLine = [menu addItemWithTitle:@"Starting" action:nil keyEquivalent:@""];
    self.statusLine.enabled = NO;
    [menu addItem:[NSMenuItem separatorItem]];
    [menu addItemWithTitle:@"Open Accessibility Settings" action:@selector(openAccessibility:) keyEquivalent:@""];
    [menu addItemWithTitle:@"Open Input Monitoring Settings" action:@selector(openInputMonitoring:) keyEquivalent:@""];
    [menu addItemWithTitle:@"Open Trackpad Settings" action:@selector(openTrackpad:) keyEquivalent:@""];
    self.loginItem = [menu addItemWithTitle:@"Open at Login" action:@selector(toggleLogin:) keyEquivalent:@""];
    [menu addItem:[NSMenuItem separatorItem]];
    [menu addItemWithTitle:@"Quit MelfasTouch" action:@selector(quit:) keyEquivalent:@"q"];
    for (NSMenuItem *item in menu.itemArray) item.target = self;
    self.statusItem.menu = menu;

    [self refreshLoginItem];
    TouchEngineSetStatusHandler(statusChanged);
    TouchEngineStart();
    self.statusLine.title = [NSString stringWithUTF8String:TouchEngineStatus()];
}

- (void)applicationWillTerminate:(NSNotification *)note {
    (void)note;
    TouchEngineStop();
}

- (void)openPrivacy:(NSString *)anchor {
    NSString *url = [NSString stringWithFormat:
        @"x-apple.systempreferences:com.apple.preference.security?%@", anchor];
    [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:url]];
}

- (void)openAccessibility:(id)sender {
    (void)sender;
    [self openPrivacy:@"Privacy_Accessibility"];
}

- (void)openInputMonitoring:(id)sender {
    (void)sender;
    [self openPrivacy:@"Privacy_ListenEvent"];
}

- (void)openTrackpad:(id)sender {
    (void)sender;
    NSURL *url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.Trackpad-Settings.extension"];
    [NSWorkspace.sharedWorkspace openURL:url];
}

- (void)refreshLoginItem {
    if (@available(macOS 13.0, *)) {
        self.loginItem.state = (SMAppService.mainAppService.status == SMAppServiceStatusEnabled)
            ? NSControlStateValueOn : NSControlStateValueOff;
    }
}

- (void)toggleLogin:(id)sender {
    (void)sender;
    if (@available(macOS 13.0, *)) {
        NSError *err = nil;
        SMAppService *svc = SMAppService.mainAppService;
        BOOL ok = (svc.status == SMAppServiceStatusEnabled)
            ? [svc unregisterAndReturnError:&err]
            : [svc registerAndReturnError:&err];
        if (!ok) {
            NSAlert *alert = [[NSAlert alloc] init];
            alert.messageText = @"Could not change Open at Login";
            alert.informativeText = err.localizedDescription ?: @"Copy MelfasTouch.app to Applications and try again.";
            [alert runModal];
        }
        [self refreshLoginItem];
    }
}

- (void)quit:(id)sender {
    (void)sender;
    [NSApp terminate:nil];
}

@end

int main(int argc, const char *argv[]) {
    (void)argc; (void)argv;
    @autoreleasepool {
        NSApplication *app = NSApplication.sharedApplication;
        AppDelegate *delegate = [[AppDelegate alloc] init];
        app.delegate = delegate;
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [app run];
    }
    return 0;
}
