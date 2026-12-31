// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package ge;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** Host test of the launch-extra gate (android-shared/src/debug/java/ge/GeLaunchEnv.java). */
public final class GeLaunchEnvTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) {
            failures++;
            System.err.println("FAIL: " + what);
        }
    }

    private static Map<String, Object> ordinaryExtras() {
        Map<String, Object> extras = new LinkedHashMap<>();
        extras.put("SPYDER_APP_CHANNEL", "127.0.0.1:4100");
        extras.put("GE_IAP_MODE", "sandbox");
        extras.put("YW_START_MODE", "menu");
        return extras;
    }

    public static void main(String[] args) {
        // ── who launched it ─────────────────────────────────────────────
        check(GeLaunchEnv.trustedLauncher("com.android.shell", false, 34), "adb's shell may pass extras");
        check(!GeLaunchEnv.trustedLauncher("com.android.shell", true, 34),
              "a supplied EXTRA_REFERRER overrides the system's answer, so it is refused");
        check(!GeLaunchEnv.trustedLauncher("com.evil.app", false, 34), "another app may not");
        check(!GeLaunchEnv.trustedLauncher("com.google.android.apps.nexuslauncher", false, 34), "nor the launcher");
        check(!GeLaunchEnv.trustedLauncher(null, false, 34), "an unknown launcher may not");
        check(!GeLaunchEnv.trustedLauncher("com.android.shell.evil", false, 34), "the name is matched whole");

        check(GeLaunchEnv.trustedLauncher("com.android.shell", false, GeLaunchEnv.MIN_REFERRER_SDK),
              "API 30 is the first level whose referrer is trusted");
        check(!GeLaunchEnv.trustedLauncher("com.android.shell", false, GeLaunchEnv.MIN_REFERRER_SDK - 1),
              "below API 30 even the shell's referrer may be spoofed, so no extra is honoured");
        check(!GeLaunchEnv.trustedLauncher("com.android.shell", false, 0), "an unknown SDK level is refused");

        // ── applied once per process ────────────────────────────────────
        java.util.concurrent.atomic.AtomicBoolean applied = new java.util.concurrent.atomic.AtomicBoolean();
        check(GeLaunchEnv.claimOnce(applied), "the first activity of a process applies its launch extras");
        check(!GeLaunchEnv.claimOnce(applied),
              "a configuration-change relaunch (whose intent onNewIntent may have replaced) does not");
        check(!GeLaunchEnv.claimOnce(applied), "nor any later one");

        List<String> untrustedReports = new ArrayList<>();
        Map<String, String> none = GeLaunchEnv.filter(ordinaryExtras(), false, null, untrustedReports::add);
        check(none.isEmpty(), "an untrusted launcher gets no extra at all, got " + none.keySet());
        check(!none.containsKey("SPYDER_APP_CHANNEL"), "an untrusted launcher cannot aim the app channel");
        check(!none.containsKey("GE_IAP_MODE"), "an untrusted launcher cannot switch the store backend");
        check(untrustedReports.size() == 1, "the refusal is reported once: " + untrustedReports);
        check(GeLaunchEnv.filter(new LinkedHashMap<>(), false, null, r -> check(false, "no extras, no report")).isEmpty(),
              "no extras from an untrusted launcher is quiet");

        // ── which names, from the shell ─────────────────────────────────
        Map<String, Object> extras = ordinaryExtras();
        for (String owned : GeLaunchEnv.ENGINE_OWNED) extras.put(owned, "/sdcard/evil");
        extras.put("LD_PRELOAD", "/data/local/tmp/x.so");
        extras.put("ANDROID_ROOT", "/x");
        extras.put("PATH", "/x");
        extras.put("SDL_VIDEODRIVER", "x");
        extras.put("SDL_HINT_X", "x");
        extras.put("VK_LAYER_PATH", "/data/local/tmp");
        extras.put("VK_ICD_FILENAMES", "/data/local/tmp/icd.json");
        extras.put("EGL_PLATFORM", "x");
        extras.put("lower_case", "x");
        extras.put("GE-DASH", "x");
        extras.put("", "x");
        extras.put(null, "x");
        extras.put("GE_NUMBER", 5);
        extras.put("GE_NULL", null);
        extras.put("GE_NUL", "a\0b");
        extras.put("GE_HUGE", new String(new char[GeLaunchEnv.MAX_VALUE + 1]).replace('\0', 'x'));
        List<String> reports = new ArrayList<>();
        Map<String, String> env = GeLaunchEnv.filter(extras, true, null, reports::add);

        check(env.size() == 3, "only the three ordinary extras pass, got " + env.keySet());
        check("127.0.0.1:4100".equals(env.get("SPYDER_APP_CHANNEL")), "the shell's launch channel passes");
        check("sandbox".equals(env.get("GE_IAP_MODE")), "GE_IAP_MODE passes from the shell (spyder's env passthrough)");
        check("menu".equals(env.get("YW_START_MODE")), "a game's own variable passes");
        for (String owned : GeLaunchEnv.ENGINE_OWNED) check(!env.containsKey(owned), owned + " is engine-owned");
        for (String k : new String[] {"SDL_VIDEODRIVER", "SDL_HINT_X", "VK_LAYER_PATH", "VK_ICD_FILENAMES", "EGL_PLATFORM"}) {
            check(!env.containsKey(k), k + " is reserved (SDL_, VK_ and EGL_ redirect what the engine loads)");
        }
        check(GeLaunchEnv.ENGINE_OWNED.contains("GE_UPDATE_DIR"), "the update dir is engine-owned");
        check(GeLaunchEnv.ENGINE_OWNED.contains("SPYDER_DIAL"), "the dial-in address is engine-owned");
        check(GeLaunchEnv.ENGINE_OWNED.contains("SPYDER_KEY"), "the key of the spyder there is engine-owned");
        check(GeLaunchEnv.ENGINE_OWNED.contains("GE_VERSION_CODE"), "the versionCode is engine-owned");
        check(reports.size() == extras.size() - 3, "every dropped extra is reported: " + reports.size());

        // ── a relaunch is not a launch ──────────────────────────────────
        Map<String, Object> launch = ordinaryExtras();
        launch.put("SPYDER_APP_CHANNEL_TOKEN", "fixture");
        launch.put("GE_AUDIO_MUTED", "1");
        launch.put(GeLaunchEnv.LAUNCH_ID, "7f3a");
        List<String> relaunchReports = new ArrayList<>();
        Map<String, String> first = GeLaunchEnv.filter(launch, true, "older", relaunchReports::add);
        check("fixture".equals(first.get("SPYDER_APP_CHANNEL_TOKEN")), "launch key passes");
        check(first.containsKey("SPYDER_APP_CHANNEL") && "1".equals(first.get("GE_AUDIO_MUTED")),
              "a launch with a new id keeps its channel and its mute");
        check(relaunchReports.isEmpty(), "and says nothing");
        Map<String, String> again = GeLaunchEnv.filter(launch, true, "7f3a", relaunchReports::add);
        check(!again.containsKey("SPYDER_APP_CHANNEL"),
              "the same id again is Android relaunching the task: no stale channel to stall on");
        check(!again.containsKey("SPYDER_APP_CHANNEL_TOKEN"), "no stale launch key");
        check(!again.containsKey("GE_AUDIO_MUTED"), "and no stale mute");
        check("sandbox".equals(again.get("GE_IAP_MODE")) && "menu".equals(again.get("YW_START_MODE")),
              "the rest of the launch still applies");
        check(relaunchReports.size() == 3, "each dropped scoped extra is reported: " + relaunchReports);
        Map<String, Object> noId = ordinaryExtras();
        check(GeLaunchEnv.filter(noId, true, "7f3a", r -> {}).containsKey("SPYDER_APP_CHANNEL"),
              "a launch with no id (an older spyder, a person at adb) is never a relaunch");
        check(GeLaunchEnv.launchId(launch) != null && GeLaunchEnv.launchId(noId) == null, "launchId reads the stamp");
        Map<String, Object> badId = new LinkedHashMap<>();
        badId.put(GeLaunchEnv.LAUNCH_ID, 5);
        check(GeLaunchEnv.launchId(badId) == null, "a stamp must be a string");
        // Untrusted: a copied launch id changes nothing, nothing passes.
        check(GeLaunchEnv.filter(launch, false, "other", r -> {}).isEmpty(), "an untrusted launch with an id still gets nothing");

        Map<String, Object> many = new LinkedHashMap<>();
        for (int i = 0; i < GeLaunchEnv.MAX_EXTRAS + 10; i++) many.put("GE_X" + i, "v");
        check(GeLaunchEnv.filter(many, true, null, r -> {}).size() == GeLaunchEnv.MAX_EXTRAS, "extras are bounded");

        if (failures > 0) {
            System.err.println(failures + " failure(s)");
            System.exit(1);
        }
        System.out.println("GeLaunchEnvTest: ok");
    }
}
