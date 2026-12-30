// Controller filter, called from the game's own pad reads.
// Assumes the default controls: R2/L2 drive, X jump, O boost, Square powerslide / air roll.
#include "kyas.h"
#include "platform.h"
#include "report.h"
#include <cstdio>
#include <orbis/Pad.h>

namespace kyas::pad {

static constexpr uint32_t DRIVE_MASK = ORBIS_PAD_BUTTON_CROSS | ORBIS_PAD_BUTTON_CIRCLE | ORBIS_PAD_BUTTON_SQUARE |
                                       ORBIS_PAD_BUTTON_L2 | ORBIS_PAD_BUTTON_R2;
static constexpr uint32_t TOGGLE = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3;
static constexpr uint32_t QUICK  = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_UP;
static constexpr uint32_t SEND   = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_DOWN;
static constexpr uint64_t STALE_US = 150000; // the worker stopped: give control back

static std::atomic_flag s_lock = ATOMIC_FLAG_INIT;
static BotInput s_input;
static uint64_t s_input_at;
static std::atomic<uint64_t> s_human_until{0};

static void lock()   { while (s_lock.test_and_set(std::memory_order_acquire)) __builtin_ia32_pause(); }
static void unlock() { s_lock.clear(std::memory_order_release); }

void set_bot_input(const BotInput &in) {
    lock();
    s_input = in;
    s_input_at = plat_now_us();
    unlock();
}
void clear_bot_input() {
    lock();
    s_input = {};
    unlock();
}
static std::atomic<unsigned> s_reads{0}, s_injected{0};
static std::atomic<uint32_t> s_last_buttons{0};
unsigned reads()    { return s_reads.load(); }
unsigned injected() { return s_injected.load(); }
BotInput current() {
    lock();
    const BotInput in = s_input;
    unlock();
    return in;
}
size_t report(char *out, size_t size) {
    const int k = snprintf(out, size, "pad: reads=%u injected=%u buttons=0x%x human=%d\n", reads(), injected(),
                           s_last_buttons.load(), human_active());
    return k < 0 ? 0 : (size_t)k < size ? (size_t)k : size - 1;
}
bool human_active() { return plat_now_us() < s_human_until.load(); }

static uint8_t axis(float v) {
    v = v < -1.0f ? -1.0f : v > 1.0f ? 1.0f : v;
    return (uint8_t)(128 + (int)(v * 127.0f));
}
static float absf(float v) { return v < 0 ? -v : v; }

static void inject(OrbisPadData &d, const BotInput &in, bool grounded) {
    uint32_t b = d.buttons & ~DRIVE_MASK;
    if (in.jump)      b |= ORBIS_PAD_BUTTON_CROSS;
    if (in.boost)     b |= ORBIS_PAD_BUTTON_CIRCLE;
    if (in.handbrake) b |= ORBIS_PAD_BUTTON_SQUARE;

    float x = grounded && in.yaw == 0.0f ? in.steer : in.yaw;
    if (!grounded && absf(in.roll) > 0.15f && absf(in.roll) > absf(in.yaw)) {
        b |= ORBIS_PAD_BUTTON_SQUARE;
        x = in.roll;
    }
    d.leftStick.x = axis(x);
    d.leftStick.y = axis(in.pitch);

    const float t = in.throttle > 1 ? 1 : in.throttle < -1 ? -1 : in.throttle;
    d.analogButtons.r2 = t > 0.01f ? (uint8_t)(t * 255.0f) : 0;
    d.analogButtons.l2 = t < -0.01f ? (uint8_t)(-t * 255.0f) : 0;
    if (d.analogButtons.r2) b |= ORBIS_PAD_BUTTON_R2;
    if (d.analogButtons.l2) b |= ORBIS_PAD_BUTTON_L2;
    d.buttons = b;
}

static bool touched(const OrbisPadData &d) {
    auto off = [](uint8_t v) { return v < 128 - 40 || v > 128 + 40; };
    return off(d.leftStick.x) || off(d.leftStick.y) || d.analogButtons.l2 > 40 || d.analogButtons.r2 > 40 ||
           (d.buttons & (ORBIS_PAD_BUTTON_CROSS | ORBIS_PAD_BUTTON_CIRCLE | ORBIS_PAD_BUTTON_SQUARE));
}

static void filter(OrbisPadData *data, int n) {
    int newest = 0;
    for (int i = 1; i < n; i++)
        if (data[i].timestamp > data[newest].timestamp) newest = i;
    const OrbisPadData raw = data[newest];
    if (!raw.connected) return;

    s_reads++;
    s_last_buttons.store(raw.buttons);
    static uint32_t prev;
    static bool     swallow; // hide a combination from the game until it is released
    const uint64_t now = plat_now_us();
    const uint32_t held = raw.buttons, pressed = held & ~prev;
    prev = held;

    const bool combo = (held & TOGGLE) == TOGGLE, quick = (held & QUICK) == QUICK, send = (held & SEND) == SEND;
    if (combo && (pressed & TOGGLE)) {
        g_menu_open.store(!g_menu_open.load());
        menu::revision++;
    } else if (quick && (pressed & QUICK) && !g_menu_open.load()) {
        g_config.bot_enabled = !g_config.bot_enabled;
        g_quick_toggle.store(true);
    } else if (send && (pressed & SEND) && !g_menu_open.load()) {
        report::request_send();
    } else if (g_menu_open.load()) {
        menu::input(pressed, held, now);
    }
    if (combo || quick || send) swallow = true;
    else if (!(held & (TOGGLE | ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN))) swallow = false;

    if (g_menu_open.load()) {
        for (int i = 0; i < n; i++) {
            data[i].buttons &= ORBIS_PAD_BUTTON_OPTIONS;
            data[i].leftStick = data[i].rightStick = {128, 128};
            data[i].analogButtons = {0, 0};
        }
        return;
    }
    if (swallow)
        for (int i = 0; i < n; i++) data[i].buttons &= ~(TOGGLE | ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN);

    if (!g_config.bot_enabled) return;
    if (g_config.bot_auto_pause && touched(raw))
        s_human_until.store(now + (uint64_t)(g_config.bot_pause_duration * 1e6f));
    if (human_active()) return;

    lock();
    const BotInput in = s_input;
    const uint64_t at = s_input_at;
    unlock();
    if (!in.valid || (now > at && now - at > STALE_US)) return; // `at` can be newer than `now`
    const int me = g_match.local_car_idx;
    const bool grounded = me >= 0 && me < 8 && g_match.cars[me].on_ground;
    s_injected++;
    for (int i = 0; i < n; i++) inject(data[i], in, grounded);
}

} // namespace kyas::pad

extern "C" void kyas_pad_filter(void *data, int count) {
    kyas::pad::filter(static_cast<OrbisPadData *>(data), count);
}
