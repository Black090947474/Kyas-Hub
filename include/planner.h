// ============================================================================
//  Kyas Hub — Utility-Based Decision Planner
//  Scores every possible action and picks the best one each tick.
//
//  Actions:
//    CHASE_BALL    — drive at the ball's predicted intercept point
//    SHOOT         — position behind ball, aim at goal, dodge into it
//    CLEAR         — hit ball away from our goal (defensive)
//    GET_BOOST     — drive to nearest available big boost pad
//    ROTATE_BACK   — return to defensive position
//    SHADOW        — shadow the ball from defensive side
//    DEMO          — drive at an opponent to demolish them
//    AERIAL        — fly to meet the ball in the air
//    KICKOFF       — boost straight to ball at round start
//
//  Each action's score is computed from match state. Highest wins.
//  Scores are 0.0–1.0, multiplied by per-action weight from config.
// ============================================================================

#pragma once
#include "kyas.h"
#include "physics.h"

namespace kyas::planner {

// ---- Action enum --------------------------------------------------------

enum class Action : int {
    NONE = 0,
    CHASE_BALL,
    SHOOT,
    CLEAR,
    GET_BOOST,
    ROTATE_BACK,
    SHADOW,
    DEMO,
    AERIAL,
    KICKOFF,
    COUNT
};

// ---- Score breakdown (for debug/HUD) ------------------------------------

struct ActionScore {
    Action action;
    float  score;
};

struct PlanResult {
    Action      best_action;
    float       best_score;
    Vec3        target_pos;      // where to drive/fly
    Vec3        target_aim;      // direction to face at arrival
    bool        use_boost;
    bool        use_dodge;
    float       dodge_direction; // angle for dodge (0 = front flip)

    // All scores for debug display
    ActionScore scores[(int)Action::COUNT];
};

// ---- API ----------------------------------------------------------------

// Run the planner for one tick. Uses physics prediction internally.
PlanResult plan(const MatchState& match, const KyasConfig& cfg);

// Signed angle from the heading `yaw` to a point, radians, positive = right.
float angle_to(const Vec3& from, float yaw, const Vec3& to);

// Convert a plan result into bot input (steer, throttle, etc.)
BotInput execute_plan(const PlanResult& plan, const CarState& car, float dt);

} // namespace kyas::planner
