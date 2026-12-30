// UE3 reflection. Nothing is hardcoded: every engine offset is derived from the running game
// and cross-checked, so a different build either calibrates or reports the step that failed.
#pragma once
#include <cstddef>
#include <cstdint>

namespace kyas::reflect {

enum class Kind : uint8_t { None, Bool, Int, Float, Byte, Object, Struct, Array, Other };

struct Prop {
    uint32_t off  = 0;
    uint32_t mask = 0;
    Kind     kind = Kind::None;
    explicit operator bool() const { return kind != Kind::None; }
};

// Engine layout. `ok` is only set once all of it was verified.
struct Layout {
    uint64_t names = 0, objects = 0;      // addresses of the two global TArrays
    uint32_t name_str = 0;  bool name_wide = false;
    uint32_t obj_index = 0, obj_name = 0, obj_class = 0, obj_outer = 0;
    uint32_t super = 0, children = 0, next = 0, prop_off = 0, bool_mask = 0;
    uint64_t metaclass = 0;
    bool     ok = false;
};

bool          discover();                 // false: see step()
size_t        probe(char *out, size_t size);  // raw data around the step that failed, as text
const char   *step();                     // calibration step reached last
const Layout &layout();

int      object_count();
uint64_t object_at(int i);
bool     alive(uint64_t obj);             // still registered in GObjects
bool     name_of(uint64_t obj, char *out, size_t size);
uint64_t class_of(uint64_t obj);
uint64_t find_class(const char *name);
void     index_classes();                 // again, after the game loaded more
bool     is_a(uint64_t cls, uint64_t base);
Prop     find_prop(uint64_t cls, const char *name);

bool read_ptr(uint64_t obj, Prop p, uint64_t &out);
bool read_int(uint64_t obj, Prop p, int &out);
bool read_float(uint64_t obj, Prop p, float &out);   // Float or Int property
bool read_bool(uint64_t obj, Prop p, bool &out);
int  read_array(uint64_t obj, Prop p, uint64_t *out, int max);

} // namespace kyas::reflect
