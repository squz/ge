// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include <ge/SessionHost.h>
#include <sqlpipe.h>
#include <spdlog/spdlog.h>

#include <SDL3/SDL_events.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <functional>
#include <vector>

namespace ge {

// Rect::intersect / bbox are now defined inline as constexpr in
// SessionHost.h (T52). Out-of-line definitions removed.

struct Context::M {
    // Render-surface size in pixels (the GPU-facing unit passed to sokol).
    // Stored in pixels because that is the unit sokol/SDL work in; all
    // outward-facing rect accessors convert to pt via pixelsPerPt.
    int surfacePxW = 0;
    int surfacePxH = 0;
    DeviceClass deviceClass = DeviceClass::Unknown;
    // Insets in pt (the consumer-facing unit). Render hosts convert from
    // pixel insets at the boundary before calling setDrawSafeInsets /
    // setUiSafeInsets; consumers never see raw pixel insets.
    SafeAreaInsets drawInsetsPt{};  // display cutouts only
    SafeAreaInsets uiInsetsPt{};    // cutouts + gesture / tappable zones
    float pixelsPerPt = 1.0f;
    float deviceUiScale = 1.0f;
    la::float2 parallax{0.0f, 0.0f};
    la::float2 presentationTilt{0.0f, 0.0f};
    float frameTime = 0.0f;  // 🎯T111 EMA of run-loop dt, seconds
    // 🎯T227 Layout state beyond size / insets / class / density, and the
    // changes accumulated since the run loop last asked. Game-thread only
    // (the host's per-frame refresh writes, the loop reads). Starts with
    // Initial so the first layout pass always fires.
    ScreenOrientation orientation = ScreenOrientation::Unknown;
    la::float2 displaySizePt{0.0f, 0.0f};
    Fold fold{};
    PresentRotation presentRotation = PresentRotation::None;  // 🎯T231
    uint32_t layoutChanges = LayoutChange::Initial;
    uint64_t layoutGeneration = 0;
    std::function<bool(uint8_t)> orientationRequestFn;
    std::shared_ptr<sqlpipe::Database> db;
    std::function<Pass()> swapchainPassFn;  // 🎯T101 installed by the host
    // 🎯T132 render-on-demand. `continuous` is touched only on the game thread
    // (consumer toggles it in onUpdate/onRender; the loop reads it). `redraw` is
    // the pending one-shot, set from any thread via requestRedraw().
    bool continuous = true;
    std::atomic<bool> redraw{false};
    // 🎯T131.1 Render triggers (level predicates). Game-thread only: registered
    // in the factory / onUpdate, polled by the run loop + pumpEvents.
    std::vector<std::function<bool()>> renderTriggers;
    // 🎯T131.5 Monotonic swapchain-present count. Atomic so the app-channel perf
    // push / a watcher can read it off the game thread.
    std::atomic<uint64_t> presented{0};
    // 🎯T131.4 State-diff render-on-demand: a consumer generation counter and the
    // value at the last presented frame. Game-thread only.
    std::function<uint64_t()> stateGen;
    uint64_t lastStateGen = 0;
    // 🎯T174 Per-session ge::debug state (queues + HUD config), created
    // lazily by ge::debug::internal::bindContext. shared_ptr to an
    // incomplete type is fine — the control block (made in debug.cpp,
    // where SessionState is complete) owns the deleter.
    std::shared_ptr<debug::SessionState> debugState;
    // 🎯T175.1 Stable session identity (monotonic, never reused in a
    // process). The registry entry is removed in ~M — the exact moment
    // the last Context copy dies.
    uint32_t sessionId = 0;
    ~M();
};

namespace {
// 🎯T175.1 Live-session registry. weak_ptr<void> so the map type doesn't
// need to name the private Context::M at namespace scope; sessionById
// (a friend) casts back. Mutex-guarded: ids are read by dev RPCs off
// the game thread.
std::mutex g_sessionRegMu;
std::vector<std::pair<uint32_t, std::weak_ptr<void>>> g_sessionReg;
std::atomic<uint32_t> g_nextSessionId{1};

void unregisterSession(uint32_t id) {
    std::lock_guard<std::mutex> lk(g_sessionRegMu);
    std::erase_if(g_sessionReg, [id](const auto& e) { return e.first == id; });
}
}  // namespace

Context::M::~M() { unregisterSession(sessionId); }

std::vector<uint32_t> liveSessionIds() {
    std::lock_guard<std::mutex> lk(g_sessionRegMu);
    std::vector<uint32_t> out;
    for (const auto& e : g_sessionReg)
        if (!e.second.expired()) out.push_back(e.first);
    return out;
}

std::optional<Context> sessionById(uint32_t id) {
    std::lock_guard<std::mutex> lk(g_sessionRegMu);
    for (const auto& e : g_sessionReg) {
        if (e.first != id) continue;
        if (auto sp = e.second.lock())
            return Context(std::static_pointer_cast<Context::M>(sp));
        return std::nullopt;
    }
    return std::nullopt;
}

Context::Context(int surfaceWidth, int surfaceHeight, DeviceClass deviceClass,
                 const std::string& dbPath,
                 const std::string& schemaDdl)
    : m(std::make_shared<M>()) {
    // 🎯T132: M holds a std::atomic (non-movable), so build it in place rather
    // than moving a designated-initializer temporary in.
    m->surfacePxW = surfaceWidth;
    m->surfacePxH = surfaceHeight;
    m->deviceClass = deviceClass;
    // 🎯T175.1 mint the session id and register while the shared_ptr exists.
    m->sessionId = g_nextSessionId.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(g_sessionRegMu);
        g_sessionReg.emplace_back(m->sessionId, std::weak_ptr<void>(m));
    }
    SPDLOG_INFO("Context: opening db path='{}' schemaDdl={}B", dbPath, schemaDdl.size());
    try {
        m->db = std::make_shared<sqlpipe::Database>(dbPath, schemaDdl);
        SPDLOG_INFO("Context: db open ok");
    } catch (const std::exception& e) {
        SPDLOG_ERROR("Context: db open threw: {}", e.what());
        throw;
    }
}

