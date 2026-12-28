// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// T38: sokol_gfx port. Renders straight into the swap chain via
// SokolContext::beginFrame / endFrame; no offscreen FB, no compose pass.
//
// The pre-T38 implementation kept a tilted-quad compose pass to feed the
// H.264 encoder in headless mode. We're not porting the encoder in this
// pass — the engine now draws one pass per frame and the device's own
// display is the only output target.

#include "DirectRenderHost.h"
#include "../GestureDispatch.h"
#include "AccelSynth.h"
#include "SensorControl.h"
#include <ge/WireSdlEvent.h>
#include "BackPresses.h"
#include "LifecycleInject.h"
#include "ScreenshotBridge.h"

#include "../Attitude.h"
#include "ParallaxFilter.h"
#include "../CutoutInsets.h"
#include "../RunLoopWake.h"
#include "LayoutState.h"
#include "PresentRotation.h"
#include "SystemEdgeGuard.h"
#include "PresentRotator.h"
#include "../appchannel_internal.h"

#include <ge/AccelScreen.h>
#include <ge/audio.h>
#ifndef NDEBUG
#include "../engine_overlay.h"
#endif
#include <ge/FileIO.h>
#include <ge/Protocol.h>
#include <ge/RefreshRateBoost.h>
#include <ge/Resource.h>
#include <ge/Signal.h>
#include <ge/SokolContext.h>
#include <ge/StreamHostPolicy.h>
#include <ge/Tweak.h>
#include <ge/ViewerMetrics.h>
#include <ge/InputScript.h>
#include <ge/MotionStream.h>
#include <ge/SensorEvent.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "RenderOnDemand.h"

#include "../../tools/player_orientation.h"

#include <algorithm>
#include <cmath>

#include <SDL3/SDL.h>
#include <SDL3/SDL_system.h>
#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <utility>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_IOS
#import <UIKit/UIKit.h>
#elif TARGET_OS_OSX
#import <AppKit/AppKit.h>
#endif
#endif

#if defined(__APPLE__) && TARGET_OS_IOS
namespace ge::audio {
// Defined in audio_apple.mm — install/remove AVAudioSession notification
// observers for interruption (call, alarm) and route-change (headphone unplug).
void installAppleAudioObservers();
void removeAppleAudioObservers();
} // namespace ge::audio
#endif

#if defined(__ANDROID__)
#include <jni.h>
#endif

#include <cstdio>
#include <cstring>
#include <optional>

namespace ge {

// The orientation the UI is drawn in, for framing device-hardware sensor data
// (pickScreenOrientation: UIKit's answer on iOS, SDL's elsewhere).
static SDL_DisplayOrientation screenOrientation(SDL_Window* window) {
    SDL_DisplayOrientation sdl = SDL_ORIENTATION_UNKNOWN;
    if (SDL_DisplayID disp = SDL_GetDisplayForWindow(window)) {
        sdl = SDL_GetCurrentDisplayOrientation(disp);
    }
    return pickScreenOrientation(playerGetInterfaceOrientation(), sdl);
}

#if defined(__ANDROID__)
// The display's rotation from its natural orientation (Surface.ROTATION_*
// as 0..3), straight from the activity; -1 when it cannot say.
static int androidDisplayRotation() {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env) return -1;
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!activity) return -1;
    jclass cls = env->GetObjectClass(activity);
    jmethodID m = env->GetMethodID(cls, "getDisplayRotation", "()I");
    int r = -1;
    if (!m) {
        env->ExceptionClear();
    } else {
        r = env->CallIntMethod(activity, m);
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            r = -1;
        }
    }
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return r;
}
#endif

// The orientation to frame device sensor data by (accelerometer, gyro,
// attitude). Android reports sensors relative to the display's natural
// orientation, so only the display's rotation from it matters — SDL's
// orientation folds in the natural orientation too (a landscape-natural
// screen at rotation 0 reads LANDSCAPE), and SDL reads the natural
// orientation once at startup, which a foldable changes by unfolding. The
// rotation as a quarter count maps onto the portrait-natural names
// rotateAccelToScreen expects. Elsewhere it is the screen's orientation.
// `androidRotation` is androidDisplayRotation(), cached per frame.
static SDL_DisplayOrientation sensorOrientation(SDL_Window* window, int androidRotation) {
#if defined(__ANDROID__)
    switch (androidRotation) {
    case 0: return SDL_ORIENTATION_PORTRAIT;
    case 1: return SDL_ORIENTATION_LANDSCAPE;
    case 2: return SDL_ORIENTATION_PORTRAIT_FLIPPED;
    case 3: return SDL_ORIENTATION_LANDSCAPE_FLIPPED;
    default: break;
    }
#else
    (void)androidRotation;
#endif
    return screenOrientation(window);
}

// Reference short-side mm for deviceUiScale: iPhone Pro Max class.
// sqrt(thisDevice / reference) is the form-factor multiplier.
constexpr float kReferenceShortSideMm = 65.0f;

// Apple's pt is calibrated to viewing distance, not to a fixed
// physical mm: 1pt ≈ 1/163" on iPhone, ≈ 1/132" on iPad. Same
// convention is used here for Android phone vs tablet — close enough
// in the absence of an OS-provided physical mm query.
float ptToMm(DeviceClass dc) {
    constexpr float inchToMm = 25.4f;
    if (dc == DeviceClass::Tablet)  return inchToMm / 132.0f;  // ≈ 0.192
    return                                 inchToMm / 163.0f;  // ≈ 0.156 (Phone, default)
}

// Form-factor multiplier: sqrt of short-side mm / reference. Returns
// 1.0 on desktop (no phone/tablet form-factor distinction; the user
// controls window size).
float computeDeviceUiScale(DeviceClass dc, int surfaceW, int surfaceH, float pixelsPerPt) {
    if (dc == DeviceClass::Desktop || pixelsPerPt <= 0.0f) return 1.0f;
    const float shortSidePt = float(std::min(surfaceW, surfaceH)) / pixelsPerPt;
    const float shortSideMm = shortSidePt * ptToMm(dc);
    return std::sqrt(shortSideMm / kReferenceShortSideMm);
}

// 🎯T44 / 🎯T45 / 🎯T43 OS-event plumbing.
// The platform fires these on the wrong thread (Android UI thread for
// JNI; iOS notification queue for memory warnings). We can't safely
// touch the game's state from there, so each event sets an atomic
// flag that pumpEvents drains on the game thread before the next
// onUpdate / onRender pair.
//
// Back is counted rather than flagged, and Java gets its answer at once; what
// each answer means is in BackPresses.h.
detail::BackPresses g_backPresses;
// -1 = no event; 0/1/2 = MemoryPressureLevel::{Low, Moderate, Critical}.
std::atomic<int>  g_pendingMemoryWarning{-1};
// 🎯T43 / 🎯T154 audio focus (Android host or stream viewer SP2L).
// +1 gained, -1 lost; pumpEvents drains on game thread.
std::atomic<int> g_pendingAudioFocusChange{0};

#if defined(__ANDROID__)
// Android's TRIM_MEMORY_* constants. Mirror SDK values rather than
// pulling in JNI just to read the public enum — these are part of
// android.content.ComponentCallbacks2's stable API.
constexpr int kTrimMemoryRunningModerate = 5;
constexpr int kTrimMemoryRunningLow      = 10;
constexpr int kTrimMemoryRunningCritical = 15;
constexpr int kTrimMemoryUiHidden        = 20;
constexpr int kTrimMemoryBackground      = 40;
constexpr int kTrimMemoryModerate        = 60;
constexpr int kTrimMemoryComplete        = 80;

int mapAndroidTrimLevel(int level) {
    switch (level) {
    case kTrimMemoryRunningModerate:
        return int(MemoryPressureLevel::Low);
    case kTrimMemoryRunningLow:
    case kTrimMemoryUiHidden:
    case kTrimMemoryBackground:
    case kTrimMemoryModerate:
        return int(MemoryPressureLevel::Moderate);
    case kTrimMemoryRunningCritical:
    case kTrimMemoryComplete:
        return int(MemoryPressureLevel::Critical);
    default:
        return -1;  // unknown level — drop on the floor
    }
}
#endif

// 🎯T156.2 Local virtual-device description: touch-first platforms arm
// AccelSynth on primary drag (no reliable modifier keys). This describes
// the DEVICE the direct build runs on — it is not a stream/direct branch.
#if (defined(__APPLE__) && TARGET_OS_IOS) || defined(__ANDROID__)
constexpr bool kLocalDeviceTouchFirstDefault = true;
#else
constexpr bool kLocalDeviceTouchFirstDefault = false;
#endif
// GE_DEVICE_TOUCH_FIRST overrides the local virtual-device description for
// the parity oracle (declared device facts, like the player's
// --device-class) — it does not select a modality.
inline bool localDeviceTouchFirst() {
    if (const char* v = std::getenv("GE_DEVICE_TOUCH_FIRST"))
        return v[0] == '1';
    return kLocalDeviceTouchFirstDefault;
}

// 🎯T154 viewer-background atomic (wire SP2L); also used by paused().
std::atomic<bool> g_viewerBackgrounded{false};
// T175.8 per-session wire-fed bits (ORed with the process bit above).
std::mutex g_vbMu;
std::unordered_map<std::uint32_t, bool> g_vbBySession;

// 🎯T92.6 Screenshot bridge state.
struct ScreenshotRequest {
    std::vector<std::uint8_t>* rgba = nullptr;
    int* w = nullptr;
    int* h = nullptr;
    std::promise<bool> done;
};
std::mutex&        g_ssMu = *new std::mutex;  // never destroyed: a capture may wait on it at exit
ScreenshotRequest* g_ssReq = nullptr;
std::atomic<bool>  g_ssArmed{false};
#ifndef NDEBUG
// The flash that says a spoken "take a screenshot" was heard. Game thread:
// commands run, and the overlay is drawn, there.
detail::ScreenshotFlash g_ssFlash;
#endif

// 🎯T92.2 / 🎯T154 injection — same atomics OS paths use; pumpEvents drains.
namespace detail {
void injectMemoryWarning(MemoryPressureLevel level) {
    g_pendingMemoryWarning.store(int(level));
}
void injectBackPressed() {
    g_backPresses.inject();
    wakeRunLoop();
}
void injectAudioFocus(bool gained) {
    g_pendingAudioFocusChange.store(gained ? 1 : -1);
}
void injectViewerBackgrounded(bool backgrounded) {
    g_viewerBackgrounded.store(backgrounded, std::memory_order_release);
}
void injectViewerBackgrounded(std::uint32_t sessionId, bool backgrounded) {
    std::lock_guard<std::mutex> lk(g_vbMu);
    g_vbBySession[sessionId] = backgrounded;
}
bool viewerBackgrounded() {
    return g_viewerBackgrounded.load(std::memory_order_acquire);
}
bool viewerBackgroundedFor(std::uint32_t sessionId) {
    if (viewerBackgrounded()) return true;  // process bit wins for all
    std::lock_guard<std::mutex> lk(g_vbMu);
    auto it = g_vbBySession.find(sessionId);
    return it != g_vbBySession.end() && it->second;
}

bool screenshotArmed() { return g_ssArmed.load(); }

void deliverScreenshot(const std::uint8_t* rgba, int w, int h) {
    std::lock_guard<std::mutex> lk(g_ssMu);
    // Disarmed before the caller is woken, and whether or not one is waiting:
    // armed with no request would stay so, drawing and reading back every frame.
    ScreenshotRequest* req = std::exchange(g_ssReq, nullptr);
    g_ssArmed.store(false);
    if (!req) return;
    if (rgba && w > 0 && h > 0) {
        req->rgba->assign(rgba, rgba + static_cast<std::size_t>(w) * h * 4);
        *req->w = w;
        *req->h = h;
        req->done.set_value(true);
    } else {
        req->done.set_value(false);
    }
}

namespace {

// Make `req` the capture that is waiting. False: there is one already. Armed
// under the same lock: armed after a cancel had taken the request would stay
// armed for good.
bool armScreenshot(ScreenshotRequest& req) {
    std::lock_guard<std::mutex> lk(g_ssMu);
    if (g_ssReq) return false;
    g_ssReq = &req;
    g_ssArmed.store(true);
    return true;
}

// Take `req` back. True: it was delivered to, so its future holds the answer.
// Holding the lock also means the deliverer has finished with `req`, which is
// about to go with the caller's stack.
bool disarmScreenshot(ScreenshotRequest& req) {
    std::lock_guard<std::mutex> lk(g_ssMu);
    if (g_ssReq != &req) return true;  // the slot may be another's already
    g_ssReq = nullptr;
    g_ssArmed.store(false);
    return false;
}

}  // namespace

bool captureFrameRGBA(std::vector<std::uint8_t>& rgba, int& w, int& h) {
    ScreenshotRequest req;
    req.rgba = &rgba;
    req.w = &w;
    req.h = &h;
    auto fut = req.done.get_future();
    if (!armScreenshot(req)) return false;
    // A game that renders on demand draws nothing by itself: the run loop
    // draws a frame while a capture is armed.
    wakeRunLoop();
    fut.wait_for(std::chrono::seconds(2));
    return disarmScreenshot(req) && fut.get();
}

#ifndef NDEBUG
void flashScreenshotHeard() { g_ssFlash.begin(SDL_GetTicks()); }
bool screenshotFlashing() { return g_ssFlash.pending(); }
void clearScreenshotFlash() {
    while (g_ssFlash.pending()) g_ssFlash.shown();
}
#endif

void cancelScreenshot() { deliverScreenshot(nullptr, 0, 0); }

bool captureFrameRGBASync(const std::function<void()>& renderOneFrame,
                          std::vector<std::uint8_t>& rgba, int& w, int& h) {
    ScreenshotRequest req;
    req.rgba = &rgba;
    req.w    = &w;
    req.h    = &h;
    auto fut = req.done.get_future();
    if (!armScreenshot(req)) return false;
    renderOneFrame();
    return disarmScreenshot(req) && fut.get();
}
} // namespace detail

