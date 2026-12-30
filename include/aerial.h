// ============================================================================
//  Kyas Hub — PID-Based Aerial Controller
//  Analytically computed aerial flight path with orientation control.
//
//  Three-axis PID controllers for car orientation:
//    - Pitch PID: nose up/down
//    - Yaw PID: left/right rotation
//    - Roll PID: barrel roll correction
//
//  Boost management: calculates required boost to reach target height
//  at the right time, accounting for gravity.
//
//  Usage:
//    1. Set target with aerial::begin(target_pos, target_time)
//    2. Call aerial::tick(car_state, dt) each frame → returns BotInput
//    3. Controller handles orientation + boost timing
//    4. aerial::is_active() / aerial::abort() for state management
// ============================================================================

#pragma once
#include "kyas.h"

namespace kyas::aerial {

// ---- PID controller (single axis) ---------------------------------------

struct PID {
    float kp, ki, kd;
    float integral;
    float prev_error;
    float output;

    void reset() { integral = 0; prev_error = 0; output = 0; }

    float update(float error, float dt) {
        if (dt < 0.0001f) dt = 0.0001f;

        integral += error * dt;
        // Anti-windup: clamp integral
        float max_i = 2.0f;
        if (integral > max_i) integral = max_i;
        if (integral < -max_i) integral = -max_i;

        float derivative = (error - prev_error) / dt;
        prev_error = error;

        output = kp * error + ki * integral + kd * derivative;
        return output;
    }
};

// ---- Aerial state -------------------------------------------------------

struct AerialState {
    bool  active;
    Vec3  target;
    float target_time;    // seconds from aerial start
    float elapsed;        // time since aerial began
    bool  jumped;         // first jump done
    bool  double_jumped;  // second jump (dodge cancel)
    float jump_timer;

    PID   pitch_pid;
    PID   yaw_pid;
    PID   roll_pid;
};

// ---- API ----------------------------------------------------------------

// Begin an aerial toward `target`, estimated arrival in `time_to_target` seconds.
void begin(const Vec3& target, float time_to_target);

// Tick the aerial controller. Returns input to apply.
BotInput tick(const CarState& car, float dt);

// Is the aerial controller active?
bool is_active();

// Abort the aerial (e.g., ball was hit by someone else).
void abort();

// Initialize PID gains (called once at startup).
void init();

} // namespace kyas::aerial
