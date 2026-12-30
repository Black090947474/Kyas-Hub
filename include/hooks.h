// ============================================================================
//  Kyas Hub — Inline Hook Engine (header-only)
//  x86_64 trampoline-based inline hooks with length disassembly.
//
//  Uses a minimal HDE64-style length decoder to safely relocate the
//  overwritten prologue bytes into a trampoline.
//
//  IMPORTANT: all offsets are runtime — nothing is hardcoded.
// ============================================================================
#pragma once

#include "kyas.h"
#include "memory.h"
#include <orbis/libkernel.h>

namespace kyas::hooks {

// ---- Minimal x86_64 instruction length decoder ---------------------------
// Covers the subset of prefixes/opcodes encountered in PS4 game prologues.
// Not a full disassembler — just enough for safe prologue relocation.

namespace hde {

struct Instruction {
    uint8_t  len;
    uint8_t  opcode;
    uint8_t  opcode2;    // 0F xx
    bool     has_modrm;
    uint8_t  modrm;
    bool     has_sib;
    bool     has_disp;
    uint8_t  disp_size;  // 1, 2, 4
    bool     has_imm;
    uint8_t  imm_size;   // 1, 2, 4, 8
    bool     is_rip_rel; // has RIP-relative addressing
    int32_t  disp32;     // displacement value (for relocation)
};

inline Instruction decode(const uint8_t* code) {
    Instruction ins{};
    const uint8_t* p = code;

    // ---- REX / legacy prefixes -------------------------------------------
    while (true) {
        uint8_t b = *p;
        // REX prefix: 0x40—0x4F
        if ((b & 0xF0) == 0x40) { p++; continue; }
        // Legacy prefixes: 66, 67, F0, F2, F3, 2E, 3E, 26, 36, 64, 65
        if (b == 0x66 || b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 ||
            b == 0x2E || b == 0x3E || b == 0x26 || b == 0x36 ||
            b == 0x64 || b == 0x65) { p++; continue; }
        break;
    }

    ins.opcode = *p++;

    // ---- Two-byte opcode (0F xx) -----------------------------------------
    if (ins.opcode == 0x0F) {
        ins.opcode2 = *p++;
        ins.has_modrm = true; // most 0F xx opcodes have modrm

        // Some 0F opcodes without modrm
        if (ins.opcode2 == 0x05 || ins.opcode2 == 0x06 || // SYSCALL/CLTS
            ins.opcode2 == 0x07 || ins.opcode2 == 0x08 || // SYSRET/INVD
            ins.opcode2 == 0x09 || ins.opcode2 == 0x0B ||
            ins.opcode2 == 0x77 || // EMMS
            (ins.opcode2 >= 0x80 && ins.opcode2 <= 0x8F)) { // Jcc near (imm32)
            ins.has_modrm = false;
            if (ins.opcode2 >= 0x80 && ins.opcode2 <= 0x8F) {
                ins.has_imm = true;
                ins.imm_size = 4;
            }
        }
    } else {
        // ---- One-byte opcode modrm table ---------------------------------
        // Group by opcode ranges that have modrm
        uint8_t op = ins.opcode;

        // Simple 1-byte with no operands
        if (op == 0xC3 || op == 0xCB || op == 0xC9 || // RET/RETF/LEAVE
            op == 0x90 || op == 0xCC || op == 0xF4 ||  // NOP/INT3/HLT
            op == 0x9C || op == 0x9D ||                 // PUSHF/POPF
            op == 0xCF ||                               // IRET
            (op >= 0x50 && op <= 0x5F)) {               // PUSH/POP reg
            ins.len = (uint8_t)(p - code);
            return ins;
        }

        // Short jmp (EB) + jcc (70-7F): imm8
        if (op == 0xEB || (op >= 0x70 && op <= 0x7F)) {
            ins.has_imm = true;
            ins.imm_size = 1;
            ins.len = (uint8_t)(p - code) + 1;
            return ins;
        }

        // Near jmp/call (E8/E9): imm32
        if (op == 0xE8 || op == 0xE9) {
            ins.has_imm = true;
            ins.imm_size = 4;
            ins.len = (uint8_t)(p - code) + 4;
            return ins;
        }

        // MOV reg, imm (B0-BF): imm8 for B0-B7, imm32/64 for B8-BF
        if (op >= 0xB0 && op <= 0xB7) {
            ins.has_imm = true; ins.imm_size = 1;
            ins.len = (uint8_t)(p - code) + 1;
            return ins;
        }
        if (op >= 0xB8 && op <= 0xBF) {
            // With REX.W this is imm64, else imm32
            bool rex_w = (code[0] & 0xF0) == 0x40 && (code[0] & 0x08);
            ins.has_imm = true;
            ins.imm_size = rex_w ? 8 : 4;
            ins.len = (uint8_t)(p - code) + ins.imm_size;
            return ins;
        }

        // Check if opcode has modrm
        // 00-3F (most arithmetics), 63, 69/6B, 80-8F, C0-C1, C4-C5, C6-C7,
        // D0-D3, F6-F7, FE-FF, and many more
        bool has_modrm =
            (op <= 0x3F && (op & 0x07) < 6 && op != 0x0F) ||  // arith
            op == 0x63 || op == 0x69 || op == 0x6B ||
            (op >= 0x80 && op <= 0x8F) ||
            op == 0xC0 || op == 0xC1 || op == 0xC4 || op == 0xC5 ||
            op == 0xC6 || op == 0xC7 ||
            (op >= 0xD0 && op <= 0xD3) ||
            op == 0xF6 || op == 0xF7 || op == 0xFE || op == 0xFF ||
            op == 0x85 || op == 0x89 || op == 0x8B || op == 0x8D ||
            op == 0x39 || op == 0x3B || op == 0x31 || op == 0x33 ||
            op == 0x29 || op == 0x2B || op == 0x01 || op == 0x03;

        ins.has_modrm = has_modrm;

        // Immediate size for certain opcodes
        if (op == 0x69) { ins.has_imm = true; ins.imm_size = 4; }
        if (op == 0x6B) { ins.has_imm = true; ins.imm_size = 1; }
        if (op == 0x80 || op == 0x82 || op == 0x83 ||
            op == 0xC0 || op == 0xC1 || op == 0xC6) {
            ins.has_imm = true; ins.imm_size = 1;
        }
        if (op == 0x81 || op == 0xC7) {
            ins.has_imm = true; ins.imm_size = 4;
        }
        if (op == 0x68) { // PUSH imm32
            ins.has_imm = true; ins.imm_size = 4;
            ins.len = (uint8_t)(p - code) + 4;
            return ins;
        }
        if (op == 0x6A) { // PUSH imm8
            ins.has_imm = true; ins.imm_size = 1;
            ins.len = (uint8_t)(p - code) + 1;
            return ins;
        }
    }

    // ---- ModR/M + SIB + disp ---------------------------------------------
    if (ins.has_modrm) {
        ins.modrm = *p++;
        uint8_t mod = (ins.modrm >> 6) & 3;
        uint8_t rm  = ins.modrm & 7;

        // RIP-relative: mod=00, rm=5 in 64-bit mode
        if (mod == 0 && rm == 5) {
            ins.is_rip_rel = true;
            ins.has_disp = true;
            ins.disp_size = 4;
        }

        // SIB byte present if rm == 4 and mod != 3
        if (rm == 4 && mod != 3) {
            ins.has_sib = true;
            uint8_t sib = *p++;
            uint8_t sib_base = sib & 7;
            // SIB base = 5 with mod=0 means disp32
            if (mod == 0 && sib_base == 5) {
                ins.has_disp = true;
                ins.disp_size = 4;
            }
        }

        if (mod == 1) { ins.has_disp = true; ins.disp_size = 1; }
        if (mod == 2) { ins.has_disp = true; ins.disp_size = 4; }

        if (ins.has_disp) {
            if (ins.disp_size == 4) {
                __builtin_memcpy(&ins.disp32, p, 4);
            }
            p += ins.disp_size;
        }
    }

    // ---- Immediate -------------------------------------------------------
    if (ins.has_imm) {
        p += ins.imm_size;
    }

    ins.len = (uint8_t)(p - code);
    // Safety: cap at 15 (max x86_64 instruction length)
    if (ins.len == 0 || ins.len > 15) ins.len = 15;
    return ins;
}

} // namespace hde

// ---- Hook structures -----------------------------------------------------

static constexpr size_t MAX_HOOKS      = 64;
static constexpr size_t TRAMPOLINE_SIZE = 128; // bytes per trampoline

struct HookEntry {
    uintptr_t target;             // original function address
    uintptr_t detour;             // our hook function
    uintptr_t trampoline;         // calls original
    uint8_t   original_bytes[32]; // saved prologue
    size_t    stolen_len;         // bytes overwritten
    bool      active;
};

// ---- Global hook table ---------------------------------------------------
inline HookEntry  g_hooks[MAX_HOOKS];
inline int        g_hook_count = 0;
inline uint8_t*   g_trampoline_pool = nullptr;
inline int        g_trampoline_next = 0;

// ---- Init/shutdown -------------------------------------------------------

inline bool init_pool() {
    // Allocate executable memory for trampolines via mmap
    size_t pool_size = MAX_HOOKS * TRAMPOLINE_SIZE;
    void* pool = nullptr;
    int rc = sceKernelMmap(nullptr, pool_size,
                           7 /* PROT_READ | PROT_WRITE | PROT_EXEC */,
                           0x1002 /* MAP_PRIVATE | MAP_ANONYMOUS */,
                           -1, 0, &pool);
    if (rc < 0 || !pool) return false;
    g_trampoline_pool = static_cast<uint8_t*>(pool);
    return true;
}

// ---- Install hook --------------------------------------------------------
// Returns the trampoline address (cast to original function type to call it).
// Returns 0 on failure.

inline uintptr_t install(uintptr_t target, uintptr_t detour) {
    if (g_hook_count >= MAX_HOOKS) return 0;
    if (!g_trampoline_pool && !init_pool()) return 0;
    if (target == 0 || detour == 0) return 0;

    HookEntry& h = g_hooks[g_hook_count];
    h.target = target;
    h.detour = detour;

    // 1. Calculate how many bytes to steal (need >= 14 for abs jmp)
    //    jmp [rip+0]; .quad addr  =  FF 25 00 00 00 00 + 8-byte addr = 14 bytes
    const size_t JMP_SIZE = 14;
    const uint8_t* code = reinterpret_cast<const uint8_t*>(target);
    size_t stolen = 0;
    int    reloc_count = 0;

    while (stolen < JMP_SIZE) {
        hde::Instruction ins = hde::decode(code + stolen);
        if (ins.len == 0 || ins.len > 15) {
            // Decode error — abort
            return 0;
        }
        // Check for short branches in prologue — can't safely relocate
        if (code[stolen] == 0xEB ||
            (code[stolen] >= 0x70 && code[stolen] <= 0x7F)) {
            // Short branch in prologue — risky
            return 0;
        }
        stolen += ins.len;
    }

    if (stolen > sizeof(h.original_bytes)) return 0;

    // 2. Save original bytes
    __builtin_memcpy(h.original_bytes, code, stolen);
    h.stolen_len = stolen;

    // 3. Build trampoline: relocated prologue + jmp back to target+stolen
    uint8_t* tramp = g_trampoline_pool + (g_trampoline_next * TRAMPOLINE_SIZE);
    g_trampoline_next++;
    h.trampoline = (uintptr_t)tramp;

    // Copy prologue and relocate RIP-relative instructions
    const uint8_t* src = h.original_bytes;
    uint8_t* dst = tramp;
    size_t src_off = 0;

    while (src_off < stolen) {
        hde::Instruction ins = hde::decode(src + src_off);

        if (ins.is_rip_rel && ins.disp_size == 4) {
            // Relocate RIP-relative: recalculate displacement
            __builtin_memcpy(dst, src + src_off, ins.len);
            uintptr_t orig_rip = target + src_off + ins.len;
            uintptr_t new_rip  = (uintptr_t)(dst + ins.len);
            int32_t orig_disp = ins.disp32;
            int64_t new_disp  = (int64_t)(orig_rip + orig_disp) - (int64_t)new_rip;

            if (new_disp > INT32_MAX || new_disp < INT32_MIN) {
                // Displacement overflow — can't relocate
                return 0;
            }

            // Find where disp32 is in the instruction and patch it
            // disp32 ends at ins.len - imm_size
            size_t disp_off = ins.len - (ins.has_imm ? ins.imm_size : 0) - 4;
            int32_t patched = (int32_t)new_disp;
            __builtin_memcpy(dst + disp_off, &patched, 4);
        } else if ((src[src_off] == 0xE8 || src[src_off] == 0xE9) && ins.imm_size == 4) {
            // Near CALL/JMP rel32 — relocate
            __builtin_memcpy(dst, src + src_off, ins.len);
            int32_t orig_rel;
            __builtin_memcpy(&orig_rel, src + src_off + 1, 4);
            uintptr_t abs_target = target + src_off + ins.len + orig_rel;
            int64_t new_rel = (int64_t)abs_target - (int64_t)((uintptr_t)dst + ins.len);
            if (new_rel > INT32_MAX || new_rel < INT32_MIN) return 0;
            int32_t patched = (int32_t)new_rel;
            __builtin_memcpy(dst + 1, &patched, 4);
        } else {
            // Copy as-is
            __builtin_memcpy(dst, src + src_off, ins.len);
        }

        dst += ins.len;
        src_off += ins.len;
    }

    // Append absolute jmp back to target + stolen
    // FF 25 00 00 00 00 [addr64]
    dst[0] = 0xFF;
    dst[1] = 0x25;
    dst[2] = dst[3] = dst[4] = dst[5] = 0x00;
    uintptr_t ret_addr = target + stolen;
    __builtin_memcpy(dst + 6, &ret_addr, 8);

    // 4. Make target writable & patch with absolute jmp to detour
    if (!memory::make_writable(target, stolen)) return 0;

    uint8_t jmp_patch[14];
    jmp_patch[0] = 0xFF;
    jmp_patch[1] = 0x25;
    jmp_patch[2] = jmp_patch[3] = jmp_patch[4] = jmp_patch[5] = 0x00;
    __builtin_memcpy(jmp_patch + 6, &detour, 8);

    __builtin_memcpy(reinterpret_cast<void*>(target), jmp_patch, 14);
    // NOP remaining stolen bytes
    if (stolen > 14) {
        memset(reinterpret_cast<void*>(target + 14), 0x90, stolen - 14);
    }

    h.active = true;
    g_hook_count++;

    return h.trampoline;
}

// ---- Unhook --------------------------------------------------------------
inline bool remove(uintptr_t target) {
    for (int i = 0; i < g_hook_count; i++) {
        if (g_hooks[i].target == target && g_hooks[i].active) {
            if (memory::make_writable(target, g_hooks[i].stolen_len)) {
                __builtin_memcpy(reinterpret_cast<void*>(target),
                                 g_hooks[i].original_bytes,
                                 g_hooks[i].stolen_len);
                g_hooks[i].active = false;
                return true;
            }
        }
    }
    return false;
}

// ---- Remove all hooks ----------------------------------------------------
inline void remove_all() {
    for (int i = g_hook_count - 1; i >= 0; i--) {
        if (g_hooks[i].active) {
            remove(g_hooks[i].target);
        }
    }
}

// ---- Convenience template ------------------------------------------------
template<typename Fn>
inline Fn hook(uintptr_t target, Fn detour) {
    uintptr_t tramp = install(target, (uintptr_t)(void*)detour);
    return reinterpret_cast<Fn>(tramp);
}

} // namespace kyas::hooks
