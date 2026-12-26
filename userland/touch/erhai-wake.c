// SPDX-License-Identifier: BSD-2-Clause-Patent
// Only the touch driver's preference is writable. Never synthesize a touch or a wake.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>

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

// Read cached observations only. Never change the wake mask or request sleep.
static void collectField(const void *key, const void *value, void *context)
{
    if (CFGetTypeID(key) != CFStringGetTypeID() || !CFStringHasPrefix(key, CFSTR("ErhaiSleep"))) return;
    if (CFGetTypeID(value) == CFNumberGetTypeID() || CFGetTypeID(value) == CFBooleanGetTypeID())
        CFArrayAppendValue((CFMutableArrayRef)context, key);
}

static CFComparisonResult compareField(const void *a, const void *b, void *context)
{
    (void)context;
    return CFStringCompare(a, b, 0);
}

static int printFields(CFDictionaryRef properties)
{
    CFMutableArrayRef fields = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    if (!fields) return 0;
    CFDictionaryApplyFunction(properties, collectField, fields);
    CFIndex count = CFArrayGetCount(fields);
    CFArraySortValues(fields, CFRangeMake(0, count), compareField, NULL);
    int printed = 0;
    for (CFIndex i = 0; i < count; ++i) {
        CFStringRef key = CFArrayGetValueAtIndex(fields, i);
        char name[128];
        if (!CFStringGetCString(key, name, sizeof(name), kCFStringEncodingASCII)) continue;
        CFTypeRef obj = CFDictionaryGetValue(properties, key);
        int64_t n;
        if (CFGetTypeID(obj) == CFBooleanGetTypeID()) n = CFBooleanGetValue(obj);
        else if (!CFNumberGetValue(obj, kCFNumberSInt64Type, &n)) continue;
        printf("%s=%lld\n", name, (long long)n);
        ++printed;
    }
    CFRelease(fields);
    return printed;
}

static void printService(const char *serviceName)
{
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(serviceName));
    CFMutableDictionaryRef dict = NULL;
    printf("[%s]\n", serviceName);
    if (!svc) {
        puts("service unavailable");
        return;
    }
    if (IORegistryEntryCreateCFProperties(svc, &dict, NULL, 0) != KERN_SUCCESS || !dict)
        puts("properties unavailable");
    else if (!printFields(dict))
        puts("no sleep record yet");
    if (dict) CFRelease(dict);
    IOObjectRelease(svc);
}

static int printKernel(const char *line)
{
    const char *end = strstr(line, "; wakes:");
    if (end) printf("%.*s\n", (int)(end - line), line);
    const char *p = strstr(line, "; touch-pdc seq=");
    unsigned cycle, valid, before, after, suspends;
    const char *s = strstr(line, "; suspends ");
    if (!p || !s || sscanf(s, "; suspends %u", &suspends) != 1 ||
        sscanf(p, "; touch-pdc seq=%u valid=%u in=%x out=%x", &cycle, &valid, &before, &after) != 4) {
        puts("touch-pdc unavailable");
        return 1;
    }
    printf("touch-pdc seq=%u ", cycle);
    if (!cycle || cycle != suspends || valid != 1) {
        puts("no sample for latest attempt");
        return 0;
    }
    printf("in=0x%x out=0x%x enabled=%u/%u masked=%u/%u status=%u/%u\n",
           before, after, (before >> 3) & 1, (after >> 3) & 1, (before >> 4) & 1, (after >> 4) & 1,
           (before >> 5) & 1, (after >> 5) & 1);
    return 0;
}

static int sleepStatus(void)
{
    printService("ErhaiTouchHID");
    printService("Sm8750Dpu");
    puts("[s2idle]");
    char line[4096];
    size_t size = sizeof(line) - 1;
    if (sysctlbyname("machdep.sm8750_sleep", line, &size, NULL, 0)) {
        perror("machdep.sm8750_sleep");
        return 1;
    }
    line[size] = 0;
    return printKernel(line);
}

int main(int argc, char **argv)
{
    const char *action = argc == 1 ? "status" : argv[1];
    if (argc == 2 && !strcmp(action, "sleep-status")) return sleepStatus();
    int set = !strcmp(action, "software") ? 2 : !strcmp(action, "on") ? 1 : !strcmp(action, "off") ? 0 : -1;
    if (argc > 2 || (set < 0 && strcmp(action, "status"))) {
        fprintf(stderr, "Usage: erhai-wake [status|sleep-status|on|software|off]\n");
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
