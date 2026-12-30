#include "datalog.h"
#include "kyas.h"
#include "platform.h"
#include <cstdio>

namespace kyas::datalog {

static constexpr const char *PATH = KYAS_DATA_DIR "kyas_datalog.txt";
static constexpr size_t   LIMIT = 4 * 1024 * 1024; // then the file starts over
static constexpr uint64_t INTERVAL_US = 500000;

static std::atomic<bool> s_dump{false}, s_clear{false};
static size_t   s_written;
static uint32_t s_index;

void request_dump()  { s_dump.store(true); }
void request_clear() { s_clear.store(true); }

static void snapshot(uint64_t now) {
    static char b[8192];
    size_t n = 0;
    const MatchState &m = g_match;
#define ADD(...) do { if (n < sizeof(b)) { int k = snprintf(b + n, sizeof(b) - n, __VA_ARGS__); if (k > 0) n += (size_t)k; } } while (0)
#define V3(v) (double)(v).x, (double)(v).y, (double)(v).z
    ADD("[SNAPSHOT %u t_us=%lu game_t=%.2f]\n", s_index++, (unsigned long)now, (double)m.game_time);
    ADD("match live=%d round=%d overtime=%d score=%d-%d cars=%d local=%d team=%d\n", m.is_match_live, m.round_active,
        m.is_overtime, m.score_blue, m.score_orange, m.car_count, m.local_car_idx, m.local_team);
    if (m.ball.is_valid)
        ADD("ball pos=%.1f,%.1f,%.1f vel=%.1f,%.1f,%.1f ang=%.3f,%.3f,%.3f\n", V3(m.ball.position),
            V3(m.ball.velocity), V3(m.ball.angular_velocity));
    for (int i = 0; i < m.car_count; i++) {
        const CarState &c = m.cars[i];
        ADD("car %d%s team=%d pos=%.1f,%.1f,%.1f vel=%.1f,%.1f,%.1f rot=%.3f,%.3f,%.3f ang=%.3f,%.3f,%.3f "
            "boost=%.2f ground=%d jump=%d djump=%d demo=%d\n", i, c.is_local ? "*" : "", c.team_index, V3(c.position),
            V3(c.velocity), (double)c.rotation.pitch, (double)c.rotation.yaw, (double)c.rotation.roll,
            V3(c.angular_velocity), (double)c.boost_amount, c.on_ground, c.has_jump, c.has_double_jump, c.is_demolished);
    }
    if (m.camera.is_valid)
        ADD("camera pos=%.1f,%.1f,%.1f fov=%.1f\n", V3(m.camera.location), (double)m.camera.fov);
    ADD("bot on=%d action=%s aggression=%.2f delay=%.2f aerial=%d flip=%d adv=%d\n\n", g_config.bot_enabled,
        bot::action_name(), (double)g_config.bot_aggression, (double)g_config.bot_reaction_delay,
        g_config.bot_aerial, g_config.bot_speedflip, g_config.bot_advanced_mechanics);
#undef ADD
#undef V3
    if (n >= sizeof(b)) n = sizeof(b) - 1;
    const bool append = s_written + n < LIMIT;
    if (plat_write_file(PATH, b, n, append)) s_written = append ? s_written + n : n;
}

void tick() {
    static uint64_t next;
    const uint64_t now = plat_now_us();
    if (s_clear.exchange(false)) {
        plat_write_file(PATH, "", 0, 0);
        s_written = 0;
    }
    if (s_dump.exchange(false)) snapshot(now);
    if (!g_config.datalog_enabled || !g_match.is_match_live || now < next) return;
    next = now + INTERVAL_US;
    snapshot(now);
}

} // namespace kyas::datalog
