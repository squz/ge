// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Host stand-in for the Android class of the same name, only as much of it as
// tools/GeCommandEarsTest.java needs. Never packaged in an app.

package android.util;

public final class Log {
    public static int w(String tag, String message) { return 0; }
    public static int w(String tag, String message, Throwable problem) { return 0; }
}
