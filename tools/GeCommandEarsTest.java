// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package ge;

import android.content.Context;
import android.os.Handler;
import android.os.ParcelFileDescriptor;
import android.speech.SpeechRecognizer;

/**
 * Host test of how bursts of speech hand over in the recogniser bridge
 * (android-shared/src/debug/java/ge/GeCommandEars.java), against the stand-ins
 * in tools/android-stubs: the engine's worker thread starts the next burst
 * while the main thread is finishing the last one.
 */
public final class GeCommandEarsTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) {
            failures++;
            System.err.println("FAIL: " + what);
        }
    }

    /** What has been posted to the main thread runs now. */
    private static void main() {
        for (;;) {
            Runnable work;
            synchronized (Handler.QUEUE) {
                work = Handler.QUEUE.poll();
            }
            if (work == null) return;
            run(work);
        }
    }

    private static void run(Runnable work) {
        try {
            work.run();
        } catch (UnsatisfiedLinkError noNativeHalf) {
            // The answer to C++ goes nowhere here; the bridge's own state has changed by then.
        }
    }

    private static int writersStillRunning() throws InterruptedException {
        int left = 0;
        for (Thread t : Thread.getAllStackTraces().keySet()) {
            if (!t.getName().equals("ge-command-ears")) continue;
            t.join(2000);
            if (t.isAlive()) {
                left++;
                t.interrupt();  // so that it does not count against the next case
                t.join(2000);
            }
        }
        return left;
    }

    private static ParcelFileDescriptor.Pipe pipe(int fromLast) {
        return ParcelFileDescriptor.PIPES.get(ParcelFileDescriptor.PIPES.size() - 1 - fromLast);
    }

    public static void main(String[] args) throws Exception {
        final Context context = new Context();
        final String[] phrases = {"next frame"};
        final byte[] audio = {1, 2, 3, 4};

        // The recogniser fails on a burst, and the next one begins while the
        // main thread is still letting the recogniser go.
        check(GeCommandEars.start(context, 1, phrases), "burst 1 starts");
        main();
        SpeechRecognizer.whileDestroying = () -> check(GeCommandEars.start(context, 2, phrases), "burst 2 starts");
        run(() -> SpeechRecognizer.listener.onError(5));
        main();
        GeCommandEars.feed(2, audio);
        GeCommandEars.end(2);
        final ParcelFileDescriptor.Pipe second = pipe(0);
        check(writersStillRunning() == 0, "no writer is left behind when a burst begins during a failure");
        check(second.written.size() == audio.length,
              "the burst that began then gets its audio: " + second.written.size() + " bytes");
        check(second.writeClosed, "and its pipe is closed");
        GeCommandEars.cancel(2);
        main();

        // A burst that was overtaken before the main thread got to it.
        check(GeCommandEars.start(context, 3, phrases), "burst 3 starts");
        check(GeCommandEars.start(context, 4, phrases), "burst 4 starts");
        main();
        GeCommandEars.cancel(4);
        main();
        check(writersStillRunning() == 0, "an overtaken burst's writer ends");
        check(pipe(1).readClosed && pipe(1).writeClosed, "and both ends of its pipe are closed");

        // The ordinary ends.
        check(GeCommandEars.start(context, 5, phrases), "burst 5 starts");
        main();
        GeCommandEars.feed(5, audio);
        GeCommandEars.end(5);
        run(() -> SpeechRecognizer.listener.onResults(null));
        check(GeCommandEars.start(context, 6, phrases), "burst 6 starts");
        GeCommandEars.cancel(6);
        main();
        check(writersStillRunning() == 0, "a finished and a cancelled burst leave no writer");

        if (failures > 0) {
            System.err.println("GeCommandEarsTest: " + failures + " failure(s)");
            System.exit(1);
        }
        System.out.println("GeCommandEarsTest: ok");
    }
}
