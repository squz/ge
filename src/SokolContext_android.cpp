// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T107: sokol_gfx backend glue for Android, with runtime Vulkan-or-GLES3
// selection.
//
// This TU is pure backend glue — window / surface / swapchain lifecycle. The
// sokol_gfx *implementation* lives in a per-backend .so (libgesokol-vk.so or
// libgesokol-gles.so); its sg_* calls resolve to libge's dispatch shim, which
// forwards to whichever backend was bound (ge_sokol_set_api). No SOKOL_IMPL
// here.
//
// Selection: at construction, ge_vk_probe() decides whether the device clears
// the sokol-Vulkan capability bar (instance ≥1.1, device ≥1.3,
// VK_EXT_descriptor_buffer + descriptorBuffer / bufferDeviceAddress /
// dynamicRendering / synchronization2 / a graphics queue). ACCEPT → try the
// Vulkan backend; any failure in Vulkan window/instance/device/swapchain bring-up
// falls back to GLES3. REJECT → GLES3 directly. GLES3 is the universal path that
// every Android GPU runs.
//
// Backend split: an abstract SokolContext::M with two concrete subclasses
// (GlesM, VkM). SokolContext's per-frame methods delegate; the single
// backend-choice point is the constructor. This keeps the two glue paths in
// self-contained units rather than #ifdef-scattered through one body.
//
// libge references Vulkan 1.0 core + KHR_surface/KHR_swapchain directly (the
// VkM glue): every such symbol is exported by Android's libvulkan.so loader,
// which is mandatory since API 24, so linking it costs no minSdk (we ship
// minSdk 26). The 1.1/1.2/1.3 core functions sokol's IMPL needs are NOT linked
// here — they are resolved inside the .so via ge_sokol_vk_init_loader.
//
// T39 carry-over: keep the swapchain pixel format RGBA8 on Android so the
// Apple-Silicon AVD's host GL/VK translator doesn't byte-swap the channels;
// RGBA8 is universally supported on real Android GPUs too.

#if defined(__ANDROID__)

#include <ge/SokolContext.h>
#include <ge/Signal.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_vulkan.h>
#include <spdlog/spdlog.h>

#include <GLES3/gl3.h>            // 🎯T92.6 glReadPixels for GLES screenshot readback
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

// SOKOL_GLES3 only satisfies sokol_gfx.h's "select a backend" #error; the public
// structs (sg_environment / sg_swapchain) carry every backend's substruct
// unconditionally, so this TU fills sc.gl.* OR sc.vulkan.* freely. No SOKOL_IMPL.
#define SOKOL_GLES3
#include "render/GeometryPass.h"
#include "sokol_log.h"
#include "ge_sokol_dispatch.h"   // ge_sg_api, ge_sokol_set_api (libge shim)

#include "ge_vkprobe.h"          // ge_vk_probe, ge_vk_result, GE_VK_ACCEPT

// Each backend .so returns its sg_* table; we install it via ge_sokol_set_api
// before sg_setup. ge_sokol_vk_init_loader resolves the .so's internal Vulkan
// function pointers (see ge_vk_loader.h) — call once after the VkInstance exists.
extern "C" const ge_sg_api* ge_sokol_bind_gles(void);
extern "C" const ge_sg_api* ge_sokol_bind_vk(void);
extern "C" void             ge_sokol_vk_init_loader(VkInstance instance);

namespace ge {

namespace {

// sokol-gfx callbacks bridged to spdlog (T66 — logcat via Android log sink).
void sokolLog(const char* tag, uint32_t log_level, uint32_t log_item,
              const char* message, uint32_t line_nr, const char* filename,
              void* /*user*/) {
    // sokol can call this after the app has shut its logging down.
    if (auto logger = spdlog::default_logger()) {
        SPDLOG_LOGGER_CALL(logger,
            log_level <= 1 ? spdlog::level::err : spdlog::level::warn,
            "sokol[{}] {}({},{}): {}",
            tag, filename ? filename : "?", line_nr, log_item,
            message ? message : "");
    }
}

bool vkOk(VkResult r, const char* what) {
    if (r == VK_SUCCESS) return true;
    SPDLOG_ERROR("{} failed: VkResult {}", what, int(r));
    return false;
}

const void* vkHandle(VkImage h)     { return (const void*)(uintptr_t)h; }
const void* vkHandle(VkImageView h) { return (const void*)(uintptr_t)h; }
const void* vkHandle(VkSemaphore h) { return (const void*)(uintptr_t)h; }

sg_pixel_format sgFormat(VkFormat fmt) {
    switch (fmt) {
        case VK_FORMAT_R8G8B8A8_UNORM: return SG_PIXELFORMAT_RGBA8;
        case VK_FORMAT_B8G8R8A8_UNORM: return SG_PIXELFORMAT_BGRA8;
        default:                       return SG_PIXELFORMAT_RGBA8;
    }
}

} // namespace

// ── abstract backend ────────────────────────────────────────────────
struct SokolContext::M {
    int         width  = 0;
    int         height = 0;
    SDL_Window* window = nullptr;
    bool        paused = false;
    SokolContext::FrameCaptureSink captureSink;  // 🎯T92.6 one-shot
    // The size captureNextFrameScaled asked this capture to be, or 0.
    int captureW = 0, captureH = 0;

    virtual ~M() = default;
    virtual void beginFrame(const float clearColor[4]) = 0;
    virtual bool endFrame() = 0;
    virtual void onBackground() = 0;
    virtual void onForeground() = 0;
    // True when a frame can be opened (SokolContext::ready).
    virtual bool ready() { return !paused; }
};

// ── GLES3 backend ───────────────────────────────────────────────────
namespace {

struct GlesM final : SokolContext::M {
    SDL_GLContext gl = nullptr;

    bool init(const SokolConfig& config) {
        width  = config.width;
        height = config.height;

        // EGL context attributes must be set before SDL_CreateWindow.
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);  // 🎯T133: swapchain depth buffer
        SDL_GL_SetAttribute(SDL_GL_RED_SIZE,   8);
        SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
        SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE,  8);
        SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);

        const char* title = (config.title && *config.title) ? config.title : "ge";
        window = SDL_CreateWindow(title, config.width, config.height,
            SDL_WINDOW_FULLSCREEN | SDL_WINDOW_OPENGL);
        if (!window) { SPDLOG_ERROR("SDL_CreateWindow(GLES) failed: {}", SDL_GetError()); return false; }

        gl = SDL_GL_CreateContext(window);
        if (!gl) { SPDLOG_ERROR("SDL_GL_CreateContext failed: {}", SDL_GetError()); return false; }
        if (!SDL_GL_MakeCurrent(window, gl)) {
            SPDLOG_ERROR("SDL_GL_MakeCurrent failed: {}", SDL_GetError()); return false;
        }
        SDL_GL_SetSwapInterval(1);  // vsync

