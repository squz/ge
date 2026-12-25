// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package ge;

import android.content.Context;
import android.content.Intent;
import android.media.AudioFormat;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.speech.RecognitionListener;
import android.speech.RecognizerIntent;
import android.speech.SpeechRecognizer;
import android.util.Log;

import java.io.IOException;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Locale;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.atomic.AtomicReference;

/**
 * The phone's own recogniser for spoken play-test commands (src/commentary_ears.h). A burst of
 * speech the engine's voice detector found is given to the on-device recogniser through a pipe,
 * from before the voice began, and the words so far go back as they are written. Nothing is
 * recorded here and nothing leaves the phone: the recogniser is Android's on-device one or none.
 *
 * <p>Debug source set only, like the rest of commentary: a release build has no such class
 * (tools/check_android_release_clean.py).
 *
 * <p>The approach is Jevons' (WakeEars): the partial words are kept, because a stretch fed from a
 * pipe often closes with an empty final, and a recogniser that failed is made anew.
 */
public final class GeCommandEars {
    private GeCommandEars() {}

    private static final String TAG = "ge.commands";
    private static final int RATE = 16000;
    private static final byte[] END = new byte[0];
    private static final int READINGS = 5;  // how many ways it may take what it heard
    private static final Handler MAIN = new Handler(Looper.getMainLooper());

    /** Main thread only. */
    private static SpeechRecognizer recognizer;
    /**
     * The burst being heard. The engine's thread and the main thread both let
     * one go, so it is only ever taken out by name (compareAndSet): a check
     * and then a clear could take out the next one.
     */
    private static final AtomicReference<Burst> current = new AtomicReference<>();

    /** One burst of speech on its way to the recogniser. */
    private static final class Burst {
        final int id;
        final BlockingQueue<byte[]> frames = new LinkedBlockingQueue<>();
        final ParcelFileDescriptor read, write;

        Burst(int id) throws IOException {
            this.id = id;
            ParcelFileDescriptor[] pipe = ParcelFileDescriptor.createPipe();
            read = pipe[0];
            write = pipe[1];
        }
    }

    /** "" when this phone can hear commands, else why not. */
    static String available(Context context) {
        if (Build.VERSION.SDK_INT < 33) return "needs Android 13";
        if (context == null) return "the app is not on screen";
        return SpeechRecognizer.isOnDeviceRecognitionAvailable(context)
                ? "" : "this phone has no on-device speech recognition";
    }

    static boolean start(Context context, int id, String[] phrases) {
        // Before anything is opened: a context that is going has no application.
        final Context app = context == null ? null : context.getApplicationContext();
        if (app == null) return false;
        final Burst b;
        try {
            b = new Burst(id);
        } catch (IOException noPipe) {
            Log.w(TAG, "no pipe for the recogniser", noPipe);
            return false;
        }
        final Burst old = current.getAndSet(b);
        if (old != null) abandon(old);
        Thread writer = new Thread(() -> {
            try (OutputStream out = new ParcelFileDescriptor.AutoCloseOutputStream(b.write)) {
                for (byte[] f = b.frames.take(); f != END; f = b.frames.take()) out.write(f);
            } catch (IOException | InterruptedException closed) {
                // The recogniser shut its end: it wants no more.
            }
        }, "ge-command-ears");
        writer.setDaemon(true);
        writer.start();
        MAIN.post(() -> listen(app, b, phrases));
        return true;
    }

    private static Burst named(int id) {
        Burst b = current.get();
        return b != null && b.id == id ? b : null;
    }

    static void feed(int id, byte[] pcm) {
        Burst b = named(id);
        if (b != null) b.frames.offer(pcm);
    }

    static void end(int id) {
        Burst b = named(id);
        if (b != null) b.frames.offer(END);
    }

    static void cancel(int id) {
        Burst b = named(id);
        if (b != null && current.compareAndSet(b, null)) abandon(b);
    }

    /** Nothing more is wanted of b, which is no longer the current burst. */
    private static void abandon(Burst b) {
        retire(b);
        MAIN.post(() -> {
            if (recognizer != null) recognizer.cancel();
            close(b);
        });
    }

