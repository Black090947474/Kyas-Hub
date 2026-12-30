#include "predict.h"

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

// Distance from the walls seen from above, with the rounded upright edges. n points inwards.
static float wall_distance(float ax, float ay, float &nx, float &ny) {
    static constexpr float EDGE = 874.0f;
    static constexpr struct { float x, y; bool side; } arc[2] = {{3222.0f, 3606.0f, true}, {2582.0f, 4246.0f, false}};
    for (const auto &c : arc) {
        const float dx = ax - c.x, dy = ay - c.y;
        const bool inside = c.side ? dy > 0 && dy < dx : dx > 0 && dx < dy; // between the two walls it joins
        if (!inside) continue;
        const float d = sqrtf(dx * dx + dy * dy);
        if (d < 1.0f) break;
        nx = -dx / d;
        ny = -dy / d;
        return EDGE - d;
    }
    const float side = 4096.0f - ax, back = GOAL_Y - ay, diag = (8064.0f - ax - ay) * 0.70710678f;
    if (diag < side && diag < back) {
        nx = ny = -0.70710678f;
        return diag;
    }
    nx = side < back ? -1.0f : 0.0f;
    ny = side < back ? 0.0f : -1.0f;
    return side < back ? side : back;
}

// Distance to the nearest surface of the arena; floor and ceiling run into the walls in quarter circles.
static float surface(const Vec3 &p, Vec3 &n) {
    const float ax = fabsf(p.x), ay = fabsf(p.y);
    float nx, ny;
    float wall = wall_distance(ax, ay, nx, ny);
    const bool back = ny == -1.0f;
    if ((back || ay > GOAL_Y - 300) && ax < GOAL_X - R * 0.5f && p.z < GOAL_Z - R * 0.5f) wall = 1e6f; // goal mouth
    const float floor = p.z, ceiling = 2044.0f - p.z;
    const float r = floor < ceiling ? (back ? 160.0f : 256.0f) : 512.0f, h = floor < ceiling ? floor : ceiling;
    const Vec3 up = {0, 0, floor < ceiling ? 1.0f : -1.0f};
    const Vec3 in = {p.x < 0 ? -nx : nx, p.y < 0 ? -ny : ny, 0};
    if (wall < r && h < r) {
        const float a = r - wall, b = r - h, d = sqrtf(a * a + b * b);
        n = (in * a + up * b) * (1.0f / (d > 1.0f ? d : 1.0f));
        return r - d;
    }
    n = wall < h ? in : up;
    return wall < h ? wall : h;
}

void run(const BallState &ball) {
    Vec3 p = ball.position, v = ball.velocity, w = ball.angular_velocity;
    if (w.length() > 6.1f) w = {};                       // not in rad/s: ignore the spin
    static constexpr int   SUB = 2;                      // the game computes 120 steps per second
    static constexpr float DT = STEP / SUB;
    for (int i = 0; i < FRAMES; i++) {
        for (int k = 0; k < SUB; k++) {
            v = v * (1.0f - DRAG * DT);
            v.z += GRAVITY * DT;
            p = p + v * DT;
            Vec3 n;
            const float gap = surface(p, n) - R;
            if (gap < 0.0f) {
                p = p - n * gap;
                bounce(v, w, n);
                if (w.length() > 6.0f) w = w * (6.0f / w.length());
            }
        }
        const float speed = v.length();
        if (speed > 6000.0f) v = v * (6000.0f / speed);
        s_frames[i] = {p, v};
    }
}

static int s_skip;
void skip(int frames) { s_skip = frames; }
const Frame &at(int i) {
    i += s_skip;
    return s_frames[i < 0 ? 0 : i >= FRAMES ? FRAMES - 1 : i];
}

int goal_frame(float side) {
    for (int i = 0; i < FRAMES; i++)
        if (s_frames[i].pos.y * side > GOAL_Y + R) return i > s_skip ? i - s_skip : 0;
    return -1;
}

} // namespace kyas::predict
