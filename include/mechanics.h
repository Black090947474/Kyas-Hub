// ============================================================================
//  Kyas Hub — Advanced Mechanics Module
//
//  Implements specific Rocket League techniques:
//    - Speed Flip: diagonal dodge cancel for maximum acceleration from stops
//    - Wave Dash: landing dodge for instant boost of speed
//    - Air Dribble: ball control sequence (carry on car roof → pop → follow)
//    - Flip Reset: detect all 4 wheels touching ball → regain dodge
//
//  Each mechanic has:
//    - begin() to start
//    - tick() returning BotInput for one frame
//    - is_active() / abort() for state management
//    - Precondition checks (speed, position, boost, grounded state)
// ============================================================================

#pragma once
#include "kyas.h"

namespace kyas::mechanics {

// ---- Mechanic state machine phases --------------------------------------

enum class FlipPhase : int {
    IDLE = 0,
    JUMP,         // first jump (hold)
    WAIT,         // brief wait after jump release
    DODGE,        // diagonal dodge input
    CANCEL,       // pitch-cancel the dodge
    DONE
};

enum class WaveDashPhase : int {
    IDLE = 0,
    PRE_JUMP,     // about to land — tilt nose down
    JUMP,         // jump right before landing
    DODGE,        // dodge into ground
    DONE
};

enum class AirDribPhase : int {
    IDLE = 0,
    POP,          // soft touch to get ball above car
    FOLLOW,       // match ball trajectory, light touches
    DONE
};

// ---- State structs ------------------------------------------------------

struct SpeedFlipState {
    bool      active;
    FlipPhase phase;
    float     timer;
    float     direction;  // -1 left, +1 right diagonal
};

struct WaveDashState {
    bool          active;
    WaveDashPhase phase;
    float         timer;
};

struct AirDribbleState {
    bool         active;
    AirDribPhase phase;
    float        timer;
    Vec3         target;      // where we want the ball to go
    int          touch_count;
};

struct FlipResetState {
    bool  active;
    bool  has_reset;     // flip reset detected (all 4 wheels touched ball)
    float timer;
};

// ---- API ----------------------------------------------------------------

void init();

// Speed Flip — maximum-speed diagonal dodge cancel from low speed / standstill
// direction: -1.0 for left diagonal, +1.0 for right diagonal
bool can_speed_flip(const CarState& car); // grounded, low speed
void begin_speed_flip(float direction);
void begin_front_dodge();                 // same sequence, straight and without the cancel
BotInput tick_speed_flip(const CarState& car, float dt);
bool speed_flip_active();
void abort_speed_flip();

// Wave Dash — landing dodge for instant speed gain
bool can_wave_dash(const CarState& car); // in air, near ground, moving forward
void begin_wave_dash();
BotInput tick_wave_dash(const CarState& car, float dt);
bool wave_dash_active();
void abort_wave_dash();

// Air Dribble — carry ball on car through the air
bool can_air_dribble(const CarState& car, const BallState& ball); // ball above car, both airborne
void begin_air_dribble(const Vec3& target);
BotInput tick_air_dribble(const CarState& car, const BallState& ball, float dt);
bool air_dribble_active();
void abort_air_dribble();

// Flip Reset — detect when all 4 wheels touch ball → regain dodge
// This is a detection + reaction module. Call detect_flip_reset() each frame.
// When it returns true, the car has regained its dodge — act accordingly.
void begin_flip_reset_watch();
bool detect_flip_reset(const CarState& car, const BallState& ball, float dt);
bool has_flip_reset();
void clear_flip_reset();
bool flip_reset_watch_active();
void abort_flip_reset();

} // namespace kyas::mechanics
