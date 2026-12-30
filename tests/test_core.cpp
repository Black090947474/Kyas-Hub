// PC test: builds a UE3-style heap with random engine offsets and checks that the reflection
// finds them, that the match state is read correctly, and that the controls point the right way.
#include "aerial.h"
#include "kyas.h"
#include "mechanics.h"
#include "platform.h"
#include "reflect.h"
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace kyas;
namespace kyas {
MatchState g_match{};
KyasConfig g_config{};
std::atomic<bool> g_running{true}, g_menu_open{false}, g_quick_toggle{false};
namespace pad {
static BotInput last;
void set_bot_input(const BotInput &i) { last = i; }
void clear_bot_input() { last = {}; }
bool human_active() { return false; }
}
}

#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

static std::vector<uint8_t> heap, data;
static uint64_t clock_us = 1;
static bool inside(const std::vector<uint8_t> &v, uint64_t a, size_t n) {
    const uint64_t b = (uint64_t)v.data();
    return a >= b && a + n <= b + v.size();
}
extern "C" int mem_read(uint64_t a, void *out, size_t n) {
    if (!inside(heap, a, n) && !inside(data, a, n)) return 0;
    memcpy(out, (void *)a, n);
    return 1;
}
extern "C" void mem_cache_reset() {}
extern "C" int mem_regions(mem_region_t *r, int) { r[0] = {(uint64_t)data.data(), data.size()}; return 1; }
extern "C" uint64_t plat_now_us() { return clock_us; }

struct World {
    std::mt19937 rng;
    uint32_t o_index, o_name, o_class, o_outer, super, children, next, poff, bmask, str;
    bool wide;
    std::vector<uint64_t> names, objects;
    std::map<std::string, int> ids;
    std::map<uint64_t, uint64_t> last_child;
    size_t top = 64;
    uint64_t meta = 0;

    uint64_t alloc(size_t n) {
        top = (top + 15) & ~(size_t)15;
        CHECK(top + n < heap.size());
        const uint64_t p = (uint64_t)heap.data() + top;
        top += n;
        return p;
    }
    template <typename T> void put(uint64_t a, T v) { memcpy((void *)a, &v, sizeof(v)); }
    int name(const std::string &s) {
        auto it = ids.find(s);
        if (it != ids.end()) return it->second;
        const uint64_t e = alloc(str + (s.size() + 1) * 2 + 8);
        for (size_t i = 0; i <= s.size(); i++) {
            if (wide) put<uint16_t>(e + str + i * 2, (uint8_t)s[i]);
            else put<char>(e + str + i, s[i]);
        }
        names.push_back(e);
        return ids[s] = (int)names.size() - 1;
    }
    uint64_t object(const std::string &n, uint64_t cls, uint64_t outer, size_t size = 0x1200) {
        const uint64_t o = alloc(size);
        put<uint32_t>(o + o_index, (uint32_t)objects.size());
        put<int32_t>(o + o_name, name(n));
        put(o + o_class, cls);
        put(o + o_outer, outer);
        objects.push_back(o);
        return o;
    }
    std::map<std::string, uint64_t> cls;
    uint64_t klass(const std::string &n, const std::string &base, uint64_t pkg) {
        const uint64_t c = object(n, meta, pkg, 0x300);
        if (!base.empty()) put(c + super, cls[base]);
        return cls[n] = c;
    }
    void prop(const std::string &owner, const std::string &n, const std::string &kind, uint32_t off, uint32_t mask = 0) {
        const uint64_t c = cls[owner], p = object(n, cls[kind], c, 0x300);
        put(p + poff, off);
        if (mask) put(p + bmask, mask);
        if (last_child[c]) put(last_child[c] + next, p);
        else put(c + children, p);
        last_child[c] = p;
    }
};

static uint64_t pc, car, enemy, ball, event_, lone;

