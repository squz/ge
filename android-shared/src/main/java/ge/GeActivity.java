// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Canonical Android Activity for ge consumers.
//
// Apps reference ge.GeActivity directly from their AndroidManifest.xml
// (android:name="ge.GeActivity"); no per-app subclass is required.
// Gradle source-includes this file from the engine submodule via
// sourceSets.main.java.srcDirs, so the Activity bumps in lockstep with
// the engine and consumer apps inherit new engine-side hooks (sensor
// listeners, lifecycle callbacks, future plumbing) just by updating
// the ge submodule pointer — no Java drift.
//
// Contains:
//   * getLibraries() — returns {"SDL3", "main"}; ge always builds the
//     consumer app's native code as libmain.so.
//   * Display-cutout insets — drives Context::drawSafeRect via JNI to
//     getDisplayCutoutInsets().
//   * Immersive mode — applyImmersive() called from native when
//     SessionHostConfig.immersive is set.
//   * Sensor-fused attitude — registers TYPE_GAME_ROTATION_VECTOR
//     while resumed, exposes the latest quaternion via getAttitude()
//     for the parallax pipeline.
//   * Foldables (🎯T227) — runtime orientation locks
//     (requestOrientationLock, from Context::requestOrientation) and the
//     hinge, via ge.GeWindowLayout when the app builds it (see
//     android-shared/src/window/java and AGENTS.md "Foldables").
//
// Apps that genuinely need to customise Activity behaviour subclass
// GeActivity; the supported default is zero-customisation.
package ge;

import android.app.Activity;
import android.content.ComponentCallbacks2;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.graphics.Insets;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.os.Build;
import android.os.Bundle;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.window.OnBackInvokedDispatcher;

import org.libsdl.app.SDLActivity;

import java.lang.reflect.Method;

public class GeActivity extends SDLActivity implements SensorEventListener {
    @Override
    protected String[] getLibraries() {
        return new String[]{"SDL3", "main"};
    }

    // Display-cutout-only insets (left, right, top, bottom in pixels),
    // updated by an OnApplyWindowInsetsListener attached in onCreate.
    // Read by native (CutoutInsets_android.cpp) so the engine can
    // distinguish drawSafeRect (cutouts only) from uiSafeRect (full
    // input-safe). Volatile because Java updates on the UI thread and
    // native reads on the game thread.
    private volatile int[] cutoutInsets = new int[]{0, 0, 0, 0};

    // UI-safe insets (left, right, top, bottom in pixels): system bars,
    // display cutout, tappable elements and mandatory system gestures.
    // Deliberately excludes the optional systemGestures zones — the
    // left/right back-swipe strips of gesture navigation — which only
    // conflict with swipes, not taps. SDL's safe area unions those in,
    // shrinking uiSafeRect ~30 dp a side on gesture-nav phones only.
    // null until the first insets pass (API 30+); native then falls
    // back to SDL's safe area.
    private volatile int[] uiSafeInsets = null;

    // System-gesture zones (left, right, top, bottom in pixels):
    // systemGestures (the back strips and the home strip of gesture
    // navigation) unioned with mandatorySystemGestures. Native
    // (render/SystemEdgeGuard.h) never lets a touch that starts there
    // become a game drag. null until the first insets pass (API 30+).
    private volatile int[] systemGestureInsets = null;

    // Immersive as the app asked for it, and whether navigation is by
    // gesture (no tappable navigation bar). UI thread only.
    private boolean immersiveWanted = false;
    private boolean gestureNavigation = false;

    // Latest sensor-fused attitude as a unit quaternion (x, y, z, w),
    // updated by the SensorEventListener and read from native via
    // getAttitude() for the parallax pipeline. Identity until the
    // first onSensorChanged fires.
    private volatile float[] attitude = new float[]{0f, 0f, 0f, 1f};
    private SensorManager sensorManager;
    private Sensor gameRotationVector;

