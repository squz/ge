// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T128.6 proof helper: print how many WindowServer windows each given pid
// owns, on- or off-screen (hidden windows included). Owner pids need no
// screen-recording permission; only window titles do, and we read none.
//
//   window_owners <pid>...   →  one "<pid> <count>" line per argument
//
// Exit status: 0 when every pid owns no window, 1 when any owns one,
// 2 on bad usage or when the window list cannot be read.

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <pid>...\n", argv[0]);
        return 2;
    }
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionAll, kCGNullWindowID);
    if (!list) {
        fprintf(stderr, "window_owners: CGWindowListCopyWindowInfo failed\n");
        return 2;
    }
    const CFIndex n = CFArrayGetCount(list);
    int status = 0;
    for (int a = 1; a < argc; ++a) {
        char* end = NULL;
        const long want = strtol(argv[a], &end, 10);
        if (!end || *end != '\0' || want <= 0) {
            fprintf(stderr, "window_owners: bad pid '%s'\n", argv[a]);
            CFRelease(list);
            return 2;
        }
        long count = 0;
        for (CFIndex i = 0; i < n; ++i) {
            CFDictionaryRef w = (CFDictionaryRef)CFArrayGetValueAtIndex(list, i);
            CFNumberRef owner = (CFNumberRef)CFDictionaryGetValue(w, kCGWindowOwnerPID);
            long pid = 0;
            if (owner && CFNumberGetValue(owner, kCFNumberLongType, &pid) && pid == want) ++count;
        }
        printf("%ld %ld\n", want, count);
        if (count > 0) status = 1;
    }
    CFRelease(list);
    return status;
}
