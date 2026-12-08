/* Engine: the original player's document + view logic without a window (docs/engine.md).
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The front end calls engine_update() with a millisecond clock (real or virtual) and forwards
 * input; the engine runs scripts, timers, deferred actions, fades and movies, and renders an
 * RGB frame. No SDL here: audio goes out through EngineHost. */
#ifndef WSM_ENGINE_ENGINE_H
#define WSM_ENGINE_ENGINE_H

#include "vfs/vfs.h"

#include <stddef.h>
#include <stdint.h>

#define ENGINE_W 640
#define ENGINE_H 480

typedef struct {
    void *ud;
    /* Movie sound: signed 16-bit PCM, queued in playback order; clear on stop. */
    void (*audio)(void *ud, const int16_t *pcm, size_t samples, int rate, int channels);
    void (*audio_clear)(void *ud);
    void (*log)(void *ud, const char *msg);
    /* MSVCRT rand(); NULL = the engine's own LCG (seed from engine_new). */
    int (*rand)(void *ud);
    /* Directory for the user data files (CVarStorage), ending in a separator; NULL = in memory. */
    const char *save_dir;
    /* Font directories searched for glyphs the pages lack (the player's own Windows fonts
     * first, free fallbacks after; decision D6). */
    const char *const *font_dirs;
    int nfont_dirs;
    /* PrintBuffer: the picture the original sends to the printer (port: saved as a PNG), packed
     * RGB, `w` x `h`. NULL = nothing happens. */
    void (*print)(void *ud, const uint8_t *rgb, int w, int h);
} EngineHost;

enum { EM_MOVE, EM_LDOWN, EM_LUP, EM_LDBLCLK, EM_RDOWN, EM_RUP };

typedef struct Engine Engine;

Engine *engine_new(Vfs *vfs, const EngineHost *host, uint32_t seed, char *err, size_t errlen);
void engine_free(Engine *e);

/* Loads START.PRJ, runs it, opens the first page. 0 on success. */
int engine_start(Engine *e, uint64_t now_ms);
/* The same, opening `page` (a DATA file name, e.g. "PAGE5.BDF") instead of the project's first
 * page (port addition for tests and the page survey; NULL = the first page). */
int engine_start_at(Engine *e, uint64_t now_ms, const char *page);
/* Advances timers (100 ms housekeeping, script timer), fades, the movie, mouse-stop timeout. */
void engine_update(Engine *e, uint64_t now_ms);
/* Mouse in page coordinates (EM_*); keys as Windows virtual-key codes. */
void engine_mouse(Engine *e, int kind, int x, int y, uint64_t now_ms);
/* Where the pointer rests, without a mouse event (window coordinates): the original only learns of
 * the pointer from WM_MOUSEMOVE, so nothing hovers until it moves. */
void engine_pointer_at(Engine *e, int x, int y);
void engine_key(Engine *e, int down, uint32_t vk, uint64_t now_ms);
/* WM_CHAR: a CP1250 character (also 8 Backspace, 9 Tab, 13 Enter, 27 Esc), sent after the key
 * down that produced it. */
void engine_char(Engine *e, uint8_t ch, uint64_t now_ms);

/* Renders the current screen as RGB24 (ENGINE_W x ENGINE_H, `pitch` bytes per row). */
void engine_render(Engine *e, uint8_t *rgb, int pitch);
/* 1 if the system cursor is shown (no script cursor set). */
int engine_system_cursor(const Engine *e);

/* Set after Exit() or a script error (the original quits after "Script code error"). */
int engine_finished(const Engine *e);
/* The program closes (window closed, or after Exit()): OnClosePage, then the project's close page
 * (START.PRJ: CLOSE.BDF, whose OnOpenPage saves the player's data) opens and closes
 * [code 0x4091e0]. Once; the engine is finished afterwards. */
void engine_quit(Engine *e);
const char *engine_error(const Engine *e); /* "" if none */
/* A script variable's current value as text, for test scripts (tools/wine/scenario.py `{…}`):
 * NAME, NAME[i], NAME.field or NAME[i].field (field: left, top, right, bottom); the most recently
 * declared variable of that name. Returns 0 if there is none. */
int engine_var_text(const Engine *e, const char *spec, char *out, size_t n);
const char *engine_page(const Engine *e);  /* current page file name, "" if none */

/* Counters for tests and the player's log. */
typedef struct {
    unsigned long page_changes, handlers, ticks, unimplemented_calls;
} EngineStats;
EngineStats engine_stats(const Engine *e);

#endif