// 🎯T227 The hinge, as the platform last reported it. Android writes it from
// the UI thread (Jetpack WindowManager → GeActivity.nativeOnFoldChanged); iOS
// from the UIHingeInteraction handler on the main thread. The game thread
// reads it in refreshFrame. g_layoutWake asks the next pumpEvents to render a
// frame, so a fold change reaches onLayoutChange under render-on-demand too.
static std::mutex g_foldMu;
static detail::PlatformFold g_platformFold;
static std::atomic<bool> g_layoutWake{false};

static void storePlatformFold(const detail::PlatformFold& f) {
    {
        std::lock_guard<std::mutex> lk(g_foldMu);
        g_platformFold = f;
    }
    g_layoutWake.store(true);
    detail::wakeRunLoop();
}

// 🎯T227 Android: the largest window the app could have on its current
// screen, in pixels (WindowManager.getMaximumWindowMetrics), pushed by
// GeActivity on create and on every configuration change. 0 = not known.
static std::atomic<int> g_displayPxW{0};
static std::atomic<int> g_displayPxH{0};

static detail::PlatformFold loadPlatformFold() {
    std::lock_guard<std::mutex> lk(g_foldMu);
    return g_platformFold;
}

#if defined(__ANDROID__)
// 🎯T227 Ask the activity for an orientation lock (ge.GeActivity
// .requestOrientationLock, wire::kOrientation* values). Runs on the game
// thread; the activity hops to its UI thread.
static bool androidRequestOrientation(uint8_t wireOrientation) {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env) return false;
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!activity) return false;
    jclass cls = env->GetObjectClass(activity);
    jmethodID m = env->GetMethodID(cls, "requestOrientationLock", "(I)V");
    bool ok = false;
    if (!m) {
        env->ExceptionClear();
        SPDLOG_WARN("requestOrientation: activity has no requestOrientationLock "
                    "(not a ge.GeActivity?)");
    } else {
        env->CallVoidMethod(activity, m, jint(wireOrientation));
        if (env->ExceptionCheck()) {
            env->ExceptionDescribe();
            env->ExceptionClear();
        } else {
            ok = true;
        }
    }
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return ok;
}
#endif

// 🎯T44 The game had no use for Back: ask the activity to leave
// (ge.GeActivity.leaveGame). Runs on the game thread; the activity hops to its
// UI thread. Elsewhere there is nothing to leave to.
static void leaveGame() {
#if defined(__ANDROID__)
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    jobject activity = env ? static_cast<jobject>(SDL_GetAndroidActivity()) : nullptr;
    if (!activity) return;
    jclass cls = env->GetObjectClass(activity);
    if (jmethodID m = env->GetMethodID(cls, "leaveGame", "()V")) {
        env->CallVoidMethod(activity, m);
    } else {
        SPDLOG_WARN("Back: activity has no leaveGame (not a ge.GeActivity?)");
    }
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
#endif
}

// 🎯T227 Context::requestOrientation for a direct host. Keeps SDL's
// orientation hint in step so SDL does not re-apply the launch lock when it
// next sizes the window.
static bool applyOrientationRequest(uint8_t wireOrientation) {
#if defined(GE_SERVER_BUILD)
    (void)wireOrientation;
    return false;  // the glass owns orientation; its lock is the session's
#else
    // 🎯T120 Releasing the lock (0) hands orientation back to the Info.plist
    // on iOS; elsewhere (and with no plist list) an empty hint.
    const char* hint = wireOrientation != 0 ? detail::orientationHint(wireOrientation)
                                            : playerPlistOrientationHint();
    SDL_SetHint(SDL_HINT_ORIENTATIONS, hint ? hint : "");
#if defined(__APPLE__) && TARGET_OS_IPHONE
    if (wireOrientation == 0) playerReleaseOrientation();
    else playerForceOrientation(wireOrientation);
    return true;
#elif defined(__ANDROID__)
    return androidRequestOrientation(wireOrientation);
#else
    return false;
#endif
#endif
}

#if defined(__ANDROID__)
// Native methods called from ge.GeActivity — see android-shared/.../GeActivity.java.
//
// Both are designed to be cheap and main-thread-safe: they only touch
// atomics, never the game's RunConfig callbacks directly. The game-
// side dispatch happens on the next pumpEvents on the game thread.
extern "C" {

JNIEXPORT jint JNICALL
Java_ge_GeActivity_nativeOnBackPressed(JNIEnv*, jclass) {
    const auto answer = g_backPresses.press();
    if (answer == detail::BackPresses::Answer::Queued) detail::wakeRunLoop();
    return static_cast<jint>(answer);
}

JNIEXPORT void JNICALL
Java_ge_GeActivity_nativeOnTrimMemory(JNIEnv*, jclass, jint level) {
    int mapped = mapAndroidTrimLevel(level);
    if (mapped >= 0) g_pendingMemoryWarning.store(mapped);
}

// 🎯T43: audio focus change from Java's OnAudioFocusChangeListener.
// focusChange mirrors AudioManager constants:
//   AUDIOFOCUS_GAIN                  =  1 → resume
//   AUDIOFOCUS_LOSS                  = -1 → pause
//   AUDIOFOCUS_LOSS_TRANSIENT        = -2 → pause
//   AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK= -3 → pause (we don't duck, just pause)
JNIEXPORT void JNICALL
Java_ge_GeActivity_nativeOnAudioFocusChange(JNIEnv*, jclass, jint focusChange) {
    // Positive → gained, negative → lost.
    g_pendingAudioFocusChange.store(focusChange > 0 ? 1 : -1);
}

// 🎯T227 Hinge report from ge.GeWindowLayout (Jetpack WindowManager's
// FoldingFeature for this activity's window). state: 0 none, 1 flat,
// 2 half-opened. Bounds are window pixels.
JNIEXPORT void JNICALL
Java_ge_GeActivity_nativeOnFoldChanged(JNIEnv*, jclass, jint state,
                                       jboolean vertical, jboolean separating,
                                       jint left, jint top, jint right, jint bottom) {
    detail::PlatformFold f;
    f.state = state == 1 ? FoldState::Flat
            : state == 2 ? FoldState::HalfOpened
                         : FoldState::None;
    f.vertical = vertical == JNI_TRUE;
    f.separating = separating == JNI_TRUE;
    f.left = left; f.top = top; f.right = right; f.bottom = bottom;
    storePlatformFold(f);
}

// 🎯T227 Maximum window bounds for the activity's current screen.
JNIEXPORT void JNICALL
Java_ge_GeActivity_nativeOnDisplaySize(JNIEnv*, jclass, jint w, jint h) {
    const bool changed = g_displayPxW.exchange(w) != w;
    if ((g_displayPxH.exchange(h) != h || changed)) g_layoutWake.store(true);
}

// 🎯T119 note: ge.GeActivity.passLaunchEnv bridges launch-Intent extras into the
// process env, but reuses SDL's own SDLActivity.nativeSetenv (exported from
// libSDL3.so) — ge needs no JNI of its own for it.

} // extern "C"
#endif

struct DirectRenderHost::Impl {
    int width = 0, height = 0;
    std::unique_ptr<SokolContext> sokolCtx;
    std::function<void(const SDL_Event&)> eventHandler;
    bool quit = false;

    // 🎯T88 iOS background gate. True while the app is backgrounded
    // (DID_ENTER_BACKGROUND, or launched directly into the background);
    // cleared on DID_ENTER_FOREGROUND. paused() returns this on iOS so the
    // render loop skips SokolContext::beginFrame — the backgrounded
    // simulator Metal driver blocks command-buffer creation, which trips
    // FrontBoard's scene-update watchdog (0x8BADF00D). While set,
    // pumpEvents idles on SDL_WaitEventTimeout instead of busy-spinning
    // (iOS, unlike Android, does not block ge's loop during background).
    bool backgrounded = false;

    // Host-owned session Context. Built in DirectRenderHost's ctor
    // (db setup is host-specific — desktop persistent file via
    // SDL_GetPrefPath) and refreshed each beginFrame so callback
    // accessors are always live.
    std::optional<Context> ctx;

    std::optional<AccelSynth> synth;
    SDL_Sensor* accelSensor = nullptr;
    // 🎯T219.1 direct mode: the local gyroscope, opened when the game asks
    // for wire::kSensorGyroscope. Stream mode gets the glass's gyro as
    // kStreamGyroWhich events instead (ServerSession, SP2Q).
    SDL_Sensor* gyroSensor = nullptr;
    // 🎯T156.2 session wants accelerometer input; seat authority decides the
    // source per frame (local device when direct/unattached, primary seat's
    // declared capability while streaming).
    bool wantAccelInput = false;
    bool seatAuthorityLogged = false;

    // 🎯T156.6 parity-oracle instrumentation (env-gated, mode-agnostic:
    // identical in direct and stream hosts).
    //  GE_INPUT_SCRIPT — scripted device-local input injected into the SDL
    //  queue each pump (direct-mode counterpart of the headless player's
    //  --script injection).
    //  GE_SENSOR_TRACE — JSONL trace at the game boundary: every sensor
    //  event the game sees, and per-frame presentation tilt, with wall-time.
    std::optional<InputScriptPlayer> inputScript;
    std::ofstream sensorTrace;
    bool sensorTraceOn = false;

    // 🎯T158 server-owned arm state: report synth arm transitions upstream
    // while a seat is attached; state resets on detach so a re-attaching
    // glass receives the current state.
    std::function<void(bool)> armStateSink;
    bool armSent = false;
    bool armSentValid = false;

    // Parallax pipeline (SessionHostConfig.parallaxFactor > 0).
    // attitude provider polled per frame; baseline is the EMA-tracked
    // neutral, delta is computed inverse(baseline) * current and
    // projected to screen-XY radians, scaled by parallaxFactor.
    // The filter re-seeds its baseline when the screen orientation changes.
    // 🎯T219.1 stream mode: the attitude comes from the glass (motionStore,
    // SP2Q) framed by the glass's orientation; parallaxFromStream remembers
    // which source fed the filter last so a switch re-seeds it.
    float parallaxFactor = 0.0f;
    SessionHostConfig::MicDot micDot;  // where the microphone's dot goes
    std::unique_ptr<AttitudeProvider> attitude;
    ParallaxFilter parallax;
    MotionStore* motionStore = nullptr;
    bool parallaxFromStream = false;

    // 🎯T44 / 🎯T45 callbacks — set by runDirect after factory.
    std::function<bool()> onBackPressed;
    std::function<void(MemoryPressureLevel)> onMemoryWarning;

    // 🎯T92.2.2 Server mode: when serverActive is non-null and set, each
    // presented frame is routed to serverSink on the game thread (the
    // ServerSession encodes + streams it). Both null in the normal windowed
    // path. serverActive is owned by the ServerSession, which outlives the host.
    // serverCapturePixels: optional; when false, skip GPU readback (cmdstream).
    std::atomic<bool>* serverActive = nullptr;
    std::atomic<bool>* serverCapturePixels = nullptr;
    std::atomic<bool>* serverViewerNativeSize = nullptr;
    std::function<void(const std::uint8_t*, int, int)> serverSink;
    // Player DeviceInfo / SafeAreaUpdate → Context discovery (stream only).
    ViewerMetricsStore* viewerMetrics = nullptr;

    // 🎯T63 High-refresh-rate during press.
    // Incremented on every pointer Down, decremented on every Up/Cancel.
    // When non-zero the platform is asked to maintain max display refresh.
    RefreshRateBoost refreshRateBoost;

