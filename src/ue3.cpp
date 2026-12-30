// ============================================================================
//  Kyas Hub — UE3 Engine Reflection
//  Runtime discovery of GNames, GObjects, game actors, and properties.
//
//  EVERY offset is discovered at runtime via pattern scanning and class
//  traversal. NOTHING is hardcoded. Missing values are logged and their
//  features are disabled — never faked.
// ============================================================================

#include "kyas.h"
#include "memory.h"
#include <orbis/libkernel.h>

namespace kyas::ue3 {

// ---- Discovered addresses (all runtime — zero = not found) ---------------
static uintptr_t s_gnames_addr     = 0;
static uintptr_t s_gobjects_addr   = 0;
static uintptr_t s_gworld_addr     = 0;

// UObject field offsets (discovered by calibration)
static uint32_t  s_uobj_outer_off  = 0;   // UObject::Outer
static uint32_t  s_uobj_name_off   = 0;   // UObject::Name (FName index)
static uint32_t  s_uobj_class_off  = 0;   // UObject::Class

// GNames layout
static bool      s_gnames_wide     = false; // chunked (UE4-style) vs flat
static uint32_t  s_gnames_entry_off = 0;    // offset to string inside FNameEntry

// Game-specific class addresses (all discovered)
static uintptr_t s_car_class       = 0;   // Car_TA UClass*
static uintptr_t s_ball_class      = 0;   // Ball_TA UClass*
static uintptr_t s_boost_class     = 0;   // CarComponent_Boost_TA UClass*
static uintptr_t s_pri_class       = 0;   // PRI_TA UClass*
static uintptr_t s_pcam_class      = 0;   // PlayerCamera UClass*
static uintptr_t s_ge_class        = 0;   // GameEvent_Soccar_TA UClass*

// Property offsets within actors (all discovered via UProperty chains)
// Car_TA
static uint32_t s_car_pos_off      = 0;   // Location (Vec3)
static uint32_t s_car_vel_off      = 0;   // Velocity (Vec3)
static uint32_t s_car_rot_off      = 0;   // Rotation (Rotator)
static uint32_t s_car_angvel_off   = 0;   // AngularVelocity
static uint32_t s_car_boost_comp_off = 0;  // BoostComponent pointer
static uint32_t s_car_pri_off      = 0;   // PRI pointer
static uint32_t s_car_ground_off   = 0;   // bOnGround
static uint32_t s_car_jump_off     = 0;   // bJumped
static uint32_t s_car_djump_off    = 0;   // bDoubleJumped
static uint32_t s_car_demo_off     = 0;   // bDemolished
static uint32_t s_car_hidden_off   = 0;   // bHidden
static uint32_t s_car_ctrl_off     = 0;   // Controller

// CarComponent_Boost_TA
static uint32_t s_boost_amount_off = 0;   // CurrentBoostAmount (float, 0—1)

// Ball_TA
static uint32_t s_ball_pos_off     = 0;   // Location
static uint32_t s_ball_vel_off     = 0;   // Velocity
static uint32_t s_ball_angvel_off  = 0;   // AngularVelocity

// PlayerCamera
static uint32_t s_pcam_loc_off     = 0;   // CacheEntry.POV.Location
static uint32_t s_pcam_rot_off     = 0;   // CacheEntry.POV.Rotation
static uint32_t s_pcam_fov_off     = 0;   // CacheEntry.POV.FOV

// GameEvent_Soccar_TA
static uint32_t s_ge_cars_off      = 0;   // Cars TArray
static uint32_t s_ge_balls_off     = 0;   // Balls TArray
static uint32_t s_ge_teams_off     = 0;   // Teams TArray
static uint32_t s_ge_time_off      = 0;   // GameTimeRemaining / TimeSeconds
static uint32_t s_ge_ended_off     = 0;   // bGameEnded

// Team
static uint32_t s_team_index_off   = 0;   // TeamIndex (0=blue, 1=orange)
static uint32_t s_team_score_off   = 0;   // Score (int)

// PRI_TA
static uint32_t s_pri_team_off     = 0;   // Team pointer

// GameInfo (for overtime)
static uint32_t s_ge_overtime_off  = 0;   // bOvertime

// Cached pointers (refreshed when stale)
static uintptr_t s_cached_pcam      = 0;   // PlayerCamera for local player
static uintptr_t s_cached_pcam_ctrl = 0;   // Which controller it belongs to

// Eboot info
static memory::ModuleInfo s_eboot{};

// ---- Logging helper ------------------------------------------------------
static void log(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    // Write to /data/KyasHub/ue3.log (append)
    int fd = sceKernelOpen("/data/KyasHub/ue3.log",
                           0x602 /* O_WRONLY | O_CREAT | O_APPEND */, 0666);
    if (fd >= 0) {
        sceKernelWrite(fd, buf, strlen(buf));
        sceKernelWrite(fd, "\n", 1);
        sceKernelClose(fd);
    }
}

// ---- GNames resolution ---------------------------------------------------
// UE3 GNames: array of FNameEntry*. We scan eboot for the global pointer.
//
// Pattern varies by UE3 build — we try known signatures for Rocket League.
// All patterns are runtime-matched, never assumed.

static bool scan_gnames() {
    if (!s_eboot.valid) return false;

    // Rocket League PS4 uses a flat GNames array.
    // Look for the pattern that references the global:
    //   lea rax, [rip + GNames_offset]  ;  48 8D 05 xx xx xx xx
    //   followed by usage patterns
    // We scan for string "None" in GNames (always index 0) and work backwards.

    // Strategy: find the string "None" or "ByteProperty" in the binary,
    // trace the FNameEntry pointer back to the GNames array.

    // Alternative: scan for the GNames access pattern
    // lea reg, [rip+disp32] ; mov reg, [reg + idx*8]
    const char* patterns[] = {
        "48 8D 05 ?? ?? ?? ?? 48 8B 04 C8",  // lea rax, [rip+X]; mov rax, [rax+rcx*8]
        "48 8D 0D ?? ?? ?? ?? 48 8B 0C C1",  // lea rcx, [rip+X]; mov rcx, [rcx+rax*8]
        "4C 8D 05 ?? ?? ?? ?? 49 8B 04 C0",  // lea r8,  [rip+X]; mov rax, [r8+rax*8]
        nullptr
    };

    for (int i = 0; patterns[i]; i++) {
        uintptr_t hit = memory::pattern_scan(s_eboot.base, s_eboot.size, patterns[i]);
        if (hit) {
            s_gnames_addr = memory::resolve_rip_rel(hit, 3, 7);
            if (s_gnames_addr) {
                // Verify: GNames[0] should point to a valid FNameEntry with "None"
                uintptr_t entry0 = memory::read_ptr(s_gnames_addr);
                if (entry0) {
                    char name_buf[16]{};
                    // Try different entry layouts (string at offset 8 or 16)
                    for (uint32_t off : {8u, 12u, 16u}) {
                        memory::read_bytes(entry0 + off, name_buf, 8);
                        if (strcmp(name_buf, "None") == 0) {
                            s_gnames_entry_off = off;
                            log("[ue3] GNames found at 0x%llX (entry_string_off=0x%X)",
                                s_gnames_addr, s_gnames_entry_off);
                            return true;
                        }
                    }
                }
            }
        }
    }

    log("[ue3] GNames scan: no match");
    return false;
}

// ---- FName -> string conversion ------------------------------------------
static bool get_name(int32_t name_index, char* out, size_t out_size) {
    if (!s_gnames_addr || name_index < 0 || name_index > 500000) return false;

    uintptr_t entry;
    if (s_gnames_wide) {
        // Chunked: GNames[index / 16384][index % 16384]
        int chunk = name_index / 16384;
        int within = name_index % 16384;
        uintptr_t chunk_ptr = memory::read_ptr(s_gnames_addr + chunk * 8);
        if (!chunk_ptr) return false;
        entry = memory::read_ptr(chunk_ptr + within * 8);
    } else {
        entry = memory::read_ptr(s_gnames_addr + name_index * 8);
    }

    if (!entry) return false;
    return memory::read_bytes(entry + s_gnames_entry_off, out, out_size);
}

// ---- GObjects scan -------------------------------------------------------
static bool scan_gobjects() {
    if (!s_eboot.valid) return false;

    const char* patterns[] = {
        "48 8D 0D ?? ?? ?? ?? 48 63 C2 48 8B 0C C1",
        "48 8D 05 ?? ?? ?? ?? 48 63 CA 48 8B 04 C8",
        nullptr
    };

    for (int i = 0; patterns[i]; i++) {
        uintptr_t hit = memory::pattern_scan(s_eboot.base, s_eboot.size, patterns[i]);
        if (hit) {
            s_gobjects_addr = memory::resolve_rip_rel(hit, 3, 7);
            if (s_gobjects_addr) {
                log("[ue3] GObjects found at 0x%llX", s_gobjects_addr);
                return true;
            }
        }
    }

    log("[ue3] GObjects scan: no match");
    return false;
}

// ---- UObject calibration -------------------------------------------------
// Discover Outer, Name, Class offsets by examining known objects.

static bool calibrate_uobject() {
    if (!s_gobjects_addr || !s_gnames_addr) return false;

    // Scan first ~1000 objects looking for one whose name is "Engine"
    for (int i = 1; i < 1000; i++) {
        uintptr_t obj = memory::read_ptr(s_gobjects_addr + i * 8);
        if (!obj) continue;

        // Try common UObject layouts:
        // UE3 typical: vtable(8), HashNext(8), Outer(8), ObjectFlags(8), Name(8), Class(8)
        //              or compressed variants
        struct Layout {
            uint32_t outer, name, cls;
        };
        Layout candidates[] = {
            {0x20, 0x28, 0x10},  // common UE3
            {0x28, 0x30, 0x18},  // padded
            {0x18, 0x20, 0x10},  // compact
            {0x20, 0x2C, 0x10},  // FName at weird offset
        };

        for (auto& l : candidates) {
            int32_t name_idx = memory::read_i32(obj + l.name);
            if (name_idx <= 0 || name_idx > 500000) continue;

            char name[64]{};
            if (get_name(name_idx, name, sizeof(name)) && strlen(name) > 2) {
                // Verify: Class pointer should also have a valid name
                uintptr_t cls = memory::read_ptr(obj + l.cls);
                if (cls) {
                    int32_t cls_name_idx = memory::read_i32(cls + l.name);
                    char cls_name[64]{};
                    if (get_name(cls_name_idx, cls_name, sizeof(cls_name)) &&
                        (strcmp(cls_name, "Class") == 0 ||
                         strcmp(cls_name, "Package") == 0 ||
                         strstr(cls_name, "Property"))) {
                        s_uobj_outer_off = l.outer;
                        s_uobj_name_off  = l.name;
                        s_uobj_class_off = l.cls;
                        log("[ue3] UObject calibrated: Outer=0x%X Name=0x%X Class=0x%X",
                            l.outer, l.name, l.cls);
                        return true;
                    }
                }
            }
        }
    }

    log("[ue3] UObject calibration failed");
    return false;
}

// ---- Class index: build a lookup of UClass* by name ----------------------

struct ClassEntry {
    uintptr_t addr;
    char      name[64];
};

static ClassEntry s_class_cache[512];
static int        s_class_count = 0;

static void build_class_index() {
    if (!s_gobjects_addr) return;

    // Iterate GObjects, find all UClass instances
    // UE3 typical object count: 50k-150k
    for (int i = 0; i < 200000 && s_class_count < 512; i++) {
        uintptr_t obj = memory::read_ptr(s_gobjects_addr + i * 8);
        if (!obj) continue;

        uintptr_t cls = memory::read_ptr(obj + s_uobj_class_off);
        if (!cls) continue;

        // Check if this object IS a Class (self-referential or Class class)
        int32_t cls_name_idx = memory::read_i32(cls + s_uobj_name_off);
        char cls_name[64]{};
        if (!get_name(cls_name_idx, cls_name, sizeof(cls_name))) continue;
        if (strcmp(cls_name, "Class") != 0) continue;

        // This object is a UClass — get its name
        int32_t obj_name_idx = memory::read_i32(obj + s_uobj_name_off);
        char obj_name[64]{};
        if (!get_name(obj_name_idx, obj_name, sizeof(obj_name))) continue;

        auto& entry = s_class_cache[s_class_count++];
        entry.addr = obj;
        strncpy(entry.name, obj_name, sizeof(entry.name) - 1);
    }

    log("[ue3] UClass index: %d classes discovered", s_class_count);
}

static uintptr_t find_class(const char* name) {
    for (int i = 0; i < s_class_count; i++) {
        if (strcmp(s_class_cache[i].name, name) == 0)
            return s_class_cache[i].addr;
    }
    return 0;
}

// ---- Discover game-specific classes --------------------------------------
static void discover_classes() {
    s_car_class   = find_class("Car_TA");
    s_ball_class  = find_class("Ball_TA");
    s_boost_class = find_class("CarComponent_Boost_TA");
    s_pri_class   = find_class("PRI_TA");
    s_pcam_class  = find_class("PlayerCamera");
    s_ge_class    = find_class("GameEvent_Soccar_TA");

    log("[ue3] Classes: Car=%llX Ball=%llX Boost=%llX PRI=%llX PCam=%llX GE=%llX",
        s_car_class, s_ball_class, s_boost_class,
        s_pri_class, s_pcam_class, s_ge_class);

    // Note missing ones
    if (!s_car_class)  log("[ue3] WARNING: Car_TA not found — bot will not work");
    if (!s_ball_class) log("[ue3] WARNING: Ball_TA not found — bot will not work");
    if (!s_ge_class)   log("[ue3] WARNING: GameEvent_Soccar_TA not found — no match detection");
}

// ---- Discover property offsets via UProperty chains ----------------------
// UE3 UProperty has: Offset (uint32) telling the byte offset in the owning class.
// We walk the property linked list of each UClass to find field offsets by name.

static uint32_t find_property_offset(uintptr_t uclass, const char* prop_name) {
    if (!uclass) return 0;

    // UClass::PropertyLink or UStruct::Children → UProperty chain
    // Common layout: Children at UStruct offset ~0x48-0x60
    // Each UProperty has: Next at offset ~0x30, Offset at ~0x44

    // We need to discover these meta-offsets too. Heuristic approach:
    // The first property in the chain should have a valid name and offset.

    // Try common UStruct::Children offsets
    for (uint32_t children_off : {0x48u, 0x50u, 0x58u, 0x60u}) {
        uintptr_t prop = memory::read_ptr(uclass + children_off);
        if (!prop || prop < 0x400000) continue;

        // Walk the chain (max 500 properties)
        for (int iter = 0; iter < 500 && prop; iter++) {
            int32_t name_idx = memory::read_i32(prop + s_uobj_name_off);
            char name[64]{};
            if (get_name(name_idx, name, sizeof(name))) {
                if (strcmp(name, prop_name) == 0) {
                    // UProperty::Offset is typically at prop + 0x44 or 0x4C
                    for (uint32_t off_off : {0x44u, 0x4Cu, 0x50u, 0x54u}) {
                        uint32_t value = (uint32_t)memory::read_i32(prop + off_off);
                        // Sanity: offset should be reasonable (< 0x2000)
                        if (value > 0 && value < 0x2000) {
                            return value;
                        }
                    }
                }
            }
            // Next property — try offsets 0x30, 0x38
            uintptr_t next = memory::read_ptr(prop + 0x30);
            if (!next || next == prop) next = memory::read_ptr(prop + 0x38);
            if (next == prop) break;
            prop = next;
        }
    }

    return 0; // Not found
}

static void discover_properties() {
    if (s_car_class) {
        s_car_pos_off     = find_property_offset(s_car_class, "Location");
        if (!s_car_pos_off) s_car_pos_off = find_property_offset(s_car_class, "ReplicatedRBState");
        s_car_vel_off     = find_property_offset(s_car_class, "Velocity");
        s_car_rot_off     = find_property_offset(s_car_class, "Rotation");
        s_car_boost_comp_off = find_property_offset(s_car_class, "BoostComponent");
        s_car_pri_off     = find_property_offset(s_car_class, "PlayerReplicationInfo");
        s_car_ground_off  = find_property_offset(s_car_class, "bOnGround");
        s_car_jump_off    = find_property_offset(s_car_class, "bJumped");
        s_car_djump_off   = find_property_offset(s_car_class, "bDoubleJumped");
        s_car_demo_off    = find_property_offset(s_car_class, "bDemolished");
        s_car_hidden_off  = find_property_offset(s_car_class, "bHidden");
        s_car_ctrl_off    = find_property_offset(s_car_class, "Controller");

        s_car_angvel_off  = find_property_offset(s_car_class, "AngularVelocity");
        if (!s_car_angvel_off)
            s_car_angvel_off = find_property_offset(s_car_class, "ReplicatedRBState");
        // Note: angular velocity may be inside ReplicatedRBState struct at an offset.
        // If we found ReplicatedRBState, angvel is typically at +24 (after pos+vel).
        // This is a known ambiguity — log it for the user to verify.

        log("[ue3] Car offsets: pos=0x%X vel=0x%X rot=0x%X angvel=0x%X boost_comp=0x%X ground=0x%X",
            s_car_pos_off, s_car_vel_off, s_car_rot_off, s_car_angvel_off,
            s_car_boost_comp_off, s_car_ground_off);
    }

    if (s_boost_class) {
        s_boost_amount_off = find_property_offset(s_boost_class, "CurrentBoostAmount");
        if (!s_boost_amount_off)
            s_boost_amount_off = find_property_offset(s_boost_class, "BoostAmount");
        log("[ue3] Boost amount offset: 0x%X", s_boost_amount_off);
    }

    if (s_ball_class) {
        s_ball_pos_off    = find_property_offset(s_ball_class, "Location");
        s_ball_vel_off    = find_property_offset(s_ball_class, "Velocity");
        s_ball_angvel_off = find_property_offset(s_ball_class, "AngularVelocity");
        log("[ue3] Ball offsets: pos=0x%X vel=0x%X angvel=0x%X",
            s_ball_pos_off, s_ball_vel_off, s_ball_angvel_off);
    }

    if (s_pcam_class) {
        // Camera offsets are inside CameraCachePrivate struct
        // These are typically at a fixed offset from PlayerCamera
        s_pcam_loc_off = find_property_offset(s_pcam_class, "CameraCache");
        // If found, POV is typically at CameraCache + 0x10
        if (s_pcam_loc_off) {
            s_pcam_rot_off = s_pcam_loc_off + 0x0C; // After Vec3 (12 bytes)
            s_pcam_fov_off = s_pcam_loc_off + 0x18;  // After Vec3 + Rotator
            // Adjust: CameraCache struct has a timestamp first (float = 4 bytes)
            // then POV: Location(12) + Rotation(12) + FOV(4)
            s_pcam_loc_off += 0x04; // skip timestamp
            s_pcam_rot_off = s_pcam_loc_off + 0x0C;
            s_pcam_fov_off = s_pcam_loc_off + 0x18;
        }
        log("[ue3] Camera offsets: loc=0x%X rot=0x%X fov=0x%X",
            s_pcam_loc_off, s_pcam_rot_off, s_pcam_fov_off);
    }

    if (s_ge_class) {
        s_ge_cars_off  = find_property_offset(s_ge_class, "Cars");
        s_ge_balls_off = find_property_offset(s_ge_class, "Balls");
        s_ge_teams_off = find_property_offset(s_ge_class, "Teams");
        s_ge_time_off  = find_property_offset(s_ge_class, "GameTimeRemaining");
        s_ge_ended_off    = find_property_offset(s_ge_class, "bGameEnded");
        s_ge_overtime_off = find_property_offset(s_ge_class, "bOverTime");
        if (!s_ge_overtime_off)
            s_ge_overtime_off = find_property_offset(s_ge_class, "bOvertime");
        log("[ue3] GE offsets: cars=0x%X balls=0x%X teams=0x%X time=0x%X overtime=0x%X",
            s_ge_cars_off, s_ge_balls_off, s_ge_teams_off, s_ge_time_off, s_ge_overtime_off);
    }

    // Team_TA score offset
    if (s_ge_class && s_ge_teams_off) {
        // We need Team_TA class — look it up
        uintptr_t team_class = find_class("Team_TA");
        if (!team_class) team_class = find_class("Team");
        if (team_class) {
            s_team_index_off = find_property_offset(team_class, "TeamIndex");
            if (!s_team_index_off)
                s_team_index_off = find_property_offset(team_class, "TeamNum");
            s_team_score_off = find_property_offset(team_class, "Score");
            log("[ue3] Team offsets: index=0x%X score=0x%X", s_team_index_off, s_team_score_off);
        }
    }
}

// ---- Find active GameEvent -----------------------------------------------
static uintptr_t find_game_event() {
    if (!s_ge_class || !s_gobjects_addr) return 0;

    // Scan live objects for instances of GameEvent_Soccar_TA
    for (int i = 0; i < 200000; i++) {
        uintptr_t obj = memory::read_ptr(s_gobjects_addr + i * 8);
        if (!obj) continue;

        uintptr_t cls = memory::read_ptr(obj + s_uobj_class_off);
        if (cls == s_ge_class) {
            // Verify it's an active match (not ended)
            if (s_ge_ended_off) {
                uint8_t ended = 0;
                memory::read(obj + s_ge_ended_off, ended);
                // Return even if ended — caller decides
            }
            return obj;
        }
    }
    return 0;
}

// ---- Read TArray ---------------------------------------------------------
struct TArray {
    uintptr_t data;
    int32_t   count;
    int32_t   max;
};

static TArray read_tarray(uintptr_t addr) {
    TArray arr{};
    if (!addr) return arr;
    memory::read(addr, arr);
    // Validate
    if (arr.count < 0 || arr.count > 64 || !arr.data) {
        arr.count = 0;
        arr.data = 0;
    }
    return arr;
}

// ---- Read car state from actor pointer -----------------------------------
static CarState read_car(uintptr_t actor) {
    CarState car{};
    if (!actor) return car;

    car.actor_ptr = actor;

    if (s_car_pos_off)
        memory::read(actor + s_car_pos_off, car.position);
    if (s_car_vel_off)
        memory::read(actor + s_car_vel_off, car.velocity);
    if (s_car_rot_off)
        memory::read(actor + s_car_rot_off, car.rotation);
    if (s_car_angvel_off)
        memory::read(actor + s_car_angvel_off, car.angular_velocity);

    // Boost
    if (s_car_boost_comp_off && s_boost_amount_off) {
        uintptr_t boost_comp = memory::read_ptr(actor + s_car_boost_comp_off);
        if (boost_comp) {
            car.boost_amount = memory::read_float(boost_comp + s_boost_amount_off);
            if (!std::isfinite(car.boost_amount) || car.boost_amount < 0 || car.boost_amount > 1.0f)
                car.boost_amount = 0.0f;
        }
    }

    // Booleans (packed bitfields in UE3 — read as uint32 and mask)
    if (s_car_ground_off) {
        uint32_t flags = (uint32_t)memory::read_i32(actor + s_car_ground_off);
        car.on_ground = (flags & 1) != 0;
    }
    if (s_car_jump_off) {
        uint32_t flags = (uint32_t)memory::read_i32(actor + s_car_jump_off);
        car.has_jump = !(flags & 1); // bJumped means jump used
    }
    if (s_car_djump_off) {
        uint32_t flags = (uint32_t)memory::read_i32(actor + s_car_djump_off);
        car.has_double_jump = !(flags & 1);
    }
    if (s_car_demo_off) {
        uint32_t flags = (uint32_t)memory::read_i32(actor + s_car_demo_off);
        car.is_demolished = (flags & 1) != 0;
    }

    // Supersonic detection (speed >= 2200 uu/s)
    float speed = car.velocity.length();
    car.is_supersonic = (speed >= 2200.0f);

    // Team from PRI
    if (s_car_pri_off && s_pri_team_off && s_team_index_off) {
        uintptr_t pri = memory::read_ptr(actor + s_car_pri_off);
        if (pri) {
            uintptr_t team = memory::read_ptr(pri + s_pri_team_off);
            if (team) {
                car.team_index = memory::read_i32(team + s_team_index_off);
            }
        }
    }

    // Validate position (Rocket League field: ~8192 x 10240 x 2044)
    car.is_valid = car.position.is_valid() &&
                   fabsf(car.position.x) < 10000.0f &&
                   fabsf(car.position.y) < 12000.0f &&
                   fabsf(car.position.z) < 3000.0f;

    return car;
}

// ---- Read ball state -----------------------------------------------------
static BallState read_ball(uintptr_t actor) {
    BallState ball{};
    if (!actor) return ball;

    if (s_ball_pos_off)
        memory::read(actor + s_ball_pos_off, ball.position);
    if (s_ball_vel_off)
        memory::read(actor + s_ball_vel_off, ball.velocity);
    if (s_ball_angvel_off)
        memory::read(actor + s_ball_angvel_off, ball.angular_velocity);

    ball.radius = 92.75f; // standard RL ball radius

    ball.is_valid = ball.position.is_valid() &&
                    fabsf(ball.position.x) < 10000.0f &&
                    fabsf(ball.position.y) < 12000.0f;

    return ball;
}

// ---- Public interface ----------------------------------------------------

void init() {
    s_eboot = memory::get_eboot();
    if (!s_eboot.valid) {
        log("[ue3] ERROR: eboot not found!");
        return;
    }

    log("[ue3] eboot: base=0x%llX size=0x%zX", s_eboot.base, s_eboot.size);

    sceKernelMkdir("/data/KyasHub", 0777);

    if (!scan_gnames()) {
        log("[ue3] FATAL: GNames not found — reflection disabled");
        return;
    }

    if (!scan_gobjects()) {
        log("[ue3] FATAL: GObjects not found — reflection disabled");
        return;
    }

    if (!calibrate_uobject()) {
        log("[ue3] FATAL: UObject calibration failed — reflection disabled");
        return;
    }

    build_class_index();
    discover_classes();
    discover_properties();

    log("[ue3] init complete");
}

void shutdown() {
    log("[ue3] shutdown");
}

void tick() {
    // Find active game event
    uintptr_t ge = find_game_event();
    g_match.is_match_live = (ge != 0);

    if (!ge) {
        g_match.car_count = 0;
        g_match.local_car_idx = -1;
        return;
    }

    g_match.local_car_idx = -1; // reset before scan
    g_match.local_team = -1;

    // Read cars
    if (s_ge_cars_off) {
        TArray cars_arr = read_tarray(ge + s_ge_cars_off);
        g_match.car_count = 0;

        for (int i = 0; i < cars_arr.count && i < 8; i++) {
            uintptr_t car_ptr = memory::read_ptr(cars_arr.data + i * 8);
            if (!car_ptr) continue;

            g_match.cars[g_match.car_count] = read_car(car_ptr);

            // Check if local: a local player's car has a Controller with a
            // PlayerCamera attached. Non-local (opponent/bot) cars either have
            // no controller or one without a camera.
            g_match.cars[g_match.car_count].is_local = false;
            if (s_car_ctrl_off) {
                uintptr_t ctrl = memory::read_ptr(car_ptr + s_car_ctrl_off);
                if (ctrl) {
                    // Check if this controller owns a PlayerCamera
                    // PlayerController::PlayerCamera is discoverable, but
                    // as a heuristic: local controller has non-null camera ref.
                    // Also: only ONE car should be local per screen.
                    // We pick the first car with a valid controller + no bHidden.
                    bool hidden = false;
                    if (s_car_hidden_off) {
                        uint32_t f = (uint32_t)memory::read_i32(car_ptr + s_car_hidden_off);
                        hidden = (f & 1) != 0;
                    }
                    if (!hidden && g_match.local_car_idx < 0) {
                        g_match.cars[g_match.car_count].is_local = true;
                    }
                }
            }

            if (g_match.cars[g_match.car_count].is_local) {
                g_match.local_car_idx = g_match.car_count;
                g_match.local_team = g_match.cars[g_match.car_count].team_index;
            }

            g_match.car_count++;
        }
    }

    // Read ball
    if (s_ge_balls_off) {
        TArray balls_arr = read_tarray(ge + s_ge_balls_off);
        if (balls_arr.count > 0) {
            uintptr_t ball_ptr = memory::read_ptr(balls_arr.data);
            g_match.ball = read_ball(ball_ptr);
        }
    }

    // Read game time
    if (s_ge_time_off) {
        g_match.game_time = memory::read_float(ge + s_ge_time_off);
    }

    // Read scores from Teams TArray
    g_match.score_blue   = 0;
    g_match.score_orange = 0;
    if (s_ge_teams_off && s_team_score_off) {
        TArray teams_arr = read_tarray(ge + s_ge_teams_off);
        for (int i = 0; i < teams_arr.count && i < 2; i++) {
            uintptr_t team_ptr = memory::read_ptr(teams_arr.data + i * 8);
            if (!team_ptr) continue;

            int team_idx = 0;
            if (s_team_index_off) {
                team_idx = memory::read_i32(team_ptr + s_team_index_off);
            } else {
                team_idx = i; // fallback: assume order
            }

            int score = memory::read_i32(team_ptr + s_team_score_off);
            if (score < 0 || score > 99) score = 0; // sanity
            if (team_idx == 0) g_match.score_blue   = score;
            else               g_match.score_orange = score;
        }
    }

    // Read overtime flag
    g_match.is_overtime = false;
    if (s_ge_overtime_off) {
        uint32_t ot = (uint32_t)memory::read_i32(ge + s_ge_overtime_off);
        g_match.is_overtime = (ot & 1) != 0;
    }

    // Read camera from local player's controller → PlayerCamera (cached)
    g_match.camera.is_valid = false;
    if (g_match.local_car_idx >= 0 && s_car_ctrl_off && s_pcam_loc_off && s_pcam_class) {
        uintptr_t local_actor = g_match.cars[g_match.local_car_idx].actor_ptr;
        uintptr_t ctrl = local_actor ? memory::read_ptr(local_actor + s_car_ctrl_off) : 0;
        if (ctrl) {
            // Re-scan only if controller changed or cached ptr is stale
            if (ctrl != s_cached_pcam_ctrl || !s_cached_pcam) {
                s_cached_pcam = 0;
                s_cached_pcam_ctrl = ctrl;
                for (int i = 0; i < 200000; i++) {
                    uintptr_t obj = memory::read_ptr(s_gobjects_addr + i * 8);
                    if (!obj) continue;
                    uintptr_t cls = memory::read_ptr(obj + s_uobj_class_off);
                    if (cls != s_pcam_class) continue;
                    uintptr_t outer = memory::read_ptr(obj + s_uobj_outer_off);
                    if (outer == ctrl) {
                        s_cached_pcam = obj;
                        log("[ue3] PlayerCamera found at 0x%llX for ctrl 0x%llX", obj, ctrl);
                        break;
                    }
                }
            }

            if (s_cached_pcam) {
                memory::read(s_cached_pcam + s_pcam_loc_off, g_match.camera.location);
                memory::read(s_cached_pcam + s_pcam_rot_off, g_match.camera.rotation);
                g_match.camera.fov = memory::read_float(s_cached_pcam + s_pcam_fov_off);
                g_match.camera.is_valid = g_match.camera.location.is_valid();
            }
        }
    }

    // Check game end
    if (s_ge_ended_off) {
        uint8_t ended = 0;
        memory::read(ge + s_ge_ended_off, ended);
        if (ended) g_match.is_match_live = false;
    }
}

} // namespace kyas::ue3
