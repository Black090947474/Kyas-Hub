// Ball prediction with the arena as planes: floor, ceiling, walls, 45 degree corners, goals.
#pragma once
#include "kyas.h"

namespace kyas::predict {

constexpr float STEP = 1.0f / 60.0f;
constexpr int   FRAMES = 300;            // five seconds
constexpr float GOAL_Y = 5120.0f, GOAL_X = 893.0f, GOAL_Z = 643.0f;

struct Frame { Vec3 pos, vel; };

void         run(const BallState &ball);
const Frame &at(int i);                  // i is clamped
int          goal_frame(float side);     // first frame inside the goal at y = side * 5120, or -1

} // namespace kyas::predict
