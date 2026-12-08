/* SPDX-License-Identifier: GPL-3.0-or-later
 * Script interpreter. It walks the script text with the rules of docs/script.md; function names
 * follow the original's routines (addresses in WSMatem.exe). Positions are byte offsets. */
#include "script/interp.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_VARS 1000

static const char *const keywords[9] = {"break", "continue", "else", "switch", "case",
                                        "default", "if", "return", "while"};
static const char *const builtins[18] = {
    "MessageBox", "Random", "FadeScreen", "LoadPage", "Exit", "SetTimer", "SetCursor",
    "CreateDirectSound", "ReleaseDirectSound", "EnableScreen", "DisableScreen", "ShowBuffer",
    "IsProject", "Debug", "LoadGroup", "CloseGroup", "SetDisplayMode", "PrintBuffer"};
static const char *const assign_ops[7] = {"*=", "/=", "+=", "-=", "=", "++", "--"};
static const char *const cstring_methods[9] = {"GetLength", "Empty", "Compare", "CompareNoCase", "Format",
                                               "SetString", "GetString", "SetBufferLength", "ReleaseBuffer"};
/* Order as in the tables at 0x4395a8 / 0x439b30 (left, right, top, bottom). */
static const char *const crect_methods[12] = {"Width", "Height", "PtInRect", "SetRect", "InflateRect",
                                              "OffsetRect", "IntersectRect", "UnionRect", "left", "right",
                                              "top", "bottom"};
static const char *const storage_methods[8] = {"OpenStorage", "CloseStorage", "EmptyStorage", "OpenSection",
                                               "CloseSection", "DeleteSection", "SaveVar", "LoadVar"};

struct Interp {
    ScriptHost host;
    const uint8_t *s; /* current source (page or project script) */
    size_t end;
    const uint8_t *page;
    size_t page_len;
    const PreResult *pre;
    const ScriptComponent *comps, *groups;
    size_t ncomps, ngroups;
    Var *vars[MAX_VARS];
    size_t nvars, nglobals;
    Value ret;
    int has_ret;
    unsigned long neg_reads; /* CRect elements read with a negative index */
    int stop, in_switch, in_loop, timer_busy;
    size_t err_pos; /* statement where the first error was raised (for the line number) */
    int err_pos_set;
    unsigned long steps, step_limit; /* statement budget (0 = none); a port-side safety net */
    char err[256];
};

/* ------------------------------------------------------------------ values ------------------- */

static char *dupstr(const char *src)
{
    size_t n = strlen(src) + 1;
    char *d = malloc(n);
    if (d)
        memcpy(d, src, n);
    return d;
}

/* ASCII case folding only (CString::CompareNoCase on the disc's strings). */
static int nocase_cmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        int x = (unsigned char)*a, y = (unsigned char)*b;
        if (x >= 'A' && x <= 'Z')
            x += 32;
        if (y >= 'A' && y <= 'Z')
            y += 32;
        if (x != y || !x)
            return x - y;
    }
}

static float bits_f(uint32_t b)
{
    float f;
    memcpy(&f, &b, 4);
    return f;
}

static uint32_t f_bits(float f)
{
    uint32_t b;
    memcpy(&b, &f, 4);
    return b;
}

/* MSVC _ftol: truncation toward zero (out-of-range values give 0x80000000). */
static int32_t ftol(float f)
{
    if (!(f > -2147483904.0f && f < 2147483648.0f))
        return INT32_MIN;
    return (int32_t)f;
}

static int is_num(int t) { return t >= T_CHAR && t <= T_BOOL; }
static int is_unsigned(int t) { return t == T_UNSIGNED || t == T_UINT; }

/* Value as a 32-bit integer the way the arithmetic tables read it. */
static int32_t as_int(const Value *v)
{
    switch (v->type) {
    case T_CHAR: return (int8_t)(v->bits & 0xff);
    case T_BYTE: return (int32_t)(v->bits & 0xff);
    case T_FLOAT: return ftol(bits_f(v->bits));
    default: return (int32_t)v->bits;
    }
}

static float as_float(const Value *v)
{
    switch (v->type) {
    case T_CHAR: return (float)(int8_t)(v->bits & 0xff);
    case T_BYTE: return (float)(v->bits & 0xff);
    case T_FLOAT: return bits_f(v->bits);
    case T_UNSIGNED:
    case T_UINT: return (float)v->bits;
    default: return (float)(int32_t)v->bits;
    }
}

int32_t value_int(const Value *v) { return as_int(v); }

void value_free(Value *v)
{
    free(v->str);
    memset(v, 0, sizeof *v);
}

static void value_copy(Value *dst, const Value *src)
{
    *dst = *src;
    if (src->str) {
        dst->str = dupstr(src->str);
    }
}

static Value num_value(int type, uint32_t bits)
{
    Value v;
    memset(&v, 0, sizeof v);
    v.type = type;
    v.bits = bits;
    return v;
}

/* Stores an int result into the accumulator's own type (char/BYTE keep a low byte). */
static void store_int(Value *acc, int32_t r)
{
    if (acc->type == T_CHAR || acc->type == T_BYTE)
        acc->bits = (acc->bits & ~0xffu) | ((uint32_t)r & 0xff);
    else
        acc->bits = (uint32_t)r;
}

/* ------------------------------------------------------------------ errors / lines ----------- */

static void set_err(Interp *in, const char *fmt, ...)
{
    if (in->err[0])
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(in->err, sizeof in->err, fmt, ap);
    va_end(ap);
}

static int line_of(const Interp *in, size_t pos)
{
    int line = 1;
    for (size_t i = 0; i < pos && i < in->end; i++)
        if (in->s[i] == '\n')
            line++;
    return line;
}

/* ------------------------------------------------------------------ lexing ------------------- */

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

/* 0x4107e0: skip one comment at *p. Returns 0 (with error) if unterminated. */
static int skip_comment(Interp *in, size_t *p)
{
    const uint8_t *s = in->s;
    size_t q = *p;
    if (q >= in->end || s[q] != '/' || q + 1 >= in->end)
        return 1;
    if (s[q + 1] == '*') {
        for (q += 2; q + 1 < in->end; q++)
            if (s[q] == '*' && s[q + 1] == '/') {
                *p = q + 2;
                return 1;
            }
    } else if (s[q + 1] == '/') {
        for (q += 2; q < in->end; q++)
            if (s[q] == '\n') {
                *p = q;
                return 1;
            }
    } else {
        return 1;
    }
    set_err(in, "Unexpected end of file found. Comment error");
    *p = in->end;
    return 0;
}

/* Token length at p: word run; else operator run up to and including '='; else 1. */
static size_t tok_len(const Interp *in, size_t p)
{
    size_t n = 0, q = p;
    while (q < in->end && is_word(in->s[q]))
        q++, n++;
    if (n)
        return n;
    while (q < in->end && is_op(in->s[q])) {
        n++;
        if (in->s[q++] == '=')
            break;
    }
    return n ? n : 1;
}

/* 0x417380: skip whitespace/comments; *p = token start, *len; returns the byte after a
 * word/operator token or the byte itself for a 1-byte token; -1 at the end. */
static int peek(Interp *in, size_t *p, size_t *len)
{
    *len = 0;
    for (;;) {
        if (*p >= in->end)
            return -1;
        if (in->s[*p] == '/' && !skip_comment(in, p))
            return -1;
        if (*p >= in->end)
            return -1;
        if (!is_ws(in->s[*p]))
            break;
        ++*p;
    }
    size_t n = tok_len(in, *p);
    *len = n;
    size_t q = *p + n;
    int word_or_op = is_word(in->s[*p]) || is_op(in->s[*p]);
    if (!word_or_op)
        return in->s[*p];
    return q < in->end ? in->s[q] : -1;
}

static int match(const Interp *in, size_t p, size_t n, const char *const *table, int count)
{
    for (int i = 0; i < count; i++)
        if (strlen(table[i]) == n && p + n <= in->end && memcmp(in->s + p, table[i], n) == 0)
            return i;
    return -1;
}

/* 0x412bb0: skip whitespace, expect '(', return position of the matching ')' (raw count). */
static int paren(Interp *in, size_t *p, size_t *close)
{
    size_t n;
    peek(in, p, &n);
    if (*p >= in->end || in->s[*p] != '(') {
        set_err(in, "Function argument error");
        return 0;
    }
    int depth = 0;
    for (size_t q = *p; q < in->end; q++) {
        if (in->s[q] == '(')
            depth++;
        if (in->s[q] == ')' && --depth == 0) {
            *close = q;
            ++*p;
            return 1;
        }
    }
    set_err(in, "Unexpected end of file. Can't find function argument");
    return 0;
}

/* ------------------------------------------------------------------ variables ---------------- */

static void var_free(Var *v)
{
    if (!v)
        return;
    if (v->strs) {
        int32_t n = v->count ? v->count : 1;
        for (int32_t i = 0; i < n; i++)
            free(v->strs[i]);
    }
    free(v->strs);
    free(v->nums);
    free(v->rects);
    free(v->name);
    free(v);
}

static void free_vars_from(Interp *in, size_t from)
{
    while (in->nvars > from) {
        Var *v = in->vars[--in->nvars];
        if (v->type == T_STORAGE && in->host.storage) { /* the object's destructor */
            int32_t r;
            in->host.storage(in->host.ud, -1, v, NULL, NULL, &r);
        }
        var_free(v);
    }
}

/* Newest-first lookup with an exact length match. */
static Var *find_var(Interp *in, size_t p, size_t n)
{
    for (size_t i = in->nvars; i-- > 0;) {
        Var *v = in->vars[i];
        if (strlen(v->name) == n && memcmp(v->name, in->s + p, n) == 0)
            return v;
    }
    return NULL;
}

