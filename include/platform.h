// C interface between the PS4 layer (platform.c, overlay.c, render.c) and the C++ code.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NO_TILE 0xFFFFFFFFu

// Drawing target: linear or tiled 32bpp display buffer.
typedef struct {
    uint8_t        *base;
    int             width, height;
    uint32_t        pitch;
    const uint32_t *tiles;
    int             tiles_per_row;
    uint8_t         ten_bit, bgr;
    int             scale;
} canvas_t;

int  char_w(const canvas_t *c);
int  char_h(const canvas_t *c);
void draw_fill(const canvas_t *c, int x, int y, int w, int h, uint32_t argb);
void draw_frame(const canvas_t *c, int x, int y, int w, int h, uint32_t argb);
void draw_text(const canvas_t *c, int x, int y, const char *s, uint32_t argb);
extern const uint8_t font_data[95][7];

typedef struct { uint64_t addr, size; } mem_region_t;

// Validated reads. Returns 0 and leaves nothing usable when any byte is unmapped.
int  mem_read(uint64_t addr, void *out, size_t size);
void mem_cache_reset(void);              // forget which pages were readable
int  mem_regions(mem_region_t *out, int max);  // data regions of the main module

int      plat_resolve_module(int allow_fallback);
int      plat_has_game_strings(void);
int      plat_hook_registration(void);   // display buffers, early in boot
void     plat_install(void);             // everything else; call until it is done
void     plat_remove(void);
int      plat_pad_hooked(void);
uint64_t plat_last_draw_us(void);
const char *plat_overlay_status(void);
size_t   plat_report(char *out, size_t size);
void     plat_set_running(int on);
void     plat_set_pad(int handle);
uint64_t plat_now_us(void);
void     plat_notify(const char *text);
int      plat_write_file(const char *path, const void *data, size_t size, int append);
long     plat_read_file(const char *path, void *data, size_t size);

// One HTTPS POST of plain text. Returns the HTTP status, or a negative error with the failed step.
// The answer's body is copied to `reply`. Blocks: only for the upload thread.
int      plat_post(const char *url, const char *text, size_t size, char *reply, size_t reply_size, const char **step);

// Implemented in C++, called from the game's own threads.
struct OrbisPadData;
void kyas_pad_filter(void *orbis_pad_data, int count);
int  kyas_draw_wanted(void);
void kyas_draw(const canvas_t *c);

#ifdef __cplusplus
}
#endif
