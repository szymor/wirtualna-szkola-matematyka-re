/* Script views of a page's and a group's components: the precompiler's event lists and the
 * interpreter's method tables (docs/script.md §3, §6).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef WSM_SCRIPT_BIND_H
#define WSM_SCRIPT_BIND_H

#include "formats/bdf.h"
#include "script/interp.h"
#include "script/precompile.h"

/* Precompiler view: page components, then those of the group (may be NULL). */
typedef struct {
    PreComponent *pc;
    const uint8_t **evn;
    size_t *evl;
    size_t n;
} PreList;

int prelist_build(PreList *l, const BdfPage *page, const BdfPage *group);
void prelist_free(PreList *l);

/* Interpreter view of one component list (method names NUL-terminated copies). */
typedef struct {
    ScriptComponent *sc;
    size_t n;
} CompTable;

int comptable_build(const BdfPage *pg, CompTable *t);
void comptable_free(CompTable *t);

#endif
