// ============================================================================
//  Kyas Hub — Config Serialization + Profile System
//  Saves/loads to /data/GoldHEN/kyas_cfg.bin and kyas_profile_N.bin
//
//  Binary format: magic(4) + version(4) + sizeof(KyasConfig) raw bytes.
//  Versioned so future builds can migrate old configs.
// ============================================================================

#include "kyas.h"
#include <orbis/libkernel.h>
#include <cstdio>
#include <cstring>

namespace kyas::config {

// ---- On-disk format -----------------------------------------------------

static constexpr uint32_t CFG_MAGIC   = 0x4B594153; // "KYAS"
static constexpr uint32_t CFG_VERSION = 1;

struct CfgHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t data_size;
    uint32_t reserved;
};

// ---- File I/O helpers (PS4 kernel) --------------------------------------

static bool write_file(const char* path, const void* data, size_t size) {
    int fd = sceKernelOpen(path, 0x0602 /* O_WRONLY|O_CREAT|O_TRUNC */, 0666);
    if (fd < 0) return false;

    ssize_t written = sceKernelWrite(fd, data, size);
    sceKernelClose(fd);

    return written == (ssize_t)size;
}

static bool read_file(const char* path, void* data, size_t size) {
    int fd = sceKernelOpen(path, 0x0000 /* O_RDONLY */, 0);
    if (fd < 0) return false;

    ssize_t rd = sceKernelRead(fd, data, size);
    sceKernelClose(fd);

    return rd == (ssize_t)size;
}

static bool file_exists(const char* path) {
    int fd = sceKernelOpen(path, 0x0000, 0);
    if (fd < 0) return false;
    sceKernelClose(fd);
    return true;
}

// ---- Ensure directories exist -------------------------------------------

static void ensure_dirs() {
    sceKernelMkdir("/data/KyasHub", 0777);
    sceKernelMkdir("/data/GoldHEN", 0777);
}

// ---- Defaults -----------------------------------------------------------

void reset_defaults() {
    g_config = {};
    g_config.bot_enabled          = false;
    g_config.bot_model_index      = 0;
    g_config.bot_pause_duration   = 0.5f;
    g_config.bot_auto_pause       = true;
    g_config.bot_aggression       = 0.5f;
    g_config.bot_reaction_delay   = 0.0f;
    g_config.bot_aerial           = false;
    g_config.bot_speedflip        = false;
    g_config.bot_advanced_mechanics = false;

    g_config.split_pad_mask   = 0;
    g_config.split_p2_enabled = false;
    g_config.split_p3_enabled = false;

    g_config.hud_visible  = true;
    g_config.hud_alpha    = 0.6f;
    g_config.menu_alpha   = 0.85f;
    g_config.menu_visible = false;
    g_config.fps_unlock   = false;
    g_config.boost_hud    = true;

    g_config.items_enabled     = false;
    g_config.body_id           = 0;
    g_config.decal_id          = 0;
    g_config.wheel_id          = 0;
    g_config.boost_trail_id    = 0;
    g_config.topper_id         = 0;
    g_config.antenna_id        = 0;
    g_config.paint_id          = 0;
    g_config.trail_id          = 0;
    g_config.goal_explosion_id = 0;

    g_config.datalog_enabled = false;

    g_config.active_profile = 0;
}

// ---- Save / Load main config -------------------------------------------

bool save() {
    ensure_dirs();

    CfgHeader hdr = {};
    hdr.magic     = CFG_MAGIC;
    hdr.version   = CFG_VERSION;
    hdr.data_size = sizeof(KyasConfig);
    hdr.reserved  = 0;

    // Write header + config
    uint8_t buf[sizeof(CfgHeader) + sizeof(KyasConfig)];
    memcpy(buf, &hdr, sizeof(hdr));
    memcpy(buf + sizeof(hdr), &g_config, sizeof(g_config));

    bool ok = write_file(KYAS_CFG_PATH, buf, sizeof(buf));
    return ok;
}

bool load() {
    if (!file_exists(KYAS_CFG_PATH)) {
        reset_defaults();
        return false;
    }

    uint8_t buf[sizeof(CfgHeader) + sizeof(KyasConfig)];
    if (!read_file(KYAS_CFG_PATH, buf, sizeof(buf))) {
        reset_defaults();
        return false;
    }

    CfgHeader hdr;
    memcpy(&hdr, buf, sizeof(hdr));

    // Validate
    if (hdr.magic != CFG_MAGIC) {
        reset_defaults();
        return false;
    }

    if (hdr.version != CFG_VERSION) {
        // Future: migration logic
        reset_defaults();
        return false;
    }

    if (hdr.data_size != sizeof(KyasConfig)) {
        reset_defaults();
        return false;
    }

    memcpy(&g_config, buf + sizeof(hdr), sizeof(g_config));

    // Sanity clamp
    g_config.bot_aggression    = g_config.bot_aggression < 0 ? 0 : (g_config.bot_aggression > 1 ? 1 : g_config.bot_aggression);
    g_config.bot_reaction_delay = g_config.bot_reaction_delay < 0 ? 0 : (g_config.bot_reaction_delay > 1 ? 1 : g_config.bot_reaction_delay);
    g_config.hud_alpha         = g_config.hud_alpha < 0.1f ? 0.1f : (g_config.hud_alpha > 1 ? 1 : g_config.hud_alpha);
    g_config.menu_alpha        = g_config.menu_alpha < 0.3f ? 0.3f : (g_config.menu_alpha > 1 ? 1 : g_config.menu_alpha);
    g_config.active_profile    = g_config.active_profile < 0 ? 0 : (g_config.active_profile >= KYAS_MAX_PROFILES ? 0 : g_config.active_profile);

    return true;
}

// ---- Profiles -----------------------------------------------------------

static void profile_path(int idx, char* out, size_t out_size) {
    snprintf(out, out_size, "/data/GoldHEN/kyas_profile_%d.bin", idx);
}

bool save_profile(int idx) {
    if (idx < 0 || idx >= KYAS_MAX_PROFILES) return false;

    ensure_dirs();

    char path[128];
    profile_path(idx, path, sizeof(path));

    CfgHeader hdr = {};
    hdr.magic     = CFG_MAGIC;
    hdr.version   = CFG_VERSION;
    hdr.data_size = sizeof(KyasConfig);

    uint8_t buf[sizeof(CfgHeader) + sizeof(KyasConfig)];
    memcpy(buf, &hdr, sizeof(hdr));
    memcpy(buf + sizeof(hdr), &g_config, sizeof(g_config));

    return write_file(path, buf, sizeof(buf));
}

bool load_profile(int idx) {
    if (idx < 0 || idx >= KYAS_MAX_PROFILES) return false;

    char path[128];
    profile_path(idx, path, sizeof(path));

    if (!file_exists(path)) return false;

    uint8_t buf[sizeof(CfgHeader) + sizeof(KyasConfig)];
    if (!read_file(path, buf, sizeof(buf))) return false;

    CfgHeader hdr;
    memcpy(&hdr, buf, sizeof(hdr));

    if (hdr.magic != CFG_MAGIC || hdr.version != CFG_VERSION ||
        hdr.data_size != sizeof(KyasConfig)) {
        return false;
    }

    memcpy(&g_config, buf + sizeof(hdr), sizeof(g_config));
    g_config.active_profile = idx;

    return true;
}

// ---- Init / Shutdown ----------------------------------------------------

void init() {
    ensure_dirs();
    if (!load()) {
        reset_defaults();
        save(); // write initial defaults
    }
}

void shutdown() {
    save();
}

} // namespace kyas::config
