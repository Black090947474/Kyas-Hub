// ============================================================================
//  Kyas Hub — Entry Point
//  GoldHEN SPRX plugin: module_start / module_stop
// ============================================================================

#include "kyas.h"
#include "hooks.h"
#include "memory.h"
#include "aerial.h"
#include "mechanics.h"
#include "datalog.h"
#include <orbis/libkernel.h>
#include <orbis/SystemService.h>

// ---- Global state --------------------------------------------------------
namespace kyas {
    MatchState          g_match{};
    KyasConfig          g_config{};
    std::atomic<bool>   g_running{false};
    std::atomic<bool>   g_menu_open{false};
}

// ---- Worker thread: UE3 reflection + bot tick ----------------------------
static ScePthread g_worker_thread;

static void* worker_main(void* /*arg*/) {
    // Wait for game to settle
    sceKernelUsleep(3'000'000); // 3 seconds

    // Initialize UE3 engine reflection
    kyas::ue3::init();

    while (kyas::g_running.load()) {
        // 1. Update game state from UE3
        kyas::ue3::tick();

        // 2. Run bot (tick handles enable check + match state)
        {
            float dt = kyas::g_match.is_match_live ? (1.0f / 120.0f) : (1.0f / 20.0f);
            kyas::bot::tick(dt);
        }

        // 3. Data logger (rate-limited internally)
        kyas::datalog::tick();

        // ~120 Hz tick rate when match is live, slower otherwise
        uint32_t sleep_us = kyas::g_match.is_match_live ? 8000 : 50000;
        sceKernelUsleep(sleep_us);
    }

    kyas::ue3::shutdown();
    return nullptr;
}

// ---- Notification helper -------------------------------------------------
static void notify(const char* msg) {
    OrbisNotificationRequest req{};
    req.type = OrbisNotificationRequestType::OrbisNotificationRequestMessage;
    req.useIconImageUri = 0;
    req.targetId = -1;
    snprintf(req.message, sizeof(req.message), "%s", msg);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

// ---- GoldHEN plugin entry ------------------------------------------------
extern "C" int module_start(size_t /*argc*/, const void* /*args*/) {
    // Show load notification
    notify("[Kyas Hub] v" KYAS_VERSION " loaded");

    kyas::g_running.store(true);

    // Initialize subsystems
    kyas::config::init();
    kyas::config::load();
    kyas::pad::init();
    kyas::overlay::init();
    kyas::bot::init();
    kyas::menu::init();
    kyas::features::init();
    kyas::datalog::init();

    // Start worker thread for UE3 reflection + bot logic
    scePthreadCreate(&g_worker_thread, nullptr, worker_main, nullptr, "KyasWorker");

    notify("[Kyas Hub] Ready — L3+R3 to open menu");
    return 0;
}

extern "C" int module_stop(size_t /*argc*/, const void* /*args*/) {
    notify("[Kyas Hub] Unloading...");

    kyas::g_running.store(false);

    // Wait for worker thread
    scePthreadJoin(g_worker_thread, nullptr);

    // Shutdown in reverse order
    kyas::datalog::shutdown();
    kyas::features::shutdown();
    kyas::menu::shutdown();
    kyas::bot::shutdown();
    kyas::overlay::shutdown();
    kyas::pad::shutdown();

    // Remove all hooks last
    kyas::hooks::remove_all();

    kyas::config::save();

    notify("[Kyas Hub] Unloaded cleanly");
    return 0;
}