static void build(World &w, unsigned seed) {
    w.rng.seed(seed);
    heap.assign(64 << 20, 0);
    data.assign(1 << 20, 0);
    auto pick = [&](std::vector<uint32_t> v) { return v[w.rng() % v.size()]; };
    w.o_index = pick({0x20, 0x30, 0x38}); w.o_outer = pick({0x40, 0x48}); w.o_name = pick({0x50, 0x54});
    w.o_class = pick({0x58, 0x60});
    w.next = pick({0x70, 0x78}); w.super = pick({0x80, 0x88}); w.children = pick({0x90, 0x98});
    w.poff = pick({0x84, 0x94, 0xA0}); w.bmask = pick({0xC8, 0xD0}); w.str = pick({0x10, 0x18, 0x1C});
    w.wide = w.rng() & 1;

    for (auto n : {"None", "ByteProperty", "IntProperty", "BoolProperty", "FloatProperty"}) w.name(n);
    w.objects.push_back(0);
    const uint64_t core = w.object("Core", 0, 0), eng = w.object("Engine", 0, 0), ta = w.object("TAGame", 0, 0);
    w.meta = w.object("Class", 0, core, 0x300);
    w.put(w.meta + w.o_class, w.meta);
    w.klass("Object", "", core);
    const uint64_t package = w.klass("Package", "Object", core);
    for (uint64_t p : {core, eng, ta}) w.put(p + w.o_class, package);
    for (auto n : {"ByteProperty", "IntProperty", "BoolProperty", "FloatProperty", "ObjectProperty", "StructProperty",
                   "ArrayProperty", "Function"}) w.klass(n, "Object", core);
    w.klass("Actor", "Object", eng);
    w.klass("Pawn", "Actor", eng);
    w.klass("Controller", "Actor", eng);
    w.klass("PlayerController", "Controller", eng);
    w.klass("LocalPlayer", "Object", eng);
    w.klass("TeamInfo", "Actor", eng);
    w.klass("Car_TA", "Pawn", ta);
    w.klass("Ball_TA", "Actor", ta);
    w.klass("Team_TA", "TeamInfo", ta);
    w.klass("PRI_TA", "Actor", ta);
    w.klass("CarComponent_Boost_TA", "Actor", ta);
    w.klass("PlayerController_TA", "PlayerController", ta);
    w.klass("GameEvent_Soccar_TA", "Actor", ta);

    for (int i = 0; i < 6; i++) w.prop("Actor", "bFlag" + std::to_string(i), "BoolProperty", 0x100, 1u << i);
    w.prop("Actor", "Mass", "FloatProperty", 0x104);
    w.prop("Actor", "Location", "StructProperty", 0x110);
    w.prop("Actor", "Rotation", "StructProperty", 0x11C);
    w.prop("Actor", "Velocity", "StructProperty", 0x130);
    w.prop("Actor", "AngularVelocity", "StructProperty", 0x13C);
    for (int i = 0; i < 12; i++) w.prop("Actor", "Extra" + std::to_string(i), "IntProperty", 0x150 + 4 * (uint32_t)i);
    w.prop("Actor", "Tick", "Function", 0);
    w.prop("Pawn", "Controller", "ObjectProperty", 0x200);
    w.prop("Pawn", "PlayerReplicationInfo", "ObjectProperty", 0x208);
    w.prop("Controller", "Pawn", "ObjectProperty", 0x210);
    w.prop("PlayerController", "Player", "ObjectProperty", 0x218);
    w.prop("Car_TA", "bOnGround", "BoolProperty", 0x300, 4);
    w.prop("Car_TA", "bJumped", "BoolProperty", 0x300, 8);
    w.prop("Car_TA", "bDoubleJumped", "BoolProperty", 0x300, 16);
    w.prop("Car_TA", "BoostComponent", "ObjectProperty", 0x308);
    w.prop("CarComponent_Boost_TA", "CurrentBoostAmount", "FloatProperty", 0x300);
    w.prop("CarComponent_Boost_TA", "MaxBoostAmount", "FloatProperty", 0x304);
    w.prop("PRI_TA", "Team", "ObjectProperty", 0x300);
    w.prop("TeamInfo", "TeamIndex", "IntProperty", 0x300);
    w.prop("TeamInfo", "Score", "IntProperty", 0x304);
    w.prop("GameEvent_Soccar_TA", "Cars", "ArrayProperty", 0x300);
    w.prop("GameEvent_Soccar_TA", "GameBalls", "ArrayProperty", 0x310);
    w.prop("GameEvent_Soccar_TA", "Teams", "ArrayProperty", 0x320);
    w.prop("GameEvent_Soccar_TA", "bRoundActive", "BoolProperty", 0x330, 2);
    w.prop("GameEvent_Soccar_TA", "SecondsRemaining", "IntProperty", 0x334);

    auto array = [&](uint64_t at, std::vector<uint64_t> v) {
        const uint64_t d = w.alloc(v.size() * 8);
        memcpy((void *)d, v.data(), v.size() * 8);
        w.put(at, d);
        w.put<int32_t>(at + 8, (int)v.size());
        w.put<int32_t>(at + 12, (int)v.size());
    };
    w.object("Default__Car_TA", w.cls["Car_TA"], ta);
    w.object("Default__GameEvent_Soccar_TA", w.cls["GameEvent_Soccar_TA"], ta);
    uint64_t team[2];
    for (int i = 0; i < 2; i++) {
        team[i] = w.object("Team_TA_" + std::to_string(i), w.cls["Team_TA"], eng);
        w.put<int32_t>(team[i] + 0x300, i);
        w.put<int32_t>(team[i] + 0x304, 3 - i);
    }
    auto make_car = [&](int t, Vec3 pos, int yaw) {
        const uint64_t c = w.object("Car_TA_" + std::to_string(t), w.cls["Car_TA"], eng);
        const uint64_t pri = w.object("PRI", w.cls["PRI_TA"], eng), b = w.object("Boost", w.cls["CarComponent_Boost_TA"], c);
        w.put(c + 0x110, pos);
        w.put<int32_t>(c + 0x120, yaw);
        w.put<uint32_t>(c + 0x300, 4);
        w.put(c + 0x208, pri);
        w.put(c + 0x308, b);
        w.put(pri + 0x300, team[t]);
        w.put(b + 0x300, 0.5f);
        w.put(b + 0x304, 1.0f);
        return c;
    };
    enemy = make_car(1, {0, 3000, 17}, -16384);
    car = make_car(0, {0, -3000, 17}, 16384); // facing +Y
    ball = w.object("Ball", w.cls["Ball_TA"], eng);
    w.put(ball + 0x110, Vec3{1500, 0, 93});
    event_ = w.object("Event", w.cls["GameEvent_Soccar_TA"], eng);
    array(event_ + 0x300, {enemy, car});
    array(event_ + 0x310, {ball});
    array(event_ + 0x320, {team[0], team[1]});
    w.put<uint32_t>(event_ + 0x330, 2);
    w.put<int32_t>(event_ + 0x334, 187);
    lone = w.object("MenuEvent", w.cls["GameEvent_Soccar_TA"], eng); // leftover with a foreign car
    array(lone + 0x300, {enemy});
    pc = w.object("PC", w.cls["PlayerController_TA"], eng);
    w.put(pc + 0x210, car);
    w.put(pc + 0x218, w.object("LP", w.cls["LocalPlayer"], eng));

    for (int i = 0; i < 6000; i++) w.object("Filler" + std::to_string(i), w.cls["Object"], core, 0x100);
    const size_t at = 0x100 + (w.rng() % 1000) * 8;
    for (int i = 0; i < 2000; i++) w.put<uint64_t>((uint64_t)data.data() + 0x8000 + (uint64_t)i * 8, w.rng()); // noise
    array((uint64_t)data.data() + at, w.names);
    array((uint64_t)data.data() + at + 0x40, w.objects);
}

