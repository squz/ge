// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Host stand-in for the Android class of the same name, only as much of it as
// tools/GeCommandEarsTest.java needs. Never packaged in an app.

package android.os;

/** Posted work waits until the test runs it, as "the main thread". */
public class Handler {
    public static final java.util.ArrayDeque<Runnable> QUEUE = new java.util.ArrayDeque<>();

    public Handler(Looper looper) {}

    public boolean post(Runnable work) {
        synchronized (QUEUE) {
            return QUEUE.add(work);
        }
    }
}