        int pxW = 0, pxH = 0;
        if (SDL_GetWindowSizeInPixels(window, &pxW, &pxH) && pxW > 0 && pxH > 0) {
            width = pxW; height = pxH;
        }

        sg_desc desc{};
        desc.environment.defaults.color_format = SG_PIXELFORMAT_RGBA8;  // T39
        desc.environment.defaults.depth_format = SG_PIXELFORMAT_DEPTH;   // 🎯T133
        desc.environment.defaults.sample_count = 1;
        desc.logger.func = sokolLog;
        desc.image_pool_size = 2048; // 🎯T168.2 room for a full tile pyramid (~300 tiles)
        desc.view_pool_size = 4096;
        detail::bindGeometryPass(ge_sokol_bind_gles());
        sg_setup(&desc);
        if (!sg_isvalid()) { SPDLOG_ERROR("sg_setup (GLES) failed"); return false; }

        SPDLOG_INFO("SokolContext: {}x{} GLES3 (Android)", width, height);
        SDL_Log("ge: SokolContext %dx%d GLES3 (Android)", width, height);
        return true;
    }

    ~GlesM() override {
        if (gl) {
            SDL_GL_MakeCurrent(window, gl);  // shut down sokol against the right context
            sg_shutdown();
            SDL_GL_DestroyContext(gl);
        } else {
            sg_shutdown();
        }
        if (window) SDL_DestroyWindow(window);
        SPDLOG_INFO("SokolContext destroyed (GLES)");
    }

    void beginFrame(const float clearColor[4]) override {
        if (paused || !sg_isvalid()) return;

        int pxW = 0, pxH = 0;
        if (SDL_GetWindowSizeInPixels(window, &pxW, &pxH)
            && pxW > 0 && pxH > 0 && (pxW != width || pxH != height)) {
            width = pxW; height = pxH;
        }

        sg_pass pass{};
        auto& act = pass.action;
        act.colors[0].load_action  = SG_LOADACTION_CLEAR;
        act.colors[0].store_action = SG_STOREACTION_STORE;
        act.colors[0].clear_value  = clearColor
            ? sg_color{clearColor[0], clearColor[1], clearColor[2], clearColor[3]}
            : sg_color{0.f, 0.f, 0.f, 1.f};
        act.depth.load_action  = SG_LOADACTION_CLEAR;   // 🎯T133: clear depth to far
        act.depth.store_action = SG_STOREACTION_DONTCARE;
        act.depth.clear_value  = 1.0f;

        auto& sc = pass.swapchain;
        sc.width        = width;
        sc.height       = height;
        sc.sample_count = 1;
        sc.color_format = SG_PIXELFORMAT_RGBA8;
        sc.depth_format = SG_PIXELFORMAT_DEPTH;   // 🎯T133: matches EGL 24-bit depth
        sc.gl.framebuffer = 0;  // FBO 0 == default EGL window framebuffer
        sg_begin_pass(&pass);
    }

    bool endFrame() override {
        if (paused || !sg_isvalid()) return false;
        sg_end_pass();
        sg_commit();

        // 🎯T92.6 readback before SDL_GL_SwapWindow discards the back buffer.
        // glReadPixels is bottom-up; flip rows to top-down RGBA8.
        if (captureSink) {
            auto sink = std::move(captureSink);
            captureSink = nullptr;
            const int w = width, h = height;
            const int cw = std::exchange(captureW, 0), ch = std::exchange(captureH, 0);
            if (w > 0 && h > 0 && cw > 0 && ch > 0 && (cw < w || ch < h) && readScaled(cw, ch, sink)) {
                // The small copy went out.
            } else if (w > 0 && h > 0) {
                const std::size_t row = static_cast<std::size_t>(w) * 4;
                std::vector<std::uint8_t> raw(row * h), rgba(row * h);
                glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, raw.data());
                for (int y = 0; y < h; ++y)
                    std::memcpy(&rgba[static_cast<std::size_t>(h - 1 - y) * row],
                                &raw[static_cast<std::size_t>(y) * row], row);
                sink(rgba.data(), w, h);
            }
        }
        SDL_GL_SwapWindow(window);
        return true;
    }

    // The back buffer, scaled to cw by ch by the GPU and read back top-down: a
    // clip takes thirty of these a second, where the whole frame would cost
    // the game its frame rate. False, with nothing delivered: this surface
    // cannot be scaled so (it is multisampled), and the caller reads it whole.
    GLuint tapFbo = 0, tapRb = 0;
    int    tapW = 0, tapH = 0;
    std::vector<std::uint8_t> tapPixels;

    bool readScaled(int cw, int ch, const SokolContext::FrameCaptureSink& sink) {
        while (glGetError() != GL_NO_ERROR) {}  // only this call's errors count
        GLint wasRead = 0, wasDraw = 0, wasRb = 0;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &wasRead);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &wasDraw);
        glGetIntegerv(GL_RENDERBUFFER_BINDING, &wasRb);
        const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
        if (!tapFbo || tapW != cw || tapH != ch) {
            if (!tapFbo) glGenFramebuffers(1, &tapFbo);
            if (!tapRb) glGenRenderbuffers(1, &tapRb);
            glBindRenderbuffer(GL_RENDERBUFFER, tapRb);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, cw, ch);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, tapFbo);
            glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, tapRb);
            tapW = cw;
            tapH = ch;
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, tapFbo);
        bool ok = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        if (ok) {
            glDisable(GL_SCISSOR_TEST);  // a blit is clipped by it
            // Upside down, so the rows read back are top-down already.
            glBlitFramebuffer(0, 0, width, height, 0, ch, cw, 0, GL_COLOR_BUFFER_BIT, GL_LINEAR);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, tapFbo);
            tapPixels.resize(std::size_t(cw) * std::size_t(ch) * 4);
            glReadPixels(0, 0, cw, ch, GL_RGBA, GL_UNSIGNED_BYTE, tapPixels.data());
            ok = glGetError() == GL_NO_ERROR;
        }
        if (scissor) glEnable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(wasRead));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(wasDraw));
        glBindRenderbuffer(GL_RENDERBUFFER, GLuint(wasRb));
        while (glGetError() != GL_NO_ERROR) {}
        if (ok) sink(tapPixels.data(), cw, ch);
        else tapW = tapH = 0;  // made again, should it be asked for again
        return ok;
    }

    void onBackground() override {
        paused = true;
        SPDLOG_INFO("SokolContext: backgrounded (GLES, paused)");
    }

    void onForeground() override {
        if (window && gl) {
            if (!SDL_GL_MakeCurrent(window, gl))
                SPDLOG_WARN("SDL_GL_MakeCurrent on foreground failed: {}", SDL_GetError());
            int w = 0, h = 0;
            if (SDL_GetWindowSizeInPixels(window, &w, &h) && w > 0 && h > 0) {
                width = w; height = h;
            }
            SPDLOG_INFO("SokolContext: foregrounded (GLES), surface {}x{}", width, height);
        }
        paused = false;
    }
};

