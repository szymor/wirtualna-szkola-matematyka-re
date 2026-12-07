/* CVarStorage user data file (storage.c).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef WSM_ENGINE_STORAGE_H
#define WSM_ENGINE_STORAGE_H

#include "script/interp.h"

#include <stddef.h>
#include <stdint.h>

typedef struct {
    const Var *owner;
    char path[600]; /* "" = in memory only */
    uint8_t *buf;
    size_t len, cap, cursor;
    int open;
} Store;

int store_open(Store *s, const char *dir, const char *name);
void store_close(Store *s);
/* Forgets the data without writing it (the variable going away: the original has no destructor
 * that closes; only CloseStorage and a new OpenStorage write) [callers of 0x42c0d0]. */
void store_discard(Store *s);
void store_empty(Store *s);
void store_section(Store *s, const char *name);
void store_close_section(Store *s);
void store_delete_section(Store *s, const char *name);
int store_save(Store *s, const Var *v);
int store_load(Store *s, Var *v);

#endif
