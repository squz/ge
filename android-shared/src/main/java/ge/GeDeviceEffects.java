// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Native device effects for ge direct builds on Android (🎯T219.2 /
// 🎯T219.5): haptics and the share chooser. Called from native
// (src/effects_android.cpp) with the SDL activity; no GeActivity changes
// are needed, so subclassed activities get it too. Open-URL and the
// clipboard go through SDL (SDLActivity.openURL / ClipboardManager).
//
// Haptics prefer the Vibrator's predefined effects, which needs
// android.permission.VIBRATE in the app manifest. Without the permission
// or a vibrator they fall back to View.performHapticFeedback, which needs
// neither but follows the user's "touch feedback" setting.
package ge;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.view.HapticFeedbackConstants;
import android.view.View;

public final class GeDeviceEffects {
    private GeDeviceEffects() {}

    // Wire-stable haptic styles (include/ge/Protocol.h kGlassHaptic*).
    private static final int IMPACT_LIGHT = 1;
    private static final int IMPACT_MEDIUM = 2;
    private static final int IMPACT_HEAVY = 3;
    private static final int IMPACT_SOFT = 4;
    private static final int IMPACT_RIGID = 5;
    private static final int NOTIFY_SUCCESS = 6;
    private static final int NOTIFY_WARNING = 7;
    private static final int NOTIFY_ERROR = 8;

    /** Plays one haptic; returns how it was played (for the native log). */
    public static String haptic(final Activity activity, final int style) {
        Vibrator v = null;
        if (Build.VERSION.SDK_INT >= 31) {
            VibratorManager vm = activity.getSystemService(VibratorManager.class);
            if (vm != null) v = vm.getDefaultVibrator();
        } else {
            v = (Vibrator) activity.getSystemService(Context.VIBRATOR_SERVICE);
        }
        if (v != null && v.hasVibrator()) {
            try {
                if (Build.VERSION.SDK_INT >= 29) {
                    int effect;
                    String name;
                    switch (style) {
                        case IMPACT_LIGHT:
                        case IMPACT_SOFT:
                            effect = VibrationEffect.EFFECT_TICK; name = "EFFECT_TICK"; break;
                        case IMPACT_HEAVY:
                        case NOTIFY_ERROR:
                            effect = VibrationEffect.EFFECT_HEAVY_CLICK; name = "EFFECT_HEAVY_CLICK"; break;
                        case NOTIFY_SUCCESS:
                        case NOTIFY_WARNING:
                            effect = VibrationEffect.EFFECT_DOUBLE_CLICK; name = "EFFECT_DOUBLE_CLICK"; break;
                        case IMPACT_MEDIUM:
                        case IMPACT_RIGID:
                            effect = VibrationEffect.EFFECT_CLICK; name = "EFFECT_CLICK"; break;
                        default:
                            effect = VibrationEffect.EFFECT_TICK; name = "EFFECT_TICK"; break;
                    }
                    v.vibrate(VibrationEffect.createPredefined(effect));
                    return "vibrator:" + name;
                }
                final long ms = style == IMPACT_HEAVY ? 40 : 15;
                v.vibrate(VibrationEffect.createOneShot(ms, VibrationEffect.DEFAULT_AMPLITUDE));
                return "vibrator:oneshot-" + ms + "ms";
            } catch (SecurityException e) {
                // No VIBRATE permission: fall through to view feedback.
            }
        }
        final int constant;
        switch (style) {
            case NOTIFY_SUCCESS: constant = Build.VERSION.SDK_INT >= 30
                    ? HapticFeedbackConstants.CONFIRM : HapticFeedbackConstants.VIRTUAL_KEY; break;
            case NOTIFY_ERROR:
            case NOTIFY_WARNING: constant = Build.VERSION.SDK_INT >= 30
                    ? HapticFeedbackConstants.REJECT : HapticFeedbackConstants.LONG_PRESS; break;
            case IMPACT_HEAVY: constant = HapticFeedbackConstants.LONG_PRESS; break;
            default: constant = HapticFeedbackConstants.CLOCK_TICK; break;
        }
        final View decor = activity.getWindow().getDecorView();
        activity.runOnUiThread(() -> decor.performHapticFeedback(constant));
        return v == null || !v.hasVibrator() ? "view-feedback (no vibrator)" : "view-feedback";
    }

    /** Opens the ACTION_SEND chooser with text and/or url. */
    public static boolean share(final Activity activity, final String text, final String url) {
        final String body;
        if (text == null || text.isEmpty()) body = url == null ? "" : url;
        else if (url == null || url.isEmpty()) body = text;
        else body = text + " " + url;
        if (body.isEmpty()) return false;
        activity.runOnUiThread(() -> {
            Intent send = new Intent(Intent.ACTION_SEND);
            send.setType("text/plain");
            send.putExtra(Intent.EXTRA_TEXT, body);
            try {
                activity.startActivity(Intent.createChooser(send, null));
            } catch (RuntimeException e) {
                android.util.Log.w("ge", "share: " + e);
            }
        });
        return true;
    }
}
