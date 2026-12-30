// ============================================================================
//  Kyas Hub — scePad Hook Layer + Bot Input Injection
//  Hooks all scePad* functions to inject bot controller inputs.
//
//  How it works:
//    - Hook scePadRead/scePadReadState to overwrite button/analog data
//    - Hook scePadOpen/scePadClose for handle tracking
//    - Splitscreen: fake second user via sceUserService hooks
//    - Menu toggle: L3+R3 combo detection
//
//  Bot writes to g_bot_input (BotsInput), pad hooks read it each frame.
// ============================================================================

#include "kyas.h"
#include "hooks.h"
#include "memory.h"
#include <orbis/libkernel.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>

namespace kyas::pad {

// ---- Structures matching PS4 SDK ----------------------------------------

struct ScePadData {
    uint32_t buttons;
    uint8_t  lx, ly;     // left stick
    uint8_t  rx, ry;     // right stick
    uint8_t  l2, r2;     // triggers
    uint16_t padding;
    // ... (extended fields exist but we only need these)
};

// ---- Hooked function typedefs -------------------------------------------

using FnPadRead            = int32_t(*)(int handle, ScePadData* data, int count);
using FnPadReadState       = int32_t(*)(int handle, void* state);
using FnPadOpen            = int32_t(*)(int userId, int type, int index, void* param);
using FnPadClose           = int32_t(*)(int handle);
using FnPadGetHandle       = int32_t(*)(int userId, int type, int index);
using FnPadGetInfo         = int32_t(*)(int handle, void* info);
using FnPadSetLightBar     = int32_t(*)(int handle, const void* color);
using FnPadResetLightBar   = int32_t(*)(int handle);
using FnPadSetVibration    = int32_t(*)(int handle, const void* param);
using FnUserGetEvent       = int32_t(*)(void* event);
using FnUserGetLoginList   = int32_t(*)(int32_t* list, int* count);
using FnUserGetName        = int32_t(*)(int userId, char* name, size_t size);

// ---- Trampoline pointers ------------------------------------------------

static FnPadRead           s_orig_read        = nullptr;
static FnPadReadState      s_orig_readstate   = nullptr;
static FnPadOpen           s_orig_open        = nullptr;
static FnPadClose          s_orig_close       = nullptr;
static FnPadGetHandle      s_orig_gethandle   = nullptr;
static FnPadGetInfo        s_orig_getinfo     = nullptr;
static FnPadSetLightBar    s_orig_setlight    = nullptr;
static FnPadResetLightBar  s_orig_resetlight  = nullptr;
static FnPadSetVibration   s_orig_setvib      = nullptr;
static FnUserGetEvent      s_orig_userevent   = nullptr;
static FnUserGetLoginList  s_orig_userlist    = nullptr;
static FnUserGetName       s_orig_username    = nullptr;

// ---- State --------------------------------------------------------------

static int     s_real_handle     = -1;      // real controller handle
static int     s_fake_handle     = 0x4B59;  // fake handle for splitscreen bot ("KY")
static int32_t s_real_user_id    = -1;
static int32_t s_fake_user_id    = 0x4B48;  // "KH"
static bool    s_splitscreen_active = false;

// Bot input written by kyas::bot each tick
BotInput g_bot_input = {};
static std::atomic<bool> s_bot_has_input{false};

// L3+R3 toggle detection
static bool s_prev_l3r3 = false;

// PS4 button masks
static constexpr uint32_t BTN_L3     = 0x0002;
static constexpr uint32_t BTN_R3     = 0x0004;
static constexpr uint32_t BTN_CROSS  = 0x4000;    // X / Jump
static constexpr uint32_t BTN_CIRCLE = 0x2000;     // O / Boost
static constexpr uint32_t BTN_SQUARE = 0x8000;     // [] / Handbrake
static constexpr uint32_t BTN_L1     = 0x0100;
static constexpr uint32_t BTN_R1     = 0x0200;

// ---- Convert BotInput → ScePadData --------------------------------------

static void inject_bot_input(ScePadData* data) {
    if (!g_config.bot_enabled || !s_bot_has_input.load()) return;
    if (!g_match.is_match_live) return;

    BotInput& bi = g_bot_input;

    // Steer: -1.0 (left) to 1.0 (right) → LX: 0–255
    float steer_clamped = bi.steer < -1.0f ? -1.0f : (bi.steer > 1.0f ? 1.0f : bi.steer);
    data->lx = (uint8_t)(128 + (int)(steer_clamped * 127.0f));

    // Throttle: -1.0 (reverse) to 1.0 (forward) → R2 (forward) or L2 (reverse)
    if (bi.throttle > 0.01f) {
        float t = bi.throttle > 1.0f ? 1.0f : bi.throttle;
        data->r2 = (uint8_t)(t * 255.0f);
        data->l2 = 0;
    } else if (bi.throttle < -0.01f) {
        float t = bi.throttle < -1.0f ? -1.0f : bi.throttle;
        data->l2 = (uint8_t)((-t) * 255.0f);
        data->r2 = 0;
    } else {
        data->l2 = 0;
        data->r2 = 0;
    }

    // Pitch/Yaw/Roll → right stick (air control)
    // Pitch: -1 (nose down) to 1 (nose up) → RY
    float pitch_c = bi.pitch < -1.0f ? -1.0f : (bi.pitch > 1.0f ? 1.0f : bi.pitch);
    data->ry = (uint8_t)(128 + (int)(pitch_c * 127.0f));

    // Yaw: use LX when airborne (Rocket League uses LX for yaw in air too)
    // Roll: RX
    float roll_c = bi.roll < -1.0f ? -1.0f : (bi.roll > 1.0f ? 1.0f : bi.roll);
    data->rx = (uint8_t)(128 + (int)(roll_c * 127.0f));

    // Buttons
    uint32_t btn = 0;
    if (bi.jump)      btn |= BTN_CROSS;
    if (bi.boost)     btn |= BTN_CIRCLE;
    if (bi.handbrake) btn |= BTN_SQUARE;

    // Preserve L3/R3 from real input so toggle still works
    btn |= (data->buttons & (BTN_L3 | BTN_R3));

    data->buttons = btn;
}

// ---- Menu toggle detection ----------------------------------------------

static void check_menu_toggle(const ScePadData* data) {
    bool l3r3 = (data->buttons & BTN_L3) && (data->buttons & BTN_R3);
    if (l3r3 && !s_prev_l3r3) {
        // Rising edge → toggle menu
        bool was_open = g_menu_open.load();
        g_menu_open.store(!was_open);
    }
    s_prev_l3r3 = l3r3;
}

// ---- Hook: scePadRead ---------------------------------------------------

static int32_t hook_pad_read(int handle, ScePadData* data, int count) {
    int32_t rc = s_orig_read(handle, data, count);
    if (rc <= 0 || !data) return rc;

    // Only intercept the real controller (or the fake splitscreen one)
    if (handle == s_real_handle || handle == s_fake_handle) {
        for (int i = 0; i < rc; i++) {
            check_menu_toggle(&data[i]);

            // If menu is open, eat all input except L3+R3
            if (g_menu_open.load()) {
                // Menu consumes input — zero out game controls
                // but kyas::menu handles reading pad state for navigation
                continue;
            }

            // Inject bot controls
            if (handle == s_real_handle || (s_splitscreen_active && handle == s_fake_handle)) {
                inject_bot_input(&data[i]);
            }
        }
    }

    return rc;
}

// ---- Hook: scePadReadState (alternative API) ----------------------------

static int32_t hook_pad_readstate(int handle, void* state) {
    int32_t rc = s_orig_readstate(handle, state);
    if (rc < 0 || !state) return rc;

    // ScePadReadStateData layout: buttons at offset 0, sticks at offset 4
    // This varies by firmware — cast first field as ScePadData for simplicity
    ScePadData* data = static_cast<ScePadData*>(state);
    if (handle == s_real_handle || handle == s_fake_handle) {
        check_menu_toggle(data);
        if (!g_menu_open.load()) {
            inject_bot_input(data);
        }
    }

    return rc;
}

// ---- Hook: scePadOpen ---------------------------------------------------

static int32_t hook_pad_open(int userId, int type, int index, void* param) {
    int32_t handle = s_orig_open(userId, type, index, param);

    if (handle >= 0) {
        if (userId == s_real_user_id || s_real_handle < 0) {
            s_real_handle = handle;
            s_real_user_id = userId;
        }
    }

    // If splitscreen requested, return fake handle for second "user"
    if (s_splitscreen_active && userId == s_fake_user_id) {
        return s_fake_handle;
    }

    return handle;
}

// ---- Hook: scePadClose --------------------------------------------------

static int32_t hook_pad_close(int handle) {
    if (handle == s_fake_handle) {
        // Don't close our fake handle
        return 0;
    }
    if (handle == s_real_handle) {
        s_real_handle = -1;
    }
    return s_orig_close(handle);
}

// ---- Hook: scePadGetHandle ----------------------------------------------

static int32_t hook_pad_gethandle(int userId, int type, int index) {
    if (s_splitscreen_active && userId == s_fake_user_id) {
        return s_fake_handle;
    }
    return s_orig_gethandle(userId, type, index);
}

// ---- Hook: scePadGetControllerInformation --------------------------------

static int32_t hook_pad_getinfo(int handle, void* info) {
    if (handle == s_fake_handle && s_splitscreen_active) {
        // Fill with valid controller info for our fake pad
        int32_t rc = s_orig_getinfo(s_real_handle, info);
        return rc;
    }
    return s_orig_getinfo(handle, info);
}

// ---- Hook: scePadSetLightBar --------------------------------------------

static int32_t hook_set_lightbar(int handle, const void* color) {
    if (handle == s_fake_handle) return 0; // ignore for fake pad
    return s_orig_setlight(handle, color);
}

// ---- Hook: scePadResetLightBar ------------------------------------------

static int32_t hook_reset_lightbar(int handle) {
    if (handle == s_fake_handle) return 0;
    return s_orig_resetlight(handle);
}

// ---- Hook: scePadSetVibration -------------------------------------------

static int32_t hook_set_vibration(int handle, const void* param) {
    if (handle == s_fake_handle) return 0;
    return s_orig_setvib(handle, param);
}

// ---- Hook: sceUserServiceGetEvent (splitscreen) -------------------------

static int32_t hook_user_get_event(void* event) {
    // Let real events through, inject fake user login if splitscreen active
    return s_orig_userevent(event);
}

// ---- Hook: sceUserServiceGetLoginUserIdList (splitscreen) ----------------

static int32_t hook_user_get_login_list(int32_t* list, int* count) {
    int32_t rc = s_orig_userlist(list, count);

    if (rc >= 0 && s_splitscreen_active && list && count) {
        // Append our fake user
        int c = *count;
        if (c < 4) { // PS4 max 4 users
            list[c] = s_fake_user_id;
            *count = c + 1;
        }
    }

    return rc;
}

// ---- Hook: sceUserServiceGetUserName (splitscreen) ----------------------

static int32_t hook_user_get_name(int userId, char* name, size_t size) {
    if (userId == s_fake_user_id && s_splitscreen_active) {
        const char* bot_name = "KyasBot";
        size_t len = 7;
        if (len >= size) len = size - 1;
        memcpy(name, bot_name, len);
        name[len] = 0;
        return 0;
    }
    return s_orig_username(userId, name, size);
}

// ---- Resolve helper (same as overlay.cpp) --------------------------------

static uintptr_t resolve_import(const char* lib_name, const char* func_name) {
    int handles[256];
    size_t count = 256;
    if (sceKernelGetModuleList(handles, count, &count) < 0) return 0;

    for (size_t i = 0; i < count; i++) {
        OrbisKernelModuleInfo info;
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(handles[i], &info) < 0) continue;
        if (strstr(info.name, lib_name)) {
            void* sym = nullptr;
            if (sceKernelDlsym(handles[i], func_name, &sym) == 0 && sym)
                return (uintptr_t)sym;
        }
    }
    return 0;
}

