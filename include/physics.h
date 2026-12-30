// ============================================================================
//  Kyas Hub — Ball Physics Simulator
//  Deterministic prediction of ball trajectory in Rocket League.
//
//  RL physics constants sourced from RLBot community research:
//    - Gravity: -650 uu/s²
//    - Ball radius: 92.75 uu
//    - Ball mass: 30 (arbitrary units, matters for bounce)
//    - Air drag: velocity *= (1 - drag * dt) per tick
//    - Restitution: ~0.6 off walls/floor
//    - Friction: ~0.35 on surface contact
//    - Max ball speed: 6000 uu/s
//
//  The simulator steps forward in fixed 1/120s ticks matching RL's
//  internal physics rate. Each step: integrate velocity, apply gravity,
//  check arena collisions, apply bounce/friction.
//
//  Arena geometry: a rounded box (stadium shape).
//    - Floor: Z = 0
//    - Ceiling: Z ≈ 2044
//    - Side walls: X ≈ ±4096
//    - Back walls: Y ≈ ±5120
//    - Corners and edges are curved (approximated)
//    - Goals: rectangular cutouts at ±Y, width ~1786, height ~642.775
// ============================================================================

#pragma once
#include "kyas.h"

namespace kyas::physics {

// ---- Constants ----------------------------------------------------------

static constexpr float GRAVITY       = -650.0f;     // uu/s², Z-down
static constexpr float BALL_RADIUS   = 92.75f;
static constexpr float BALL_MAX_SPEED = 6000.0f;
static constexpr float BALL_DRAG     = 0.0305f;     // per second (approximate)
static constexpr float RESTITUTION   = 0.6f;        // bounce coefficient
static constexpr float MU_FRICTION   = 0.35f;       // surface friction
static constexpr float PHYS_DT      = 1.0f / 120.0f; // RL physics tick

// Arena bounds
static constexpr float ARENA_X      = 4096.0f;
static constexpr float ARENA_Y      = 5120.0f;
static constexpr float ARENA_Z      = 2044.0f;
static constexpr float GOAL_HALF_W  = 893.0f;       // half goal width
static constexpr float GOAL_HEIGHT  = 642.775f;
static constexpr float GOAL_DEPTH   = 880.0f;
static constexpr float CORNER_R     = 1152.0f;      // corner rounding radius

// ---- Ball state for simulation ------------------------------------------

struct SimBall {
    Vec3 pos;
    Vec3 vel;
    Vec3 ang_vel;  // angular velocity (affects friction, minor)
};

// ---- Prediction result --------------------------------------------------

struct PredictedFrame {
    float time;    // seconds from now
    Vec3  pos;
    Vec3  vel;
};

static constexpr int MAX_PREDICT_FRAMES = 360; // 3 seconds at 120Hz

struct BallPrediction {
    PredictedFrame frames[MAX_PREDICT_FRAMES];
    int            count;
};

// ---- Intercept point for a car ------------------------------------------

struct InterceptResult {
    bool  valid;
    float time;         // seconds until intercept
    Vec3  position;     // where to meet the ball
    Vec3  ball_vel;     // ball velocity at intercept
    float car_distance; // how far the car needs to travel
};

// ---- API ----------------------------------------------------------------

// Predict ball trajectory for `duration` seconds (max 3.0).
// Writes into `out`. Returns number of frames written.
int predict_ball(const SimBall& initial, float duration, BallPrediction& out);

// Find the earliest point where `car_pos` can reach the ball,
// assuming the car drives straight at `max_speed`.
InterceptResult find_intercept(const BallPrediction& pred,
                                const Vec3& car_pos,
                                float car_speed,
                                float car_boost,
                                bool can_aerial);

// Find where the ball will first be below `max_z` (ground-reachable).
// Returns the frame index, or -1 if the ball stays high.
int find_ground_contact(const BallPrediction& pred, float max_z = 200.0f);

// Find where the ball crosses Y = `y_line` (goal-line check).
// Returns frame index or -1.
int find_y_crossing(const BallPrediction& pred, float y_line);

} // namespace kyas::physics
