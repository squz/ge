// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::EmbeddedHost on Android: GLES3 through EGL on the app's ANativeWindow.
//
// sokol is reached through the dispatch shim (🎯T107) and bound to the GLES
// backend .so, as SokolContext_android does; Vulkan on an embedded surface is
// later work (docs/embedded-host.md).

#include <ge/EmbeddedHost.h>

#include "ge_sokol_dispatch.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <android/native_window.h>
#include <spdlog/spdlog.h>

#include <deque>
#include <string>
#include <time.h>

extern "C" const ge_sg_api* ge_sokol_bind_gles(void);

namespace ge {
namespace {

// EXT_disjoint_timer_query: on ES3 the core query calls take these targets.
constexpr GLenum kTimeElapsed = 0x88BF;   // GL_TIME_ELAPSED_EXT
constexpr GLenum kGpuDisjoint = 0x8FBB;   // GL_GPU_DISJOINT_EXT

// EGL_ANDROID_get_frame_timestamps (values from the NDK's eglext.h).
constexpr EGLint kTimestamps          = 0x3430;  // EGL_TIMESTAMPS_ANDROID
constexpr EGLint kRenderingComplete   = 0x3435;  // EGL_RENDERING_COMPLETE_TIME_ANDROID
constexpr EGLint kCompositionLatch    = 0x3436;  // EGL_COMPOSITION_LATCH_TIME_ANDROID
constexpr EGLint kDisplayPresent      = 0x343A;  // EGL_DISPLAY_PRESENT_TIME_ANDROID
constexpr EGLnsecsANDROID kPending    = -2;      // EGL_TIMESTAMP_PENDING_ANDROID
constexpr EGLint kWanted[] = {kRenderingComplete, kCompositionLatch, kDisplayPresent};
constexpr int kWantedCount = 3;

using GetNextFrameId = EGLBoolean (*)(EGLDisplay, EGLSurface, EGLuint64KHR*);
using GetFrameTimestamps = EGLBoolean (*)(EGLDisplay, EGLSurface, EGLuint64KHR, EGLint,
                                          const EGLint*, EGLnsecsANDROID*);

// A frame stays pending this many frames at most; after that what is unknown
// stays unknown.
constexpr std::size_t kPendingFrames = 32;
constexpr GLuint kQueryPool = 32;

std::int64_t nowNs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return std::int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}

bool hasExtension(const char* list, const char* name) {
    if (!list) return false;
    std::string all = std::string(" ") + list + " ";
    return all.find(std::string(" ") + name + " ") != std::string::npos;
}

} // namespace

struct EmbeddedHost::M {
    struct Pending {
        FrameTiming t;
        EGLuint64KHR eglFrame = 0;
        bool hasEglFrame = false;
        // One timer query per GPU section, in order; labels alongside.
        std::vector<GLuint> queries;
        std::vector<const char*> labels;
        bool gpuDone = false;
        bool presentDone = false;
    };

    std::string failure;
    ANativeWindow* window = nullptr;
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config = nullptr;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;
    int swapInterval = 1;
    int width = 0, height = 0;
    bool sokol = false;

    bool timers = false;
    std::vector<GLuint> freeQueries;
    GetNextFrameId nextFrameId = nullptr;
    GetFrameTimestamps frameTimestamps = nullptr;
    bool timestampsOn = false;

    std::uint64_t frame = 0;
    Pending current;
    bool inFrame = false;
    std::deque<Pending> pending;
    std::vector<FrameTiming> done;

    bool fail(std::string why) {
        failure = std::move(why);
        SPDLOG_ERROR("ge::EmbeddedHost: {}", failure);
        return false;
    }