    // A touch that starts in a system-gesture zone never reaches the app as
    // a drag (SystemEdgeGuard.h). Zones are re-read at each finger down, so
    // a rotation, fold or navigation-mode change is picked up.
    detail::SystemEdgeGuard edgeGuard;
    bool edgeZonesLogged = false;
    void refreshEdgeZones() {
        detail::EdgeZones z;
        SDL_Window* win = sokolCtx ? sokolCtx->window() : nullptr;
        // A streamed glass's input is in its own surface, with its own OS.
        const bool streamed = (serverActive && serverActive->load()) ||
                              (streamSurfacePts.x > 0.f && streamSurfacePts.y > 0.f);
        int pw = 0, ph = 0, ww = 0, wh = 0;
        if (win && !streamed) {
            SDL_GetWindowSizeInPixels(win, &pw, &ph);
            SDL_GetWindowSize(win, &ww, &wh);
        }
        if (pw > 0 && ph > 0 && ww > 0 && wh > 0) {
#if defined(__ANDROID__)
            SafeAreaInsets px{};
            if (querySystemGestureInsets(px)) {
                z = {px.x0 / float(pw), px.x1 / float(pw),
                     px.y0 / float(ph), px.y1 / float(ph)};
            }
#elif defined(__APPLE__) && TARGET_OS_IOS
            // The home indicator strip: the safe area's bottom inset, on the
            // devices that have one. iOS defers no edge gesture for us
            // (SDL leaves preferredScreenEdgesDeferringSystemGestures at
            // none), so a swipe there is always the system's.
            SDL_Rect safe{};
            if (SDL_GetWindowSafeArea(win, &safe)) {
                const int bottom = wh - safe.y - safe.h;
                if (bottom > 0) z.bottom = float(bottom) / float(wh);
            }
#endif
        }
        // Slop in points: Android's SDL window is in pixels, so convert.
        float dpW = float(ww), dpH = float(wh);
#if defined(__ANDROID__)
        if (win && SDL_GetWindowDisplayScale(win) > 0.0f) {
            dpW = float(pw) / SDL_GetWindowDisplayScale(win);
            dpH = float(ph) / SDL_GetWindowDisplayScale(win);
        }
#endif
        if (!edgeZonesLogged || z.left != edgeGuard.zones().left || z.right != edgeGuard.zones().right ||
            z.top != edgeGuard.zones().top || z.bottom != edgeGuard.zones().bottom) {
            SPDLOG_INFO("DirectRenderHost: system-gesture zones (fraction of window) "
                        "left {:.3f} right {:.3f} top {:.3f} bottom {:.3f}",
                        z.left, z.right, z.top, z.bottom);
            edgeZonesLogged = true;
        }
        edgeGuard.setZones(z, dpW, dpH);
    }

#if defined(__APPLE__) && TARGET_OS_IOS
    id memoryWarningObserver = nil;
    // 🎯T227 iOS 27.1+: the view carrying the UIHingeInteraction; also the
    // view whose division reserved region is the crease.
    UIView* hingeView = nil;
    id hingeInteraction = nil;
#endif

    // 🎯T227 The screen the app is on, in pixels: the largest window the
    // platform would give it there. Falls back to the surface.
    void displaySizePx(float ppt, int& w, int& h) const {
        w = width;
        h = height;
#if defined(__ANDROID__)
        const int dw = g_displayPxW.load(), dh = g_displayPxH.load();
        if (dw > 0 && dh > 0) { w = dw; h = dh; }
#elif defined(__APPLE__) && TARGET_OS_IOS
        SDL_Window* win = sokolCtx ? sokolCtx->window() : nullptr;
        UIWindow* uiw = win ? (__bridge UIWindow*)SDL_GetPointerProperty(
                                  SDL_GetWindowProperties(win),
                                  SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr)
                            : nil;
        UIScreen* screen = uiw.windowScene.screen;
        if (screen && ppt > 0.0f) {
            const CGRect b = screen.bounds;
            w = int(std::lround(b.size.width * ppt));
            h = int(std::lround(b.size.height * ppt));
        }
#else
#endif
    }

    // 🎯T227 The hinge for this frame, in surface points: the platform's last
    // report, with the crease bounds taken from the view on iOS.
    Fold currentFold(float ppt) const {
        detail::PlatformFold f = loadPlatformFold();
#if defined(__APPLE__) && TARGET_OS_IOS && defined(__IPHONE_27_1) && \
    __IPHONE_OS_VERSION_MAX_ALLOWED >= __IPHONE_27_1
        if (@available(iOS 27.1, *)) {
            if (hingeView && f.state != FoldState::None) {
                NSArray<UIViewReservedRegion*>* regions =
                    [hingeView reservedRegionsOfKind:[UIViewReservedRegionKind divisionRegionKind]
                                             options:UIViewReservedRegionQueryOptionsIncludeInactive];
                if (regions.count > 0) {
                    const CGRect r = regions.firstObject.frame;
                    f.vertical = r.size.height > r.size.width;
                    f.left   = int(std::lround(r.origin.x * ppt));
                    f.top    = int(std::lround(r.origin.y * ppt));
                    f.right  = int(std::lround((r.origin.x + r.size.width) * ppt));
                    f.bottom = int(std::lround((r.origin.y + r.size.height) * ppt));
                }
            }
        }
#endif
        return detail::toFold(f, ppt);
    }

    // 🎯T231 Rotated presentation (LargeScreenOrientation::Rotate). When
    // rotateAllowed, a surface against the lock's aspect is presented
    // rotated: presentRot is this frame's rotation (refreshFrame decides it),
    // frameW × frameH the frame the app draws, rotator the offscreen target.
    // gravitySensor is an accelerometer opened only to pick the side when the
    // app did not ask for one (its samples never reach the app).
    // 🎯T231 Android display rotation (0..3, -1 unknown) for sensorOrientation,
    // read once per frame.
    int androidRotation = -1;
    bool rotateAllowed = false;
    bool rotateWantPortrait = true;
    float rotateMinAspect = 1.25f;
    PresentRotation presentRot = PresentRotation::None;
    int frameW = 0, frameH = 0;
    detail::GravitySide gravity;
    std::unique_ptr<PresentRotator> rotator;
    SDL_Sensor* gravitySensor = nullptr;

    // The physical window in the same points as the converted mouse events.
    la::float2 windowPts() const {
        // 🎯T204.5 A streamed glass's surface, in its points: the space its
        // input arrives in on a host with no window of its own.
        if (streamSurfacePts.x > 0.f && streamSurfacePts.y > 0.f) return streamSurfacePts;
        int w = 0, h = 0;
        if (SDL_Window* win = sokolCtx ? sokolCtx->window() : nullptr)
            SDL_GetWindowSize(win, &w, &h);
        const float scale = detail::windowUnitsPerPoint(ctx->pixelsPerPt());
        return {w / scale, h / scale};
    }
    la::float2 streamSurfacePts{0.f, 0.f};

    // The latest accelerometer reading in the surface's screen frame (y up),
    // for the gravity side picker. False with no sensor to read.
    bool surfaceGravity(float g[3]) const {
        SDL_Sensor* s = accelSensor ? accelSensor : gravitySensor;
        if (!s || !SDL_GetSensorData(s, g, 3)) return false;
        rotateAccelToScreen(sensorOrientation(sokolCtx->window(), androidRotation), g);
        return true;
    }

    // Background clear color for the swap-chain pass. Opaque black; can
    // be made configurable later if a game needs a different letterbox.
    float clearColor[4] = {0.f, 0.f, 0.f, 1.f};

    // Resize handling: events fire on the main thread before frame
    // commands are encoded. SokolContext re-checks pixel size each
    // beginFrame() and resizes the CAMetalLayer's drawableSize itself,
    // so we just stage the new dims here and adopt them at the top of
    // beginFrame so per-frame Context state stays consistent.
    bool     pendingResize = false;
    int      pendingW = 0;
    int      pendingH = 0;
};

DirectRenderHost::DirectRenderHost(const SessionHostConfig& config, bool nullBackend)
    : i_(std::make_unique<Impl>()) {
    i_->width  = config.width  > 0 ? config.width  : 1280;
    i_->height = config.height > 0 ? config.height : 800;

    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER,
                config.disableScreenSaver ? "0" : "1");
#if defined(SDL_PLATFORM_ANDROID) || (defined(SDL_PLATFORM_IOS) && !defined(SDL_PLATFORM_TVOS))
    // SDL otherwise sends a finger before each mouse button event. Deliver
    // one native click, including to menus that handle raw SDL events.
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
#endif

    i_->sokolCtx = std::make_unique<SokolContext>(
        SokolConfig{i_->width, i_->height, config.appName, config.hidden, nullBackend});

