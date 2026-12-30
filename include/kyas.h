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


// ---- Build info -----------------------------------------------------------
#define KYAS_VERSION       "3.3.0"
#define KYAS_NAME          "Kyas Hub"
#define KYAS_DATA_DIR      "/data/KyasHub/"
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
    float pitch, yaw, roll;  // radians; UE3 axes: X forward, Y right, Z up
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
    bool      event_found;
    bool      is_match_live;
    bool      round_active;   // false during the countdown and replays, if the game tells
    float     game_time;      // seconds
    int       score_blue;
    int       score_orange;
    bool      is_overtime;
};

// ---- Bot I/O -------------------------------------------------------------

struct BotInput {
    float throttle;   // -1.0 .. 1.0
    float steer;      // -1 left .. 1 right, on the ground
    float pitch;      // -1 nose down / forward flip .. 1 nose up
    float yaw;        // -1 left .. 1 right, in the air
    float roll;       // -1 left .. 1 right, sent as Square + left stick
    bool  jump;
    bool  boost;
    bool  handbrake;
    bool  valid;      // set false to pass-through human input
};

// ---- Config / Settings ---------------------------------------------------

struct KyasConfig {
    bool  hud_visible;             // status line in the corner (costs frame rate while drawn)
    int   menu_accent;             // colour index

    bool  bot_enabled;
    bool  bot_auto_pause;          // your own input takes over for bot_pause_duration
    float bot_pause_duration;      // seconds
    float bot_aggression;          // 0.0 - 1.0
    float bot_reaction_delay;      // seconds, 0 = every tick
    bool  bot_aerial;
    bool  bot_speedflip;

    bool  datalog_enabled;
    bool  log_upload;              // send the status by itself while the bot is on; off unless chosen
    int   active_profile;
};

// ---- Subsystems ----------------------------------------------------------
namespace ue3 {
void init(); void tick();
bool ready(); const char *status(); size_t report(char *out, size_t size);
}
namespace pad {
void set_bot_input(const BotInput &input); void clear_bot_input();
bool human_active();
BotInput current(); unsigned reads(); unsigned injected();
size_t report(char *out, size_t size);
}
namespace bot  { void init(); void shutdown(); void tick(float dt); const char *action_name();
float reaction_time();                          // measured delay of the controls, seconds
const char *idle_reason();                      // why it is not driving, or nullptr
}
namespace menu {
void input(uint32_t pressed, uint32_t held, uint64_t now_us);
void row_text(char *out, size_t size);          // current row, for the notification fallback
extern std::atomic<int> revision;               // changes with every menu action
}
namespace config {
void init(); bool load(); bool save(); void reset_defaults();
bool load_profile(int idx); bool save_profile(int idx);
}

// ---- Global state --------------------------------------------------------
extern MatchState    g_match;
extern KyasConfig    g_config;
extern std::atomic<bool> g_running;
extern std::atomic<bool> g_menu_open;
extern std::atomic<bool> g_quick_toggle;   // the bot was switched without the menu

} // namespace kyas
