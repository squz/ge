// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Host stand-in for the Android class of the same name, only as much of it as
// tools/GeCommandEarsTest.java needs. Never packaged in an app.

package android.speech;

public final class RecognizerIntent {
    public static final String ACTION_RECOGNIZE_SPEECH = "a", EXTRA_LANGUAGE_MODEL = "b", LANGUAGE_MODEL_FREE_FORM = "c",
            EXTRA_CALLING_PACKAGE = "d", EXTRA_PARTIAL_RESULTS = "e", EXTRA_MAX_RESULTS = "f", EXTRA_LANGUAGE = "g",
            EXTRA_AUDIO_SOURCE = "h", EXTRA_AUDIO_SOURCE_CHANNEL_COUNT = "i", EXTRA_AUDIO_SOURCE_ENCODING = "j",
            EXTRA_AUDIO_SOURCE_SAMPLING_RATE = "k", EXTRA_BIASING_STRINGS = "l";
}
