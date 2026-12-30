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

// ---- Helpers ------------------------------------------------------------

static float len3v(const Vec3& v) {
    return sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
}
static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static float absf(float v) { return v < 0 ? -v : v; }

// ---- State --------------------------------------------------------------

static float s_reaction_timer = 0.0f; // counts down reaction delay
static BotInput s_last = {};
static std::atomic<int> s_action{0};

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

    // ---- Reaction delay: keep the last decision until the timer runs out ----
    s_reaction_timer -= dt;
    if (g_config.bot_reaction_delay > 0.001f && s_reaction_timer > 0.0f) return s_last;
    s_reaction_timer = g_config.bot_reaction_delay;

    // ---- Run the utility planner ----
    planner::PlanResult plan = planner::plan(match, g_config);
    s_action.store((int)plan.best_action);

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
    if (plan.use_dodge && car.on_ground) {
        const float dx = plan.target_pos.x - car.position.x, dy = plan.target_pos.y - car.position.y;
        const float d = sqrtf(dx * dx + dy * dy);
        // Two jumps in 0.14 s: start early enough for the current speed.
        if (d < 200.0f + len3v(car.velocity) * 0.2f && ball.position.z < 250.0f &&
            absf(planner::angle_to(car.position, car.rotation.yaw, plan.target_pos)) < 0.3f) {
            mechanics::begin_front_dodge();
            return mechanics::tick_speed_flip(car, dt);
        }
    }
    out = planner::execute_plan(plan, car, dt);

    return out;
}

// ---- Public API ---------------------------------------------------------

static void reset() {
    aerial::init();
    mechanics::init();
    s_reaction_timer = 0.0f;
    s_last = {};
    s_action.store(0);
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
    s_last = decide(g_match, dt);
    s_last.valid = true;
    pad::set_bot_input(s_last);
}

// bRoundActive is only logged: whether free play sets it is not confirmed.
const char *idle_reason() {
    const MatchState &m = g_match;
    if (!g_config.bot_enabled) return "switched off";
    if (!ue3::ready())         return ue3::status();
    if (!m.event_found)        return "no match found";
    if (!m.car_count)          return "no cars readable";
    if (m.local_car_idx < 0)   return "own car not found";
    if (!m.ball.is_valid)      return "ball not found";
    if (!m.is_match_live)      return "match has ended";
    if (m.cars[m.local_car_idx].is_demolished) return "car is demolished";
    if (g_menu_open.load())    return "menu is open";
    if (pad::human_active())   return "paused by your input";
    return nullptr;
}

const char *action_name() {
    static const char *const names[] = {"-", "Chase", "Shoot", "Clear", "Boost", "Rotate", "Shadow", "Demo", "Aerial", "Kickoff"};
    const int a = s_action.load();
    return a >= 0 && a < (int)planner::Action::COUNT ? names[a] : "-";
}

} // namespace kyas::bot