#if defined(GE_SERVER_BUILD) && defined(__APPLE__) && TARGET_OS_OSX
    // 🎯T154.1 Server binary is a console stream host, not a Dock game.
    // SDL_Init creates NSApp; reassert Accessory after window creation.
    // A headless (null-backend) host never brings AppKit up at all.
    if (config.hidden && !nullBackend) {
        @autoreleasepool {
            if (NSApp == nil) [NSApplication sharedApplication];
            [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        }
    }
#endif

    // On platforms where the actual surface size differs from the
    // caller's hint (notably Android fullscreen, and Retina on macOS),
    // SokolContext picks up the true native dimensions — adopt them so
    // the per-frame viewports and Context match.
    if (i_->sokolCtx->width()  > 0) i_->width  = i_->sokolCtx->width();
    if (i_->sokolCtx->height() > 0) i_->height = i_->sokolCtx->height();

    if (config.sensors & wire::kSensorAccelerometer) {
        i_->wantAccelInput = true;
        // Prefer real sensors when usable. iOS Simulator and Android emulator
        // report sensors but AccelSynth::realSensorAvailable() is false there —
        // host mouse / click-drag is the practical tilt path.
        if (AccelSynth::realSensorAvailable()) {
            int count = 0;
            SDL_SensorID* sensors = SDL_GetSensors(&count);
            if (sensors) {
                for (int k = 0; k < count; k++) {
                    if (SDL_GetSensorTypeForID(sensors[k]) == SDL_SENSOR_ACCEL) {
                        i_->accelSensor = SDL_OpenSensor(sensors[k]);
                        if (i_->accelSensor) {
                            SPDLOG_INFO("DirectRenderHost: opened real accelerometer");
                            break;
                        }
                    }
                }
                SDL_free(sensors);
            }
        }
        // Fall back to gesture synthesis for the LOCAL virtual device
        // (🎯T156.2): arm policy derives from this device's declared facts
        // (touch-first platform → primary-drag arms; keyboard-class → Shift).
        // While a stream seat is attached, the per-frame seat-authority check
        // in refreshFrame supersedes this with the seat's capability.
        if (!i_->accelSensor) {
            i_->synth.emplace();
            i_->synth->setWindow(i_->sokolCtx->window());
            i_->synth->setArmOnPrimary(localDeviceTouchFirst());
            SPDLOG_INFO("DirectRenderHost: gesture accelerometer synthesis "
                        "enabled (armOnPrimary={})", localDeviceTouchFirst());
        }
    }

    // 🎯T219.1 Gyroscope (direct mode): a real sensor only — there is no
    // gesture synthesis for rotation rate. Events reach the game as
    // SENSOR_UPDATE in the screen frame; sensorEventType() tells them apart.
    if ((config.sensors & wire::kSensorGyroscope) && AccelSynth::realSensorAvailable()) {
        int count = 0;
        SDL_SensorID* sensors = SDL_GetSensors(&count);
        if (sensors) {
            for (int k = 0; k < count && !i_->gyroSensor; k++) {
                if (SDL_GetSensorTypeForID(sensors[k]) == SDL_SENSOR_GYRO) {
                    i_->gyroSensor = SDL_OpenSensor(sensors[k]);
                }
            }
            SDL_free(sensors);
        }
        SPDLOG_INFO("DirectRenderHost: gyroscope {}",
                    i_->gyroSensor ? "opened" : "requested but not present");
    }

    // 🎯T231 Rotated presentation: a direct mobile host whose app keeps one
    // aspect. GE_PRESENT_ROTATE=1 allows it on desktop too, where a window
    // resized against the lock exercises the same path.
    {
        const bool lockPortrait = config.orientation == wire::kOrientationPortrait ||
                                  config.orientation == wire::kOrientationPortraitFlipped;
        const bool lockLandscape = config.orientation == wire::kOrientationLandscape ||
                                   config.orientation == wire::kOrientationLandscapeFlipped ||
                                   config.orientation == wire::kOrientationAnyLandscape;
#if defined(GE_SERVER_BUILD)
        const bool platformOk = false;
#elif (defined(__APPLE__) && TARGET_OS_IPHONE) || defined(__ANDROID__)
        const bool platformOk = true;
#else
        const char* env = std::getenv("GE_PRESENT_ROTATE");
        const bool platformOk = env && *env == '1';
#endif
        // 🎯T204.5 A headless stream server (nullBackend) rotates too: the
        // offscreen frame and the turned blit are sokol calls the command
        // stream records, so the glass replays the rotated presentation.
        i_->rotateAllowed = (platformOk || nullBackend) &&
            config.largeScreenOrientation == SessionHostConfig::LargeScreenOrientation::Rotate &&
            (lockPortrait || lockLandscape);
        i_->rotateWantPortrait = lockPortrait;
        i_->rotateMinAspect = config.rotateMinAspect;
        if (config.largeScreenOrientation == SessionHostConfig::LargeScreenOrientation::Rotate &&
            !(lockPortrait || lockLandscape)) {
            SPDLOG_WARN("DirectRenderHost: largeScreenOrientation Rotate needs a portrait or "
                        "landscape lock in SessionHostConfig.orientation; not rotating");
        }
        if (i_->rotateAllowed) {
            i_->rotator = std::make_unique<PresentRotator>();
            detail::publishPresentWindow(i_->sokolCtx->window());
            if (!i_->accelSensor) {
                int count = 0;
                if (SDL_SensorID* sensors = SDL_GetSensors(&count)) {
                    for (int k = 0; k < count && !i_->gravitySensor; k++) {
                        if (SDL_GetSensorTypeForID(sensors[k]) == SDL_SENSOR_ACCEL)
                            i_->gravitySensor = SDL_OpenSensor(sensors[k]);
                    }
                    SDL_free(sensors);
                }
            }
            SPDLOG_INFO("DirectRenderHost: rotated presentation enabled ({} lock, min aspect "
                        "{:.2f}, gravity from {})",
                        lockPortrait ? "portrait" : "landscape", i_->rotateMinAspect,
                        i_->accelSensor ? "the app's accelerometer"
                        : i_->gravitySensor ? "a private accelerometer" : "nothing (fixed side)");
        }
    }

    if (const char* sp = std::getenv("GE_INPUT_SCRIPT")) {
        std::vector<ScriptedEvent> evs;
        if (loadInputScript(sp, evs)) {
            i_->inputScript.emplace(std::move(evs));
            SPDLOG_INFO("DirectRenderHost: GE_INPUT_SCRIPT loaded ({})", sp);
        } else {
            SPDLOG_ERROR("DirectRenderHost: GE_INPUT_SCRIPT open failed ({})", sp);
        }
    }
    if (const char* tp = std::getenv("GE_SENSOR_TRACE")) {
        i_->sensorTrace.open(tp, std::ios::trunc);
        i_->sensorTraceOn = i_->sensorTrace.good();
        SPDLOG_INFO("DirectRenderHost: GE_SENSOR_TRACE {} ({})",
                    i_->sensorTraceOn ? "on" : "OPEN FAILED", tp);
    }

    SPDLOG_INFO("DirectRenderHost: {}x{}", i_->width, i_->height);

    // 🎯T43: install platform audio-focus observers.
#if defined(__APPLE__) && TARGET_OS_IOS
    ge::audio::installAppleAudioObservers();
#endif
    // Android audio focus is requested from GeActivity.java (onResume) via
    // AudioManager.requestAudioFocus; the JNI bridge
    // nativeOnAudioFocusChange() feeds g_pendingAudioFocusChange which
    // pumpEvents() drains on the game thread below.

    // Parallax pipeline — opt-in via SessionHostConfig.parallaxFactor.
    // The same float controls opt-in and sensitivity (decided 2026-04-13):
    // > 0 starts the platform sensor, scales the screen-XY delta the
    // engine exposes via Context::parallax().
    i_->parallaxFactor = config.parallaxFactor;
    i_->micDot = config.micDot;
#if defined(GE_SERVER_BUILD)
    // 🎯T219.1 A stream server's attitude is the glass's (SP2Q); the host has
    // no sensor of its own to start.
    const bool startLocalAttitude = false;
#else
    const bool startLocalAttitude = i_->parallaxFactor > 0.0f;
#endif
    if (startLocalAttitude) {
        i_->attitude = makeAttitudeProvider();
        if (!i_->attitude) {
            SPDLOG_INFO("DirectRenderHost: parallax requested but no platform "
                        "attitude provider — Context::parallax() stays {0,0}");
        }
    }

    // Durable db ownership (🎯T154) — see StreamHostPolicy.h.
    // Server build: always :memory:. Direct: PrefPath when available.
    std::string dbPath = ":memory:";
    std::string dataDir;  // where this app may keep a file of its own, or ""
#if defined(GE_SERVER_BUILD)
    dbPath = durableDbPathForHost(/*serverBuild=*/true, config.orgName,
                                  config.appName, nullptr);
    SPDLOG_INFO("DirectRenderHost: stream server ephemeral db ({})", dbPath);
#else
    // GE_DATA_DIR redirects game.db and tweaks.db (test isolation). When it
    // is set, do not call SDL_GetPrefPath — that creates the owner's
    // Library directory as a side effect.
    const char* dataDirEnv = std::getenv("GE_DATA_DIR");
    if (dataDirEnv && *dataDirEnv) {
        const std::string dir = directDataDir(dataDirEnv, nullptr);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) {
            SPDLOG_ERROR("DirectRenderHost: GE_DATA_DIR {} not usable ({}); using :memory:",
                         dir, ec.message());
        } else {
            dataDir = dir;
            const char* org = config.orgName ? config.orgName : "ge";
            const char* app = config.appName ? config.appName : "app";
            dbPath = durableDbPathForHost(/*serverBuild=*/false, org, app, dir.c_str());
            tweak::loadOverrides((dir + "tweaks.db").c_str());
            SPDLOG_INFO("DirectRenderHost: GE_DATA_DIR persistent DB at {}", dbPath);
        }
    } else if (config.orgName && config.appName) {
        if (char* pref = SDL_GetPrefPath(config.orgName, config.appName)) {
            dataDir = pref;
            dbPath = durableDbPathForHost(/*serverBuild=*/false, config.orgName,
                                          config.appName, pref);
            // 🎯T91.2: persist tweak overrides alongside the game db.
            if (dbPath != ":memory:")
                tweak::loadOverrides((std::string(pref) + "tweaks.db").c_str());
            SDL_free(pref);
            SPDLOG_INFO("DirectRenderHost: persistent DB at {}", dbPath);
        }
    }
#endif
    ge::appchannel::detail::commentaryUseStore(dataDir);  // no-op in a release build
    i_->ctx.emplace(i_->width, i_->height, deviceClass(),
                    dbPath, config.schemaDdl);
    SPDLOG_INFO("DirectRenderHost: Context ready — applying safe insets");
    i_->ctx->setDrawSafeInsets(drawSafeInsetsInPts());
    SPDLOG_INFO("DirectRenderHost: drawSafe insets applied");
    i_->ctx->setUiSafeInsets(uiSafeInsetsInPts());
    SPDLOG_INFO("DirectRenderHost: uiSafe insets applied");
    // 🎯T227 Runtime orientation requests (Context::requestOrientation).
    i_->ctx->setOrientationRequestFn(
        [](uint8_t o) { return applyOrientationRequest(o); });
#if defined(__APPLE__) && TARGET_OS_IOS && defined(__IPHONE_27_1) && \
    __IPHONE_OS_VERSION_MAX_ALLOWED >= __IPHONE_27_1
    // 🎯T227 iOS 27.1+: observe the hinge (iPhone Duo). The handler runs on
    // the main thread — ge's game thread on iOS — with the initial state and
    // on every change; a nil hinge means this view's hierarchy has none.
    if (@available(iOS 27.1, *)) {
        SDL_Window* win = i_->sokolCtx ? i_->sokolCtx->window() : nullptr;
        UIWindow* uiw = win ? (__bridge UIWindow*)SDL_GetPointerProperty(
                                  SDL_GetWindowProperties(win),
                                  SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr)
                            : nil;
        UIView* view = uiw.rootViewController.view;
        if (view) {
            UIHingeInteraction* hinge = [[UIHingeInteraction alloc]
                initWithUpdateHandler:^(UIHingeInteraction*, UIHingeInteractionUpdate* u) {
                    detail::PlatformFold f;
                    if (UIHinge* h = u.hinge) {
                        switch (h.status) {
                        case UIHingeStatusClosed:        f.state = FoldState::Closed; break;
                        case UIHingeStatusPartiallyOpen: f.state = FoldState::HalfOpened; break;
                        case UIHingeStatusFullyOpen:     f.state = FoldState::Flat; break;
                        default:                         f.state = FoldState::None; break;
                        }
                        f.angleDeg = float(h.angle * 180.0 / M_PI);
                    }
                    storePlatformFold(f);
                }];
            [view addInteraction:hinge];
            i_->hingeView = view;
            i_->hingeInteraction = hinge;
            SPDLOG_INFO("DirectRenderHost: UIHingeInteraction attached");
        }
    }
#endif
    // 🎯T101 Install the swapchain-pass factory. The game opens it once at the
    // top of onRender via ctx.swapchainPass(); the ctor opens the sokol swap-
    // chain pass and the returned ge::Pass's teardown arms any pending
    // screenshot and commits + presents — the body that used to live in the
    // loop-driven beginFrame / endFrame bracket.
    i_->ctx->setSwapchainPassFn([this]() -> Pass {
        // 🎯T231 Rotated: the app's pass is the offscreen frame; the real
        // swapchain pass opens at the end of the frame to draw it turned.
        const PresentRotation rot = i_->presentRot;
        if (rot != PresentRotation::None && i_->rotator) {
            i_->rotator->begin(i_->frameW, i_->frameH, i_->clearColor);
        } else {
            i_->sokolCtx->beginFrame(i_->clearColor);
        }
        return makePass([this, rot]() {
            // Read once: a capture armed while this frame is being finished
            // is the next frame's, or the picture would hold the toast and
            // review overlay this one has already drawn.
            const bool shot = ge::detail::screenshotArmed();
            [[maybe_unused]] const bool turned = rot != PresentRotation::None && i_->rotator;
#ifndef NDEBUG
            // Over the app's frame, in the frame the app draws. Not when
            // streaming: that frame is the glass's.
            if (!(i_->serverActive && i_->serverActive->load())) {
                // Review mode's pill and caption. Not in a frame a screenshot
                // captures: a finding's picture shows the game only.
                if (!shot) {
                    ge::appchannel::detail::reviewDraw(*i_->ctx, turned ? i_->frameW : i_->sokolCtx->width(),
                                                       turned ? i_->frameH : i_->sokolCtx->height());
                }
                // Game stats the game does not draw itself; the line that
                // says a spoken command was heard; the microphone's dot; the
                // flash of a screenshot asked for by voice. A picture has only the
                // stats, which the game would have drawn.
                ge::detail::EngineOverlay o;
                std::string toast;
                if (!shot) {
                    o.toast = toast = ge::appchannel::detail::commentaryToast();
                    o.toastBelow = ge::appchannel::detail::reviewCaptionTop();
                    o.mic = ge::commentary::status();
                    o.micDot = i_->micDot;
                    o.flash = g_ssFlash.level();
                    o.recLeft = ge::appchannel::detail::commentaryClipLeft();
                }
                ge::detail::drawEngineOverlay(*i_->ctx, o);
            }
#endif
            if (rot != PresentRotation::None && i_->rotator) {
                i_->rotator->end();
                i_->sokolCtx->beginFrame(i_->clearColor);
                i_->rotator->blit(rot);
            }
            if (shot) {
                // 🎯T231 App-channel screenshots are the app's frame: a
                // rotated capture is turned back before delivery.
                i_->sokolCtx->captureNextFrame(
                    [rot](const std::uint8_t* rgba, int w, int h) {
                        if (rot == PresentRotation::None || !rgba) {
                            ge::detail::deliverScreenshot(rgba, w, h);
                            return;
                        }
                        int fw = 0, fh = 0;
                        const auto frame =
                            detail::surfaceToFramePixels(rot, rgba, w, h, fw, fh);
                        ge::detail::deliverScreenshot(frame.data(), fw, fh);
                    });
            }
#ifndef NDEBUG
            // A video asked for by voice: the frames it is due, small. Not a
            // frame that is fading the flash, which would open the clip white.
            else if (int cw = 0, ch = 0;
                     !(i_->serverActive && i_->serverActive->load()) && !g_ssFlash.pending() &&
                     ge::appchannel::detail::commentaryClipWants(turned ? i_->frameW : i_->sokolCtx->width(),
                                                                 turned ? i_->frameH : i_->sokolCtx->height(), cw,
                                                                 ch)) {
                // The surface is the app's frame turned: so is the size asked.
                i_->sokolCtx->captureNextFrameScaled(
                    [rot, turned](const std::uint8_t* rgba, int w, int h) {
                        if (!turned || !rgba) {
                            ge::appchannel::detail::commentaryClipFrame(rgba, w, h);
                            return;
                        }
                        int fw = 0, fh = 0;
                        const auto frame = detail::surfaceToFramePixels(rot, rgba, w, h, fw, fh);
                        ge::appchannel::detail::commentaryClipFrame(frame.data(), fw, fh);
                    },
                    turned ? ch : cw, turned ? cw : ch);
            }
#endif
            else if (i_->serverActive && i_->serverActive->load()) {
                // 🎯T92.2.2 server mode: GPU readback for H.264 / Present.
                // Command-stream (sprite SP2S) sets capturePixels=false and
                // serialises via LiveCapture around onRender instead.
                const bool wantPx = !i_->serverCapturePixels ||
                                    i_->serverCapturePixels->load();
                if (wantPx) {
                    i_->sokolCtx->captureNextFrame(
                        [this](const std::uint8_t* px, int w, int h) {
                            if (i_->serverSink) i_->serverSink(px, w, h);
                        });
                }
            }
            // 🎯T131.5 advance framesPresented() — only when a frame really
            // went out (🎯T182.8): a nil drawable / lost surface presents
            // nothing and must not consume the render-on-demand baseline.
            const bool presented = i_->sokolCtx->endFrame();
            i_->ctx->recordPresent(presented);
#ifndef NDEBUG
            // A captured frame went to the screen without the dot or the
            // flash: a game that draws on demand draws again,
            // until the frame that is clear of the flash and has the dot.
            if (!(i_->serverActive && i_->serverActive->load())) {
                if (presented && !shot) {
                    if (g_ssFlash.level() == 1.f) SPDLOG_INFO("screenshot flash on screen");
                    g_ssFlash.shown();
                }
                if (shot || g_ssFlash.pending()) i_->ctx->requestRedraw();
            }
#endif
        });
    });
    {
        SDL_Window* win = i_->sokolCtx->window();
        // SDL_GetWindowDisplayScale = pixelDensity × displayContentScale.
        // On iOS the second factor is always 1.0, so this matches
        // SDL_GetWindowPixelDensity (== UIKit nativeScale). On Android
        // SDL exposes the surface in raw pixels (pixelDensity=1.0) and
        // the density bucket lives in displayContentScale, so this is
        // what folds Android density into pixelsPerPt.
        const float ppt = win ? SDL_GetWindowDisplayScale(win) : 1.0f;
        i_->ctx->setPixelsPerPt(ppt > 0.0f ? ppt : 1.0f);
        i_->ctx->setDeviceUiScale(computeDeviceUiScale(deviceClass(), i_->width, i_->height, ppt));
    }

