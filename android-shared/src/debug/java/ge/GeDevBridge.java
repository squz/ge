// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package ge;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;

import java.io.File;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.concurrent.atomic.AtomicBoolean;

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
 * only to the baked dial-in spyder. Beside the address it carries that
 * spyder's public key (ge_spyder_key), which whatever answers must prove it
 * holds the other half of before the app serves it anything
 * (src/peer_proof.h).
 *
 * GeActivity is exported (it is the launcher), so any app on the phone can
 * start it with extras: GeLaunchEnv.filter is the single gate those extras
 * pass, and engine-owned variables never come from it.
 */
public final class GeDevBridge {
    private GeDevBridge() {}

    private static final String TAG = "ge";

    /**
     * Launch extras are applied once per process. The environment is
     * process-wide, but apply() runs for every activity creation, and after a
     * configuration change Android recreates the activity with whatever
     * intent onNewIntent last stored (setIntent), which can be another app's
     * or an old one: re-reading it would re-apply or replace the first
     * launch's environment.
     */
    private static final AtomicBoolean LAUNCH_APPLIED = new AtomicBoolean();

    /**
     * Whether this process was started by adb's shell (spyder, a person at
     * adb): the launch extras were honoured. A lab run is not at the screen
     * to answer a permission dialog.
     */
    private static volatile boolean launchedFromShell;

    public static void apply(Activity activity) {
        // Defence in depth: a debug source set compiled into a build that is
        // not debuggable still does nothing.
        if ((activity.getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) == 0) return;
        if (GeLaunchEnv.claimOnce(LAUNCH_APPLIED)) {
            Intent intent = activity.getIntent();
            // The update's own reopen is the one launch that does not come
            // from the shell: it proves itself with a token only this app can
            // read, and may carry the mute the run had.
            String reopenMuted = GeDevUpdate.consumeReopen(activity, intent);
            // Launch extras first, through the one gate (GeLaunchEnv), so that
            // even were a name to slip past it the engine's own value lands last.
            for (Map.Entry<String, String> e : launchEnv(activity, intent).entrySet()) {
                SDLActivity.nativeSetenv(e.getKey(), e.getValue());
            }
            if (reopenMuted != null) SDLActivity.nativeSetenv("GE_AUDIO_MUTED", reopenMuted);
        }
        SDLActivity.nativeSetenv("GE_BUNDLE_ID", activity.getPackageName());
        SDLActivity.nativeSetenv("GE_DEVICE_MODEL", Build.MODEL);
        SDLActivity.nativeSetenv("GE_DEVICE_MANUFACTURER", Build.MANUFACTURER);
        int dial = activity.getResources().getIdentifier("ge_spyder_dial", "string", activity.getPackageName());
        if (dial != 0) SDLActivity.nativeSetenv("SPYDER_DIAL", activity.getString(dial));
        int key = activity.getResources().getIdentifier("ge_spyder_key", "string", activity.getPackageName());
        if (key != 0) SDLActivity.nativeSetenv("SPYDER_KEY", activity.getString(key));
        attachDevUpdate(activity);
    }

    /**
     * Reads the launch Intent's extras into a map for GeLaunchEnv.filter, the
     * one rule for which of them become environment variables, and records
     * the launch id so a relaunch of the same intent is recognised.
     */
    static Map<String, String> launchEnv(Activity activity, Intent intent) {
        Bundle extras = intent == null ? null : intent.getExtras();
        Map<String, Object> raw = new LinkedHashMap<>();
        if (extras != null) {
            try {
                for (String key : extras.keySet()) {  // unparcels; a hostile parcel can throw
                    if (GeDevUpdate.REOPEN_EXTRA.equals(key)) continue;  // consumed above, not an env var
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
        boolean overridden = false;
        try {
            overridden = intent != null && (intent.hasExtra(Intent.EXTRA_REFERRER)
                    || intent.hasExtra(Intent.EXTRA_REFERRER_NAME));
        } catch (RuntimeException e) {
            overridden = true;
        }
        String referrer = null;
        try {
            Uri r = activity.getReferrer();
            if (r != null && "android-app".equals(r.getScheme())) referrer = r.getAuthority();
        } catch (RuntimeException e) {
            Log.w(TAG, "cannot tell who launched this", e);
        }
        boolean trusted = GeLaunchEnv.trustedLauncher(referrer, overridden, Build.VERSION.SDK_INT);
        launchedFromShell = trusted;
        if (Build.VERSION.SDK_INT < GeLaunchEnv.MIN_REFERRER_SDK) {
            // Logged once: this runs once per process.
            Log.w(TAG, "API " + Build.VERSION.SDK_INT + " < " + GeLaunchEnv.MIN_REFERRER_SDK
                    + ": the launcher cannot be trusted, so no launch extra is honoured (" + raw.size()
                    + " ignored); lab launch channels and env need API " + GeLaunchEnv.MIN_REFERRER_SDK + "+");
        } else {
            Log.i(TAG, "launched by " + referrer + (overridden ? " (referrer supplied by the caller)" : "")
                    + " with " + raw.size() + " extra(s): " + (trusted ? "extras honoured" : "extras ignored"));
        }
        File seen = new File(activity.getFilesDir(), "ge-launch-id");
        String last = GeDevUpdate.read(seen.getPath()).trim();
        Map<String, String> env = GeLaunchEnv.filter(raw, trusted, last.isEmpty() ? null : last,
                why -> Log.w(TAG, why));
        String id = GeLaunchEnv.launchId(raw);
        if (trusted && id != null && !id.equals(last)) GeDevUpdate.write(seen.getPath(), id);
        return env;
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
            String dir = GeDevUpdate.attach(activity, launchedFromShell);
            if (dir != null) SDLActivity.nativeSetenv("GE_UPDATE_DIR", dir);
        } catch (Exception e) {
            Log.w("ge.devupdate", "self-updater unavailable", e);
        }
    }
}
