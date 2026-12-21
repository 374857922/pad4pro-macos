// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "BootSwitch.h"
#include <ApplicationServices/ApplicationServices.h>
#include <CoreServices/CoreServices.h>

static CFTypeRef copyProperty(ErhaiBootSwitchSpec *spec, NSString *key) {
    io_service_t svc = spec.service.service;
    return svc ? IORegistryEntryCreateCFProperty(svc, (__bridge CFStringRef)key, kCFAllocatorDefault, 0) : NULL;
}

NSArray<ErhaiBootTarget *> *ErhaiBootTargetsPresent(ErhaiBootSwitchSpec *spec) {
    if (!spec.service.service) return @[];
    NSMutableArray *present = [NSMutableArray array];
    for (ErhaiBootTarget *target in spec.targets) {
        if (target.presentKey) {
            CFTypeRef v = copyProperty(spec, target.presentKey);
            BOOL have = v && CFGetTypeID(v) == CFBooleanGetTypeID() && CFBooleanGetValue(v);
            if (v) CFRelease(v);
            if (!have) continue;
        }
        [present addObject:target];
    }
    return present;
}

NSString *ErhaiBootPending(ErhaiBootSwitchSpec *spec) {
    CFTypeRef v = copyProperty(spec, spec.pendingKey);
    NSString *pending = v && CFGetTypeID(v) == CFStringGetTypeID() ? [(__bridge NSString *)v copy] : nil;
    if (v) CFRelease(v);
    return pending.length > 0 ? pending : nil;
}

static OSStatus sendLoginWindowRestart(void) {
    ProcessSerialNumber psn = { 0, kSystemProcess };
    AEAddressDesc targetDesc;
    OSStatus err = AECreateDesc(typeProcessSerialNumber, &psn, sizeof(psn), &targetDesc);
    if (err != noErr) return err;

    AppleEvent event = { typeNull, NULL };
    err = AECreateAppleEvent(kCoreEventClass, kAERestart, &targetDesc,
                             kAutoGenerateReturnID, kAnyTransactionID, &event);
    AEDisposeDesc(&targetDesc);
    if (err != noErr) return err;

    err = AESendMessage(&event, NULL, kAENoReply, kAEDefaultTimeout);
    AEDisposeDesc(&event);
    return err;
}

BOOL ErhaiBootRequest(ErhaiBootSwitchSpec *spec, NSString *value, BOOL restart, NSString **error) {
    io_service_t svc = spec.service.service;
    if (!svc) {
        if (error) *error = [NSString stringWithFormat:@"%@ is not available", spec.service.className];
        return NO;
    }
    kern_return_t kr = IORegistryEntrySetCFProperties(svc, (__bridge CFDictionaryRef)@{ spec.requestKey: value });
    if (kr != KERN_SUCCESS) {
        if (error) {
            *error = [NSString stringWithFormat:@"%@ rejected %@=%@ (0x%x)", spec.service.className, spec.requestKey,
                      value, kr];
        }
        return NO;
    }
    if (restart) {
        OSStatus err = sendLoginWindowRestart();
        if (err != noErr) {
            if (error) *error = [NSString stringWithFormat:@"Failed to send restart event to loginwindow (%d)", (int)err];
            return NO;
        }
    }
    return YES;
}
