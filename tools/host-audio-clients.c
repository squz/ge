// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// host-audio-clients — which processes use the Mac's audio hardware (🎯T218).
//
// Oracle for "a stream server never plays on the host": the CoreAudio HAL
// keeps one process object per client process that has touched audio, with
// flags saying whether it is running input or output right now. A server
// build selects SDL's dummy driver, so it must never appear here at all.
//
//   clang -O2 -o build/host-audio-clients tools/host-audio-clients.c \
//         -framework CoreAudio -framework CoreFoundation
//   build/host-audio-clients                      # list every client once
//   build/host-audio-clients -w 60 <pid>...       # watch these pids for 60 s
//
// With pids, it samples every 100 ms for the -w window (default one sample)
// and exits 1 if any of them was a CoreAudio client running output, 2 if
// one was a client at all (registered with the HAL but silent), else 0.
// Needs macOS 14.2+ (kAudioHardwarePropertyProcessObjectList).

#include <CoreAudio/CoreAudio.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { kMaxPids = 64, kSampleMicros = 100000, kMaxObjects = 512 };

static int getU32(AudioObjectID obj, AudioObjectPropertySelector sel, UInt32* out) {
    AudioObjectPropertyAddress a = {sel, kAudioObjectPropertyScopeGlobal,
                                    kAudioObjectPropertyElementMain};
    UInt32 size = sizeof(*out);
    return AudioObjectGetPropertyData(obj, &a, 0, NULL, &size, out) == noErr;
}

static int getPid(AudioObjectID obj, pid_t* out) {
    AudioObjectPropertyAddress a = {kAudioProcessPropertyPID, kAudioObjectPropertyScopeGlobal,
                                    kAudioObjectPropertyElementMain};
    UInt32 size = sizeof(*out);
    return AudioObjectGetPropertyData(obj, &a, 0, NULL, &size, out) == noErr;
}

static void bundleId(AudioObjectID obj, char* buf, size_t n) {
    buf[0] = 0;
    AudioObjectPropertyAddress a = {kAudioProcessPropertyBundleID, kAudioObjectPropertyScopeGlobal,
                                    kAudioObjectPropertyElementMain};
    CFStringRef s = NULL;
    UInt32 size = sizeof(s);
    if (AudioObjectGetPropertyData(obj, &a, 0, NULL, &size, &s) == noErr && s) {
        CFStringGetCString(s, buf, (CFIndex)n, kCFStringEncodingUTF8);
        CFRelease(s);
    }
}

static UInt32 processObjects(AudioObjectID* objs) {
    AudioObjectPropertyAddress a = {kAudioHardwarePropertyProcessObjectList,
                                    kAudioObjectPropertyScopeGlobal,
                                    kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, NULL, &size) != noErr)
        return 0;
    if (size > kMaxObjects * sizeof(AudioObjectID)) size = kMaxObjects * sizeof(AudioObjectID);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, NULL, &size, objs) != noErr)
        return 0;
    return size / sizeof(AudioObjectID);
}

int main(int argc, char** argv) {
    double watchSec = 0;
    pid_t pids[kMaxPids];
    int npids = 0;
    for (int k = 1; k < argc; ++k) {
        if (strcmp(argv[k], "-w") == 0 && k + 1 < argc) watchSec = atof(argv[++k]);
        else if (npids < kMaxPids) pids[npids++] = (pid_t)atoi(argv[k]);
    }
    AudioObjectID objs[kMaxObjects];

    if (npids == 0) {
        const UInt32 n = processObjects(objs);
        printf("%u CoreAudio client process(es)\n", n);
        for (UInt32 k = 0; k < n; ++k) {
            pid_t pid = 0;
            UInt32 out = 0, in = 0;
            char bid[256];
            getPid(objs[k], &pid);
            getU32(objs[k], kAudioProcessPropertyIsRunningOutput, &out);
            getU32(objs[k], kAudioProcessPropertyIsRunningInput, &in);
            bundleId(objs[k], bid, sizeof(bid));
            printf("pid=%d output=%u input=%u bundle=%s\n", (int)pid, out, in, bid);
        }
        return 0;
    }

    int client[kMaxPids] = {0}, output[kMaxPids] = {0};
    long samples = 0;
    const long want = watchSec > 0 ? (long)(watchSec * 1e6 / kSampleMicros) : 1;
    for (; samples < want; ++samples) {
        const UInt32 n = processObjects(objs);
        for (UInt32 k = 0; k < n; ++k) {
            pid_t pid = 0;
            if (!getPid(objs[k], &pid)) continue;
            for (int p = 0; p < npids; ++p) {
                if (pids[p] != pid) continue;
                client[p] = 1;
                UInt32 out = 0;
                if (getU32(objs[k], kAudioProcessPropertyIsRunningOutput, &out) && out)
                    output[p] = 1;
            }
        }
        if (samples + 1 < want) usleep(kSampleMicros);
    }
    int rc = 0;
    for (int p = 0; p < npids; ++p) {
        printf("pid=%d samples=%ld coreaudio_client=%d running_output=%d\n", (int)pids[p],
               samples, client[p], output[p]);
        if (output[p]) rc = 1;
        else if (client[p] && rc == 0) rc = 2;
    }
    return rc;
}
