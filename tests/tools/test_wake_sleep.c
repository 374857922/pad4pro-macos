// SPDX-License-Identifier: BSD-2-Clause-Patent
// macOS host: clang -std=c11 -D_DARWIN_C_SOURCE -Wall -Wextra -Werror -framework IOKit
// -framework CoreFoundation tests/tools/test_wake_sleep.c -o /tmp/test-wake && /tmp/test-wake
#define main wake_cli_main
#include "../../userland/touch/erhai-wake.c"
#undef main
#include <assert.h>
#include <unistd.h>

static void check(const char *line, int status, const char *expected)
{
    FILE *capture = tmpfile();
    assert(capture);
    fflush(stdout);
    int saved = dup(fileno(stdout));
    assert(saved >= 0 && dup2(fileno(capture), fileno(stdout)) >= 0);
    assert(printKernel(line) == status);
    fflush(stdout);
    assert(dup2(saved, fileno(stdout)) >= 0);
    close(saved);
    rewind(capture);
    char text[512] = {0};
    assert(fread(text, 1, sizeof(text) - 1, capture) > 0);
    assert(strstr(text, expected));
    if (strstr(expected, "no sample")) assert(!strstr(text, "enabled="));
    fclose(capture);
}

int main(void)
{
    check("on; suspends 6 (aborted 1); wakes: power 2; touch-pdc seq=6 valid=1 in=0x8 out=0x30", 0,
          "enabled=1/0 masked=0/1 status=0/1");
    check("on; suspends 7; touch-pdc seq=6 valid=1 in=0x8 out=0x30", 0, "no sample");
    check("on; suspends 0; touch-pdc seq=0 valid=0 in=0 out=0", 0, "no sample");
    check("on; suspends 4; touch-pdc seq=4 valid=0 in=0 out=0", 0, "no sample");
    check("on; suspends 1; touch-pdc seq=1 valid=1 in=0", 1, "unavailable");
    check("off; suspends 0", 1, "unavailable");
    CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                                        &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(d, CFSTR("SerialNumber"), kCFBooleanTrue);
    CFDictionarySetValue(d, CFSTR("ErhaiSleepText"), CFSTR("ignored"));
    CFDictionarySetValue(d, CFSTR("ErhaiSleepFlag"), kCFBooleanFalse);
    assert(printFields(d) == 1);
    CFRelease(d);
    puts("sleep status tests passed");
}
