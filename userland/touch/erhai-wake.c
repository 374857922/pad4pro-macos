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
    int set = !strcmp(action, "software") ? 2 : !strcmp(action, "on") ? 1 : !strcmp(action, "off") ? 0 : -1;
    if (argc > 2 || (set < 0 && strcmp(action, "status"))) {
        fprintf(stderr, "Usage: erhai-wake [status|on|software|off]\n");
        return 2;
    }
    io_service_t touch = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("ErhaiTouchHID"));
    if (!touch) {
        fprintf(stderr, "ErhaiTouchHID unavailable\n");
        return 1;
    }
    CFStringRef key = CFSTR("ErhaiDoubleTapWake");
    CFStringRef mode = CFSTR("ErhaiDoubleTapMode");
    int rc = 1;
    if (readNumber(touch, mode) < 0) {
        fprintf(stderr, "The running driver does not expose double-tap wake. Check the system version.\n");
        goto done;
    }
    if (set >= 0) {
        CFNumberRef request = CFNumberCreate(NULL, kCFNumberIntType, &set);
        if (!request) goto done;
        kern_return_t result = IORegistryEntrySetCFProperty(touch, key, request);
        CFRelease(request);
        if (result != KERN_SUCCESS || readNumber(touch, mode) != set) {
            fprintf(stderr, "Could not confirm setting (0x%x). Wake the display and run from the console account or as root.\n", result);
            goto done;
        }
    }
    printf("double-tap wake: %s (display sleep only)\n", readNumber(touch, mode) == 2 ? "software" : readNumber(touch, mode) == 1 ? "hardware" : "off");
#define SHOW(field) do { int64_t n = readNumber(touch, CFSTR(#field)); if (n >= 0) printf("%s: %lld\n", #field, (long long)n); } while (0)
    SHOW(ErhaiDoubleTapLidOpen);
    SHOW(ErhaiDoubleTapArmed);
    SHOW(ErhaiDoubleTapArmOk);
    SHOW(ErhaiDoubleTapArmFail);
    SHOW(ErhaiDoubleTapIrq);
    SHOW(ErhaiDoubleTapReset);
    SHOW(ErhaiDoubleTapFirmwareAlive);
    SHOW(ErhaiDoubleTapArmMs);
    SHOW(ErhaiDoubleTapIrqConfig);
    SHOW(ErhaiDoubleTapGpioLevel);
    SHOW(ErhaiDoubleTapLatched);
    SHOW(ErhaiDoubleTapFrames);
    SHOW(ErhaiDoubleTapContacts);
    SHOW(ErhaiDoubleTapTaps);
    SHOW(ErhaiDoubleTapRejected);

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
