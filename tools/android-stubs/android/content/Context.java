// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Host stand-in for the Android class of the same name, only as much of it as
// tools/GeCommandEarsTest.java needs. Never packaged in an app.

package android.content;

public class Context {
    public Context getApplicationContext() { return this; }
    public String getPackageName() { return "test"; }
}
