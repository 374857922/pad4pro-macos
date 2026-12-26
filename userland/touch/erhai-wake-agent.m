// SPDX-License-Identifier: BSD-2-Clause-Patent
// Aqua session only. The driver remains responsible for all gesture and lid policy.
#import <AppKit/AppKit.h>
#import <IOKit/IOKitLib.h>
#import <notify.h>

static NSString *const domain = @"org.erhai.wake";
static const char *changed = "org.erhai.wake.prefs";
static BOOL active = YES;
static unsigned generation;

static BOOL applyPreference(void) {
    CFStringRef app = (__bridge CFStringRef)domain;
    CFPreferencesAppSynchronize(app);
    Boolean valid = false;
    BOOL enabled = CFPreferencesGetAppBooleanValue(CFSTR("Enabled"), app, &valid) && valid;
    NSNumber *wanted = enabled ? @2 : @0;
    io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("ErhaiTouchHID"));
    if (!service) return NO;
    NSNumber *mode = CFBridgingRelease(IORegistryEntryCreateCFProperty(service, CFSTR("ErhaiDoubleTapMode"), NULL, 0));
    BOOL ok = [wanted isEqual:mode];
    if (mode && !ok) {
        kern_return_t rc = IORegistryEntrySetCFProperty(service, CFSTR("ErhaiDoubleTapWake"), (__bridge CFTypeRef)wanted);
        mode = CFBridgingRelease(IORegistryEntryCreateCFProperty(service, CFSTR("ErhaiDoubleTapMode"), NULL, 0));
        ok = rc == KERN_SUCCESS && [wanted isEqual:mode];
    }
    IOObjectRelease(service);
    return ok;
}

// A display already dark rejects enabling. Retry briefly at login and again on screen wake.
// A later preference change cancels pending work. No periodic polling.
static void reconcile(unsigned ticket, unsigned attempt) {
    if (!active || ticket != generation || applyPreference()) return;
    if (attempt >= 5) {
        NSLog(@"ErhaiWake: preference pending until next display wake or session activation");
        return;
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1u << attempt) * NSEC_PER_SEC),
                   dispatch_get_main_queue(), ^{ reconcile(ticket, attempt + 1); });
}

int main(void) {
    @autoreleasepool {
        int token;
        if (notify_register_dispatch(changed, &token, dispatch_get_main_queue(), ^(int t) {
            (void)t;
            reconcile(++generation, 0);
        }) != NOTIFY_STATUS_OK) return 1;
        NSNotificationCenter *center = NSWorkspace.sharedWorkspace.notificationCenter;
        for (NSNotificationName name in @[NSWorkspaceScreensDidWakeNotification, NSWorkspaceDidWakeNotification,
                                          NSWorkspaceSessionDidBecomeActiveNotification, NSWorkspaceSessionDidResignActiveNotification]) {
            [center addObserverForName:name object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *note) {
                if ([note.name isEqualToString:NSWorkspaceSessionDidResignActiveNotification]) active = NO;
                if ([note.name isEqualToString:NSWorkspaceSessionDidBecomeActiveNotification]) active = YES;
                reconcile(++generation, 0);
            }];
        }
        reconcile(++generation, 0);
        CFRunLoopRun();
        notify_cancel(token);
    }
    return 0;
}
