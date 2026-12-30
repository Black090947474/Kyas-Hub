// GoldHEN plugin entry and worker thread.
#include "kyas.h"
#include "datalog.h"
#include "platform.h"
#include <cstdio>
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>

#define PUBLIC extern "C" __attribute__((visibility("default")))
#define HIDDEN extern "C" __attribute__((visibility("hidden")))

PUBLIC const char *g_pluginName;
PUBLIC const char *g_pluginDesc;
PUBLIC const char *g_pluginAuth;
PUBLIC uint32_t    g_pluginVersion;
const char *g_pluginName    = "Kyas Hub";
const char *g_pluginDesc    = "Rocket League bot";
const char *g_pluginAuth    = "Black090947474";
uint32_t    g_pluginVersion = 0x00000300;

namespace kyas {
MatchState        g_match{};
KyasConfig        g_config{};
std::atomic<bool> g_running{false}, g_menu_open{false}, g_quick_toggle{false};
}
using namespace kyas;

static OrbisPthread s_thread;
static bool         s_started;

static constexpr uint64_t BOOT_US = 10000000;      // let the game open its controller first
static constexpr uint64_t GIVE_UP_US = 120000000;  // time to recognise Rocket League

static void write_status() {
    static char b[32768];
    size_t n = (size_t)snprintf(b, sizeof(b), "Kyas Hub v" KYAS_VERSION "\n");
    n += plat_report(b + n, sizeof(b) - n);
    n += ue3::report(b + n, sizeof(b) - n);
    plat_write_file(KYAS_DATA_DIR "status.txt", b, n, 0);
}

static int find_pad() {
    int32_t user = -1;
    return sceUserServiceGetInitialUser(&user) == 0 ? scePadGetHandle(user, 0, 0) : -1; // never open it ourselves
}

static void *worker(void *) {
    const uint64_t begin = plat_now_us();
    bool module = false, known = false;

    // The game registers its display buffers once, early in boot.
    while (g_running.load() && plat_now_us() - begin < BOOT_US) {
        if (!module && (module = plat_resolve_module(0))) known = plat_has_game_strings();
        const bool hooked = known && plat_hook_registration() > 0;
        sceKernelUsleep(hooked ? 100000 : 10000);
    }
    if (!module) module = plat_resolve_module(1);
    if (!g_running.load() || !module) return nullptr;

    sceKernelMkdir("/data/KyasHub", 0777);
    config::init();
    ue3::init();
    bot::init();

    // Without the strings the reflected class Car_TA is the proof.
    while (g_running.load() && !known && plat_now_us() - begin < GIVE_UP_US) {
        ue3::tick();
        known = ue3::ready();
        sceKernelUsleep(500000);
    }
    if (!known) {
        write_status();
        if (g_running.load()) plat_notify("Kyas Hub: Rocket League not recognised, staying off");
        return nullptr;
    }

    OrbisUserServiceInitializeParams up{};
    up.priority = 700;                 // lowest; harmless if the game already did this
    sceUserServiceInitialize(&up);
    scePadInit();
    plat_notify("Kyas Hub v" KYAS_VERSION "\nL3+R3: menu   L3+Up: bot on/off");

    int      pad = -1, tries = 0, last_rev = menu::revision.load();
    uint64_t next_try = 0, last = plat_now_us(), next_status = last + 5000000, open_since = 0, notify_at = 0;
    bool     was_ready = false, was_open = false;
    const char *told = nullptr;
    uint64_t    idle_since = 0;
    char     text[256];

    while (g_running.load()) {
        const uint64_t now = plat_now_us();
        float dt = (float)(now - last) * 1e-6f;
        last = now;
        if (dt > 0.05f) dt = 0.05f;

        if (pad < 0) plat_set_pad(pad = find_pad());
        if (tries < 12 && now >= next_try) { // imports can be bound late
            plat_install();
            next_try = now + 1000000ull * (uint64_t)++tries;
        }

        ue3::tick();
        if (ue3::ready() && !was_ready) {
            was_ready = true;
            plat_notify("Kyas Hub: game data found");
        }
        bot::tick(dt);
        datalog::tick();

        if (g_quick_toggle.exchange(false))
            plat_notify(g_config.bot_enabled ? "Kyas Hub: bot ON" : "Kyas Hub: bot OFF");

        // Say once why nothing happens, after the same reason held for four seconds.
        const char *why = g_config.bot_enabled && !g_menu_open.load() && !pad::human_active() ? bot::idle_reason() : nullptr;
        if (!why) {
            idle_since = now;
            if (!g_config.bot_enabled) told = nullptr;
        } else if (why != told && now - idle_since > 4000000) {
            told = why;
            snprintf(text, sizeof(text), "Kyas Hub: bot is waiting\n%s", why);
            plat_notify(text);
        }

        const bool open = g_menu_open.load();
        if (open && !was_open) open_since = now;
        if (!open && was_open) config::save();
        was_open = open;
        // Notifications replace the menu while nothing is being drawn.
        const int rev = menu::revision.load();
        if (rev != last_rev) {
            last_rev = rev;
            notify_at = now + 400000;
        }
        if (notify_at && now >= notify_at) {
            const uint64_t drawn = plat_last_draw_us();
            const bool visible = drawn && now - drawn < 1000000;
            if (!open || visible) {
                notify_at = 0;
            } else if (now - open_since > 1000000) {
                notify_at = 0;
                menu::row_text(text, sizeof(text));
                plat_notify(text);
            }
        }
        if (now >= next_status) {
            next_status = now + 15000000;
            write_status();
        }
        sceKernelUsleep(g_match.is_match_live ? 8000 : 50000);
    }
    bot::shutdown();
    return nullptr;
}

PUBLIC int32_t plugin_load(int32_t, const char **) {
    g_running.store(true);
    plat_set_running(1);
    OrbisPthreadAttr attr;
    const bool big = scePthreadAttrInit(&attr) == 0 && scePthreadAttrSetstacksize(&attr, 512 * 1024) == 0;
    if (scePthreadCreate(&s_thread, big ? &attr : nullptr, (void *)worker, nullptr, "kyas") != 0) {
        g_running.store(false);
        plat_set_running(0);
        return -1;
    }
    s_started = true;
    return 0;
}

PUBLIC int32_t plugin_unload(int32_t, const char **) {
    g_running.store(false);
    plat_set_running(0);
    if (s_started) scePthreadJoin(s_thread, nullptr);
    s_started = false;
    plat_remove();
    return 0;
}

HIDDEN int module_start(size_t, const void *) { return 0; }
HIDDEN int module_stop(size_t, const void *)  { return 0; }
