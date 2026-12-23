// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Apple half of ge::tts: AVSpeechSynthesizer (iOS, iPadOS, macOS). It speaks
// through the app's own audio session. Apple gives no way to read the silent
// switch, so volumeZero stays false here. A release build compiles this file
// to nothing.

#include "tts_platform.h"

#ifndef NDEBUG

#import <AVFoundation/AVFoundation.h>

#include <atomic>

namespace {
std::atomic<std::uint64_t> g_utterance{0};
std::atomic<int> g_state{0};
}  // namespace

// The utterance being spoken. Main thread only, like the delegate's calls: a
// callback for a replaced utterance is ignored.
static AVSpeechUtterance* g_current = nil;

@interface GeTtsDelegate : NSObject <AVSpeechSynthesizerDelegate>
@end

@implementation GeTtsDelegate
- (void)speechSynthesizer:(AVSpeechSynthesizer*)s didStartSpeechUtterance:(AVSpeechUtterance*)u {
    if (u == g_current) g_state = 1;
}
- (void)speechSynthesizer:(AVSpeechSynthesizer*)s didFinishSpeechUtterance:(AVSpeechUtterance*)u {
    if (u == g_current) g_state = 2;
}
- (void)speechSynthesizer:(AVSpeechSynthesizer*)s didCancelSpeechUtterance:(AVSpeechUtterance*)u {
    if (u == g_current) g_state = 4;
}
@end

namespace ge::tts::platform {

namespace {
AVSpeechSynthesizer* g_synth = nil;
GeTtsDelegate* g_delegate = nil;

void onMain(void (^block)(void)) {
    if ([NSThread isMainThread]) {
        block();
    } else {
        dispatch_async(dispatch_get_main_queue(), block);
    }
}
}  // namespace

void say(const std::string& text, std::uint64_t utterance) {
    g_utterance = utterance;
    g_state = 0;
    NSString* s = [NSString stringWithUTF8String:text.c_str()];
    if (!s) {
        g_state = 3;
        return;
    }
    onMain(^{
        if (g_utterance.load() != utterance) return;  // replaced before it began
        if (!g_synth) {
            g_synth = [[AVSpeechSynthesizer alloc] init];
            g_delegate = [[GeTtsDelegate alloc] init];
            g_synth.delegate = g_delegate;
        }
        if (g_synth.isSpeaking) [g_synth stopSpeakingAtBoundary:AVSpeechBoundaryImmediate];
        AVSpeechUtterance* u = [AVSpeechUtterance speechUtteranceWithString:s];
        AVSpeechSynthesisVoice* voice = [AVSpeechSynthesisVoice voiceWithLanguage:@"en-US"];
        if (!voice) voice = [AVSpeechSynthesisVoice voiceWithLanguage:@"en-GB"];
        if (!voice) {
            g_state = 3;
            return;
        }
        u.voice = voice;
        g_current = u;
        [g_synth speakUtterance:u];
    });
}

void stop() {
    if (g_state.load() == 0 || g_state.load() == 1) g_state = 4;
    onMain(^{
        if (g_synth && g_synth.isSpeaking) [g_synth stopSpeakingAtBoundary:AVSpeechBoundaryImmediate];
    });
}

Report report() {
    const int state = g_state.load();
    return {g_utterance.load(), state, false, state == 3 ? "no English voice" : ""};
}

} // namespace ge::tts::platform

#endif
