// ============================================================================
//  Kyas Hub — Advanced Mechanics (Implementation)
//  Speed flip, wave dash, air dribble, flip reset.
// ============================================================================

#include "mechanics.h"
#include <cmath>

namespace kyas::mechanics {

// ---- Internal state (module-scoped) -------------------------------------

static SpeedFlipState  s_flip  = {};
static WaveDashState   s_wave  = {};
static AirDribbleState s_adrib = {};
static FlipResetState  s_freset = {};

// ---- Helpers ------------------------------------------------------------

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static float absf(float v) { return v < 0 ? -v : v; }
static float len3(const Vec3& v) {
    return sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
}
static float len2(float x, float y) {
    return sqrtf(x * x + y * y);
}

void init() {
    s_flip   = {};
    s_wave   = {};
    s_adrib  = {};
    s_freset = {};
}

// =========================================================================
//  SPEED FLIP
//  Diagonal dodge → immediate pitch cancel → hold cancel until landing
//  Fastest way to accelerate from standstill or low speed.
//
//  Timing (120 Hz):
//    0.00–0.08s: hold jump (first jump)
//    0.08–0.14s: release jump, wait
//    0.14s:      diagonal dodge (pitch -1 + yaw ±0.6)
//    0.14–0.60s: cancel (hold pitch +1 to cancel forward flip rotation)
//    landing:    done
// =========================================================================

bool can_speed_flip(const CarState& car) {
    float spd = len3(car.velocity);
    return car.position.z < 25.0f && spd < 1200.0f; // grounded, low speed
}

void begin_speed_flip(float direction) {
    s_flip.active = true;
    s_flip.phase = FlipPhase::JUMP;
    s_flip.timer = 0.0f;
    s_flip.direction = (direction >= 0.0f) ? 1.0f : -1.0f;
}

BotInput tick_speed_flip(const CarState& car, float dt) {
    BotInput out = {};
    if (!s_flip.active) return out;

    s_flip.timer += dt;
    out.throttle = 1.0f;
    out.boost = true;

    switch (s_flip.phase) {
    case FlipPhase::JUMP:
        out.jump = true;
        if (s_flip.timer > 0.08f) {
            s_flip.phase = FlipPhase::WAIT;
        }
        break;

    case FlipPhase::WAIT:
        out.jump = false;
        if (s_flip.timer > 0.14f) {
            s_flip.phase = FlipPhase::DODGE;
        }
        break;

    case FlipPhase::DODGE:
        // Diagonal dodge: pitch forward + yaw sideways
        out.jump = true;
        out.pitch = -1.0f;              // forward flip
        out.yaw = 0.6f * s_flip.direction; // diagonal
        s_flip.phase = FlipPhase::CANCEL;
        break;

    case FlipPhase::CANCEL:
        // Cancel the flip by holding pitch back
        out.jump = false;
        out.pitch = 1.0f;  // cancel forward rotation
        out.boost = true;

        // Done when we land or timeout
        if (car.position.z < 25.0f && s_flip.timer > 0.5f) {
            s_flip.phase = FlipPhase::DONE;
        }
        if (s_flip.timer > 1.5f) {
            s_flip.phase = FlipPhase::DONE;
        }
        break;

    case FlipPhase::DONE:
    case FlipPhase::IDLE:
        s_flip.active = false;
        break;
    }

    return out;
}

bool speed_flip_active() { return s_flip.active; }
void abort_speed_flip() { s_flip.active = false; }

// =========================================================================
//  WAVE DASH
//  Jump just before landing → dodge into ground → instant speed boost.
//  Used when falling from low height with forward momentum.
//
//  Timing:
//    - Detect near-ground + airborne
//    - Tilt nose slightly down
//    - Jump (gets consumed almost immediately as we're near ground)
//    - Dodge forward into ground
// =========================================================================

bool can_wave_dash(const CarState& car) {
    // Airborne, close to ground, moving forward
    return car.position.z > 30.0f && car.position.z < 200.0f &&
           car.velocity.z < -50.0f; // falling
}

void begin_wave_dash() {
    s_wave.active = true;
    s_wave.phase = WaveDashPhase::PRE_JUMP;
    s_wave.timer = 0.0f;
}

BotInput tick_wave_dash(const CarState& car, float dt) {
    BotInput out = {};
    if (!s_wave.active) return out;

    s_wave.timer += dt;
    out.throttle = 1.0f;

    switch (s_wave.phase) {
    case WaveDashPhase::PRE_JUMP:
        // Tilt nose slightly down for landing angle
        out.pitch = 0.3f; // nose down a bit
        if (car.position.z < 80.0f || s_wave.timer > 0.2f) {
            s_wave.phase = WaveDashPhase::JUMP;
        }
        break;

    case WaveDashPhase::JUMP:
        out.jump = true;
        s_wave.phase = WaveDashPhase::DODGE;
        s_wave.timer = 0.0f; // reset for dodge timing
        break;

    case WaveDashPhase::DODGE:
        s_wave.timer += dt; // double-count intentional for tight timing
        if (s_wave.timer > 0.05f) {
            out.jump = true;
            out.pitch = -1.0f; // forward dodge into ground
            s_wave.phase = WaveDashPhase::DONE;
        }
        break;

    case WaveDashPhase::DONE:
    case WaveDashPhase::IDLE:
        s_wave.active = false;
        break;
    }

    if (s_wave.timer > 1.0f) s_wave.active = false;

    return out;
}

bool wave_dash_active() { return s_wave.active; }
void abort_wave_dash() { s_wave.active = false; }

// =========================================================================
//  AIR DRIBBLE
//  Carry the ball on the car's roof through the air.
//  Phase 1 (POP): soft touch upward to get ball above car
//  Phase 2 (FOLLOW): match ball trajectory, apply gentle corrections
// =========================================================================

bool can_air_dribble(const CarState& car, const BallState& ball) {
    float dist = len3({ball.position.x - car.position.x,
                        ball.position.y - car.position.y,
                        ball.position.z - car.position.z});
    // Ball close, ball above car, both off ground, have boost
    return dist < 300.0f &&
           ball.position.z > car.position.z &&
           car.position.z > 50.0f &&
           car.boost_amount > 0.15f; // need boost to maintain
}

void begin_air_dribble(const Vec3& target) {
    s_adrib.active = true;
    s_adrib.phase = AirDribPhase::POP;
    s_adrib.timer = 0.0f;
    s_adrib.target = target;
    s_adrib.touch_count = 0;
}

BotInput tick_air_dribble(const CarState& car, const BallState& ball, float dt) {
    BotInput out = {};
    if (!s_adrib.active) return out;

    s_adrib.timer += dt;
    out.throttle = 1.0f;

    float dx = ball.position.x - car.position.x;
    float dy = ball.position.y - car.position.y;
    float dz = ball.position.z - car.position.z;
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);