#if defined(__APPLE__) && TARGET_OS_IPHONE
    // 🎯T88 Seed the background gate. If the app is launched directly into
    // the background (e.g. spyder/CLI launching the sim without bringing
    // Simulator.app forward), no DID_ENTER_BACKGROUND event ever fires —
    // the scene starts backgrounded. Without this seed the first
    // beginFrame would block on a command buffer the backgrounded scene
    // can't get. The ctor runs on the main thread on iOS (SDL_main is
    // invoked from -postFinishLaunch), so reading applicationState is safe.
    // Only Background pauses; Inactive (transient overlay / app switcher)
    // still permits Metal work, so it stays live.
    if ([UIApplication sharedApplication].applicationState
            == UIApplicationStateBackground) {
        i_->backgrounded = true;
        SPDLOG_INFO("DirectRenderHost: launched into background — render gated until foreground");
    }
#endif
    SPDLOG_INFO("DirectRenderHost: constructor complete");
}

DirectRenderHost::~DirectRenderHost() {
    if (i_->gravitySensor) {
        SDL_CloseSensor(i_->gravitySensor);
        i_->gravitySensor = nullptr;
    }
    detail::publishPresentRotation(PresentRotation::None);
    if (i_->accelSensor) {
        SDL_CloseSensor(i_->accelSensor);
        i_->accelSensor = nullptr;
    }
    if (i_->gyroSensor) {
        SDL_CloseSensor(i_->gyroSensor);
        i_->gyroSensor = nullptr;
    }
    g_backPresses.close();
#if defined(__APPLE__) && TARGET_OS_IOS
    if (i_->memoryWarningObserver) {
        [[NSNotificationCenter defaultCenter] removeObserver:i_->memoryWarningObserver];
        i_->memoryWarningObserver = nil;
    }
    ge::audio::removeAppleAudioObservers();
#endif
}

int DirectRenderHost::width() const  { return i_->width; }
int DirectRenderHost::height() const { return i_->height; }
DeviceClass DirectRenderHost::deviceClass() const {
#if (defined(__APPLE__) && TARGET_OS_IPHONE) || defined(__ANDROID__)
    // 🎯T227 The surface's size counts as well as the device: a foldable's
    // inner screen is a tablet-sized surface on a phone (iPhone Duo is the
    // phone idiom unfolded too).
    // Judged on the screen, not the surface: a letterboxed or split-screen
    // app on a tablet is still on a tablet.
    SDL_Window* win = i_->sokolCtx ? i_->sokolCtx->window() : nullptr;
    const float ppt = win ? SDL_GetWindowDisplayScale(win) : 0.0f;
    int dw = 0, dh = 0;
    i_->displaySizePx(ppt, dw, dh);
    return detail::mobileDeviceClass(SDL_IsTablet(), dw, dh, ppt);
#else
    return DeviceClass::Desktop;
#endif
}
bool DirectRenderHost::paused() const {
    // 🎯T154: viewer background over the wire (stream server) uses the same
    // paused() gate so the game does not branch on modality.
    if (detail::viewerBackgroundedFor(i_->ctx->sessionId())) return true;  // T175.8
#if defined(__APPLE__) && TARGET_OS_IPHONE
    // 🎯T88 On iOS (device + simulator) a backgrounded scene cannot get a
    // Metal command buffer — SokolContext::beginFrame would block forever
    // and the scene-update watchdog kills us. Gate the renderer on the
    // tracked background state (see Impl::backgrounded). Note the macOS
    // desktop case below still returns false: AppKit keeps the
    // CAMetalLayer live across app hide/space switches.
    return i_->backgrounded;
#elif defined(__ANDROID__)
    // Android destroys the window in the background, which kills the Vulkan
    // surface. SDL blocks the loop while paused, but frames run on either
    // side of that block with no surface to draw to. Rendering with no open
    // pass fails sokol validation every draw and ends in a SIGSEGV.
    return i_->sokolCtx && !i_->sokolCtx->ready();
#else
    // macOS desktop direct: CAMetalLayer survives hide.
    return false;
#endif
}
const Context& DirectRenderHost::context() const { return *i_->ctx; }

SafeAreaInsets DirectRenderHost::uiSafeInsetsInPts() const {
    // SDL3's safe area on Android unions systemBars + systemGestures
    // + mandatorySystemGestures + tappableElement + displayCutout —
    // the full input-safe rectangle. iOS reports its own safeAreaInsets
    // (cutouts + home indicator). Either way, this is what we want
    // for uiSafeRectInPts: the strictest "place interactive UI here" zone.
    //
    // Unit asymmetry between platforms (🎯T81):
    //   iOS: SDL_GetWindowSafeArea + SDL_GetWindowSize return point-space
    //        values (OS-logical coords), so the raw deltas are pt.
    //   Android: the SDL3 backend has pixelDensity=1.0 and exposes the
    //        surface in raw pixels (density bucket lives in
    //        displayContentScale instead — same convention that forces
    //        ppt = SDL_GetWindowDisplayScale in setPixelsPerPt above).
    //        We must divide each inset by ppt to land in pt.
    // drawSafeInsetsInPts() handles the same asymmetry below.
    SafeAreaInsets out{};
    if (!i_->sokolCtx) return out;
    SDL_Window* win = i_->sokolCtx->window();
    if (!win) return out;
    SDL_Rect safe{};
    if (!SDL_GetWindowSafeArea(win, &safe)) return out;
    int winW = 0, winH = 0;
    SDL_GetWindowSize(win, &winW, &winH);
    if (winW <= 0 || winH <= 0) return out;
    // Insets = the distance from each edge to the safe rect edge.
    // Screen is y-down (SDL convention), so the OS-supplied "top" inset
    // goes into the smaller-y edge field (y0), "bottom" into y1.
    auto ptInset = [](int v) {
        return v <= 0 ? 0.0f : std::ceil(float(v));
    };
    out.x0 = ptInset(safe.x);                 // left in y-down
    out.x1 = ptInset(winW - safe.x - safe.w); // right
    out.y0 = ptInset(safe.y);                 // top
    out.y1 = ptInset(winH - safe.y - safe.h); // bottom
#if defined(__ANDROID__)
    const float ppt = (SDL_GetWindowDisplayScale(win) > 0.0f)
                      ? SDL_GetWindowDisplayScale(win) : 1.0f;
    // Prefer the activity's insets, which leave out the optional
    // left/right back-swipe zones of gesture navigation: taps there are
    // fine, and counting them made uiSafe ~30 dp narrower a side on
    // gesture-nav phones than on 3-button ones. SDL's union is the
    // fallback (pre-API 30, or before the first insets pass).
    SafeAreaInsets jni{};
    if (queryUiSafeInsets(jni)) out = jni;
    out = {out.y0 / ppt, out.y1 / ppt, out.x0 / ppt, out.x1 / ppt};
#endif

#if defined(__APPLE__) && TARGET_OS_IOS
    // iOS's SDL_GetWindowSafeArea reports only the static-chrome insets
    // (notch / status bar / home indicator). It does NOT include the
    // ~20pt top edge where Control / Notification Center swipe-down
    // captures touches, nor the ~34pt bottom edge around the home
    // indicator where edge-swipe gestures defer the first touch.
    //
    // Apple doesn't expose those zones via any public API. The honest
    // approximation is to enforce HIG-documented minimum clearances on
    // top and bottom: if the OS-reported safe area already covers them
    // (e.g. an iPhone notch leaves ~47pt at the top), keep the larger
    // value; otherwise floor at the gesture-zone constant. max() per
    // edge — not addition — so notched devices aren't double-inset.
    //
    // Constants from Apple's HIG / WWDC guidance; no runtime query
    // exists. Re-tune if Apple changes the deferral region in a future
    // iOS version.
    constexpr float kIosTopGesturePt    = 20.0f;
    constexpr float kIosBottomGesturePt = 34.0f;
    out.y0 = std::max(out.y0, kIosTopGesturePt);
    out.y1 = std::max(out.y1, kIosBottomGesturePt);
#endif

    return out;
}

SafeAreaInsets DirectRenderHost::drawSafeInsetsInPts() const {
    // Display-cutout-only insets in pt — what physically obscures pixels.
    // On Android we query WindowInsets.Type.displayCutout() via JNI
    // (gesture / tappable zones excluded). On iOS / desktop we fall
    // back to the full SDL safe area — iOS doesn't decompose its
    // safeAreaInsets cleanly so drawSafeRectInPts == uiSafeRectInPts there.
#if defined(__ANDROID__)
    // queryDisplayCutoutInsets returns pixel units (Android's WindowInsets
    // uses px). Divide by pixelsPerPt to convert to pt. (🎯T60)
    const SafeAreaInsets px = queryDisplayCutoutInsets();
    SDL_Window* win = i_->sokolCtx ? i_->sokolCtx->window() : nullptr;
    const float ppt = (win && SDL_GetWindowDisplayScale(win) > 0.0f)
                      ? SDL_GetWindowDisplayScale(win) : 1.0f;
    return {px.y0 / ppt, px.y1 / ppt, px.x0 / ppt, px.x1 / ppt};
#else
    return uiSafeInsetsInPts();
#endif
}

void DirectRenderHost::send(const wire::SessionConfig& cfg) {
    // iPadOS 26 ignores Info.plist orientation restrictions on iPad — the
    // only working lock is the prefersInterfaceOrientationLocked swizzle in
    // player_orientation_ios.mm. See ge/CLAUDE.md "iOS orientation lock".
    playerForceOrientation(cfg.orientation);  // 0 = no-op
    // Sensors are opened in the constructor from SessionHostConfig.
    // Sensor-frame rotation is keyed on the LIVE display orientation in
    // pumpEvents — cfg.orientation is just the lock request, not ground
    // truth, and tells us nothing in the no-lock case.
}

