// ============================================================================
//  Kyas Hub — Master Header
//  PS4 GoldHEN SPRX Plugin for Rocket League (UE3/Orbis)
// ============================================================================
#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cmath>
#include <atomic>

// ---- PS4 / Orbis forward types -------------------------------------------
using SceKernelModule = int32_t;

// ---- Build info -----------------------------------------------------------
#define KYAS_VERSION       "2.0.0"
#define KYAS_NAME          "Kyas Hub"
#define KYAS_DATA_DIR      "/data/KyasHub/"
#define KYAS_MODEL_DIR     KYAS_DATA_DIR "models/"
#define KYAS_CFG_PATH      "/data/GoldHEN/kyas_cfg.bin"
#define KYAS_PROFILE_FMT   "/data/GoldHEN/kyas_profile_%d.bin"
#define KYAS_MAX_PROFILES  4

// ---- Math ----------------------------------------------------------------
namespace kyas {

struct Vec3 {
    float x, y, z;
    Vec3() : x(0), y(0), z(0) {}
    Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}

    Vec3 operator+(const Vec3& o) const { return {x+o.x, y+o.y, z+o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x-o.x, y-o.y, z-o.z}; }
    Vec3 operator*(float s) const { return {x*s, y*s, z*s}; }
    float dot(const Vec3& o) const { return x*o.x + y*o.y + z*o.z; }
    float length() const { return sqrtf(x*x + y*y + z*z); }
    float length2() const { return x*x + y*y + z*z; }
    Vec3 normalized() const {
        float l = length();
        return l > 1e-6f ? Vec3{x/l, y/l, z/l} : Vec3{};
    }
    Vec3 cross(const Vec3& o) const {
        return {y*o.z - z*o.y, z*o.x - x*o.z, x*o.y - y*o.x};
    }
    bool is_valid() const {
        return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
    }
};

struct Rotator {
    float pitch, yaw, roll;  // degrees or UE3 unreal units — context-dependent
};

struct Quat {
    float x, y, z, w;
};

// 4x4 column-major matrix (matches UE3 FMatrix layout)
struct Mat4 {
    float m[4][4];

    Vec3 transform_point(const Vec3& p) const {
        float w_ = m[0][3]*p.x + m[1][3]*p.y + m[2][3]*p.z + m[3][3];
        if (fabsf(w_) < 1e-6f) return {};
        float inv_w = 1.0f / w_;
        return {
            (m[0][0]*p.x + m[1][0]*p.y + m[2][0]*p.z + m[3][0]) * inv_w,
            (m[0][1]*p.x + m[1][1]*p.y + m[2][1]*p.z + m[3][1]) * inv_w,
            (m[0][2]*p.x + m[1][2]*p.y + m[2][2]*p.z + m[3][2]) * inv_w,
        };
    }
};

// ---- Game State ----------------------------------------------------------

struct BoostPad {
    Vec3  position;
    bool  is_big;        // full (100) vs small (12)
    bool  is_active;     // available to pick up
    float respawn_timer; // seconds until active again
};

struct CarState {
    uintptr_t actor_ptr;      // UObject* in game memory
    Vec3  position;
    Vec3  velocity;
    Rotator rotation;         // pitch/yaw/roll
    Vec3  angular_velocity;
    float boost_amount;       // 0.0 — 1.0 (multiply by 100 for display)
    int   team_index;         // 0 = blue, 1 = orange
    bool  on_ground;
    bool  has_jump;
    bool  has_double_jump;
    bool  is_demolished;
    bool  is_supersonic;
    bool  is_local;           // is this the controlled car
    bool  is_valid;
};

struct BallState {
    Vec3  position;
    Vec3  velocity;
    Vec3  angular_velocity;
    float radius;             // typically 92.75
    bool  is_valid;
};

struct CameraState {
    Vec3    location;
    Rotator rotation;
    float   fov;
    bool    is_valid;
};

struct MatchState {
    CarState  cars[8];        // max 4v4
    int       car_count;
    BallState ball;
    CameraState camera;
    int       local_car_idx;  // index into cars[]
    int       local_team;     // 0 = blue, 1 = orange
    bool      is_match_live;
    float     game_time;      // seconds
    int       score_blue;
    int       score_orange;
    bool      is_overtime;
};

// ---- Bot I/O -------------------------------------------------------------

struct BotInput {
    float throttle;   // -1.0 .. 1.0
    float steer;      // -1.0 .. 1.0
    float pitch;      // -1.0 .. 1.0  (analog stick Y when aerial)
    float yaw;        // -1.0 .. 1.0  (analog stick X when aerial)
    float roll;       // -1.0 .. 1.0  (L1/R1 mapped)
    bool  jump;
    bool  boost;
    bool  handbrake;
    bool  valid;      // set false to pass-through human input
};

// ---- Config / Settings ---------------------------------------------------

struct KyasConfig {
    // General
    bool  menu_visible;
    bool  hud_visible;
    float hud_alpha;

    // Bot
    bool  bot_enabled;
    int   bot_model_index;         // which model slot to use
    float bot_pause_duration;      // seconds after human input touch
    bool  bot_auto_pause;          // pause on any human input
    float bot_aggression;          // 0.0 (passive) — 1.0 (hyper-aggressive)
    float bot_reaction_delay;      // seconds of artificial delay (0 = instant)
    bool  bot_aerial;              // allow aerial attempts
    bool  bot_speedflip;           // allow speed flip on kickoff
    bool  bot_advanced_mechanics;  // wave dash, air dribble, flip reset

    // Splitscreen
    int   split_pad_mask;          // bitmask of pads the bot controls (bit 0 = P1, etc.)
    bool  split_p2_enabled;
    bool  split_p3_enabled;

    // Visual
    float menu_alpha;              // menu window opacity
    bool  fps_unlock;              // 120 Hz mode
    bool  boost_hud;               // show boost amount overlay

    // Item changer (cosmetics)
    bool  items_enabled;
    int   body_id;
    int   decal_id;
    int   wheel_id;
    int   boost_trail_id;
    int   topper_id;
    int   antenna_id;
    int   paint_id;
    int   trail_id;
    int   goal_explosion_id;

    // Data Logger
    bool  datalog_enabled;             // write match snapshots to file

    // Profile
    int   active_profile;

    uint32_t checksum;             // simple validation
};

// ---- Forward declarations for subsystems ---------------------------------
namespace hooks   { void init(); void shutdown(); }
namespace memory  { /* header-only, see memory.h */ }
namespace ue3     { void init(); void shutdown(); void tick(); }
namespace overlay { void init(); void shutdown(); }
namespace pad     { void init(); void shutdown(); void set_bot_input(const BotInput& input); void clear_bot_input(); }
namespace bot     { void init(); void shutdown(); void tick(float dt); }
namespace menu    { void init(); void shutdown(); void draw(); }
namespace config  { void init(); void load(); void save(); void load_profile(int idx); void save_profile(int idx); KyasConfig& get(); }
namespace features  { void init(); void shutdown(); }
namespace physics   { /* see physics.h */ }
namespace planner   { /* see planner.h */ }
namespace aerial    { void init(); }
namespace mechanics { void init(); }
namespace datalog   { void init(); void shutdown(); void tick(); }

// ---- Global state --------------------------------------------------------
extern MatchState    g_match;
extern KyasConfig    g_config;
extern std::atomic<bool> g_running;
extern std::atomic<bool> g_menu_open;

} // namespace kyas