// ---- Public API ---------------------------------------------------------

void set_bot_input(const BotInput& input) {
    g_bot_input = input;
    s_bot_has_input.store(true);
}

void clear_bot_input() {
    g_bot_input = {};
    s_bot_has_input.store(false);
}

void set_splitscreen(bool enabled) {
    s_splitscreen_active = enabled;
}

void init() {
    // ---- scePad hooks ----
    uintptr_t addr;

    addr = resolve_import("libScePad", "scePadRead");
    if (addr) s_orig_read = hooks::hook<FnPadRead>(addr, hook_pad_read);

    addr = resolve_import("libScePad", "scePadReadState");
    if (addr) s_orig_readstate = hooks::hook<FnPadReadState>(addr, hook_pad_readstate);

    addr = resolve_import("libScePad", "scePadOpen");
    if (addr) s_orig_open = hooks::hook<FnPadOpen>(addr, hook_pad_open);

    addr = resolve_import("libScePad", "scePadClose");
    if (addr) s_orig_close = hooks::hook<FnPadClose>(addr, hook_pad_close);

    addr = resolve_import("libScePad", "scePadGetHandle");
    if (addr) s_orig_gethandle = hooks::hook<FnPadGetHandle>(addr, hook_pad_gethandle);

    addr = resolve_import("libScePad", "scePadGetControllerInformation");
    if (addr) s_orig_getinfo = hooks::hook<FnPadGetInfo>(addr, hook_pad_getinfo);

    addr = resolve_import("libScePad", "scePadSetLightBar");
    if (addr) s_orig_setlight = hooks::hook<FnPadSetLightBar>(addr, hook_set_lightbar);

    addr = resolve_import("libScePad", "scePadResetLightBar");
    if (addr) s_orig_resetlight = hooks::hook<FnPadResetLightBar>(addr, hook_reset_lightbar);

    addr = resolve_import("libScePad", "scePadSetVibration");
    if (addr) s_orig_setvib = hooks::hook<FnPadSetVibration>(addr, hook_set_vibration);

    // ---- sceUserService hooks (splitscreen) ----
    addr = resolve_import("libSceUserService", "sceUserServiceGetEvent");
    if (addr) s_orig_userevent = hooks::hook<FnUserGetEvent>(addr, hook_user_get_event);

    addr = resolve_import("libSceUserService", "sceUserServiceGetLoginUserIdList");
    if (addr) s_orig_userlist = hooks::hook<FnUserGetLoginList>(addr, hook_user_get_login_list);

    addr = resolve_import("libSceUserService", "sceUserServiceGetUserName");
    if (addr) s_orig_username = hooks::hook<FnUserGetName>(addr, hook_user_get_name);
}

void shutdown() {
    clear_bot_input();
    s_splitscreen_active = false;
    // Hooks removed by hooks::remove_all() in main
}

} // namespace kyas::pad
