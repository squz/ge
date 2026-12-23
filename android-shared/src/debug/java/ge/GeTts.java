// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package ge;

import android.app.Activity;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.media.AudioManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.speech.tts.TextToSpeech;
import android.speech.tts.UtteranceProgressListener;
import android.util.Log;

import java.util.Locale;

/**
 * Development-only text-to-speech for ge::tts (src/tts_android.cpp): the
 * device's own engine through android.speech.tts.TextToSpeech, with no keys
 * and no network. Review mode reads a game's review checklist aloud with it.
 *
 * This class lives in the debug source set, so a release build has no speech
 * code; tools/check_android_release_clean.py fails a release artifact that
 * carries it. The engine is bound the first time something is said, never at
 * launch.
 *
 * Native code polls report(); nothing calls back into it.
 */
public final class GeTts {
    private GeTts() {}

    private static final String TAG = "ge.review.tts";

    // Utterance states, as src/tts_platform.h names them.
    private static final int WAITING = 0, SPEAKING = 1, FINISHED = 2, FAILED = 3, STOPPED = 4;

    private static final Object LOCK = new Object();
    private static final Handler MAIN = new Handler(Looper.getMainLooper());

    // Guarded by LOCK.
    private static TextToSpeech engine;
    private static int engineState;      // 0 none, 1 binding, 2 ready, 3 failed
    private static String engineError = "";
    private static long utterance;
    private static int state;
    private static String error = "";
    private static String waitingText;   // said once the engine is ready
    private static AudioManager audio;

    /** Speak text as utterance id, replacing whatever was being spoken. */
    public static void say(Activity activity, String text, long id) {
        final Context app = activity.getApplicationContext();
        synchronized (LOCK) {
            utterance = id;
            state = WAITING;
            error = "";
            waitingText = null;
            if ((activity.getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) == 0) {
                state = FAILED;
                error = "not a development build";
                return;
            }
            if (audio == null) audio = (AudioManager) app.getSystemService(Context.AUDIO_SERVICE);
            Log.i(TAG, "say " + id + ": " + text);
            if (engineState == 3) {
                state = FAILED;
                error = engineError;
                return;
            }
            if (engineState != 2) {
                waitingText = text;
                if (engineState == 0) {
                    engineState = 1;
                    MAIN.post(() -> bind(app));
                }
                return;
            }
        }
        MAIN.post(() -> speak(text, id));
    }

    public static void stop() {
        final TextToSpeech tts;
        synchronized (LOCK) {
            waitingText = null;
            if (state == WAITING || state == SPEAKING) state = STOPPED;
            tts = engineState == 2 ? engine : null;
        }
        if (tts != null) MAIN.post(tts::stop);
    }

    /** "utterance state volumeZero error": what src/tts_android.cpp reads. */
    public static String report() {
        synchronized (LOCK) {
            boolean zero = false;
            try {
                zero = audio != null && audio.getStreamVolume(AudioManager.STREAM_MUSIC) == 0;
            } catch (RuntimeException e) {
                // Not knowable: say nothing about the volume.
            }
            return utterance + " " + state + " " + (zero ? 1 : 0) + " " + error;
        }
    }

    private static void bind(Context app) {
        final TextToSpeech[] made = new TextToSpeech[1];
        try {
            made[0] = new TextToSpeech(app, status -> ready(made[0], status));
        } catch (RuntimeException e) {
            fail("no speech engine");
        }
    }

    private static void ready(TextToSpeech tts, int status) {
        if (status != TextToSpeech.SUCCESS || tts == null) {
            fail("no speech engine");
            return;
        }
        int lang;
        try {
            lang = tts.setLanguage(Locale.US);
            if (lang == TextToSpeech.LANG_MISSING_DATA || lang == TextToSpeech.LANG_NOT_SUPPORTED) {
                lang = tts.setLanguage(Locale.ENGLISH);
            }
        } catch (RuntimeException e) {
            lang = TextToSpeech.LANG_NOT_SUPPORTED;
        }
        if (lang == TextToSpeech.LANG_MISSING_DATA || lang == TextToSpeech.LANG_NOT_SUPPORTED) {
            fail("no English voice");
            return;
        }
        tts.setOnUtteranceProgressListener(new UtteranceProgressListener() {
            @Override public void onStart(String id) { mark(id, SPEAKING, ""); }
            @Override public void onDone(String id) { mark(id, FINISHED, ""); }
            @Override public void onStop(String id, boolean interrupted) { mark(id, STOPPED, ""); }
            @Override public void onError(String id) { mark(id, FAILED, "the speech engine failed"); }
            @Override public void onError(String id, int code) {
                mark(id, FAILED, "the speech engine failed (" + code + ")");
            }
        });
        final String text;
        final long id;
        synchronized (LOCK) {
            engine = tts;
            engineState = 2;
            text = waitingText;
            waitingText = null;
            id = utterance;
        }
        Log.i(TAG, "engine ready: " + tts.getDefaultEngine());
        if (text != null) speak(text, id);
    }

    private static void speak(String text, long id) {
        final TextToSpeech tts;
        synchronized (LOCK) {
            if (utterance != id || state != WAITING) return;  // replaced or stopped meanwhile
            tts = engine;
        }
        int r;
        try {
            r = tts.speak(text, TextToSpeech.QUEUE_FLUSH, new Bundle(), Long.toString(id));
        } catch (RuntimeException e) {
            r = TextToSpeech.ERROR;
        }
        if (r != TextToSpeech.SUCCESS) mark(Long.toString(id), FAILED, "the speech engine refused the text");
    }

    private static void mark(String id, int to, String why) {
        synchronized (LOCK) {
            if (!Long.toString(utterance).equals(id)) return;
            // A stop the app asked for is final; the engine's later onDone
            // or onStop for the same utterance does not undo it.
            if (state == STOPPED || state == FAILED || state == FINISHED) return;
            state = to;
            error = why;
        }
        Log.i(TAG, "utterance " + id + " -> " + to + (why.isEmpty() ? "" : " (" + why + ")"));
    }

    private static void fail(String why) {
        synchronized (LOCK) {
            engineState = 3;
            engineError = why;
            waitingText = null;
            state = FAILED;
            error = why;
        }
        Log.w(TAG, "cannot speak: " + why);
    }
}
