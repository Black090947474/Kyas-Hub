// ============================================================================
//  Kyas Hub — Data Logger
//  Dumps structured MatchState snapshots to /data/KyasHub/kyas_datalog.txt
//  Format: one [SNAPSHOT] block per tick at ~2 Hz (every 500ms)
//  Human-readable, easy to grep, easy for Electus to parse.
// ============================================================================

#include "kyas.h"
#include "datalog.h"
#include <cstdio>
#include <cmath>
#include <orbis/libkernel.h>

#define KYAS_DATALOG_PATH  KYAS_DATA_DIR "kyas_datalog.txt"
#define KYAS_DATALOG_MAX   (4 * 1024 * 1024)   // 4 MiB cap — auto-rotates
#define KYAS_DATALOG_HZ    2                     // snapshots per second

namespace kyas::datalog {

// ---- State ------------------------------------------------------------------
static FILE*    s_file       = nullptr;
static uint64_t s_last_us    = 0;         // last dump timestamp (microseconds)
static uint32_t s_snap_count = 0;         // running snapshot index
static bool     s_active     = false;

// ---- Helpers ----------------------------------------------------------------

static uint64_t now_us() {
    SceKernelTimespec ts{};
    sceKernelClockGettime(0 /*CLOCK_REALTIME*/, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1'000'000ULL
         + static_cast<uint64_t>(ts.tv_nsec) / 1000ULL;
}

static void open_file() {
    if (s_file) return;

    // Ensure directory exists
    sceKernelMkdir(KYAS_DATA_DIR, 0777);

    s_file = fopen(KYAS_DATALOG_PATH, "a");
    if (s_file) {
        fprintf(s_file, "# ========================================\n");
        fprintf(s_file, "# Kyas Hub Data Log — v" KYAS_VERSION "\n");
        fprintf(s_file, "# Start timestamp_us=%llu\n", (unsigned long long)now_us());
        fprintf(s_file, "# ========================================\n\n");
        fflush(s_file);
    }
}

static void close_file() {
    if (s_file) {
        fclose(s_file);
        s_file = nullptr;
    }
}

static void check_rotate() {
    if (!s_file) return;

    long pos = ftell(s_file);
    if (pos < 0 || pos < KYAS_DATALOG_MAX) return;

    // Close, rename old, reopen fresh
    close_file();

    // Rotate: old → .bak (overwrite previous .bak)
    char bak_path[128];
    snprintf(bak_path, sizeof(bak_path), "%skyas_datalog.bak.txt", KYAS_DATA_DIR);
    remove(bak_path);
    rename(KYAS_DATALOG_PATH, bak_path);

    s_snap_count = 0;
    open_file();
}

static void write_vec3(FILE* f, const char* label, const Vec3& v) {
    fprintf(f, "  %s = %.2f, %.2f, %.2f\n", label, v.x, v.y, v.z);
}

static void write_snapshot(FILE* f) {
    const auto& m = g_match;
    uint64_t ts = now_us();

    fprintf(f, "[SNAPSHOT #%u  t_us=%llu  game_t=%.2f]\n",
            s_snap_count, (unsigned long long)ts, m.game_time);

    // ---- Match info ----
    fprintf(f, "  match_live=%d  overtime=%d\n", m.is_match_live, m.is_overtime);
    fprintf(f, "  score_blue=%d  score_orange=%d\n", m.score_blue, m.score_orange);
    fprintf(f, "  car_count=%d  local_idx=%d  local_team=%d\n",
            m.car_count, m.local_car_idx, m.local_team);

    // ---- Ball ----
    if (m.ball.is_valid) {
        fprintf(f, "  [BALL]\n");
        write_vec3(f, "pos", m.ball.position);
        write_vec3(f, "vel", m.ball.velocity);
        write_vec3(f, "angvel", m.ball.angular_velocity);
        fprintf(f, "  radius=%.2f\n", m.ball.radius);
    } else {
        fprintf(f, "  [BALL] invalid\n");
    }

    // ---- Cars ----
    for (int i = 0; i < m.car_count && i < 8; i++) {
        const auto& c = m.cars[i];
        if (!c.is_valid) continue;

        float spd = sqrtf(c.velocity.x*c.velocity.x +
                          c.velocity.y*c.velocity.y +
                          c.velocity.z*c.velocity.z);

        fprintf(f, "  [CAR %d%s]\n", i, (i == m.local_car_idx) ? " LOCAL" : "");
        fprintf(f, "  team=%d  boost=%.2f  on_ground=%d\n",
                c.team_index, c.boost_amount, c.on_ground);
        fprintf(f, "  has_jump=%d  has_dbl=%d  demolished=%d  supersonic=%d\n",
                c.has_jump, c.has_double_jump, c.is_demolished, c.is_supersonic);
        write_vec3(f, "pos", c.position);
        write_vec3(f, "vel", c.velocity);
        write_vec3(f, "angvel", c.angular_velocity);
        fprintf(f, "  rot=%.2f, %.2f, %.2f\n",
                c.rotation.pitch, c.rotation.yaw, c.rotation.roll);
        fprintf(f, "  speed=%.1f\n", spd);
    }

    // ---- Camera ----
    if (m.camera.is_valid) {
        fprintf(f, "  [CAMERA]\n");
        write_vec3(f, "loc", m.camera.location);
        fprintf(f, "  rot=%.2f, %.2f, %.2f\n",
                m.camera.rotation.pitch, m.camera.rotation.yaw,
                m.camera.rotation.roll);
        fprintf(f, "  fov=%.1f\n", m.camera.fov);
    }

    // ---- Bot config snapshot ----
    fprintf(f, "  [CONFIG]\n");
    fprintf(f, "  bot_enabled=%d  aggression=%.2f  reaction=%.3f\n",
            g_config.bot_enabled, g_config.bot_aggression, g_config.bot_reaction_delay);
    fprintf(f, "  aerial=%d  speedflip=%d  advanced=%d\n",
            g_config.bot_aerial, g_config.bot_speedflip,
            g_config.bot_advanced_mechanics);

    fprintf(f, "\n");
}

// ---- Public API -------------------------------------------------------------

void init() {
    s_last_us = 0;
    s_snap_count = 0;
    s_active = false;
    // Don't open file until logging is enabled
}

void shutdown() {
    close_file();
    s_active = false;
}

void tick() {
    // Only log when enabled in config
    if (!g_config.datalog_enabled) {
        if (s_active) {
            // Was active, now disabled — close file
            close_file();
            s_active = false;
        }
        return;
    }

    // Only log during live matches
    if (!g_match.is_match_live) return;

    // First tick with logging enabled — open file
    if (!s_active) {
        open_file();
        s_active = true;
    }

    if (!s_file) return;

    // Rate limit: ~2 Hz
    uint64_t now = now_us();
    uint64_t interval_us = 1'000'000ULL / KYAS_DATALOG_HZ;
    if (now - s_last_us < interval_us) return;
    s_last_us = now;

    // Check file size rotation
    check_rotate();
    if (!s_file) return;

    // Write snapshot
    write_snapshot(s_file);
    fflush(s_file);
    s_snap_count++;
}

void dump_now() {
    if (!s_file) open_file();
    if (!s_file) return;

    write_snapshot(s_file);
    fflush(s_file);
    s_snap_count++;
}

void clear() {
    close_file();
    remove(KYAS_DATALOG_PATH);
    s_snap_count = 0;
}

int64_t file_size() {
    if (!s_file) return 0;
    long pos = ftell(s_file);
    return (pos >= 0) ? static_cast<int64_t>(pos) : 0;
}

} // namespace kyas::datalog