Rect Context::drawSafeRectInPts() const {
    const auto& s = m->drawInsetsPt;
    return fullRectInPts().adjusted({{.a = {s.x0, s.y0}, .b = {-s.x1, -s.y1}}});
}
Rect Context::uiSafeRectInPts() const {
    const auto& s = m->uiInsetsPt;
    return fullRectInPts().adjusted({{.a = {s.x0, s.y0}, .b = {-s.x1, -s.y1}}});
}
Rect Context::fullRectInPts() const {
    const float ppt = m->pixelsPerPt > 0.0f ? m->pixelsPerPt : 1.0f;
    return Rect{0, 0,
                float(m->surfacePxW) / ppt,
                float(m->surfacePxH) / ppt};
}

SafeAreaInsets Context::drawSafeInsetsInPts() const { return m->drawInsetsPt; }
SafeAreaInsets Context::uiSafeInsetsInPts()   const { return m->uiInsetsPt;   }

DeviceClass Context::deviceClass() const { return m->deviceClass; }
float Context::pixelsPerPt() const  { return m->pixelsPerPt; }
float Context::ptsPerPixel() const  { return 1.0f / m->pixelsPerPt; }
float Context::deviceUiScale() const { return m->deviceUiScale; }
la::float2 Context::parallax() const { return m->parallax; }
la::float2 Context::presentationTilt() const { return m->presentationTilt; }
float Context::frameTime() const { return m->frameTime; }
float Context::fps() const { return m->frameTime > 0.0f ? 1.0f / m->frameTime : 0.0f; }
std::shared_ptr<sqlpipe::Database> Context::db() const { return m->db; }

ScreenOrientation Context::orientation() const { return m->orientation; }
la::float2 Context::displaySizeInPts() const { return m->displaySizePt; }
Fold Context::fold() const { return m->fold; }
PresentRotation Context::presentRotation() const { return m->presentRotation; }
uint64_t Context::layoutGeneration() const { return m->layoutGeneration; }
bool Context::requestOrientation(uint8_t wireOrientation) const {
    return m->orientationRequestFn ? m->orientationRequestFn(wireOrientation) : false;
}

// 🎯T227 Every layout setter records what actually changed, so the run loop
// can fire onLayoutChange once per pass with the reasons. Hosts call the
// setters every frame with mostly unchanged values; only differences count.
void Context::setSurfaceDimensions(int surfacePxW, int surfacePxH) {
    if (surfacePxW != m->surfacePxW || surfacePxH != m->surfacePxH)
        m->layoutChanges |= LayoutChange::Size;
    m->surfacePxW = surfacePxW;
    m->surfacePxH = surfacePxH;
}
// Insets are accepted in pt — render hosts must convert pixel insets to pt
// (divide by pixelsPerPt) before calling these setters.
void Context::setDrawSafeInsets(SafeAreaInsets saPt) {
    if (!(saPt == m->drawInsetsPt)) m->layoutChanges |= LayoutChange::SafeArea;
    m->drawInsetsPt = saPt;
}
void Context::setUiSafeInsets(SafeAreaInsets saPt) {
    if (!(saPt == m->uiInsetsPt)) m->layoutChanges |= LayoutChange::SafeArea;
    m->uiInsetsPt = saPt;
}
void Context::setDeviceClass(DeviceClass dc) {
    if (dc != m->deviceClass) m->layoutChanges |= LayoutChange::DeviceClass;
    m->deviceClass = dc;
}
void Context::setOrientation(ScreenOrientation o) {
    if (o != m->orientation) m->layoutChanges |= LayoutChange::Orientation;
    m->orientation = o;
}
void Context::setDisplaySizeInPts(la::float2 sz) {
    if (sz.x != m->displaySizePt.x || sz.y != m->displaySizePt.y)
        m->layoutChanges |= LayoutChange::Size;
    m->displaySizePt = sz;
}
void Context::setFold(const Fold& f) {
    if (!f.sameLayout(m->fold)) m->layoutChanges |= LayoutChange::Fold;
    m->fold = f;
}
void Context::setPresentRotation(PresentRotation r) {
    if (r != m->presentRotation) m->layoutChanges |= LayoutChange::Presentation;
    m->presentRotation = r;
}
void Context::setOrientationRequestFn(std::function<bool(uint8_t)> fn) {
    m->orientationRequestFn = std::move(fn);
}
LayoutChange Context::takeLayoutChanges() const {
    LayoutChange c{m->layoutChanges};
    m->layoutChanges = 0;
    if (c.any()) ++m->layoutGeneration;
    return c;
}
void Context::setPixelsPerPt(float v) {
    if (v != m->pixelsPerPt) m->layoutChanges |= LayoutChange::Density;
    m->pixelsPerPt = v;
}
void Context::setDeviceUiScale(float v)              { m->deviceUiScale = v; }
void Context::setParallax(la::float2 p)              { m->parallax = p; }
void Context::setPresentationTilt(la::float2 t)      { m->presentationTilt = t; }
// 🎯T111 Single-source frame-time EMA (same 0.9/0.1 smoothing the debug overlay
// used). dt is the run-loop wall-clock delta in seconds; ignore 0 and
// multi-frame stalls (>= 1s) so a hitch can't blow up the average. fps() /
// frameTime() and the overlay readout all read this one value.
void Context::recordFrameTime(float dt) {
    if (dt > 0.0f && dt < 1.0f)
        m->frameTime = m->frameTime <= 0.0f ? dt : m->frameTime * 0.9f + dt * 0.1f;
}
void Context::setSwapchainPassFn(std::function<Pass()> fn) {
    m->swapchainPassFn = std::move(fn);
}

