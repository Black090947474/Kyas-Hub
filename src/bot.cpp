// ============================================================================
//  Kyas Hub — Advanced Bot Engine v2
//  Uses utility-based planner, physics prediction, PID aerials, and
//  advanced mechanics (speed flip, wave dash, air dribble, flip reset).
//
//  Falls back to simple rule-based logic only when subsystems are not
//  configured (e.g., aerials disabled in config).
//
//  All coordinates use RL's system:
//    X: left/right, Y: forward/back (goal-to-goal), Z: up
//    Field: ~8192 wide, ~10240 long, ~2044 tall
//    Ball radius: 92.75 units
// ============================================================================

#include "kyas.h"
#include "physics.h"
#include "planner.h"
#include "aerial.h"
#include "mechanics.h"
#include <cmath>

namespace kyas::bot {

// ---- Field constants (still used for direct checks) ---------------------

static constexpr float GOAL_Y_ABS     = 5120.0f;
static constexpr float SUPERSONIC_SPD  = 2200.0f;

// ---- Helpers ------------------------------------------------------------

static float len3v(const Vec3& v) {
    return sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
}
static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static float absf(float v) { return v < 0 ? -v : v; }

// ---- State --------------------------------------------------------------

static bool  s_enabled = false;
static float s_reaction_timer = 0.0f; // counts down reaction delay

// ---- Kickoff speed flip logic -------------------------------------------

static bool should_speed_flip_kickoff(const MatchState& match, const KyasConfig& cfg) {
    if (!cfg.bot_speedflip) return false;
    if (match.local_car_idx < 0) return false;

    const CarState& car = match.cars[match.local_car_idx];

    // Only on kickoff: ball at center, low velocity
    if (absf(match.ball.position.x) > 10.0f || absf(match.ball.position.y) > 10.0f)
        return false;
    if (absf(match.ball.velocity.x) > 10.0f || absf(match.ball.velocity.y) > 10.0f)
        return false;

    // Must be grounded
    return mechanics::can_speed_flip(car);
}

// ---- Core decision + execution ------------------------------------------

static BotInput decide(const MatchState& match, float dt) {
    BotInput out = {};

    if (match.local_car_idx < 0 || match.local_car_idx >= match.car_count)
        return out;

    const CarState& car = match.cars[match.local_car_idx];
    const BallState& ball = match.ball;

    // ---- Active mechanics override everything else ----

    if (mechanics::speed_flip_active()) {
        return mechanics::tick_speed_flip(car, dt);
    }
    if (mechanics::wave_dash_active()) {
        return mechanics::tick_wave_dash(car, dt);
    }
    if (mechanics::air_dribble_active()) {
        return mechanics::tick_air_dribble(car, ball, dt);
    }
    if (aerial::is_active()) {
        return aerial::tick(car, dt);
    }

    // ---- Flip reset detection (runs continuously when airborne) ----
    if (mechanics::flip_reset_watch_active()) {
        mechanics::detect_flip_reset(car, ball, dt);
    }

    // ---- Reaction delay ----
    if (g_config.bot_reaction_delay > 0.001f) {
        s_reaction_timer -= dt;
        if (s_reaction_timer > 0.0f) {
            // During reaction delay: just coast forward
            out.throttle = 1.0f;
            return out;
        }
        // Reset for next decision
        s_reaction_timer = g_config.bot_reaction_delay;
    }

    // ---- Run the utility planner ----
    planner::PlanResult plan = planner::plan(match, g_config);

    // ---- Pre-action: check for mechanic triggers ----

    // Speed flip on kickoff
    if (plan.best_action == planner::Action::KICKOFF && should_speed_flip_kickoff(match, g_config)) {
        float dir = (car.position.x > 0.0f) ? -1.0f : 1.0f;
        mechanics::begin_speed_flip(dir);
        return mechanics::tick_speed_flip(car, dt);
    }

    // Aerial: use PID controller instead of simple planner output
    if (plan.best_action == planner::Action::AERIAL && g_config.bot_aerial) {
        // Find aerial intercept time
        physics::SimBall sim_ball;
        sim_ball.pos = ball.position;
        sim_ball.vel = ball.velocity;
        physics::BallPrediction pred;
        physics::predict_ball(sim_ball, 3.0f, pred);

        physics::InterceptResult intercept = physics::find_intercept(
            pred, car.position, len3v(car.velocity), car.boost_amount, true);

        if (intercept.valid && intercept.position.z > 300.0f) {
            aerial::begin(intercept.position, intercept.time);

            // Also watch for flip reset if advanced mechanics enabled
            if (g_config.bot_advanced_mechanics) {
                mechanics::begin_flip_reset_watch();
            }
            return aerial::tick(car, dt);
        }
    }

    // Wave dash: when falling from low height with forward speed
    if (g_config.bot_advanced_mechanics && mechanics::can_wave_dash(car)) {
        // Only wave dash if it makes tactical sense (we want speed)
        if (plan.best_action == planner::Action::CHASE_BALL ||
            plan.best_action == planner::Action::SHOOT ||
            plan.best_action == planner::Action::ROTATE_BACK) {
            mechanics::begin_wave_dash();
            return mechanics::tick_wave_dash(car, dt);
        }
    }

    // Air dribble: when ball is close and above us in air
    if (g_config.bot_advanced_mechanics && mechanics::can_air_dribble(car, ball)) {
        float sign = (car.position.y < 0.0f) ? 1.0f : -1.0f;
        Vec3 goal_target = {0, sign * GOAL_Y_ABS, 500.0f};
        mechanics::begin_air_dribble(goal_target);
        return mechanics::tick_air_dribble(car, ball, dt);
    }

    // Flip reset: if we have one, use it! (dodge toward ball)
    if (mechanics::has_flip_reset()) {
        mechanics::clear_flip_reset();
        // Execute a dodge toward the ball
        out.jump = true;
        float dx = ball.position.x - car.position.x;
        float dy = ball.position.y - car.position.y;
        float d = sqrtf(dx * dx + dy * dy);
        if (d > 1.0f) {
            float target_yaw = atan2f(dy, dx);
            float yaw_err = target_yaw - car.rotation.yaw;
            while (yaw_err >  3.14159265f) yaw_err -= 6.28318530f;
            while (yaw_err < -3.14159265f) yaw_err += 6.28318530f;
            out.yaw = clampf(yaw_err * 2.0f, -1.0f, 1.0f);
            out.pitch = -1.0f; // forward flip
        }
        out.boost = true;
        return out;
    }

    // ---- Default: execute the planner's output ----
    out = planner::execute_plan(plan, car, dt);
    out.valid = true;

    return out;
}

// ---- Public API ---------------------------------------------------------

void init() {
    s_enabled = false;
    s_reaction_timer = 0.0f;

    aerial::init();
    mechanics::init();

    s_enabled = true;
}

void tick(float dt) {
    if (!s_enabled || !g_config.bot_enabled) return;
    if (!g_match.is_match_live) {
        kyas::pad::clear_bot_input();
        return;
    }

    BotInput input = decide(g_match, dt);
    kyas::pad::set_bot_input(input);
}

void shutdown() {
    s_enabled = false;
    kyas::pad::clear_bot_input();
}

} // namespace kyas::bot
