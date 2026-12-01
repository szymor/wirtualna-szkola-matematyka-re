/* Script interpreter: walks the page script text with the original's rules (docs/script.md).
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The engine plugs in through ScriptHost (built-ins, component calls, random numbers, errors).
 * All addresses cited in interp.c are in WSMatem.exe. */
#ifndef WSM_SCRIPT_INTERP_H
#define WSM_SCRIPT_INTERP_H

#include "script/precompile.h"

#include <stddef.h>
#include <stdint.h>

/* Type codes (index into pre_type_names); 12/13 = reference to a numeric / object variable. */
enum {
    T_CHAR, T_INT, T_LONG, T_FLOAT, T_UNSIGNED, T_UINT, T_BYTE, T_BOOL, T_VOID,
    T_CSTRING, T_CRECT, T_STORAGE, T_REFNUM, T_REFOBJ
};

typedef struct Var Var;

typedef struct {
    int type;
    uint32_t bits;      /* numeric value (char/BYTE in the low byte, float as IEEE bits) */
    char *str;          /* T_CSTRING (malloc'd, NUL-terminated) */
    int32_t rect[4];    /* T_CRECT: left, top, right, bottom */
    Var *ref;           /* T_REFNUM / T_REFOBJ: referenced variable */
    int32_t ref_index;  /* element index, -1 for a scalar */
} Value;

struct Var {
    char *name;
    int type;
    int32_t count;      /* 0 = scalar */
    uint32_t bits;      /* scalar numeric */
    uint32_t *nums;     /* numeric array */
    char **strs;        /* CString scalar = strs[0]; arrays */
    int32_t (*rects)[4];/* CRect scalar = rects[0]; arrays */
    int storage;        /* CVarStorage handle (host side) */
};

/* One component as scripts see it (page or group): name, methods with their argument types. */
typedef struct {
    const char *name;
    size_t nmethods;
    const char *const *methods;
    const uint8_t *const *method_argtypes; /* VARTYPE codes, NUL-terminated */
} ScriptComponent;

typedef struct ScriptHost {
    void *ud;
    /* Built-in index (pre order: MessageBox 0 … PrintBuffer 17); args already evaluated.
     * Returns 1 ok, 0 error (message in err), 2 = stop the handler (LoadPage, Exit). ret may be set. */
    int (*builtin)(void *ud, int index, Value *args, int nargs, Value *ret, char *err, size_t errlen);
    /* Component method call; refs in args may be written back by the host. Returns 1 ok / 0 error. */
    int (*component_call)(void *ud, int group, int comp, const char *method, Value *args, int nargs,
                          char *err, size_t errlen);
    int (*rand)(void *ud); /* MSVCRT rand(): 0..32767 */
    /* CVarStorage method (index as in the CVarStorage table: OpenStorage 0 … LoadVar 7) on the
     * storage handle of `obj`; `name` for OpenStorage, OpenSection, DeleteSection, `var` for SaveVar/LoadVar.
     * Returns 1 ok / 0 error; *ret for OpenStorage (1/0). method -1: the variable is freed. */
    int (*storage)(void *ud, int method, Var *obj, const char *name, Var *var, int32_t *ret);
    /* OnClosePage runner for LoadPage (the engine calls interp_call on the handler); 1 ok. */
    int (*close_page)(void *ud);
} ScriptHost;

typedef struct Interp Interp;

Interp *interp_new(const ScriptHost *host);
void interp_free(Interp *in);

/* Project script: frees all variables, runs `src` as a block, declares the globals (0x427e70). */
int interp_load_project(Interp *in, const uint8_t *src, size_t len);

/* Page: precompile tables (owned by caller, must outlive use), components for calls. */
void interp_set_page(Interp *in, const uint8_t *src, size_t len, const PreResult *pre,
                     const ScriptComponent *comps, size_t ncomps);
void interp_set_groups(Interp *in, const ScriptComponent *comps, size_t ncomps);

/* Runs OnOpenPage (0x41a550): frees page variables, runs the body without a call frame. */
int interp_open_page(Interp *in);
/* Calls a handler / function whose '(' (or name end) is at `offset` with numeric int args. */
int interp_call(Interp *in, uint32_t offset, const int32_t *args, int nargs);

/* Port-side safety net for tools: fail after `limit` statements (0 = unlimited); resets the count. */
void interp_set_step_limit(Interp *in, unsigned long limit);

const char *interp_error(const Interp *in); /* "" if none; includes " in line:N" */
int interp_stopped(const Interp *in);        /* stop flag (LoadPage/Exit) */
/* How often a CRect array was read with a negative index (stand-in values, see interp.c). */
unsigned long interp_negative_reads(const Interp *in);
size_t interp_var_count(const Interp *in);
const Var *interp_var(const Interp *in, size_t i);

/* Value helpers for hosts. */
int32_t value_int(const Value *v);
void value_free(Value *v);

#endif
