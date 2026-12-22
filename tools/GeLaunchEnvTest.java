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

    public static void main(String[] args) {
        Map<String, Object> extras = new LinkedHashMap<>();
        extras.put("SPYDER_APP_CHANNEL", "127.0.0.1:4100");
        extras.put("GE_IAP_MODE", "sandbox");
        extras.put("YW_START_MODE", "menu");
        for (String owned : GeLaunchEnv.ENGINE_OWNED) extras.put(owned, "/sdcard/evil");
        extras.put("LD_PRELOAD", "/data/local/tmp/x.so");
        extras.put("ANDROID_ROOT", "/x");
        extras.put("PATH", "/x");
        extras.put("lower_case", "x");
        extras.put("GE-DASH", "x");
        extras.put("", "x");
        extras.put(null, "x");
        extras.put("GE_NUMBER", 5);
        extras.put("GE_NULL", null);
        extras.put("GE_NUL", "a\0b");
        extras.put("GE_HUGE", new String(new char[GeLaunchEnv.MAX_VALUE + 1]).replace('\0', 'x'));
        List<String> reports = new ArrayList<>();
        Map<String, String> env = GeLaunchEnv.filter(extras, reports::add);

        check(env.size() == 3, "only the three ordinary extras pass, got " + env.keySet());
        check("127.0.0.1:4100".equals(env.get("SPYDER_APP_CHANNEL")), "the launch channel passes");
        check("sandbox".equals(env.get("GE_IAP_MODE")), "GE_IAP_MODE passes");
        check("menu".equals(env.get("YW_START_MODE")), "a game's own variable passes");
        for (String owned : GeLaunchEnv.ENGINE_OWNED) check(!env.containsKey(owned), owned + " is engine-owned");
        check(GeLaunchEnv.ENGINE_OWNED.contains("GE_UPDATE_DIR"), "the update dir is engine-owned");
        check(GeLaunchEnv.ENGINE_OWNED.contains("SPYDER_DIAL"), "the dial-in address is engine-owned");
        check(GeLaunchEnv.ENGINE_OWNED.contains("GE_VERSION_CODE"), "the versionCode is engine-owned");
        check(reports.size() == extras.size() - 3, "every dropped extra is reported: " + reports.size());

        Map<String, Object> many = new LinkedHashMap<>();
        for (int i = 0; i < GeLaunchEnv.MAX_EXTRAS + 10; i++) many.put("GE_X" + i, "v");
        check(GeLaunchEnv.filter(many, r -> {}).size() == GeLaunchEnv.MAX_EXTRAS, "extras are bounded");

        if (failures > 0) {
            System.err.println(failures + " failure(s)");
            System.exit(1);
        }
        System.out.println("GeLaunchEnvTest: ok");
    }
}
