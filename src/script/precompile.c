/* SPDX-License-Identifier: GPL-3.0-or-later
 * Port of tools/script_pre.py; see that file and docs/script.md for the rules and addresses. */
#include "script/precompile.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const pre_event_names[EV_COUNT] = {
    "OnTimer", "OnKeyDown", "OnKeyUp", "OnLButtonDown", "OnLButtonUp", "OnRButtonDown",
    "OnRButtonUp", "OnClosePage", "OnOpenPage", "OnMouseMoveStart", "OnMouseMoveStop"};
const char *const pre_type_names[12] = {"char", "int", "long", "float", "unsigned", "UINT",
                                        "BYTE", "BOOL", "void", "CString", "CRect", "CVarStorage"};
static const char *const keywords[9] = {"break", "continue", "else", "switch", "case",
                                        "default", "if", "return", "while"};
static const char *const builtins[18] = {
    "MessageBox", "Random", "FadeScreen", "LoadPage", "Exit", "SetTimer", "SetCursor",
    "CreateDirectSound", "ReleaseDirectSound", "EnableScreen", "DisableScreen", "ShowBuffer",
    "IsProject", "Debug", "LoadGroup", "CloseGroup", "SetDisplayMode", "PrintBuffer"};

typedef struct {
    const uint8_t *s;
    size_t end;
    jmp_buf fail;
    char *err;
} Src;

static void fail(Src *x, const char *msg)
{
    snprintf(x->err, 128, "%s", msg);
    longjmp(x->fail, 1);
}

/* Word characters [code 0x417380]: ASCII alnum, '_', '"', CP1250 Polish letters. */
static int is_word(uint8_t c)
{
    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '"')
        return 1;
    static const uint8_t pl[] = {0xB9, 0xA5, 0xCA, 0xEA, 0xD3, 0xF3, 0x8C, 0x9C, 0xA3,
                                 0xB3, 0xAF, 0xBF, 0x8F, 0x9F, 0xC6, 0xE6, 0xD1, 0xF1};
    return memchr(pl, c, sizeof pl) != NULL;
}

