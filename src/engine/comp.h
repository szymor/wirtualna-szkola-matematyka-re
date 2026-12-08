/* Component runtime inside the engine: the host interface the original player calls on every
 * component (docs/components.md) and the helpers components call back.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef WSM_ENGINE_COMP_H
#define WSM_ENGINE_COMP_H

#include "engine/engine.h"
#include "formats/bdf.h"
#include "script/interp.h"

#include <stddef.h>
#include <stdint.h>

#define FRAME_W ENGINE_W
/* The height components clip to: ENGINE_H, or taller while PrintBuffer composes its picture
 * (the original's print DIB, e.g. 842 rows on the diploma page). The stride stays FRAME_W. */
extern int engine_frame_h;
#define FRAME_H engine_frame_h

typedef struct Comp Comp;

/* Host interface, in the order of the components' vtable [WSMatem.exe: +0x20 depth range,
 * +0x24 draw, +0x3c activate, +0x48 button down, +0x4c button up, +0x54 mouse move, +0x58 mouse
 * leave, +0x74 tick]. Any member may be NULL. */
typedef struct {
    void (*activate)(Engine *e, Comp *c);
    void (*depth_range)(const Comp *c, int *lo, int *hi); /* -1, -1 if nothing to draw */
    void (*draw)(Engine *e, Comp *c, uint8_t *frame, int level);
    void (*tick)(Engine *e, Comp *c, uint32_t now);
    int (*mouse_move)(Engine *e, Comp *c, int x, int y, int level); /* 1 = handled (hovered) */
    void (*mouse_leave)(Engine *e, Comp *c);
    int (*button_down)(Engine *e, Comp *c, int x, int y, int level); /* 1 = handled */
    void (*button_up)(Engine *e, Comp *c, int x, int y);
    int (*dblclk)(Engine *e, Comp *c, int x, int y, int level); /* +0x50; 1 = handled */
    /* +0x6c: does the rectangle hit one of the items (depth < 0: any depth)? */
    int (*hit_rect)(Engine *e, Comp *c, const int32_t r[4], int depth);
    /* Script method; returns 0 if the method is not implemented (the engine logs it). */
    int (*call)(Engine *e, Comp *c, const char *method, Value *args, int nargs);
    void (*free)(Comp *c);
    /* +0x64 key down (a virtual-key code, or a character from WM_CHAR) at a depth level;
     * 1 = handled. +0x68 key up, to the component that handled the key down. */
    int (*key_down)(Engine *e, Comp *c, uint32_t key, int level);
    void (*key_up)(Engine *e, Comp *c, uint32_t key);
} CompOps;

struct Comp {
    const BdfComponent *bc;
    const BdfPage *src; /* the page or group holding the component's data */
    int cls, group;
    size_t index;       /* in its own list */
    size_t event_base;  /* first slot in the precompiler's event table */
    const CompOps *ops;
    void *st;           /* class state */
};

/* Callbacks into the engine. */
void engine_fire(Engine *e, const Comp *c, const char *event, const int32_t *args, int nargs);
uint32_t engine_now(const Engine *e);
/* Host callback +0x38: the hovered component leaves its item (MouseMoveOut) [WSMatem 0x40d3e0]. */
void engine_release_hover(Engine *e);
/* The host passes one POINT to every component's button down [WSMatem 0x40d8b0]: a component
 * that writes into it changes the point for the components routed after it (BitmapHolder). */
void engine_set_click_x(Engine *e, int x);
/* A line in the host's log. */
void engine_logf(Engine *e, const char *fmt, ...);
/* Host callback +0x10: asks every component, the group's first [WSMatem 0x40cfb0]. */
int engine_hit_rect(Engine *e, const int32_t r[4], int depth);
void engine_log(Engine *e, const char *fmt, ...);
/* The DirectSound stand-in, and whether the sound device is open (CreateDirectSound /
 * ReleaseDirectSound). */
#include "engine/mixer.h"
Mixer *engine_mixer(Engine *e);
int engine_dsound(const Engine *e);

/* 8-bit blit into the 640x480 frame (top-down), clipped; src rows bottom-up with `stride`
 * bytes; key < 0x100 transparent, otherwise opaque [WSMatem.exe 0x42dc00]. */
void blit8(uint8_t *dst, int dx, int dy, const uint8_t *src, int sx, int w, int h, int stride, int key);

/* Writes an int through a `&variable` argument (component methods that answer). */
void value_set_ref(Value *v, int32_t x);
/* Writes a string into a CString variable given as an argument (its buffer, in the original). */
void value_set_str(Value *v, const char *s);

/* The glyph renderer FontControl uses for glyphs the pages lack (raster.h); may be NULL. */
typedef struct Raster Raster;
Raster *engine_raster(Engine *e);
/* The current page's palette (256 x RGBX), or NULL. */
const uint8_t *engine_palette(const Engine *e);

/* MSVC _ftol of a float: truncation toward zero. */
int32_t ftol32(float f);

extern const CompOps sprite_ops, bitmap_ops, hotspot_ops, sound_ops;
int sound_create(Comp *c);
void sound_stop_voices(Engine *e, Comp *c);
extern const CompOps tvideo_ops;
int tvideo_create(Comp *c);
void tvideo_stop_voices(Engine *e, Comp *c);
int sprite_create(Comp *c);
int sprite_position(const Comp *c, int id, int32_t *x, int32_t *y, int *visible);
int sprite_hit_point(const Comp *c, int id, int32_t *hx, int32_t *hy);
int bitmap_create(Comp *c);
int hotspot_create(Comp *c);
extern const CompOps edit_ops, text_ops;
int edit_create(Engine *e, Comp *c);
int text_create(Engine *e, Comp *c);
extern const CompOps multi_ops, region_ops;
int multi_create(Comp *c);
int region_create(Comp *c);
/* MS-ADPCM (format tag 2, WAVEFORMATEX `fmt` of fl bytes) to 16-bit PCM; malloc'd, NULL on error. */
int16_t *msadpcm_decode(const uint8_t *data, uint32_t len, const uint8_t *fmt, uint32_t fl, uint32_t *frames_out);
extern const CompOps synchro_ops;
int synchro_create(Engine *e, Comp *c);
extern const CompOps panorama_ops;
int panorama_create(Comp *c);
extern const CompOps vr_ops;
int vr_create(Comp *c);

#endif
