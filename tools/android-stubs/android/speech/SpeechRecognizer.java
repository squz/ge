// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Host stand-in for the Android class of the same name, only as much of it as
// tools/GeCommandEarsTest.java needs. Never packaged in an app.

package android.speech;

import android.content.Context;
import android.content.Intent;

public class SpeechRecognizer {
    public static final int ERROR_NO_MATCH = 7, ERROR_SPEECH_TIMEOUT = 6;
    public static final String RESULTS_RECOGNITION = "results_recognition";

    /** The listener last set, for the test to answer through. */
    public static RecognitionListener listener;
    /** Run once from inside the next destroy(): what another thread does while it is at it. */
    public static Runnable whileDestroying;

    public static boolean isOnDeviceRecognitionAvailable(Context context) { return true; }
    public static SpeechRecognizer createOnDeviceSpeechRecognizer(Context context) { return new SpeechRecognizer(); }
    public void setRecognitionListener(RecognitionListener l) { listener = l; }
    public void startListening(Intent intent) {}
    public void cancel() {}

    public void destroy() {
        Runnable r = whileDestroying;
        whileDestroying = null;
        if (r != null) r.run();
    }
}