static void step(int n) { for (int i = 0; i < n; i++) { clock_us += 1100000; ue3::tick(); } }

int main() {
    for (unsigned seed = 1; seed <= 200; seed++) {
        World w;
        build(w, seed);
        ue3::init();
        clock_us += 10000000;
        ue3::tick();
        const auto &l = reflect::layout();
        static char text[32768];
        CHECK(ue3::report(text, sizeof(text)) > 100);
        if (!ue3::ready()) { printf("seed %u stuck at %s\n", seed, ue3::status()); return 1; }
        CHECK(l.obj_index == w.o_index && l.obj_name == w.o_name && l.obj_class == w.o_class && l.obj_outer == w.o_outer);
        CHECK(l.super == w.super && l.children == w.children && l.next == w.next);
        CHECK(l.prop_off == w.poff && l.bool_mask == w.bmask && l.name_wide == w.wide && l.name_str == w.str);
        step(2);
        CHECK(g_match.is_match_live && g_match.car_count == 2 && g_match.local_car_idx == 1 && g_match.local_team == 0);
        const CarState &c = g_match.cars[1];
        CHECK(fabsf(c.rotation.yaw - 1.5708f) < 0.001f && fabsf(c.boost_amount - 0.5f) < 0.001f);
        CHECK(c.on_ground && c.has_jump && c.has_double_jump && c.position.y == -3000);
        CHECK(g_match.score_blue == 3 && g_match.score_orange == 2 && g_match.game_time == 187 && g_match.round_active);
        CHECK(g_match.cars[0].team_index == 1 && g_match.ball.position.x == 1500);
        if (seed > 1) continue;

        // Facing +Y with the ball at +X: UE3 is left-handed, so that is a left turn (yaw decreases).
        g_config.bot_enabled = true;
        g_config.bot_aggression = 1.0f;
        bot::init();
        bot::tick(0.008f);
        printf("action=%s steer=%.2f throttle=%.2f\n", bot::action_name(), (double)pad::last.steer, (double)pad::last.throttle);
        CHECK(pad::last.valid && pad::last.throttle > 0);

        // The match object disappears: nothing may be read from it any more.
        const int idx = *(int *)(event_ + w.o_index);
        {
            uint64_t objs = *(uint64_t *)(l.objects);
            *(uint64_t *)(objs + (uint64_t)idx * 8) = 0;
        }
        step(2);
        // Own car and ball are enough to keep driving.
        CHECK(g_match.is_match_live && g_match.cars[g_match.local_car_idx].actor_ptr == car);
        bot::tick(0.008f);
        CHECK(pad::last.valid);

        // The car despawns: stop. It spawns again: drive on without any other help.
        w.put<uint64_t>(pc + 0x210, 0);
        step(2);
        bot::tick(0.008f);
        CHECK(!g_match.is_match_live && !pad::last.valid);
        w.put(pc + 0x210, car);
        step(2);
        bot::tick(0.008f);
        CHECK(g_match.is_match_live && pad::last.valid);
    }

    // No engine at all, and one with an unknown property: details are reported, nothing is used.
    for (int broken = 0; broken < 2; broken++) {
        World w;
        build(w, 7);
        if (broken) w.put<uint32_t>(w.cls["Pawn"] + w.super, 0);
        else data.assign(1 << 20, 0);
        ue3::init();
        clock_us += 10000000;
        ue3::tick();
        CHECK(!ue3::ready());
        static char text[32768];
        ue3::report(text, sizeof(text));
        CHECK(strstr(text, "search details") && strstr(text, broken ? "stuck at SuperField" : "stuck at GNames"));
        CHECK(bot::idle_reason() && strstr(bot::idle_reason(), "stuck"));
    }

    // Aerial: target above and ahead, level car: nose has to go up.
    CarState c{};
    c.is_valid = true;
    c.position = {0, 0, 300};
    aerial::init();
    aerial::begin({1000, 0, 1300}, 1.5f);
    BotInput in{};
    for (int i = 0; i < 60; i++) in = aerial::tick(c, 1.0f / 120.0f);
    CHECK(in.pitch > 0.5f && fabsf(in.yaw) < 0.2f);

    // Front dodge: two separate jump presses, forward stick on the second.
    c.position.z = 17;
    c.on_ground = true;
    mechanics::init();
    mechanics::begin_front_dodge();
    int presses = 0;
    bool was = false, forward = false;
    for (int i = 0; i < 100 && mechanics::speed_flip_active(); i++) {
        in = mechanics::tick_speed_flip(c, 1.0f / 120.0f);
        if (in.jump && !was && ++presses == 2) forward = in.pitch < -0.9f;
        was = in.jump;
    }
    CHECK(presses == 2 && forward && !mechanics::speed_flip_active());
    puts("all tests passed (200 random engine layouts)");
}
