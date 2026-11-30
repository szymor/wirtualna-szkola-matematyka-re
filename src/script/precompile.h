/* Script precompiler: the four load-time passes of the original [code 0x425fd0], run on every page
 * load and after LoadGroup. Rules: docs/script.md ("Precompiler"). Python reference:
 * tools/script_pre.py (verified against the tables stored in all 250 pages).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef WSM_SCRIPT_PRECOMPILE_H
#define WSM_SCRIPT_PRECOMPILE_H

#include <stddef.h>
#include <stdint.h>

enum {
    EV_ONTIMER, EV_ONKEYDOWN, EV_ONKEYUP, EV_ONLBUTTONDOWN, EV_ONLBUTTONUP, EV_ONRBUTTONDOWN,
    EV_ONRBUTTONUP, EV_ONCLOSEPAGE, EV_ONOPENPAGE, EV_ONMOUSEMOVESTART, EV_ONMOUSEMOVESTOP, EV_COUNT
};
extern const char *const pre_event_names[EV_COUNT];
extern const char *const pre_type_names[12];

typedef struct {
    uint32_t value, offset;
} PreCase;

typedef struct {
    uint32_t start, end, deflt; /* offsets of '{', after the switch, of the default body (0 = none) */
    PreCase *cases;
    size_t ncases;
} PreSwitch;

typedef struct {
    uint32_t offset, type; /* name offset, index into pre_type_names */
} PreFunc;

/* One component as the precompiler sees it: script name and event names. Callers pass the page's
 * components followed by those of the loaded group (named "Group.<name>"). */
typedef struct {
    const uint8_t *name;
    size_t name_len;
    const uint8_t *const *events;
    const size_t *event_lens;
    size_t nevents;
} PreComponent;

typedef struct {
    uint32_t handlers[EV_COUNT]; /* source offsets, 0 = no handler */
    PreSwitch *switches;
    size_t nswitches;
    PreFunc funcs[100];
    size_t nfuncs;
    uint32_t *event_offsets; /* [component][event] flattened; 0 = not bound */
    size_t nevent_offsets;
    char err[128];
} PreResult;

/* Returns 0 on success; on failure r->err holds the original's message. */
int precompile(const uint8_t *src, size_t len, const PreComponent *comps, size_t ncomps, PreResult *r);
void precompile_free(PreResult *r);

#endif