    // 🎯T227: ge.GeWindowLayout (Jetpack WindowManager) lives in a separate
    // source set that needs the androidx.window dependency; apps made from
    // ge's template build it. Looked up by reflection so an app without it
    // still compiles and simply reports no hinge.
    private Object windowLayout;
    private Method windowLayoutStop;

    // 🎯T43: Android audio focus. Requested in onResume, abandoned in onPause.
    // Changes are forwarded to native via nativeOnAudioFocusChange.
    private AudioManager audioManager;
    private AudioFocusRequest audioFocusRequest;
    private AudioManager.OnAudioFocusChangeListener audioFocusListener;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // A recreated activity still holds the intent that first opened it.
        // Queue its link only once.
        if (savedInstanceState == null) queueLink(getIntent());
        // 🎯T119: bridge spyder's launch-Intent string-extras into the process
        // environment before the native main thread reads getenv(). Must run
        // after super.onCreate (native libs loaded → nativeSetenv resolvable)
        // and before SDL starts the native thread.
        passLaunchEnv();
        reportDisplaySize();  // 🎯T227
        getWindow().getDecorView().setOnApplyWindowInsetsListener((v, ins) -> {
            Insets c = ins.getInsets(WindowInsets.Type.displayCutout());
            cutoutInsets = new int[]{c.left, c.right, c.top, c.bottom};
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                Insets u = ins.getInsets(WindowInsets.Type.systemBars()
                        | WindowInsets.Type.displayCutout()
                        | WindowInsets.Type.tappableElement()
                        | WindowInsets.Type.mandatorySystemGestures());
                uiSafeInsets = new int[]{u.left, u.right, u.top, u.bottom};
                Insets g = ins.getInsets(WindowInsets.Type.systemGestures()
                        | WindowInsets.Type.mandatorySystemGestures());
                systemGestureInsets = new int[]{g.left, g.right, g.top, g.bottom};
                // Gesture navigation: a navigation bar exists but nothing in
                // it is tappable (3-button navigation's is).
                Insets nav = ins.getInsetsIgnoringVisibility(
                        WindowInsets.Type.navigationBars());
                Insets tap = ins.getInsetsIgnoringVisibility(
                        WindowInsets.Type.tappableElement());
                boolean gestures = isGestureNavigation(nav, tap);
                if (gestures != gestureNavigation) {
                    android.util.Log.i("ge", "navigation: " + (gestures ? "gestures" : "buttons")
                        + "; system-gesture insets l/r/t/b " + g.left + "/" + g.right
                        + "/" + g.top + "/" + g.bottom);
                    gestureNavigation = gestures;
                    if (immersiveWanted) applySystemBars();
                }
            }
            return ins;
        });
        sensorManager = (SensorManager) getSystemService(Context.SENSOR_SERVICE);
        gameRotationVector = sensorManager == null ? null
            : sensorManager.getDefaultSensor(Sensor.TYPE_GAME_ROTATION_VECTOR);

        // 🎯T43: set up the audio focus listener once. The actual
        // requestAudioFocus / abandonAudioFocus cycle happens in
        // onResume / onPause so we don't hold focus while backgrounded.
        audioManager = (AudioManager) getSystemService(Context.AUDIO_SERVICE);
        audioFocusListener = focusChange -> nativeOnAudioFocusChange(focusChange);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            audioFocusRequest = new AudioFocusRequest.Builder(
                    AudioManager.AUDIOFOCUS_GAIN)
                .setAudioAttributes(new AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_GAME)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                    .build())
                .setOnAudioFocusChangeListener(audioFocusListener)
                .build();
        }

        // 🎯T44: takes every Back that Android delivers as a callback; see
        // handleBack.
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                OnBackInvokedDispatcher.PRIORITY_DEFAULT,
                () -> handleBack("callback"));
        }
        logCaller(getIntent());
    }

    // 🎯T227: hinge tracking runs while the activity is visible, as Jetpack
    // WindowManager recommends (onStart / onStop).
    @Override
    protected void onStart() {
        super.onStart();
        if (windowLayout != null) return;
        try {
            Class<?> c = Class.forName("ge.GeWindowLayout");
            windowLayout = c.getMethod("start", GeActivity.class).invoke(null, this);
            windowLayoutStop = c.getMethod("stop");
        } catch (ClassNotFoundException e) {
            android.util.Log.i("ge", "GeWindowLayout not built (no androidx.window): "
                + "Context::fold() stays None");
        } catch (Exception e) {
            android.util.Log.w("ge", "GeWindowLayout failed to start", e);
        }
    }

    @Override
    protected void onStop() {
        if (windowLayout != null && windowLayoutStop != null) {
            try {
                windowLayoutStop.invoke(windowLayout);
            } catch (Exception e) {
                android.util.Log.w("ge", "GeWindowLayout failed to stop", e);
            }
        }
        windowLayout = null;
        windowLayoutStop = null;
        super.onStop();
    }

    // 🎯T227: a fold, rotation or move to another screen arrives here (the
    // manifest's configChanges keep the activity alive); tell native how big
    // the current screen is so deviceClass follows the screen, not the
    // app's (possibly letterboxed) window.
    @Override
    public void onConfigurationChanged(android.content.res.Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        reportDisplaySize();
    }

    private void reportDisplaySize() {
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                android.graphics.Rect b =
                    getWindowManager().getMaximumWindowMetrics().getBounds();
                nativeOnDisplaySize(b.width(), b.height());
            } else {
                android.graphics.Point p = new android.graphics.Point();
                //noinspection deprecation
                getWindowManager().getDefaultDisplay().getRealSize(p);
                nativeOnDisplaySize(p.x, p.y);
            }
        } catch (UnsatisfiedLinkError e) {
            // Native library not loaded yet (SDL failed early); nothing to tell.
        }
    }

    // 🎯T231: the display's rotation from its natural orientation
    // (Surface.ROTATION_0..270 as 0..3), which is what sensor axes are
    // relative to. ge frames the accelerometer by it, not by SDL's
    // orientation (which folds in the natural orientation, read once at
    // startup — stale after a foldable unfolds). -1 when unknown.
    public int getDisplayRotation() {
        try {
            android.view.Display d = Build.VERSION.SDK_INT >= Build.VERSION_CODES.R
                ? getDisplay()
                : getWindowManager().getDefaultDisplay();
            return d != null ? d.getRotation() : -1;
        } catch (RuntimeException e) {
            return -1;
        }
    }

    // 🎯T227: Context::requestOrientation. `wire` is a wire::kOrientation*
    // value (SDL_DisplayOrientation numbering; 0xFE any landscape; 0 no
    // lock), mapped the way SDL maps its orientation hint so a runtime lock
    // matches the launch one. On a screen at least 600dp wide Android 16+
    // ignores this for apps that are not games (android:appCategory="game"
    // is in ge's manifest template).
    private int screenShapeOrientation() {
        int w = 0, h = 0;
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                android.graphics.Rect b = getWindowManager().getMaximumWindowMetrics().getBounds();
                w = b.width();
                h = b.height();
            } else {
                android.graphics.Point p = new android.graphics.Point();
                //noinspection deprecation
                getWindowManager().getDefaultDisplay().getRealSize(p);
                w = p.x;
                h = p.y;
            }
        } catch (RuntimeException e) {
            return ActivityInfo.SCREEN_ORIENTATION_LOCKED;
        }
        if (w > h) return ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE;
        if (h > w) return ActivityInfo.SCREEN_ORIENTATION_USER_PORTRAIT;
        return ActivityInfo.SCREEN_ORIENTATION_LOCKED;
    }

    public void requestOrientationLock(final int wire) {
        final int req;
        switch (wire) {
            case 1:    req = ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE; break;
            case 2:    req = ActivityInfo.SCREEN_ORIENTATION_REVERSE_LANDSCAPE; break;
            case 3:    req = ActivityInfo.SCREEN_ORIENTATION_PORTRAIT; break;
            case 4:    req = ActivityInfo.SCREEN_ORIENTATION_REVERSE_PORTRAIT; break;
            case 0xFE: req = ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE; break;
            // 🎯T231 ge::detail::kOrientationLockCurrent
            // (LargeScreenOrientation::Rotate on a large screen): keep the
            // screen the shape it is. SCREEN_ORIENTATION_LOCKED would mean
            // the app's current orientation, which for a game launched
            // letterboxed is the letterbox; ask for the screen's own shape
            // instead. USER_* still lets it flip 180°, never a quarter, so
            // the player can turn the device and ge turns the frame.
            case 0xFD: req = screenShapeOrientation(); break;
            default:   req = ActivityInfo.SCREEN_ORIENTATION_FULL_USER; break;
        }
        runOnUiThread(() -> setRequestedOrientation(req));
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (sensorManager != null && gameRotationVector != null) {
            sensorManager.registerListener(this, gameRotationVector,
                SensorManager.SENSOR_DELAY_GAME);
        }
        // 🎯T43: request audio focus when coming to the foreground.
        // On success (or if focus is already ours) the listener fires
        // AUDIOFOCUS_GAIN which pumpEvents drains on the game thread.
        if (audioManager != null) {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                if (audioFocusRequest != null) {
                    audioManager.requestAudioFocus(audioFocusRequest);
                }
            } else {
                //noinspection deprecation
                audioManager.requestAudioFocus(audioFocusListener,
                    AudioManager.STREAM_MUSIC, AudioManager.AUDIOFOCUS_GAIN);
            }
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        if (sensorManager != null) sensorManager.unregisterListener(this);
        // 🎯T43: release audio focus while backgrounded.
        if (audioManager != null) {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                if (audioFocusRequest != null) {
                    audioManager.abandonAudioFocusRequest(audioFocusRequest);
                }
            } else {
                //noinspection deprecation
                audioManager.abandonAudioFocus(audioFocusListener);
            }
        }
    }

    @Override
    public void onSensorChanged(SensorEvent ev) {
        if (ev.sensor.getType() != Sensor.TYPE_GAME_ROTATION_VECTOR) return;
        float qx = ev.values[0], qy = ev.values[1], qz = ev.values[2];
        float qw;
        if (ev.values.length > 3) {
            qw = ev.values[3];
        } else {
            float ss = qx * qx + qy * qy + qz * qz;
            qw = ss < 1f ? (float) Math.sqrt(1f - ss) : 0f;
        }
        attitude = new float[]{qx, qy, qz, qw};
    }

    @Override
    public void onAccuracyChanged(Sensor sensor, int accuracy) { }

    // Called from native (CutoutInsets_android.cpp) each frame to
    // populate Context::drawSafeRect on Android.
    public int[] getDisplayCutoutInsets() { return cutoutInsets; }

    // Called from native (CutoutInsets_android.cpp) to populate
    // Context::uiSafeRect on Android. null = not yet known.
    public int[] getUiSafeInsets() { return uiSafeInsets; }

    // Called from native (CutoutInsets_android.cpp) at each finger down.
    // null = not yet known.
    public int[] getSystemGestureInsets() { return systemGestureInsets; }

    // Called from native (Attitude_android.cpp) each frame to populate
    // Context::parallax(). Returns the current quaternion as a four-
    // element float array (x, y, z, w).
    public float[] getAttitude() { return attitude; }

    // ── System Back (🎯T44) ─────────────────────────────────────────────
    // GeActivity is the only owner of Back. Every Back, by button, gesture or
    // key, becomes one call of handleBack, which gives it to exactly one taker:
    //
    //   the game        RunConfig.onBackPressed, on the game thread. It returns
    //                   false when it has nothing to go back to, and native
    //                   then calls leaveGame.
    //   nobody          while the game starts or shuts down.
    //   SDL             in a game that has no onBackPressed and sets
    //                   SDL_HINT_ANDROID_TRAP_BACK_BUTTON: one
    //                   SDL_SCANCODE_AC_BACK press and release.
    //   leaveGame       otherwise.
    //
    // Android delivers Back in two ways, never both for one press: to the
    // OnBackInvokedCallback registered in onCreate (API 33+ with
    // android:enableOnBackInvokedCallback, the default for apps targeting API
    // 36 on Android 16), or as KEYCODE_BACK to dispatchKeyEvent. SDL's view
    // consumes that key if it gets it, so dispatchKeyEvent keeps it from SDL.

    // nativeOnBackPressed answers: ge::detail::BackPresses::Answer. Its third,
    // Unclaimed (0), is the last two takers above.
    private static final int BACK_QUEUED = 1;
    private static final int BACK_IGNORED = 2;

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        // On some devices a right click arrives as Back from a mouse; SDL drops
        // that one, and the click itself still reaches the game.
        boolean rightClick = event.isFromSource(InputDevice.SOURCE_MOUSE) && !isVRHeadset();
        if (event.getKeyCode() != KeyEvent.KEYCODE_BACK || rightClick) {
            return super.dispatchKeyEvent(event);
        }
        // Straight to Activity.onKeyDown / onKeyUp, past the views. They hold
        // Android's own rules: a held key is one press, a cancelled one is
        // none, and onBackPressed runs on release.
        return event.dispatch(this, getWindow().getDecorView().getKeyDispatcherState(), this);
    }

    @Override
    public void onBackPressed() {
        handleBack("key");
    }

    private void handleBack(String via) {
        if (mBrokenLibraries) {
            finish();  // no native code to ask, and no game to keep
            return;
        }
        int answer = nativeOnBackPressed();
        if (answer == BACK_QUEUED) {
            android.util.Log.i("ge", "back (" + via + "): to the game");
        } else if (answer == BACK_IGNORED) {
            android.util.Log.i("ge", "back (" + via + "): ignored, the game is starting or stopping");
        } else if (nativeGetHintBoolean("SDL_ANDROID_TRAP_BACK_BUTTON", false)) {
            android.util.Log.i("ge", "back (" + via + "): to SDL as a key (trap hint)");
            onNativeKeyDown(KeyEvent.KEYCODE_BACK);
            onNativeKeyUp(KeyEvent.KEYCODE_BACK);
        } else {
            android.util.Log.i("ge", "back (" + via + "): no handler, leaving the game");
            leaveGame();
        }
    }

    // Shows whatever opened the game (the app that launched it, else home) and
    // keeps the game as it is. Also called from native, on the game thread.
    //
    // This needs the game to be the root of its own task, which ge's manifest
    // template ensures with launchMode="singleInstance". In a game that shares
    // its caller's task there is no way to show the caller and keep the game,
    // so it is closed instead: a Back that does nothing is worse.
    public void leaveGame() {
        runOnUiThread(() -> {
            if (moveTaskToBack(false)) {
                android.util.Log.i("ge", "back: left the game");
            } else if (!isTaskRoot()) {
                android.util.Log.w("ge", "back: closed the game, its state is lost: it shares"
                    + " its caller's task (needs launchMode=\"singleInstance\")");
                finish();
            } else {
                // Android refuses while the screen is pinned, and says so itself.
                android.util.Log.w("ge", "back: Android refused to leave the game");
            }
        });
    }

    // Who started or resumed the game: the launching app (getReferrer) and,
    // from Jevons, the place it was opened from (extra "jevons.return_to").
    // The activity is exported and callers choose both, so a release build
    // must not write them to the log.
    private void logCaller(Intent intent) {
        if (!isDebuggable()) return;
        String returnTo = intent == null ? null : intent.getStringExtra("jevons.return_to");
        android.util.Log.i("ge", "opened by " + getReferrer()
            + (returnTo == null ? "" : ", jevons.return_to=" + returnTo));
    }

    private boolean isDebuggable() {
        return (getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0;
    }

    // 🎯T45: OS memory-pressure warning. The native side maps the
    // graded TRIM_MEMORY_* constant onto MemoryPressureLevel and
    // forwards on the next pumpEvents on the game thread.
    @Override
    public void onTrimMemory(int level) {
        super.onTrimMemory(level);
        nativeOnTrimMemory(level);
    }

    // App links (VIEW intents carrying a data URI, such as a Dropship pairing
    // link) wait here until native code drains them on the game thread with
    // takeIncomingLink(). launchMode singleInstance delivers later links to
    // onNewIntent. The queue is bounded so a flood of intents cannot grow it.
    private static final java.util.ArrayDeque<String> incomingLinks = new java.util.ArrayDeque<>();
    private static final int MAX_QUEUED_LINKS = 8;
    // Any other app can send a VIEW intent; no link a game handles is longer.
    private static final int MAX_LINK_CHARS = 2048;

    private static void queueLink(Intent intent) {
        if (intent == null || !Intent.ACTION_VIEW.equals(intent.getAction())) return;
        String link = intent.getDataString();
        if (link == null || link.length() > MAX_LINK_CHARS) return;
        synchronized (incomingLinks) {
            if (incomingLinks.size() < MAX_QUEUED_LINKS) incomingLinks.add(link);
        }
    }

    // Called from native code (ge::dropship::takeIncomingLink). Null when empty.
    public static String takeIncomingLink() {
        synchronized (incomingLinks) {
            return incomingLinks.poll();
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        queueLink(intent);
        logCaller(intent);
    }

    // 🎯T119 / dial-in: development builds bridge spyder's launch extras and
    // baked dial-in address into the process environment. That code is
    // ge.GeDevBridge in the debug source set (android-shared/src/debug/java),
    // so a release build carries none of it; here it is found by name.
    private void passLaunchEnv() {
        if (!isDebuggable()) return;
        try {
            Class.forName("ge.GeDevBridge").getMethod("apply", Activity.class).invoke(null, this);
        } catch (ClassNotFoundException e) {
            // A debuggable build without ge's debug source set: no dev bridge.
        } catch (ReflectiveOperationException e) {
            android.util.Log.w("ge", "dev bridge failed", e);
        }
    }

    // JNI exports live in src/render/DirectRenderHost.mm.
    // All are async-safe — they only touch atomics; the engine
    // dispatches the actual game callback on the game thread next pump.
    private static native int nativeOnBackPressed();
    private static native void nativeOnTrimMemory(int level);
    // 🎯T43: audio focus change forwarded from OnAudioFocusChangeListener.
    // focusChange mirrors AudioManager.AUDIOFOCUS_* constants.
    private static native void nativeOnAudioFocusChange(int focusChange);
    // 🎯T227: hinge report from GeWindowLayout. state: 0 none, 1 flat,
    // 2 half-opened; bounds in window pixels. Package-private for it.
    private static native void nativeOnDisplaySize(int width, int height);
    static native void nativeOnFoldChanged(int state, boolean vertical,
                                           boolean separating, int left,
                                           int top, int right, int bottom);

    // 🎯T63: High-refresh-rate during press.
    // Called from native (RefreshRateBoost_android.cpp) when a pointer
    // press starts or ends. On API 30+ requests max display refresh rate
    // via Surface.setFrameRate so VRR/ProMotion displays stay at high
    // refresh during touch interaction. No-op on API < 30.
    public void setFrameRateBoost(final boolean active) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return;  // API 30+

        // SDL3's main surface view. SDLActivity exposes mSurface (the
        // SurfaceView) as a protected field. We access it via the class
        // hierarchy since SDL's SurfaceHolder gives us the Surface.
        runOnUiThread(() -> {
            try {
                // Get the Surface from the SurfaceView's SurfaceHolder.
                SurfaceHolder holder = mSurface.getHolder();
                if (holder == null) return;
                Surface surface = holder.getSurface();
                if (surface == null || !surface.isValid()) return;

                float targetFps = active
                    ? getDisplay().getMode().getRefreshRate()
                    : 0.0f;
                // FRAME_RATE_COMPATIBILITY_DEFAULT = 0
                surface.setFrameRate(targetFps, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT);
            } catch (Exception e) {
                // Best-effort; VRR boost is a non-critical optimisation.
            }
        });
    }

    // Called from native (Immersive_android.cpp) when the app's
    // SessionHostConfig.immersive flag changes. Must run on UI thread.
    //
    // Immersive hides the status bar always. It hides the navigation bar
    // only under 3-button navigation. Under gesture navigation the bar is
    // only a handle, and hiding it costs the player their home gesture: the
    // first swipe up merely revealed the bar, and its touch panned the game
    // (YourWorld2 on the Pixel Fold, 2026-12-13). So it stays, drawn over
    // the edge-to-edge game with no scrim, and one swipe goes home. The
    // gesture and tappable insets drive uiSafeRect either way.
    public void applyImmersive(final boolean enabled) {
        runOnUiThread(() -> {
            immersiveWanted = enabled;
            applySystemBars();
        });
    }

    // Gesture navigation, from the system's own setting (Settings.Secure
    // "navigation_mode": 0 three-button, 1 two-button, 2 gestural). The
    // insets alone mislead on large screens: the taskbar of a tablet or the
    // Pixel Fold's inner screen is a tappable element even under gesture
    // navigation (seen on the lab Pixel Tablet, 2026-12-14). Insets are the
    // fallback when the setting cannot be read.
    private boolean isGestureNavigation(Insets nav, Insets tap) {
        try {
            int mode = android.provider.Settings.Secure.getInt(
                    getContentResolver(), "navigation_mode", -1);
            if (mode >= 0) return mode == 2;
        } catch (RuntimeException e) {
            // Not readable on this build: fall through to the insets.
        }
        return (nav.left | nav.right | nav.bottom) != 0
                && (tap.left | tap.right | tap.bottom) == 0;
    }

    // SDL's fullscreen window style hides both bars with the legacy
    // SYSTEM_UI_FLAG_HIDE_NAVIGATION, and SDLActivity re-hides them two
    // seconds after any change. Under gesture navigation with immersive on,
    // that would hide the handle again, so put our choice back instead.
    @Override
    public void onSystemUiVisibilityChange(int visibility) {
        if (immersiveWanted && gestureNavigation) {
            //noinspection deprecation
            if ((visibility & android.view.View.SYSTEM_UI_FLAG_HIDE_NAVIGATION) != 0) {
                applySystemBars();
            }
            return;
        }
        super.onSystemUiVisibilityChange(visibility);
    }

    private void applySystemBars() {
        // WindowInsetsController is API 30+ (minSdk is 26).
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return;
        getWindow().setDecorFitsSystemWindows(!immersiveWanted);
        WindowInsetsController c = getWindow().getInsetsController();
        if (c == null) return;
        if (!immersiveWanted) {
            c.show(WindowInsets.Type.systemBars());
            return;
        }
        c.setSystemBarsBehavior(
            WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        c.hide(WindowInsets.Type.statusBars());
        android.util.Log.i("ge", "immersive: navigation bar "
            + (gestureNavigation ? "kept (gesture navigation)" : "hidden"));
        if (gestureNavigation) {
            //noinspection deprecation (still honoured below API 35)
            getWindow().setNavigationBarColor(android.graphics.Color.TRANSPARENT);
            getWindow().setNavigationBarContrastEnforced(false);
            c.show(WindowInsets.Type.navigationBars());
        } else {
            c.hide(WindowInsets.Type.navigationBars());
        }
    }
}
