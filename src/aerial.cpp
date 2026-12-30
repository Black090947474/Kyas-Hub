// ============================================================================
//  Kyas Hub — PID-Based Aerial Controller (Implementation)
//  Three-axis PID orientation control + boost management for aerial flight.
// ============================================================================

#include "aerial.h"
#include <cmath>

namespace kyas::aerial {

// ---- Internal state (module-scoped) -------------------------------------

static AerialState s_state = {};

// ---- Helpers ------------------------------------------------------------

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static float absf(float v) { return v < 0 ? -v : v; }

// Normalize angle to [-pi, pi]
static float norm_angle(float a) {
    while (a >  3.14159265f) a -= 6.28318530f;
    while (a < -3.14159265f) a += 6.28318530f;
    return a;
}

static float len3(const Vec3& v) {
    return sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
}

// ---- API ----------------------------------------------------------------

void init() {
    s_state = {};

    // PID gains — tuned for Rocket League's rotation rates
    // Max angular velocity ~5.5 rad/s, response ~0.1–0.2s
    s_state.pitch_pid = {3.0f, 0.2f, 0.6f, 0, 0, 0};
    s_state.yaw_pid   = {3.0f, 0.2f, 0.6f, 0, 0, 0};
    s_state.roll_pid  = {2.0f, 0.1f, 0.4f, 0, 0, 0};
}

void begin(const Vec3& target, float time_to_target) {
    s_state.active = true;
    s_state.target = target;
    s_state.target_time = time_to_target;
    s_state.elapsed = 0.0f;
    s_state.jumped = false;
    s_state.double_jumped = false;
    s_state.jump_timer = 0.0f;

    s_state.pitch_pid.reset();
    s_state.yaw_pid.reset();
    s_state.roll_pid.reset();
}

bool is_active() {
    return s_state.active;
}

void abort() {
    s_state.active = false;
}

BotInput tick(const CarState& car, float dt) {
    BotInput out = {};

    if (!s_state.active) return out;

    s_state.elapsed += dt;

    // ---- Abort conditions ----
    float time_left = s_state.target_time - s_state.elapsed;
    if (time_left < -0.5f) {
        // Overshot time window
        s_state.active = false;
        return out;
    }
    if (s_state.elapsed > 5.0f) {
        // Safety timeout
        s_state.active = false;
        return out;
    }

    // ---- Phase 1: Initial jump (ground → air) ----
    if (!s_state.jumped) {
        out.jump = true;
        s_state.jumped = true;
        s_state.jump_timer = 0.0f;
        return out;
    }

    s_state.jump_timer += dt;

    // Hold jump for ~0.2s for max height, then release
    if (s_state.jump_timer < 0.20f) {
        out.jump = true;
        return out;
    }

    // ---- Phase 2: Dodge cancel / second jump ----
    // Wait a frame after releasing first jump, then do second jump
    // but NOT as a dodge — we need to be holding neutral stick
    if (!s_state.double_jumped && s_state.jump_timer > 0.25f) {
        out.jump = true;
        // Keep stick neutral to avoid dodge
        s_state.double_jumped = true;
        return out;
    }

    // ---- Phase 3: Orientation control + boost ----

    // Direction to target
    float dx = s_state.target.x - car.position.x;
    float dy = s_state.target.y - car.position.y;
    float dz = s_state.target.z - car.position.z;
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);

    if (dist < 100.0f) {
        // Close enough — arrived
        s_state.active = false;
        return out;
    }

    // Target angles (desired orientation)
    float target_yaw   = atan2f(dy, dx);
    float target_pitch = atan2f(dz, sqrtf(dx * dx + dy * dy));

    // Current car orientation
    float cur_yaw   = car.rotation.yaw;
    float cur_pitch = car.rotation.pitch;
    float cur_roll  = car.rotation.roll;

    // Errors
    float yaw_err   = norm_angle(target_yaw - cur_yaw);
    float pitch_err = norm_angle(target_pitch - cur_pitch);
    float roll_err  = norm_angle(0.0f - cur_roll); // target roll = 0 (upright)

    // PID outputs
    float yaw_out   = s_state.yaw_pid.update(yaw_err, dt);
    float pitch_out = s_state.pitch_pid.update(pitch_err, dt);
    float roll_out  = s_state.roll_pid.update(roll_err, dt);

    // Map PID outputs to car inputs [-1, 1]
    out.yaw   = clampf(yaw_out, -1.0f, 1.0f);
    out.pitch  = clampf(-pitch_out, -1.0f, 1.0f); // inverted: negative pitch = nose up
    out.roll   = clampf(roll_out, -1.0f, 1.0f);

    // ---- Boost management ----
    // Boost when facing roughly toward target
    float alignment = (dx * cosf(cur_yaw) * cosf(cur_pitch) +
                        dy * sinf(cur_yaw) * cosf(cur_pitch) +
                        dz * sinf(cur_pitch)) / dist;

    // Boost harder when aligned and when below target
    if (alignment > 0.6f) {
        out.boost = true;
    }

    // Also boost if falling and target is above
    if (dz > 100.0f && car.velocity.z < 0.0f) {
        out.boost = true;
    }

    // No boost if overshooting
    float closing_speed = -(dx * car.velocity.x + dy * car.velocity.y + dz * car.velocity.z) / dist;
    if (time_left > 0.1f) {
        float desired_speed = dist / time_left;
        float cur_speed = len3(car.velocity);
        if (cur_speed > desired_speed * 1.3f) {
            out.boost = false; // coasting — too fast
        }
    }

    // Don't waste boost turning
    if (absf(yaw_err) > 0.5f || absf(pitch_err) > 0.5f) {
        out.boost = false;
    }

    // Throttle stays full during aerial (marginal air acceleration)
    out.throttle = 1.0f;

    return out;
}

} // namespace kyas::aerial