static Var *new_var(Interp *in, size_t p, size_t n, int type, int32_t count)
{
    Var *v = calloc(1, sizeof *v);
    if (!v || !(v->name = malloc(n + 1))) {
        free(v);
        set_err(in, "End of memory");
        return NULL;
    }
    memcpy(v->name, in->s + p, n);
    v->name[n] = 0;
    v->type = type;
    v->count = count;
    int32_t k = count ? count : 1;
    int ok = 1;
    if (type == T_CSTRING) {
        ok = (v->strs = calloc((size_t)k, sizeof *v->strs)) != NULL;
        for (int32_t i = 0; ok && i < k; i++)
            ok = (v->strs[i] = calloc(1, 1)) != NULL;
    } else if (type == T_CRECT) {
        ok = (v->rects = calloc((size_t)k, sizeof *v->rects)) != NULL;
    } else if (count) {
        ok = (v->nums = calloc((size_t)k, sizeof *v->nums)) != NULL;
    }
    if (!ok) {
        var_free(v);
        set_err(in, "End of memory");
        return NULL;
    }
    in->vars[in->nvars++] = v;
    return v;
}

static uint32_t *num_slot(Var *v, int32_t idx) { return idx < 0 || !v->count ? &v->bits : &v->nums[idx]; }

/* ------------------------------------------------------------------ arithmetic --------------- */

/* Binary arithmetic in the left operand's type [code 0x41b2b0 tables]. Returns 0 on mismatch. */
static int arith(Value *acc, const Value *r, int op)
{
    if (!is_num(acc->type) || !is_num(r->type))
        return 0;
    int L = acc->type;
    if (L == T_FLOAT) {
        float a = bits_f(acc->bits), b = as_float(r), x = 0;
        switch (op) {
        case '+': x = a + b; break;
        case '-': x = a - b; break;
        case '*': x = a * b; break;
        case '/': x = a / b; break;
        }
        acc->bits = f_bits(x);
        return 1;
    }
    if (r->type == T_FLOAT) {
        float a = (float)(is_unsigned(L) ? (float)acc->bits : (float)as_int(acc)), b = bits_f(r->bits), x = 0;
        switch (op) {
        case '+': x = a + b; break;
        case '-': x = a - b; break;
        case '*': x = a * b; break;
        case '/': x = a / b; break;
        }
        store_int(acc, ftol(x));
        return 1;
    }
    int32_t a = as_int(acc), b = as_int(r), x = 0;
    switch (op) {
    case '+': x = (int32_t)((uint32_t)a + (uint32_t)b); break;
    case '-': x = (int32_t)((uint32_t)a - (uint32_t)b); break;
    case '*': x = (int32_t)((uint32_t)a * (uint32_t)b); break;
    case '/':
        if (b == 0)
            return -1; /* the original raises an integer-divide exception */
        if (is_unsigned(L) || is_unsigned(r->type))
            x = (int32_t)((uint32_t)a / (uint32_t)b);
        else if (a == INT32_MIN && b == -1)
            x = INT32_MIN;
        else
            x = a / b;
        break;
    }
    store_int(acc, x);
    return 1;
}

/* Operand of a comparison as the helpers read it: char sign-extended, BYTE/BOOL zero-extended
 * from the low byte, the others as 32-bit values. */
static uint32_t cmp_int(const Value *v)
{
    switch (v->type) {
    case T_CHAR: return (uint32_t)(int32_t)(int8_t)(v->bits & 0xff);
    case T_BYTE:
    case T_BOOL: return v->bits & 0xff;
    default: return v->bits;
    }
}

static float cmp_float(const Value *v)
{
    switch (v->type) {
    case T_FLOAT: return bits_f(v->bits);
    case T_UNSIGNED:
    case T_UINT: return (float)v->bits;
    default: return (float)(int32_t)cmp_int(v);
    }
}

#define CMP(a, b) (op == 1 ? (a) <= (b) : op == 2 ? (a) < (b) : op == 3 ? (a) >= (b) : op == 4 ? (a) > (b) : op == 5 ? (a) == (b) : (a) != (b))

/* Comparison; op 1..6 = <= < >= > == != [code 0x41ecd0 <=, 0x41f3f0 <, 0x420830 ==; the other three
 * assumed to follow the same table]. The result is 1/0 in the left operand's type (1.0/0.0 for
 * float). A BOOL right operand makes the helpers compare the left operand's low byte, sign-extended,
 * with the BOOL's 32-bit value (even for a float left operand); otherwise float if either side is
 * float, unsigned if either side is unsigned/UINT, else signed. */
static int compare(Value *acc, const Value *r, int op)
{
    if (!is_num(acc->type) || !is_num(r->type))
        return 0;
    int res;
    if (r->type == T_BOOL) {
        int32_t a = (int8_t)(acc->bits & 0xff), b = (int32_t)r->bits;
        res = CMP(a, b);
    } else if (acc->type == T_FLOAT || r->type == T_FLOAT) {
        float a = cmp_float(acc), b = cmp_float(r);
        res = CMP(a, b);
    } else if (is_unsigned(acc->type) || is_unsigned(r->type)) {
        uint32_t a = cmp_int(acc), b = cmp_int(r);
        res = CMP(a, b);
    } else {
        int32_t a = (int32_t)cmp_int(acc), b = (int32_t)cmp_int(r);
        res = CMP(a, b);
    }
    if (acc->type == T_FLOAT)
        acc->bits = f_bits(res ? 1.0f : 0.0f);
    else
        store_int(acc, res);
    return 1;
}
#undef CMP

/* Assignment conversion target <- value [code 0x41e8f0]. Returns 0 for BOOL/object targets. */
static int convert_into(int ttype, uint32_t *slot, const Value *v)
{
    if (!is_num(v->type))
        return 0;
    switch (ttype) {
    case T_CHAR:
    case T_BYTE:
        *slot = (*slot & ~0xffu) | ((uint32_t)(v->type == T_FLOAT ? ftol(bits_f(v->bits)) : (int32_t)v->bits) & 0xff);
        return 1;
    case T_INT:
    case T_LONG:
    case T_UNSIGNED:
    case T_UINT:
        *slot = (uint32_t)(v->type == T_BOOL ? (int32_t)(v->bits & 0xff) : as_int(v));
        return 1;
    case T_FLOAT:
        *slot = f_bits(as_float(v));
        return 1;
    case T_BOOL:
        *slot = (uint32_t)as_int(v);
        return 0;
    default:
        return 0;
    }
}

/* ------------------------------------------------------------------ forward ------------------ */

static int eval(Interp *in, size_t *p, int ctx, Value *out);
static int exec(Interp *in, size_t *p, int single);
static int call_at(Interp *in, size_t at, Value *args, int nargs);
static int builtin_stmt(Interp *in, size_t *p, size_t len);
static int user_call(Interp *in, size_t *p, size_t len);
static int var_member(Interp *in, size_t *p, Var *v);

static void set_ret(Interp *in, const Value *v)
{
    if (in->has_ret)
        value_free(&in->ret);
    value_copy(&in->ret, v);
    in->has_ret = 1;
}

static void clear_ret(Interp *in)
{
    if (in->has_ret)
        value_free(&in->ret);
    in->has_ret = 0;
}

/* ------------------------------------------------------------------ operands ----------------- */

/* 0x412df0: string literal "…" (raw bytes, no escapes, stops at ';'); otherwise a statement-form
 * expression yielding a CString (variable / method). */
static int string_lit(Interp *in, size_t *p, char **out)
{
    size_t n;
    peek(in, p, &n);
    size_t q = *p, open = 0;
    int quotes = 0;
    while (q < in->end) {
        uint8_t c = in->s[q];
        if (c == '"') {
            if (quotes == 0)
                open = q + 1;
            else {
                size_t len = q - open;
                if (!(*out = malloc(len + 1)))
                    return 0;
                memcpy(*out, in->s + open, len);
                (*out)[len] = 0;
                *p = q + 1;
                return 1;
            }
            quotes++;
        }
        if (c == ';' || (quotes == 0 && !is_word(c)))
            break;
        q++;
    }
    /* no literal: a CString-valued variable expression (0x4132a0 path) */
    size_t save = *p;
    if (peek(in, p, &n) < 0)
        return 0;
    Var *v = find_var(in, *p, n);
    if (v && v->type == T_CSTRING) {
        *p += n;
        clear_ret(in);
        if (!var_member(in, p, v) || !in->has_ret || in->ret.type != T_CSTRING) {
            *p = save;
            return 0;
        }
        *out = dupstr(in->ret.str ? in->ret.str : "");
        clear_ret(in);
        return *out != NULL;
    }
    *p = save;
    return 0;
}

/* Numeric literal at *p converted to the context type [code 0x41c720]. */
static int number_lit(Interp *in, size_t *p, size_t len, int ctx, Value *out)
{
    const uint8_t *s = in->s;
    char buf[64];
    size_t start = *p, k = 0;
    int hex = s[start] == '0' && start + 1 < in->end && (s[start + 1] == 'x' || s[start + 1] == 'X');
    if (ctx > T_BOOL)
        return 0;
    for (size_t q = start; q < in->end && k + 1 < sizeof buf && (is_word(s[q]) || s[q] == '-' || s[q] == '.' ||
                                                                  s[q] == ' ' || s[q] == '\t');
         q++)
        buf[k++] = (char)s[q];
    buf[k] = 0;
    uint32_t bits;
    if (hex) {
        uint32_t v = 0;
        size_t n = len >= 2 ? len - 2 : 0;
        for (size_t i = 0; i < n; i++) {
            int c = s[start + 2 + i], d;
            if (c >= '0' && c <= '9')
                d = c - '0';
            else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f')
                d = (c | 0x20) - 'a' + 10;
            else {
                v = 0;
                break;
            }
            v |= (uint32_t)d << ((n - 1 - i) * 4);
        }
        bits = ctx == T_FLOAT ? f_bits((float)v) : v;
        len = len >= 2 ? len : 2;
    } else if (ctx == T_FLOAT) {
        bits = f_bits((float)strtod(buf, NULL));
    } else {
        bits = (uint32_t)strtol(buf, NULL, 10);
    }
    switch (ctx) {
    case T_CHAR: bits = (uint32_t)(int32_t)(int8_t)bits; break;
    case T_BYTE:
    case T_BOOL: bits &= 0xff; break;
    default: break;
    }
    *out = num_value(ctx, bits);
    /* advance: '-' token, then the number token (+ ".digits" for floats) */
    size_t q = start;
    if (s[q] == '-') {
        q += len;
        size_t n2;
        peek(in, &q, &n2);
        len = n2;
    }
    if (ctx == T_FLOAT && !hex && q + len < in->end && s[q + len] == '.') {
        len++;
        while (q + len < in->end && s[q + len] >= '0' && s[q + len] <= '9')
            len++;
    }
    *p = q + len;
    return 1;
}