    // Abort if ball too far or too low
    if (dist > 500.0f || ball.position.z < 100.0f) {
        s_adrib.active = false;
        return out;
    }

    // Timeout
    if (s_adrib.timer > 4.0f) {
        s_adrib.active = false;
        return out;
    }

    switch (s_adrib.phase) {
    case AirDribPhase::POP:
        // Aim nose at ball, boost into it gently
        {
            float target_yaw = atan2f(dy, dx);
            float target_pitch = atan2f(dz, sqrtf(dx * dx + dy * dy));

            float yaw_err = target_yaw - car.rotation.yaw;
            while (yaw_err >  3.14159265f) yaw_err -= 6.28318530f;
            while (yaw_err < -3.14159265f) yaw_err += 6.28318530f;

            float pitch_err = target_pitch - car.rotation.pitch;

            out.yaw = clampf(yaw_err * 2.0f, -1.0f, 1.0f);
            out.pitch = clampf(-pitch_err * 2.0f, -1.0f, 1.0f);

            // Gentle boost pulses
            out.boost = (dist < 200.0f && absf(yaw_err) < 0.3f);

            // Transition to follow after first touch
            if (dist < 100.0f) {
                s_adrib.touch_count++;
                if (s_adrib.touch_count >= 1) {
                    s_adrib.phase = AirDribPhase::FOLLOW;
                }
            }
        }
        break;

    case AirDribPhase::FOLLOW:
        // Stay directly under ball, match its horizontal velocity
        {
            // Target position: directly under ball
            float under_x = ball.position.x;
            float under_y = ball.position.y;
            float under_z = ball.position.z - 160.0f; // ball radius + car height

            float err_x = under_x - car.position.x;
            float err_y = under_y - car.position.y;
            float err_z = under_z - car.position.z;

            float target_yaw = atan2f(err_y, err_x);
            float target_pitch = atan2f(err_z, sqrtf(err_x * err_x + err_y * err_y));

            float yaw_err = target_yaw - car.rotation.yaw;
            while (yaw_err >  3.14159265f) yaw_err -= 6.28318530f;
            while (yaw_err < -3.14159265f) yaw_err += 6.28318530f;

            float pitch_err = target_pitch - car.rotation.pitch;

            out.yaw = clampf(yaw_err * 2.5f, -1.0f, 1.0f);
            out.pitch = clampf(-pitch_err * 2.5f, -1.0f, 1.0f);

            // Boost when below ball to maintain altitude
            float h_dist = len2(err_x, err_y);
            out.boost = (h_dist < 80.0f && err_z > 0.0f);

            // Feather boost — tap to maintain, don't slam
            if (car.velocity.z > ball.velocity.z + 200.0f) {
                out.boost = false;
            }
        }
        break;

    case AirDribPhase::DONE:
    case AirDribPhase::IDLE:
        s_adrib.active = false;
        break;
    }