static int is_op(uint8_t c) { return c && strchr("*/+-=&|!~^<>", c) != NULL; }
static int is_ws(uint8_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

/* FUN_004107e0: skip one comment at pos. Returns 1 ok / 0 error (unterminated). */
static int skip_comment(Src *x, size_t *pos)
{
    const uint8_t *s = x->s;
    size_t p = *pos, end = x->end;
    if (s[p] != '/')
        return 1;
    if (p + 1 < end && s[p + 1] == '*') {
        p += 2;
        if (p >= end) {
            *pos = p;
            return 0;
        }
        while (!(s[p] == '*' && p + 1 < end && s[p + 1] == '/')) {
            if (++p >= end) {
                *pos = p;
                return 0;
            }
        }
        *pos = p + 2;
        return 1;
    }
    if (p + 1 < end && s[p + 1] == '/') {
        for (p += 2; p < end; p++)
            if (s[p] == '\n') {
                *pos = p;
                return 1;
            }
        *pos = p;
        return 0;
    }
    return 1;
}

/* Inline tokenizer of the passes: length at pos and the "next char" (0 for whitespace). */
static size_t pass_token(const Src *x, size_t pos, int *c)
{
    const uint8_t *s = x->s;
    size_t p = pos, n = 0;
    if (is_ws(s[pos])) {
        *c = 0;
        return 0;
    }
    while (p < x->end && is_word(s[p]))
        p++, n++;
    if (n == 0) {
        while (p < x->end && is_op(s[p]))
            p++, n++;
        if (n == 0) {
            *c = s[p];
            return 1;
        }
    }
    while (p < x->end && (s[p] == ' ' || s[p] == '\t'))
        p++;
    *c = p < x->end ? s[p] : 0;
    return n;
}

/* FUN_00417380: skip whitespace/comments; returns next char (-1 at end), sets *pos and *len. */
static int peek(Src *x, size_t *pos, size_t *len)
{
    const uint8_t *s = x->s;
    size_t p = *pos, end = x->end;
    *len = 0;
    if (p >= end)
        return -1;
    for (;;) {
        if (s[p] == '/' && p + 1 < end && s[p + 1] == '*') {
            p += 2;
            if (p >= end)
                fail(x, "Unexpected end of file found. Comment error");
            while (!(s[p] == '*' && p + 1 < end && s[p + 1] == '/'))
                if (++p >= end)
                    fail(x, "Unexpected end of file found. Comment error");
            p += 2;
        } else if (s[p] == '/' && p + 1 < end && s[p + 1] == '/') {
            p += 2;
            if (p >= end)
                fail(x, "Unexpected end of file found. Comment error");
            while (s[p] != '\n')
                if (++p >= end)
                    fail(x, "Unexpected end of file found. Comment error");
        }
        if (p >= end) {
            *pos = p;
            return -1;
        }
        if (is_ws(s[p])) {
            if (++p >= end) {
                *pos = p;
                return -1;
            }
            continue;
        }
        break;
    }
    *pos = p;
    size_t q = p, n = 0;
    while (q < end && is_word(s[q]))
        q++, n++;
    if (n == 0) {
        while (q < end && is_op(s[q])) {
            n++;
            if (s[q] == '=') {
                q++;
                break;
            }
            q++;
        }
        if (n == 0) {
            *len = 1;
            return s[q];
        }
    }
    *len = n;
    return q >= end ? -1 : s[q];
}

static int match(const Src *x, size_t pos, size_t n, const char *const *table, int count)
{
    for (int i = 0; i < count; i++)
        if (strlen(table[i]) == n && memcmp(x->s + pos, table[i], n) == 0)
            return i;
    return -1;
}

/* FUN_00412bb0 as used by the passes: expect '(' and return the matching ')' (raw count). */
static size_t paren(Src *x, size_t pos)
{
    size_t n;
    peek(x, &pos, &n);
    if (pos >= x->end || x->s[pos] != '(')
        fail(x, "Function argument error");
    int depth = 0;
    for (size_t p = pos; p < x->end; p++) {
        if (x->s[p] == '(')
            depth++;
        if (x->s[p] == ')' && --depth == 0)
            return p;
    }
    fail(x, "Unexpected end of file. Can't find function argument");
    return 0;
}

static uint32_t int_literal(Src *x, size_t *pos)
{
    size_t n, p;
    peek(x, pos, &n);
    p = *pos;
    int neg = 0;
    if (x->s[p] == '-') {
        neg = 1;
        p++;
    }
    size_t q = p;
    uint32_t v = 0;
    while (q < x->end && x->s[q] >= '0' && x->s[q] <= '9')
        v = v * 10 + (uint32_t)(x->s[q++] - '0');
    if (q == p)
        fail(x, "case label is not an integer literal (unsupported here)");
    peek(x, &q, &n);
    *pos = q;
    return neg ? (uint32_t)(0u - v) : v;
}

static void pass1(Src *x, const PreComponent *comps, size_t ncomps, PreResult *r, const size_t *base)
{
    const uint8_t *s = x->s;
    size_t end = x->end, pos = 0;
    static const char group[] = "Group.";
    while (pos < end) {
        int ok = skip_comment(x, &pos);
        size_t n = 0;
        if (ok && pos < end) {
            int c;
            n = pass_token(x, pos, &c);
            if (c == '.' && n <= 6 && memcmp(s + pos, group, n) == 0) {
                /* "Group.<name>": extended over the dot and the next word, then matched against
                 * the group's components (stored as "Group.<name>") [code 0x4268c0] */
                n++;
                while (pos + n < end && is_word(s[pos + n]))
                    n++;
            }
            if (c == '.') { /* one list (page, then group components) serves both branches */
                for (size_t ci = 0; ci < ncomps; ci++) {
                    const PreComponent *k = &comps[ci];
                    if (k->name_len != n || memcmp(s + pos, k->name, n) != 0)
                        continue;
                    pos = pos + n + 1;
                    size_t n2 = 0;
                    if (pos < end && !is_ws(s[pos])) {
                        size_t p = pos;
                        while (p < end && is_word(s[p]))
                            p++, n2++;
                        if (n2 == 0) {
                            while (p < end && is_op(s[p]))
                                p++, n2++;
                            if (n2 == 0)
                                n2 = 1;
                        }
                    }
                    n = n2;
                    for (size_t ei = 0; ei < k->nevents; ei++)
                        if (k->event_lens[ei] == n && pos + n <= end && memcmp(s + pos, k->events[ei], n) == 0)
                            r->event_offsets[base[ci] + ei] = (uint32_t)(pos + n);
                }
            }
            pos += n;
        }
        pos += 1;
    }
}

static void pass2(Src *x, PreResult *r)
{
    const uint8_t *s = x->s;
    size_t end = x->end, pos = 0, restart = 0, cap = 0;
    PreSwitch *cur = NULL;
    size_t curcap = 0;
    int depth = 0;
    for (;;) {
        int ok = skip_comment(x, &pos);
        if (ok) {
            int c;
            size_t n = pass_token(x, pos, &c), m;
            int handled = 0;
            if (c == '(') {
                int kw = match(x, pos, n, keywords, 9);
                if (kw == 3 && !cur) {
                    pos += n;
                    size_t close = paren(x, pos);
                    pos = s[close] == ')' ? close + 1 : close;
                    if (peek(x, &pos, &m) != '{')
                        fail(x, "Syntax error: Missing '{'");
                    if (r->nswitches > 99)
                        fail(x, "Too many switches");
                    if (r->nswitches == cap) {
                        cap = cap ? cap * 2 : 16;
                        PreSwitch *p = realloc(r->switches, cap * sizeof *p);
                        if (!p)
                            fail(x, "out of memory");
                        r->switches = p;
                    }
                    cur = &r->switches[r->nswitches];
                    memset(cur, 0, sizeof *cur);
                    curcap = 0;
                    cur->start = (uint32_t)pos;
                    depth = 1;
                    restart = pos + 1;
                    pos = restart;
                    handled = 1;
                }
            } else if (c == '{') {
                if (cur)
                    depth++;
            } else if (c == '}') {
                if (cur && --depth == 0) {
                    pos += 1;
                    peek(x, &pos, &n);
                    cur->end = (uint32_t)pos;
                    r->nswitches++;
                    cur = NULL;
                    pos = restart;
                }
            } else if (cur && depth == 1) {
                int kw = match(x, pos, n, keywords, 9);
                if (kw == 4) {
                    pos += n;
                    uint32_t v = int_literal(x, &pos);
                    if (peek(x, &pos, &m) != ':')
                        fail(x, "Syntax error: Missing ':'");
                    pos += 1;
                    peek(x, &pos, &m);
                    if (cur->ncases == curcap) {
                        curcap = curcap ? curcap * 2 : 8;
                        PreCase *p = realloc(cur->cases, curcap * sizeof *p);
                        if (!p)
                            fail(x, "out of memory");
                        cur->cases = p;
                    }
                    cur->cases[cur->ncases].value = v;
                    cur->cases[cur->ncases++].offset = (uint32_t)pos;
                    pos -= 1;
                    handled = 1;
                } else if (kw == 5) {
                    pos += n;
                    if (peek(x, &pos, &n) != ':')
                        fail(x, "Syntax error: Missing ':'");
                    pos += 1;
                    peek(x, &pos, &n);
                    cur->deflt = (uint32_t)pos;
                }
            }
            if (!handled)
                pos += n;
        }
        pos += 1;
        if (pos >= end)
            break;
    }
    if (cur) {
        r->nswitches++; /* so precompile_free releases its cases */
        fail(x, "Unexpected end of file: Missing '}' in switch");
    }
}

static const char *const missing = "Syntax error: Missing '(' or ')' or '{' or '}'";

static size_t mouse_handler(Src *x, size_t pos, size_t n, uint32_t *slot)
{
    size_t m;
    pos += n;
    if (peek(x, &pos, &m) != '(')
        fail(x, "Syntax error");
    *slot = (uint32_t)pos;
    pos += 1;
    for (int i = 0; i < 2; i++) {
        if (peek(x, &pos, &m) < 0)
            fail(x, "Syntax error");
        if (pos + 3 > x->end || memcmp(x->s + pos, "int", 3) != 0) {
            *slot = 0;
            fail(x, "Function argument error");
        }
        pos += 3;
        if (peek(x, &pos, &m) < 0)
            fail(x, "Syntax error");
        int c;
        pos += pass_token(x, pos, &c);
        if (peek(x, &pos, &m) != (i == 0 ? ',' : ')')) {
            *slot = 0;
            fail(x, "Syntax error");
        }
        pos += 1;
    }
    if (peek(x, &pos, &m) != '{')
        fail(x, "Syntax error");
    pos += 1;
    if (peek(x, &pos, &m) == '}')
        *slot = 0;
    return pos + m;
}

static void pass3(Src *x, PreResult *r)
{
    size_t end = x->end, pos = 0, n;
    int seen_close = 0;
    char msg[64];
    while (pos < end) {
        if (!skip_comment(x, &pos))
            break;
        int c;
        n = pass_token(x, pos, &c);
        if (c == '(') {
            int ev = match(x, pos, n, pre_event_names, EV_COUNT);
            if (ev >= 0 && r->handlers[ev] && ev != EV_ONCLOSEPAGE) {
                snprintf(msg, sizeof msg, "Too many %s() functions", pre_event_names[ev]);
                fail(x, msg);
            }
            switch (ev) {
            case EV_ONTIMER:
            case EV_ONMOUSEMOVESTART:
            case EV_ONMOUSEMOVESTOP:
                pos += n;
                if (peek(x, &pos, &n) != '(')
                    fail(x, missing);
                r->handlers[ev] = (uint32_t)pos;
                pos += 1;
                break;
            case EV_ONKEYDOWN:
            case EV_ONKEYUP:
            case EV_ONCLOSEPAGE: {
                if (ev == EV_ONCLOSEPAGE) {
                    if (r->handlers[ev])
                        fail(x, "Too many OnClosePage() functions");
                    seen_close = 1;
                }
                const char *argtype = ev == EV_ONCLOSEPAGE ? "void" : "UINT";
                size_t al = strlen(argtype);
                pos += n;
                if (peek(x, &pos, &n) != '(')
                    fail(x, missing);
                r->handlers[ev] = (uint32_t)pos;
                if (pos + 1 + al > end || memcmp(x->s + pos + 1, argtype, al) != 0) {
                    snprintf(msg, sizeof msg, "Fun %s argument error", pre_event_names[ev]);
                    fail(x, msg);
                }
                pos = pos + 1 + al;
                if (ev != EV_ONCLOSEPAGE) {
                    if (peek(x, &pos, &n) < 0)
                        fail(x, missing);
                    pos += pass_token(x, pos, &c);
                }
                if (peek(x, &pos, &n) != ')')
                    fail(x, missing);
                pos += 1;
                if (peek(x, &pos, &n) != '{')
                    fail(x, missing);
                pos += 1;
                if (peek(x, &pos, &n) == '}')
                    r->handlers[ev] = 0;
                break;
            }
            case EV_ONLBUTTONDOWN:
            case EV_ONLBUTTONUP:
            case EV_ONRBUTTONDOWN:
            case EV_ONRBUTTONUP:
                pos = mouse_handler(x, pos, n, &r->handlers[ev]);
                n = 0;
                break;
            case EV_ONOPENPAGE: {
                pos += n;
                size_t close = paren(x, pos);
                pos = close + 1;
                if (peek(x, &pos, &n) != '{')
                    fail(x, "Syntax error: Missing '{'");
                pos += 1;
                peek(x, &pos, &n);
                r->handlers[ev] = (uint32_t)pos;
                break;
            }
            default:
                break;
            }
        }
        pos = pos + n + 1;
    }
    if (!r->handlers[EV_ONOPENPAGE])
        fail(x, "Can't find OnOpenPage() function");
    if (!seen_close)
        fail(x, "Can't find OnClosePage() function");
}

static void pass4(Src *x, PreResult *r)
{
    const uint8_t *s = x->s;
    size_t end = x->end, pos = 0;
    while (pos < end) {
        if (!skip_comment(x, &pos))
            break;
        size_t n = 0;
        int c = 0;
        if (pos < end)
            n = pass_token(x, pos, &c);
        if (pos < end && is_word(s[pos])) {
            int t = match(x, pos, n, pre_type_names, 12);
            if (t >= 0) {
                pos += n;
                size_t m;
                if (peek(x, &pos, &m) < 0)
                    break;
                n = pass_token(x, pos, &c);
                if (c == '(' && match(x, pos, n, builtins, 18) == -1 &&
                    match(x, pos, n, pre_event_names, EV_COUNT) == -1 && r->nfuncs < 100) {
                    r->funcs[r->nfuncs].offset = (uint32_t)pos;
                    r->funcs[r->nfuncs++].type = (uint32_t)t;
                }
            }
            pos += n;
        }
        pos += 1;
    }
}

int precompile(const uint8_t *src, size_t len, const PreComponent *comps, size_t ncomps, PreResult *r)
{
    memset(r, 0, sizeof *r);
    Src x;
    x.s = src;
    x.end = len;
    x.err = r->err;
    size_t total = 0;
    size_t *base = calloc(ncomps + 1, sizeof *base);
    if (!base) {
        snprintf(r->err, sizeof r->err, "out of memory");
        return -1;
    }
    for (size_t i = 0; i < ncomps; i++) {
        base[i] = total;
        total += comps[i].nevents;
    }
    r->event_offsets = calloc(total + 1, sizeof *r->event_offsets);
    r->nevent_offsets = total;
    if (!r->event_offsets || setjmp(x.fail)) {
        if (!r->err[0])
            snprintf(r->err, sizeof r->err, "out of memory");
        free(base);
        return -1;
    }
    if (len) {
        pass1(&x, comps, ncomps, r, base);
        pass2(&x, r);
        pass3(&x, r);
        pass4(&x, r);
    } else {
        fail(&x, "Can't find OnOpenPage() function");
    }
    free(base);
    return 0;
}

void precompile_free(PreResult *r)
{
    for (size_t i = 0; i < r->nswitches; i++)
        free(r->switches[i].cases);
    free(r->switches);
    free(r->event_offsets);
    r->switches = NULL;
    r->event_offsets = NULL;
    r->nswitches = 0;
}
