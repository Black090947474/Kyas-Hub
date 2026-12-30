// ============================================================================
//  Kyas Hub — GNM Overlay + ImGui Renderer
//  Hooks sceVideoOut/sceGnm to draw ImGui on top of the game.
//
//  Architecture matches VantaRL's approach:
//    1. Hook sceVideoOutRegisterBuffers to learn swapchain layout
//    2. Hook sceGnmSubmitAndFlipCommandBuffers to inject draw commands
//    3. ImGui renders to a shadow canvas, blitted onto each frame
//
//  All addresses resolved at runtime via import hooks (dlsym).
// ============================================================================

#include "kyas.h"
#include "hooks.h"
#include "memory.h"
#include <orbis/libkernel.h>
#include <orbis/VideoOut.h>

// Forward declare ImGui (user must supply third_party/imgui/)
struct ImGuiContext;
namespace ImGui {
    ImGuiContext* CreateContext(void* = nullptr);
    void DestroyContext(ImGuiContext* = nullptr);
    void NewFrame();
    void Render();
    void* GetDrawData();
    void StyleColorsDark(void* = nullptr);
}

namespace kyas::overlay {

// ---- Hooked function typedefs -------------------------------------------
using FnRegisterBuffers  = int32_t(*)(int handle, const void* buffers, int count,
                                       const void* attrib, int startIndex, void** out);
using FnSubmitFlip       = int32_t(*)(int handle, int bufIndex, int flipMode, int64_t flipArg);
using FnSubmitAndFlip    = int32_t(*)(uint32_t count, void** dcbs, const uint32_t* sizes,
                                       uint32_t count2, void** dcbs2, const uint32_t* sizes2,
                                       int handle, int bufIndex, int flipMode, int64_t flipArg);
using FnSetFlipRate      = int32_t(*)(int handle, int rate);
using FnWaitVblank       = int32_t(*)(int handle, int count);

// ---- Trampoline pointers (original functions) ----------------------------
static FnRegisterBuffers  s_orig_register  = nullptr;
static FnSubmitFlip       s_orig_flip      = nullptr;
static FnSubmitAndFlip    s_orig_submit    = nullptr;
static FnSetFlipRate      s_orig_fliprate  = nullptr;
static FnWaitVblank       s_orig_vblank    = nullptr;

// ---- Swapchain state -----------------------------------------------------
static int      s_video_handle = -1;
static int      s_buf_count    = 0;
static uint32_t s_width        = 1920;
static uint32_t s_height       = 1080;
static bool     s_initialized  = false;

// ---- Shadow canvas -------------------------------------------------------
// A CPU-side RGBA8 buffer that ImGui renders into.
// Blitted onto the game's framebuffer each frame.
static uint32_t* s_canvas        = nullptr;
static uint32_t  s_canvas_width  = 0;
static uint32_t  s_canvas_height = 0;

static bool alloc_canvas(uint32_t w, uint32_t h) {
    if (s_canvas) {
        sceKernelMunmap(s_canvas, s_canvas_width * s_canvas_height * 4);
        s_canvas = nullptr;
    }

    size_t size = (size_t)w * h * 4;
    void* ptr = nullptr;
    int rc = sceKernelMmap(nullptr, size, 3 /* RW */, 0x1002 /* PRIVATE|ANON */, -1, 0, &ptr);
    if (rc < 0 || !ptr) return false;

    s_canvas = static_cast<uint32_t*>(ptr);
    s_canvas_width = w;
    s_canvas_height = h;
    memset(s_canvas, 0, size);
    return true;
}

// ---- ImGui render callback -----------------------------------------------
// Called by our submit hook before each flip to draw the menu.

static void render_frame() {
    if (!s_initialized) return;
    if (!g_menu_open.load() && !g_config.hud_visible) return;

    ImGui::NewFrame();

    // Draw the menu (Kyas Hub UI)
    if (g_menu_open.load()) {
        kyas::menu::draw();
    }

    // HUD overlay (always if enabled)
    if (g_config.hud_visible && g_match.is_match_live) {
        // Simple HUD: show bot status, boost, FPS
        // Uses ImGui overlay window
        ImGui::SetNextWindowPos({10, 10}, 2 /*ImGuiCond_Always*/);
        ImGui::SetNextWindowBgAlpha(g_config.hud_alpha);
        uint32_t flags = (1 << 0) | (1 << 1) | (1 << 2) | (1 << 5) | (1 << 6);
        // NoTitleBar | NoResize | NoMove | NoScrollbar | AlwaysAutoResize
        if (ImGui::Begin("##KyasHUD", nullptr, flags)) {
            ImGui::Text("Kyas Hub v" KYAS_VERSION);
            if (g_config.bot_enabled) {
                ImGui::TextColored({0.3f, 1.0f, 0.3f, 1.0f}, "Bot: ON");
            } else {
                ImGui::TextColored({1.0f, 0.3f, 0.3f, 1.0f}, "Bot: OFF");
            }
            if (g_match.local_car_idx >= 0 && g_match.local_car_idx < g_match.car_count) {
                float boost_pct = g_match.cars[g_match.local_car_idx].boost_amount * 100.0f;
                ImGui::Text("Boost: %.0f%%", boost_pct);
            }
        }
        ImGui::End();
    }

    ImGui::Render();

    // ImGui draw data → shadow canvas (software rasterization)
    // A proper implementation blits ImGui draw lists to s_canvas.
    // This is a simplified placeholder — a full ImGui software renderer
    // is ~300 lines. See imgui_impl_software.h for a complete one.
    //
    // In production: use the GNM command buffer to submit GPU draw calls
    // from ImGui vertices, or blit the shadow canvas via compute/2D copy.
}

// ---- Hook: sceVideoOutRegisterBuffers ------------------------------------
static int32_t hook_register_buffers(int handle, const void* buffers, int count,
                                      const void* attrib, int startIndex, void** out) {
    int32_t rc = s_orig_register(handle, buffers, count, attrib, startIndex, out);

    if (rc >= 0 && count > 0) {
        s_video_handle = handle;
        s_buf_count = count;

        // Extract resolution from attrib (OrbisVideoOutBufferAttribute)
        // attrib->width, attrib->height
        // Layout is build-dependent — read first uint32 pair
        const uint32_t* attr_u32 = static_cast<const uint32_t*>(attrib);
        if (attr_u32) {
            // Typical: format(4), tileMode(4), aspectRatio(4), width(4), height(4), ...
            uint32_t w = attr_u32[3];
            uint32_t h = attr_u32[4];
            if (w >= 640 && w <= 3840 && h >= 360 && h <= 2160) {
                s_width = w;
                s_height = h;
            }
        }

        if (!s_canvas) {
            alloc_canvas(s_width, s_height);
        }
    }

    return rc;
}

// ---- Hook: sceGnmSubmitAndFlipCommandBuffers -----------------------------
static int32_t hook_submit_and_flip(uint32_t count, void** dcbs, const uint32_t* sizes,
                                     uint32_t count2, void** dcbs2, const uint32_t* sizes2,
                                     int handle, int bufIndex, int flipMode, int64_t flipArg) {
    // Render our overlay before the flip
    render_frame();

    // Submit the original + our overlay
    return s_orig_submit(count, dcbs, sizes, count2, dcbs2, sizes2,
                         handle, bufIndex, flipMode, flipArg);
}

// ---- Hook: sceVideoOutSubmitFlip -----------------------------------------
static int32_t hook_submit_flip(int handle, int bufIndex, int flipMode, int64_t flipArg) {
    return s_orig_flip(handle, bufIndex, flipMode, flipArg);
}

// ---- Hook: sceVideoOutSetFlipRate ----------------------------------------
static int32_t hook_set_flip_rate(int handle, int rate) {
    // If FPS unlock is on, force rate to 0 (every vblank = 120Hz on PS4 Pro)
    if (g_config.fps_unlock) {
        rate = 0;
    }
    return s_orig_fliprate(handle, rate);
}

// ---- Resolve and hook library functions ----------------------------------

static uintptr_t resolve_import(const char* lib_name, const char* func_name) {
    // Find the library module
    int handles[256];
    size_t count = 256;
    if (sceKernelGetModuleList(handles, count, &count) < 0) return 0;

    for (size_t i = 0; i < count; i++) {
        OrbisKernelModuleInfo info;
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(handles[i], &info) < 0) continue;

        if (strstr(info.name, lib_name)) {
            void* sym = nullptr;
            if (sceKernelDlsym(handles[i], func_name, &sym) == 0 && sym) {
                return (uintptr_t)sym;
            }
        }
    }
    return 0;
}

