#include "predict.h"
#include <initializer_list>

namespace kyas::predict {

static Frame s_frames[FRAMES];

static constexpr float R = 91.25f, GRAVITY = -650.0f, DRAG = 0.03f;

// Bounce with friction and spin on a plane with inward normal n.
static void bounce(Vec3 &v, Vec3 &w, const Vec3 &n) {
    const float into = v.dot(n);
    if (into >= 0.0f) return;
    const Vec3 perp = n * into, para = v - perp;
    const Vec3 slip = para + n.cross(w) * R;             // contact point velocity along the surface
    const float s = slip.length();
    Vec3 change{};
    if (s > 1.0f) {
        const float ratio = -into / s * 2.0f;
        change = slip * (-(ratio < 1.0f ? ratio : 1.0f) * 0.285f);
    }
    v = para + change - perp * 0.6f;
    w = w + change.cross(n) * 0.0003f * R;
}

void run(const BallState &ball) {
    Vec3 p = ball.position, v = ball.velocity, w = ball.angular_velocity;
    if (w.length() > 6.1f) w = {};                       // not in rad/s: ignore the spin
    const float diag = 0.70710678f;
    for (int i = 0; i < FRAMES; i++) {
        v = v * (1.0f - DRAG * STEP);
        v.z += GRAVITY * STEP;
        p = p + v * STEP;
        auto plane = [&](const Vec3 &n, float d) {       // inside: n * p + d >= R
            const float gap = p.dot(n) + d - R;
            if (gap < 0.0f) {
                p = p - n * gap;
                bounce(v, w, n);
            }
        };
        plane({0, 0, 1}, 0);
        plane({0, 0, -1}, 2044);
        plane({1, 0, 0}, 4096);
        plane({-1, 0, 0}, 4096);
        for (float sx : {1.0f, -1.0f})
            for (float sy : {1.0f, -1.0f}) plane({-sx * diag, -sy * diag, 0}, 8064 * diag);
        const bool mouth = fabsf(p.x) < GOAL_X - R * 0.5f && p.z < GOAL_Z - R * 0.5f;
        if (!mouth && fabsf(p.y) < GOAL_Y + R) {
            plane({0, 1, 0}, GOAL_Y);
            plane({0, -1, 0}, GOAL_Y);
        }
        const float speed = v.length();
        if (speed > 6000.0f) v = v * (6000.0f / speed);
        s_frames[i] = {p, v};
    }
}

const Frame &at(int i) { return s_frames[i < 0 ? 0 : i >= FRAMES ? FRAMES - 1 : i]; }

int goal_frame(float side) {
    for (int i = 0; i < FRAMES; i++)
        if (s_frames[i].pos.y * side > GOAL_Y + R) return i;
    return -1;
}

} // namespace kyas::predict
