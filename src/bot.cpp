// The driver. Each tick: predict the ball, find the earliest contact that sends it where we want,
// then drive, jump or fly there. Without a useful contact: collect boost, defend, or support.
// Distances in unreal units, angles in radians. X forward, Y right, Z up. Blue defends -Y.
#include "kyas.h"
#include "predict.h"
#include <initializer_list>

namespace kyas::bot {

using predict::GOAL_X;
using predict::GOAL_Y;
using predict::STEP;

// Tuned against a physics simulation. The tuning build replaces these with variables.
#ifndef TUNE
#define TUNE(name, value) static constexpr float name = value
#endif
TUNE(K_CONTACT, 167.0f);     // car centre to ball centre at contact, along the ground
TUNE(K_BEHIND, 0.624f);       // aim point behind the ball, share of K_CONTACT
TUNE(K_BACK, 0.42f);         // how wide the approach swings, share of the distance
TUNE(K_LINE, 0.153f);         // smallest cosine between approach and shot direction
TUNE(K_SLACK, 0.494f);        // allowance per second for driving around
TUNE(K_AROUND, 0.325f);       // path length added for a bad angle
TUNE(K_TURN, 0.872f);         // time cost of turning
TUNE(K_LEAD, 0.065f);         // flip this long before contact
TUNE(K_JUMP_Z, 74.6f);       // car this far below the ball: single jump
TUNE(K_HIGH_Z, 80.1f);       // the same for the double jump
TUNE(K_GAP, 232.0f);         // sideways error accepted for a jump
TUNE(K_FLIP_LO, 0.17f);      // window before contact in which a ground shot becomes a flip
TUNE(K_FLIP_HI, 0.296f);
TUNE(K_AIR_BACK, 116.0f);     // aerial contact point behind and below the ball
TUNE(K_AIR_DOWN, 38.5f);
TUNE(K_AIR_ACC, 816.0f);     // hardest course correction an aerial may need
TUNE(K_P, 3.2f);             // attitude control
TUNE(K_D, 0.548f);
TUNE(K_REV_ANGLE, 2.22f);     // reverse when the target is further behind than this
TUNE(K_REV_DIST, 1261.0f);
TUNE(K_LINEUP, 665.0f);      // distance kept behind the ball while lining up
TUNE(K_CREEP, 607.0f);       // slowest approach
TUNE(K_SF_AIM, 0.2f);       // kickoff speed flip: heading offset and speed at the start
TUNE(K_SF_SPEED, 763.0f);
TUNE(K_KO_FLIP, 797.0f);     // kickoff: distance of the final flip
TUNE(K_AIM_T, 0.427f);         // from this long before contact the exact contact point is used
TUNE(K_AIM_LINE, 0.19f);
TUNE(K_AIM_THRU, 83.0f);    // steer at a point this far behind the contact
TUNE(K_AIM_IN, 160.0f);      // stay this far inside the posts
TUNE(K_AIM_OFF, 0.6f);
TUNE(K_LAG, 1.0f);           // share of the measured reaction time to look ahead
TUNE(K_SHARE, 0.353f);        // waiting position between ball and own goal
TUNE(K_MARGIN, 1.26f);        // how much later than the opponent we still go for the ball

static float clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float sign(float v) { return v < 0 ? -1.0f : 1.0f; }
static float flat(const Vec3 &v) { return sqrtf(v.x * v.x + v.y * v.y); }
static Vec3  flatten(const Vec3 &v) { return {v.x, v.y, 0}; }

struct Basis {
    Vec3 f, r, u;
    Vec3 local(const Vec3 &v) const { return {v.dot(f), v.dot(r), v.dot(u)}; }
};

static Basis basis(const Rotator &a) {
    const float cp = cosf(a.pitch), sp = sinf(a.pitch), cy = cosf(a.yaw), sy = sinf(a.yaw), cr = cosf(a.roll), sr = sinf(a.roll);
    return {{cp * cy, cp * sy, sp}, {sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp},
            {-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp}};
}

// ---- What we know this tick ------------------------------------------------

struct View {
    CarState car;
    Basis    b;
    Vec3     spin;       // angular velocity in car axes, measured from the rotation itself
    Vec3     ball, ball_vel;
    float    side;       // +1: we attack +Y
    float    boost;      // 0 - 100
    float    dt;
    Vec3     goal, home;
};
static View V;

static std::atomic<const char *> s_action{"-"};

// The game updates less often than we look, and the unit of its own angular velocity is not
// confirmed, so the spin comes from two different orientations and the time between them.
static struct { Basis b; float since; Vec3 spin; bool valid; } s_spin;

static Vec3 measure_spin(const Basis &now, float dt) {
    s_spin.since += dt;
    if (!s_spin.valid || s_spin.since > 0.2f) {
        s_spin = {now, 0, {}, true};
        return {};
    }
    const Basis &o = s_spin.b;
    const Vec3 w = (o.f.cross(now.f) + o.r.cross(now.r) + o.u.cross(now.u)) * 0.5f; // world, times dt
    if (w.length() < 1e-5f) {
        if (s_spin.since > 0.05f) s_spin.spin = {};
        return s_spin.spin;
    }
    s_spin.spin = now.local(w * (1.0f / s_spin.since));
    s_spin.b = now;
    s_spin.since = 0;
    return s_spin.spin;
}

// ---- Manoeuvres: fixed sequences that must not be interrupted ---------------

enum class Move { None, Dodge, SpeedFlip, Jump, DoubleJump, Aerial };
static struct {
    Move  kind;
    float t;             // since the start
    float arrive;        // planned time of contact, from the start
    float hold;          // how long the first jump is held
    Vec3  target;        // where the car has to be at contact
    Vec3  aim;           // direction of the hit
    float dodge_at;
    bool  dodged;
    bool  left_ground;
    float turn;
    bool  straight;      // flip along the nose: the contact point was chosen for that
} M;

static void start(Move k) {
    M = {};
    M.kind = k;
}

// Turns the car in the air so its nose points along `dir` and its roof along `up`.
static void orient(BotInput &in, const Vec3 &dir, const Vec3 &up) {
    const Vec3 d = V.b.local(dir), u = V.b.local(up);
    const float yaw = atan2f(d.y, d.x), pitch = atan2f(d.z, sqrtf(d.x * d.x + d.y * d.y));
    // Large turns are quicker over the pitch axis when the target is behind.
    const float roll = atan2f(u.y, u.z);
    auto pd = [](float e, float rate) { return clamp(e * K_P - rate * K_D, -1.0f, 1.0f); };
    in.yaw = pd(yaw, V.spin.z);
    in.pitch = clamp(pitch * K_P + V.spin.y * K_D, -1.0f, 1.0f);
    in.roll = clamp(roll * 2.0f + V.spin.x * 0.45f, -1.0f, 1.0f);
    // Yaw and roll share a stick: level the roll only while the heading is about right.
    if (fabsf(yaw) > 0.25f || fabsf(in.roll) < 0.16f) in.roll = 0;
}

static void dodge_stick(BotInput &in, const Vec3 &dir) {
    const float a = atan2f(dir.dot(V.b.r), dir.dot(V.b.f));
    in.pitch = -cosf(a);
    in.yaw = sinf(a);
}

static Vec3 ballistic(float t) {
    return V.car.position + V.car.velocity * t + Vec3{0, 0, -325.0f * t * t};
}

static bool run_move(BotInput &in) {
    if (M.kind == Move::None) return false;
    M.t += V.dt;
    if (!V.car.on_ground) M.left_ground = true;
    const float t = M.t, left = M.arrive - t;
    in.throttle = 1.0f;

    switch (M.kind) {
    case Move::Dodge: // quick forward flip for speed
        s_action = "Flip";
        in.boost = false;
        if (t < 0.07f) in.jump = true;
        else if (t < 0.11f) {
        } else if (t < 0.17f) {
            in.jump = true;
            dodge_stick(in, M.aim);
        }
        if (t > 0.9f || (t > 0.4f && V.car.on_ground)) M.kind = Move::None;
        return true;

    case Move::SpeedFlip: // diagonal flip, cancelled with the stick back
        s_action = "Speed flip";
        in.boost = true;
        if (t < 0.06f) in.jump = true;
        else if (t < 0.10f) {
        } else if (t < 0.15f) {
            in.jump = true;
            in.pitch = -1.0f;
            in.yaw = 0.45f * M.turn;
        } else if (t < 0.72f) {
            in.pitch = 1.0f;
            in.roll = t > 0.3f ? M.turn : 0.0f;
        } else {
            const Vec3 v = flatten(V.car.velocity).normalized();
            orient(in, v, {0, 0, 1});
        }
        if (t > 1.3f || (t > 0.5f && V.car.on_ground)) M.kind = Move::None;
        return true;

    case Move::Jump:
    case Move::DoubleJump: {
        s_action = M.kind == Move::Jump ? "Jump shot" : "High shot";
        const bool twice = M.kind == Move::DoubleJump;
        // Follow the ball as it is predicted now, not as it was at the start.
        if (left > 0.0f && !M.dodged) {
            const predict::Frame &f = predict::at((int)(left / STEP));
            M.aim = M.straight ? flatten(V.b.f).normalized() : flatten(f.pos - V.car.position).normalized();
            if ((f.pos - V.car.position).length() > 900.0f + 2300.0f * left) M.kind = Move::None;
        }
        if (t < M.hold) {
            in.jump = true;
        } else if (twice && t > M.hold + 0.04f && t < M.hold + 0.09f) {
            in.jump = true; // neutral stick: second jump, no flip
        } else if (!twice && (left < K_LEAD || M.dodged) && t > M.hold + 0.03f) {
            if (!M.dodged) M.dodge_at = t;
            M.dodged = true;
            if (t - M.dodge_at < 0.06f) in.jump = true;
            if (t - M.dodge_at < 0.12f) dodge_stick(in, M.aim);
        } else if (!M.dodged) {
            orient(in, twice ? (M.aim + Vec3{0, 0, 0.5f}).normalized() : M.aim, {0, 0, 1});
        }
        if (left < -0.7f || (M.left_ground && V.car.on_ground && t > 0.3f)) M.kind = Move::None;
        return true;
    }

    case Move::Aerial: {
        s_action = "Aerial";
        const predict::Frame &f = predict::at((int)(left / STEP));
        if (left > 0.0f) {
            // Meet the ball on the side facing away from the target.
            const Vec3 to = (M.aim - f.pos).normalized();
            M.target = f.pos - to * K_AIR_BACK + Vec3{0, 0, -K_AIR_DOWN};
        }
        const bool jumping = t < 0.34f;
        if (t < 0.20f) in.jump = true;
        else if (t > 0.25f && t < 0.31f && V.car.has_double_jump) in.jump = true;
        const Vec3 miss = M.target - ballistic(left > 0.02f ? left : 0.02f);
        const Vec3 dir = miss.length() > 40.0f ? miss.normalized() : (f.pos - V.car.position).normalized();
        const bool steering = !(t > 0.20f && t < 0.31f); // a tilted stick would turn the second jump into a flip
        if (steering) orient(in, dir, Vec3{0, 0, 1});
        const float need = miss.dot(V.b.f) / (left > 0.05f ? left : 0.05f); // speed still missing along the nose
        in.boost = V.b.f.dot(dir) > 0.75f && need > (left > 0.3f ? 35.0f : 15.0f) && t > 0.05f;
        // Last moment: flip into the ball if the flip is still there.
        const Vec3 gap = f.pos - V.car.position;
        if (!jumping && V.car.has_double_jump && left < 0.08f && gap.length() < 260.0f && t < 1.4f) {
            in.jump = true;
            dodge_stick(in, gap.normalized());
        }
        if (left < -0.15f || (!jumping && V.car.on_ground) || (left > 0.3f && miss.length() > 250.0f + 1000.0f * left * left * 0.55f))
            M.kind = Move::None;
        return true;
    }
    default: return false;
    }
}

// ---- Driving -----------------------------------------------------------------

static float turn_radius(float v) {
    static const float at[] = {0, 500, 1000, 1500, 1750, 2300}, k[] = {0.0069f, 0.00398f, 0.00235f, 0.001375f, 0.0011f, 0.00088f};
    v = clamp(fabsf(v), 0, 2299);
    int i = 0;
    while (v > at[i + 1]) i++;
    return 1.0f / (k[i] + (k[i + 1] - k[i]) * (v - at[i]) / (at[i + 1] - at[i]));
}

static float throttle_accel(float v) { return v < 1400 ? 1600 - v * (1440.0f / 1400.0f) : v < 1410 ? 160 - (v - 1400) * 16 : 0; }

// Distance the car can cover per 1/60 s frame when it goes flat out from now on.
static float s_reach[predict::FRAMES];
static void plan_reach() {
    float v = flat(V.car.velocity) * sign(V.car.velocity.dot(V.b.f)), d = 0, boost = V.boost;
    for (float &r : s_reach) {
        float a = v < 0 ? 3500.0f : throttle_accel(v);
        if (boost > 0 && v < 2290) {
            a += 991.7f;
            boost -= 33.3f * STEP;
        }
        v = clamp(v + a * STEP, -2300, 2300);
        d += v * STEP;
        r = d;
    }
}

static float turn_time(const Vec3 &to) {
    const Vec3 l = V.b.local(to - V.car.position);
    const float a = fabsf(atan2f(l.y, l.x)), v = V.car.velocity.dot(V.b.f);
    const float rate = clamp(fabsf(v) / turn_radius(v), 1.2f, 3.0f);
    return clamp(a - 0.12f, 0, 4) / rate * K_TURN + (a > 1.8f ? 0.25f : 0.0f);
}

// Drives to a point. `speed` is what we want to have on the way.
static float s_stuck, s_free;   // seconds without moving, seconds left of breaking free
static void drive(BotInput &in, Vec3 target, float speed, bool may_boost) {
    // Inside a goal the way out is through the mouth.
    const Vec3 &p = V.car.position;
    if (fabsf(p.y) > GOAL_Y - 20 && (fabsf(target.y) < GOAL_Y - 20 || target.y * p.y < 0) &&
        (fabsf(p.x) > 650 || fabsf(target.x) > 700))
        target = {clamp(target.x, -550, 550), sign(p.y) * (GOAL_Y - 250), 0};
    if (s_free > 0) {
        s_free -= V.dt;
        in.throttle = -1;
        in.steer = V.b.local(target - p).y > 0 ? -1.0f : 1.0f;
        return;
    }
    s_stuck = V.car.velocity.length() < 90 && speed > 300 ? s_stuck + V.dt : 0;
    if (s_stuck > 0.8f) {
        s_stuck = 0;
        s_free = 0.7f;
    }
    const Vec3 l = V.b.local(target - V.car.position);
    float       a = atan2f(l.y, l.x);
    const float v = V.car.velocity.dot(V.b.f), dist = sqrtf(l.x * l.x + l.y * l.y);
    // Close behind us: reversing beats turning around.
    if (fabsf(a) > K_REV_ANGLE && dist < K_REV_DIST && v < 500) {
        a = a > 0 ? a - 3.14159265f : a + 3.14159265f;
        in.steer = clamp(-3.0f * a, -1, 1);
        in.throttle = clamp((-speed - v) / 120.0f, -1, 1);
        return;
    }
    const float s = 35.0f * a + 0.0f - V.spin.z * 1.4f;
    in.steer = clamp(s * s * s / 10.0f, -1, 1);

    // A target inside the turning circle needs a slower approach.
    const float need_r = dist / (2.0f * fabsf(sinf(a)) + 1e-3f);
    if (fabsf(a) > 0.15f && need_r < turn_radius(v) * 0.95f) {
        float fit = 300;
        while (fit < 2300 && turn_radius(fit) < need_r * 0.95f) fit += 100;
        if (fit < speed) speed = fit;
    }
    const float e = speed - v;
    in.throttle = clamp(e / 120.0f, -1, 1);
    if (e > -60 && e < 0) in.throttle = 0.02f;           // coast instead of braking
    in.boost = may_boost && fabsf(a) < 0.35f && e > 150 && speed > 1300 && v < 2280 && V.boost > 0;
    in.handbrake = fabsf(a) > 1.4f && fabsf(v) > 350 && dist > 250 && V.b.u.z > 0.8f;
    if (in.handbrake) in.throttle = 1;
}

static bool can_flip_for_speed(float dist, const Vec3 &target) {
    const Vec3 l = V.b.local(target - V.car.position);
    const float v = V.car.velocity.dot(V.b.f);
    return g_config.bot_speedflip && V.car.on_ground && V.b.u.z > 0.95f && fabsf(atan2f(l.y, l.x)) < 0.12f && v > 900 &&
           v < 1750 && dist > v * 1.2f + 1100;
}

static void travel(BotInput &in, const Vec3 &target, float speed, bool may_boost) {
    const float dist = flat(target - V.car.position);
    if (speed > 1700 && (!may_boost || V.boost < 25) && can_flip_for_speed(dist, target)) {
        start(Move::Dodge);
        M.aim = flatten(target - V.car.position).normalized();
        run_move(in);
        return;
    }
    drive(in, target, speed, may_boost);
}

// ---- Finding a contact ---------------------------------------------------------

struct Shot {
    bool  ok;
    int   frame;
    float time;
    Vec3  ball, dir;       // contact position of the ball and wanted direction of the hit
    Move  how;             // None: from the ground
    float jump_time;
};


// Time a jump needs to lift the car by h, first jump held for up to 0.2 s.
static float jump_time(float h, bool twice) {
    float z = 0, v = 292, t = 0;
    for (; t < 1.3f; t += STEP) {
        const bool held = t < 0.2f;
        v += (held ? 1458.0f - 650.0f : -650.0f) * STEP;
        if (twice && t >= 0.25f && t < 0.25f + STEP) v += 292;
        z += v * STEP;
        if (z >= h) return t + STEP;
    }
    return -1;
}

static Vec3 wanted_direction(const Vec3 &ball, bool clear) {
    if (clear) { // away from our goal, towards the nearer side
        const Vec3 out = {ball.x + sign(ball.x) * 1500, ball.y + V.side * 2500, 0};
        return flatten(out - ball).normalized();
    }
    const float x = clamp(ball.x * 0.35f, -GOAL_X + 250, GOAL_X - 250);
    return flatten(Vec3{x, V.side * (GOAL_Y + 200), 0} - ball).normalized();
}

static Shot find_shot(bool clear, bool any_angle, float max_time) {
    Shot best{};
    const int last = (int)(max_time / STEP);
    const bool air_ok = g_config.bot_aerial && V.boost > 25;
    for (int i = 6; i < last && i < predict::FRAMES; i += i < 60 ? 2 : 4) {
        const predict::Frame &f = predict::at(i);
        const float t = (float)(i + 1) * STEP, z = f.pos.z;
        if (fabsf(f.pos.y) > GOAL_Y + 50) break;         // in a goal
        Move  how = Move::None;
        float jt = 0;
        if (z > 1900) continue;
        if (z > 130) {
            jt = jump_time(z - K_JUMP_Z, false);
            how = Move::Jump;
            if (z > 270 || jt < 0) {
                jt = jump_time(z - K_HIGH_Z, true);
                how = Move::DoubleJump;
                if (z > 470 || jt < 0) {
                    how = Move::Aerial;
                    jt = 0;
                }
            }
        }
        const Vec3 dir = wanted_direction(f.pos, clear);
        if (!any_angle && !clear && f.pos.y * V.side > GOAL_Y - 260 && fabsf(f.pos.x) > GOAL_X) continue; // rolls along the end wall
        const Vec3 to = flatten(f.pos - V.car.position);
        const float d = to.length();

        if (how == Move::Aerial) {
            if (!air_ok || t < 0.6f) continue;
            const Vec3 aim = f.pos - dir * K_AIR_BACK + Vec3{0, 0, -K_AIR_DOWN};
            // The two jumps give about 292 + 0.2 s * 1458 + 292 upwards within 0.3 s.
            const Vec3 miss = aim - (ballistic(t) + Vec3{0, 0, 875.0f * (t - 0.18f)});
            const float ahead = V.b.f.dot(miss.normalized());
            const float burn = t - 0.30f - clamp(1 - ahead, 0, 2) * 0.28f;
            if (burn <= 0.1f) continue;
            const float acc = 2 * miss.length() / (burn * burn), cost = acc / 1058.0f * burn * 33.3f * 1.15f;
            const float facing = to.length() > 200 ? to.normalized().dot(flatten(V.b.f).normalized()) : 1.0f;
            if (acc > K_AIR_ACC || cost > V.boost || facing < 0.6f || (!any_angle && to.normalized().dot(dir) < 0.2f)) continue;
        } else {
            // The line from the car through the ball should not differ too much from the wanted one.
            const float line = d > 1 ? to.normalized().dot(dir) : 1.0f;
            const float limit = any_angle ? -2.0f : clear ? -0.1f : K_LINE;
            const float slack = t * K_SLACK;               // later contacts leave time to drive around
            if (line + slack < limit) continue;
            const float around = 1.0f + clamp(0.6f - line, 0, 1.6f) * K_AROUND;
            const float move = t - turn_time(f.pos) - (how == Move::None ? 0 : 0.05f);
            if (move <= 0) continue;
            const int k = (int)(move / STEP);
            if (s_reach[k < predict::FRAMES ? k : predict::FRAMES - 1] < (d - K_CONTACT) * around) continue;
            if (t < jt) continue;
        }
        best = {true, i, t, f.pos, dir, how, jt};
        break;
    }
    return best;
}

// Ball velocity after the car hits it: the push of the bodies along the contact normal plus the
// game's own extra impulse. Checked against recorded hits: speed within 3 %, direction within 3 degrees.
static Vec3 after_hit(const Vec3 &ball, const Vec3 &ball_vel, const Vec3 &car, const Vec3 &car_vel, const Basis &b) {
    static constexpr float HALF[3] = {59.0f, 42.1f, 18.1f}, OFFSET[3] = {13.9f, 0.0f, 20.8f}; // Octane hitbox
    const Vec3 l = b.local(ball - car);
    const Vec3 q = {clamp(l.x - OFFSET[0], -HALF[0], HALF[0]) + OFFSET[0], clamp(l.y, -HALF[1], HALF[1]),
                    clamp(l.z - OFFSET[2], -HALF[2], HALF[2]) + OFFSET[2]};
    const Vec3 contact = car + b.f * q.x + b.r * q.y + b.u * q.z;
    const Vec3 normal = (ball - contact).normalized(), rel = ball_vel - car_vel;
    const float speed = rel.length(), in = -rel.dot(normal);
    const float k = speed < 500 ? 0.65f : speed < 2300 ? 0.65f - (speed - 500) * (0.10f / 1800) : clamp(0.55f - (speed - 2300) * (0.25f / 2300), 0.30f, 0.55f);
    Vec3 n = ball - car;
    n.z *= 0.35f;
    n = n - b.f * (0.35f * n.dot(b.f));
    return ball_vel + normal * (0.857f * (in > 0 ? in : 0)) + n.normalized() * (speed * k);
}

// Where to drive so the hit sends the ball at the goal (or clear). Tries contact points across the nose.
static bool aim_point(const Shot &s, float speed, Vec3 &out) {
    const Vec3 vel = predict::at(s.frame).vel;
    float best = 1e9f;
    for (float o = -100; o <= 100; o += 10) {
        const Vec3 rough = flatten(s.ball - V.car.position).normalized(), across = {-rough.y, rough.x, 0};
        const float over = clamp(fabsf(o) - 42.1f, 0, 88), reach = 72.9f + sqrtf(91.25f * 91.25f - over * over);
        Vec3 at = s.ball - rough * reach + across * o;
        at.z = 17;
        const Vec3 f = flatten(at - V.car.position).normalized();
        const Basis b = {f, {-f.y, f.x, 0}, {0, 0, 1}};
        const Vec3 v = after_hit(s.ball, vel, at, f * speed, b);
        const float forward = v.y * V.side;
        float cost;
        if (forward < 200) {
            cost = 5000 - forward;
        } else {
            const float t = (GOAL_Y - s.ball.y * V.side) / forward, x = s.ball.x + v.x * t;
            const float miss = fabsf(x) - (GOAL_X - K_AIM_IN);
            cost = (miss > 0 ? miss : 0) + fabsf(x) * 0.05f + fabsf(o) * K_AIM_OFF;
        }
        if (cost < best) {
            best = cost;
            out = at;
        }
    }
    return best < 5000;
}

static void take(BotInput &in, const Shot &s, bool power) {
    const Vec3 to = flatten(s.ball - V.car.position);
    const float d = to.length(), v = V.car.velocity.dot(V.b.f);

    if (s.how == Move::Aerial) {
        const Vec3 l = V.b.local(s.ball - V.car.position);
        if (fabsf(atan2f(l.y, l.x)) < 0.35f && V.car.on_ground && V.b.u.z > 0.9f) {
            start(Move::Aerial);
            M.arrive = s.time;
            M.aim = {clamp(s.ball.x * 0.35f, -600, 600), V.side * (GOAL_Y + 300), 300};
            run_move(in);
            return;
        }
        drive(in, s.ball, 1400, false);
        return;
    }

    // Aim behind the ball on the shot line; the further away, the wider the approach.
    const float line = to.normalized().dot(s.dir);
    const Vec3 side = s.dir.cross({0, 0, 1});
    const float off = to.dot(side);                       // sideways distance from the shot line
    const float back = clamp(d * K_BACK, 0, 1400) * clamp((1.0f - line) * 2.2f, 0, 1);
    Vec3 target = s.ball - s.dir * (K_CONTACT * K_BEHIND + back);
    target.z = 0;
    if (line < -0.2f && fabsf(off) < 300 && d < 900)      // on the wrong side: go around, not through
        target = target + side * (off > 0 ? 350.0f : -350.0f) * -1.0f;
    bool  exact = false;
    float through = 0;
    if (s.time < K_AIM_T && line > K_AIM_LINE) {
        Vec3 at;
        const float arrive = clamp((d - K_CONTACT) / (s.time > 0.1f ? s.time : 0.1f), 600, 2300);
        if (aim_point(s, arrive, at)) {
            const Vec3 way = flatten(at - V.car.position).normalized(); // drive through the point, not to it
            through = K_AIM_THRU;
            target = Vec3{at.x, at.y, 0} + way * through;
            exact = true;
        }
    }
    // Keep the path inside the field.
    target.x = clamp(target.x, -4000, 4000);
    if (fabsf(target.x) > GOAL_X - 100) target.y = clamp(target.y, -5030, 5030);

    const float path = flat(target - V.car.position) - through + (exact ? 0 : back * 0.8f) + (s.how == Move::None ? -40.0f : 0.0f);
    const float speed = clamp(path / (s.time > 0.05f ? s.time : 0.05f), K_CREEP, 2300);
    const Vec3 l = V.b.local(s.ball - V.car.position);
    const float a = fabsf(atan2f(l.y, l.x));

    // Right at the ball and facing it: flip into it instead of circling.
    const Vec3 near = V.ball - V.car.position;
    if (V.car.on_ground && V.b.u.z > 0.9f && near.z < 180 && flat(near) < 330 && line > 0.1f &&
        flatten(near).normalized().dot(V.b.f) > 0.93f && v > 200) {
        start(Move::Dodge);
        M.aim = flatten(near).normalized();
        run_move(in);
        return;
    }
    if (V.car.on_ground && V.b.u.z > 0.9f && a < 0.4f && line > -0.3f) {
        const Vec3 rel = flatten(V.car.velocity);
        const float reach_gap = (flatten(s.ball) - (flatten(V.car.position) + rel * s.time)).length();
        if (s.how != Move::None && s.time <= s.jump_time + 0.05f && reach_gap < K_GAP) {
            start(s.how);
            M.arrive = s.time;
            M.hold = clamp(s.jump_time, 0.05f, 0.2f);
            M.aim = s.dir;
            run_move(in);
            return;
        }
        if (power && s.how == Move::None && s.time < K_FLIP_HI && s.time > K_FLIP_LO && reach_gap < 190 && v > 500) {
            start(Move::Jump);
            M.arrive = s.time;
            M.hold = 0.05f;
            M.straight = exact;
            M.aim = s.dir;
            run_move(in);
            return;
        }
    }
    travel(in, target, s.time > 1.2f || speed < 2200 ? speed * 1.02f : 2300, true);
}

// ---- Boost pads ------------------------------------------------------------------

static const float PADS[][3] = { // x, y, big
    {-3584, 0, 1}, {3584, 0, 1}, {-3072, 4096, 1}, {3072, 4096, 1}, {-3072, -4096, 1}, {3072, -4096, 1},
    {0, -4240, 0}, {-1792, -4184, 0}, {1792, -4184, 0}, {-940, -3308, 0}, {940, -3308, 0}, {0, -2816, 0},
    {-3584, -2484, 0}, {3584, -2484, 0}, {-1788, -2300, 0}, {1788, -2300, 0}, {-2048, -1036, 0}, {0, -1024, 0},
    {2048, -1036, 0}, {-1024, 0, 0}, {1024, 0, 0}, {-2048, 1036, 0}, {0, 1024, 0}, {2048, 1036, 0},
    {-1788, 2300, 0}, {1788, 2300, 0}, {-3584, 2484, 0}, {3584, 2484, 0}, {0, 2816, 0}, {-940, 3310, 0},
    {940, 3308, 0}, {-1792, 4184, 0}, {1792, 4184, 0}, {0, 4240, 0}};
static constexpr int PAD_COUNT = sizeof(PADS) / sizeof(PADS[0]);
static float s_pad_wait[PAD_COUNT]; // seconds until a pad some car drove over is back

static void watch_pads() {
    for (int i = 0; i < PAD_COUNT; i++) {
        if (s_pad_wait[i] > 0) s_pad_wait[i] -= V.dt;
        const float r = PADS[i][2] > 0 ? 200.0f : 140.0f;
        for (int k = 0; k < g_match.car_count && s_pad_wait[i] <= 0; k++) {
            const Vec3 &p = g_match.cars[k].position;
            if (p.z < 170 && flat(p - Vec3{PADS[i][0], PADS[i][1], 0}) < r) s_pad_wait[i] = PADS[i][2] > 0 ? 10.0f : 4.0f;
        }
    }
}

// Best pad on the way to `goal`; `detour` is how much further we are willing to drive.
static bool pick_pad(const Vec3 &goal, float detour, Vec3 &out) {
    const float direct = flat(goal - V.car.position);
    float best = 0;
    for (int i = 0; i < PAD_COUNT; i++) {
        const Vec3 p = {PADS[i][0], PADS[i][1], 0};
        const float d = flat(p - V.car.position);
        if (s_pad_wait[i] > d / 1500.0f || d < 100) continue;
        const Vec3 l = V.b.local(p - V.car.position);
        const float turn = fabsf(atan2f(l.y, l.x));
        const float extra = d + flat(goal - p) - direct + turn * 350;
        const float gain = (PADS[i][2] > 0 ? 2200.0f : 420.0f) * (1 - V.boost / 110);
        const float score = gain - extra;
        if (extra < detour * (PADS[i][2] > 0 ? 1.0f : 0.35f) && score > best) {
            best = score;
            out = p;
        }
    }
    return best > 0;
}

// ---- Decisions -----------------------------------------------------------------

// Rough time another car needs to the ball, following the prediction.
static float time_to_ball(const CarState &c) {
    const Basis b = basis(c.rotation);
    for (int i = 0; i < 240; i += 6) {
        const Vec3 to = predict::at(i).pos - c.position;
        const float v = c.velocity.dot(to.normalized()), t = (float)i * STEP;
        const float turn = 1 - flatten(to).normalized().dot(b.f);
        const float speed = clamp(v + 900 * t, 900, 2200);
        if ((v > 0 ? v : 0) * 0.3f * t + speed * 0.75f * (t - turn * 0.45f) > flat(to) - 160 && predict::at(i).pos.z < 700) return t;
    }
    return 4;
}

static bool is_kickoff() { return flat(V.ball) < 30 && V.ball_vel.length() < 30 && V.ball.z < 130; }

static void kickoff(BotInput &in) {
    s_action = "Kickoff";
    const float d = flat(V.car.position), v = V.car.velocity.dot(V.b.f);
    const Vec3 to = flatten(V.ball - V.car.position).normalized();
    // Off-centre spawns first pass the small pad in front of them.
    Vec3 target = V.ball - Vec3{0, V.side * 60, 0};
    if (fabsf(V.car.position.x) > 100 && fabsf(V.car.position.x) < 400 && d > 3000) target = {0, -V.side * 2816, 0};
    drive(in, target, 2300, true);
    in.throttle = 1;
    in.boost = V.boost > 0 && v < 2290;
    if (!V.car.on_ground) return;
    const float ahead = V.b.f.dot(to);
    // The diagonal flip pushes sideways, so the car first points slightly past the ball.
    const float turn = V.car.position.x * V.side > 0 ? 1.0f : -1.0f;
    if (g_config.bot_speedflip && d > 2100 && v > 500) {
        const Vec3 l = V.b.local(to);
        const float off = atan2f(l.y, l.x) - turn * K_SF_AIM; // zero when the nose is off by just that much
        const float q = 35.0f * off - V.spin.z * 1.4f;
        in.steer = clamp(q * q * q / 10.0f, -1, 1);
        if (v > K_SF_SPEED && fabsf(off) < 0.035f) {
            start(Move::SpeedFlip);
            M.turn = turn;
            run_move(in);
            return;
        }
    }
    if (d < K_KO_FLIP && ahead > 0.8f) {
        start(Move::Dodge);
        M.aim = to;
        run_move(in);
    }
}

// In the air without a plan: land on the wheels, nose along the way we move.
static void recover(BotInput &in) {
    s_action = "Recover";
    Vec3 up = {0, 0, 1}, dir = flatten(V.car.velocity).normalized();
    const Vec3 soon = V.car.position + V.car.velocity * 0.6f;
    if (fabsf(soon.x) > 4000 && V.car.position.z > 300) up = {-sign(soon.x), 0, 0};
    else if (fabsf(soon.y) > 5000 && V.car.position.z > 300) up = {0, -sign(soon.y), 0};
    if (up.z == 0) dir = {0, 0, -1};
    if (dir.length() < 0.5f) dir = flatten(V.b.f).normalized();
    orient(in, dir, up);
    in.throttle = 1;
}

static void go_to_position(BotInput &in, const Vec3 &spot, bool hurry) {
    Vec3 pad;
    if (V.boost < 80 && pick_pad(spot, hurry ? 500.0f : V.boost < 35 ? 3200.0f : 1300.0f, pad)) {
        s_action = "Boost";
        travel(in, pad, 2300, hurry && V.boost > 20);
        return;
    }
    const float d = flat(spot - V.car.position);
    if (d < 350) { // there: face the ball and stay movable
        drive(in, V.ball, 250, false);
        return;
    }
    travel(in, spot, hurry ? 2300 : clamp(d * 0.9f, 500, 1800), hurry && V.boost > 15);
}

static void decide(BotInput &in) {
    if (run_move(in)) return;
    if (is_kickoff()) {
        bool mine = true;
        for (int i = 0; i < g_match.car_count; i++) {
            const CarState &c = g_match.cars[i];
            if (!c.is_local && c.team_index == V.car.team_index && flat(c.position) < flat(V.car.position) - 20) mine = false;
        }
        if (mine) return kickoff(in);
    }
    if (!V.car.on_ground) return recover(in);

    const int own_goal = predict::goal_frame(-V.side);
    float foe = 9, mate = 9;
    for (int i = 0; i < g_match.car_count; i++) {
        const CarState &c = g_match.cars[i];
        if (c.is_local || c.is_demolished) continue;
        float t = time_to_ball(c);
        if (c.team_index == V.car.team_index) {
            if ((c.position.y - V.ball.y) * V.side > 0) t += 0.6f; // on the wrong side of the ball
            if (t < mate) mate = t;
        } else if (t < foe) foe = t;
    }

    const float depth = V.ball.y * V.side;                      // negative: our half
    const bool danger = own_goal >= 0 || (depth < -2600 && fabsf(V.ball.x) < 2600);
    const bool behind = (V.ball.y - V.car.position.y) * V.side > -150; // we are between ball and our goal

    Shot shot{};
    if (own_goal >= 0) shot = find_shot(true, true, (float)own_goal * STEP);
    if (!shot.ok) shot = find_shot(false, false, 4.0f);
    if (depth < -1500 || danger) {
        const Shot c = find_shot(true, false, 3.0f);
        if (c.ok && (!shot.ok || c.time < shot.time - 0.35f)) shot = c;
    }

    if (shot.ok) {
        const float mine = shot.time + (behind ? 0 : 0.6f);
        const float margin = 0.25f + g_config.bot_aggression * K_MARGIN;
        const bool first = mine < mate + 0.05f;
        const bool worth = danger || depth < 0 || foe > 3 || mine < foe + margin;
        if (own_goal >= 0 || (first && worth)) {
            s_action = own_goal >= 0 ? "Save" : danger ? "Clear" : "Shoot";
            return take(in, shot, true);
        }
    }

    // A shot on our goal that no clean contact stops: get in its way.
    if (own_goal >= 0) {
        s_action = "Block";
        int pick = own_goal;
        float best = -1e9f;
        for (int i = 6; i <= own_goal; i += 3) {
            const predict::Frame &f = predict::at(i);
            if (f.pos.z > 420) continue;
            const float d = flat(f.pos - V.car.position), t = (float)i * STEP;
            const float slack = s_reach[i] * 0.8f + 120 - d - (turn_time(f.pos) < 0.5f ? turn_time(f.pos) : 0.5f) * 900 + t;
            if (slack > best) {
                best = slack;
                pick = i;
            }
        }
        const Vec3 at = predict::at(pick).pos;
        const float t = (float)pick * STEP, d = flat(at - V.car.position);
        if (at.z > 150 && d < 260 && t < 0.55f && t < jump_time(at.z - 60 > 40 ? at.z - 60 : 40, at.z > 280) + 0.06f) {
            start(at.z > 280 ? Move::DoubleJump : Move::Jump);
            M.arrive = t;
            M.hold = 0.2f;
            run_move(in);
            return;
        }
        drive(in, {at.x, at.y, 0}, d < 150 ? 200 : 2300, d > 500);
        return;
    }

    // Nobody else is close to it: line up behind the ball instead of waiting.
    if (!danger && foe > 1.2f && mate > 1.5f) {
        s_action = "Line up";
        const Vec3 b = predict::at(60).pos;
        Vec3 spot = b - wanted_direction(b, false) * K_LINEUP;
        spot.x = clamp(spot.x, -3900, 3900);
        spot.y = clamp(spot.y, -4900, 4900);
        spot.z = 0;
        return go_to_position(in, spot, true);
    }

    // Nothing to hit: stay between the ball and our goal.
    s_action = danger ? "Defend" : "Rotate";
    const Vec3 later = predict::at(45).pos;
    Vec3 spot;
    if (danger || !behind) {
        spot = {clamp(-sign(later.x) * 500, -700, 700), V.home.y + V.side * 350, 0};
        if (behind) spot = {clamp(later.x * 0.3f, -700, 700), V.home.y + V.side * 250, 0};
    } else {
        const float share = K_SHARE + (1 - g_config.bot_aggression) * 0.2f;
        spot = later + (V.home - later) * share;
        spot.z = 0;
    }
    go_to_position(in, spot, danger || (!behind && foe < 2));
}

// ---- Reaction time of the console ------------------------------------------

// Between our decision and its effect lie the pad read, the game's frame and our own polling.
// Every jump measures it: from the button to the moment the car moves up.
static struct { float value = 0.02f, t = -1; bool pressed = false; int samples = 0; } s_lag;

static void measure_lag(const BotInput &last) {
    static bool ready; // stood on the ground one tick earlier
    const bool up = V.car.velocity.z > 150, start_now = last.jump && !s_lag.pressed && ready;
    s_lag.pressed = last.jump;
    ready = V.car.on_ground && !up && V.b.u.z > 0.98f;
    if (start_now) s_lag.t = 0;
    if (s_lag.t < 0) return;
    s_lag.t += V.dt;
    if (up) {
        // One tick passes even without any delay.
        const float lag = clamp(s_lag.t - STEP, 0, 0.1f);
        s_lag.value += (lag - s_lag.value) * (s_lag.samples < 3 ? 0.5f : 0.15f);
        s_lag.samples++;
        s_lag.t = -1;
    } else if (s_lag.t > 0.15f) {
        s_lag.t = -1;
    }
}

// The state the decision will act on: everything moved ahead by the reaction time.
static void look_ahead() {
    const float t = s_lag.value * K_LAG;
    predict::skip((int)(t / STEP + 0.5f));
    V.car.position = V.car.position + V.car.velocity * t;
    if (!V.car.on_ground) {
        V.car.position.z -= 325.0f * t * t;
        V.car.velocity.z -= 650.0f * t;
    } else {
        // velocity follows the nose while the car turns on the ground
        const float a = V.spin.z * t, c = cosf(a), s = sinf(a);
        const Vec3 v = V.car.velocity;
        V.car.velocity = {v.x * c - v.y * s, v.x * s + v.y * c, v.z};
    }
    const Vec3 w = V.b.f * V.spin.x + V.b.r * V.spin.y + V.b.u * V.spin.z; // rad/s in the world
    for (Vec3 *axis : {&V.b.f, &V.b.r, &V.b.u}) *axis = (*axis + w.cross(*axis) * t).normalized();
    V.ball = predict::at(0).pos;
    V.ball_vel = predict::at(0).vel;
}

float reaction_time() { return s_lag.value; }

// ---- Public API -----------------------------------------------------------------

static float    s_wait;
static BotInput s_last;

static void reset() {
    M = {};
    s_spin = {};
    s_stuck = s_free = 0;
    s_wait = 0;
    s_last = {};
    s_action = "-";
    for (float &w : s_pad_wait) w = 0;
    pad::clear_bot_input();
}

void init()     { reset(); }
void shutdown() { reset(); }

void tick(float dt) {
    static bool idle = true;
    if (idle_reason()) {
        if (!idle) reset();
        idle = true;
        return;
    }
    idle = false;

    V.car = g_match.cars[g_match.local_car_idx];
    V.b = basis(V.car.rotation);
    V.dt = dt;
    V.spin = measure_spin(V.b, dt);
    V.ball = g_match.ball.position;
    V.ball_vel = g_match.ball.velocity;
    V.boost = V.car.boost_amount * 100.0f;
    V.side = V.car.team_index == 0 ? 1.0f : V.car.team_index == 1 ? -1.0f : V.car.position.y < 0 ? 1.0f : -1.0f;
    V.goal = {0, V.side * GOAL_Y, 0};
    V.home = {0, -V.side * GOAL_Y, 0};
    watch_pads();
    measure_lag(s_last);

    s_wait -= dt;
    if (M.kind != Move::None || s_wait <= 0.0f) {
        predict::run(g_match.ball);
        look_ahead();
        plan_reach();
        BotInput in{};
        decide(in);
        in.valid = true;
        s_last = in;
        s_wait = g_config.bot_reaction_delay;
    }
    pad::set_bot_input(s_last);
}

// bRoundActive is only logged: whether free play sets it is not confirmed.
const char *idle_reason() {
    const MatchState &m = g_match;
    if (!g_config.bot_enabled) return "switched off";
    if (!ue3::ready())         return ue3::status();
    if (m.local_car_idx < 0)
        return m.car_count ? "own car not found" : m.event_found ? "waiting for the car" : "waiting for a match";
    if (!m.ball.is_valid)      return "ball not found";
    if (!m.is_match_live)      return "match has ended";
    if (m.cars[m.local_car_idx].is_demolished) return "car is demolished";
    if (g_menu_open.load())    return "menu is open";
    if (pad::human_active())   return "paused by your input";
    return nullptr;
}

const char *action_name() { return s_action.load(); }

} // namespace kyas::bot