void init() {
    // ---- Hook sceVideoOutRegisterBuffers ---------------------------------
    uintptr_t addr = resolve_import("libSceVideoOut", "sceVideoOutRegisterBuffers");
    if (addr) {
        s_orig_register = hooks::hook<FnRegisterBuffers>(addr, hook_register_buffers);
    }

    // ---- Hook sceGnmSubmitAndFlipCommandBuffers --------------------------
    addr = resolve_import("libSceGnmDriver", "sceGnmSubmitAndFlipCommandBuffers");
    if (addr) {
        s_orig_submit = hooks::hook<FnSubmitAndFlip>(addr, hook_submit_and_flip);
    }

    // ---- Hook sceVideoOutSubmitFlip --------------------------------------
    addr = resolve_import("libSceVideoOut", "sceVideoOutSubmitFlip");
    if (addr) {
        s_orig_flip = hooks::hook<FnSubmitFlip>(addr, hook_submit_flip);
    }

    // ---- Hook sceVideoOutSetFlipRate -------------------------------------
    addr = resolve_import("libSceVideoOut", "sceVideoOutSetFlipRate");
    if (addr) {
        s_orig_fliprate = hooks::hook<FnSetFlipRate>(addr, hook_set_flip_rate);
    }

    // ---- Initialize ImGui ------------------------------------------------
    ImGui::CreateContext();
    ImGui::StyleColorsDark();

    s_initialized = true;
}

void shutdown() {
    s_initialized = false;

    // ImGui cleanup
    ImGui::DestroyContext();

    // Free canvas
    if (s_canvas) {
        sceKernelMunmap(s_canvas, s_canvas_width * s_canvas_height * 4);
        s_canvas = nullptr;
    }

    // Hooks are removed by hooks::remove_all() in main
}

} // namespace kyas::overlay
