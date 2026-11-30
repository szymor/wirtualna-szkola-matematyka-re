/* Interpreter unit tests: each case runs a small OnOpenPage and checks globals afterwards.
 * Expected values follow the traced semantics in docs/script.md (left-to-right evaluation, result
 * in the left operand's type, the return/&&/|| quirks, …), not C semantics.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "script/interp.h"
#include "script/precompile.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static char msgbox[256];

static int host_builtin(void *ud, int index, Value *args, int nargs, Value *ret, char *err, size_t errlen)
{
    (void)ud, (void)ret, (void)err, (void)errlen;
    if (index == 0 && nargs == 1 && args[0].str)
        snprintf(msgbox, sizeof msgbox, "%s", args[0].str);
    return 1;
}

static int host_rand(void *ud)
{
    (void)ud;
    return 7;
}

static const Var *find(const Interp *in, const char *name)
{
    for (size_t i = 0; i < interp_var_count(in); i++)
        if (strcmp(interp_var(in, i)->name, name) == 0)
            return interp_var(in, i);
    return NULL;
}

/* Runs `globals` as the project script and `page` as a page; returns the interpreter (or NULL). */
static Interp *run(const char *globals, const char *body, PreResult *pre, const char *want_err)
{
    static char page[4096]; /* the precompiler requires OnClosePage */
    snprintf(page, sizeof page, "%svoid OnClosePage(void)\r\n{\r\n}\r\n", body);
    ScriptHost host = {NULL, host_builtin, NULL, host_rand, NULL, NULL};
    Interp *in = interp_new(&host);
    if (!interp_load_project(in, (const uint8_t *)globals, strlen(globals))) {
        printf("FAIL project: %s\n  %s\n", interp_error(in), globals);
        failures++;
        interp_free(in);
        return NULL;
    }
    if (precompile((const uint8_t *)page, strlen(page), NULL, 0, pre) != 0) {
        printf("FAIL precompile: %s\n  %s\n", pre->err, page);
        failures++;
        interp_free(in);
        return NULL;
    }
    interp_set_page(in, (const uint8_t *)page, strlen(page), pre, NULL, 0);
    int ok = interp_open_page(in);
    if (want_err) {
        if (ok || !strstr(interp_error(in), want_err)) {
            printf("FAIL expected error '%s', got '%s'\n  %s\n", want_err, interp_error(in), page);
            failures++;
        }
    } else if (!ok) {
        printf("FAIL OnOpenPage: %s\n  %s\n", interp_error(in), page);
        failures++;
    }
    return in;
}

static void check_int(const char *globals, const char *body, const char *var, int32_t want)
{
    char page[2048];
    snprintf(page, sizeof page, "void OnOpenPage(void)\r\n{\r\n%s\r\n}\r\n", body);
    PreResult pre;
    memset(&pre, 0, sizeof pre);
    Interp *in = run(globals, page, &pre, NULL);
    if (in) {
        const Var *v = find(in, var);
        Value val = {v ? v->type : T_INT, v ? v->bits : 0, NULL, {0}, NULL, 0};
        int32_t got = v ? value_int(&val) : 0;
        if (!v || got != want) {
            printf("FAIL %s: got %d, want %d\n  %s\n", var, got, want, body);
            failures++;
        }
        interp_free(in);
    }
    precompile_free(&pre);
}

static void check_page(const char *globals, const char *page, const char *var, int32_t want)
{
    PreResult pre;
    memset(&pre, 0, sizeof pre);
    Interp *in = run(globals, page, &pre, NULL);
    if (in) {
        const Var *v = find(in, var);
        Value val = {v ? v->type : T_INT, v ? v->bits : 0, NULL, {0}, NULL, 0};
        if (!v || value_int(&val) != want) {
            printf("FAIL %s: got %d, want %d\n  %s\n", var, v ? value_int(&val) : 0, want, page);
            failures++;
        }
        interp_free(in);
    }
    precompile_free(&pre);
}

static void check_str(const char *globals, const char *body, const char *var, const char *want)
{
    char page[2048];
    snprintf(page, sizeof page, "void OnOpenPage(void)\r\n{\r\n%s\r\n}\r\n", body);
    PreResult pre;
    memset(&pre, 0, sizeof pre);
    Interp *in = run(globals, page, &pre, NULL);
    if (in) {
        const Var *v = find(in, var);
        const char *got = v && v->strs ? v->strs[0] : "(none)";
        if (strcmp(got, want) != 0) {
            printf("FAIL %s: got \"%s\", want \"%s\"\n  %s\n", var, got, want, body);
            failures++;
        }
        interp_free(in);
    }
    precompile_free(&pre);
}

static void check_err(const char *globals, const char *body, const char *want)
{
    char page[2048];
    snprintf(page, sizeof page, "void OnOpenPage(void)\r\n{\r\n%s\r\n}\r\n", body);
    PreResult pre;
    memset(&pre, 0, sizeof pre);
    Interp *in = run(globals, page, &pre, want);
    interp_free(in);
    precompile_free(&pre);
}