    bool start(void* nativeWindow) {
        display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr))
            return fail("no EGL display");
        const EGLint configAttrs[] = {
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
            EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
            EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
            EGL_NONE,
        };
        EGLint count = 0;
        if (!eglChooseConfig(display, configAttrs, &config, 1, &count) || count < 1)
            return fail("no EGL config with RGBA8, depth 24 and stencil 8");
        const EGLint contextAttrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
        context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttrs);
        if (context == EGL_NO_CONTEXT) return fail("eglCreateContext failed");
        // Before the surface: attachSurface turns its timestamps on through these.
        const char* eglExt = eglQueryString(display, EGL_EXTENSIONS);
        if (hasExtension(eglExt, "EGL_ANDROID_get_frame_timestamps")) {
            nextFrameId = reinterpret_cast<GetNextFrameId>(
                eglGetProcAddress("eglGetNextFrameIdANDROID"));
            frameTimestamps = reinterpret_cast<GetFrameTimestamps>(
                eglGetProcAddress("eglGetFrameTimestampsANDROID"));
        }
        if (!attachSurface(nativeWindow)) return false;

        const char* glExt = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
        timers = hasExtension(glExt, "GL_EXT_disjoint_timer_query");
        if (timers) {
            freeQueries.resize(kQueryPool);
            glGenQueries(GLsizei(kQueryPool), freeQueries.data());
        }
        sg_desc desc{};
        desc.environment.defaults.color_format = SG_PIXELFORMAT_RGBA8;
        desc.environment.defaults.depth_format = SG_PIXELFORMAT_DEPTH_STENCIL;
        desc.environment.defaults.sample_count = 1;
        ge_sokol_set_api(ge_sokol_bind_gles());
        sg_setup(&desc);
        if (!sg_isvalid()) return fail("sg_setup (GLES) failed");
        sokol = true;
        SPDLOG_INFO("ge::EmbeddedHost: GLES3 {}x{}, GPU timers {}, present times {}",
                    width, height, timers, timestampsOn);
        return true;
    }

    bool attachSurface(void* nativeWindow) {
        window = static_cast<ANativeWindow*>(nativeWindow);
        if (!window) return fail("no native window");
        ANativeWindow_acquire(window);
        surface = eglCreateWindowSurface(display, config, window, nullptr);
        if (surface == EGL_NO_SURFACE) return fail("eglCreateWindowSurface failed");
        if (!eglMakeCurrent(display, surface, surface, context))
            return fail("eglMakeCurrent failed");
        eglSwapInterval(display, swapInterval);
        timestampsOn = nextFrameId && frameTimestamps
            && eglSurfaceAttrib(display, surface, kTimestamps, EGL_TRUE);
        querySize();
        failure.clear();
        return true;
    }

    void detachSurface() {
        // Frames that wait on this surface's timestamps never get them.
        for (auto& p : pending) p.presentDone = true;
        if (display != EGL_NO_DISPLAY)
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
        if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
        surface = EGL_NO_SURFACE;
        if (window) ANativeWindow_release(window);
        window = nullptr;
    }

    void querySize() {
        EGLint w = 0, h = 0;
        eglQuerySurface(display, surface, EGL_WIDTH, &w);
        eglQuerySurface(display, surface, EGL_HEIGHT, &h);
        width = w;
        height = h;
    }

    void stop() {
        if (sokol) {
            if (timers && !freeQueries.empty())
                glDeleteQueries(GLsizei(freeQueries.size()), freeQueries.data());
            for (auto& p : pending)
                if (!p.queries.empty())
                    glDeleteQueries(GLsizei(p.queries.size()), p.queries.data());
            sg_shutdown();
        }
        detachSurface();
        if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
        if (display != EGL_NO_DISPLAY) eglTerminate(display);
    }

    // Collects what the GPU and the display have answered.
    void poll() {
        GLint disjoint = 0;
        if (timers) glGetIntegerv(kGpuDisjoint, &disjoint);
        for (auto& p : pending) {
            if (!p.gpuDone) {
                // The last query ends last: when it is in, all are.
                GLuint available = 0;
                glGetQueryObjectuiv(p.queries.back(), GL_QUERY_RESULT_AVAILABLE, &available);
                if (available) {
                    std::int64_t total = 0;
                    for (std::size_t i = 0; i < p.queries.size(); i++) {
                        GLuint ns = 0;
                        glGetQueryObjectuiv(p.queries[i], GL_QUERY_RESULT, &ns);
                        p.t.sections.push_back({p.labels[i], disjoint ? -1 : std::int64_t(ns)});
                        total += ns;
                    }
                    p.t.gpuNs = disjoint ? -1 : total;
                    freeQueries.insert(freeQueries.end(), p.queries.begin(), p.queries.end());
                    p.queries.clear();
                    p.gpuDone = true;
                }
            }
            if (!p.presentDone) {
                EGLnsecsANDROID times[kWantedCount] = {};
                if (!frameTimestamps(display, surface, p.eglFrame, kWantedCount, kWanted, times)) {
                    p.presentDone = true;  // the frame is too old to ask about
                } else if (times[2] != kPending) {
                    p.t.renderingCompleteNs = times[0] > 0 ? times[0] : 0;
                    p.t.latchNs = times[1] > 0 ? times[1] : 0;
                    p.t.presentNs = times[2] > 0 ? times[2] : 0;
                    p.presentDone = true;
                }
            }
        }
        while (!pending.empty()
               && ((pending.front().gpuDone && pending.front().presentDone)
                   || pending.size() > kPendingFrames)) {
            auto& p = pending.front();
            // Abandoned queries are reused; beginning one again discards its old result.
            freeQueries.insert(freeQueries.end(), p.queries.begin(), p.queries.end());
            done.push_back(p.t);
            pending.pop_front();
        }
    }
};

