// ============================================================================
//  Kyas Hub — ImGui Menu System
//  Styled after VantaRL's menu layout: tabbed navigation with sub-pages.
//
//  Toggle: L3+R3 (handled in pad.cpp)
//  Navigation: D-pad/sticks in menu mode
//  Brand: "Kyas Hub" with accent color scheme
// ============================================================================

#include "kyas.h"
#include "datalog.h"
#include <cstdio>

// Forward declare ImGui types we need
namespace ImGui {
    bool Begin(const char*, bool* = nullptr, int = 0);
    void End();
    void Text(const char*, ...);
    void TextColored(const float*, const char*, ...);
    bool Checkbox(const char*, bool*);
    bool SliderFloat(const char*, float*, float, float, const char* = "%.2f", int = 0);
    bool SliderInt(const char*, int*, int, int, const char* = "%d", int = 0);
    bool Button(const char*, const float* = nullptr);
    bool BeginTabBar(const char*, int = 0);
    bool BeginTabItem(const char*, bool* = nullptr, int = 0);
    void EndTabItem();
    void EndTabBar();
    void Separator();
    void SameLine(float = 0, float = -1);
    void Spacing();
    void Dummy(const float*);
    void SetNextWindowPos(const float*, int = 0, const float* = nullptr);
    void SetNextWindowSize(const float*, int = 0);
    void SetNextWindowBgAlpha(float);
    void PushStyleColor(int, const float*);
    void PopStyleColor(int = 1);
    void PushStyleVar(int, float);
    void PushStyleVar(int, const float*);
    void PopStyleVar(int = 1);
    bool Combo(const char*, int*, const char* const*, int, int = -1);
    void Columns(int = 1, const char* = nullptr, bool = true);
    void NextColumn();
    bool InputText(const char*, char*, size_t, int = 0, void* = nullptr, void* = nullptr);
    bool CollapsingHeader(const char*, int = 0);
    void SetCursorPosX(float);
    float GetWindowWidth();
    float GetCursorPosX();
    void TextWrapped(const char*, ...);
    void BulletText(const char*, ...);
    void SetWindowFontScale(float);
}