static int operand(Interp *in, size_t *p, int ctx, Value *out)
{
    size_t len;
    if (peek(in, p, &len) < 0 && *p >= in->end)
        return 0;
    size_t save = *p;
    Var *v = find_var(in, *p, len);
    if (v) {
        if (is_num(v->type)) {
            *p += len;
            size_t n;
            int c = peek(in, p, &n);
            (void)c;
            if (*p < in->end && in->s[*p] == '[') {
                ++*p;
                Value idx;
                if (!eval(in, p, v->type, &idx))
                    return 0;
                int32_t i = as_int(&idx);
                value_free(&idx);
                if (i >= v->count) {
                    set_err(in, "Array size access error");
                    return 0;
                }
                if (i < 0) { /* the original reads before the array (undefined); port: error */
                    set_err(in, "Array error (negative index)");
                    return 0;
                }
                *out = num_value(v->type, v->nums ? v->nums[i] : 0);
                size_t q = *p;
                if (peek(in, &q, &n) == ']' || (q < in->end && in->s[q] == ']'))
                    *p = q + 1;
                return 1;
            }
            *out = num_value(v->type, v->bits);
            return 1;
        }
        if (v->type >= T_CSTRING && v->type <= T_STORAGE) {
            *p += len;
            clear_ret(in);
            if (!var_member(in, p, v) || !in->has_ret)
                return 0;
            *out = in->ret;
            in->has_ret = 0;
            return 1;
        }
        return 0;
    }
    if (in->s[*p] == '"') {
        char *str;
        if (!string_lit(in, p, &str))
            return 0;
        memset(out, 0, sizeof *out);
        out->type = T_CSTRING;
        out->str = str;
        return 1;
    }
    uint8_t c = in->s[*p];
    if ((c >= '0' && c <= '9') || c == '-') {
        if (number_lit(in, p, len, ctx, out))
            return 1;
    }
    /* built-in or user-function call; its return value is the operand */
    *p = save;
    clear_ret(in);
    int r = builtin_stmt(in, p, len);
    if (r == 0)
        r = user_call(in, p, len);
    if (r <= 0 || in->err[0]) {
        if (r == 0)
            set_err(in, "Unknown Argument type");
        return 0;
    }
    if (!in->has_ret) {
        set_err(in, "Argument value error");
        return 0;
    }
    *out = in->ret;
    in->has_ret = 0;
    return 1;
}

/* ------------------------------------------------------------------ expressions -------------- */

/* 0x41b2b0: left-to-right, no precedence; result type = left operand's type. */
static int eval(Interp *in, size_t *p, int ctx, Value *out)
{
    size_t len;
    peek(in, p, &len);
    /* end of the expression */
    size_t end = *p;
    int depth = 0;
    for (; end < in->end; end++) {
        uint8_t c = in->s[end];
        if (c == '(' || c == '[')
            depth++;
        else if (c == ')' || c == ']') {
            if (--depth < 0)
                break;
        } else if (c == ',' || c == ':' || c == ';' || c == '{' || c == '}')
            break;
    }
    Value acc;
    int have = 0, op = 0;
    memset(&acc, 0, sizeof acc);
    while (*p < end) {
        uint8_t c = in->s[*p];
        uint8_t c1 = *p + 1 < in->end ? in->s[*p + 1] : 0;
        int operand_now = 0;
        switch (c) {
        case '!':
            if (c1 != '=')
                goto unknown;
            op = 6;
            *p += 2;
            break;
        case '&':
            if (c1 != '&') {
                /* reference to a variable */
                ++*p;
                peek(in, p, &len);
                Var *v = find_var(in, *p, len);
                if (!v) {
                    set_err(in, "Unknown argument '&'");
                    goto fail;
                }
                if (have)
                    value_free(&acc);
                memset(out, 0, sizeof *out);
                out->type = (v->type == T_CHAR || v->type == T_BYTE) ? T_REFNUM : T_REFOBJ;
                out->ref = v;
                out->ref_index = -1;
                *p += len;
                size_t n;
                if (peek(in, p, &n) == '[' || (*p < in->end && in->s[*p] == '[')) {
                    ++*p;
                    Value idx;
                    if (!eval(in, p, T_INT, &idx))
                        return 0;
                    int32_t i = as_int(&idx);
                    value_free(&idx);
                    if (i >= v->count) {
                        set_err(in, "Unknown argument '&'");
                        return 0;
                    }
                    out->ref_index = i;
                    size_t q = *p;
                    if (peek(in, &q, &n) == ']' || (q < in->end && in->s[q] == ']'))
                        *p = q + 1;
                }
                return 1;
            }
            if (!have)
                goto unknown;
            if (acc.bits == 0) {
                *p = end;
                *out = acc;
                return 1;
            }
            value_free(&acc);
            have = 0;
            *p += 2;
            break;
        case ')':
            ++*p;
            break;
        case '*':
        case '+':
        case '/':
            op = c;
            ++*p;
            break;
        case '-':
            if (have && op == 0) {
                op = '-';
                ++*p;
            } else
                operand_now = 1;
            break;
        case '<':
            op = c1 == '=' ? 1 : 2;
            *p += c1 == '=' ? 2 : 1;
            break;
        case '>':
            op = c1 == '=' ? 3 : 4;
            *p += c1 == '=' ? 2 : 1;
            break;
        case '=':
            if (c1 == '=') {
                op = 5;
                *p += 2;
            } else
                operand_now = 1;
            break;
        case '|':
            if (c1 != '|' || !have)
                goto unknown;
            if (acc.bits != 0) {
                *p = end;
                *out = acc;
                return 1;
            }
            value_free(&acc);
            have = 0;
            *p += 2;
            break;
        default:
            operand_now = 1;
        }
        if (operand_now) {
            Value rhs;
            int ok;
            int rctx = have ? acc.type : ctx;
            if (c == '(') {
                ++*p;
                ok = eval(in, p, rctx, &rhs);
                if (ok && *p < in->end && in->s[*p] == ')')
                    ++*p;
            } else {
                ok = operand(in, p, rctx, &rhs);
            }
            if (!ok)
                goto unknown;
            if (!have) {
                acc = rhs;
                have = 1;
            } else {
                int r = 1;
                if (op >= 1 && op <= 6)
                    r = compare(&acc, &rhs, op);
                else if (op == '*' || op == '+' || op == '-' || op == '/')
                    r = arith(&acc, &rhs, op);
                value_free(&rhs);
                if (r < 0) {
                    set_err(in, "Integer division by zero");
                    goto fail;
                }
                if (r == 0) {
                    set_err(in, "Arguments type mismatch");
                    goto fail;
                }
                op = 0;
            }
        }
        size_t n;
        peek(in, p, &n);
    }
    if (!have)
        goto unknown;
    if (op == '*' || op == '/') {
        set_err(in, "Bad operand");
        goto fail;
    }
    if (op == '-') { /* trailing '-': negation in the accumulator's type */
        switch (acc.type) {
        case T_CHAR: acc.bits = (acc.bits & ~0xffu) | ((uint32_t)(-(int8_t)acc.bits) & 0xff); break;
        case T_FLOAT: acc.bits = f_bits(-bits_f(acc.bits)); break;
        case T_BYTE: acc.bits = (uint32_t)-(int32_t)((acc.bits & ~0xffu) | ((uint32_t)(-(int8_t)acc.bits) & 0xff)); break;
        default: acc.bits = (uint32_t)-(int32_t)acc.bits; break;
        }
    }
    *out = acc;
    return 1;
unknown:
    set_err(in, "Unknown argument");
fail:
    if (have)
        value_free(&acc);
    return 0;
}

/* ------------------------------------------------------------------ statements --------------- */

enum { R_ERR = 0, R_OK = 1, R_CTRL = 2, R_STOP = -2, R_CONTINUE = -10, R_BREAK = -11, R_RETURN = -12, R_NONE = 100 };

/* 0x4168d0: declare `type name` or `type name[expr]` at *p. */
static Var *declare(Interp *in, size_t *p, int type)
{
    if (type == T_VOID)
        return NULL;
    if (in->nvars >= MAX_VARS) {
        set_err(in, "Too many variables");
        return NULL;
    }
    size_t len;
    if (peek(in, p, &len) < 0 && *p >= in->end)
        return NULL;
    for (size_t i = in->nglobals; i-- > 0;)
        if (strncmp(in->vars[i]->name, (const char *)in->s + *p, len) == 0) {
            set_err(in, "Variable name redefinition (global)");
            return NULL;
        }
    size_t q = *p + len, n;
    int c = peek(in, &q, &n);
    if (c == '[' || (q < in->end && in->s[q] == '[')) {
        size_t r = q + 1;
        Value sz;
        if (!eval(in, &r, T_INT, &sz) || as_int(&sz) == 0) {
            set_err(in, "Error in array definition");
            return NULL;
        }
        int32_t count = as_int(&sz);
        value_free(&sz);
        if (peek(in, &r, &n) != ']' && !(r < in->end && in->s[r] == ']')) {
            set_err(in, "Error in array definition");
            return NULL;
        }
        if (type == T_BOOL || count < 0 || count > 1000000) {
            set_err(in, "Unknown Variable type");
            return NULL;
        }
        Var *v = new_var(in, *p, len, type, count);
        *p = r + 1;
        return v;
    }
    Var *v = new_var(in, *p, len, type, 0);
    *p += len;
    return v;
}

