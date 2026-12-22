// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package ge;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;

import java.util.LinkedHashMap;
import java.util.Map;

import org.libsdl.app.SDLActivity;

/**
 * Development-only process environment for the spyder app channel. This
 * class lives in the debug source set (android-shared/src/debug/java), so a
 * release build has no code that turns launch extras into environment
 * variables; GeActivity finds it by name and does nothing without it.
 * tools/check_android_release_clean.py fails a release artifact that has it.
 *
 * 🎯T119: lift spyder's launch-Intent string-extras (SPYDER_APP_CHANNEL,
 * IAP_MODE, …) into the process environment, so native getenv() sees them on
 * Android the same way iOS receives the process env. spyder switches from
 * `monkey` to `am start --es KEY VALUE` when env is supplied.
 *
 * Dial-in: a debug build made with GE_SPYDER_DIAL carries spyder's address
 * as the generated string resource ge_spyder_dial (ge-dev.init.gradle adds
 * it to the debug build type only). The app then opens its app channel to
 * spyder on every start, no launch needed; a launch's SPYDER_APP_CHANNEL
 * still takes precedence for the app channel, but the self-updater talks
 * only to the baked dial-in spyder.
 *
 * GeActivity is exported (it is the launcher), so any app on the phone can
 * start it with extras: GeLaunchEnv.filter is the single gate those extras
 * pass, and engine-owned variables never come from it.
 */
public final class GeDevBridge {
    private GeDevBridge() {}

    private static final String TAG = "ge";

    public static void apply(Activity activity) {
        // Defence in depth: a debug source set compiled into a build that is
        // not debuggable still does nothing.
        if ((activity.getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) == 0) return;
        // Launch extras first, through the one gate (GeLaunchEnv), so that
        // even were a name to slip past it the engine's own value lands last.
        for (Map.Entry<String, String> e : launchEnv(activity.getIntent()).entrySet()) {
            SDLActivity.nativeSetenv(e.getKey(), e.getValue());
        }
        SDLActivity.nativeSetenv("GE_BUNDLE_ID", activity.getPackageName());
        SDLActivity.nativeSetenv("GE_DEVICE_MODEL", Build.MODEL);
        SDLActivity.nativeSetenv("GE_DEVICE_MANUFACTURER", Build.MANUFACTURER);
        int dial = activity.getResources().getIdentifier("ge_spyder_dial", "string", activity.getPackageName());
        if (dial != 0) SDLActivity.nativeSetenv("SPYDER_DIAL", activity.getString(dial));
        attachDevUpdate(activity);
    }

    /**
     * Reads the launch Intent's extras into a map for GeLaunchEnv.filter, the
     * one rule for which of them become environment variables.
     */
    static Map<String, String> launchEnv(Intent intent) {
        Bundle extras = intent == null ? null : intent.getExtras();
        Map<String, Object> raw = new LinkedHashMap<>();
        if (extras != null) {
            try {
                for (String key : extras.keySet()) {  // unparcels; a hostile parcel can throw
                    Object v;
                    try {
                        v = extras.get(key);
                    } catch (RuntimeException e) {
                        v = null;
                    }
                    raw.put(key, v);
                }
            } catch (RuntimeException e) {
                Log.w(TAG, "launch extras unreadable; none applied", e);
                return new LinkedHashMap<>();
            }
        }
        return GeLaunchEnv.filter(raw, why -> Log.w(TAG, why));
    }

    // 🎯T254 Dev builds update themselves: ge.GeDevUpdate (this source set)
    // returns the directory the native follower (src/devupdate.cpp) caches
    // downloads in, or null when this build cannot install itself; with
    // GE_VERSION_CODE that switches the follower on. Both are engine-owned.
    private static void attachDevUpdate(Activity activity) {
        try {
            PackageInfo self = activity.getPackageManager().getPackageInfo(activity.getPackageName(), 0);
            SDLActivity.nativeSetenv("GE_VERSION_CODE", Long.toString(
                    Build.VERSION.SDK_INT >= 28 ? self.getLongVersionCode() : self.versionCode));
            String dir = GeDevUpdate.attach(activity);
            if (dir != null) SDLActivity.nativeSetenv("GE_UPDATE_DIR", dir);
        } catch (Exception e) {
            Log.w("ge.devupdate", "self-updater unavailable", e);
        }
    }
}
