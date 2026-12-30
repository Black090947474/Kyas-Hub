// Menu and HUD, drawn with the opaque software renderer.
// L3+R3 opens, D-pad moves and changes, L1/R1 switch tabs, X selects, O closes.
#include "kyas.h"
#include "datalog.h"
#include "platform.h"
#include "report.h"
#include <cstdio>
#include <orbis/Pad.h>

namespace kyas::menu {

std::atomic<int> revision{0};

enum class Type { Toggle, Float, Int, Action, Info };
struct Row {
    const char *name;
    Type        type;
    void       *value;
    float       lo, hi, step;
    void      (*action)();
    const char *unit;
};

static void do_save()    { config::save_profile(g_config.active_profile); config::save(); }
static void do_load()    { config::load_profile(g_config.active_profile); }
static void do_reset()   { config::reset_defaults(); }
static void do_dump()    { datalog::request_dump(); }
static void do_send()    { report::request_send(); }
static void do_clear()   { datalog::request_clear(); }

#define TOGGLE(n, f)              {n, Type::Toggle, &g_config.f, 0, 1, 1, nullptr, ""}
#define FLOAT(n, f, lo, hi, s, u) {n, Type::Float, &g_config.f, lo, hi, s, nullptr, u}
#define INT(n, f, lo, hi)         {n, Type::Int, &g_config.f, lo, hi, 1, nullptr, ""}
#define ACTION(n, fn)             {n, Type::Action, nullptr, 0, 0, 0, fn, ""}

static const Row BOT[] = {
    TOGGLE("Bot", bot_enabled),
    FLOAT("Aggression", bot_aggression, 0.0f, 1.0f, 0.05f, ""),
    FLOAT("Reaction delay", bot_reaction_delay, 0.0f, 0.5f, 0.01f, " s"),
    TOGGLE("Aerials", bot_aerial),
    TOGGLE("Speed flips", bot_speedflip),
    TOGGLE("Pause on my input", bot_auto_pause),
    FLOAT("Pause length", bot_pause_duration, 0.1f, 5.0f, 0.1f, " s"),
};
static const Row SETTINGS[] = {
    TOGGLE("Status HUD", hud_visible),
    INT("Color", menu_accent, 0, 3),
    INT("Profile", active_profile, 0, KYAS_MAX_PROFILES - 1),
    ACTION("Save profile", do_save),
    ACTION("Load profile", do_load),
    ACTION("Reset to defaults", do_reset),
};
static const Row LOG[] = {
    ACTION("Send log now", do_send),
    TOGGLE("Send logs by itself", log_upload),
    TOGGLE("Log matches", datalog_enabled),
    ACTION("Write one snapshot", do_dump),
    ACTION("Clear log", do_clear),
};
struct Tab { const char *name; const Row *rows; int count; };
static const Tab TABS[] = {
    {"Bot", BOT, sizeof(BOT) / sizeof(Row)},
    {"Settings", SETTINGS, sizeof(SETTINGS) / sizeof(Row)},
    {"Log", LOG, sizeof(LOG) / sizeof(Row)},
    {"Info", nullptr, 0},
};
static constexpr int TAB_COUNT = 4;

static int s_tab, s_row; // written by the pad thread only

static void format(const Row &r, char *out, size_t size) {
    switch (r.type) {
    case Type::Toggle: snprintf(out, size, "%s", *(bool *)r.value ? "ON" : "OFF"); break;
    case Type::Float:  snprintf(out, size, "%.2f%s", (double)*(float *)r.value, r.unit); break;
    case Type::Int:    snprintf(out, size, "%d", *(int *)r.value + 1); break;
    default:           snprintf(out, size, "X"); break;
    }
}

static void change(const Row &r, int dir) {
    if (r.type == Type::Toggle) {
        *(bool *)r.value = !*(bool *)r.value;
    } else if (r.type == Type::Float) {
        float v = *(float *)r.value + r.step * (float)dir;
        *(float *)r.value = v < r.lo ? r.lo : v > r.hi ? r.hi : v;
    } else if (r.type == Type::Int) {
        const int span = (int)r.hi + 1;
        *(int *)r.value = (*(int *)r.value + dir + span) % span;
    }
}

void input(uint32_t pressed, uint32_t held, uint64_t now) {
    static uint64_t repeat_at;
    const uint32_t dpad = ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT;
    if (pressed & dpad) repeat_at = now + 400000;
    else if ((held & dpad) && now >= repeat_at) {
        pressed |= held & dpad;
        repeat_at = now + 90000;
    }
    if (!pressed) return;

    const Tab &t = TABS[s_tab];
    if (pressed & ORBIS_PAD_BUTTON_CIRCLE) {
        g_menu_open.store(false);
    } else if (pressed & (ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1)) {
        s_tab = (s_tab + (pressed & ORBIS_PAD_BUTTON_R1 ? 1 : TAB_COUNT - 1)) % TAB_COUNT;
        s_row = 0;
    } else if (t.count) {
        const Row &r = t.rows[s_row];
        if (pressed & ORBIS_PAD_BUTTON_UP)         s_row = (s_row + t.count - 1) % t.count;
        else if (pressed & ORBIS_PAD_BUTTON_DOWN)  s_row = (s_row + 1) % t.count;
        else if (pressed & ORBIS_PAD_BUTTON_LEFT)  change(r, -1);
        else if (pressed & ORBIS_PAD_BUTTON_RIGHT) change(r, 1);
        else if (pressed & ORBIS_PAD_BUTTON_CROSS) {
            if (r.action) r.action();
            else change(r, 1);
        }
    }
    revision++;
}

void row_text(char *out, size_t size) {
    const Tab &t = TABS[s_tab];
    if (!g_menu_open.load()) {
        snprintf(out, size, "Kyas Hub: menu closed");
    } else if (!t.count) {
        snprintf(out, size, "Kyas Hub [%s]\nEngine: %s\nOverlay: %s", t.name, ue3::status(), plat_overlay_status());
    } else {
        char v[24];
        format(t.rows[s_row], v, sizeof(v));
        snprintf(out, size, "Kyas Hub [%s]\n%s: %s", t.name, t.rows[s_row].name, v);
    }
}

// ---- Drawing ---------------------------------------------------------------

static constexpr uint32_t BG = 0xFF14131A, ROW = 0xFF25232E, HEAD = 0xFF0C0B10, TEXT = 0xFFF2F0F7, DIM = 0xFF8F8A99;
static constexpr uint32_t GREEN = 0xFF4CE070, RED = 0xFFF05050;
static constexpr uint32_t ACCENTS[4] = {0xFF6B8FFF, 0xFFE0529C, 0xFF35C98A, 0xFFF0A030};

static void right_text(const canvas_t *c, int right, int y, const char *s, uint32_t col) {
    draw_text(c, right - (int)strlen(s) * char_w(c), y, s, col);
}

static void info(const canvas_t *c, int x, int y, int line) {
    char b[96];
    const MatchState &m = g_match;
    auto put = [&](uint32_t col) { draw_text(c, x, y, b, col); y += line; };
    snprintf(b, sizeof(b), "Engine:  %s", ue3::status());                put(ue3::ready() ? GREEN : RED);
    snprintf(b, sizeof(b), "Match:   %s", m.is_match_live ? "live" : "none"); put(m.is_match_live ? GREEN : DIM);
    snprintf(b, sizeof(b), "Cars:    %d  own: %d  team: %d", m.car_count, m.local_car_idx, m.local_team); put(TEXT);
    snprintf(b, sizeof(b), "Ball:    %.0f %.0f %.0f", (double)m.ball.position.x, (double)m.ball.position.y, (double)m.ball.position.z); put(TEXT);
    if (m.local_car_idx >= 0) {
        const CarState &s = m.cars[m.local_car_idx];
        snprintf(b, sizeof(b), "Car:     %.0f %.0f %.0f", (double)s.position.x, (double)s.position.y, (double)s.position.z); put(TEXT);
        snprintf(b, sizeof(b), "Speed:   %.0f  boost: %.0f%%  %s", (double)s.velocity.length(), (double)s.boost_amount * 100, s.on_ground ? "ground" : "air"); put(TEXT);
    }
    const char *why = bot::idle_reason();
    snprintf(b, sizeof(b), "Bot:     %.36s", why ? why : bot::action_name()); put(why ? RED : GREEN);
}

static void draw_menu(const canvas_t *c) {
    const int s = c->scale, w = 300 * s, h = 190 * s, x = (c->width - w) / 2, y = (c->height - h) / 2;
    const uint32_t accent = ACCENTS[g_config.menu_accent & 3];
    const int tab = s_tab, row = s_row;
    const Tab &t = TABS[tab];

    draw_fill(c, x, y, w, 18 * s, HEAD);
    draw_text(c, x + 6 * s, y + 6 * s, "KYAS HUB", accent);
    right_text(c, x + w - 6 * s, y + 6 * s, "v" KYAS_VERSION, DIM);
    const int tw = w / TAB_COUNT;
    for (int i = 0; i < TAB_COUNT; i++) {
        draw_fill(c, x + i * tw, y + 18 * s, tw, 15 * s, i == tab ? accent : ROW);
        draw_text(c, x + i * tw + 6 * s, y + 22 * s, TABS[i].name, i == tab ? HEAD : TEXT);
    }
    draw_fill(c, x, y + 33 * s, w, h - 33 * s, BG);

    int ry = y + 38 * s;
    if (!t.count) info(c, x + 8 * s, ry, 13 * s);
    for (int i = 0; i < t.count; i++, ry += 15 * s) {
        const Row &r = t.rows[i];
        char v[24];
        format(r, v, sizeof(v));
        draw_fill(c, x + 4 * s, ry, w - 8 * s, 13 * s, ROW);
        if (r.type == Type::Float) {
            const float f = (*(float *)r.value - r.lo) / (r.hi - r.lo);
            draw_fill(c, x + 4 * s, ry + 11 * s, (int)((float)(w - 8 * s) * f), 2 * s, accent);
        }
        draw_text(c, x + 9 * s, ry + 3 * s, r.name, TEXT);
        const uint32_t col = r.type == Type::Toggle ? (*(bool *)r.value ? GREEN : DIM) : r.type == Type::Action ? DIM : TEXT;
        right_text(c, x + w - 9 * s, ry + 3 * s, v, col);
        if (i == row) draw_frame(c, x + 4 * s, ry, w - 8 * s, 13 * s, accent);
    }
    draw_text(c, x + 6 * s, y + h - 11 * s, "D-pad: change  X: select  L1/R1: tab  O: close", DIM);
}

static void draw_hud(const canvas_t *c) {
    const int s = c->scale;
    char b[64];
    snprintf(b, sizeof(b), "Kyas Hub  bot %s  %s", g_config.bot_enabled ? "ON" : "OFF",
             bot::idle_reason() ? bot::idle_reason() : bot::action_name());
    draw_fill(c, 8 * s, 8 * s, (int)strlen(b) * char_w(c) + 8 * s, 13 * s, HEAD);
    draw_text(c, 12 * s, 11 * s, b, g_config.bot_enabled ? GREEN : TEXT);
}

} // namespace kyas::menu

extern "C" int kyas_draw_wanted(void) { return kyas::g_menu_open.load() || kyas::g_config.hud_visible; }
extern "C" void kyas_draw(const canvas_t *c) {
    if (kyas::g_menu_open.load()) kyas::menu::draw_menu(c);
    else if (kyas::g_config.hud_visible) kyas::menu::draw_hud(c);
}