static int next_is_op(Interp *in, size_t p)
{
    size_t n;
    peek(in, &p, &n);
    return p < in->end && is_op(in->s[p]);
}

/* 0x418070 */
static int decl_stmt(Interp *in, size_t *p, size_t len)
{
    int t = match(in, *p, len, pre_type_names, 12);
    if (t < 0)
        return R_NONE;
    *p += len;
    if (t == T_VOID)
        return R_CTRL;
    if (!declare(in, p, t))
        return -1;
    if (next_is_op(in, *p)) {
        size_t n;
        peek(in, p, &n); /* cursor on the operator: the assignment handler takes over */
        return R_NONE;
    }
    return R_OK;
}

/* 0x4132a0: statement starting with a variable. */
static int var_stmt(Interp *in, size_t *p, size_t len)
{
    Var *v = find_var(in, *p, len);
    if (!v)
        return R_NONE;
    if (v->type >= T_CSTRING && v->type <= T_STORAGE) {
        *p += len;
        if (!var_member(in, p, v))
            return -1;
        clear_ret(in);
        if (next_is_op(in, *p)) {
            size_t n;
            peek(in, p, &n);
            return R_NONE;
        }
        return R_OK;
    }
    if (v->count) {
        *p += len;
        size_t n;
        peek(in, p, &n);
        if (*p >= in->end || in->s[*p] != '[')
            return -1;
        int depth = 0;
        for (; *p < in->end; ++*p) {
            uint8_t c = in->s[*p];
            if (is_op(c))
                return -1;
            if (c == '[')
                depth++;
            else if (c == ']' && --depth == 0) {
                ++*p;
                break;
            }
        }
    } else if (v->type != T_BOOL) {
        *p += len;
    }
    size_t save = *p;
    if (next_is_op(in, *p)) {
        size_t n;
        peek(in, p, &n);
        return R_NONE;
    }
    *p = save;
    return R_OK;
}

static int skip_body(Interp *in, size_t *p)
{
    if (*p < in->end && in->s[*p] == '{') {
        int depth = 0;
        while (*p < in->end) {
            if (!skip_comment(in, p))
                return 0;
            if (*p >= in->end)
                break;
            uint8_t c = in->s[*p];
            if (c == '{')
                depth++;
            else if (c == '}' && --depth == 0)
                break;
            ++*p;
        }
    } else {
        while (*p < in->end) {
            if (!skip_comment(in, p))
                return 0;
            if (*p >= in->end || in->s[*p] == ';')
                break;
            ++*p;
        }
    }
    return 1;
}

static int is_prefix(Interp *in, size_t p, const char *w)
{
    size_t n = strlen(w);
    return p + n <= in->end && memcmp(in->s + p, w, n) == 0;
}

/* 0x4190d0 */
static int if_stmt(Interp *in, size_t *p)
{
    size_t n;
    if (peek(in, p, &n) < 0)
        goto eof;
    if (in->s[*p] != '(') {
        set_err(in, "Missing '('");
        return -1;
    }
    ++*p;
    Value v;
    if (!eval(in, p, T_INT, &v)) {
        set_err(in, "Missing argument");
        return -1;
    }
    ++*p; /* the byte after the condition is skipped without checking for ')' */
    int cond = v.bits != 0;
    value_free(&v);
    if (peek(in, p, &n) < 0)
        goto eof;
    if (!cond) {
        if (!skip_body(in, p))
            return -1;
        ++*p;
        if (*p < in->end && peek(in, p, &n) >= 0) {
            if (is_prefix(in, *p, "else"))
                *p += 4;
            if (peek(in, p, &n) >= 0) {
                if (in->s[*p] == '{') {
                    ++*p;
                    int r = exec(in, p, 0);
                    if (r == R_ERR)
                        return -1;
                    if (r < -9)
                        return r;
                    ++*p;
                    return R_CTRL;
                }
                int r = exec(in, p, 1);
                if (r == R_ERR)
                    return -1;
                if (r < -9)
                    return r;
                return R_CTRL;
            }
        }
        goto eof;
    }
    if (in->s[*p] == '{') {
        ++*p;
        int r = exec(in, p, 0);
        if (r == R_ERR)
            return -1;
        if (r < -9)
            return r;
        ++*p;
    } else {
        int r = exec(in, p, 1);
        if (r == R_ERR)
            return -1;
        if (r < -9)
            return r;
    }
    if (peek(in, p, &n) >= 0) {
        if (!is_prefix(in, *p, "else"))
            return R_CTRL;
        *p += 4;
        if (peek(in, p, &n) >= 0) {
            if (!skip_body(in, p))
                return -1;
            ++*p;
            if (*p < in->end)
                return R_CTRL;
        }
    }
eof:
    set_err(in, "Unexpected end of file");
    return -1;
}

/* 0x418b60 */
static int while_stmt(Interp *in, size_t *p)
{
    size_t n;
    if (peek(in, p, &n) < 0)
        goto eof;
    if (in->s[*p] != '(') {
        set_err(in, "Missing '('");
        return -1;
    }
    size_t cond = *p + 1;
    *p = cond;
    Value v;
    for (;;) {
        if (!eval(in, p, T_INT, &v)) {
            set_err(in, "Missing argument");
            return -1;
        }
        if (*p >= in->end || in->s[*p] != ')') {
            value_free(&v);
            set_err(in, "Missing ')'");
            return -1;
        }
        ++*p;
        if (peek(in, p, &n) < 0) {
            value_free(&v);
            goto eof;
        }
        size_t body = *p;
        int truth = v.bits != 0;
        value_free(&v);
        if (!truth)
            break;
        if (in->s[*p] == '{') {
            ++*p;
            int save_sw = in->in_switch;
            in->in_loop++;
            in->in_switch = 0;
            int r = exec(in, p, 0);
            in->in_switch = save_sw;
            in->in_loop--;
            if (r == R_BREAK) {
                *p = body;
                break;
            }
            if (r == R_CONTINUE) {
                *p = cond;
                continue;
            }
            if (r == R_ERR)
                return -1;
            if (in->stop) {
                *p = body;
                break;
            }
            ++*p;
            if (r < -9)
                return r;
        } else {
            /* single-statement body: result codes are not checked by the original */
            int r = exec(in, p, 1);
            if (r == R_ERR)
                return -1;
        }
        *p = cond;
    }
    if (!skip_body(in, p))
        return -1;
    ++*p;
    if (*p < in->end)
        return R_CTRL;
eof:
    set_err(in, "Unexpected end of file");
    return -1;
}

/* 0x4182d0 */
static int switch_stmt(Interp *in, size_t *p, size_t len)
{
    *p += len;
    Value v;
    if (!eval(in, p, T_INT, &v)) {
        set_err(in, "Can't find switch argument");
        return -1;
    }
    if (*p < in->end && in->s[*p] == ')')
        ++*p;
    size_t n;
    if (peek(in, p, &n) != '{' && !(*p < in->end && in->s[*p] == '{')) {
        value_free(&v);
        set_err(in, "Syntax error: Missing '{'");
        return -1;
    }
    uint32_t key = v.bits;
    value_free(&v);
    const PreResult *pre = in->s == in->page ? in->pre : NULL;
    for (size_t t = 0; pre && t < pre->nswitches; t++) {
        const PreSwitch *w = &pre->switches[t];
        if (w->start != *p)
            continue;
        uint32_t target = 0;
        for (size_t c = 0; c < w->ncases && !target; c++)
            if (w->cases[c].value == key)
                target = w->cases[c].offset;
        if (!target)
            target = w->deflt;
        uint32_t wend = w->end; /* LoadGroup may rebuild the tables while the body runs */
        if (target) {
            in->in_switch++; /* not decremented by the original */
            *p = target;
            int save_loop = in->in_loop;
            in->in_loop = 0;
            int r = exec(in, p, 0);
            in->in_loop = save_loop;
            if (r != R_BREAK) {
                if (r == R_ERR)
                    return -1;
                if (r < -9)
                    return r;
            }
        }
        *p = wend;
        return R_CTRL;
    }
    set_err(in, "Switch table not found");
    return -1;
}

/* return [expr] — 0x417560 keyword 7 */
static int return_stmt(Interp *in, size_t *p, size_t len)
{
    *p += len;
    clear_ret(in);
    size_t n;
    peek(in, p, &n);
    Value v;
    if (*p < in->end && in->s[*p] == '(') {
        size_t q = *p, close;
        if (!paren(in, &q, &close))
            return -1;
        if (eval(in, &q, T_INT, &v)) {
            set_ret(in, &v);
            value_free(&v);
        }
        *p = close + 1;
    }
    if (*p < in->end && in->s[*p] != ';') {
        if (eval(in, p, T_INT, &v)) {
            set_ret(in, &v);
            value_free(&v);
        }
    }
    return R_RETURN;
}

