// ============================================================================
//  Kyas Hub — Config Serialization + Profile System
//  Saves/loads to /data/GoldHEN/kyas_cfg.bin and kyas_profile_N.bin
//
//  Binary format: magic(4) + version(4) + sizeof(KyasConfig) raw bytes.
//  Versioned so future builds can migrate old configs.
// ============================================================================

#include "kyas.h"
#include "platform.h"
#include <cstdio>
#include <cstring>

namespace kyas::config {

// ---- On-disk format -----------------------------------------------------

static constexpr uint32_t CFG_MAGIC   = 0x4B594153; // "KYAS"
static constexpr uint32_t CFG_VERSION = 3;

struct CfgHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t data_size;
    uint32_t reserved;
};

static bool store(const char *path) {
    struct { CfgHeader hdr; KyasConfig cfg; } f = {{CFG_MAGIC, CFG_VERSION, sizeof(KyasConfig), 0}, g_config};
    return plat_write_file(path, &f, sizeof(f), 0) != 0;
}

static float clampf(float v, float lo, float hi, float def) {
    return !std::isfinite(v) ? def : v < lo ? lo : v > hi ? hi : v;
}

static bool fetch(const char *path) {
    struct { CfgHeader hdr; KyasConfig cfg; } f;
    if (plat_read_file(path, &f, sizeof(f)) != (long)sizeof(f) || f.hdr.magic != CFG_MAGIC ||
        f.hdr.version != CFG_VERSION || f.hdr.data_size != sizeof(KyasConfig))
        return false;
    f.cfg.bot_aggression     = clampf(f.cfg.bot_aggression, 0, 1, 0.5f);
    f.cfg.bot_reaction_delay = clampf(f.cfg.bot_reaction_delay, 0, 0.5f, 0);
    f.cfg.bot_pause_duration = clampf(f.cfg.bot_pause_duration, 0.1f, 5, 0.5f);
    if (f.cfg.active_profile < 0 || f.cfg.active_profile >= KYAS_MAX_PROFILES) f.cfg.active_profile = 0;
    if (f.cfg.menu_accent < 0 || f.cfg.menu_accent > 3) f.cfg.menu_accent = 0;
    g_config = f.cfg;
    return true;
}

void reset_defaults() {
    g_config = {};
    g_config.bot_auto_pause     = true;
    g_config.bot_pause_duration = 0.5f;
    g_config.bot_aggression     = 0.5f;
    g_config.bot_aerial         = true;
    g_config.bot_speedflip      = true;
}

bool save() { return store(KYAS_CFG_PATH); }
bool load() { return fetch(KYAS_CFG_PATH); }

static bool profile_path(int idx, char *out, size_t size) {
    snprintf(out, size, KYAS_PROFILE_FMT, idx);
    return idx >= 0 && idx < KYAS_MAX_PROFILES;
}

bool save_profile(int idx) {
    char path[128];
    return profile_path(idx, path, sizeof(path)) && store(path);
}

bool load_profile(int idx) {
    char path[128];
    if (!profile_path(idx, path, sizeof(path)) || !fetch(path)) return false;
    g_config.active_profile = idx;
    return true;
}

void init() {
    if (!load()) {
        reset_defaults();
        save();
    }
    g_config.bot_enabled = false; // never start driving by itself
}

} // namespace kyas::config
