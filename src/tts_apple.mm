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

#include "tts_state.h"

namespace {
ge::tts::platform::UtteranceState g_machine;
}  // namespace

// The utterance being spoken and its id. Main thread only, like the
// delegate's calls: a callback for a replaced utterance is ignored, and so is
// one that arrives after a stop or a failure (see UtteranceState).
static AVSpeechUtterance* g_current = nil;
static std::uint64_t g_currentId = 0;

@interface GeTtsDelegate : NSObject <AVSpeechSynthesizerDelegate>
@end

@implementation GeTtsDelegate
- (void)speechSynthesizer:(AVSpeechSynthesizer*)s didStartSpeechUtterance:(AVSpeechUtterance*)u {
    if (u == g_current) g_machine.started(g_currentId);
}
- (void)speechSynthesizer:(AVSpeechSynthesizer*)s didFinishSpeechUtterance:(AVSpeechUtterance*)u {
    if (u == g_current) g_machine.finished(g_currentId);
}
- (void)speechSynthesizer:(AVSpeechSynthesizer*)s didCancelSpeechUtterance:(AVSpeechUtterance*)u {
    if (u == g_current) g_machine.cancelled(g_currentId);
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
    g_machine.begin(utterance);
    NSString* s = [NSString stringWithUTF8String:text.c_str()];
    if (!s) {
        g_machine.failed(utterance, "the text is not valid UTF-8");
        return;
    }
    onMain(^{
        // Replaced, stopped or failed before it began: do not start it.
        if (!g_machine.startable(utterance)) return;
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
            g_machine.failed(utterance, "no English voice");
            return;
        }
        u.voice = voice;
        g_current = u;
        g_currentId = utterance;
        [g_synth speakUtterance:u];
    });
}

void stop() {
    g_machine.stop();
    onMain(^{
        if (g_synth && g_synth.isSpeaking) [g_synth stopSpeakingAtBoundary:AVSpeechBoundaryImmediate];
    });
}

Report report() {
    const auto snap = g_machine.snapshot();
    return {snap.id, snap.state, false, snap.state == UtteranceState::Failed ? snap.error : std::string()};
}

} // namespace ge::tts::platform

#endif
