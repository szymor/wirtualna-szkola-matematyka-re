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
#define FRAME_H ENGINE_H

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
    /* Script method; returns 0 if the method is not implemented (the engine logs it). */
    int (*call)(Engine *e, Comp *c, const char *method, Value *args, int nargs);
    void (*free)(Comp *c);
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
void engine_log(Engine *e, const char *fmt, ...);

/* 8-bit blit into the 640x480 frame (top-down), clipped; src rows bottom-up with `stride`
 * bytes; key < 0x100 transparent, otherwise opaque [WSMatem.exe 0x42dc00]. */
void blit8(uint8_t *dst, int dx, int dy, const uint8_t *src, int sx, int w, int h, int stride, int key);

/* Writes an int through a `&variable` argument (component methods that answer). */
void value_set_ref(Value *v, int32_t x);

/* MSVC _ftol of a float: truncation toward zero. */
int32_t ftol32(float f);

extern const CompOps sprite_ops, bitmap_ops;
int sprite_create(Comp *c);
int bitmap_create(Comp *c);

#endif