// ── Vulkan backend ──────────────────────────────────────────────────
struct VkM final : SokolContext::M {
    VkInstance       instance       = VK_NULL_HANDLE;
    VkSurfaceKHR     surface        = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice         device         = VK_NULL_HANDLE;
    VkQueue          queue          = VK_NULL_HANDLE;
    uint32_t         queueFamily    = 0;

    VkSwapchainKHR             swapchain       = VK_NULL_HANDLE;
    VkFormat                   swapchainFormat = VK_FORMAT_R8G8B8A8_UNORM;
    VkColorSpaceKHR            colorSpace      = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkExtent2D                 extent{};
    std::vector<VkImage>       images;
    std::vector<VkImageView>   views;

    // 🎯T133: per-image depth attachment. sokol's swapchain pass needs a
    // depth-stencil image/view when depth_format != NONE; without it the
    // consumer's depth.compare/write are silently no-ops (sokol-metal is
    // lenient and tests anyway, but GLES/Vulkan honour NONE). VK_FORMAT_D32_SFLOAT
    // is what sokol maps SG_PIXELFORMAT_DEPTH to, and is a guaranteed-supported
    // depth attachment format. One per swapchain image so frames in flight don't
    // share a depth buffer.
    static constexpr VkFormat  kDepthFormat = VK_FORMAT_D32_SFLOAT;
    std::vector<VkImage>        depthImages;
    std::vector<VkDeviceMemory> depthMemories;
    std::vector<VkImageView>    depthViews;

    struct Sync {
        VkSemaphore presentComplete = VK_NULL_HANDLE;
        VkSemaphore renderFinished  = VK_NULL_HANDLE;
    };
    std::vector<Sync> sync;
    uint32_t frameIndex = 0;
    uint32_t imageIndex = 0;
    bool     frameOpen  = false;
    // The VkSurfaceKHR is dead: Android destroyed the window it was made
    // from (the app went to the background). onForeground makes a new one.
    bool     surfaceLost = false;

    bool init(const SokolConfig& config) {
        width  = config.width;
        height = config.height;

        const char* title = (config.title && *config.title) ? config.title : "ge";
        window = SDL_CreateWindow(title, config.width, config.height,
            SDL_WINDOW_FULLSCREEN | SDL_WINDOW_VULKAN);
        if (!window) { SPDLOG_ERROR("SDL_CreateWindow(Vulkan) failed: {}", SDL_GetError()); return false; }

        if (!createInstance()) return false;
        // Resolve the backend .so's internal Vulkan function pointers now that an
        // instance exists (vkGetInstanceProcAddr resolves device-level commands too).
        ge_sokol_vk_init_loader(instance);

        if (!SDL_Vulkan_CreateSurface(window, instance, nullptr, &surface)) {
            SPDLOG_ERROR("SDL_Vulkan_CreateSurface failed: {}", SDL_GetError()); return false;
        }
        if (!chooseDevice())    return false;
        if (!createDevice())    return false;
        if (!createSwapchain()) return false;

        sg_desc desc{};
        desc.environment.defaults.color_format = sgFormat(swapchainFormat);
        desc.environment.defaults.depth_format = SG_PIXELFORMAT_DEPTH;   // 🎯T133
        desc.environment.defaults.sample_count = 1;
        desc.environment.vulkan.instance           = instance;
        desc.environment.vulkan.physical_device    = physicalDevice;
        desc.environment.vulkan.device             = device;
        desc.environment.vulkan.queue              = queue;
        desc.environment.vulkan.queue_family_index = queueFamily;
        desc.logger.func = sokolLog;
        desc.image_pool_size = 2048; // 🎯T168.2 room for a full tile pyramid (~300 tiles)
        desc.view_pool_size = 4096;
        detail::bindGeometryPass(ge_sokol_bind_vk());
        sg_setup(&desc);
        if (!sg_isvalid()) { SPDLOG_ERROR("sg_setup (Vulkan) failed"); return false; }

        SPDLOG_INFO("SokolContext: {}x{} Vulkan (Android)", width, height);
        SDL_Log("ge: SokolContext %dx%d Vulkan (Android)", width, height);
        return true;
    }

    ~VkM() override {
        if (device) vkDeviceWaitIdle(device);
        if (sg_isvalid()) sg_shutdown();
        destroySwapchain();
        if (device)   vkDestroyDevice(device, nullptr);
        if (surface)  vkDestroySurfaceKHR(instance, surface, nullptr);
        if (instance) vkDestroyInstance(instance, nullptr);
        if (window)   SDL_DestroyWindow(window);
        SPDLOG_INFO("SokolContext destroyed (Vulkan)");
    }