/* Keyword statement (0x418770 and the '(' branch of 0x417560). */
static int keyword_stmt(Interp *in, size_t *p, size_t len)
{
    int kw = match(in, *p, len, keywords, 9);
    switch (kw) {
    case 0:
        if (!in->in_switch && !in->in_loop) {
            set_err(in, "Illegal break");
            return -1;
        }
        *p += len;
        return R_BREAK;
    case 1:
        if (!in->in_loop) {
            set_err(in, "Illegal continue");
            return -1;
        }
        *p += len;
        return R_CONTINUE;
    case 2:
        *p += len;
        return R_OK;
    case 3:
        return switch_stmt(in, p, len);
    case 4:
    case 5:
        if (!in->in_switch) {
            set_err(in, "Illegal command");
            return -1;
        }
        *p += len;
        while (*p < in->end && in->s[*p] != ':')
            ++*p;
        ++*p;
        {
            size_t n;
            peek(in, p, &n);
        }
        return R_CTRL;
    case 6:
        *p += len;
        return if_stmt(in, p);
    case 7:
        return return_stmt(in, p, len);
    case 8:
        *p += len;
        return while_stmt(in, p);
    default:
        return R_NONE;
    }
}

/* 0x41d510: assignment operator at *p; the target is found by scanning backwards. */
static int assign_stmt(Interp *in, size_t *p, size_t len, int op)
{
    size_t oppos = *p;
    *p += len;
    size_t q = oppos ? oppos - 1 : 0;
    while (q > 0 && is_ws(in->s[q]))
        q--;
    while (q > 0 && in->s[q] != ';' && !is_ws(in->s[q]))
        q--;
    q++;
    size_t n;
    peek(in, &q, &n);
    Var *v = find_var(in, q, n);
    if (!v) {
        set_err(in, "Cannot find left argument");
        return 0;
    }
    int ttype = v->type;
    int32_t index = -1;
    int32_t *field = NULL;
    if (v->type == T_CRECT) {
        q += n;
        if (q < in->end && in->s[q] == '.')
            q++;
        else if (q < in->end && in->s[q] == '[') {
            q++;
            Value iv;
            if (!eval(in, &q, T_INT, &iv))
                return 0;
            index = as_int(&iv);
            value_free(&iv);
            if (index >= v->count) {
                set_err(in, "Array size access error");
                return 0;
            }
            if (index < 0) {
                set_err(in, "Array error (negative index)");
                return 0;
            }
            if (peek(in, &q, &n) == ']' || (q < in->end && in->s[q] == ']')) {
                q++;
                if (peek(in, &q, &n) == '.' || (q < in->end && in->s[q] == '.'))
                    q++;
            }
        }
        if (peek(in, &q, &n) < 0)
            return 0;
        int f = match(in, q, n, crect_methods, 12);
        int32_t *r = v->rects[index < 0 ? 0 : index];
        switch (f) {
        case 8: field = &r[0]; break;  /* left */
        case 9: field = &r[2]; break;  /* right */
        case 10: field = &r[1]; break; /* top */
        case 11: field = &r[3]; break; /* bottom */
        default: return 0;
        }
        ttype = T_INT;
    }
    if (!field) {
        q += n;
        if (peek(in, &q, &n) == '[' || (q < in->end && in->s[q] == '[')) {
            q++;
            Value iv;
            if (!eval(in, &q, ttype, &iv))
                return 0;
            index = as_int(&iv);
            value_free(&iv);
            if (index >= v->count) {
                set_err(in, "Array size access error");
                return 0;
            }
            if (index < 0 && v->count) {
                set_err(in, "Array error (negative index)");
                return 0;
            }
        }
    }
    Value rhs;
    memset(&rhs, 0, sizeof rhs);
    if (op != 5 && op != 6) {
        if (!eval(in, p, ttype, &rhs)) {
            set_err(in, "Bad right argument");
            return 0;
        }
    }
    uint32_t tmp, *slot;
    if (field) {
        tmp = (uint32_t)*field;
        slot = &tmp;
    } else if (!is_num(ttype)) {
        value_free(&rhs);
        set_err(in, "Variable conversion error");
        return 0;
    } else {
        slot = num_slot(v, index < 0 ? -1 : index);
    }
    int ok = 1;
    Value cur = num_value(ttype, *slot);
    switch (op) {
    case 0: ok = arith(&cur, &rhs, '*') > 0; *slot = cur.bits; break;
    case 1: /* '/=' falls through into '+=' in the original */
        ok = arith(&cur, &rhs, '/') > 0;
        if (ok)
            ok = arith(&cur, &rhs, '+') > 0;
        *slot = cur.bits;
        break;
    case 2: ok = arith(&cur, &rhs, '+') > 0; *slot = cur.bits; break;
    case 3: ok = arith(&cur, &rhs, '-') > 0; *slot = cur.bits; break;
    case 4: ok = convert_into(ttype, slot, &rhs); break;
    case 5:
    case 6: {
        Value one = num_value(T_INT, 1);
        if (ttype == T_FLOAT)
            cur.bits = f_bits(bits_f(cur.bits) + (op == 5 ? 1.0f : -1.0f));
        else
            ok = arith(&cur, &one, op == 5 ? '+' : '-') > 0;
        *slot = cur.bits;
        break;
    }
    }
    value_free(&rhs);
    if (field)
        *field = (int32_t)tmp;
    if (!ok) {
        set_err(in, "Variable conversion error");
        *p = oppos;
        return 0;
    }
    return 1;
}

static int find_comp(const ScriptComponent *list, size_t n, const uint8_t *name, size_t len)
{
    for (size_t i = 0; i < n; i++)
        if (strlen(list[i].name) == len && memcmp(list[i].name, name, len) == 0)
            return (int)i;
    return -1;
}

static int is_int_vt(uint8_t t)
{
    return t == 2 || t == 3 || t == 6 || t == 0xb || t == 0x10 || t == 0x11 || t == 0x12 || t == 0x13 ||
           t == 0x16 || t == 0x17;
}

static int is_str_vt(uint8_t t)
{
    return t == 8 || t == 0x1a || t == 0x42 || t == 0x43 || t == 0x44 || t == 0x46 || t == 0x48 ||
           t == 0x4b || t == 0x5a;
}

/* 0x419910: Component.Method(args) — `*p` after the component token. */
static int comp_call(Interp *in, size_t *p, int group, int ci)
{
    const ScriptComponent *k = group ? &in->groups[ci] : &in->comps[ci];
    if (*p >= in->end || in->s[*p] != '.') {
        set_err(in, "Call components function error");
        return 0;
    }
    ++*p;
    size_t len;
    if (peek(in, p, &len) < 0 && *p >= in->end) {
        set_err(in, "Unexpected end of file");
        return 0;
    }
    size_t m;
    for (m = 0; m < k->nmethods; m++)
        if (strncmp(k->methods[m], (const char *)in->s + *p, len) == 0)
            break;
    if (m == k->nmethods) {
        set_err(in, "Undefined component function");
        return 0;
    }
    char method[64];
    snprintf(method, sizeof method, "%s", k->methods[m]);
    *p += len;
    size_t close;
    if (!paren(in, p, &close))
        return 0;
    const uint8_t *types = k->method_argtypes[m];
    size_t want = strlen((const char *)types);
    Value args[100];
    int nargs = 0, ok = 1;
    if (want) {
        while (nargs < 100) {
            uint8_t vt = types[nargs < (int)want ? nargs : (int)want - 1];
            int ctx = vt == 4 ? T_FLOAT : is_str_vt(vt) ? T_CSTRING : T_INT;
            /* a CString variable given to a pointer parameter: the component gets its buffer and
             * may write into it (EditBox.GetText) */
            Var *strvar = NULL;
            if (ctx == T_CSTRING) {
                size_t q = *p, tl;
                peek(in, &q, &tl);
                Var *v = tl ? find_var(in, q, tl) : NULL;
                size_t r = q + tl, n2;
                if (v && v->type == T_CSTRING && !v->count && peek(in, &r, &n2) >= 0 && r < in->end &&
                    (in->s[r] == ',' || in->s[r] == ')'))
                    strvar = v;
            }
            if (!eval(in, p, ctx, &args[nargs])) {
                ok = 0;
                break;
            }
            if (strvar && args[nargs].type == T_CSTRING) {
                args[nargs].ref = strvar;
                args[nargs].ref_index = -1;
            }
            int t = args[nargs].type;
            nargs++;
            int good = (vt == 4) ? t == T_FLOAT
                     : is_str_vt(vt) ? (t == T_CSTRING || t == T_REFNUM || t == T_REFOBJ)
                     : is_int_vt(vt) ? (t == T_CHAR || t == T_INT || t == T_LONG || t == T_UNSIGNED || t == T_UINT || t == T_BYTE)
                     : 0;
            if (!good) {
                set_err(in, "Arguments mismatch");
                ok = 0;
                break;
            }
            size_t n;
            peek(in, p, &n);
            if (*p < in->end && in->s[*p] == ')') {
                ++*p;
                break;
            }
            if (*p < in->end && in->s[*p] == ',')
                ++*p;
            else if (nargs) {
                set_err(in, "Missing ','");
                ok = 0;
                break;
            }
        }
        if (ok && nargs != (int)want) {
            set_err(in, "Function does not take %d parameters", nargs);
            ok = 0;
        }
    } else {
        size_t n;
        peek(in, p, &n);
        if (*p >= in->end || in->s[*p] != ')') {
            set_err(in, "Missing ')'");
            ok = 0;
        } else
            ++*p;
    }
    (void)close;
    if (ok && in->host.component_call) {
        char e[128] = "";
        ok = in->host.component_call(in->host.ud, group, ci, method, args, nargs, e, sizeof e);
        if (!ok)
            set_err(in, "%s", e[0] ? e : "Call components function error");
    }
    for (int i = 0; i < nargs; i++)
        value_free(&args[i]);
    return ok;
}

/* Evaluates comma-separated int arguments between *p and close; returns count (or -1). */
static int int_args(Interp *in, size_t *p, size_t close, Value *args, int max)
{
    int n = 0;
    while (*p < close && n < max) {
        size_t len;
        if (peek(in, p, &len) < 0)
            break;
        if (n) {
            if (in->s[*p] != ',') {
                set_err(in, "Missing ','");
                return -1;
            }
            ++*p;
        }
        if (!eval(in, p, T_INT, &args[n]))
            return -1;
        if (args[n].type != T_INT) {
            value_free(&args[n]);
            set_err(in, " Function argument error");
            return -1;
        }
        n++;
    }
    return n;
}