// 🎯T101 Delegate to the host's installed factory. The fallback (no factory
// wired) yields a no-op Pass so a stray call can't crash — though every real
// session installs one at start.
Pass Context::swapchainPass() const {
    if (m->swapchainPassFn) return m->swapchainPassFn();
    return makePass(nullptr);
}

// 🎯T132 Render-on-demand. const methods that mutate the shared per-session M
// (not the Context handle), so a consumer can call them on the const Context&
// passed to onRender / onUpdate.
void Context::setContinuousRendering(bool on) const {
    m->continuous = on;
    if (on) requestRedraw();  // resuming continuous: guarantee the next frame draws
}
bool Context::continuousRendering() const { return m->continuous; }

void Context::requestRedraw() const {
    // 🎯T131.1 Coalesce: push the wake event only on the false→true transition of
    // the redraw flag, so any number of requestRedraw() calls in a frame (from
    // scattered, independent code — buttons, async callbacks) collapse to one
    // wake and one rendered frame. The flag itself is idempotent; this just
    // avoids queuing N redundant SDL_EVENT_USER wakes. SDL's event queue is
    // thread-safe, so this is safe from any thread; the host filters the
    // sentinel out before delivering to onEvent.
    if (!m->redraw.exchange(true, std::memory_order_relaxed)) {
        SDL_Event e{};
        e.type = SDL_EVENT_USER;
        e.user.code = kRedrawEventCode;
        SDL_PushEvent(&e);
    }
}
void Context::markRedraw() const { m->redraw.store(true, std::memory_order_relaxed); }
bool Context::redrawPending() const { return m->redraw.load(std::memory_order_relaxed); }
bool Context::takeRedraw() const { return m->redraw.exchange(false, std::memory_order_relaxed); }

// 🎯T131.1 Render triggers + present counter.
void Context::addRenderTrigger(std::function<bool()> active) const {
    if (active) m->renderTriggers.push_back(std::move(active));
}
bool Context::anyRenderTriggerActive() const {
    for (const auto& t : m->renderTriggers)
        if (t && t()) return true;
    return false;
}

// 🎯T131.4 State-diff as a *pure* render trigger: it reads gen() vs the last
// presented value with no side effect, so the run loop / pumpEvents can poll it
// twice per frame and get the same answer. recordPresent() (once per drawn
// frame) advances lastStateGen — never the trigger — so the diff resolves the
// instant the frame that consumed the change is presented. The trigger captures
// a raw M* (not the shared_ptr) so it doesn't form a cycle keeping M alive.
void Context::renderWhenStateChanges(std::function<uint64_t()> generation) const {
    if (!generation) return;
    m->lastStateGen = generation();      // seed: registration itself isn't a change
    m->stateGen = std::move(generation);
    M* raw = m.get();
    addRenderTrigger([raw] { return raw->stateGen && raw->stateGen() != raw->lastStateGen; });
}

uint64_t Context::framesPresented() const { return m->presented.load(std::memory_order_relaxed); }
void Context::recordPresent(bool presented) const {
    if (!presented) return;  // 🎯T182.8 nothing reached the screen: stay dirty
    m->presented.fetch_add(1, std::memory_order_relaxed);
    if (m->stateGen) m->lastStateGen = m->stateGen();  // 🎯T131.4 diff catches up
}

// 🎯T174
std::shared_ptr<debug::SessionState>& Context::debugStateSlot() const {
    return m->debugState;
}

// 🎯T175.1
uint32_t Context::sessionId() const { return m->sessionId; }

} // namespace ge
