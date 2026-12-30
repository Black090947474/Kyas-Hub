#include "reflect.h"
#include "platform.h"
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace kyas::reflect {

static Layout      L;
static const char *s_step = "not started";

const char   *step()   { return s_step; }
const Layout &layout() { return L; }

// ---- Raw access ----------------------------------------------------------

struct TArray { uint64_t data; int32_t num, max; };

template <typename T> static bool rd(uint64_t a, T &v) { return mem_read(a, &v, sizeof(T)) != 0; }
static uint64_t ptr(uint64_t a) { uint64_t v = 0; return rd(a, v) ? v : 0; }
static bool     u32(uint64_t a, uint32_t &v) { return rd(a, v); }
static bool     plausible(uint64_t p) { return p >= 0x10000 && p <= 0x7FFFFFFFFFFFull && !(p & 7); }

static bool sane(const TArray &a, int32_t lo, int32_t hi) {
    return plausible(a.data) && a.num >= lo && a.num <= hi && a.max >= a.num && a.max <= hi * 2;
}

// ---- Names ---------------------------------------------------------------

static bool entry_text(uint64_t entry, uint32_t off, bool wide, char *out, size_t size) {
    const size_t unit = wide ? 2 : 1;
    size_t i = 0;
    for (; i + 1 < size; i++) {
        uint16_t c = 0;
        if (!mem_read(entry + off + i * unit, &c, unit)) return false;
        if (!c) break;
        if (c < 0x20 || c > 0x7E) return false;
        out[i] = (char)c;
    }
    out[i] = 0;
    return i > 0;
}

static bool entry_is(uint64_t entry, uint32_t off, bool wide, const char *text) {
    char b[24];
    return entry_text(entry, off, wide, b, sizeof(b)) && !strcmp(b, text);
}

static bool name_text(uint32_t index, char *out, size_t size) {
    TArray a;
    if (!rd(L.names, a) || index >= (uint32_t)a.num) return false;
    const uint64_t e = ptr(a.data + (uint64_t)index * 8);
    return e && entry_text(e, L.name_str, L.name_wide, out, size);
}

static bool name_equals(uint32_t index, const char *text) {
    char b[96];
    return name_text(index, b, sizeof(b)) && !strcmp(b, text);
}

// Runs `test` on every aligned TArray header in the module's data.
template <typename F> static bool scan_arrays(int32_t lo, int32_t hi, F test) {
    static mem_region_t reg[64];
    static uint64_t     buf[2048 + 1];
    const int n = mem_regions(reg, 64);
    for (int r = 0; r < n; r++) {
        const uint64_t start = (reg[r].addr + 7) & ~7ull, end = reg[r].addr + reg[r].size;
        for (uint64_t a = start; a + sizeof(TArray) <= end; a += 2048 * 8) {
            size_t want = sizeof(buf);
            if (a + want > end) want = (size_t)(end - a) & ~(size_t)7;
            if (!mem_read(a, buf, want)) continue;
            for (size_t i = 0; i + 1 < want / 8 && i < 2048; i++) {
                TArray t;
                memcpy(&t, &buf[i], sizeof(t));
                if (sane(t, lo, hi) && test(a + i * 8, t)) return true;
            }
        }
    }
    return false;
}

static bool find_names() {
    return scan_arrays(5000, 4000000, [](uint64_t addr, const TArray &t) {
        const uint64_t e0 = ptr(t.data), e1 = ptr(t.data + 8), e2 = ptr(t.data + 16);
        if (!plausible(e0) || !plausible(e1) || !plausible(e2)) return false;
        for (uint32_t off = 4; off <= 0x40; off += 2)
            for (int wide = 0; wide < 2; wide++)
                if (entry_is(e0, off, wide, "None") && entry_is(e1, off, wide, "ByteProperty") &&
                    entry_is(e2, off, wide, "IntProperty")) {
                    L.names = addr;
                    L.name_str = off;
                    L.name_wide = wide;
                    return true;
                }
        return false;
    });
}

// ---- Objects -------------------------------------------------------------

int object_count() { TArray a; return rd(L.objects, a) && sane(a, 1, 4000000) ? a.num : 0; }

uint64_t object_at(int i) {
    TArray a;
    if (!rd(L.objects, a) || i < 0 || i >= a.num) return 0;
    const uint64_t p = ptr(a.data + (uint64_t)i * 8);
    return plausible(p) ? p : 0;
}

bool alive(uint64_t obj) {
    uint32_t i;
    return obj && u32(obj + L.obj_index, i) && object_at((int)i) == obj;
}

// GObjects is the array whose entries store their own index at a common offset.
static bool find_objects() {
    return scan_arrays(5000, 2000000, [](uint64_t addr, const TArray &t) {
        if (addr == L.names) return false;
        uint64_t obj[48];
        uint32_t idx[48];
        int n = 0;
        const int stride = t.num / 256 + 1;
        for (int i = 1; i < t.num && n < 48; i += stride) {
            const uint64_t p = ptr(t.data + (uint64_t)i * 8);
            if (!p) continue;
            if (!plausible(p)) return false;
            obj[n] = p;
            idx[n++] = (uint32_t)i;
        }
        if (n < 24) return false;
        for (uint32_t off = 8; off <= 0x80; off += 4) {
            int hit = 0;
            for (int k = 0; k < n && k - hit < 6; k++) {
                uint32_t v;
                hit += u32(obj[k] + off, v) && v == idx[k];
            }
            if (hit * 10 >= n * 9) { // the table may change while the game loads
                L.objects = addr;
                L.obj_index = off;
                return true;
            }
        }
        return false;
    });
}

bool name_of(uint64_t obj, char *out, size_t size) {
    uint32_t i;
    return u32(obj + L.obj_name, i) && name_text(i, out, size);
}
static bool named(uint64_t obj, const char *text) {
    uint32_t i;
    return obj && u32(obj + L.obj_name, i) && name_equals(i, text);
}
uint64_t class_of(uint64_t obj) { return ptr(obj + L.obj_class); }

// The class of all classes is its own class and is called "Class".
static bool find_metaclass() {
    const int n = object_count();
    for (int i = 0; i < n; i++) {
        const uint64_t o = object_at(i);
        if (!o) continue;
        for (uint32_t c = 0x10; c <= 0x90; c += 8) {
            const uint64_t k = ptr(o + c);
            if (!plausible(k) || ptr(k + c) != k || !alive(k)) continue;
            for (uint32_t m = 0x10; m <= 0x90; m += 4) {
                uint32_t v;
                if (m == L.obj_index || !u32(k + m, v) || !name_equals(v, "Class")) continue;
                L.obj_class = c;
                L.obj_name = m;
                L.metaclass = k;
                return true;
            }
        }
    }
    return false;
}

struct ClassEntry { uint64_t addr; uint32_t name; };
static ClassEntry s_classes[16384];
static int        s_class_count;

void index_classes() {
    s_class_count = 0;
    const int n = object_count();
    for (int i = 0; i < n && s_class_count < 16384; i++) {
        const uint64_t o = object_at(i);
        uint32_t name;
        if (o && class_of(o) == L.metaclass && u32(o + L.obj_name, name))
            s_classes[s_class_count++] = {o, name};
    }
}

uint64_t find_class(const char *name) {
    for (int i = 0; i < s_class_count; i++)
        if (name_equals(s_classes[i].name, name)) return s_classes[i].addr;
    return 0;
}

// ---- Structure offsets -----------------------------------------------------

static bool find_outer(uint64_t car) {
    for (uint32_t o = 0x10; o <= 0x90; o += 8) {
        const uint64_t p = ptr(car + o);
        if (o == L.obj_class || !alive(p) || !named(p, "TAGame") || !named(class_of(p), "Package")) continue;
        L.obj_outer = o;
        return true;
    }
    return false;
}

static bool find_super(uint64_t actor, uint64_t pawn, uint64_t controller) {
    const uint64_t object = find_class("Object");
    if (!object) return false;
    for (uint32_t o = 0x40; o <= 0x100; o += 8)
        if (o != L.obj_outer && o != L.obj_class && ptr(pawn + o) == actor &&
            ptr(controller + o) == actor && ptr(actor + o) == object) {
            L.super = o;
            return true;
        }
    return false;
}

static bool is_property(uint64_t f) {
    char b[64];
    if (!name_of(class_of(f), b, sizeof(b))) return false;
    const size_t n = strlen(b);
    return n > 8 && !strcmp(b + n - 8, "Property");
}

// Every member of a struct has that struct as its outer, which identifies the list.
static bool find_children(uint64_t actor) {
    for (uint32_t c = 0x40; c <= 0x120; c += 8) {
        const uint64_t first = ptr(actor + c);
        if (c == L.super || !alive(first) || ptr(first + L.obj_outer) != actor) continue;
        for (uint32_t nx = 0x40; nx <= 0xC0; nx += 8) {
            bool loc = false, rot = false;
            uint64_t f = first;
            int count = 0;
            for (; f && count < 5000; count++) {
                if (!alive(f) || ptr(f + L.obj_outer) != actor) break;
                loc |= named(f, "Location");
                rot |= named(f, "Rotation");
                f = ptr(f + nx);
            }
            if (!f && loc && rot && count > 20) {
                L.children = c;
                L.next = nx;
                return true;
            }
        }
    }
    return false;
}

static uint64_t member(uint64_t cls, const char *name) {
    uint64_t f = ptr(cls + L.children);
    for (int i = 0; f && i < 5000; i++, f = ptr(f + L.next))
        if (named(f, name) && is_property(f)) return f;
    return 0;
}

// Actor declares Location (12 bytes) directly before Rotation.
static bool find_prop_offset(uint64_t actor) {
    const uint64_t loc = member(actor, "Location"), rot = member(actor, "Rotation"), vel = member(actor, "Velocity");
    if (!loc || !rot || !vel) return false;
    for (uint32_t o = 0x40; o <= 0x120; o += 4) {
        uint32_t a, b, v;
        if (!u32(loc + o, a) || !u32(rot + o, b) || !u32(vel + o, v)) continue;
        if (a < 0x28 || a > 0x4000 || b != a + 12 || v < 0x28 || v > 0x4000 || (v & 3) || v == a || v == b) continue;
        // All properties of the class must hold a plausible, mostly distinct offset here.
        bool good = true;
        uint32_t last = 0;
        int changes = 0, props = 0;
        uint64_t f = ptr(actor + L.children);
        for (int i = 0; f && i < 5000 && good; i++, f = ptr(f + L.next)) {
            if (!is_property(f)) continue;
            uint32_t x;
            good = u32(f + o, x) && x < 0x4000;
            changes += x != last;
            last = x;
            props++;
        }
        if (good && props > 8 && changes * 4 > props) {
            L.prop_off = o;
            return true;
        }
    }
    return false;
}

// Bools that share an offset are packed: each holds one bit, no two the same.
static bool find_bool_mask(uint64_t actor) {
    uint64_t bools[256];
    int n = 0;
    uint64_t f = ptr(actor + L.children);
    for (int i = 0; f && i < 5000 && n < 256; i++, f = ptr(f + L.next))
        if (named(class_of(f), "BoolProperty")) bools[n++] = f;
    if (n < 4) return false;
    for (uint32_t o = 0x40; o <= 0x140; o += 4) {
        if (o == L.prop_off) continue;
        bool good = true, shared = false;
        for (int i = 0; i < n && good; i++) {
            uint32_t m, oi;
            good = u32(bools[i] + o, m) && m && !(m & (m - 1)) && u32(bools[i] + L.prop_off, oi);
            for (int k = 0; k < i && good; k++) {
                uint32_t mk = 0, ok = 0;
                u32(bools[k] + o, mk);
                u32(bools[k] + L.prop_off, ok);
                if (ok == oi) {
                    shared = true;
                    good = mk != m;
                }
            }
        }
        if (good && shared) {
            L.bool_mask = o;
            return true;
        }
    }
    return false;
}

bool discover() {
    L = Layout{};
    mem_cache_reset();
#define STEP(name, cond) do { s_step = name; if (!(cond)) return false; } while (0)
    STEP("GNames", find_names());
    STEP("GObjects", find_objects());
    STEP("metaclass", find_metaclass());
    index_classes();
    const uint64_t car = find_class("Car_TA"), actor = find_class("Actor");
    const uint64_t pawn = find_class("Pawn"), controller = find_class("Controller");
    STEP("class Car_TA", car);
    STEP("class Actor/Pawn/Controller", actor && pawn && controller);
    STEP("Outer", find_outer(car));
    STEP("SuperField", find_super(actor, pawn, controller));
    STEP("Children/Next", find_children(actor));
    STEP("Property.Offset", find_prop_offset(actor));
    find_bool_mask(actor); // optional: without it flags stay unknown and have fallbacks
#undef STEP
    s_step = "complete";
    return L.ok = true;
}

// ---- Diagnostics -----------------------------------------------------------

size_t probe(char *out, size_t size) {
    size_t n = 0;
    out[0] = 0;
#define ADD(...) do { if (n + 1 < size) { int k = snprintf(out + n, size - n, __VA_ARGS__); if (k > 0) n += (size_t)k; } } while (0)
    auto dump = [&](const char *label, uint64_t a, uint32_t len) {
        if (!plausible(a)) return;
        ADD("%s @0x%lx\n", label, (unsigned long)a);
        for (uint32_t o = 0; o < len; o += 32) {
            uint8_t b[32];
            if (!mem_read(a + o, b, sizeof(b))) break;
            ADD(" %03x ", o);
            for (int i = 0; i < 32; i++) ADD("%02x%s", b[i], i % 8 == 7 ? " " : "");
            for (int i = 0; i < 32; i++) ADD("%c", b[i] > 0x20 && b[i] < 0x7F ? b[i] : '.');
            ADD("\n");
        }
    };
    static mem_region_t reg[64];
    const int regs = mem_regions(reg, 64);
    ADD("stuck at %s, regions:", step());
    for (int i = 0; i < regs; i++) ADD(" 0x%lx+0x%lx", (unsigned long)reg[i].addr, (unsigned long)reg[i].size);
    ADD("\n");
    if (!L.names || !L.objects) {
        // Every large array of pointers, with its first entries.
        int shown = 0, total = 0;
        scan_arrays(2000, 4000000, [&](uint64_t at, const TArray &t) {
            const uint64_t a = ptr(t.data), b = ptr(t.data + 8);
            uint64_t v;
            if (at == L.names || !plausible(a) || !plausible(b) || !rd(a, v) || !rd(b, v)) return false;
            total++;
            if (shown++ < 14) {
                ADD("array @0x%lx num=%d max=%d\n", (unsigned long)at, t.num, t.max);
                dump(" [0]", a, 64);
                dump(" [1]", b, 64);
            }
            return total >= 200;
        });
        ADD("arrays seen: %d\n", total);
    } else if (!L.metaclass) {
        for (int i = 1, k = 0; i < object_count() && k < 6; i++)
            if (const uint64_t o = object_at(i)) { dump("object", o, 0xA0); k++; }
    } else {
        const char *const want[] = {"Car_TA", "Actor", "Pawn"};
        for (const char *w : want) dump(w, find_class(w), 0x140);
        const uint64_t actor = find_class("Actor");
        if (L.next)
            for (const char *w : {"Location", "Rotation", "Velocity"}) dump(w, member(actor, w), 0x120);
        ADD("classes=%d\n", s_class_count);
        for (int i = 0; i < s_class_count; i++) {
            char b[64];
            if (name_text(s_classes[i].name, b, sizeof(b)) && (strstr(b, "Car") || strstr(b, "Ball") || strstr(b, "Soccar")))
                ADD("%s ", b);
        }
        ADD("\n");
    }
#undef ADD
    return n < size ? n : size - 1;
}

// ---- Lookups ---------------------------------------------------------------

bool is_a(uint64_t cls, uint64_t base) {
    for (int i = 0; cls && base && i < 64; i++, cls = ptr(cls + L.super))
        if (cls == base) return true;
    return false;
}

Prop find_prop(uint64_t cls, const char *name) {
    for (int depth = 0; cls && depth < 64; depth++, cls = ptr(cls + L.super)) {
        const uint64_t f = member(cls, name);
        if (!f) continue;
        Prop p;
        char k[64];
        if (!u32(f + L.prop_off, p.off) || p.off < 8 || p.off > 0x10000 || !name_of(class_of(f), k, sizeof(k))) return {};
        static const struct { const char *name; Kind kind; } kinds[] = {
            {"BoolProperty", Kind::Bool}, {"IntProperty", Kind::Int}, {"FloatProperty", Kind::Float},
            {"ByteProperty", Kind::Byte}, {"ObjectProperty", Kind::Object}, {"ComponentProperty", Kind::Object},
            {"ClassProperty", Kind::Object}, {"StructProperty", Kind::Struct}, {"ArrayProperty", Kind::Array}};
        p.kind = Kind::Other;
        for (const auto &e : kinds)
            if (!strcmp(k, e.name)) p.kind = e.kind;
        if (p.kind == Kind::Bool && (!L.bool_mask || !u32(f + L.bool_mask, p.mask))) return {};
        return p;
    }
    return {};
}

bool read_ptr(uint64_t obj, Prop p, uint64_t &out) {
    return p.kind == Kind::Object && rd(obj + p.off, out) && plausible(out);
}
bool read_int(uint64_t obj, Prop p, int &out) {
    if (p.kind == Kind::Byte) {
        uint8_t b;
        if (!rd(obj + p.off, b)) return false;
        out = b;
        return true;
    }
    if (p.kind == Kind::Float) {
        float f;
        if (!rd(obj + p.off, f) || !(f > -1e6f && f < 1e6f)) return false;
        out = (int)f;
        return true;
    }
    return p.kind == Kind::Int && rd(obj + p.off, out);
}
bool read_float(uint64_t obj, Prop p, float &out) {
    if (p.kind == Kind::Float) return rd(obj + p.off, out) && out > -1e8f && out < 1e8f;
    int i;
    if (!read_int(obj, p, i)) return false;
    out = (float)i;
    return true;
}
bool read_bool(uint64_t obj, Prop p, bool &out) {
    uint32_t v;
    if (p.kind != Kind::Bool || !u32(obj + p.off, v)) return false;
    out = (v & p.mask) != 0;
    return true;
}
int read_array(uint64_t obj, Prop p, uint64_t *out, int max) {
    TArray a;
    if (p.kind != Kind::Array || !rd(obj + p.off, a) || a.num <= 0 || a.num > 256 || a.max < a.num) return 0;
    int n = 0;
    for (int i = 0; i < a.num && n < max; i++) {
        const uint64_t v = ptr(a.data + (uint64_t)i * 8);
        if (plausible(v)) out[n++] = v;
    }
    return n;
}

} // namespace kyas::reflect