    /** b's writer ends. */
    private static void retire(Burst b) {
        b.frames.clear();
        b.frames.offer(END);
    }

    private static void close(Burst b) {
        try {
            b.read.close();
        } catch (IOException ignored) {
            // Closed already.
        }
    }

    private static void drop() {
        if (recognizer == null) return;
        try {
            recognizer.destroy();
        } catch (RuntimeException gone) {
            // Its service died first.
        }
        recognizer = null;
    }

    private static void listen(Context context, Burst b, String[] phrases) {
        if (current.get() != b) {
            retire(b);
            close(b);
            return;
        }
        try {
            if (recognizer == null) recognizer = SpeechRecognizer.createOnDeviceSpeechRecognizer(context);
            recognizer.setRecognitionListener(new Answers(b));
            Intent ask = new Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH);
            ask.putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_FREE_FORM);
            ask.putExtra(RecognizerIntent.EXTRA_CALLING_PACKAGE, context.getPackageName());
            ask.putExtra(RecognizerIntent.EXTRA_PARTIAL_RESULTS, true);
            ask.putExtra(RecognizerIntent.EXTRA_MAX_RESULTS, READINGS);
            // The commands are English. A phone set to some English hears its own.
            if (!"en".equals(Locale.getDefault().getLanguage()))
                ask.putExtra(RecognizerIntent.EXTRA_LANGUAGE, "en-US");
            ask.putExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE, b.read);
            ask.putExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE_CHANNEL_COUNT, 1);
            ask.putExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE_ENCODING, AudioFormat.ENCODING_PCM_16BIT);
            ask.putExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE_SAMPLING_RATE, RATE);
            ask.putStringArrayListExtra(RecognizerIntent.EXTRA_BIASING_STRINGS, new ArrayList<>(Arrays.asList(phrases)));
            recognizer.startListening(ask);
        } catch (RuntimeException problem) {
            Log.w(TAG, "the recogniser would not start", problem);
            settle(b, -1, new String[0]);
        }
    }

    /** Main thread: b will hear no more. code: the recogniser's error, or 0 and its last readings. */
    private static void settle(Burst b, int code, String[] last) {
        close(b);
        if (!current.compareAndSet(b, null)) return;  // cancelled: the recogniser is another burst's by now
        retire(b);
        if (code != 0) drop();
        if (code != 0) nativeFailed(b.id, code);
        else nativeWords(b.id, last, true);
    }

    /** What it takes the words to be, the likeliest first. */
    private static String[] readings(Bundle results) {
        ArrayList<String> texts =
                results == null ? null : results.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION);
        ArrayList<String> out = new ArrayList<>();
        if (texts != null) for (String t : texts) if (t != null && !t.trim().isEmpty()) out.add(t.trim());
        return out.toArray(new String[0]);
    }

    private static final class Answers implements RecognitionListener {
        final Burst b;

        Answers(Burst b) {
            this.b = b;
        }

        @Override public void onPartialResults(Bundle partial) {
            String[] words = readings(partial);
            if (current.get() == b && words.length > 0) nativeWords(b.id, words, false);
        }

        @Override public void onResults(Bundle results) {
            settle(b, 0, readings(results));
        }

        @Override public void onError(int error) {
            // Nothing heard is an answer; anything else is a recogniser that refused or broke.
            boolean nothing = error == SpeechRecognizer.ERROR_NO_MATCH
                    || error == SpeechRecognizer.ERROR_SPEECH_TIMEOUT;
            if (!nothing && current.get() == b) Log.w(TAG, "recogniser error " + error);
            settle(b, nothing ? 0 : error, new String[0]);
        }

        @Override public void onReadyForSpeech(Bundle params) {}
        @Override public void onBeginningOfSpeech() {}
        @Override public void onRmsChanged(float rmsdB) {}
        @Override public void onBufferReceived(byte[] buffer) {}
        @Override public void onEndOfSpeech() {}
        @Override public void onEvent(int eventType, Bundle params) {}
    }

    /** Readings of burst id's words so far, the likeliest first; last: there will be no more. */
    private static native void nativeWords(int id, String[] readings, boolean last);

    private static native void nativeFailed(int id, int code);
}