void DirectRenderHost::setEventHandler(std::function<void(const SDL_Event&)> h) {
    h = detail::GestureDispatch::wrap(std::move(h));
    if (i_->sensorTraceOn) {
        auto* impl = i_.get();
        h = [impl, inner = std::move(h)](const SDL_Event& e) {
            if (e.type == SDL_EVENT_SENSOR_UPDATE && impl->sensorTraceOn) {
                using namespace std::chrono;
                const auto eus = duration_cast<microseconds>(
                    system_clock::now().time_since_epoch()).count();
                impl->sensorTrace << "{\"k\":\"sensor\",\"t_ms\":"
                                  << SDL_GetTicks() << ",\"e_us\":" << eus
                                  << ",\"gx\":"
                                  << e.sensor.data[0] << ",\"gy\":"
                                  << e.sensor.data[1] << "}\n";
                impl->sensorTrace.flush();
            }
            inner(e);
        };
    }
#ifndef NDEBUG
    // Review mode's pill takes its own touches before the app sees them. Inside
    // the rotation below, so it reads them in the frame the app draws.
    h = [inner = std::move(h)](const SDL_Event& e) {
        if (ge::appchannel::detail::reviewEvent(e)) return;
        inner(e);
    };
#endif
    // 🎯T231 Outermost: pointer and sensor events reach the app (and the
    // sensor trace) in the frame it draws. Every path to the app — SDL
    // events, AccelSynth's emits, scripted input, re-asserted samples — goes
    // through here.
    if (i_->rotateAllowed) {
        auto* impl = i_.get();
        h = [impl, inner = std::move(h)](const SDL_Event& e) {
            if (impl->presentRot == PresentRotation::None) {
                inner(e);
                return;
            }
            SDL_Event c = e;
            const la::float2 win = impl->windowPts();
            detail::surfaceToFrameEvent(impl->presentRot, c, win.x, win.y);
            inner(c);
        };
    }
    i_->eventHandler = h;
    if (i_->synth) i_->synth->setEmit(h);
}

void DirectRenderHost::setBackPressedHandler(std::function<bool()> h) {
    if (h) {
        h = [game = std::move(h)] {
            bool used = true;
            ge::guardCallback("onBackPressed", [&] { used = game(); });  // 🎯T136
            return used;
        };
    }
    i_->onBackPressed = std::move(h);
    g_backPresses.open(static_cast<bool>(i_->onBackPressed));
}

void DirectRenderHost::stopBackPresses() { g_backPresses.close(); }

void DirectRenderHost::setMemoryWarningHandler(
        std::function<void(MemoryPressureLevel)> h) {
    i_->onMemoryWarning = std::move(h);
#if defined(__APPLE__) && TARGET_OS_IOS
    if (i_->onMemoryWarning && !i_->memoryWarningObserver) {
        i_->memoryWarningObserver =
            [[NSNotificationCenter defaultCenter]
                addObserverForName:UIApplicationDidReceiveMemoryWarningNotification
                            object:nil
                             queue:nil
                        usingBlock:^(NSNotification*) {
                            // iOS reports a single ungraded warning;
                            // bubble as Critical.
                            g_pendingMemoryWarning.store(
                                int(MemoryPressureLevel::Critical));
                        }];
    }
#endif
}

void DirectRenderHost::setServerFrameSink(
        std::function<void(const std::uint8_t*, int, int)> fn,
        std::atomic<bool>* active,
        std::atomic<bool>* capturePixels,
        std::atomic<bool>* viewerNativeSize) {
    i_->serverSink = std::move(fn);
    i_->serverActive = active;
    i_->serverCapturePixels = capturePixels;
    i_->serverViewerNativeSize = viewerNativeSize;
}

void DirectRenderHost::setViewerMetricsStore(ViewerMetricsStore* store) {
    i_->viewerMetrics = store;
}

void DirectRenderHost::setMotionStore(MotionStore* store) {
    i_->motionStore = store;
}

void DirectRenderHost::setArmStateSink(std::function<void(bool)> sink) {
    i_->armStateSink = std::move(sink);
}

void DirectRenderHost::pumpEvents() {
    // 🎯T156.6: scripted input (parity oracle) enters the same SDL queue
    // as OS input — no separate delivery path.
    if (i_->inputScript && !i_->inputScript->done()) {
        i_->inputScript->poll(static_cast<uint32_t>(SDL_GetTicks()),
                              [this](const SDL_Event& e) {
                                  if (e.type == SDL_EVENT_SENSOR_UPDATE) {
                                      // Script SENSOR speaks screen frame —
                                      // the same boundary the player forwards
                                      // real samples at. Bypass the raw
                                      // device-frame rotation below.
                                      if (i_->eventHandler) i_->eventHandler(e);
                                      return;
                                  }
                                  if (e.type == SDL_EVENT_QUIT) {
                                      SDL_Event ev = e;
                                      SDL_PushEvent(&ev);
                                      return;
                                  }
                                  // Scripted device input: deliver through
                                  // the synth/handler directly. Real host
                                  // input is dropped below while a script
                                  // is active, so oracle runs are
                                  // deterministic even on a busy desktop.
                                  if (i_->synth && i_->synth->handle(e))
                                      return;
                                  if (i_->eventHandler) i_->eventHandler(e);
                              });
    }
    // Drain off-thread OS events first so back / memory-warning
    // callbacks see a coherent game state without racing the SDL
    // event drain below.
    // What Back changed must show in a game that renders on demand too.
    if (drainBackPresses(g_backPresses, i_->onBackPressed, leaveGame) && i_->ctx)
        i_->ctx->markRedraw();
    int mem = g_pendingMemoryWarning.exchange(-1);
    if (mem >= 0 && i_->onMemoryWarning) {
        i_->onMemoryWarning(static_cast<MemoryPressureLevel>(mem));
    }
#if defined(__ANDROID__)
    // 🎯T43: drain Android audio focus change (set from Java's
    // OnAudioFocusChangeListener via nativeOnAudioFocusChange).
    int focusDelta = g_pendingAudioFocusChange.exchange(0);
    if (focusDelta < 0) {
        ge::audio::onAudioFocusLost();
    } else if (focusDelta > 0) {
        ge::audio::onAudioFocusGained();
    }
#endif

    // 🎯T88 While backgrounded on iOS the run loop has nothing to draw, so
    // block on the first event rather than spin: SDL does not block ge's
    // loop on iOS the way it does on Android, so a naive paused()->continue
    // would burn 100% CPU (and earn a CPU-usage watchdog kill) until the OS
    // suspends us. SDL_WaitEventTimeout idles the thread at ~0% CPU and
    // wakes within one event of foregrounding; the timeout bounds how long
    // we wait before the loop re-checks shouldQuit. The first delivered
    // event clears `blocking` so the remaining queue drains non-blocking.
    // Desktop: paused() is false, so this is always a plain poll. Android:
    // paused() is true from the window going until SDL reports it restored.
    constexpr int kPausedWaitMs = 250;
    // 🎯T88 paused (backgrounded) OR 🎯T132 idle (consumer opted out of
    // continuous rendering and no redraw is pending): block on the event source
    // instead of spinning. SDL_WaitEventTimeout idles at ~0% CPU and bounds the
    // shouldQuit re-check; the first delivered event clears `blocking` so the
    // rest of the queue drains non-blocking.
    // 🎯T131.1 Stay awake (poll, don't block) while a render trigger is active —
    // a still-awake physics sim / moving animation keeps the loop at full rate
    // until it settles, at which point all triggers go false and we idle.
    const bool onDemandIdle = i_->ctx && !i_->ctx->continuousRendering() &&
                              !i_->ctx->redrawPending() &&
                              !i_->ctx->anyRenderTriggerActive();
    bool blocking = paused() || onDemandIdle;
#if defined(__EMSCRIPTEN__)
    // 🎯T157 The browser main thread must never block: requestAnimationFrame
    // paces the loop (and stops entirely while the tab is hidden), so
    // poll-only is both safe and cheap — an on-demand-idle tick that skips
    // the render bracket does no GPU work.
    blocking = false;
#endif
    bool sawRealEvent = false;
    SDL_Event e;
    for (;;) {
        bool have = blocking ? SDL_WaitEventTimeout(&e, kPausedWaitMs)
                             : SDL_PollEvent(&e);
        if (!have) break;
        blocking = false;
        // 🎯T132 Drop the redraw-wake sentinel — requestRedraw() already set the
        // pending flag; this event exists only to wake a blocked WaitEvent.
        if (e.type == SDL_EVENT_USER && e.user.code == Context::kRedrawEventCode) {
            continue;
        }
        // 🎯T132/T134 Resume rendering on a real event — but a continuous sensor
        // stream (accelerometer) isn't discrete input demanding a frame, so it
        // doesn't force a redraw on a static screen (see eventResumesRendering).
        if (detail::eventResumesRendering(e)) sawRealEvent = true;
        if (e.type == SDL_EVENT_QUIT) {
            i_->quit = true;
            continue;
        }
        // 🎯T7: iOS background/foreground audio lifecycle.
        // SDL fires these events on iOS (not Android) when the app moves
        // to the background / returns to foreground. Route to ge::audio
        // before continuing so audio silencing is immediate.
        if (e.type == SDL_EVENT_DID_ENTER_BACKGROUND) {
            ge::audio::onBackground();
            ge::appchannel::detail::commentaryBackground(true);  // no microphone off screen
            i_->backgrounded = true;   // 🎯T88 gate the renderer
            // Drain presses so the display isn't left pinned at max
            // refresh across the background transition (mirrors Android).
            i_->refreshRateBoost.drainPresses();
            continue;
        }
        if (e.type == SDL_EVENT_DID_ENTER_FOREGROUND) {
            ge::audio::onForeground();
            ge::appchannel::detail::commentaryBackground(false);
            // 🎯T108: drop the SokolContext's stale Metal drawable ref so
            // the first foreground beginFrame acquires a fresh one rather
            // than reusing a pre-background reference that renders black.
            // Also re-sync our shadow of the layer dimensions in case the
            // OS rotated/resized while we were backgrounded (mirrors the
            // Android FOCUS_GAINED branch's width/height sync below).
            if (i_->sokolCtx) {
                i_->sokolCtx->onForeground();
                i_->width  = i_->sokolCtx->width();
                i_->height = i_->sokolCtx->height();
            }
            i_->backgrounded = false;  // 🎯T88 resume rendering
            continue;
        }
        // Activity lifecycle on Android. SDL3 doesn't deliver the
        // higher-level SDL_EVENT_DID_ENTER_BACKGROUND/_FOREGROUND
        // events to the C side on Android (only iOS); we use the
        // window-level focus + minimize/restore events instead.
        // FOCUS_LOST is the earliest signal we get when the activity
        // starts backgrounding — gate the renderer immediately so a
        // dead surface doesn't get drawn into.
        if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST ||
            e.type == SDL_EVENT_WINDOW_HIDDEN     ||
            e.type == SDL_EVENT_WINDOW_MINIMIZED) {
            ge::audio::onBackground();  // 🎯T7: silence audio on Android background
            // 🎯T63 Drain presses so we don't leave the display pinned
            // at max refresh after a background transition.
            i_->refreshRateBoost.drainPresses();
            // Off the screen closes the microphone. Losing focus alone does
            // not: the permission prompt that opens it takes the focus.
            if (e.type != SDL_EVENT_WINDOW_FOCUS_LOST) ge::appchannel::detail::commentaryBackground(true);
#if defined(__ANDROID__)
            // Minimised is SDL's word for the activity pausing, which is
            // when Android destroys the window. Losing focus alone is not
            // that (a shade, a split screen), so it does not stop the
            // renderer.
            if (e.type == SDL_EVENT_WINDOW_MINIMIZED) i_->sokolCtx->onBackground();
#endif
            continue;
        }
        if (e.type == SDL_EVENT_WINDOW_RESTORED   ||
            e.type == SDL_EVENT_WINDOW_FOCUS_GAINED ||
            e.type == SDL_EVENT_WINDOW_SHOWN) {
            ge::audio::onForeground();  // 🎯T7: resume audio on Android foreground
            ge::appchannel::detail::commentaryBackground(false);
#if defined(__ANDROID__)
            // Restored is SDL's word for the activity resuming with its
            // window ready: the first moment a surface can be made on the
            // new ANativeWindow.
            if (e.type == SDL_EVENT_WINDOW_RESTORED) i_->sokolCtx->onForeground();
#endif
            // sokolCtx may have picked up a resized backbuffer; sync our
            // view of it so the next frame's viewports match.
            i_->width  = i_->sokolCtx->width();
            i_->height = i_->sokolCtx->height();
            continue;
        }
        // Any event that could signal a drawable-size change. On iOS the
        // definitive one is SDL_EVENT_WINDOW_METAL_VIEW_RESIZED — the
        // CAMetalLayer's drawableSize is only guaranteed current by then.
        // Stage the new size; apply at frame boundary.
        if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
            e.type == SDL_EVENT_WINDOW_RESIZED ||
            e.type == SDL_EVENT_WINDOW_METAL_VIEW_RESIZED) {
            int newW = 0, newH = 0;
            if (SDL_Window* w = i_->sokolCtx->window())
                SDL_GetWindowSizeInPixels(w, &newW, &newH);
            if (newW > 0 && newH > 0 &&
                (newW != i_->width || newH != i_->height)) {
                i_->pendingResize = true;
                i_->pendingW = newW;
                i_->pendingH = newH;
            }
            continue;
        }
        // Oracle determinism: while a script drives this host, real device
        // input (keys/mouse/finger/sensor) is dropped — the script is the
        // sole input source. Window/lifecycle events still flow.
        if (i_->inputScript) {
            switch (e.type) {
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP:
            case SDL_EVENT_MOUSE_MOTION:
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
            case SDL_EVENT_MOUSE_WHEEL:
            case SDL_EVENT_FINGER_DOWN:
            case SDL_EVENT_FINGER_UP:
            case SDL_EVENT_FINGER_MOTION:
            case SDL_EVENT_FINGER_CANCELED:
            case SDL_EVENT_SENSOR_UPDATE:
                continue;
            default:
                break;
            }
        }
