// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package ge;

import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.Set;
import java.util.function.Consumer;
import java.util.regex.Pattern;

/**
 * The one rule for which launch-Intent extras a development build turns into
 * process environment variables (ge.GeDevBridge applies it). Plain Java, so
 * tools/GeLaunchEnvTest.java checks it on the host.
 *
 * <p>GeActivity is exported: any app on the phone can start it with extras.
 * Only String extras (spyder sends `am start --es KEY VALUE`) whose name is
 * an upper-case identifier, not engine-owned and not reserved, with a bounded
 * value and no NUL, pass.
 */
final class GeLaunchEnv {
    private GeLaunchEnv() {}

    /**
     * Variables the engine sets from what the build itself is: identity, the
     * baked dial-in address, the self-updater's state. No launch extra sets
     * one, so another app cannot point the updater at another directory,
     * claim another versionCode, or move the spyder the updater talks to.
     */
    static final Set<String> ENGINE_OWNED = Collections.unmodifiableSet(new HashSet<>(Arrays.asList(
            "GE_BUNDLE_ID", "GE_DEVICE_MODEL", "GE_DEVICE_MANUFACTURER",
            "GE_VERSION_CODE", "GE_UPDATE_DIR", "SPYDER_DIAL")));

    /** The dynamic loader's, the runtime's and the shell's own. */
    private static final String[] RESERVED_PREFIXES = {"LD_", "ANDROID_", "DEX2OAT", "JAVA_"};
    private static final Set<String> RESERVED = Collections.unmodifiableSet(new HashSet<>(Arrays.asList(
            "PATH", "HOME", "TMPDIR", "SHELL", "USER", "CLASSPATH", "BOOTCLASSPATH",
            "SYSTEMSERVERCLASSPATH", "EXTERNAL_STORAGE", "ASEC_MOUNTPOINT")));

    private static final Pattern NAME = Pattern.compile("[A-Z][A-Z0-9_]{0,63}");
    static final int MAX_VALUE = 4096;
    static final int MAX_EXTRAS = 64;

    /** The extras that may become variables, in order; each one dropped is reported. */
    static Map<String, String> filter(Map<String, Object> extras, Consumer<String> report) {
        Map<String, String> out = new LinkedHashMap<>();
        for (Map.Entry<String, Object> e : extras.entrySet()) {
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
