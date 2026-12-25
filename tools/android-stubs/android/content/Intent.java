// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Host stand-in for the Android class of the same name, only as much of it as
// tools/GeCommandEarsTest.java needs. Never packaged in an app.

package android.content;

public class Intent {
    public Intent(String action) {}
    public Intent putExtra(String name, String value) { return this; }
    public Intent putExtra(String name, boolean value) { return this; }
    public Intent putExtra(String name, int value) { return this; }
    public Intent putExtra(String name, Object value) { return this; }
    public Intent putStringArrayListExtra(String name, java.util.ArrayList<String> value) { return this; }
}