/* 0x411500: built-in call at *p (token length len). 0 = not a built-in. */
static int builtin_stmt(Interp *in, size_t *p, size_t len)
{
    int b = match(in, *p, len, builtins, 18);
    if (b < 0 || !in->host.builtin)
        return 0;
    Value args[4], ret;
    memset(args, 0, sizeof args);
    memset(&ret, 0, sizeof ret);
    int nargs = 0;
    size_t close = 0;
    char e[128] = "";
    *p += len;
    switch (b) {
    case 0:   /* MessageBox("text") */
    case 3:   /* LoadPage("x.bdf") */
    case 14: { /* LoadGroup("x.grp") */
        if (b == 3 && in->host.close_page && !in->host.close_page(in->host.ud))
            return R_STOP;
        if (!paren(in, p, &close))
            return -1;
        if (!eval(in, p, T_CSTRING, &args[0]) || args[0].type != T_CSTRING) {
            value_free(&args[0]);
            set_err(in, "Function argument error");
            return -1;
        }
        nargs = 1;
        break;
    }
    case 1:    /* Random(a, b) */
    case 2:    /* FadeScreen(a, b[, c]) */
    case 17: { /* PrintBuffer(width[, height]): up to two numbers [0x4121e0] */
        if (!paren(in, p, &close))
            return -1;
        nargs = int_args(in, p, close, args, 3);
        if (nargs < 0 || (b == 1 && nargs != 2) || (b == 2 && (nargs < 2 || nargs > 3)) || (b == 17 && nargs > 2)) {
            for (int i = 0; i < (nargs > 0 ? nargs : 0); i++)
                value_free(&args[i]);
            set_err(in, " Function argument error");
            return -1;
        }
        *p = close;
        break;
    }
    case 5:   /* SetTimer(expr) */
    case 6: { /* SetCursor(expr) */
        if (!eval(in, p, T_INT, &args[0]) || args[0].type != T_INT) {
            value_free(&args[0]);
            set_err(in, "Function argument error");
            return -1;
        }
        nargs = 1;
        break;
    }
    case 4: /* Exit */
        break;
    default: /* no arguments: skip the parentheses */
        if (!paren(in, p, &close))
            return -1;
        *p = close;
        break;
    }
    if (b == 1) { /* Random: rand() % (|b-a|+1), sign of b-a */
        int32_t a0 = as_int(&args[0]), a1 = as_int(&args[1]);
        int32_t d = a1 - a0, r = 0;
        if (d != 0) {
            int32_t ad = d < 0 ? -d : d;
            r = (in->host.rand ? in->host.rand(in->host.ud) : 0) % (ad + 1);
        }
        if (d < 0)
            r = -r;
        ret = num_value(T_INT, (uint32_t)(a0 + r));
    }
    int rc = in->host.builtin(in->host.ud, b, args, nargs, &ret, e, sizeof e);
    for (int i = 0; i < nargs; i++)
        value_free(&args[i]);
    if (rc == 0) {
        set_err(in, "%s", e[0] ? e : "Function argument error");
        value_free(&ret);
        return -1;
    }
    if (b == 1 || b == 12) {
        set_ret(in, &ret);
    }
    value_free(&ret);
    if (b == 0 || b == 1 || b == 2 || (b >= 7 && b != 13 && b != 14 && b != 5 && b != 6))
        if (close)
            *p = close + 1;
    if (b == 14 && close)
        *p = close + 1;
    if (b == 13 && close)
        *p = close + 1;
    if (rc == 2 || b == 3 || b == 4) {
        in->stop = 1;
        return R_STOP;
    }
    return R_OK;
}

/* 0x410260: user-function call; the return value is left in in->ret. */
static int user_call(Interp *in, size_t *p, size_t len)
{
    const PreResult *pre = in->s == in->page ? in->pre : NULL;
    if (!pre || !pre->nfuncs)
        return 0;
    size_t f;
    for (f = 0; f < pre->nfuncs; f++)
        if (pre->funcs[f].offset + len <= in->end && memcmp(in->s + pre->funcs[f].offset, in->s + *p, len) == 0)
            break;
    if (f == pre->nfuncs)
        return 0;
    size_t body = pre->funcs[f].offset + len;
    uint32_t type = pre->funcs[f].type; /* read now: LoadGroup may rebuild the tables */
    *p += len;
    size_t close;
    if (!paren(in, p, &close))
        return -1;
    Value args[100];
    int nargs = 0;
    while (*p < close && nargs < 100) {
        size_t n;
        if (peek(in, p, &n) < 0)
            break;
        if (nargs) {
            if (in->s[*p] != ',') {
                set_err(in, "Missing ','");
                goto fail;
            }
            ++*p;
        }
        if (!eval(in, p, T_INT, &args[nargs]))
            goto fail;
        nargs++;
    }
    *p = close + 1;
    clear_ret(in);
    if (!call_at(in, body, args, nargs))
        goto fail;
    for (int i = 0; i < nargs; i++)
        value_free(&args[i]);
    if ((type == T_VOID) == (in->has_ret != 0) ||
        (in->has_ret && type >= T_CSTRING && type <= T_STORAGE && in->ret.type != (int)type)) {
        set_err(in, "Return argument error");
        return -1;
    }
    return R_OK;
fail:
    for (int i = 0; i < nargs; i++)
        value_free(&args[i]);
    return -1;
}

static int cmp_strings(const char *a, const char *b, int nocase)
{
    int r = nocase ? nocase_cmp(a, b) : strcmp(a, b);
    return r < 0 ? -1 : r > 0;
}

/* CString.Format with %d %s %c %02d and a * width or precision (14_8_4_2's "[1%*s]") plus %%;
 * floats as %f. */
static char *format_string(const char *fmt, Value *args, int nargs)
{
    size_t cap = 256, len = 0;
    char *out = malloc(cap);
    int ai = 0;
    if (!out)
        return NULL;
    for (const char *f = fmt; *f; f++) {
        char piece[64];
        const char *add = piece;
        piece[0] = 0;
        if (*f != '%') {
            piece[0] = *f;
            piece[1] = 0;
        } else {
            char spec[16];
            size_t k = 0;
            spec[k++] = *f++;
            while (*f && strchr("-+ #0123456789.*", *f) && k < sizeof spec - 2) {
                if (*f == '*') { /* a width or precision from the next argument (MFC/vsprintf) */
                    Value *w = ai < nargs ? &args[ai] : NULL;
                    ai++;
                    k += (size_t)snprintf(spec + k, sizeof spec - 1 - k, "%d", w ? (int)as_int(w) : 0);
                    if (k > sizeof spec - 3)
                        k = sizeof spec - 3;
                    f++;
                    continue;
                }
                spec[k++] = *f++;
            }
            if (!*f)
                break;
            spec[k++] = *f;
            spec[k] = 0;
            Value *a = ai < nargs ? &args[ai] : NULL;
            switch (*f) {
            case '%': snprintf(piece, sizeof piece, "%%"); break;
            case 's':
                ai++;
                add = a && a->type == T_CSTRING && a->str ? a->str : "";
                if (k > 2 && strlen(add) < sizeof piece / 2) { /* a width or precision: %4s, %*s */
                    snprintf(piece, sizeof piece, spec, add);
                    add = piece;
                }
                break;
            case 'f': case 'g': case 'e':
                ai++;
                snprintf(piece, sizeof piece, spec, a ? (double)as_float(a) : 0.0);
                break;
            default: /* d i c x u */
                ai++;
                snprintf(piece, sizeof piece, spec, a ? as_int(a) : 0);
                break;
            }
        }
        size_t n = strlen(add);
        if (len + n + 1 > cap) {
            while (len + n + 1 > cap)
                cap *= 2;
            char *q = realloc(out, cap);
            if (!q) {
                free(out);
                return NULL;
            }
            out = q;
        }
        memcpy(out + len, add, n);
        len += n;
    }
    out[len] = 0;
    return out;
}

/* Parentheses that must contain only spaces/tabs (GetLength(), Empty(), …). */
static int empty_parens(Interp *in, size_t *p, size_t *close)
{
    if (!paren(in, p, close))
        return 0;
    for (size_t q = *p; q < *close; q++)
        if (in->s[q] != ' ' && in->s[q] != '\t') {
            set_err(in, "Error function parameters");
            return 0;
        }
    return 1;
}