#if defined(__ANDROID__)
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP ||
            e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_WHEEL)
            detail::mousePixelsToPoints(e, detail::windowUnitsPerPoint(i_->ctx->pixelsPerPt()));
#endif
        // 🎯T231 The private gravity accelerometer is the host's, not the app's.
        if (e.type == SDL_EVENT_SENSOR_UPDATE && i_->gravitySensor &&
            e.sensor.which == SDL_GetSensorID(i_->gravitySensor)) {
            continue;
        }
        if (i_->synth && i_->synth->handle(e)) continue;
        // 🎯T219.1 Gyroscope samples are not the accelerometer: the accel
        // authority below (sensor_control, synth ownership) does not apply.
        // Direct: rotate to the screen frame like the accelerometer. Stream:
        // ServerSession already framed them by the glass's orientation.
        if (sensorEventType(e) == SDL_SENSOR_GYRO) {
            if (!(i_->serverActive && i_->serverActive->load())) {
                ge::rotateAccelToScreen(sensorOrientation(i_->sokolCtx->window(), i_->androidRotation),
                                        e.sensor.data);
            }
        } else if (e.type == SDL_EVENT_SENSOR_UPDATE) {
            // Fine-grained accel authority (app-channel sensor_control):
            //   passthrough — real + synthetic both flow (default)
            //   override    — drop real samples; synthetic / latch only
            //   mute        — drop all SENSOR_UPDATE; neutral sample applied below
            using ge::detail::SensorStreamMode;
            using ge::detail::kSyntheticAccelWhich;
            const auto mode = ge::detail::accelStreamMode(i_->ctx->sessionId());  // T175.7
            const bool synthetic =
                static_cast<std::uint32_t>(e.sensor.which) == kSyntheticAccelWhich;
            if (mode == SensorStreamMode::Mute) {
                continue;
            }
            if (mode == SensorStreamMode::Override && !synthetic) {
                continue;
            }
            // AccelSynth setEmit path arrives already screen-framed; those
            // events are not SENSOR_UPDATE. Server mode: player already
            // screen-framed wire samples — do not re-rotate with host display.
            if (!(i_->serverActive && i_->serverActive->load())) {
                const SDL_DisplayOrientation o =
                    sensorOrientation(i_->sokolCtx->window(), i_->androidRotation);
                ge::detail::SensorFrameSample rec;
                if (!synthetic) {
                    std::memcpy(rec.device, e.sensor.data, sizeof rec.device);
                }
                ge::rotateAccelToScreen(o, e.sensor.data);
                if (!synthetic) {
                    // 🎯T232 what the device said vs what the app was told.
                    const std::uint32_t sid = i_->ctx->sessionId();
                    rec.samples = ge::detail::sensorFrame(sid).samples + 1;
                    rec.displayRotation = i_->androidRotation;
                    rec.orientation = int(o);
                    rec.presentRotation = int(i_->presentRot);
                    std::memcpy(rec.screen, e.sensor.data, sizeof rec.screen);
                    ge::detail::recordSensorFrame(sid, rec);
                }
            }
        }
        // 🎯T63 High-refresh-rate during press.
        // Mouse-to-touch emulation is disabled at startup. Count real mouse
        // buttons on mobile and desktop, ignoring SDL's duplicate mouse
        // events for touches already counted by the finger path.
        if (e.type == SDL_EVENT_FINGER_DOWN) {
            i_->refreshRateBoost.engagePress();
        } else if (e.type == SDL_EVENT_FINGER_UP ||
                   e.type == SDL_EVENT_FINGER_CANCELED) {
            i_->refreshRateBoost.releasePress();
        } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            if (e.button.which != SDL_TOUCH_MOUSEID) {
                i_->refreshRateBoost.engagePress();
            }
        } else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
            if (e.button.which != SDL_TOUCH_MOUSEID) {
                i_->refreshRateBoost.releasePress();
            }
        }
        const auto toGame = [&](const SDL_Event& ev) {
            if (!i_->eventHandler) return;
            if (ev.type == SDL_EVENT_FINGER_DOWN) i_->refreshEdgeZones();
            i_->edgeGuard.filter(ev, [&](const SDL_Event& d) {
                ge::guardCallback("onEvent", [&] { i_->eventHandler(d); });  // 🎯T136
            });
        };
#ifndef NDEBUG
        // The commentary microphone's mute gesture is not the game's touch.
        if (ge::appchannel::detail::commentaryEvent(e, toGame)) continue;
#endif
        toGame(e);
    }
    // SDL queues a synthetic mouse event with the finger event it mirrors;
    // anything still unpaired after the drain goes out now.
    if (i_->eventHandler) {
        i_->edgeGuard.flushMouse([&](const SDL_Event& d) {
            ge::guardCallback("onEvent", [&] { i_->eventHandler(d); });
        });
    }

    // Fine-grained accel authority: while override/mute, re-assert one sample
    // each pump so the game holds the scripted tilt without flood-inject.
    // Device-frame values are rotated to screen frame like a real sample.
    if (i_->eventHandler && i_->wantAccelInput) {
        using ge::detail::SensorStreamMode;
        using ge::detail::kSyntheticAccelWhich;
        const auto mode = ge::detail::accelStreamMode(i_->ctx->sessionId());  // T175.7
        float data[3] = {0.f, 0.f, 0.f};
        bool emit = false;
        if (mode == SensorStreamMode::Mute) {
            emit = true; // neutral (0,0,0)
        } else if (mode == SensorStreamMode::Override) {
            float lx = 0.f, ly = 0.f, lz = 0.f;
            if (ge::detail::accelLatch(i_->ctx->sessionId(), lx, ly, lz)) {  // T175.7
                data[0] = lx;
                data[1] = ly;
                data[2] = lz;
                emit = true;
            }
            // Override without a latch yet: invent nothing; wait for sample.
        }
        if (emit) {
            if (!(i_->serverActive && i_->serverActive->load())) {
                ge::rotateAccelToScreen(sensorOrientation(i_->sokolCtx->window(), i_->androidRotation), data);
            }
            SDL_Event se{};
            se.type = SDL_EVENT_SENSOR_UPDATE;
            se.sensor.which = static_cast<SDL_SensorID>(kSyntheticAccelWhich);
            se.sensor.data[0] = data[0];
            se.sensor.data[1] = data[1];
            se.sensor.data[2] = data[2];
            ge::guardCallback("onEvent", [&] { i_->eventHandler(se); });
            sawRealEvent = true;
        }
    }

    // 🎯T132 Any real event (input, resize, lifecycle) resumes rendering: mark a
    // redraw so the run loop's on-demand skip renders the next frame. No-op in
    // continuous mode (the loop never consumes the flag there).
    if (sawRealEvent && i_->ctx) i_->ctx->markRedraw();
    // 🎯T227 A hinge report arrived (it can come with no SDL event: a
    // half-open fold does not resize the window). Render so the layout pass
    // runs and onLayoutChange sees it.
    if (g_layoutWake.exchange(false) && i_->ctx) i_->ctx->markRedraw();
    // 🎯T231 While rotated, the player turning the device must turn the
    // frame even when the game renders on demand: sensor samples alone do not
    // ask for a frame, so check the side here (every pump, cheap) and ask for
    // one when gravity says it should change. refreshFrame applies it.
    if (i_->rotateAllowed && i_->presentRot != PresentRotation::None && i_->ctx) {
        float g[3] = {0, 0, 0};
        if (i_->surfaceGravity(g)) {
            detail::GravitySide probe = i_->gravity;
            if (probe.update(g[0], g[1]) != i_->presentRot) i_->ctx->markRedraw();
        }
    }
}

