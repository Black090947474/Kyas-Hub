// Rocket League game state on top of the reflection layer. Worker thread only.
#include "kyas.h"
#include "platform.h"
#include "reflect.h"
#include <cstdio>
#include <initializer_list>

namespace kyas::ue3 {

using namespace reflect;

static constexpr float    ROT_TO_RAD = 3.14159265f / 32768.0f;  // UE3 rotators: 65536 units per turn
static constexpr uint64_t RETRY_US = 5000000, RESCAN_US = 1000000;

static bool     s_ready;
static uint64_t s_retry_at, s_rescan_at;
static uint64_t s_ge_class, s_car_class, s_ball_class, s_pc_class, s_boost_class, s_rebind_at;
static uint64_t s_event, s_ball, s_player, s_event_list[16];
static int      s_events;
static uint32_t s_boost_at;
static int      s_tries;
static char     s_probe[16384];   // raw findings of the last failed search
static size_t   s_probe_len;

static struct {
    Prop loc, rot, vel, ang;
    Prop pri, controller, ground, ground_repl, jumped, double_jumped, demolished, boost_comp;
    Prop boost, boost_max, team, team_index, team_score;
    Prop cars, balls, teams, ended, round_active, overtime, seconds;
    Prop pawn, pc_car, player, camera, camera_cache;
} P;

static Prop first(uint64_t cls, const char *a, const char *b) {
    const Prop p = find_prop(cls, a);
    return p ? p : find_prop(cls, b);
}

static bool bind() {
    s_ge_class   = find_class("GameEvent_Soccar_TA");
    s_car_class  = find_class("Car_TA");
    s_ball_class = find_class("Ball_TA");
    s_pc_class   = find_class("PlayerController_TA");
    const uint64_t boost = s_boost_class = find_class("CarComponent_Boost_TA"), pri = find_class("PRI_TA");
    uint64_t team = find_class("Team_TA");
    if (!team) team = find_class("TeamInfo");
    const uint64_t cam = find_class("Camera");

    P = {};
    P.loc = find_prop(s_car_class, "Location");
    P.rot = find_prop(s_car_class, "Rotation");
    P.vel = find_prop(s_car_class, "Velocity");
    P.ang = find_prop(s_car_class, "AngularVelocity");
    P.pri = find_prop(s_car_class, "PlayerReplicationInfo");
    P.controller    = find_prop(s_car_class, "Controller");
    P.ground        = find_prop(s_car_class, "bOnGround");
    P.ground_repl   = find_prop(s_car_class, "bReplicatedOnGround");
    P.jumped        = find_prop(s_car_class, "bJumped");
    P.double_jumped = find_prop(s_car_class, "bDoubleJumped");
    P.demolished    = find_prop(s_car_class, "bDemolished");
    P.boost_comp    = find_prop(s_car_class, "BoostComponent");
    P.boost         = first(boost, "CurrentBoostAmount", "BoostAmount");
    P.boost_max     = find_prop(boost, "MaxBoostAmount");
    P.team          = find_prop(pri, "Team");
    P.team_index    = find_prop(team, "TeamIndex");
    P.team_score    = find_prop(team, "Score");
    P.cars          = find_prop(s_ge_class, "Cars");
    P.balls         = first(s_ge_class, "GameBalls", "Balls");
    P.teams         = find_prop(s_ge_class, "Teams");
    P.ended         = find_prop(s_ge_class, "bMatchEnded");
    P.round_active  = find_prop(s_ge_class, "bRoundActive");
    P.overtime      = first(s_ge_class, "bOverTime", "bOvertime");
    P.seconds       = first(s_ge_class, "GameTimeRemaining", "SecondsRemaining");
    P.pawn          = find_prop(s_pc_class, "Pawn");
    P.pc_car        = find_prop(s_pc_class, "Car");
    P.player        = find_prop(s_pc_class, "Player");
    P.camera        = find_prop(s_pc_class, "PlayerCamera");
    P.camera_cache  = find_prop(cam, "CameraCache");
    return s_ge_class && s_car_class && s_ball_class && P.loc && P.rot && P.vel;
}

static uint64_t own_car();

bool        ready()  { return s_ready; }
const char *status() {
    if (s_ready) return "ready";
    static char b[64];
    snprintf(b, sizeof(b), s_tries ? "engine search stuck: %s" : "engine search running", step());
    return b;
}

size_t report(char *out, size_t size) {
    const Layout &l = layout();
    size_t n = 0;
#define ADD(...) do { if (n < size) { int k = snprintf(out + n, size - n, __VA_ARGS__); if (k > 0) n += (size_t)k; } } while (0)
    ADD("ue3: ready=%d step=%s tries=%d objects=%d\n", s_ready, step(), s_tries, l.objects ? object_count() : 0);
    ADD("names=0x%lx str=0x%x wide=%d objects=0x%lx index=0x%x name=0x%x class=0x%x outer=0x%x\n",
        (unsigned long)l.names, l.name_str, l.name_wide, (unsigned long)l.objects, l.obj_index,
        l.obj_name, l.obj_class, l.obj_outer);
    ADD("super=0x%x children=0x%x next=0x%x prop_offset=0x%x bool_mask=0x%x\n",
        l.super, l.children, l.next, l.prop_off, l.bool_mask);
    ADD("classes: event=%d car=%d ball=%d controller=%d\n", s_ge_class != 0, s_car_class != 0,
        s_ball_class != 0, s_pc_class != 0);
#define SHOW(f) ADD("prop " #f ": off=0x%x mask=0x%x kind=%d\n", P.f.off, P.f.mask, (int)P.f.kind)
    SHOW(loc); SHOW(rot); SHOW(vel); SHOW(ang); SHOW(pri); SHOW(controller); SHOW(ground);
    SHOW(ground_repl); SHOW(jumped); SHOW(double_jumped); SHOW(demolished); SHOW(boost_comp);
    SHOW(boost); SHOW(boost_max); SHOW(team); SHOW(team_index); SHOW(team_score); SHOW(cars);
    SHOW(balls); SHOW(teams); SHOW(ended); SHOW(round_active); SHOW(overtime); SHOW(seconds);
    SHOW(pawn); SHOW(pc_car); SHOW(player); SHOW(camera); SHOW(camera_cache);
#undef SHOW
    ADD("live: events=%d event=%d own_car=%d ball=%d player=%d cars=%d local=%d team=%d\n", s_events, s_event != 0, own_car() != 0, s_ball != 0,
        s_player != 0, g_match.car_count, g_match.local_car_idx, g_match.local_team);
    ADD("boost at=0x%x value=%.3f\n", s_boost_at, g_match.local_car_idx >= 0 ? (double)g_match.cars[g_match.local_car_idx].boost_amount : -1.0);
    ADD("bot: %s\n", bot::idle_reason() ? bot::idle_reason() : "driving");
    if (s_probe_len) ADD("---- search details ----\n%s", s_probe);
#undef ADD
    return n < size ? n : size - 1;
}

// ---- Instances -----------------------------------------------------------

static bool is_default_object(uint64_t o) {
    char b[80];
    return !name_of(o, b, sizeof(b)) || !strncmp(b, "Default__", 9);
}

static bool event_usable(uint64_t e) {
    uint64_t t[1];
    return alive(e) && (!P.cars || read_array(e, P.cars, t, 1) > 0);
}

// The car the player on this console controls right now, 0 before it has spawned.
static uint64_t own_car() {
    uint64_t c;
    for (const Prop p : {P.pawn, P.pc_car})
        if (s_player && read_ptr(s_player, p, c) && alive(c) && is_a(class_of(c), s_car_class)) return c;
    return 0;
}

static void find_instances() {
    s_event = s_ball = s_player = 0;
    s_events = 0;
    const int n = object_count();
    uint64_t seen_cls = 0, any_player = 0;
    int      seen_kind = 0;
    for (int i = 0; i < n; i++) {
        const uint64_t o = object_at(i);
        if (!o) continue;
        const uint64_t c = class_of(o);
        if (!c || c == layout().metaclass) continue;
        if (c != seen_cls) {
            seen_cls = c;
            seen_kind = is_a(c, s_ge_class) ? 1 : is_a(c, s_ball_class) ? 2 : s_pc_class && is_a(c, s_pc_class) ? 3 : 0;
        }
        if (!seen_kind || is_default_object(o)) continue;
        if (seen_kind == 1) {
            if (s_events < 16) s_event_list[s_events++] = o;
        }
        else if (seen_kind == 2) s_ball = o;
        else if (seen_kind == 3) {
            // Only the controller of a player on this console has a Player object.
            uint64_t pl;
            if (!s_player && read_ptr(o, P.player, pl) && alive(pl)) s_player = o;
            if (!any_player && read_ptr(o, P.pawn, pl) && alive(pl)) any_player = o;
        }
    }
    if (!s_player) s_player = any_player; // no Player link readable: the one that controls something
    // Several events can exist (menu, last match): take the one our car is in.
    const uint64_t mine = own_car();
    for (int i = 0; i < s_events; i++) {
        uint64_t cars[8];
        const int k = read_array(s_event_list[i], P.cars, cars, 8);
        if (k > 0) s_event = s_event_list[i];
        for (int j = 0; j < k; j++)
            if (mine && cars[j] == mine) return;
    }
}

// ---- State ---------------------------------------------------------------

static bool read_vec(uint64_t obj, Prop p, Vec3 &v, float limit) {
    Vec3 t;
    if (!p || !mem_read(obj + p.off, &t, sizeof(t)) || !t.is_valid() || fabsf(t.x) > limit ||
        fabsf(t.y) > limit || fabsf(t.z) > limit)
        return false;
    v = t;
    return true;
}

static bool read_rot(uint64_t addr, Rotator &r) {
    int32_t v[3];
    if (!mem_read(addr, v, sizeof(v))) return false;
    r = {(int16_t)v[0] * ROT_TO_RAD, (int16_t)v[1] * ROT_TO_RAD, (int16_t)v[2] * ROT_TO_RAD};
    return true;
}

// The property is not always there; then the pointer is searched in the car once.
static bool boost_component(uint64_t a, uint64_t &out) {
    static uint32_t off;
    auto fits = [](uint64_t o) { return alive(o) && is_a(class_of(o), s_boost_class); };
    if (read_ptr(a, P.boost_comp, out) && fits(out)) return true;
    if (off && mem_read(a + off, &out, 8) && fits(out)) return true;
    static uint64_t next;
    if (!s_boost_class || plat_now_us() < next) return false;
    next = plat_now_us() + 500000;
    for (uint32_t o = 0x100; o < 0x1800; o += 8)
        if (mem_read(a + o, &out, 8) && !(out & 7) && fits(out)) {
            off = o;
            return true;
        }
    return false;
}

// On the console build the amount has no property of its own. It follows four floats that are:
// consumption per second 1/3, maximum 1, amount at the start 1/3, modifier 1.
static float read_boost(uint64_t o) {
    float cur, max;
    if (read_float(o, P.boost, cur) && cur >= 0.0f) {
        if (read_float(o, P.boost_max, max) && max > 0.0f) cur /= max;
        else if (cur > 1.0f) cur /= 100.0f;
        return cur > 1.0f ? 1.0f : cur;
    }
    float f[5];
    auto near = [](float v, float w) { return v > w - 0.01f && v < w + 0.01f; };
    auto fits = [&](uint32_t at) {
        return at && mem_read(o + at, f, sizeof(f)) && near(f[0], 0.3333f) && near(f[1], 1.0f) && near(f[2], 0.3333f) &&
               f[4] >= 0.0f && f[4] <= 1.001f;
    };
    if (!fits(s_boost_at)) {
        s_boost_at = 0;
        for (uint32_t at = 0x200; at < 0x500 && !s_boost_at; at += 4)
            if (fits(at)) s_boost_at = at;
        if (!s_boost_at) return 0.0f;
        fits(s_boost_at);
    }
    return f[4] > 1.0f ? 1.0f : f[4];
}

static CarState read_car(uint64_t a) {
    CarState c{};
    c.actor_ptr = a;
    c.team_index = -1;
    c.is_valid = alive(a) && read_vec(a, P.loc, c.position, 12000.0f) && read_vec(a, P.vel, c.velocity, 20000.0f) &&
                 read_rot(a + P.rot.off, c.rotation);
    if (!c.is_valid) return c;
    read_vec(a, P.ang, c.angular_velocity, 100.0f);

    bool b;
    if (read_bool(a, P.ground, b) || read_bool(a, P.ground_repl, b)) c.on_ground = b;
    else c.on_ground = c.position.z < 25.0f;
    c.has_jump = read_bool(a, P.jumped, b) ? !b : c.on_ground;
    c.has_double_jump = read_bool(a, P.double_jumped, b) ? !b : true;
    c.is_demolished = read_bool(a, P.demolished, b) && b;
    c.is_supersonic = c.velocity.length() >= 2200.0f;

    uint64_t o, t;
    if (boost_component(a, o)) c.boost_amount = read_boost(o);
    int idx;
    if (read_ptr(a, P.pri, o) && read_ptr(o, P.team, t)) {
        uint64_t teams[2]; // the event lists blue first; the index property is missing on some builds
        const int n = s_event ? read_array(s_event, P.teams, teams, 2) : 0;
        if (n > 0 && t == teams[0]) c.team_index = 0;
        else if (n > 1 && t == teams[1]) c.team_index = 1;
        else if (read_int(t, P.team_index, idx) && (idx == 0 || idx == 1)) c.team_index = idx;
    }
    return c;
}

static void read_camera(CameraState &cam) {
    // TCameraCache { float TimeStamp; TPOV { vector Location; rotator Rotation; float FOV; } }
    uint64_t c;
    if (!s_player || !P.camera_cache || !read_ptr(s_player, P.camera, c)) return;
    const uint64_t pov = c + P.camera_cache.off + 4;
    if (mem_read(pov, &cam.location, 12) && read_rot(pov + 12, cam.rotation) && mem_read(pov + 24, &cam.fov, 4))
        cam.is_valid = cam.location.is_valid() && cam.fov > 10.0f && cam.fov < 170.0f;
}

static void read_match() {
    MatchState m{};
    m.local_car_idx = m.local_team = -1;
    m.event_found = s_event != 0;

    uint64_t ptrs[8], t;
    const uint64_t pawn = own_car();
    int n = s_event ? read_array(s_event, P.cars, ptrs, 8) : 0;
    bool listed = !pawn;
    for (int i = 0; i < n; i++) listed |= ptrs[i] == pawn;
    if (!listed) ptrs[n < 8 ? n++ : 7] = pawn; // our own car counts even if the event does not list it
    for (int i = 0; i < n; i++) {
        CarState c = read_car(ptrs[i]);
        if (!c.is_valid) continue;
        // Without a known player controller, only the local car has a controller at all.
        c.is_local = pawn ? ptrs[i] == pawn : !s_player && m.local_car_idx < 0 && read_ptr(ptrs[i], P.controller, t);
        if (c.is_local) {
            m.local_car_idx = m.car_count;
            m.local_team = c.team_index;
        }
        m.cars[m.car_count++] = c;
    }
    // No player controller known: a car alone on the field is ours.
    if (!s_player && m.local_car_idx < 0 && m.car_count == 1) {
        m.cars[0].is_local = true;
        m.local_car_idx = 0;
        m.local_team = m.cars[0].team_index;
    }

    if (s_event && read_array(s_event, P.balls, &t, 1) == 1) s_ball = t;
    if (alive(s_ball)) {
        m.ball.is_valid = read_vec(s_ball, P.loc, m.ball.position, 12000.0f) &&
                          read_vec(s_ball, P.vel, m.ball.velocity, 20000.0f);
        read_vec(s_ball, P.ang, m.ball.angular_velocity, 100.0f);
        m.ball.radius = 92.75f;
    }

    uint64_t teams[2];
    const int tn = s_event ? read_array(s_event, P.teams, teams, 2) : 0;
    for (int i = 0; i < tn; i++) {
        int idx = i, score = 0;
        read_int(teams[i], P.team_index, idx);
        if (!read_int(teams[i], P.team_score, score) || score < 0 || score > 999) continue;
        (idx == 0 ? m.score_blue : m.score_orange) = score;
    }

    bool b;
    m.is_overtime = s_event && read_bool(s_event, P.overtime, b) && b;
    if (s_event) read_float(s_event, P.seconds, m.game_time);
    m.round_active = !s_event || !read_bool(s_event, P.round_active, b) || b;
    const bool ended = s_event && read_bool(s_event, P.ended, b) && b;
    read_camera(m.camera);
    m.is_match_live = !ended && m.ball.is_valid && m.local_car_idx >= 0;
    g_match = m;
}

void init() {
    s_ready = false;
    s_retry_at = s_rescan_at = s_rebind_at = 0;
    s_event = s_ball = s_player = 0;
    s_events = 0;
    g_match = MatchState{};
    g_match.local_car_idx = g_match.local_team = -1;
    s_tries = 0;
}

void tick() {
    const uint64_t now = plat_now_us();
    if (!s_ready) {
        if (now < s_retry_at) return;
        s_tries++;
        s_ready = discover() && bind();
        s_probe_len = s_ready ? 0 : probe(s_probe, sizeof(s_probe));
        s_retry_at = plat_now_us() + RETRY_US;
        return;
    }
    mem_cache_reset();
    // Classes and properties can load late: read them again while there is nothing to drive.
    if (!g_match.is_match_live && now >= s_rebind_at) {
        index_classes();
        if (!bind()) s_ready = false;
        s_rebind_at = plat_now_us() + 2 * RETRY_US;
        if (!s_ready) return;
    }
    // Until our car is on the field, look again every second: it may just not have spawned yet.
    // Addresses get reused after a map change, so the class has to fit as well.
    auto is = [](uint64_t o, uint64_t cls) { return alive(o) && is_a(class_of(o), cls); };
    if (!is(s_event, s_ge_class)) s_event = 0;
    if (!is(s_player, s_pc_class)) s_player = 0;
    if (!is(s_ball, s_ball_class)) s_ball = 0;
    if ((!g_match.is_match_live || !s_event || !s_player) && now >= s_rescan_at) {
        find_instances();
        s_rescan_at = plat_now_us() + RESCAN_US;
    }
    if (!event_usable(s_event)) s_event = 0;
    read_match();
}

} // namespace kyas::ue3
