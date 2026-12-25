// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Host stand-in for the Android class of the same name, only as much of it as
// tools/GeCommandEarsTest.java needs. Never packaged in an app.

package android.speech;

import android.os.Bundle;

public interface RecognitionListener {
    void onReadyForSpeech(Bundle params);
    void onBeginningOfSpeech();
    void onRmsChanged(float rmsdB);
    void onBufferReceived(byte[] buffer);
    void onEndOfSpeech();
    void onError(int error);
    void onResults(Bundle results);
    void onPartialResults(Bundle partial);
    void onEvent(int eventType, Bundle params);
}