void DirectRenderHost::refreshFrame(float dt) {
    // While the activity is backgrounded the swap chain is gone (Android)
    // and any draw work will reference a stale ANativeWindow and crash on
    // present. Skip everything; SDL3 also blocks the main loop on Android
    // during background, so this path is mostly a no-op until the OS
    // resumes us.
    if (paused()) return;

#if defined(__ANDROID__)
    i_->androidRotation = androidDisplayRotation();
#endif

    // Adopt any staged resize at the frame boundary so the Context dims
    // line up with what the next pass renders into. SokolContext itself
    // re-syncs the CAMetalLayer drawableSize each beginFrame, so we just
    // need to update our local mirror.
    if (i_->pendingResize) {
        SPDLOG_INFO("DirectRenderHost: resize {}x{} -> {}x{}",
                    i_->width, i_->height, i_->pendingW, i_->pendingH);
        i_->width = i_->pendingW;
        i_->height = i_->pendingH;
        i_->pendingResize = false;
    }

    // Drive AccelSynth ease-back even when no tilt is being applied —
    // it still emits SDL_EVENT_SENSOR_UPDATE events the game consumes.
    //
    // 🎯T94 Presentation tilt: expose the synth's contribution as a radians
    // angle-vector for ge::ortho::tilt. The synth only exists when no real
    // accelerometer was found, so this is {0,0} on real-accel platforms — the
    // view tilts only where there's no physical tilt to double up on. Small
    // deadzone (0.7 px) mirrors the player composite's threshold.
    // 🎯T156.2 Seat sensor authority: while a primary seat is attached, its
    // DeviceInfo capability decides this virtual device's sensor story.
    // Glass declares an accelerometer → its real stream is the authority and
    // no synth exists. Glass declares none → synth, with arm policy from the
    // seat's device class. Detach reverts to the local device's facts.
    if (i_->wantAccelInput) {
        const bool seatAttached =
            i_->serverActive && i_->serverActive->load() &&
            i_->viewerMetrics && i_->viewerMetrics->valid.load();
        if (seatAttached) {
            const ViewerWindow v = i_->viewerMetrics->snapshot();
            if (v.hasAccelerometer) {
                if (i_->synth) {
                    i_->synth.reset();
                    SPDLOG_INFO("DirectRenderHost: seat declares a real "
                                "accelerometer — synth destroyed; the glass "
                                "is the sensor authority");
                }
            } else {
                if (!i_->synth) {
                    i_->synth.emplace();
                    i_->synth->setWindow(i_->sokolCtx->window());
                    if (i_->eventHandler) i_->synth->setEmit(i_->eventHandler);
                    SPDLOG_INFO("DirectRenderHost: seat declares no "
                                "accelerometer — gesture synthesis enabled");
                }
                i_->synth->setArmOnPrimary(
                    v.deviceClass == DeviceClass::Phone ||
                    v.deviceClass == DeviceClass::Tablet);
            }
            if (!i_->seatAuthorityLogged) {
                i_->seatAuthorityLogged = true;
                SPDLOG_INFO("DirectRenderHost: seat sensor authority = {}",
                            v.hasAccelerometer ? "glass accelerometer"
                                               : "host AccelSynth");
            }
        } else {
            // Seat authority departed: neutralize gravity so the game does
            // not keep integrating the seat's last sensor sample forever
            // (observed: a detached glass left |g|≈94 latched and the buggy
            // ran off-world indefinitely). Lifecycle plumbing, not sensor
            // semantics — equivalent to the device being laid flat.
            if (i_->seatAuthorityLogged && i_->eventHandler) {
                SDL_Event ze{};
                ze.type = SDL_EVENT_SENSOR_UPDATE;
                i_->eventHandler(ze);
                SPDLOG_INFO("DirectRenderHost: seat detached — gravity "
                            "neutralized");
            }
            i_->seatAuthorityLogged = false;
            // Unattached (or direct): local device facts.
            if (!i_->accelSensor && !i_->synth) {
                i_->synth.emplace();
                i_->synth->setWindow(i_->sokolCtx->window());
                if (i_->eventHandler) i_->synth->setEmit(i_->eventHandler);
                i_->synth->setArmOnPrimary(localDeviceTouchFirst());
            }
        }
    }

    la::float2 presentationTilt{0.0f, 0.0f};
    if (i_->synth) {
        // Stream: denormalize finger 0–1 against the *player* surface
        // (DeviceInfo), not the host Mac window — same units as direct on
        // that device. Direct: setWindow already tracks local pixels.
        if (i_->serverActive && i_->serverActive->load() &&
            i_->viewerMetrics && i_->viewerMetrics->valid.load()) {
            const ViewerWindow v = i_->viewerMetrics->snapshot();
            if (v.w >= 2 && v.h >= 2)
                i_->synth->setSurfacePixels(v.w, v.h);
        }
        i_->synth->update();
        const Tilt t = i_->synth->current();
        if (std::sqrt(t.x * t.x + t.y * t.y) > 0.7f) {
            // AccelSynth's tilt is raw mouse displacement from the press point;
            // the view follows it. X maps directly (drag right → view tilts
            // right). Y is negated because SDL mouse-y grows downward, opposite
            // the presentation-tilt's y-up "tilt forward/back" sense.
            presentationTilt = la::float2{t.x, -t.y} * kTiltRadPerPixel;
        }
    }
    if (i_->sensorTraceOn) {
        i_->sensorTrace << "{\"k\":\"tilt\",\"t_ms\":" << SDL_GetTicks()
                        << ",\"x\":" << presentationTilt.x
                        << ",\"y\":" << presentationTilt.y << "}\n";
    }

    // 🎯T158: signal AccelSynth arm transitions to the primary glass while
    // a seat is attached (initial state included per attach).
    if (i_->armStateSink) {
        const bool seatAttached =
            i_->serverActive && i_->serverActive->load() &&
            i_->viewerMetrics && i_->viewerMetrics->valid.load();
        if (seatAttached) {
            const bool armedNow = i_->synth && i_->synth->armed();
            if (!i_->armSentValid || armedNow != i_->armSent) {
                i_->armStateSink(armedNow);
                i_->armSent = armedNow;
                i_->armSentValid = true;
            }
        } else {
            i_->armSentValid = false;
        }
    }

    // 🎯T101 The swap-chain pass is no longer opened here — the game opens it
    // via Context::swapchainPass() at the top of onRender (see the factory
    // installed in initialize()). This method only refreshes per-frame Context
    // state (post-resize + current insets) so onUpdate / onRender accessors
    // observe live values.
    //
    // Stream path: when a player has advertised DeviceInfo, publish that
    // surface into Context (draw/ui safe, device class, ui scale). Physical
    // path keeps the local OS. Compile-time backend is still
    // app vs server; this is discovery *source*, not a public switch.
    if (i_->ctx) {
        SDL_Window* win = i_->sokolCtx->window();
        const float hostPpt = win ? SDL_GetWindowDisplayScale(win) : 1.0f;
        const float ppt = hostPpt > 0.0f ? hostPpt : 1.0f;

        const bool streaming =
            i_->serverActive && i_->serverActive->load() &&
            i_->viewerMetrics && i_->viewerMetrics->valid.load();
        if (streaming) {
            const ViewerWindow v = i_->viewerMetrics->snapshot();
            const float viewerPpt = v.pixelRatio > 0.f ? v.pixelRatio : 1.f;
            const bool nativeGlass =
                i_->serverViewerNativeSize && i_->serverViewerNativeSize->load();

            // A headless host (🎯T128.6) has no window; its surface is the
            // virtual size alone, which only the viewer-native rung uses.
            if (v.w >= 2 && v.h >= 2 && (win || nativeGlass)) {
                int nw = i_->width;
                int nh = i_->height;
                if (nativeGlass) {
                    // 🎯T204.4 Command-stream rung: adopt the viewer's exact
                    // pixel dimensions and pixel ratio. Captured swapchain
                    // passes, viewports, and scissors are in viewer pixels so
                    // replay needs no scaling and input maps 1:1.
                    nw = v.w;
                    nh = v.h;
                } else {
                    // Explicit H.264 size policy (🎯T204.4): match viewer
                    // aspect, capped at GE_H264_MAX_EDGE (default 2048 px on
                    // the long edge; set GE_H264_MAX_EDGE=0 for unclipped
                    // viewer size), rounded to even dimensions for H.264 4:2:0.
                    static const int h264MaxEdge = [] {
                        if (const char* e = std::getenv("GE_H264_MAX_EDGE")) {
                            return std::atoi(e);
                        }
                        return 2048;
                    }();
                    const int maxEdge = (h264MaxEdge > 0)
                        ? std::min(std::max(v.w, v.h), h264MaxEdge)
                        : std::max(v.w, v.h);
                    const float targetA = float(v.w) / float(v.h);
                    if (targetA >= 1.f) {
                        nw = maxEdge;
                        nh = std::max(2, int(std::lround(float(maxEdge) / targetA)));
                    } else {
                        nh = maxEdge;
                        nw = std::max(2, int(std::lround(float(maxEdge) * targetA)));
                    }
                    nw &= ~1;
                    nh &= ~1;
                }

                if (nw != i_->width || nh != i_->height) {
                    SPDLOG_INFO("DirectRenderHost: surface → {} {}x{} (viewer {}x{} @{}x)",
                                nativeGlass ? "viewer-native (cmdstream)" : "h264-policy",
                                nw, nh, v.w, v.h, viewerPpt);
                    i_->width = nw;
                    i_->height = nh;
                    if (nativeGlass) {
                        // Bypass macOS NSWindow screen-height clamping so
                        // portrait phones (e.g. 1170×2532) and tablets
                        // (2560×1600) render at exact viewer pixels.
                        i_->sokolCtx->setVirtualSize(nw, nh);
                    } else if (win) {
                        i_->sokolCtx->setVirtualSize(nw, nh);
                        float dens = SDL_GetWindowPixelDensity(win);
                        if (dens <= 0.f) dens = 1.f;
                        const int ptW = std::max(1, int(std::lround(float(nw) / dens)));
                        const int ptH = std::max(1, int(std::lround(float(nh) / dens)));
                        SDL_SetWindowSize(win, ptW, ptH);
                    }
                }
            }

            const float effectivePpt = nativeGlass ? viewerPpt : ppt;
            // 🎯T204.5 A glass that does not honour the game's lock (Android
            // 16+ large screens, the iPhone Duo's inner screen) gets the same
            // rotated presentation as a direct host (🎯T231): the game draws
            // its own aspect and the server turns the frame onto the glass.
            // The glass sends no gravity, so the frame's bottom goes on the
            // right edge. Command-stream rung only (viewer-native surface).
            PresentRotation rot = PresentRotation::None;
            if (nativeGlass && i_->rotateAllowed &&
                detail::shouldRotate(i_->rotateWantPortrait, i_->width, i_->height,
                                     i_->rotateMinAspect)) {
                rot = PresentRotation::BottomRight;
            }
            if (rot != i_->presentRot) {
                SPDLOG_INFO("DirectRenderHost: stream presentation {} (glass {}x{})",
                            rot == PresentRotation::None ? "unrotated"
                                                         : "rotated, bottom on the right edge",
                            i_->width, i_->height);
                if (rot == PresentRotation::None && i_->rotator) i_->rotator->release();
                i_->presentRot = rot;
                detail::publishPresentRotation(rot);
            }
            detail::frameSize(rot, i_->width, i_->height, i_->frameW, i_->frameH);
            i_->streamSurfacePts = la::float2{float(i_->width) / effectivePpt,
                                              float(i_->height) / effectivePpt};
            i_->ctx->setSurfaceDimensions(i_->frameW, i_->frameH);
            // Map viewer chrome into content space. Dual draw/ui when the
            // player sends distinct rects (v8); else equal.
            const DualSafeInsets dual =
                mapViewerDualSafeInsets(v, i_->width, i_->height, effectivePpt);
            i_->ctx->setDrawSafeInsets(detail::surfaceToFrameInsets(rot, dual.draw));
            i_->ctx->setUiSafeInsets(detail::surfaceToFrameInsets(rot, dual.ui));
            i_->ctx->setDeviceClass(v.deviceClass);
            // 🎯T227 The glass sends no orientation or hinge (stream wire has
            // no field for either), so orientation follows the frame's
            // aspect and the fold stays None.
            i_->ctx->setOrientation(i_->frameW > i_->frameH   ? ScreenOrientation::Landscape
                                    : i_->frameH > i_->frameW ? ScreenOrientation::Portrait
                                                              : ScreenOrientation::Unknown);
            i_->ctx->setFold(Fold{});
            {
                int fdw = 0, fdh = 0;
                detail::frameSize(rot, v.w, v.h, fdw, fdh);
                i_->ctx->setDisplaySizeInPts(la::float2{float(fdw) / viewerPpt,
                                                        float(fdh) / viewerPpt});
            }
            i_->ctx->setPresentRotation(rot);
            i_->ctx->setPixelsPerPt(effectivePpt);
            i_->ctx->setDeviceUiScale(
                computeDeviceUiScale(v.deviceClass, v.w, v.h, viewerPpt));
            // 🎯T219.1 Parallax follows the glass's attitude (SP2Q), never
            // the host's; {0,0} until the glass sends one.
            i_->ctx->setParallax(
                detail::surfaceToFrameSensor(rot, updateParallax(/*stream=*/true)));
        } else {
            // 🎯T231 Decide this frame's presentation: rotated when the
            // surface is against the app's aspect, on the side gravity says.
            PresentRotation rot = PresentRotation::None;
            if (i_->rotateAllowed &&
                detail::shouldRotate(i_->rotateWantPortrait, i_->width, i_->height,
                                     i_->rotateMinAspect)) {
                float g[3] = {0, 0, 0};
                if (i_->surfaceGravity(g)) i_->gravity.update(g[0], g[1]);
                rot = i_->gravity.side;
            }
            if (rot != i_->presentRot) {
                SPDLOG_INFO("DirectRenderHost: presentation {} (surface {}x{})",
                            rot == PresentRotation::None        ? "unrotated"
                            : rot == PresentRotation::BottomRight ? "rotated, bottom on the right edge"
                                                                  : "rotated, bottom on the left edge",
                            i_->width, i_->height);
                if (rot == PresentRotation::None && i_->rotator) i_->rotator->release();
                i_->presentRot = rot;
                detail::publishPresentRotation(rot);
            }
            detail::frameSize(rot, i_->width, i_->height, i_->frameW, i_->frameH);
            const la::float2 surfPt{float(i_->width) / ppt, float(i_->height) / ppt};

            i_->ctx->setSurfaceDimensions(i_->frameW, i_->frameH);
            i_->ctx->setDrawSafeInsets(detail::surfaceToFrameInsets(rot, drawSafeInsetsInPts()));
            i_->ctx->setUiSafeInsets(detail::surfaceToFrameInsets(rot, uiSafeInsetsInPts()));
            i_->ctx->setDeviceClass(deviceClass());
            i_->ctx->setOrientation(detail::toScreenOrientation(
                detail::composeOrientation(
                    win ? screenOrientation(win) : SDL_ORIENTATION_UNKNOWN, rot),
                i_->frameW, i_->frameH));
            i_->ctx->setFold(detail::surfaceToFrameFold(rot, i_->currentFold(ppt),
                                                        surfPt.x, surfPt.y));
            {
                int dw = 0, dh = 0;
                i_->displaySizePx(ppt, dw, dh);
                int fdw = 0, fdh = 0;
                detail::frameSize(rot, dw, dh, fdw, fdh);
                i_->ctx->setDisplaySizeInPts(la::float2{float(fdw) / ppt, float(fdh) / ppt});
            }
            i_->ctx->setPixelsPerPt(ppt);
            i_->ctx->setDeviceUiScale(
                computeDeviceUiScale(deviceClass(), i_->width, i_->height, ppt));
            i_->ctx->setParallax(
                detail::surfaceToFrameSensor(rot, updateParallax(/*stream=*/false)));
            presentationTilt = detail::surfaceToFrameSensor(rot, presentationTilt);
            i_->ctx->setPresentRotation(rot);
        }
        i_->ctx->setPresentationTilt(presentationTilt);
        i_->ctx->recordFrameTime(dt);  // 🎯T111 frame-time EMA → fps()/onMetrics
    }
}

la::float2 DirectRenderHost::updateParallax(bool stream) {
    if (stream != i_->parallaxFromStream) {
        // Seat attached or detached: the attitude source changed under the
        // filter. Re-seed rather than read one device's pose as a tilt of
        // the other.
        i_->parallaxFromStream = stream;
        i_->parallax.reset();
    }
    if (i_->parallaxFactor <= 0.0f) return {0, 0};

    if (stream) {
        // 🎯T219.1 The glass's latest attitude, framed by the glass's own
        // screen orientation — the values a direct host on that device
        // would compute.
        MotionStore::Attitude a;
        if (!i_->motionStore || !i_->motionStore->attitude(a)) {
            i_->parallax.reset();
            return {0, 0};
        }
        return i_->parallax.update(a.q, a.orientation, i_->parallaxFactor);
    }

    if (!i_->attitude || !i_->attitude->valid()) return {0, 0};
    // Live UI orientation — same source as SENSOR_UPDATE screen-framing.
    // CMAttitude / Android GAME_ROTATION_VECTOR are device-hardware framed;
    // without this remap, landscape swaps pitch/yaw relative to the pixels.
    const SDL_DisplayOrientation orient =
        i_->sokolCtx ? sensorOrientation(i_->sokolCtx->window(), i_->androidRotation)
                     : SDL_ORIENTATION_UNKNOWN;
    return i_->parallax.update(i_->attitude->quaternion(), orient, i_->parallaxFactor);
}

bool DirectRenderHost::shouldQuit() const {
    return i_->quit || ge::shouldQuit();
}

} // namespace ge