static int cstring_method(Interp *in, size_t *p, char **str, int m)
{
    size_t close = 0;
    Value v;
    char *s2 = NULL;
    switch (m) {
    case 0: /* GetLength */
        if (!empty_parens(in, p, &close))
            return 0;
        v = num_value(T_INT, (uint32_t)strlen(*str));
        set_ret(in, &v);
        break;
    case 1: /* Empty */
        if (!empty_parens(in, p, &close))
            return 0;
        (*str)[0] = 0;
        break;
    case 2: /* Compare */
    case 3: /* CompareNoCase */
        if (!paren(in, p, &close))
            return 0;
        if (!string_lit(in, p, &s2)) {
            set_err(in, "Error function parameters");
            return 0;
        }
        v = num_value(T_INT, (uint32_t)cmp_strings(*str, s2, m == 3));
        set_ret(in, &v);
        free(s2);
        break;
    case 4: { /* Format("fmt", args…) */
        if (!paren(in, p, &close))
            return 0;
        size_t n;
        peek(in, p, &n);
        char *fmt;
        if (!string_lit(in, p, &fmt)) {
            set_err(in, "Can't find first parameter");
            return 0;
        }
        Value args[100];
        int na = 0, ok = 1;
        while (na < 100) {
            if (peek(in, p, &n) < 0) {
                ok = 0;
                break;
            }
            if (in->s[*p] == ')') {
                ++*p;
                break;
            }
            if (in->s[*p] == ',')
                ++*p;
            else if (na) {
                ok = 0;
                break;
            }
            if (!eval(in, p, T_INT, &args[na])) {
                ok = 0;
                break;
            }
            na++;
        }
        if (ok) {
            char *res = format_string(fmt, args, na);
            if (res) {
                free(*str);
                *str = res;
            }
        }
        for (int i = 0; i < na; i++)
            value_free(&args[i]);
        free(fmt);
        if (!ok) {
            set_err(in, "Error in function 'Format'");
            return 0;
        }
        break;
    }
    case 5: /* SetString */
        if (!paren(in, p, &close))
            return 0;
        if (!string_lit(in, p, &s2)) {
            set_err(in, "Error function parameters");
            return 0;
        }
        free(*str);
        *str = s2;
        break;
    case 6: /* GetString */
        if (!empty_parens(in, p, &close))
            return 0;
        memset(&v, 0, sizeof v);
        v.type = T_CSTRING;
        v.str = *str;
        set_ret(in, &v);
        break;
    case 7: { /* SetBufferLength(n) — used with ReleaseBuffer to truncate */
        if (!paren(in, p, &close))
            return 0;
        if (!eval(in, p, T_INT, &v)) {
            set_err(in, "Error function parameters");
            return 0;
        }
        int32_t n = as_int(&v);
        if (n >= 0 && (size_t)n < strlen(*str))
            (*str)[n] = 0;
        break;
    }
    case 8: /* ReleaseBuffer */
        if (!paren(in, p, &close))
            return 0;
        break;
    }
    *p = close + 1;
    return 1;
}

static int crect_method(Interp *in, size_t *p, int32_t *r, int m)
{
    size_t close;
    Value args[4], v;
    memset(args, 0, sizeof args);
    switch (m) {
    case 0:
    case 1:
        if (!empty_parens(in, p, &close))
            return 0;
        v = num_value(T_INT, (uint32_t)(m == 0 ? r[2] - r[0] : r[3] - r[1]));
        set_ret(in, &v);
        break;
    case 2:
    case 3:
    case 4:
    case 5: {
        if (!paren(in, p, &close))
            return 0;
        int want = m == 3 ? 4 : 2;
        int n = int_args(in, p, close, args, 4);
        if (n != want) {
            for (int i = 0; i < (n > 0 ? n : 0); i++)
                value_free(&args[i]);
            set_err(in, " Function argument error");
            return 0;
        }
        int32_t a = as_int(&args[0]), b = as_int(&args[1]);
        if (m == 2) { /* PtInRect(x, y) */
            v = num_value(T_INT, (uint32_t)(a >= r[0] && a < r[2] && b >= r[1] && b < r[3]));
            set_ret(in, &v);
        } else if (m == 3) {
            r[0] = a, r[1] = b, r[2] = as_int(&args[2]), r[3] = as_int(&args[3]);
        } else if (m == 4) {
            r[0] -= a, r[1] -= b, r[2] += a, r[3] += b;
        } else {
            r[0] += a, r[1] += b, r[2] += a, r[3] += b;
        }
        break;
    }
    case 6:
    case 7: {
        if (!paren(in, p, &close))
            return 0;
        int32_t rc[2][4];
        for (int i = 0; i < 2; i++) {
            size_t n;
            if (i) {
                peek(in, p, &n);
                if (*p >= in->end || in->s[*p] != ',') {
                    set_err(in, "Missing ','");
                    return 0;
                }
                ++*p;
            }
            if (!eval(in, p, T_CRECT, &v) || v.type != T_CRECT) {
                value_free(&v);
                set_err(in, " Function argument error");
                return 0;
            }
            memcpy(rc[i], v.rect, sizeof rc[i]);
        }
        int32_t *a = rc[0], *b = rc[1], res;
        int ea = a[0] >= a[2] || a[1] >= a[3], eb = b[0] >= b[2] || b[1] >= b[3];
        if (m == 6) { /* IntersectRect */
            int32_t l = a[0] > b[0] ? a[0] : b[0], t = a[1] > b[1] ? a[1] : b[1];
            int32_t rr = a[2] < b[2] ? a[2] : b[2], bb = a[3] < b[3] ? a[3] : b[3];
            res = !(ea || eb || l >= rr || t >= bb);
            if (res)
                r[0] = l, r[1] = t, r[2] = rr, r[3] = bb;
            else
                r[0] = r[1] = r[2] = r[3] = 0;
        } else { /* UnionRect */
            if (ea && eb) {
                r[0] = r[1] = r[2] = r[3] = 0;
                res = 0;
            } else if (ea) {
                memcpy(r, b, sizeof rc[0]);
                res = 1;
            } else if (eb) {
                memcpy(r, a, sizeof rc[0]);
                res = 1;
            } else {
                r[0] = a[0] < b[0] ? a[0] : b[0];
                r[1] = a[1] < b[1] ? a[1] : b[1];
                r[2] = a[2] > b[2] ? a[2] : b[2];
                r[3] = a[3] > b[3] ? a[3] : b[3];
                res = 1;
            }
        }
        v = num_value(T_INT, (uint32_t)res);
        set_ret(in, &v);
        break;
    }
    default: { /* fields: left right top bottom */
        int32_t val = m == 8 ? r[0] : m == 9 ? r[2] : m == 10 ? r[1] : r[3];
        v = num_value(T_INT, (uint32_t)val);
        set_ret(in, &v);
        return 1;
    }
    }
    *p = close + 1;
    return 1;
}

static int storage_method(Interp *in, size_t *p, Var *obj, int m)
{
    size_t close;
    char *name = NULL;
    Var *var = NULL;
    int32_t r = 0;
    if (!paren(in, p, &close))
        return 0;
    if (m == 0 || m == 3 || m == 5) {
        Value v;
        if (!eval(in, p, T_CSTRING, &v) || v.type != T_CSTRING) {
            value_free(&v);
            set_err(in, "Function argument error");
            return 0;
        }
        name = v.str;
    } else if (m == 6 || m == 7) {
        size_t n;
        peek(in, p, &n);
        var = find_var(in, *p, n);
        if (!var) {
            set_err(in, "Unknown variable");
            return 0;
        }
    }
    int ok = in->host.storage ? in->host.storage(in->host.ud, m, obj, name, var, &r) : 1;
    free(name);
    if (!ok) {
        set_err(in, "Unknown function in class CVarStore");
        return 0;
    }
    if (m == 0) {
        Value v = num_value(T_INT, (uint32_t)r);
        set_ret(in, &v);
    }
    *p = close + 1;
    return 1;
}

/* 0x4137c0: member access on an object variable; `*p` is after the variable name. */
static int var_member(Interp *in, size_t *p, Var *v)
{
    int32_t index = -1;
    int neg = 0;
    size_t n;
    int c = peek(in, p, &n);
    if ((*p < in->end && in->s[*p] == '[') || v->count) {
        ++*p;
        Value iv;
        if (!eval(in, p, T_INT, &iv)) {
            set_err(in, "Array error");
            return 0;
        }
        index = as_int(&iv);
        value_free(&iv);
        c = peek(in, p, &n);
        if (!(*p < in->end && in->s[*p] == ']') || index >= v->count) {
            set_err(in, "Array error");
            return 0;
        }
        neg = index < 0;
        if (index < 0 && v->type != T_CRECT) { /* the original uses the element table itself as the object */
            set_err(in, "Array error (negative index)");
            return 0;
        }
        ++*p;
    }
    c = peek(in, p, &n);
    (void)c;
    int k = index < 0 ? 0 : index;
    /* A CRect array with a negative index [0x4137c0]: the original takes the element pointer table
     * as the rectangle, so its fields are heap addresses (14_2_2_7 reads info[-1].top in normal
     * play). Port: a scratch rectangle with non-zero stand-in addresses; writes stay in it. */
    int32_t scratch[4] = {0x00b40010, 0x00b40020, 0x00b40030, 0x00b40040};
    int32_t *rect = v->type == T_CRECT ? (neg ? scratch : v->rects[k]) : NULL;
    if (neg)
        in->neg_reads++;
    if (*p >= in->end || in->s[*p] != '.') {
        Value val;
        memset(&val, 0, sizeof val);
        if (v->type == T_CSTRING) {
            val.type = T_CSTRING;
            val.str = v->strs[k];
        } else if (v->type == T_CRECT) {
            val.type = T_CRECT;
            memcpy(val.rect, rect, sizeof val.rect);
        } else {
            set_err(in, "Invalid operation in class");
            return 0;
        }
        set_ret(in, &val);
        return 1;
    }
    ++*p;
    if (peek(in, p, &n) < 0) {
        set_err(in, "Unexpected end of file");
        return 0;
    }
    int m;
    if (v->type == T_CSTRING && (m = match(in, *p, n, cstring_methods, 9)) >= 0) {
        *p += n;
        return cstring_method(in, p, &v->strs[k], m);
    }
    if (v->type == T_CRECT && (m = match(in, *p, n, crect_methods, 12)) >= 0) {
        *p += n;
        return crect_method(in, p, rect, m);
    }
    if (v->type == T_STORAGE && (m = match(in, *p, n, storage_methods, 8)) >= 0) {
        *p += n;
        return storage_method(in, p, v, m);
    }
    set_err(in, "Invalid operation in class");
    return 0;
}