    bool createInstance() {
        uint32_t sdlExtCount = 0;
        char const* const* sdlExts = SDL_Vulkan_GetInstanceExtensions(&sdlExtCount);
        if (!sdlExts || sdlExtCount == 0) {
            SPDLOG_ERROR("SDL_Vulkan_GetInstanceExtensions failed: {}", SDL_GetError()); return false;
        }
        std::vector<const char*> exts(sdlExts, sdlExts + sdlExtCount);

        // 🎯T107: enable VK_EXT_debug_utils when present. sokol's debug build
        // labels every Vulkan object via vkSetDebugUtilsObjectNameEXT and asserts
        // the pointer is non-NULL. Strict loaders (Adreno) return NULL for that
        // function unless the extension is enabled here; lenient loaders (some
        // Samsung) happen to return it regardless — so enable it explicitly for
        // portability. (vkEnumerateInstanceExtensionProperties is 1.0 core, so
        // libge can link it directly.)
        uint32_t propCount = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &propCount, nullptr);
        std::vector<VkExtensionProperties> props(propCount);
        vkEnumerateInstanceExtensionProperties(nullptr, &propCount, props.data());
        for (const auto& p : props) {
            if (std::strcmp(p.extensionName, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0) {
                exts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                break;
            }
        }

        VkApplicationInfo appInfo{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        appInfo.pApplicationName   = "ge";
        appInfo.applicationVersion = VK_MAKE_API_VERSION(0, 1, 0, 0);
        appInfo.pEngineName        = "ge";
        appInfo.engineVersion      = VK_MAKE_API_VERSION(0, 1, 0, 0);
        appInfo.apiVersion         = VK_API_VERSION_1_3;

        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.pApplicationInfo        = &appInfo;
        ci.enabledExtensionCount   = uint32_t(exts.size());
        ci.ppEnabledExtensionNames = exts.data();
        return vkOk(vkCreateInstance(&ci, nullptr, &instance), "vkCreateInstance");
    }

    bool chooseDevice() {
        uint32_t devCount = 0;
        if (!vkOk(vkEnumeratePhysicalDevices(instance, &devCount, nullptr),
                  "vkEnumeratePhysicalDevices(count)") || devCount == 0) {
            SPDLOG_ERROR("No Vulkan physical devices"); return false;
        }
        std::vector<VkPhysicalDevice> devs(devCount);
        if (!vkOk(vkEnumeratePhysicalDevices(instance, &devCount, devs.data()),
                  "vkEnumeratePhysicalDevices")) return false;

        for (VkPhysicalDevice pd : devs) {
            uint32_t qCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(pd, &qCount, nullptr);
            std::vector<VkQueueFamilyProperties> queues(qCount);
            vkGetPhysicalDeviceQueueFamilyProperties(pd, &qCount, queues.data());
            for (uint32_t i = 0; i < qCount; ++i) {
                VkBool32 present = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(pd, i, surface, &present);
                if ((queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                    physicalDevice = pd; queueFamily = i; return true;
                }
            }
        }
        SPDLOG_ERROR("No Vulkan graphics+present queue family"); return false;
    }

    bool createDevice() {
        float priority = 1.0f;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qci.queueFamilyIndex = queueFamily;
        qci.queueCount       = 1;
        qci.pQueuePriorities = &priority;

        const char* extensions[] = {
            VK_KHR_SWAPCHAIN_EXTENSION_NAME,
            VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME,
        };

        VkPhysicalDeviceDescriptorBufferFeaturesEXT descriptorBuffer{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_FEATURES_EXT};
        descriptorBuffer.descriptorBuffer = VK_TRUE;

        VkPhysicalDeviceBufferDeviceAddressFeatures bufferDeviceAddress{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
        bufferDeviceAddress.pNext               = &descriptorBuffer;
        bufferDeviceAddress.bufferDeviceAddress = VK_TRUE;

        VkPhysicalDeviceSynchronization2Features synchronization2{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES};
        synchronization2.pNext            = &bufferDeviceAddress;
        synchronization2.synchronization2 = VK_TRUE;

        VkPhysicalDeviceDynamicRenderingFeatures dynamicRendering{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES};
        dynamicRendering.pNext           = &synchronization2;
        dynamicRendering.dynamicRendering = VK_TRUE;

        VkDeviceCreateInfo ci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        ci.pNext                   = &dynamicRendering;
        ci.queueCreateInfoCount    = 1;
        ci.pQueueCreateInfos       = &qci;
        ci.enabledExtensionCount   = sizeof(extensions) / sizeof(extensions[0]);
        ci.ppEnabledExtensionNames = extensions;
        if (!vkOk(vkCreateDevice(physicalDevice, &ci, nullptr, &device), "vkCreateDevice"))
            return false;
        vkGetDeviceQueue(device, queueFamily, 0, &queue);
        return queue != VK_NULL_HANDLE;
    }

    // A VkSurfaceKHR belongs to one ANativeWindow. Android destroys that
    // window when the app goes to the background and makes a new one when
    // it returns, so the old surface answers VK_ERROR_SURFACE_LOST_KHR for
    // ever: a new swapchain on it cannot work. Drop the surface and make
    // one from SDL's current window.
    //
    // Only call this once SDL has reported the window restored. Between the
    // destroy and that event SDL holds no native window, and
    // SDL_Vulkan_CreateSurface passes its null pointer straight to
    // vkCreateAndroidSurfaceKHR, which crashes (Pixel 11 Pro Fold).
    bool rebuildSurface() {
        if (device) vkDeviceWaitIdle(device);
        destroySwapchain();
        if (surface) vkDestroySurfaceKHR(instance, surface, nullptr);
        surface = VK_NULL_HANDLE;
        if (!SDL_Vulkan_CreateSurface(window, instance, nullptr, &surface)) {
            SPDLOG_ERROR("SDL_Vulkan_CreateSurface after surface loss failed: {}",
                         SDL_GetError());
            surface = VK_NULL_HANDLE;
            return false;
        }
        if (!createSwapchain()) return false;
        SPDLOG_INFO("SokolContext: Vulkan surface rebuilt, {}x{}", width, height);
        return true;
    }

    bool ready() override {
        return !paused && sg_isvalid() && !surfaceLost && swapchain != VK_NULL_HANDLE;
    }

    void destroySwapchain() {
        for (auto& s : sync) {
            if (s.presentComplete) vkDestroySemaphore(device, s.presentComplete, nullptr);
            if (s.renderFinished)  vkDestroySemaphore(device, s.renderFinished, nullptr);
        }
        sync.clear();
        for (VkImageView view : views)
            if (view) vkDestroyImageView(device, view, nullptr);
        views.clear();
        images.clear();
        // 🎯T133: tear down the depth attachments alongside the color images.
        for (VkImageView v : depthViews)    if (v) vkDestroyImageView(device, v, nullptr);
        for (VkImage img : depthImages)     if (img) vkDestroyImage(device, img, nullptr);
        for (VkDeviceMemory m : depthMemories) if (m) vkFreeMemory(device, m, nullptr);
        depthViews.clear();
        depthImages.clear();
        depthMemories.clear();
        destroyTap();
        if (swapchain) vkDestroySwapchainKHR(device, swapchain, nullptr);
        swapchain = VK_NULL_HANDLE;
    }

    // What captureScaled keeps between frames: a clip takes thirty a second.
    struct Tap {
        int             w = 0, h = 0;
        VkImage         image    = VK_NULL_HANDLE;
        VkDeviceMemory  imageMem = VK_NULL_HANDLE;
        VkBuffer        buf      = VK_NULL_HANDLE;
        VkDeviceMemory  bufMem   = VK_NULL_HANDLE;
        void*           mapped   = nullptr;
        VkCommandPool   pool     = VK_NULL_HANDLE;
        VkCommandBuffer cb       = VK_NULL_HANDLE;
        VkFence         fence    = VK_NULL_HANDLE;
    } tap;

    void destroyTap() {
        if (!device) return;
        if (tap.fence)    vkDestroyFence(device, tap.fence, nullptr);
        if (tap.pool)     vkDestroyCommandPool(device, tap.pool, nullptr);  // and its buffer
        if (tap.image)    vkDestroyImage(device, tap.image, nullptr);
        if (tap.imageMem) vkFreeMemory(device, tap.imageMem, nullptr);
        if (tap.buf)      vkDestroyBuffer(device, tap.buf, nullptr);
        if (tap.bufMem)   vkFreeMemory(device, tap.bufMem, nullptr);  // unmaps it
        tap = {};
    }

    // The small image is the swapchain's colours as they are: an sRGB
    // swapchain's blit into a UNORM image would hand back linear light.
    VkFormat tapFormat() const {
        return swapchainFormat == VK_FORMAT_R8G8B8A8_SRGB || swapchainFormat == VK_FORMAT_B8G8R8A8_SRGB
                   ? VK_FORMAT_R8G8B8A8_SRGB
                   : VK_FORMAT_R8G8B8A8_UNORM;
    }

    bool makeTap(int w, int h) {
        destroyTap();
        VkFormatProperties from{}, to{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice, swapchainFormat, &from);
        vkGetPhysicalDeviceFormatProperties(physicalDevice, tapFormat(), &to);
        const VkFormatFeatureFlags src = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((from.optimalTilingFeatures & src) != src || !(to.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT))
            return false;

        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType     = VK_IMAGE_TYPE_2D;
        ici.format        = tapFormat();
        ici.extent        = {uint32_t(w), uint32_t(h), 1};
        ici.mipLevels     = 1;
        ici.arrayLayers   = 1;
        ici.samples       = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling        = VK_IMAGE_TILING_OPTIMAL;
        ici.usage         = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        ici.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size        = VkDeviceSize(w) * VkDeviceSize(h) * 4;
        bci.usage       = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.queueFamilyIndex = queueFamily;
        pci.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};

        const auto allocate = [&](const VkMemoryRequirements& mr, VkMemoryPropertyFlags flags, VkDeviceMemory& mem) {
            const uint32_t mt = findMemoryType(mr.memoryTypeBits, flags);
            if (mt == UINT32_MAX) return false;
            VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            mai.allocationSize  = mr.size;
            mai.memoryTypeIndex = mt;
            return vkOk(vkAllocateMemory(device, &mai, nullptr, &mem), "vkAllocateMemory(clip)");
        };
        const auto make = [&] {
            VkMemoryRequirements mr;
            if (!vkOk(vkCreateImage(device, &ici, nullptr, &tap.image), "vkCreateImage(clip)")) return false;
            vkGetImageMemoryRequirements(device, tap.image, &mr);
            if (!allocate(mr, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, tap.imageMem)) return false;
            if (!vkOk(vkBindImageMemory(device, tap.image, tap.imageMem, 0), "vkBindImageMemory(clip)")) return false;
            if (!vkOk(vkCreateBuffer(device, &bci, nullptr, &tap.buf), "vkCreateBuffer(clip)")) return false;
            vkGetBufferMemoryRequirements(device, tap.buf, &mr);
            if (!allocate(mr, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, tap.bufMem))
                return false;
            if (!vkOk(vkBindBufferMemory(device, tap.buf, tap.bufMem, 0), "vkBindBufferMemory(clip)")) return false;
            if (!vkOk(vkMapMemory(device, tap.bufMem, 0, bci.size, 0, &tap.mapped), "vkMapMemory(clip)")) return false;
            if (!vkOk(vkCreateCommandPool(device, &pci, nullptr, &tap.pool), "vkCreateCommandPool(clip)")) return false;
            VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            cbai.commandPool        = tap.pool;
            cbai.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            cbai.commandBufferCount = 1;
            if (!vkOk(vkAllocateCommandBuffers(device, &cbai, &tap.cb), "vkAllocateCommandBuffers(clip)")) return false;
            return vkOk(vkCreateFence(device, &fci, nullptr, &tap.fence), "vkCreateFence(clip)");
        };
        if (!make()) {
            destroyTap();
            return false;
        }
        tap.w = w;
        tap.h = h;
        return true;
    }

    // The just-rendered swapchain image, scaled to cw by ch by the GPU, into
    // the sink (RGBA8, top-down). The caller has waited for the queue, as for
    // captureSwapchain. False, with nothing delivered: this device cannot
    // blit so, and the caller copies the whole image.
    bool captureScaled(const SokolContext::FrameCaptureSink& sink, int cw, int ch) {
        if (width <= 0 || height <= 0 || imageIndex >= images.size()) return false;
        if ((tap.w != cw || tap.h != ch) && !makeTap(cw, ch)) return false;
        const auto barrier = [&](VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags srcA,
                                 VkAccessFlags dstA, VkPipelineStageFlags srcS) {
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.oldLayout = from;
            b.newLayout = to;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            b.srcAccessMask = srcA;
            b.dstAccessMask = dstA;
            vkCmdPipelineBarrier(tap.cb, srcS, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        };
        const VkImage frame = images[imageIndex];
        VkCommandBufferBeginInfo cbbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (!vkOk(vkResetCommandBuffer(tap.cb, 0), "vkResetCommandBuffer(clip)") ||
            !vkOk(vkBeginCommandBuffer(tap.cb, &cbbi), "vkBeginCommandBuffer(clip)"))
            return false;
        barrier(frame, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0,
                VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
        // What the small image held is not wanted: UNDEFINED drops it.
        barrier(tap.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
        VkImageBlit blit{};
        blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[1] = {width, height, 1};
        blit.dstOffsets[1] = {cw, ch, 1};
        vkCmdBlitImage(tap.cb, frame, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tap.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        barrier(tap.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {uint32_t(cw), uint32_t(ch), 1};
        vkCmdCopyImageToBuffer(tap.cb, tap.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tap.buf, 1, &region);
        VkImageMemoryBarrier back{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        back.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        back.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        back.srcQueueFamilyIndex = back.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        back.image = frame;
        back.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        back.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(tap.cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &back);
        if (!vkOk(vkEndCommandBuffer(tap.cb), "vkEndCommandBuffer(clip)")) return false;

        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &tap.cb;
        if (!vkOk(vkResetFences(device, 1, &tap.fence), "vkResetFences(clip)") ||
            !vkOk(vkQueueSubmit(queue, 1, &si, tap.fence), "vkQueueSubmit(clip)"))
            return false;
        if (!vkOk(vkWaitForFences(device, 1, &tap.fence, VK_TRUE, UINT64_MAX), "vkWaitForFences(clip)")) return false;
        sink(static_cast<const std::uint8_t*>(tap.mapped), cw, ch);
        return true;
    }

    // 🎯T133: pick a DEVICE_LOCAL memory type for the depth image.
    uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags want) {
        VkPhysicalDeviceMemoryProperties mp;
        vkGetPhysicalDeviceMemoryProperties(physicalDevice, &mp);
        for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
            if ((typeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
                return i;
        return UINT32_MAX;
    }

    // 🎯T133: one depth image + view per swapchain image, at the current extent.
    // Called from createSwapchain after the color views exist.
    bool createDepthResources(uint32_t count) {
        depthImages.resize(count, VK_NULL_HANDLE);
        depthMemories.resize(count, VK_NULL_HANDLE);
        depthViews.resize(count, VK_NULL_HANDLE);
        for (uint32_t i = 0; i < count; ++i) {
            VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            ici.imageType     = VK_IMAGE_TYPE_2D;
            ici.format        = kDepthFormat;
            ici.extent        = {extent.width, extent.height, 1};
            ici.mipLevels     = 1;
            ici.arrayLayers   = 1;
            ici.samples       = VK_SAMPLE_COUNT_1_BIT;
            ici.tiling        = VK_IMAGE_TILING_OPTIMAL;
            ici.usage         = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
            ici.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
            ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            if (!vkOk(vkCreateImage(device, &ici, nullptr, &depthImages[i]), "vkCreateImage(depth)"))
                return false;

            VkMemoryRequirements mr;
            vkGetImageMemoryRequirements(device, depthImages[i], &mr);
            uint32_t mt = findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (mt == UINT32_MAX) { SPDLOG_ERROR("no DEVICE_LOCAL memory for depth image"); return false; }
            VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            mai.allocationSize  = mr.size;
            mai.memoryTypeIndex = mt;
            if (!vkOk(vkAllocateMemory(device, &mai, nullptr, &depthMemories[i]), "vkAllocateMemory(depth)"))
                return false;
            vkBindImageMemory(device, depthImages[i], depthMemories[i], 0);

            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image                       = depthImages[i];
            vi.viewType                    = VK_IMAGE_VIEW_TYPE_2D;
            vi.format                      = kDepthFormat;
            vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            vi.subresourceRange.levelCount = 1;
            vi.subresourceRange.layerCount = 1;
            if (!vkOk(vkCreateImageView(device, &vi, nullptr, &depthViews[i]), "vkCreateImageView(depth)"))
                return false;
        }
        return true;
    }

    bool createSwapchain() {
        if (device) vkDeviceWaitIdle(device);
        destroySwapchain();

        int pxW = 0, pxH = 0;
        if (SDL_GetWindowSizeInPixels(window, &pxW, &pxH) && pxW > 0 && pxH > 0) {
            width = pxW; height = pxH;
        }

        VkSurfaceCapabilitiesKHR caps{};
        if (!vkOk(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &caps),
                  "vkGetPhysicalDeviceSurfaceCapabilitiesKHR")) return false;

        uint32_t fmtCount = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &fmtCount, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(fmtCount);
        vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &fmtCount, formats.data());
        VkSurfaceFormatKHR chosen = formats.empty()
            ? VkSurfaceFormatKHR{VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}
            : formats[0];
        for (const auto& f : formats)
            if (f.format == VK_FORMAT_R8G8B8A8_UNORM) { chosen = f; break; }
        swapchainFormat = chosen.format;
        colorSpace      = chosen.colorSpace;

        // Prefer the SDL window pixel size (logical glass). currentExtent can
        // stay in panel-native portrait while the activity is landscape; using
        // it with IDENTITY preTransform re-locks the swapchain to portrait and
        // fights the per-frame size sync. Only trust currentExtent when it
        // matches the window's aspect class (both landscape or both portrait).
        const bool winLandscape = width >= height;
        const bool extLandscape = caps.currentExtent.width >= caps.currentExtent.height;
        if (caps.currentExtent.width != UINT32_MAX
            && caps.currentExtent.width > 0
            && caps.currentExtent.height > 0
            && winLandscape == extLandscape) {
            extent = caps.currentExtent;
        } else {
            extent.width  = std::clamp<uint32_t>(uint32_t(std::max(1, width)),
                                caps.minImageExtent.width,  caps.maxImageExtent.width);
            extent.height = std::clamp<uint32_t>(uint32_t(std::max(1, height)),
                                caps.minImageExtent.height, caps.maxImageExtent.height);
        }
        width  = int(extent.width);
        height = int(extent.height);

        uint32_t imageCount = std::max(2u, caps.minImageCount + 1);
        if (caps.maxImageCount > 0) imageCount = std::min(imageCount, caps.maxImageCount);

        VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        ci.surface          = surface;
        ci.minImageCount    = imageCount;
        ci.imageFormat      = swapchainFormat;
        ci.imageColorSpace  = colorSpace;
        ci.imageExtent      = extent;
        ci.imageArrayLayers = 1;
        ci.imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        // Prefer IDENTITY preTransform. Matching caps.currentTransform (often
        // ROTATE_90 on a landscape-locked phone whose panel is natively
        // portrait) without an app-side pre-rotation matrix makes the
        // compositor spin the framebuffer: landscape content appears on its
        // side and aspect-squashed. Emulator stays on GLES and never hits
        // this; S24/Xclipse takes Vulkan and did. IDENTITY is always
        // supported on Android surfaces we care about; the cost is an
        // occasional compositor blit vs a full clip-space prerotation path.
        // https://developer.android.com/games/optimize/vulkan-prerotation
        VkSurfaceTransformFlagBitsKHR pre = caps.currentTransform;
        if (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) {
            pre = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
        }
        if (pre != caps.currentTransform) {
            SPDLOG_INFO("Vulkan swapchain: preTransform IDENTITY "
                        "(current was {:#x}) — avoid uncompensated rotate",
                        static_cast<unsigned>(caps.currentTransform));
        }
        ci.preTransform     = pre;
        ci.compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        ci.presentMode      = VK_PRESENT_MODE_FIFO_KHR;
        ci.clipped          = VK_TRUE;
        if (!vkOk(vkCreateSwapchainKHR(device, &ci, nullptr, &swapchain), "vkCreateSwapchainKHR"))
            return false;

        uint32_t actualCount = 0;
        vkGetSwapchainImagesKHR(device, swapchain, &actualCount, nullptr);
        images.resize(actualCount);
        vkGetSwapchainImagesKHR(device, swapchain, &actualCount, images.data());
        views.resize(actualCount);
        for (uint32_t i = 0; i < actualCount; ++i) {
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image                       = images[i];
            vi.viewType                    = VK_IMAGE_VIEW_TYPE_2D;
            vi.format                      = swapchainFormat;
            vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            vi.subresourceRange.levelCount = 1;
            vi.subresourceRange.layerCount = 1;
            if (!vkOk(vkCreateImageView(device, &vi, nullptr, &views[i]), "vkCreateImageView"))
                return false;
        }

        if (!createDepthResources(actualCount)) return false;  // 🎯T133

        sync.resize(std::max<size_t>(2, actualCount));
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        for (auto& s : sync) {
            if (!vkOk(vkCreateSemaphore(device, &si, nullptr, &s.presentComplete),
                      "vkCreateSemaphore(presentComplete)") ||
                !vkOk(vkCreateSemaphore(device, &si, nullptr, &s.renderFinished),
                      "vkCreateSemaphore(renderFinished)")) return false;
        }
        frameIndex = 0;
        SPDLOG_INFO("SokolContext: {}x{} Vulkan, {} images, format {}",
                    width, height, actualCount, int(swapchainFormat));
        return true;
    }

    // 🎯T107 / T92.6: read back the just-rendered swapchain image into the sink
    // (RGBA8, top-down — matching the GLES path's contract). Dev-only one-shot,
    // so it creates+destroys its staging buffer / command pool / fence per call
    // rather than caching across resizes. Uses only Vulkan 1.0 + KHR_swapchain
    // entry points (vkCmdCopyImageToBuffer, vkCmdPipelineBarrier — not the 1.3
    // barrier2), so libge links them directly; the caller has already
    // vkQueueWaitIdle'd so the image is rendered and in PRESENT_SRC layout.
    void captureSwapchain(const SokolContext::FrameCaptureSink& sink) {
        if (width <= 0 || height <= 0 || imageIndex >= images.size()) return;
        const VkDeviceSize size = VkDeviceSize(width) * height * 4;

        VkBuffer buf = VK_NULL_HANDLE;
        VkDeviceMemory mem = VK_NULL_HANDLE;
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = size;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (!vkOk(vkCreateBuffer(device, &bci, nullptr, &buf), "vkCreateBuffer(capture)")) return;
        VkMemoryRequirements mr;
        vkGetBufferMemoryRequirements(device, buf, &mr);
        VkPhysicalDeviceMemoryProperties mp;
        vkGetPhysicalDeviceMemoryProperties(physicalDevice, &mp);
        const VkMemoryPropertyFlags want =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        uint32_t mt = UINT32_MAX;
        for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
            if ((mr.memoryTypeBits & (1u << i)) &&
                (mp.memoryTypes[i].propertyFlags & want) == want) { mt = i; break; }
        if (mt == UINT32_MAX) { vkDestroyBuffer(device, buf, nullptr); return; }
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = mr.size;
        mai.memoryTypeIndex = mt;
        if (!vkOk(vkAllocateMemory(device, &mai, nullptr, &mem), "vkAllocateMemory(capture)")) {
            vkDestroyBuffer(device, buf, nullptr); return;
        }
        vkBindBufferMemory(device, buf, mem, 0);

        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.queueFamilyIndex = queueFamily;
        pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        vkCreateCommandPool(device, &pci, nullptr, &pool);
        VkCommandBuffer cb = VK_NULL_HANDLE;
        VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cbai.commandPool = pool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        vkAllocateCommandBuffers(device, &cbai, &cb);

        VkCommandBufferBeginInfo cbbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cb, &cbbi);

        VkImage img = images[imageIndex];
        auto layoutBarrier = [&](VkImageLayout from, VkImageLayout to,
                                 VkAccessFlags srcA, VkAccessFlags dstA,
                                 VkPipelineStageFlags srcS, VkPipelineStageFlags dstS) {
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.oldLayout = from; b.newLayout = to;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = img;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            b.srcAccessMask = srcA; b.dstAccessMask = dstA;
            vkCmdPipelineBarrier(cb, srcS, dstS, 0, 0, nullptr, 0, nullptr, 1, &b);
        };
        layoutBarrier(VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      0, VK_ACCESS_TRANSFER_READ_BIT,
                      VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {uint32_t(width), uint32_t(height), 1};
        vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &region);
        layoutBarrier(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                      VK_ACCESS_TRANSFER_READ_BIT, 0,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        vkEndCommandBuffer(cb);

        VkFence fence = VK_NULL_HANDLE;
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        vkCreateFence(device, &fci, nullptr, &fence);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        vkQueueSubmit(queue, 1, &si, fence);
        vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);

        void* mapped = nullptr;
        if (vkMapMemory(device, mem, 0, size, 0, &mapped) == VK_SUCCESS && mapped) {
            // Swapchain images are top-left origin (Vulkan), so no row flip. The
            // sink wants RGBA8; swizzle if the swapchain happens to be BGRA8.
            if (swapchainFormat == VK_FORMAT_B8G8R8A8_UNORM) {
                const size_t bytes = static_cast<size_t>(size);
                std::vector<std::uint8_t> rgba(bytes);
                const std::uint8_t* src = static_cast<const std::uint8_t*>(mapped);
                for (size_t i = 0; i + 3 < bytes; i += 4) {
                    rgba[i + 0] = src[i + 2];
                    rgba[i + 1] = src[i + 1];
                    rgba[i + 2] = src[i + 0];
                    rgba[i + 3] = src[i + 3];
                }
                sink(rgba.data(), width, height);
            } else {
                sink(static_cast<const std::uint8_t*>(mapped), width, height);
            }
            vkUnmapMemory(device, mem);
        }

        vkDestroyFence(device, fence, nullptr);
        vkDestroyCommandPool(device, pool, nullptr);  // also frees cb
        vkFreeMemory(device, mem, nullptr);
        vkDestroyBuffer(device, buf, nullptr);
    }

    void beginFrame(const float clearColor[4]) override {
        if (paused || !sg_isvalid() || !swapchain || sync.empty()) return;

        // Match GLES: adopt the live window size every frame. Landscape lock
        // settles after the first createSwapchain (portrait → landscape); if
        // we only rebuild on OUT_OF_DATE the game can update Context to
        // landscape while the swapchain is still the portrait images — or
        // the reverse after a preTransform mismatch. Either way content
        // paints "portrait upright" on a landscape-locked activity.
        int pxW = 0, pxH = 0;
        if (window && SDL_GetWindowSizeInPixels(window, &pxW, &pxH)
            && pxW > 0 && pxH > 0
            && (pxW != width || pxH != height)) {
            createSwapchain();
            if (!swapchain) return;
        }

        auto& s = sync[frameIndex % sync.size()];
        VkResult ar = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX,
                                             s.presentComplete, VK_NULL_HANDLE, &imageIndex);
        if (ar == VK_ERROR_OUT_OF_DATE_KHR) { createSwapchain(); return; }
        if (ar == VK_ERROR_SURFACE_LOST_KHR) {
            SPDLOG_INFO("SokolContext: Vulkan surface lost on acquire");
            surfaceLost = true;
            return;
        }
        if (ar != VK_SUCCESS && ar != VK_SUBOPTIMAL_KHR) {
            SPDLOG_ERROR("vkAcquireNextImageKHR failed: VkResult {}", int(ar)); return;
        }

        sg_pass pass{};
        auto& act = pass.action;
        act.colors[0].load_action  = SG_LOADACTION_CLEAR;
        act.colors[0].store_action = SG_STOREACTION_STORE;
        act.colors[0].clear_value  = clearColor
            ? sg_color{clearColor[0], clearColor[1], clearColor[2], clearColor[3]}
            : sg_color{0.f, 0.f, 0.f, 1.f};
        act.depth.load_action  = SG_LOADACTION_CLEAR;   // 🎯T133: clear depth to far
        act.depth.store_action = SG_STOREACTION_DONTCARE;
        act.depth.clear_value  = 1.0f;

        auto& sc = pass.swapchain;
        sc.width        = width;
        sc.height       = height;
        sc.sample_count = 1;
        sc.color_format = sgFormat(swapchainFormat);
        sc.depth_format = SG_PIXELFORMAT_DEPTH;   // 🎯T133
        sc.vulkan.render_image               = vkHandle(images[imageIndex]);
        sc.vulkan.render_view                = vkHandle(views[imageIndex]);
        sc.vulkan.depth_stencil_image        = vkHandle(depthImages[imageIndex]);  // 🎯T133
        sc.vulkan.depth_stencil_view         = vkHandle(depthViews[imageIndex]);   // 🎯T133
        sc.vulkan.render_finished_semaphore  = vkHandle(s.renderFinished);
        sc.vulkan.present_complete_semaphore = vkHandle(s.presentComplete);
        sg_begin_pass(&pass);
        frameOpen = true;
    }

    bool endFrame() override {
        if (paused || !sg_isvalid() || !frameOpen) return false;
        frameOpen = false;

        sg_end_pass();
        sg_commit();

        // 🎯T107 / T92.6 screenshot readback. sg_commit submitted the render with
        // the render_finished semaphore; wait the queue idle so the swapchain
        // image is fully rendered (and in PRESENT_SRC) before copying it out.
        // vkQueueWaitIdle doesn't reset render_finished, so the present below
        // still waits on it correctly.
        if (captureSink) {
            auto sink = std::move(captureSink);
            captureSink = nullptr;
            const int cw = std::exchange(captureW, 0), ch = std::exchange(captureH, 0);
            vkQueueWaitIdle(queue);
            const bool smaller = cw > 0 && ch > 0 && (cw < width || ch < height);
            if (!smaller || !captureScaled(sink, cw, ch)) captureSwapchain(sink);
        }

        auto& s = sync[frameIndex % sync.size()];
        VkSemaphore wait = s.renderFinished;
        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores    = &wait;
        pi.swapchainCount     = 1;
        pi.pSwapchains        = &swapchain;
        pi.pImageIndices      = &imageIndex;
        VkResult pr = vkQueuePresentKHR(queue, &pi);
        // Only a successful (or merely suboptimal) present counts: the host
        // keys framesPresented() and the render-on-demand baseline on it.
        const bool presented = (pr == VK_SUCCESS || pr == VK_SUBOPTIMAL_KHR);
        // OUT_OF_DATE: must recreate. SUBOPTIMAL alone is expected when we
        // deliberately use IDENTITY preTransform while currentTransform is
        // ROTATE_90 — recreating every frame is a livelock (and was).
        if (pr == VK_ERROR_OUT_OF_DATE_KHR) {
            createSwapchain();
        } else if (pr == VK_ERROR_SURFACE_LOST_KHR) {
            SPDLOG_INFO("SokolContext: Vulkan surface lost on present");
            surfaceLost = true;
        } else if (pr != VK_SUCCESS && pr != VK_SUBOPTIMAL_KHR) {
            SPDLOG_ERROR("vkQueuePresentKHR failed: VkResult {}", int(pr));
        }
        frameIndex = (frameIndex + 1) % std::max<size_t>(1, sync.size());
        return presented;
    }

    void onBackground() override {
        paused = true;
        if (device) vkDeviceWaitIdle(device);
        SPDLOG_INFO("SokolContext: backgrounded (Vulkan, paused)");
    }

    void onForeground() override {
        int w = 0, h = 0;
        if (window && SDL_GetWindowSizeInPixels(window, &w, &h) && w > 0 && h > 0) {
            width = w; height = h;
        }
        // The window may be a new one: the old surface cannot be reused.
        if (device) surfaceLost = !rebuildSurface();
        paused = false;
        SPDLOG_INFO("SokolContext: foregrounded (Vulkan), surface {}x{}", width, height);
    }
};

} // namespace

// ── SokolContext: probe → select → delegate ─────────────────────────
SokolContext::SokolContext(const SokolConfig& config) {
    ge::installSignalHandlers();

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_SENSOR)) {
        SPDLOG_ERROR("SDL_Init failed: {}", SDL_GetError());
        return;
    }

    ge_vk_result probe;
    bool accept = (ge_vk_probe(&probe) == GE_VK_ACCEPT);
    // 🎯T205.1 GE_ANDROID_RENDERER=gles takes the GLES path on a device
    // that would pick Vulkan, so a check can exercise both backends' surface
    // handling on one device. Launch environment (intent extras) only; any
    // other value is ignored.
    if (accept) {
        const char* forced = std::getenv("GE_ANDROID_RENDERER");
        if (forced && std::strcmp(forced, "gles") == 0) {
            SPDLOG_INFO("ge_vk_probe: ACCEPT_VULKAN (device \"{}\"), GLES forced by "
                        "GE_ANDROID_RENDERER=gles", probe.device_name);
            accept = false;
        }
    }
    if (accept) {
        SPDLOG_INFO("ge_vk_probe: ACCEPT_VULKAN (device \"{}\")", probe.device_name);
        auto vk = std::make_unique<VkM>();
        if (vk->init(config)) { m = std::move(vk); return; }
        SPDLOG_WARN("Vulkan backend bring-up failed — falling back to GLES3");
        // VkM dtor cleans up partial Vulkan state as it unwinds here.
    } else {
        SPDLOG_INFO("ge_vk_probe: FALLBACK_GLES (reasons: {})",
                    probe.reject_reasons[0] ? probe.reject_reasons : "n/a");
    }

    auto gl = std::make_unique<GlesM>();
    gl->init(config);
    m = std::move(gl);
}

SokolContext::~SokolContext() = default;

int         SokolContext::width()      const { return m->width;  }
int         SokolContext::height()     const { return m->height; }
void        SokolContext::setVirtualSize(int, int) {}
bool        SokolContext::shouldQuit() const { return ge::shouldQuit(); }
SDL_Window* SokolContext::window()     const { return m->window; }

void SokolContext::beginFrame(const float clearColor[4]) { m->beginFrame(clearColor); }
bool SokolContext::endFrame()                            { return m->endFrame(); }
void SokolContext::captureNextFrame(FrameCaptureSink sink) {
    m->captureSink = std::move(sink);
    m->captureW = m->captureH = 0;
}
void SokolContext::captureNextFrameScaled(FrameCaptureSink sink, int w, int h) {
    m->captureSink = std::move(sink);
    m->captureW = w;
    m->captureH = h;
}
void SokolContext::onBackground()                        { m->onBackground(); }
void SokolContext::onForeground()                        { m->onForeground(); }
bool SokolContext::ready()                               { return m->ready(); }

} // namespace ge

#endif // __ANDROID__
