// ============================================================================
//  Kyas Hub — Ball Physics Simulator (Implementation)
//  Deterministic ball trajectory prediction with arena collision.
// ============================================================================

#include "physics.h"
#include <cmath>

namespace kyas::physics {

// ---- Math helpers -------------------------------------------------------

static float dot3(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static float len3(const Vec3& v) {
    return sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
}

static Vec3 scale3(const Vec3& v, float s) {
    return {v.x * s, v.y * s, v.z * s};
}

static Vec3 add3(const Vec3& a, const Vec3& b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

static Vec3 sub3(const Vec3& a, const Vec3& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static float absf(float v) { return v < 0 ? -v : v; }

// ---- Arena collision ----------------------------------------------------
//
// The RL arena is a rounded box. We approximate:
//   1. Floor (Z = 0) and Ceiling (Z = ARENA_Z)
//   2. Side walls (X = ±ARENA_X)
//   3. Back walls (Y = ±ARENA_Y), with goal cutouts
//   4. Corner rounding (circles at each corner, radius CORNER_R)
//
// A proper implementation would use the exact arena mesh, but this
// analytical approximation is accurate enough for 3-second predictions.

// Check if a point is inside a goal opening
static bool in_goal(float x, float z) {
    return absf(x) < GOAL_HALF_W && z < GOAL_HEIGHT;
}

// Apply bounce: reflect velocity component, scale by restitution
static void bounce_axis(float& pos, float& vel, float limit, float radius, float sign) {
    float surface = sign * (limit - radius);
    if (sign > 0 && pos > surface) {
        pos = surface;
        if (vel * sign > 0) vel = -vel * RESTITUTION;
    } else if (sign < 0 && pos < surface) {
        pos = surface;
        if (vel * sign < 0) vel = -vel * RESTITUTION;
    }
}

// Corner collision (2D in XY plane)
static void check_corner(SimBall& b) {
    // Four corners at (±ARENA_X ∓ CORNER_R, ±ARENA_Y ∓ CORNER_R)
    float corner_signs[4][2] = {
        { 1,  1}, { 1, -1}, {-1,  1}, {-1, -1}
    };

    float cx_base = ARENA_X - CORNER_R;
    float cy_base = ARENA_Y - CORNER_R;

    for (int i = 0; i < 4; i++) {
        float cx = corner_signs[i][0] * cx_base;
        float cy = corner_signs[i][1] * cy_base;

        // Only check if ball is in the corner region
        if (absf(b.pos.x) < cx_base || absf(b.pos.y) < cy_base)
            continue;

        float dx = b.pos.x - cx;
        float dy = b.pos.y - cy;
        float dist = sqrtf(dx * dx + dy * dy);
        float limit = CORNER_R - BALL_RADIUS;

        if (dist > limit && dist > 0.001f) {
            // Push ball out of corner
            float nx = dx / dist;
            float ny = dy / dist;

            b.pos.x = cx + nx * limit;
            b.pos.y = cy + ny * limit;

            // Reflect velocity along corner normal
            float vn = b.vel.x * nx + b.vel.y * ny;
            if (vn > 0) {
                b.vel.x -= (1.0f + RESTITUTION) * vn * nx;
                b.vel.y -= (1.0f + RESTITUTION) * vn * ny;
            }
        }
    }
}

static void collide_arena(SimBall& b) {
    // ---- Floor ----
    if (b.pos.z < BALL_RADIUS) {
        b.pos.z = BALL_RADIUS;
        if (b.vel.z < 0) {
            b.vel.z = -b.vel.z * RESTITUTION;

            // Surface friction
            float speed_xy = sqrtf(b.vel.x * b.vel.x + b.vel.y * b.vel.y);
            if (speed_xy > 0.1f) {
                float friction = MU_FRICTION * absf(b.vel.z) / speed_xy;
                if (friction > 1.0f) friction = 1.0f;
                b.vel.x *= (1.0f - friction);
                b.vel.y *= (1.0f - friction);
            }
        }
    }

    // ---- Ceiling ----
    if (b.pos.z > ARENA_Z - BALL_RADIUS) {
        b.pos.z = ARENA_Z - BALL_RADIUS;
        if (b.vel.z > 0) b.vel.z = -b.vel.z * RESTITUTION;
    }

    // ---- Side walls (X) ----
    bounce_axis(b.pos.x, b.vel.x, ARENA_X, BALL_RADIUS, 1.0f);
    bounce_axis(b.pos.x, b.vel.x, ARENA_X, BALL_RADIUS, -1.0f);

    // ---- Back walls (Y) with goal cutouts ----
    // Positive Y wall
    if (b.pos.y > ARENA_Y - BALL_RADIUS) {
        if (!in_goal(b.pos.x, b.pos.z)) {
            b.pos.y = ARENA_Y - BALL_RADIUS;
            if (b.vel.y > 0) b.vel.y = -b.vel.y * RESTITUTION;
        }
        // Ball in goal → let it go (goal scored)
    }

    // Negative Y wall
    if (b.pos.y < -(ARENA_Y - BALL_RADIUS)) {
        if (!in_goal(b.pos.x, b.pos.z)) {
            b.pos.y = -(ARENA_Y - BALL_RADIUS);
            if (b.vel.y < 0) b.vel.y = -b.vel.y * RESTITUTION;
        }
    }

    // ---- Corners ----
    check_corner(b);
}

// ---- Speed cap ----------------------------------------------------------

static void cap_speed(SimBall& b) {
    float spd = len3(b.vel);
    if (spd > BALL_MAX_SPEED) {
        float s = BALL_MAX_SPEED / spd;
        b.vel.x *= s;
        b.vel.y *= s;
        b.vel.z *= s;
    }
}

// ---- Single physics step ------------------------------------------------

static void step(SimBall& b, float dt) {
    // Gravity
    b.vel.z += GRAVITY * dt;

    // Air drag (applied per tick)
    float drag = 1.0f - BALL_DRAG * dt;
    b.vel.x *= drag;
    b.vel.y *= drag;
    b.vel.z *= drag;

    // Integrate position
    b.pos.x += b.vel.x * dt;
    b.pos.y += b.vel.y * dt;
    b.pos.z += b.vel.z * dt;

    // Arena collision
    collide_arena(b);

    // Speed cap
    cap_speed(b);
}

// ---- Public API ---------------------------------------------------------

int predict_ball(const SimBall& initial, float duration, BallPrediction& out) {
    if (duration > 3.0f) duration = 3.0f;
    if (duration < PHYS_DT) duration = PHYS_DT;

    int max_steps = (int)(duration / PHYS_DT);
    if (max_steps > MAX_PREDICT_FRAMES) max_steps = MAX_PREDICT_FRAMES;

    SimBall b = initial;
    out.count = 0;

    for (int i = 0; i < max_steps; i++) {
        step(b, PHYS_DT);

        out.frames[i].time = (float)(i + 1) * PHYS_DT;
        out.frames[i].pos  = b.pos;
        out.frames[i].vel  = b.vel;
        out.count++;
    }

    return out.count;
}

InterceptResult find_intercept(const BallPrediction& pred,
                                const Vec3& car_pos,
                                float car_speed,
                                float car_boost,
                                bool can_aerial) {
    InterceptResult result = {};
    result.valid = false;

    if (pred.count == 0) return result;

    // Car acceleration model (simplified):
    //   - Throttle: ~1600 uu/s² up to ~1410 uu/s, then ~160 uu/s² to 2300
    //   - Boost: adds ~991 uu/s² (additive), consumes ~33.3/s
    //   - Supersonic: 2300 uu/s
    //   - With boost from 0: reach supersonic in ~1.1s
    //
    // For intercept estimation, we approximate:
    //   time_to_reach = distance / effective_speed
    //   effective_speed = current_speed + acceleration * time (clamped)

    float boost_accel = (car_boost > 0.01f) ? 991.0f : 0.0f;
    float base_accel  = 1600.0f; // throttle

    for (int i = 0; i < pred.count; i++) {
        const PredictedFrame& f = pred.frames[i];

        // Skip aerials if disabled
        if (!can_aerial && f.pos.z > 300.0f) continue;

        float dx = f.pos.x - car_pos.x;
        float dy = f.pos.y - car_pos.y;
        float dz = f.pos.z - car_pos.z;

        float dist_ground = sqrtf(dx * dx + dy * dy);
        float dist_total  = sqrtf(dx * dx + dy * dy + dz * dz);

        // Estimate time for car to reach this point
        // Using kinematic equation: d = v*t + 0.5*a*t²
        // Solve for t: t = (-v + sqrt(v² + 2*a*d)) / a
        float a_total = base_accel + boost_accel;
        float v = car_speed;

        float discriminant = v * v + 2.0f * a_total * dist_ground;
        if (discriminant < 0) continue;

        float t_car = (-v + sqrtf(discriminant)) / a_total;
        if (t_car < 0) t_car = dist_ground / (v + 0.1f); // fallback

        // Can we get there in time?
        if (t_car <= f.time + 0.1f) { // 0.1s tolerance
            result.valid = true;
            result.time = f.time;
            result.position = f.pos;
            result.ball_vel = f.vel;
            result.car_distance = dist_total;
            return result;
        }
    }

    return result;
}

int find_ground_contact(const BallPrediction& pred, float max_z) {
    for (int i = 0; i < pred.count; i++) {
        if (pred.frames[i].pos.z <= max_z + BALL_RADIUS) {
            return i;
        }
    }
    return -1;
}

int find_y_crossing(const BallPrediction& pred, float y_line) {
    if (pred.count < 2) return -1;

    for (int i = 1; i < pred.count; i++) {
        float prev_y = pred.frames[i - 1].pos.y;
        float curr_y = pred.frames[i].pos.y;

        // Crossed the line?
        if ((prev_y < y_line && curr_y >= y_line) ||
            (prev_y > y_line && curr_y <= y_line)) {
            return i;
        }
    }
    return -1;
}

} // namespace kyas::physics
