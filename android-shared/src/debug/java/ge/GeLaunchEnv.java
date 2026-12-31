// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package ge;

import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.Consumer;
import java.util.regex.Pattern;

/**
 * The one rule for which launch-Intent extras a development build turns into
 * process environment variables (ge.GeDevBridge applies it). Plain Java, so
 * tools/GeLaunchEnvTest.java checks it on the host.
 *
 * <p>GeActivity is exported: any app on the phone can start it with extras.
 * Two gates, in order:
 *
 * <ol>
 * <li><b>Who launched it.</b> Extras are honoured only when the system says
 * the launch came from {@code com.android.shell}: spyder's {@code am start
 * --es}, or a person at adb. Any other app's launch loses every extra, so no
 * app can aim the app channel at its own listener ({@code
 * SPYDER_APP_CHANNEL}), switch the store backend ({@code GE_IAP_MODE}) or set
 * anything else. A denylist of names alone cannot make that safe: the next
 * variable a library reads is always one it does not list. Below API
 * {@link #MIN_REFERRER_SDK} the referrer is not trustworthy (an app could
 * spoof the shell as the caller), so a device older than that honours no
 * launch extra at all; lab devices that old get no launch channel or env.</li>
 * <li><b>Which names.</b> Of the extras from the shell: only String ones
 * whose name is an upper-case identifier, not engine-owned and not reserved,
 * with a bounded value and no NUL.</li>
 * </ol>
 *
 * <p>The extras that belong to one launch ({@link #LAUNCH_SCOPED}) are
 * dropped when the launch is a repeat: spyder stamps each launch with a fresh
 * {@code SPYDER_LAUNCH_ID}, and Android relaunches a task whose process died
 * with its original intent, so the same id coming back means the run it
 * belonged to is over.
 *
 * <p>Extras are applied once per process ({@link #claimOnce}): the
 * environment is process-wide, and after a configuration change Android
 * recreates the activity with whatever intent {@code onNewIntent} last
 * stored, which may be another app's.
 */
final class GeLaunchEnv {
    private GeLaunchEnv() {}

    /**
     * Variables the engine sets from what the build itself is: identity, the
     * baked dial-in address and the key of the spyder there, the
     * self-updater's state. No launch extra sets one, so another app cannot point the updater at another directory,
     * claim another versionCode, or move the spyder the updater talks to.
     */
    static final Set<String> ENGINE_OWNED = Collections.unmodifiableSet(new HashSet<>(Arrays.asList(
            "GE_BUNDLE_ID", "GE_DEVICE_MODEL", "GE_DEVICE_MANUFACTURER",
            "GE_VERSION_CODE", "GE_UPDATE_DIR", "SPYDER_DIAL", "SPYDER_KEY")));

    /**
     * The launcher that may pass extras: adb's shell, which is how spyder
     * starts an app. Package name as the system reports it (Activity.getReferrer).
     */
    static final String TRUSTED_LAUNCHER = "com.android.shell";

    /**
     * The first API level whose {@code Activity.getReferrer()} the engine
     * trusts to name the real caller. Below it, no launch extra is honoured.
     */
    static final int MIN_REFERRER_SDK = 30;

    /**
     * True the first time it is called with this flag, false after: the
     * once-per-process guard for applying launch extras.
     */
    static boolean claimOnce(AtomicBoolean applied) {
        return applied.compareAndSet(false, true);
    }

    /** Spyder's per-launch stamp; a launch seen twice is a relaunch. */
    static final String LAUNCH_ID = "SPYDER_LAUNCH_ID";

    /**
     * What belongs to the run one launch started: the channel it was told to
     * dial and the mute it asked for. A relaunch of the same intent does not
     * start that run again.
     */
    static final Set<String> LAUNCH_SCOPED = Collections.unmodifiableSet(new HashSet<>(Arrays.asList(
            "SPYDER_APP_CHANNEL", "SPYDER_APP_CHANNEL_TOKEN", "GE_AUDIO_MUTED")));

