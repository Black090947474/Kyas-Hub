#include "report.h"
#include "kyas.h"
#include "platform.h"
#include <cstdio>
#include <orbis/libkernel.h>

namespace kyas::report {

// Not a secret: it only accepts logs and gives nothing back but their number.
static constexpr const char *URL = "https://kyas-logs.vincent-holm.workers.dev/";
static constexpr uint64_t SECOND = 1000000;
static constexpr int      TRACE_LINES = 150, TRACE_WIDTH = 176, AUTO_LIMIT = 10;

static char     s_trace[TRACE_LINES][TRACE_WIDTH];
static int      s_trace_next;
static uint64_t s_start;

static char              s_text[80 * 1024];
static size_t            s_size;
static std::atomic<bool> s_wanted{false}, s_busy{false}, s_done{false};
static OrbisPthread      s_thread;
static bool              s_joinable;
static int               s_result;
static const char       *s_step;
static char              s_reply[64];

#define ADD(...) do { if (n < size) { int k = snprintf(out + n, size - n, __VA_ARGS__); if (k > 0) n += (size_t)k; } } while (0)

static size_t compose(char *out, size_t size) {
    size_t n = 0;
    ADD("Kyas Hub v" KYAS_VERSION "\nup=%lus\n", (unsigned long)((plat_now_us() - s_start) / SECOND));
    n += plat_report(out + n, size - n);
    n += pad::report(out + n, size - n);
    n += ue3::report(out + n, size - n);
    ADD("config: bot=%d pause=%d/%.1f aggression=%.2f delay=%.2f aerial=%d flip=%d hud=%d\n", g_config.bot_enabled,
        g_config.bot_auto_pause, (double)g_config.bot_pause_duration, (double)g_config.bot_aggression,
        (double)g_config.bot_reaction_delay, g_config.bot_aerial, g_config.bot_speedflip, g_config.hud_visible);
    ADD("reaction time=%.0f ms\n", (double)bot::reaction_time() * 1000);
    ADD("---- history, one line per second ----\n");
    for (int i = 0; i < TRACE_LINES; i++) {
        const char *l = s_trace[(s_trace_next + i) % TRACE_LINES];
        if (l[0]) ADD("%s\n", l);
    }
    return n < size ? n : size - 1;
}
#undef ADD

void write_status() {
    if (s_busy.load()) return; // the buffer is being sent
    const size_t n = compose(s_text, sizeof(s_text));
    plat_write_file(KYAS_DATA_DIR "status.txt", s_text, n, 0);
}

static void trace() {
    const MatchState &m = g_match;
    const char *why = bot::idle_reason();
    char *l = s_trace[s_trace_next];
    int n = snprintf(l, TRACE_WIDTH, "%lu %.48s", (unsigned long)((plat_now_us() - s_start) / SECOND), why ? why : bot::action_name());
    if (n > 0 && n < TRACE_WIDTH && m.local_car_idx >= 0) {
        const CarState &c = m.cars[m.local_car_idx];
        const BotInput in = pad::current();
        snprintf(l + n, (size_t)(TRACE_WIDTH - n),
                 " car=%.0f,%.0f,%.0f v=%.0f yaw=%.2f b=%.0f g=%d t=%d ball=%.0f,%.0f,%.0f in=%.1f,%.1f,%.1f%s%s pads=%u/%u",
                 (double)c.position.x, (double)c.position.y, (double)c.position.z, (double)c.velocity.length(),
                 (double)c.rotation.yaw, (double)c.boost_amount * 100, c.on_ground, c.team_index, (double)m.ball.position.x,
                 (double)m.ball.position.y, (double)m.ball.position.z, (double)in.throttle, (double)in.steer,
                 (double)in.pitch, in.jump ? "J" : "", in.boost ? "B" : "", pad::injected(), pad::reads());
    }
    s_trace_next = (s_trace_next + 1) % TRACE_LINES;
}

static void *upload(void *) {
    s_result = plat_post(URL, s_text, s_size, s_reply, sizeof(s_reply), &s_step);
    s_done.store(true);
    return nullptr;
}

static void join() {
    if (s_joinable) scePthreadJoin(s_thread, nullptr);
    s_joinable = false;
}

static void begin() {
    if (s_busy.exchange(true)) return;
    s_size = compose(s_text, sizeof(s_text));
    s_done.store(false);
    OrbisPthreadAttr attr;
    const bool big = scePthreadAttrInit(&attr) == 0 && scePthreadAttrSetstacksize(&attr, 512 * 1024) == 0;
    s_joinable = scePthreadCreate(&s_thread, big ? &attr : nullptr, (void *)upload, nullptr, "kyas_send") == 0;
    if (!s_joinable) {
        s_busy.store(false);
        plat_notify("Kyas Hub: could not start sending");
    }
}

static void finish() {
    join();
    char text[160];
    for (char *c = s_reply; *c; c++)
        if (*c < 0x20) *c = 0;
    if (s_result == 200) snprintf(text, sizeof(text), "Kyas Hub: log %s sent", s_reply);
    else if (s_result > 0) snprintf(text, sizeof(text), "Kyas Hub: log refused (%d %s)", s_result, s_reply);
    else snprintf(text, sizeof(text), "Kyas Hub: sending failed\n%s 0x%08X", s_step, (unsigned)s_result);
    plat_notify(text);
    s_busy.store(false);
}

void request_send() { s_wanted.store(true); }

void init() {
    s_start = plat_now_us();
}

void tick() {
    static uint64_t next_trace, next_status, auto_at;
    static int      autos;
    const uint64_t now = plat_now_us();
    if (now >= next_trace) {
        next_trace = now + SECOND;
        trace();
    }
    if (now >= next_status) {
        next_status = now + 15 * SECOND;
        write_status();
    }
    // Switched on in the menu: the first log 40 s after the bot was started, then every 3 minutes.
    if (!g_config.log_upload || !g_config.bot_enabled) {
        auto_at = now + 40 * SECOND;
    } else if (now >= auto_at && autos < AUTO_LIMIT) {
        autos++;
        auto_at = now + 180 * SECOND;
        s_wanted.store(true);
    }
    if (s_busy.load()) {
        if (s_done.load()) finish();
    } else if (s_wanted.exchange(false)) {
        begin();
    }
}

void shutdown() { join(); }

} // namespace kyas::report