int main(void)
{
    const char *g = "int r; int a = 5; int b = 3; char c; BYTE y; float f; unsigned u; int arr[4];\r\n"
                    "CString s; CRect rc;\r\n";

    /* evaluation: left to right, no precedence */
    check_int(g, "r = 2 + 3 * 4;", "r", 20);
    check_int(g, "r = 2 + (3 * 4);", "r", 14);
    check_int(g, "r = 10 - 2 - 3;", "r", 5);
    check_int(g, "r = a < b + 10;", "r", 10); /* (a<b)=0, then +10 */
    check_int(g, "r = -a;", "r", 0);   /* '-' starts a numeric literal: atoi("-a") (unused on the disc) */
    check_int(g, "r = -7 + a;", "r", -2);
    check_int(g, "r = a -;", "r", -5); /* trailing '-' negates */
    check_int(g, "r = 7 / 2;", "r", 3);
    check_int(g, "r = 0x1F;", "r", 31);
    /* && and || short-circuit and drop the accumulator */
    check_int(g, "r = 0 && 5;", "r", 0);
    check_int(g, "r = 2 && 5;", "r", 5);
    check_int(g, "r = 2 || 5;", "r", 2);
    check_int(g, "r = 0 || 5;", "r", 5);
    /* types: result in the left operand's type */
    check_int(g, "c = 100; c += 100;", "c", -56);
    check_int(g, "y = 200; y += 100;", "y", 44);
    check_int(g, "f = 2.5; r = 1 + f;", "r", 3);   /* float to int: truncation */
    check_int(g, "f = 7.9; r = f;", "r", 7);
    check_int(g, "u = 0 - 1; r = u / 2;", "r", 0x7fffffff); /* unsigned division */
    check_int(g, "c = 300;", "c", 44);
    /* assignment operators */
    check_int(g, "r = 4; r *= 3; r -= 2; r++; r--; r++;", "r", 11);
    check_int(g, "arr[2] = 9; r = arr[2] + arr[1];", "r", 9);
    /* control flow */
    check_int(g, "if (a > b) r = 1; else r = 2;", "r", 1);
    check_int(g, "if (a < b) r = 1; else r = 2;", "r", 2);
    check_int(g, "if (a < b) { r = 1; } else { r = 2; }", "r", 2);
    check_int(g, "r = 0; while (r < 10) { r++; if (r == 4) break; }", "r", 4);
    check_int(g, "int i = 0; r = 0; while (i < 5) { i++; if (i == 2) continue; r += i; }", "r", 13);
    check_int(g, "switch (b) { case 1: r = 10; break; case 3: r = 30; break; default: r = 99; }", "r", 30);
    check_int(g, "switch (a) { case 1: r = 10; break; default: r = 99; }", "r", 99);
    check_int(g, "switch (1) { case 1: r = 10; case 2: r = 20; break; }", "r", 20); /* fall-through */
    check_int(g, "r = Random(10, 20);", "r", 17); /* 10 + 7 % 11 */
    /* functions: parameters, return, return quirk */
    check_page(g,
               "int Add(int p1, int p2)\r\n{\r\n   return p1 + p2;\r\n}\r\n"
               "void OnOpenPage(void)\r\n{\r\n   r = Add(a, 4);\r\n}\r\n",
               "r", 9);
    check_page(g,
               "int Q(int x)\r\n{\r\n   return (x)+100;\r\n}\r\n"
               "void OnOpenPage(void)\r\n{\r\n   r = Q(1);\r\n}\r\n",
               "r", 100); /* `return (a)+b` returns b */
    check_page(g,
               "void Set()\r\n{\r\n   int local = 3;\r\n   r = local;\r\n}\r\n"
               "void OnOpenPage(void)\r\n{\r\n   Set();\r\n}\r\n",
               "r", 3);
    /* CString / CRect */
    check_str(g, "s.Format(\"%d-%s-%c-%02d\", 42, \"ab\", 65, 7);", "s", "42-ab-A-07");
    check_str(g, "s.SetString(\"hello\"); s.SetBufferLength(3); s.ReleaseBuffer();", "s", "hel");
    check_int(g, "s.SetString(\"abc\"); r = s.GetLength();", "r", 3);
    check_int(g, "s.SetString(\"abc\"); r = s.Compare(\"abd\");", "r", -1);
    check_int(g, "s.SetString(\"ABC\"); r = s.CompareNoCase(\"abc\");", "r", 0);
    check_int(g, "rc.SetRect(10, 20, 50, 80); r = rc.Width() * 1000 + rc.Height();", "r", 40060);
    check_int(g, "rc.SetRect(10, 20, 50, 80); r = rc.PtInRect(10, 79);", "r", 1);
    check_int(g, "rc.SetRect(10, 20, 50, 80); rc.left = 5; r = rc.left + rc.right;", "r", 55);
    check_int(g, "rc.SetRect(0, 0, 10, 10); rc.OffsetRect(5, 5); r = rc.bottom;", "r", 15);
    /* globals survive; project initialisers */
    check_int(g, "r = a + b;", "r", 8);
    /* errors */
    check_err(g, "r = 1", "missing ';'");
    check_err(g, "nonsense;", "Unrecognize command");
    check_err(g, "r = 1 *;", "Bad operand");
    check_err(g, "r = arr[4];", "Array size access error");
    check_err(g, "break;", "Illegal break");
    check_err(g, "r = s;", "Variable conversion error");

    if (failures)
        printf("%d failures\n", failures);
    else
        printf("all interpreter tests passed\n");
    return failures != 0;
}