EmbeddedHost::EmbeddedHost(const Config& config) : m(std::make_unique<M>()) {
    m->swapInterval = config.swapInterval;
    if (!m->start(config.nativeWindow)) {
        // Leave nothing half made: ok() is false and the destructor has nothing to do.
        m->stop();
        m->sokol = false;
        m->context = EGL_NO_CONTEXT;
        m->display = EGL_NO_DISPLAY;
    }
}

EmbeddedHost::~EmbeddedHost() { m->stop(); }

bool EmbeddedHost::ok() const { return m->sokol && m->failure.empty(); }
const char* EmbeddedHost::failure() const { return m->failure.c_str(); }
const char* EmbeddedHost::backendName() const { return "GLES3"; }
bool EmbeddedHost::gpuTimers() const { return m->timers; }
bool EmbeddedHost::presentTimes() const { return m->timestampsOn; }
int EmbeddedHost::width() const { return m->width; }
int EmbeddedHost::height() const { return m->height; }
bool EmbeddedHost::ready() const { return m->sokol && m->surface != EGL_NO_SURFACE; }

void EmbeddedHost::detach() { m->detachSurface(); }

bool EmbeddedHost::attach(void* nativeWindow) {
    if (!m->sokol) return false;
    m->detachSurface();
    return m->attachSurface(nativeWindow);
}

std::uint64_t EmbeddedHost::beginFrame() {
    m->current = M::Pending{};
    m->current.t.frame = ++m->frame;
    if (!ready()) return m->frame;
    m->querySize();
    if (m->timestampsOn)
        m->current.hasEglFrame = m->nextFrameId(m->display, m->surface, &m->current.eglFrame);
    m->inFrame = true;
    gpuSection("frame");
    return m->frame;
}

void EmbeddedHost::gpuSection(const char* label) {
    if (!m->inFrame || !m->timers) return;
    if (!m->current.queries.empty()) glEndQuery(kTimeElapsed);
    if (m->freeQueries.empty()) {
        GLuint q = 0;
        glGenQueries(1, &q);
        m->freeQueries.push_back(q);
    }
    GLuint q = m->freeQueries.back();
    m->freeQueries.pop_back();
    m->current.queries.push_back(q);
    m->current.labels.push_back(label);
    glBeginQuery(kTimeElapsed, q);
}

Pass EmbeddedHost::swapchainPass(const float clearRgba[4]) {
    sg_pass pass{};
    pass.action.colors[0].load_action = SG_LOADACTION_CLEAR;
    pass.action.colors[0].store_action = SG_STOREACTION_STORE;
    pass.action.colors[0].clear_value = {clearRgba[0], clearRgba[1], clearRgba[2], clearRgba[3]};
    pass.action.depth.load_action = SG_LOADACTION_CLEAR;
    pass.action.depth.store_action = SG_STOREACTION_DONTCARE;
    pass.action.depth.clear_value = 1.0f;
    pass.action.stencil.load_action = SG_LOADACTION_CLEAR;
    pass.action.stencil.store_action = SG_STOREACTION_DONTCARE;
    pass.action.stencil.clear_value = 0;
    pass.swapchain.width = m->width;
    pass.swapchain.height = m->height;
    pass.swapchain.sample_count = 1;
    pass.swapchain.color_format = SG_PIXELFORMAT_RGBA8;
    pass.swapchain.depth_format = SG_PIXELFORMAT_DEPTH_STENCIL;
    pass.swapchain.gl.framebuffer = 0;
    sg_begin_pass(&pass);
    M* mm = m.get();
    return makePass([mm] {
        sg_end_pass();
        sg_commit();
        if (!mm->inFrame) return;
        mm->inFrame = false;
        if (!mm->current.queries.empty()) glEndQuery(kTimeElapsed);
        mm->current.t.submitNs = nowNs();
        eglSwapBuffers(mm->display, mm->surface);
        M::Pending p = mm->current;
        p.gpuDone = p.queries.empty();
        p.presentDone = !p.hasEglFrame;
        mm->pending.push_back(p);
        mm->poll();
    });
}

std::vector<EmbeddedHost::FrameTiming> EmbeddedHost::drainTimings() {
    if (ready()) m->poll();
    std::vector<FrameTiming> out;
    out.swap(m->done);
    return out;
}

} // namespace ge
