// ============================================================================
//  Kyas Hub — Extra Features
//  - 120 FPS Unlock (PS4 Pro via flip rate)
//  - Item Changer (client-side cosmetic swap via UE3 property writes)
//
//  FPS unlock works via sceVideoOutSetFlipRate hook (in overlay.cpp).
//  Item changer writes directly to UE3 object properties.
// ============================================================================

#include "kyas.h"
#include "memory.h"
#include <cstdio>

namespace kyas::features {

// ---- Logging ------------------------------------------------------------

static int s_log_fd = -1;

static void log_open() {
    sceKernelMkdir("/data/KyasHub", 0777);
    s_log_fd = sceKernelOpen("/data/KyasHub/features.log",
                              0x0602 /* O_WRONLY|O_CREAT|O_TRUNC */, 0666);
}

static void flog(const char* fmt, ...) {
    if (s_log_fd < 0) return;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int len = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (len > 0) sceKernelWrite(s_log_fd, buf, len);
}

// ---- Item Changer -------------------------------------------------------
//
// Rocket League loadout is stored in UE3 objects. Each loadout slot
// (body, decal, wheels, etc.) has an item ID as a UProperty int field.
//
// The exact offsets are build-dependent and must be discovered at runtime
// via the same UE3 reflection system in ue3.cpp.
//
// Flow:
//   1. Find the local player's loadout object (via Car_TA → PRI_TA → Loadout)
//   2. Write the desired item IDs to each slot's property offset
//   3. This is client-side only — server and other players see original items
//

// Item slot property offsets — UNKNOWN until discovered at runtime
struct ItemOffsets {
    int32_t body;
    int32_t decal;
    int32_t wheels;
    int32_t boost;
    int32_t topper;
    int32_t antenna;
    int32_t trail;
    int32_t goal_explosion;
    bool    discovered;
};

static ItemOffsets s_item_offsets = {-1, -1, -1, -1, -1, -1, -1, -1, false};
static uintptr_t  s_loadout_obj  = 0;

// Item changer tries to discover loadout offsets via UE3 reflection
static void discover_item_offsets() {
    if (s_item_offsets.discovered) return;

    // The loadout object class is typically "Loadout_TA" or similar
    // We need to find it via the PRI → Loadout chain
    // This is build-dependent — log what we find

    flog("[items] Attempting item offset discovery...\n");

    // Property names to search for in the loadout class:
    //   Body, Decal, Wheels, RocketBoost, Topper, Antenna, Trail, GoalExplosion
    //
    // These must be resolved by walking the UProperty chain of the loadout class
    // at runtime. ue3.cpp's property walker handles this.
    //
    // For now, mark as not-discovered — the user needs to provide the offsets
    // from their specific build, or we scan for them at runtime in ue3.cpp.

    flog("[items] Item offsets: NOT YET DISCOVERED — build-specific\n");
    flog("[items] To use item changer, item property offsets must be found\n");
    flog("[items] via UE3 property chain walking on the Loadout class.\n");

    // Don't set discovered=true until we actually have them
}

static void apply_item_changes() {
    if (!g_config.item_changer_enabled) return;
    if (!s_item_offsets.discovered) return;
    if (s_loadout_obj == 0) return;

    // Write each item ID to the corresponding property offset
    if (s_item_offsets.body >= 0 && g_config.item_body_id > 0) {
        mem::write<int32_t>(s_loadout_obj + s_item_offsets.body, g_config.item_body_id);
    }
    if (s_item_offsets.decal >= 0 && g_config.item_decal_id > 0) {
        mem::write<int32_t>(s_loadout_obj + s_item_offsets.decal, g_config.item_decal_id);
    }
    if (s_item_offsets.wheels >= 0 && g_config.item_wheel_id > 0) {
        mem::write<int32_t>(s_loadout_obj + s_item_offsets.wheels, g_config.item_wheel_id);
    }
    if (s_item_offsets.boost >= 0 && g_config.item_boost_id > 0) {
        mem::write<int32_t>(s_loadout_obj + s_item_offsets.boost, g_config.item_boost_id);
    }
    if (s_item_offsets.topper >= 0 && g_config.item_topper_id > 0) {
        mem::write<int32_t>(s_loadout_obj + s_item_offsets.topper, g_config.item_topper_id);
    }
    if (s_item_offsets.antenna >= 0 && g_config.item_antenna_id > 0) {
        mem::write<int32_t>(s_loadout_obj + s_item_offsets.antenna, g_config.item_antenna_id);
    }
    if (s_item_offsets.trail >= 0 && g_config.item_trail_id > 0) {
        mem::write<int32_t>(s_loadout_obj + s_item_offsets.trail, g_config.item_trail_id);
    }
    if (s_item_offsets.goal_explosion >= 0 && g_config.item_ge_id > 0) {
        mem::write<int32_t>(s_loadout_obj + s_item_offsets.goal_explosion, g_config.item_ge_id);
    }
}

// ---- 120 FPS Unlock -----------------------------------------------------
//
// The actual hook lives in overlay.cpp (sceVideoOutSetFlipRate).
// This module just logs and manages the state.
//
// PS4 Pro at 1080p can do 120Hz on compatible displays.
// Forcing flipRate=0 tells the system to present every vblank.
//

// ---- Public API ---------------------------------------------------------

void init() {
    log_open();
    flog("[features] Init\n");

    if (g_config.fps_unlock) {
        flog("[features] 120 FPS unlock: ENABLED (via overlay flip rate hook)\n");
    }

    if (g_config.item_changer_enabled) {
        flog("[features] Item changer: ENABLED — will attempt discovery\n");
    }
}

void tick() {
    // Item changer: try discovery each tick until found
    if (g_config.item_changer_enabled && !s_item_offsets.discovered) {
        discover_item_offsets();
    }

    // Apply item changes if we have offsets
    if (g_config.item_changer_enabled && s_item_offsets.discovered) {
        apply_item_changes();
    }
}

void shutdown() {
    flog("[features] Shutdown\n");
    if (s_log_fd >= 0) {
        sceKernelClose(s_log_fd);
        s_log_fd = -1;
    }
}

} // namespace kyas::features
