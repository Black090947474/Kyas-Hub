// ============================================================================
//  Kyas Hub — Utility-Based Decision Planner (Implementation)
//  Scores all possible actions, picks the best, outputs a drive target.
// ============================================================================

#include "planner.h"
#include "physics.h"
#include <cmath>

namespace kyas::planner {

// ---- Helpers ------------------------------------------------------------

static float dot2(float ax, float ay, float bx, float by) {
    return ax * bx + ay * by;
}
static float len2(float x, float y) {
    return sqrtf(x * x + y * y);
}
static float len3v(const Vec3& v) {
    return sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
}
static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static float absf(float v) { return v < 0 ? -v : v; }

static float angle_to(const Vec3& from, float yaw, const Vec3& to) {
    float dx = to.x - from.x;
    float dy = to.y - from.y;
    float a = atan2f(dy, dx) - yaw;
    while (a >  3.14159265f) a -= 6.28318530f;
    while (a < -3.14159265f) a += 6.28318530f;
    return a;
}

// ---- Team sign (+1 = blue defends -Y, -1 = orange) ---------------------

static float team_sign(const MatchState& match) {
    if (match.local_car_idx < 0 || match.local_car_idx >= match.car_count)
        return 1.0f;
    return (match.cars[match.local_car_idx].position.y < 0) ? 1.0f : -1.0f;
}

// ---- Boost pads ---------------------------------------------------------

static constexpr Vec3 BIG_PADS[] = {
    {-3072, -4096, 73}, { 3072, -4096, 73},
    {-3584,     0, 73}, { 3584,     0, 73},
    {-3072,  4096, 73}, { 3072,  4096, 73},
};
static constexpr int NUM_BIG_PADS = 6;

static int nearest_pad(const Vec3& pos) {
    int best = 0;
    float best_d = 1e9f;
    for (int i = 0; i < NUM_BIG_PADS; i++) {
        float dx = BIG_PADS[i].x - pos.x;
        float dy = BIG_PADS[i].y - pos.y;
        float d = sqrtf(dx * dx + dy * dy);
        if (d < best_d) { best_d = d; best = i; }
    }
    return best;
}

// ---- Score functions ----------------------------------------------------
// Each returns 0.0–1.0. Higher = more desirable.

static float score_chase(const MatchState& m, const physics::InterceptResult& intercept,
                          float sign) {
    if (!intercept.valid) return 0.0f;
    // Prefer close intercepts, prefer ball moving toward opponent goal
    float time_score = 1.0f - clampf(intercept.time / 3.0f, 0.0f, 1.0f);
    float progress   = clampf(intercept.position.y * sign / 5120.0f, -1.0f, 1.0f);
    return time_score * 0.6f + (progress * 0.5f + 0.5f) * 0.4f;
}

static float score_shoot(const MatchState& m, const physics::InterceptResult& intercept,
                           float sign) {
    if (!intercept.valid) return 0.0f;

    // Can we shoot from this intercept toward the opponent goal?
    float goal_y = sign * 5120.0f;
    float dx = 0.0f - intercept.position.x; // aim center of goal
    float dy = goal_y - intercept.position.y;
    float dist_to_goal = sqrtf(dx * dx + dy * dy);

    // Score higher when intercept is close to goal and facing it
    float proximity = 1.0f - clampf(dist_to_goal / 8000.0f, 0.0f, 1.0f);
    float time_score = 1.0f - clampf(intercept.time / 2.0f, 0.0f, 1.0f);

    // Angle from ball to goal — better if ball is already heading that way
    float ball_dir_y = intercept.ball_vel.y * sign;
    float momentum = clampf(ball_dir_y / 3000.0f, -0.5f, 0.5f) + 0.5f;

    return time_score * 0.3f + proximity * 0.4f + momentum * 0.3f;
}

static float score_clear(const MatchState& m, const physics::InterceptResult& intercept,
                           float sign, const CarState& car) {
    if (!intercept.valid) return 0.0f;

    float our_goal_y = -sign * 5120.0f;
    float ball_to_goal = absf(m.ball.position.y - our_goal_y);

    // Urgent if ball is near our goal
    float urgency = 1.0f - clampf(ball_to_goal / 4000.0f, 0.0f, 1.0f);

    // Ball heading toward our goal?
    float ball_toward_us = -m.ball.velocity.y * sign;
    float threat = clampf(ball_toward_us / 3000.0f, 0.0f, 1.0f);

    return urgency * 0.5f + threat * 0.5f;
}

static float score_get_boost(const CarState& car, const MatchState& m, float sign) {
    // Need boost? Score inversely with current boost
    float need = 1.0f - car.boost_amount;

    // Don't get boost if ball is very close
    float ball_dist = len2(m.ball.position.x - car.position.x,
                           m.ball.position.y - car.position.y);
    float safe = clampf(ball_dist / 3000.0f, 0.0f, 1.0f);

    return need * 0.6f * safe;
}

static float score_rotate(const MatchState& m, const CarState& car, float sign) {
    float our_goal_y = -sign * 5120.0f;
    float car_to_goal = absf(car.position.y - our_goal_y);
    float ball_to_goal = absf(m.ball.position.y - our_goal_y);

    // Rotate if we're further from our goal than the ball
    float out_of_position = 0.0f;
    if (car_to_goal > ball_to_goal + 1000.0f) {
        out_of_position = clampf((car_to_goal - ball_to_goal) / 5000.0f, 0.0f, 1.0f);
    }

    // Don't rotate if ball is in our half heading away
    float ball_heading_away = m.ball.velocity.y * sign;
    if (ball_heading_away > 1000.0f) out_of_position *= 0.3f;

    return out_of_position * 0.5f;
}

static float score_shadow(const MatchState& m, const CarState& car, float sign) {
    // Shadow: stay between ball and our goal, matching ball's X
    float our_goal_y = -sign * 5120.0f;
    float ball_to_goal = absf(m.ball.position.y - our_goal_y);

    // Good when ball is in opponent's half and we're not closest
    float ball_in_opp = clampf(m.ball.position.y * sign / 5120.0f, 0.0f, 1.0f);
    float ball_speed = len3v(m.ball.velocity);
    float danger = clampf(ball_speed / 3000.0f, 0.0f, 1.0f);

    return ball_in_opp * 0.4f + danger * 0.2f;
}

static float score_demo(const MatchState& m, const CarState& car, float sign) {
    // Look for opponent near our goal with low boost
    // Simple heuristic — real implementation would read opponent boost
    float best = 0.0f;

    for (int i = 0; i < m.car_count; i++) {
        if (i == m.local_car_idx) continue; // skip self

        const CarState& opp = m.cars[i];
        // Is this car on the opposing team? (heuristic: opposite Y half at start)
        // Without team data, skip demo scoring
        // TODO: team detection from UE3 PRI
    }

    return best * 0.3f; // demos are low priority in utility
}

static float score_aerial(const MatchState& m, const physics::InterceptResult& intercept,
                            const CarState& car) {
    if (!intercept.valid) return 0.0f;
    if (intercept.position.z < 300.0f) return 0.0f; // not an aerial
    if (car.boost_amount < 0.2f) return 0.0f; // need boost for aerials

    float height_score = clampf((intercept.position.z - 300.0f) / 1500.0f, 0.0f, 1.0f);
    float time_score = 1.0f - clampf(intercept.time / 2.5f, 0.0f, 1.0f);
    float boost_ok = clampf(car.boost_amount / 0.5f, 0.0f, 1.0f);

    return height_score * 0.3f + time_score * 0.4f + boost_ok * 0.3f;
}

static float score_kickoff(const MatchState& m) {
    // Ball at center with no velocity = kickoff
    if (absf(m.ball.position.x) < 10.0f &&
        absf(m.ball.position.y) < 10.0f &&
        absf(m.ball.velocity.x) < 10.0f &&
        absf(m.ball.velocity.y) < 10.0f) {
        return 1.0f; // always do kickoff
    }
    return 0.0f;
}

// ---- Main planner -------------------------------------------------------

PlanResult plan(const MatchState& match, const KyasConfig& cfg) {
    PlanResult result = {};
    result.best_action = Action::NONE;
    result.best_score = 0.0f;

    if (match.local_car_idx < 0 || match.local_car_idx >= match.car_count)
        return result;

    const CarState& car = match.cars[match.local_car_idx];
    float sign = team_sign(match);
    float spd = len3v(car.velocity);

    // ---- Ball prediction ----
    physics::SimBall sim_ball;
    sim_ball.pos = match.ball.position;
    sim_ball.vel = match.ball.velocity;
    sim_ball.ang_vel = {}; // angular velocity not critical for prediction

    physics::BallPrediction pred;
    physics::predict_ball(sim_ball, 3.0f, pred);

    // ---- Find intercepts ----
    physics::InterceptResult ground_intercept = physics::find_intercept(
        pred, car.position, spd, car.boost_amount, false);

    physics::InterceptResult aerial_intercept = physics::find_intercept(
        pred, car.position, spd, car.boost_amount, true);

    // ---- Score all actions ----
    float aggression = cfg.bot_aggression; // 0–1

    ActionScore* s = result.scores;
    s[(int)Action::CHASE_BALL] = {Action::CHASE_BALL,
        score_chase(match, ground_intercept, sign) * (0.5f + aggression * 0.5f)};
    s[(int)Action::SHOOT] = {Action::SHOOT,
        score_shoot(match, ground_intercept, sign) * (0.6f + aggression * 0.4f)};
    s[(int)Action::CLEAR] = {Action::CLEAR,
        score_clear(match, ground_intercept, sign, car) * (1.2f - aggression * 0.4f)};
    s[(int)Action::GET_BOOST] = {Action::GET_BOOST,
        score_get_boost(car, match, sign)};
    s[(int)Action::ROTATE_BACK] = {Action::ROTATE_BACK,
        score_rotate(match, car, sign) * (1.0f - aggression * 0.3f)};
    s[(int)Action::SHADOW] = {Action::SHADOW,
        score_shadow(match, car, sign) * (0.8f - aggression * 0.3f)};
    s[(int)Action::DEMO] = {Action::DEMO,
        score_demo(match, car, sign) * aggression};
    s[(int)Action::AERIAL] = {Action::AERIAL,
        cfg.bot_aerial ? score_aerial(match, aerial_intercept, car) * aggression : 0.0f};
    s[(int)Action::KICKOFF] = {Action::KICKOFF,
        score_kickoff(match)};
    s[(int)Action::NONE] = {Action::NONE, 0.0f};

    // ---- Pick best ----
    for (int i = 0; i < (int)Action::COUNT; i++) {
        if (s[i].score > result.best_score) {
            result.best_score = s[i].score;
            result.best_action = s[i].action;
        }
    }

    // ---- Set target based on chosen action ----
    float goal_y = sign * 5120.0f;
    float our_goal_y = -sign * 5120.0f;

    switch (result.best_action) {
    case Action::KICKOFF:
    case Action::CHASE_BALL:
        if (ground_intercept.valid) {
            result.target_pos = ground_intercept.position;
        } else {
            result.target_pos = match.ball.position;
        }
        result.use_boost = true;
        break;

    case Action::SHOOT:
        if (ground_intercept.valid) {
            // Position behind ball relative to goal
            float dx = 0.0f - ground_intercept.position.x;
            float dy = goal_y - ground_intercept.position.y;
            float d = len2(dx, dy);
            if (d < 1.0f) d = 1.0f;
            float offset = 185.0f; // ball radius * 2
            result.target_pos.x = ground_intercept.position.x - (dx / d) * offset;
            result.target_pos.y = ground_intercept.position.y - (dy / d) * offset;
            result.target_pos.z = ground_intercept.position.z;
            result.target_aim = {dx / d, dy / d, 0};
            result.use_dodge = true;
            result.dodge_direction = 0.0f; // front flip
        } else {
            result.target_pos = match.ball.position;
        }
        result.use_boost = true;
        break;

    case Action::CLEAR:
        if (ground_intercept.valid) {
            // Hit ball away from our goal — aim toward opponent side
            float dx = 0.0f - ground_intercept.position.x;
            float dy = goal_y - ground_intercept.position.y;
            float d = len2(dx, dy);
            if (d < 1.0f) d = 1.0f;
            float offset = 185.0f;
            result.target_pos.x = ground_intercept.position.x - (dx / d) * offset;
            result.target_pos.y = ground_intercept.position.y - (dy / d) * offset;
            result.target_pos.z = ground_intercept.position.z;
            result.use_dodge = true;
        } else {
            result.target_pos = match.ball.position;
        }
        result.use_boost = true;
        break;

    case Action::GET_BOOST: {
        int pad = nearest_pad(car.position);
        result.target_pos = BIG_PADS[pad];
        result.use_boost = false;
        break;
    }

    case Action::ROTATE_BACK:
        result.target_pos = {0, our_goal_y + sign * 1500.0f, 0};
        result.use_boost = (spd < 1400.0f);
        break;

    case Action::SHADOW:
        result.target_pos = {
            match.ball.position.x * 0.8f,
            our_goal_y + sign * 2500.0f,
            0
        };
        result.use_boost = false;
        break;

    case Action::AERIAL:
        if (aerial_intercept.valid) {
            result.target_pos = aerial_intercept.position;
            result.use_boost = true;
        }
        break;

    default:
        result.target_pos = match.ball.position;
        break;
    }

    return result;
}

// ---- Execute: convert plan → BotInput -----------------------------------

BotInput execute_plan(const PlanResult& plan, const CarState& car, float dt) {
    BotInput out = {};

    float ang = angle_to(car.position, car.rotation.yaw, plan.target_pos);

    out.steer = clampf(ang * 2.5f, -1.0f, 1.0f);
    out.throttle = 1.0f;

    // Boost when facing target and speed allows
    float spd = len3v(car.velocity);
    if (plan.use_boost && absf(ang) < 0.3f && spd < 2200.0f) {
        out.boost = (car.boost_amount > 0.01f);
    }

    // Reverse if target is behind us and close
    if (absf(ang) > 2.0f) {
        float dist = len2(plan.target_pos.x - car.position.x,
                          plan.target_pos.y - car.position.y);
        if (dist < 500.0f) {
            out.throttle = -1.0f;
            out.steer = -out.steer;
        }
    }

    // Aerial: pitch up and boost
    if (plan.best_action == Action::AERIAL && plan.target_pos.z > 300.0f) {
        out.pitch = -0.8f;
        out.boost = true;
        if (car.position.z < 50.0f) {
            out.jump = true; // launch
        }
    }

    // Dodge when close to ball for shots/clears
    if (plan.use_dodge) {
        float dist = len2(plan.target_pos.x - car.position.x,
                          plan.target_pos.y - car.position.y);
        if (dist < 400.0f && absf(ang) < 0.4f && car.position.z < 50.0f) {
            out.jump = true;
            out.pitch = -1.0f; // front flip
        }
    }

    return out;
}

} // namespace kyas::planner