    return out;
}

bool air_dribble_active() { return s_adrib.active; }
void abort_air_dribble() { s_adrib.active = false; }

// =========================================================================
//  FLIP RESET
//  Detect when all 4 wheels contact the ball → dodge is restored.
//  Heuristic: car is touching ball AND car is roughly upside-down
//  (pitch near ±pi, roll near ±pi) or sideways relative to ball.
//
//  This is a continuous detection module, not an action sequence.
// =========================================================================

void begin_flip_reset_watch() {
    s_freset.active = true;
    s_freset.has_reset = false;
    s_freset.timer = 0.0f;
}

bool detect_flip_reset(const CarState& car, const BallState& ball, float dt) {
    if (!s_freset.active) return false;

    s_freset.timer += dt;

    // Timeout
    if (s_freset.timer > 3.0f) {
        s_freset.active = false;
        return false;
    }

    if (s_freset.has_reset) return true;

    // Check: car touching ball?
    float dx = ball.position.x - car.position.x;
    float dy = ball.position.y - car.position.y;
    float dz = ball.position.z - car.position.z;
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);

    // Ball radius (92.75) + approximate car top-center distance (~60)
    float contact_dist = 92.75f + 60.0f + 20.0f; // some tolerance

    if (dist > contact_dist) return false;

    // Check: car upside-down or tilted enough that roof touches ball?
    // Upside-down: pitch near ±pi OR roll near ±pi
    // Ball should be BELOW car center (dz < 0 means ball is below)
    float abs_pitch = absf(car.rotation.pitch);
    float abs_roll  = absf(car.rotation.roll);

    // Roof contact heuristic: car is inverted enough that the roof faces the ball
    bool inverted = abs_pitch > 1.5f || abs_roll > 1.5f;

    // Or: ball is roughly below or beside the car center
    // (all 4 wheels touching = roof is toward ball)
    if (inverted && dz < 20.0f) {
        s_freset.has_reset = true;
        return true;
    }

    return false;
}

bool has_flip_reset() { return s_freset.has_reset; }
void clear_flip_reset() { s_freset.has_reset = false; }
bool flip_reset_watch_active() { return s_freset.active; }
void abort_flip_reset() { s_freset.active = false; s_freset.has_reset = false; }

} // namespace kyas::mechanics
