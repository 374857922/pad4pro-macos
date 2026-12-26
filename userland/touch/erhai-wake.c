// SPDX-License-Identifier: BSD-2-Clause-Patent
// Only the touch driver's preference is writable. Never synthesize a touch or a wake.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <stdio.h>
#include <string.h>

static int64_t readNumber(io_service_t service, CFStringRef name)
{
    CFTypeRef value = IORegistryEntryCreateCFProperty(service, name, NULL, 0);
    if (!value) return -1;
    int64_t n = -1;
    if (CFGetTypeID(value) == CFBooleanGetTypeID())
        n = CFBooleanGetValue(value);
    else if (CFGetTypeID(value) == CFNumberGetTypeID())
        CFNumberGetValue(value, kCFNumberSInt64Type, &n);
    CFRelease(value);
    return n;
}

int main(int argc, char **argv)
{
    const char *action = argc == 1 ? "status" : argv[1];
    int set = !strcmp(action, "on") ? 1 : !strcmp(action, "off") ? 0 : -1;
    if (argc > 2 || (set < 0 && strcmp(action, "status"))) {
        fprintf(stderr, "Usage: erhai-wake [status|on|off]\n");
        return 2;
    }
    io_service_t touch = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("ErhaiTouchHID"));
    if (!touch) {
        fprintf(stderr, "ErhaiTouchHID unavailable\n");
        return 1;
    }
    CFStringRef key = CFSTR("ErhaiDoubleTapWake");
    int rc = 1;
    if (readNumber(touch, key) < 0) {
        fprintf(stderr, "The running driver does not expose double-tap wake. Check the system version.\n");
        goto done;
    }
    if (set >= 0) {
        kern_return_t result = IORegistryEntrySetCFProperty(touch, key, set ? kCFBooleanTrue : kCFBooleanFalse);
        if (result != KERN_SUCCESS || readNumber(touch, key) != set) {
            fprintf(stderr, "Could not confirm setting (0x%x). Run from the console account or as root.\n", result);
            goto done;
        }
    }
    printf("double-tap wake: %s (display sleep only)\n", readNumber(touch, key) == 1 ? "on" : "off");
#define SHOW(field) do { int64_t n = readNumber(touch, CFSTR(#field)); if (n >= 0) printf("%s: %lld\n", #field, (long long)n); } while (0)
    SHOW(ErhaiDoubleTapLidOpen);
    SHOW(ErhaiDoubleTapArmed);
    SHOW(ErhaiDoubleTapArmOk);
    SHOW(ErhaiDoubleTapArmFail);
    SHOW(ErhaiDoubleTapIrq);
    SHOW(ErhaiDoubleTapChecksumReject);
    SHOW(ErhaiDoubleTapWakeReq);
    SHOW(ErhaiDoubleTapWakeOk);
    SHOW(ErhaiDoubleTapWakeDedup);
    SHOW(TouchDisplayAsleep);
    SHOW(TouchIrqLive);
    SHOW(TouchIrqArmed);
    SHOW(TouchWakeReloads);
#undef SHOW
    rc = 0;
done:
    IOObjectRelease(touch);
    return rc;
}
