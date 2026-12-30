// ============================================================================
//  Kyas Hub — Memory Utilities (header-only)
//  Pattern scanning, process memory read/write, module enumeration
// ============================================================================
#pragma once

#include "kyas.h"
#include <orbis/libkernel.h>

namespace kyas::memory {

// ---- safe read/write -----------------------------------------------------

template<typename T>
inline bool read(uintptr_t addr, T& out) {
    if (addr == 0) return false;
    // Validate address range (PS4 user-space: 0x400000 — 0x7FFFFFFFFFFF)
    if (addr < 0x400000 || addr > 0x7FFFFFFFFFFF) return false;
    __builtin_memcpy(&out, reinterpret_cast<const void*>(addr), sizeof(T));
    return true;
}

template<typename T>
inline bool write(uintptr_t addr, const T& val) {
    if (addr == 0 || addr < 0x400000 || addr > 0x7FFFFFFFFFFF) return false;
    __builtin_memcpy(reinterpret_cast<void*>(addr), &val, sizeof(T));
    return true;
}

inline bool read_bytes(uintptr_t addr, void* buf, size_t len) {
    if (addr == 0 || addr < 0x400000 || len == 0) return false;
    __builtin_memcpy(buf, reinterpret_cast<const void*>(addr), len);
    return true;
}

inline uintptr_t read_ptr(uintptr_t addr) {
    uintptr_t val = 0;
    if (!read(addr, val)) return 0;
    return val;
}

inline float read_float(uintptr_t addr) {
    float val = 0.0f;
    read(addr, val);
    return val;
}

inline int32_t read_i32(uintptr_t addr) {
    int32_t val = 0;
    read(addr, val);
    return val;
}

// ---- module info ---------------------------------------------------------

struct ModuleInfo {
    uintptr_t base;
    size_t    size;
    char      name[256];
    bool      valid;
};

inline ModuleInfo get_module(const char* name) {
    ModuleInfo info{};
    OrbisKernelModuleInfo mod_info;
    mod_info.size = sizeof(mod_info);

    int handles[256];
    size_t count = 256;
    if (sceKernelGetModuleList(handles, count, &count) < 0) return info;

    for (size_t i = 0; i < count; i++) {
        if (sceKernelGetModuleInfo(handles[i], &mod_info) < 0) continue;
        if (strstr(mod_info.name, name)) {
            // Segments: 0 = .text, 1 = .data typically
            info.base = (uintptr_t)mod_info.segmentInfo[0].address;
            info.size = mod_info.segmentInfo[0].size;
            strncpy(info.name, mod_info.name, sizeof(info.name) - 1);
            info.valid = true;
            return info;
        }
    }
    return info;
}

inline ModuleInfo get_eboot() {
    return get_module("eboot.bin");
}

// ---- pattern scanner -----------------------------------------------------
// Supports '?' as wildcard nibble:  "48 8B ? ? 48 89"
// All offsets relative to module base.

inline uintptr_t pattern_scan(uintptr_t base, size_t size,
                               const char* pattern)
{
    // Parse pattern into bytes + mask
    uint8_t  sig[256];
    bool     mask[256];
    int      sig_len = 0;

    const char* p = pattern;
    while (*p && sig_len < 256) {
        while (*p == ' ') p++;
        if (*p == 0) break;

        if (*p == '?') {
            sig[sig_len]  = 0;
            mask[sig_len] = false;
            sig_len++;
            p++;
            if (*p == '?') p++; // "??" style
        } else {
            // Parse hex byte
            auto hex_nibble = [](char c) -> uint8_t {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return 0;
            };
            uint8_t hi = hex_nibble(*p++);
            uint8_t lo = hex_nibble(*p++);
            sig[sig_len]  = (hi << 4) | lo;
            mask[sig_len] = true;
            sig_len++;
        }
    }

    if (sig_len == 0) return 0;

    // Scan
    const uint8_t* data = reinterpret_cast<const uint8_t*>(base);
    for (size_t i = 0; i <= size - sig_len; i++) {
        bool found = true;
        for (int j = 0; j < sig_len; j++) {
            if (mask[j] && data[i + j] != sig[j]) {
                found = false;
                break;
            }
        }
        if (found) return base + i;
    }
    return 0;
}

// Follow a RIP-relative lea/mov: returns the absolute target
inline uintptr_t resolve_rip_rel(uintptr_t instr_addr, int offset_in_instr, int instr_len) {
    int32_t rel = 0;
    if (!read(instr_addr + offset_in_instr, rel)) return 0;
    return instr_addr + instr_len + rel;
}

// ---- mprotect helper -----------------------------------------------------
inline bool make_writable(uintptr_t addr, size_t len) {
    // Align to page
    uintptr_t page = addr & ~0xFFFull;
    size_t page_len = (addr + len - page + 0xFFF) & ~0xFFFull;
    return sceKernelMprotect(reinterpret_cast<void*>(page), page_len, 7 /* RWX */) == 0;
}

} // namespace kyas::memory