/* 0x417560: executes statements until '}' (or one ';'-terminated statement if single). */
static int exec(Interp *in, size_t *p, int single)
{
    for (;;) {
        if (in->stop)
            return R_OK;
        if (in->step_limit && ++in->steps > in->step_limit) {
            set_err(in, "Statement limit exceeded");
            return R_ERR;
        }
        size_t len = 0;
        for (;;) {
            if (*p >= in->end)
                return R_ERR;
            if (in->s[*p] == '/' && !skip_comment(in, p))
                return R_ERR;
            if (*p >= in->end)
                return R_ERR;
            if (!is_ws(in->s[*p]))
                break;
            ++*p;
        }
        len = tok_len(in, *p);
        size_t stmt = *p;
        int c;
        if (is_word(in->s[*p]) || is_op(in->s[*p]))
            c = *p + len < in->end ? in->s[*p + len] : -1;
        else
            c = in->s[*p];
        if (c == ' ') {
            size_t q = *p + len;
            while (q < in->end && in->s[q] == ' ')
                q++;
            c = q < in->end ? in->s[q] : -1;
        }
        int r = R_NONE;
        if (c == '}' && !(is_word(in->s[*p]) || is_op(in->s[*p])))
            return R_OK;
        if (c == '}' && in->s[*p] == '}')
            return R_OK;
        if (c < 0)
            return R_ERR;
        if (c == '(') {
            r = builtin_stmt(in, p, len);
            if (r == 0)
                r = R_NONE;
            if (r == R_NONE)
                r = keyword_stmt(in, p, len);
            if (r == R_NONE) {
                r = user_call(in, p, len);
                clear_ret(in);
                if (r == 0)
                    r = R_NONE;
            }
        } else if (c == '.') {
            int done = 0;
            if (len <= 6 && memcmp(in->s + *p, "Group.", len) == 0) {
                size_t n = len + 1;
                while (*p + n < in->end && is_word(in->s[*p + n]))
                    n++;
                /* group components are stored under their full name "Group.<name>" [data] */
                int gi = find_comp(in->groups, in->ngroups, in->s + *p, n);
                if (gi >= 0) {
                    *p += n;
                    r = comp_call(in, p, 1, gi) ? R_OK : -1;
                    done = 1;
                }
            } else {
                int ci = find_comp(in->comps, in->ncomps, in->s + *p, len);
                if (ci >= 0) {
                    *p += len;
                    r = comp_call(in, p, 0, ci) ? R_OK : -1;
                    done = 1;
                }
            }
            if (!done) {
                Var *v = find_var(in, *p, len);
                if (v && v->type >= T_CSTRING && v->type <= T_STORAGE) {
                    *p += len;
                    r = var_member(in, p, v) ? R_OK : -1;
                    clear_ret(in);
                    if (r == R_OK && next_is_op(in, *p)) {
                        size_t n;
                        peek(in, p, &n);
                        len = n;
                        int op = match(in, *p, n, assign_ops, 7);
                        r = op >= 0 ? (assign_stmt(in, p, n, op) ? R_OK : -1) : R_NONE;
                    }
                } else if (v) {
                    *p += len;
                    r = R_OK;
                } else {
                    int op = match(in, *p, len, assign_ops, 7);
                    r = op >= 0 ? (assign_stmt(in, p, len, op) ? R_OK : -1) : R_NONE;
                }
            }
        } else {
            r = decl_stmt(in, p, len);
            if (r == R_NONE) {
                len = tok_len(in, *p);
                r = var_stmt(in, p, len);
            }
            if (r == R_NONE) {
                len = tok_len(in, *p);
                r = keyword_stmt(in, p, len);
            }
            if (r == R_NONE) {
                len = tok_len(in, *p);
                int op = match(in, *p, len, assign_ops, 7);
                if (op >= 0)
                    r = assign_stmt(in, p, len, op) ? R_OK : -1;
            }
        }
        if ((r == -1 || r == R_NONE) && !in->err_pos_set) {
            in->err_pos = stmt;
            in->err_pos_set = 1;
        }
        if (r == -1)
            return R_ERR;
        if (r == R_STOP)
            return R_OK;
        if (r < -9)
            return r;
        if (r == R_NONE) {
            set_err(in, "Unrecognize command");
            return R_ERR;
        }
        if (r == R_CTRL)
            continue;
        /* simple statement: ';' */
        size_t save = *p, n;
        if (peek(in, p, &n) != ';' && !(*p < in->end && in->s[*p] == ';')) {
            set_err(in, "Syntax error : missing ';'");
            *p = save ? save - 1 : 0;
            return R_ERR;
        }
        ++*p;
        if (single)
            return R_OK;
    }
}

/* 0x4161f0: binds parameters and runs a body; `at` is at or before the parameter list. */
static int call_at(Interp *in, size_t at, Value *args, int nargs)
{
    if (in->stop)
        return 1;
    if (at >= in->end) {
        set_err(in, "Script offset error");
        return 0;
    }
    clear_ret(in);
    size_t p = at, close;
    if (!paren(in, &p, &close))
        return 0;
    size_t frame = in->nvars;
    int i = 0;
    while (p < close) {
        size_t n;
        if (peek(in, &p, &n) < 0)
            break;
        if (p >= close)
            break;
        if (i) {
            if (in->s[p] != ',') {
                set_err(in, "Missing ','");
                goto fail;
            }
            p++;
            peek(in, &p, &n);
        }
        int t = match(in, p, n, pre_type_names, 12);
        if (t < 0) {
            set_err(in, "Unknown parameter type");
            goto fail;
        }
        p += n;
        if (t != T_VOID) {
            Var *v = declare(in, &p, t);
            if (!v)
                goto fail;
            if (next_is_op(in, p)) {
                set_err(in, "Unknown parameter type");
                goto fail;
            }
            if (i >= nargs || !convert_into(t, &v->bits, &args[i])) {
                set_err(in, "Function arguments error");
                goto fail;
            }
            v->bits = args[i].bits; /* the original then copies the raw argument bits */
        } else {
            i--;
        }
        i++;
    }
    if (i != nargs) {
        set_err(in, "Function parameters error");
        goto fail;
    }
    p = close + 1;
    size_t n;
    if (peek(in, &p, &n) != '{' && !(p < in->end && in->s[p] == '{')) {
        set_err(in, "Function error: Missing '{'");
        goto fail;
    }
    p++;
    int sw = in->in_switch, lp = in->in_loop;
    in->in_switch = in->in_loop = 0;
    int r = exec(in, &p, 0);
    in->in_switch = sw;
    in->in_loop = lp;
    free_vars_from(in, frame);
    if (r != R_ERR)
        return 1;
    if (!in->err[0])
        set_err(in, "Script code error");
    return 0;
fail:
    free_vars_from(in, frame);
    return 0;
}

/* ------------------------------------------------------------------ public API --------------- */

Interp *interp_new(const ScriptHost *host)
{
    Interp *in = calloc(1, sizeof *in);
    if (in && host)
        in->host = *host;
    return in;
}

void interp_free(Interp *in)
{
    if (!in)
        return;
    free_vars_from(in, 0);
    clear_ret(in);
    free(in);
}

static void add_line(Interp *in, size_t pos)
{
    if (in->err_pos_set)
        pos = in->err_pos;
    if (in->err[0]) {
        size_t l = strlen(in->err);
        snprintf(in->err + l, sizeof in->err - l, " in line:%d", line_of(in, pos));
    }
}

int interp_load_project(Interp *in, const uint8_t *src, size_t len)
{
    free_vars_from(in, 0);
    clear_ret(in);
    in->nglobals = 0;
    in->stop = in->in_switch = in->in_loop = 0;
    in->err[0] = 0;
    in->err_pos_set = 0;
    in->s = src;
    in->end = len;
    size_t p = 0;
    int r = exec(in, &p, 0);
    if (r == R_ERR && in->err[0] && p != len) {
        add_line(in, p);
        return 0;
    }
    in->err[0] = 0;
    in->nglobals = in->nvars;
    return 1;
}

void interp_set_page(Interp *in, const uint8_t *src, size_t len, const PreResult *pre,
                     const ScriptComponent *comps, size_t ncomps)
{
    in->page = src;
    in->page_len = len;
    in->pre = pre;
    in->comps = comps;
    in->ncomps = ncomps;
}

void interp_set_groups(Interp *in, const ScriptComponent *comps, size_t ncomps)
{
    in->groups = comps;
    in->ngroups = ncomps;
}

int interp_open_page(Interp *in)
{
    free_vars_from(in, in->nglobals);
    clear_ret(in);
    in->stop = 0;
    in->in_switch = 0;
    in->err[0] = 0;
    in->err_pos_set = 0;
    in->s = in->page;
    in->end = in->page_len;
    size_t p = in->pre ? in->pre->handlers[EV_ONOPENPAGE] : 0;
    int r = exec(in, &p, 0);
    if (r == R_ERR || in->err[0]) {
        if (!in->err[0])
            set_err(in, "Script code error");
        add_line(in, p);
        return 0;
    }
    return 1;
}

int interp_call(Interp *in, uint32_t offset, const int32_t *args, int nargs)
{
    Value v[16];
    if (nargs > 16)
        nargs = 16;
    for (int i = 0; i < nargs; i++)
        v[i] = num_value(T_INT, (uint32_t)args[i]);
    in->err[0] = 0;
    in->err_pos_set = 0;
    in->s = in->page;
    in->end = in->page_len;
    /* call_at saves and clears the switch/loop counters and restores them afterwards: an event
     * fired from inside a handler (a component method that raises one) must not lose them */
    if (!call_at(in, offset, v, nargs)) {
        add_line(in, offset);
        return 0;
    }
    clear_ret(in);
    return 1;
}

void interp_set_step_limit(Interp *in, unsigned long limit)
{
    in->step_limit = limit;
    in->steps = 0;
}

const char *interp_error(const Interp *in) { return in->err; }
int interp_stopped(const Interp *in) { return in->stop; }
unsigned long interp_negative_reads(const Interp *in) { return in->neg_reads; }
size_t interp_var_count(const Interp *in) { return in->nvars; }
const Var *interp_var(const Interp *in, size_t i) { return i < in->nvars ? in->vars[i] : NULL; }