namespace kyas::menu {

// ---- Menu state ----------------------------------------------------------

static int s_active_tab = 0;
static int s_bot_model_idx = 0;  // 0 = rule-based

// Profile names
static char s_profile_name[32] = "Default";

// Bot model names (rule-based only for now — MODEL.bin format unknown)
static const char* BOT_MODELS[] = {
    "Rule-Based (Built-in)",
};
static constexpr int NUM_BOT_MODELS = 1;

// ---- Brand colors -------------------------------------------------------

static constexpr float COL_ACCENT[4]     = {0.42f, 0.56f, 1.0f, 1.0f}; // soft blue
static constexpr float COL_ACCENT_DIM[4] = {0.32f, 0.42f, 0.78f, 1.0f};
static constexpr float COL_TITLE[4]      = {0.95f, 0.95f, 1.0f, 1.0f};
static constexpr float COL_GREEN[4]      = {0.3f, 1.0f, 0.4f, 1.0f};
static constexpr float COL_RED[4]        = {1.0f, 0.3f, 0.3f, 1.0f};
static constexpr float COL_YELLOW[4]     = {1.0f, 0.9f, 0.3f, 1.0f};
static constexpr float COL_DIM[4]        = {0.6f, 0.6f, 0.65f, 1.0f};

// ---- Draw helpers -------------------------------------------------------

static void draw_header() {
    float w = ImGui::GetWindowWidth();
    ImGui::SetCursorPosX((w - 200.0f) * 0.5f);

    ImGui::PushStyleColor(0 /*ImGuiCol_Text*/, COL_TITLE);
    ImGui::SetWindowFontScale(1.3f);
    ImGui::Text("KYAS HUB");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopStyleColor();

    ImGui::SameLine();
    ImGui::TextColored(COL_DIM, "v" KYAS_VERSION);
    ImGui::Separator();
    ImGui::Spacing();
}

// ---- Tab: Bot Settings --------------------------------------------------

static void draw_tab_bot() {
    ImGui::Checkbox("Bot Enabled", &g_config.bot_enabled);

    if (g_config.bot_enabled) {
        ImGui::TextColored(COL_GREEN, "STATUS: ACTIVE");
    } else {
        ImGui::TextColored(COL_RED, "STATUS: INACTIVE");
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Model selection
    ImGui::Text("Bot Model:");
    ImGui::Combo("##model", &s_bot_model_idx, BOT_MODELS, NUM_BOT_MODELS);

    if (s_bot_model_idx == 0) {
        ImGui::TextColored(COL_DIM, "Using built-in rule-based bot logic.");
        ImGui::TextColored(COL_DIM, "Place MODEL.bin in /data/KyasHub/models/ for neural bot.");
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Bot behavior
    ImGui::Text("Behavior:");
    ImGui::Checkbox("Aerials", &g_config.bot_aerial);
    ImGui::Checkbox("Speed Flip Kickoffs", &g_config.bot_speedflip);

    ImGui::Spacing();

    ImGui::SliderFloat("Aggression", &g_config.bot_aggression, 0.0f, 1.0f);
    ImGui::SliderFloat("Reaction Delay", &g_config.bot_reaction_delay, 0.0f, 0.5f, "%.3fs");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::Text("Advanced:");
    ImGui::Checkbox("Advanced Mechanics", &g_config.bot_advanced_mechanics);
    ImGui::TextColored(COL_DIM, "  Wave Dash, Air Dribble, Flip Reset");

    ImGui::Spacing();
    ImGui::TextColored(COL_DIM,
        "Aggression: 0 = defensive, 1 = full send");
    ImGui::TextColored(COL_DIM,
        "Reaction delay: adds human-like latency (0 = instant)");
}

// ---- Tab: Splitscreen ---------------------------------------------------

static void draw_tab_splitscreen() {
    ImGui::Checkbox("Splitscreen Enabled", &g_config.split_p2_enabled);

    if (g_config.split_p2_enabled) {
        ImGui::TextColored(COL_YELLOW, "Faking second controller via scePad hooks");
        ImGui::TextColored(COL_DIM, "Bot plays as Player 2 in local/private matches.");
    } else {
        ImGui::TextColored(COL_DIM, "Bot controls your car directly.");
    }
}

// ---- Tab: Visuals -------------------------------------------------------

static void draw_tab_visuals() {
    ImGui::Text("Overlay:");
    ImGui::Checkbox("Show HUD", &g_config.hud_visible);
    ImGui::SliderFloat("HUD Opacity", &g_config.hud_alpha, 0.1f, 1.0f);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::Text("Menu:");
    ImGui::SliderFloat("Menu Opacity", &g_config.menu_alpha, 0.3f, 1.0f);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::Text("Performance:");
    ImGui::Checkbox("120 FPS Unlock", &g_config.fps_unlock);
    if (g_config.fps_unlock) {
        ImGui::TextColored(COL_YELLOW, "Requires PS4 Pro + compatible display");
    }
}

// ---- Tab: Item Changer --------------------------------------------------

static void draw_tab_items() {
    ImGui::Checkbox("Item Changer Enabled", &g_config.items_enabled);

    if (g_config.items_enabled) {
        ImGui::TextColored(COL_DIM, "Client-side only. Other players see default items.");

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::Text("Car Body:");
        ImGui::SliderInt("Body ID", &g_config.body_id, 0, 5000);

        ImGui::Text("Decal:");
        ImGui::SliderInt("Decal ID", &g_config.decal_id, 0, 5000);

        ImGui::Text("Wheels:");
        ImGui::SliderInt("Wheel ID", &g_config.wheel_id, 0, 5000);

        ImGui::Text("Boost:");
        ImGui::SliderInt("Boost ID", &g_config.boost_trail_id, 0, 5000);

        ImGui::Text("Topper:");
        ImGui::SliderInt("Topper ID", &g_config.topper_id, 0, 5000);

        ImGui::Text("Antenna:");
        ImGui::SliderInt("Antenna ID", &g_config.antenna_id, 0, 5000);

        ImGui::Text("Trail:");
        ImGui::SliderInt("Trail ID", &g_config.trail_id, 0, 5000);

        ImGui::Text("Goal Explosion:");
        ImGui::SliderInt("GE ID", &g_config.goal_explosion_id, 0, 5000);

        ImGui::Spacing();
        ImGui::TextColored(COL_DIM,
            "Look up item IDs at rl.insider.gg/items");
    }
}

// ---- Tab: Profiles ------------------------------------------------------

static void draw_tab_profiles() {
    ImGui::Text("Active Profile: %d", g_config.active_profile);

    ImGui::Spacing();

    for (int i = 0; i < KYAS_MAX_PROFILES; i++) {
        char label[64];
        snprintf(label, sizeof(label), "Profile %d##prof%d", i, i);

        if (ImGui::Button(label)) {
            g_config.active_profile = i;
            kyas::config::load_profile(i);
        }

        if (i == g_config.active_profile) {
            ImGui::SameLine();
            ImGui::TextColored(COL_GREEN, "<< active");
        }
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (ImGui::Button("Save Current Profile")) {
        kyas::config::save_profile(g_config.active_profile);
    }

    ImGui::SameLine();

    if (ImGui::Button("Reset to Defaults")) {
        kyas::config::reset_defaults();
    }
}

// ---- Tab: Data Log ------------------------------------------------------

static void draw_tab_datalog() {
    ImGui::Checkbox("Data Logging", &g_config.datalog_enabled);

    if (g_config.datalog_enabled) {
        ImGui::TextColored(COL_GREEN, "LOGGING ACTIVE");
        ImGui::TextColored(COL_DIM, "Writing ~2 snapshots/sec during matches");
    } else {
        ImGui::TextColored(COL_DIM, "Enable to record match data for analysis.");
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // File info
    int64_t sz = kyas::datalog::file_size();
    if (sz > 0) {
        if (sz > 1024 * 1024)
            ImGui::Text("Log size: %.1f MiB", (float)sz / (1024.0f * 1024.0f));
        else if (sz > 1024)
            ImGui::Text("Log size: %.1f KiB", (float)sz / 1024.0f);
        else
            ImGui::Text("Log size: %lld bytes", (long long)sz);
    } else {
        ImGui::TextColored(COL_DIM, "No log file yet.");
    }

    ImGui::Spacing();

    ImGui::Text("File: /data/KyasHub/kyas_datalog.txt");
    ImGui::TextColored(COL_DIM, "FTP this file and send to Electus for analysis.");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (ImGui::Button("Dump Snapshot Now")) {
        kyas::datalog::dump_now();
    }
    ImGui::TextColored(COL_DIM, "  Writes one snapshot regardless of toggle.");

    ImGui::Spacing();

    if (ImGui::Button("Clear Log File")) {
        kyas::datalog::clear();
    }
    ImGui::TextColored(COL_DIM, "  Deletes the log and starts fresh.");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::TextColored(COL_ACCENT, "What gets logged:");
    ImGui::BulletText("Ball: position, velocity, angular velocity");
    ImGui::BulletText("All cars: position, velocity, rotation, boost");
    ImGui::BulletText("Flags: on_ground, jump, supersonic, demolished");
    ImGui::BulletText("Camera: location, rotation, FOV");
    ImGui::BulletText("Score, overtime, game time, bot config");
}

// ---- Tab: Info ----------------------------------------------------------

static void draw_tab_info() {
    ImGui::TextColored(COL_TITLE, "Kyas Hub v" KYAS_VERSION);
    ImGui::Spacing();

    ImGui::Text("PS4 Rocket League Bot (GoldHEN SPRX)");
    ImGui::Spacing();

    ImGui::BulletText("Toggle Menu: L3 + R3");
    ImGui::BulletText("Config: /data/GoldHEN/kyas_cfg.bin");
    ImGui::BulletText("Logs: /data/KyasHub/");
    ImGui::Spacing();

    ImGui::Separator();
    ImGui::Spacing();

    ImGui::TextColored(COL_DIM, "Match State:");
    if (g_match.is_match_live) {
        ImGui::TextColored(COL_GREEN, "  In Match%s", g_match.is_overtime ? " (OT)" : "");
        ImGui::Text("  Score: %d - %d", g_match.score_blue, g_match.score_orange);
        ImGui::Text("  Cars: %d / Ball Z: %.0f", g_match.car_count, g_match.ball.position.z);
        ImGui::Text("  Game Time: %.1fs", g_match.game_time);
        if (g_match.local_car_idx >= 0) {
            const auto& lc = g_match.cars[g_match.local_car_idx];
            ImGui::Text("  Local: Team %d / Boost %.0f%%",
                        lc.team_index, lc.boost_amount * 100.0f);
            ImGui::Text("  Pos: %.0f, %.0f, %.0f",
                        lc.position.x, lc.position.y, lc.position.z);
            float spd = sqrtf(lc.velocity.x*lc.velocity.x +
                              lc.velocity.y*lc.velocity.y +
                              lc.velocity.z*lc.velocity.z);
            ImGui::Text("  Speed: %.0f%s", spd, lc.is_supersonic ? " [SS]" : "");
        }
        if (g_match.camera.is_valid)
            ImGui::TextColored(COL_GREEN, "  Camera: OK (FOV %.0f)", g_match.camera.fov);
        else
            ImGui::TextColored(COL_RED, "  Camera: not found");
    } else {
        ImGui::TextColored(COL_RED, "  Not in match");
    }

    ImGui::Spacing();
    ImGui::Text("  UE3 Engine:");
    ImGui::TextColored(COL_DIM, "  GNames/GObjects: runtime scan");
    ImGui::TextColored(COL_DIM, "  Class discovery: runtime probe");
}

// ---- Main draw entry ----------------------------------------------------

void draw() {
    if (!g_menu_open.load()) return;

    float menu_w = 520.0f;
    float menu_h = 480.0f;

    // Center on screen (default 1920x1080)
    float pos_x = (1920.0f - menu_w) * 0.5f;
    float pos_y = (1080.0f - menu_h) * 0.5f;

    float pos[2] = {pos_x, pos_y};
    float size[2] = {menu_w, menu_h};

    ImGui::SetNextWindowPos(pos, 1 /*ImGuiCond_Once*/);
    ImGui::SetNextWindowSize(size, 1 /*ImGuiCond_Once*/);
    ImGui::SetNextWindowBgAlpha(g_config.menu_alpha);

    uint32_t flags = (1 << 5); // NoScrollbar
    if (!ImGui::Begin("Kyas Hub##main", nullptr, flags)) {
        ImGui::End();
        return;
    }

    draw_header();

    if (ImGui::BeginTabBar("##tabs")) {

        if (ImGui::BeginTabItem("Bot")) {
            draw_tab_bot();
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Split")) {
            draw_tab_splitscreen();
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Visuals")) {
            draw_tab_visuals();
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Items")) {
            draw_tab_items();
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Profiles")) {
            draw_tab_profiles();
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Log")) {
            draw_tab_datalog();
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Info")) {
            draw_tab_info();
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    ImGui::End();
}

void init() {
    // Menu starts closed
    g_menu_open.store(false);
}

void shutdown() {
    g_menu_open.store(false);
}

} // namespace kyas::menu
