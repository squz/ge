# Embedded host: ge in an app that keeps its own window

`ge::run` owns the process's window, activity and input through SDL. Some apps
cannot hand those over: Orthograph keeps its own Android activity, iPad view
controller and native controls, and wants ge only to draw. `ge::EmbeddedHost`
(include/ge/EmbeddedHost.h) is for them. The app gives it a surface; the host
sets up sokol_gfx on that surface and presents frames. Nothing else: no SDL, no
event loop, no `ge::Context`.

## Use

```cpp
ge::EmbeddedHost host({.nativeWindow = window});   // ANativeWindow* on Android
if (!host.ok()) report(host.failure());
while (drawing) {
    host.beginFrame();                     // surface size, GPU timer
    { ge::Pass off = ge::offscreenPass(desc); /* draws */ }
    { ge::Pass p = host.swapchainPass(clear); /* draws */ }  // commit, present
    for (const auto& t : host.drainTimings()) record(t);
}
```

All calls come from one thread, the app's render thread. The swapchain pass
ends with an `eglSwapBuffers` that waits for the display's refresh (swap
interval 1), which paces a loop that draws whenever it has something new.

When the surface goes (an Android `surfaceDestroyed`), call `detach()`; sokol's
resources stay. On the next surface, `attach(window)`.

## Frame timings

`drainTimings()` returns frames once the GPU and the display have answered,
oldest first:

| Field | Source |
|---|---|
| `submitNs` | CPU clock when the swapchain pass ended |
| `gpuNs` | `GL_EXT_disjoint_timer_query`, `beginFrame` to present; -1 when the GPU has no timer or the measurement was disjoint |
| `renderingCompleteNs`, `latchNs`, `presentNs` | `EGL_ANDROID_get_frame_timestamps`; 0 when not given |

All times are `CLOCK_MONOTONIC` nanoseconds, the clock of Android's
`MotionEvent.getEventTimeNanos()` and `System.nanoTime()`, so an app can measure
touch to display.

## Build (Android)

```cmake
set(GE_ROOT /path/to/ge)
include("${GE_ROOT}/cmake/embedded-android.cmake")
target_link_libraries(app PRIVATE ge_embedded)
ge_embedded_shaders(app "${CMAKE_CURRENT_BINARY_DIR}/shaders" shaders/thing.glsl)
```

This builds from ge's sources: the host, `ge::Pass`, the sokol dispatch shim
(🎯T107) and `libgesokol-gles.so`. It needs the `sokol-tools-bin` and `spdlog`
submodules. It does not use the prebuilt `libge.a`, which carries SDL.

## Not yet

- **Vulkan.** The host binds the GLES backend. `SokolContext_android`'s Vulkan
  path (probe, instance, swapchain) is written against an SDL window; giving it
  an `ANativeWindow` through `vkCreateAndroidSurfaceKHR` is the next step.
- **Apple and the web.** The header is platform-neutral; a `CAMetalLayer` host
  and a canvas host are to come.
- **GPU timers on other backends** (Vulkan timestamps, Metal GPU times).