    /**
     * The dynamic loader's, the runtime's, the shell's own, and the
     * graphics/window libraries' (SDL_ hints, Vulkan layer and ICD paths, EGL
     * platform selection can all load or redirect code).
     */
    private static final String[] RESERVED_PREFIXES = {
        "LD_", "ANDROID_", "DEX2OAT", "JAVA_", "SDL_", "VK_", "EGL_"};
    private static final Set<String> RESERVED = Collections.unmodifiableSet(new HashSet<>(Arrays.asList(
            "PATH", "HOME", "TMPDIR", "SHELL", "USER", "CLASSPATH", "BOOTCLASSPATH",
            "SYSTEMSERVERCLASSPATH", "EXTERNAL_STORAGE", "ASEC_MOUNTPOINT")));

    private static final Pattern NAME = Pattern.compile("[A-Z][A-Z0-9_]{0,63}");
    static final int MAX_VALUE = 4096;
    static final int MAX_EXTRAS = 64;

    /** Whether a launch from this package may pass extras at all. */
    static boolean trustedLauncher(String referrerPackage, boolean referrerOverridden, int sdkInt) {
        if (sdkInt < MIN_REFERRER_SDK) return false;
        // An EXTRA_REFERRER the caller supplied replaces the system's answer
        // in Activity.getReferrer(), so its presence is itself the refusal.
        return !referrerOverridden && TRUSTED_LAUNCHER.equals(referrerPackage);
    }

    /** The launch id of these extras, or null. */
    static String launchId(Map<String, Object> extras) {
        Object v = extras.get(LAUNCH_ID);
        return v instanceof String && !((String) v).isEmpty() && ((String) v).length() <= 128 ? (String) v : null;
    }

    /**
     * The extras that may become variables, in order; each one dropped is
     * reported. {@code trusted}: the launcher passed {@link #trustedLauncher}.
     * {@code lastLaunchId}: the id of the launch this build last served, or null.
     */
    static Map<String, String> filter(Map<String, Object> extras, boolean trusted,
                                      String lastLaunchId, Consumer<String> report) {
        Map<String, String> out = new LinkedHashMap<>();
        if (!trusted) {
            if (!extras.isEmpty()) {
                report.accept(extras.size() + " launch extra(s) ignored: the launch did not come from "
                        + TRUSTED_LAUNCHER);
            }
            return out;
        }
        final String id = launchId(extras);
        final boolean repeat = id != null && id.equals(lastLaunchId);
        for (Map.Entry<String, Object> e : extras.entrySet()) {
            if (repeat && LAUNCH_SCOPED.contains(e.getKey())) {
                report.accept("launch extra " + e.getKey() + " ignored: launch " + id
                        + " already ran (a relaunch of its task)");
                continue;
            }
            String why = refusal(e.getKey(), e.getValue());
            if (why != null) {
                report.accept("launch extra " + printable(e.getKey()) + " ignored: " + why);
                continue;
            }
            if (out.size() >= MAX_EXTRAS) {
                report.accept("more than " + MAX_EXTRAS + " launch extras; the rest ignored");
                break;
            }
            out.put(e.getKey(), (String) e.getValue());
        }
        return out;
    }

    /** Why a launch extra may not become a variable, or null when it may. */
    static String refusal(String key, Object value) {
        if (key == null || !NAME.matcher(key).matches()) return "not an upper-case variable name";
        if (ENGINE_OWNED.contains(key)) return "set by the engine, never by a launch";
        if (RESERVED.contains(key)) return "reserved";
        for (String p : RESERVED_PREFIXES) {
            if (key.startsWith(p)) return "reserved";
        }
        if (!(value instanceof String)) return "not a string extra";
        String v = (String) value;
        if (v.length() > MAX_VALUE) return "value longer than " + MAX_VALUE;
        if (v.indexOf('\0') >= 0) return "value contains NUL";
        return null;
    }

    private static String printable(String key) {
        if (key == null) return "(null)";
        String k = key.length() > 64 ? key.substring(0, 64) + "..." : key;
        return k.replaceAll("[^\\x20-\\x7e]", "?");
    }
}
