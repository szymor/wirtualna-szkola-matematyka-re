/* SPDX-License-Identifier: GPL-3.0-or-later
 * EditBox (docs/components.md §EditBox). Addresses are in EditBox.dll; host interface table
 * 0x1000f778, script methods 0x1000f740 (Create 0x10007470, SetText 0x10007740, SetMask
 * 0x10007860, GetText 0x10007940, MoveTo 0x10007a90, Destroy 0x10007b40, SetFocus 0x10007c50).
 *
 * A box holds a text with markup: "[d" starts a segment drawn in style d (0-9), "/l<n>" and
 * "/o" after an editable style's digit give the field length and overwrite mode, a space ends
 * the options, "]" goes back to style 0, "[[" and "]]" stand for the brackets. Boxes created by
 * scripts hold one editable field: "[0/l<maxlen> text]". Styles are 0x34-byte records
 * (+0x00 blit mode, +0x04/+0x05 colours, +0x0c type: 0 static, 1 movable, 2 editable,
 * +0x10 case: 1 lower, 2 upper, +0x14 letters can be dragged, +0x18 fixed cells, +0x1c frame
 * colour, +0x20 cell width).
 *
 * Letter dragging (style +0x14): a press on the letter under the caret of the focused field
 * picks it up ([esi+0x234], the letter [esi+0x238], its rectangle [esi+0x23c], the field's
 * [esi+0x24c], its place [esi+0x25c]); it follows the pointer and, dropped on another letter of
 * the field, the two change places [0x100058b0].
 *
 * Not yet ported (logged once): movable segments (type 1, [esi+0x1dc] state, draw 0x10002830),
 * the on-screen keyboard (blk158/table168), stored boxes' editor-only fields. */
#include "engine/comp.h"
#include "engine/font.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_BOXES 50
#define BLINK_MS 200 /* EBTimer window, SetTimer(200) [0x10002432] */

static int32_t ri32(const uint8_t *p) { return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); }

typedef struct {
    int32_t maxlen;     /* +0x000 */
    int32_t r[4];       /* +0x008 */
    int32_t level;      /* +0x018 */
    int32_t font;       /* +0x01c */
    uint8_t style[10][0x34]; /* +0x020 */
    int32_t f228, shown; /* +0x228, +0x22c */
    char *init, *text, *mask; /* +0x230, +0x234, +0x238 */
    int32_t sx, sy;     /* +0x23c, +0x240 scroll */
    int32_t nocase;     /* +0x244 */
} Box;

typedef struct {
    Box *box[MAX_BOXES]; /* +0x48 */
    int nbox;            /* +0x110 */
    int nstored;         /* +0x150 */
    int active;          /* +0x34 */
    uint8_t caret_col;   /* +0x3c */
    uint8_t defstyle[0x34]; /* +0x114 */
    int32_t deffont;     /* +0x148 */
    int32_t kbd_on, kbd_level; /* +0x158, +0x160 */
    int hovered;         /* +0x154 */
    int drag_box;        /* +0x1d0 */
    int32_t click_dx, click_dy; /* +0x1d4, +0x1d8 */
    int edit1;           /* +0x1dc */
    int32_t fieldr[4];   /* +0x1e4 */
    char *buf;           /* +0x1f4: the focused field's text */
    int32_t cx0, cy0;    /* +0x1f8, +0x1fc caret offsets in the box */
    int32_t start, flen; /* +0x200, +0x204 field position in the box text */
    int32_t seg;         /* +0x208 */
    int focus;           /* +0x210 box being edited */
    int fstyle;          /* +0x214 */
    int blink;           /* +0x218 caret shown */
    int32_t idx;         /* +0x21c caret index in buf */
    int32_t tail;        /* +0x220 text after the field */
    int32_t field;       /* +0x224 field number */
    int focus_box;       /* +0x228 */
    int32_t limit;       /* +0x22c */
    int32_t overwrite;   /* +0x230 */
    int dragging;        /* +0x234 */
    uint8_t letter;      /* +0x238 */
    int32_t dragr[4];    /* +0x23c */
    int32_t dfield[4];   /* +0x24c */
    int32_t kbd_key;     /* +0x260 */
    int32_t caret[4];    /* +0x264 */
    FontCtl fc;
    uint32_t blink_next;
    int warned;
} EditState;

/* ---------------------------------------------------------------- strings (CString) -------- */

static char *sdup(const char *s, size_t n)
{
    char *p = malloc(n + 1);
    if (p) {
        memcpy(p, s, n);
        p[n] = 0;
    }
    return p;
}

static void sset(char **dst, const char *s)
{
    char *p = sdup(s ? s : "", s ? strlen(s) : 0);
    if (p) {
        free(*dst);
        *dst = p;
    }
}

static size_t slen(const char *s) { return s ? strlen(s) : 0; }

/* MSVCRT _stricmp */
static int nocase_strcmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
        if (x != y || !x)
            return x - y;
    }
}

/* Left(text, a) + mid + Right(text, b) */
static void rebuild(Box *b, int32_t a, const char *mid, int32_t right)
{
    size_t n = slen(b->text), m = slen(mid);
    size_t la = a < 0 ? 0 : (size_t)a > n ? n : (size_t)a;
    size_t rb = right < 0 ? 0 : (size_t)right > n ? n : (size_t)right;
    char *p = malloc(la + m + rb + 1);
    if (!p)
        return;
    memcpy(p, b->text, la);
    memcpy(p + la, mid ? mid : "", m);
    memcpy(p + la + m, b->text + n - rb, rb);
    p[la + m + rb] = 0;
    free(b->text);
    b->text = p;
}

/* ---------------------------------------------------------------- styles ------------------- */

static int32_t sty(const Box *b, int s, int off) { return ri32(b->style[s] + off); }
static int sfixed(const Box *b, int s) { return sty(b, s, 0x18) != 0; }
static int32_t scellw(const Box *b, int s) { return sfixed(b, s) ? sty(b, s, 0x20) : 0; }
static int stype(const Box *b, int s) { return sty(b, s, 0x0c); }

/* Advance of one character: the cell width of a fixed style, else the glyph's
 * [FontControl +0x50 with nothing selected for drawing]. */
static int32_t cwidth(EditState *st, const Box *b, int s, uint8_t ch)
{
    if (sfixed(b, s))
        return sty(b, s, 0x20);
    int32_t w = 0;
    fontctl_char(&st->fc, ch, 0, 0, &w);
    return w;
}

static void measure_select(EditState *st, const Box *b, int32_t *h)
{
    fontctl_select(&st->fc, b->font, NULL, 0, 0, 0, b->r, h);
}

static void mask_check(Engine *e, Comp *c, EditState *st, int id)
{
    Box *b = id >= 0 && id < st->nbox ? st->box[id] : NULL;
    if (!b)
        return;
    int eq = b->nocase ? nocase_strcmp(b->mask ? b->mask : "", b->text ? b->text : "") == 0
                       : strcmp(b->mask ? b->mask : "", b->text ? b->text : "") == 0;
    if (eq) {
        int32_t a = id;
        engine_fire(e, c, "TextEqalMask", &a, 1);
    }
}

/* ---------------------------------------------------------------- focus -------------------- */

/* [0x10004430]: makes the segment at text[start, start + len) of box `bi` in style `s` the one
 * being edited (type 2) or moved (type 1); type 0 leaves editing. Returns 1 for types 1 and 2. */
static int take_segment(EditState *st, int32_t start, int32_t len, int bi, int s)
{
    Box *b = st->box[bi];
    if (st->edit1 >= 0) {
        Box *eb = st->box[st->edit1];
        if (eb && stype(eb, st->fstyle) != 0 && s != st->fstyle) /* [esi+0x1e0] */
            return 0;
        if (stype(b, s) != 0 && s != st->fstyle)
            return 0;
    }
    st->blink = 0;
    switch (stype(b, s)) {
    case 0:
        st->focus = -1;
        st->seg = -1;
        return 0;
    case 1:
        st->edit1 = bi;
        st->focus = -1;
        st->fstyle = s; /* [esi+0x1e0] */
        st->seg = -1;
        break;
    case 2:
        st->focus = bi;
        st->fstyle = s;
        st->blink = 1;
        st->idx = 0;
        st->tail = (int32_t)slen(b->text) - start - len;
        break;
    default:
        break;
    }
    size_t n = slen(b->text);
    size_t a = start < 0 ? 0 : (size_t)start > n ? n : (size_t)start;
    size_t l = len < 0 ? 0 : a + (size_t)len > n ? n - a : (size_t)len;
    char *p = sdup(b->text + a, l);
    if (p) {
        free(st->buf);
        st->buf = p;
    }
    st->start = start;
    st->flen = len;
    return 1;
}

/* Length of a field from p: up to the end, a line break or a lone "]". */
static int32_t field_len(const char *p, const char *end)
{
    int32_t n = 0;
    while (p < end && *p != '\n' && *p != '\r' && !(*p == ']' && p[1] != ']'))
        p++, n++;
    return n;
}

/* Options after an editable style's digit [0x1000470d]: p at the digit; returns the first
 * character of the field (after the separating space). */
static const char *options(EditState *st, const char *p, const char *end, int32_t *limit, int32_t *ovr)
{
    int any = 0;
    p++; /* the '/' */
    while (*p == '/' && p < end) {
        char k = p[1];
        p++;
        if (k == 'l') {
            if (!isdigit((unsigned char)p[1]))
                break;
            p++;
            *limit = atoi(p);
            while (isdigit((unsigned char)*p) && p < end)
                p++;
            p--;
            any = 1;
        } else if (k == 'o') {
            *ovr = 1;
            any = 1;
        } else {
            break;
        }
        p++;
    }
    (void)st;
    if (!any)
        p--;
    return p + 1;
}

/* SetFocus [0x10004580]: puts the caret at the start of editable field `want` of box `bi`.
 * Returns 1 if the field exists. */
static int set_focus(Engine *e, Comp *c, EditState *st, int bi, int want)
{
    (void)c;
    Box *b = st->box[bi];
    if (!b || !b->shown)
        return 0;
    int32_t h;
    measure_select(st, b, &h);
    st->seg = 0;
    int s = 0;
    int32_t R[4] = {b->r[0], b->r[1], b->r[2], b->r[3]};
    const char *base = b->text ? b->text : "", *end = base + strlen(base), *p = base;
    int32_t x = b->sx, y = b->sy;
    int fields = 0, infield = 0;
    int32_t cellw = 0;
    st->limit = 1000;
    st->overwrite = 0;
    const char *fstart = NULL;
    while (p < end) {
        char ch = *p;
        if (ch == '\n') {
            R[0] = b->r[0];
            R[2] = b->r[0] + x;
            R[3] = R[1] + h;
            y += h;
            x = b->sx;
            R[1] = b->r[1] + y;
            st->limit = 1000;
            st->overwrite = 0;
            p++;
        } else if (ch == '\r') {
            p++;
        } else if (ch == '[') {
            if (p[1] == '[') {
                x += cellw ? cellw : cwidth(st, b, s, '[');
                p += 3;
                continue;
            }
            p++;
            if (!isdigit((unsigned char)*p)) {
                p++;
                continue;
            }
            s = *p - '0';
            cellw = scellw(b, s);
            st->limit = 1000;
            st->overwrite = 0;
            if (stype(b, s) == 2 && p[1] == '/')
                fstart = options(st, p, end, &st->limit, &st->overwrite);
            else
                fstart = p + 1;
            goto field;
        } else if (ch == ']') {
            if (p[1] == ']') {
                x += cellw ? cellw : cwidth(st, b, s, ']');
                p += 3;
                continue;
            }
            if (infield) {
                infield = 0;
                if (stype(b, s) == 2)
                    fields++;
            }
            s = 0;
            cellw = scellw(b, 0);
            R[0] = R[2];
            st->limit = 1000;
            st->overwrite = 0;
            p++;
        } else {
            x += cellw ? cellw : cwidth(st, b, s, (uint8_t)ch);
            p++;
        }
        continue;
    field: {
        int32_t n = field_len(fstart, end);
        if (stype(b, s) == 2 && fields == want &&
            take_segment(st, (int32_t)(fstart - base), n, bi, s))
            goto found;
        infield = 1;
        R[0] = R[2];
        p++;
        continue;
    }
    }
    if (fields != 0 || stype(b, 0) != 2)
        return 0;
    /* no markup: the whole text is a field of style 0 */
    x = b->sx;
    y = b->sy;
    R[0] = b->r[0], R[1] = b->r[1], R[2] = b->r[2], R[3] = b->r[3];
    fstart = base;
    if (!(stype(b, s) == 2 && fields == want && take_segment(st, 0, field_len(base, end), bi, s)))
        return 0;
found: {
    int32_t cx = b->r[0] + x - b->sx;
    if (cx > b->r[2] - 10) {
        b->sx = b->r[2] - cx - 10;
        cx += b->sx;
    } else {
        b->sx = 0;
    }
    st->cx0 = cx - b->r[0] - b->sx;
    st->cy0 = R[1] - b->r[1];
    st->caret[0] = cx;
    st->caret[1] = R[1] + 1;
    st->caret[2] = cx + 2;
    st->caret[3] = R[1] + h - 1;
    st->focus_box = bi;
    st->field = fields;
    (void)e;
    return 1;
}
}

/* Field under a point [0x10004b80]: walks the segments; the hit segment becomes the edited one
 * (take_segment); its rectangle through R. Counts segments in [esi+0x208]. */
static int hit_field(EditState *st, int bi, int px, int py, int32_t R[4])
{
    Box *b = st->box[bi];
    if (!b || !b->shown)
        return 0;
    int32_t h;
    measure_select(st, b, &h);
    st->limit = 10000;
    st->overwrite = 0;
    st->seg = 0;
    st->field = -1;
    int s = 0, flag = 0;
    memcpy(R, b->r, 4 * sizeof R[0]);
    const char *base = b->text ? b->text : "", *end = base + strlen(base), *p = base, *seg = base;
    int32_t x = b->sx, y = b->sy, cellw = 0;
#define PT_IN(R) (px >= (R)[0] && px < (R)[2] && py >= (R)[1] && py < (R)[3])
    while (p < end) {
        char ch = *p;
        if (ch == '[') {
            if (p[1] == '[') {
                x += cellw ? cellw : cwidth(st, b, s, '[');
                p += 3;
                continue;
            }
            p++;
            if (!isdigit((unsigned char)*p)) {
                p++;
                continue;
            }
            R[2] = b->r[0] + x;
            R[3] = R[1] + h;
            if (PT_IN(R) && take_segment(st, (int32_t)(seg - base), (int32_t)(p - seg - 1), bi, s))
                return 1;
            s = *p - '0';
            cellw = scellw(b, s);
            R[0] = R[2];
            const char *q = p + 1;
            if (stype(b, s) == 2 && *q == '/') {
                q = options(st, p, end, &st->limit, &st->overwrite);
                seg = q;
                if (st->limit != 10000) {
                    for (int32_t k = 0; k < st->limit && q < end; k++) {
                        int32_t w = cellw ? cellw : cwidth(st, b, s, ' ');
                        if (*q != ']' && *q != '\n' && *q != '\r') {
                            if (!cellw)
                                w = cwidth(st, b, s, (uint8_t)*q);
                            q++;
                        }
                        x += w;
                    }
                }
                if (*q == ']' || *q == '\n' || *q == '\r')
                    q--;
                p = q;
            } else {
                seg = q;
            }
            st->seg++;
            flag = 1;
            p++;
        } else if (ch == ']') {
            if (p[1] == ']') {
                x += cellw ? cellw : cwidth(st, b, s, ']');
                p += 3;
                continue;
            }
            if (flag) {
                flag = 0;
                if (stype(b, s) == 2)
                    st->field++;
            }
            R[2] = b->r[0] + x;
            R[3] = R[1] + h;
            if (PT_IN(R) && take_segment(st, (int32_t)(seg - base), (int32_t)(p - seg), bi, s))
                return 1;
            s = 0;
            cellw = scellw(b, 0);
            R[0] = R[2];
            seg = p + 1;
            st->seg++;
            st->limit = 10000;
            st->overwrite = 0;
            p++;
        } else if (ch == '\n') {
            R[2] = b->r[0] + x;
            R[3] = R[1] + h;
            if (PT_IN(R) && take_segment(st, (int32_t)(seg - base), (int32_t)(p - seg), bi, s))
                return 1;
            y += h;
            x = b->sx;
            if (y >= b->r[3] - b->r[1])
                return 0;
            R[0] = b->r[0];
            seg = p + 1;
            R[1] = b->r[1] + y;
            st->limit = 10000;
            st->overwrite = 0;
            p++;
        } else if (ch == '\r') {
            p++;
        } else {
            x += cellw ? cellw : cwidth(st, b, s, (uint8_t)ch);
            p++;
        }
    }
    st->seg++;
    R[2] = b->r[0] + x;
    R[3] = R[1] + h;
    if (PT_IN(R) && take_segment(st, (int32_t)(seg - base), (int32_t)(end - seg), bi, s))
        return 1;
    return 0;
#undef PT_IN
}

/* ---------------------------------------------------------------- drawing ------------------ */

static void fill_row(uint8_t *f, int y, int x0, int x1, uint8_t c)
{
    if (y < 0 || y >= FRAME_H)
        return;
    for (int x = x0 < 0 ? 0 : x0; x < x1 && x < FRAME_W; x++)
        f[y * FRAME_W + x] = c;
}

static int isect(int32_t o[4], const int32_t a[4], const int32_t b[4])
{
    o[0] = a[0] > b[0] ? a[0] : b[0];
    o[1] = a[1] > b[1] ? a[1] : b[1];
    o[2] = a[2] < b[2] ? a[2] : b[2];
    o[3] = a[3] < b[3] ? a[3] : b[3];
    return o[0] < o[2] && o[1] < o[3];
}

/* The frame of one fixed cell [0x10002e96]: the sides of the cell that lie inside the clip. */
static void cell_frame(uint8_t *f, const int32_t clip[4], const int32_t cell[4], uint8_t c)
{
    int32_t I[4];
    if (!isect(I, clip, cell))
        return;
    if (I[1] == cell[1])
        fill_row(f, I[1], I[0], I[2], c);
    if (I[3] == cell[3])
        fill_row(f, I[3] - 1, I[0], I[2], c);
    if (I[0] == cell[0])
        for (int y = I[1]; y < I[3]; y++)
            if (y >= 0 && y < FRAME_H && I[0] >= 0 && I[0] < FRAME_W)
                f[y * FRAME_W + I[0]] = c;
    if (I[2] == cell[2])
        for (int y = I[1]; y < I[3]; y++)
            if (y >= 0 && y < FRAME_H && I[2] - 1 >= 0 && I[2] - 1 < FRAME_W)
                f[y * FRAME_W + I[2] - 1] = c;
}

typedef struct {
    EditState *st;
    Box *b;
    int bi;
    uint8_t *frame;
    int32_t clip[4];
    int32_t x, y, h, cellw;
    int s, show; /* current style; glyphs drawn (not the hidden start of a moved segment) */
    int32_t last_w; /* [esp+0x14]: the previous measured width */
} Pen;

static void pen_select(Pen *pn, int s)
{
    EditState *st = pn->st;
    Box *b = pn->b;
    if (st->edit1 == pn->bi && st->cx0 == pn->x && st->cy0 == pn->y) {
        fontctl_select(&st->fc, b->font, NULL, 0, 0, 0, b->r, &pn->h);
        pn->show = 0;
    } else {
        fontctl_select(&st->fc, b->font, pn->frame, sty(b, s, 0), b->style[s][4], b->style[s][5], b->r, &pn->h);
        pn->show = 1;
    }
}

/* One character [0x10002dc1]: proportional, or centred in a framed fixed cell. */
static void pen_char(Pen *pn, uint8_t ch, long off)
{
    EditState *st = pn->st;
    Box *b = pn->b;
    FontCtl *fc = &st->fc;
    if (st->dragging && (long)st->start + st->idx == off) { /* the dragged letter's place [esi+0x25c] */
        if (!pn->cellw) {
            fontctl_char(fc, ch, pn->x, 10000, &pn->last_w);
            pn->x += pn->last_w;
        } else {
            pn->x += pn->cellw;
        }
        return;
    }
    if (!pn->cellw) {
        fontctl_char(fc, ch, pn->x, pn->y, &pn->last_w);
        pn->x += pn->last_w;
        return;
    }
    FontSlot *fs = fontctl_get(fc, b->font);
    if (fs && !fs->glyph[ch])
        fontctl_char(fc, ch, pn->x, 100000, &pn->last_w);
    if (pn->last_w && fs)
        fontctl_char(fc, ch, pn->x + (pn->cellw - fs->width[ch]) / 2, pn->y, &pn->last_w);
    if (pn->show) {
        int32_t cell[4] = {b->r[0] + pn->x, b->r[1] + pn->y, 0, 0};
        cell[2] = cell[0] + pn->cellw;
        cell[3] = cell[1] + pn->h;
        cell_frame(pn->frame, pn->clip, cell, b->style[pn->s][0x1c]);
    }
    pn->x += pn->cellw;
}

static void draw_box(EditState *st, int bi, uint8_t *frame, const int32_t clip[4])
{
    Box *b = st->box[bi];
    Pen pn;
    memset(&pn, 0, sizeof pn);
    pn.st = st;
    pn.b = b;
    pn.bi = bi;
    pn.frame = frame;
    memcpy(pn.clip, clip, sizeof pn.clip);
    pn.x = b->sx;
    pn.y = b->sy;
    /* the box start is not drawn while its moved segment starts there */
    pen_select(&pn, 0);
    pn.cellw = scellw(b, 0);
    int32_t limit_x = -1;
    const char *base = b->text ? b->text : "", *end = base + strlen(base);
    for (const char *p = base; p < end; p++) {
        char ch = *p;
        if (ch == '\n') {
            pn.y += pn.h;
            pn.x = b->sx;
            pen_select(&pn, pn.s);
            if (pn.y >= b->r[3] - b->r[1])
                break;
        } else if (ch == '\r') {
        } else if (ch == '[') {
            if (p[1] == '[') {
                p += 2;
                pen_char(&pn, '[', p - base);
                continue;
            }
            if (!isdigit((unsigned char)p[1])) {
                pen_char(&pn, '[', p - base);
                continue;
            }
            p++;
            pn.s = *p - '0';
            pn.cellw = scellw(b, pn.s);
            pen_select(&pn, pn.s);
            if (stype(b, pn.s) == 2 && p[1] == '/') {
                int32_t lim = 0, ovr = 0;
                const char *q = p + 1;
                int any = 0;
                while (*q == '/' && q < end) {
                    if (q[1] == 'l' && isdigit((unsigned char)q[2])) {
                        lim = atoi(q + 2);
                        q += 2;
                        while (isdigit((unsigned char)q[1]) && q < end)
                            q++;
                        any = 1;
                        /* the field's cells: spaces in the player, '_' in the editor */
                        int32_t x0 = pn.x;
                        for (int32_t k = 0; k < lim; k++)
                            pen_char(&pn, st->active ? ' ' : '_', -1);
                        limit_x = pn.x;
                        pn.x = x0;
                    } else if (q[1] == 'o') {
                        q++;
                        ovr = 1, any = 1;
                    } else {
                        break;
                    }
                    q++;
                }
                (void)ovr;
                p = any ? q : q - 1;
            }
        } else if (ch == ']') {
            if (p[1] == ']') {
                p += 2;
                pen_char(&pn, ']', p - base);
                continue;
            }
            pn.s = 0;
            pn.cellw = scellw(b, 0);
            pen_select(&pn, 0);
            if (limit_x >= 0) {
                pn.x = limit_x;
                limit_x = -1;
            }
        } else {
            pen_char(&pn, (uint8_t)ch, p - base);
        }
    }
}

static void eb_draw(Engine *e, Comp *c, uint8_t *frame, int level)
{
    EditState *st = c->st;
    (void)e;
    int32_t clip[4] = {0, 0, FRAME_W, FRAME_H};
    for (int i = 0; i < st->nbox; i++) {
        Box *b = st->box[i];
        if (!b || b->level != level || !b->shown)
            continue;
        int32_t I[4];
        if (!isect(I, clip, b->r) || !fontctl_get(&st->fc, b->font))
            continue;
        draw_box(st, i, frame, clip);
    }
    if (!st->active)
        return;
    /* the caret [0x10003110], on every level's pass */
    if (st->focus >= 0 && st->blink && st->edit1 < 0 && !st->dragging) {
        /* clipped to its box as well [obs: 14_9_3_2, a 50-pixel box with a 52-pixel line, shows
         * the caret down to the box's bottom only; the DLL draws the whole rectangle, so the
         * host's redraw of the invalidated caret is the likely clip] */
        int32_t I[4], J[4];
        const Box *fbox = st->focus_box >= 0 && st->focus_box < st->nbox ? st->box[st->focus_box] : NULL;
        if (isect(I, clip, st->caret) && (!fbox || isect(J, I, fbox->r)))
            for (int y = (fbox ? J : I)[1]; y < (fbox ? J : I)[3]; y++)
                fill_row(frame, y, (fbox ? J : I)[0], (fbox ? J : I)[2], st->caret_col);
    }
    /* the dragged letter [0x100031ff -> 0x10002830], in the field's style at its rectangle */
    if (st->dragging && st->focus >= 0 && st->box[st->focus]) {
        Box tb = *st->box[st->focus];
        memcpy(tb.r, st->dragr, sizeof tb.r);
        tb.sx = tb.sy = 0;
        int32_t I[4];
        if (isect(I, clip, tb.r)) {
            Pen pn;
            memset(&pn, 0, sizeof pn);
            pn.st = st;
            pn.b = &tb;
            pn.bi = -2;
            pn.frame = frame;
            memcpy(pn.clip, clip, sizeof pn.clip);
            pn.s = st->fstyle;
            pen_select(&pn, st->fstyle);
            pn.cellw = scellw(&tb, st->fstyle);
            int d = st->dragging;
            st->dragging = 0;
            pen_char(&pn, st->letter, -1);
            st->dragging = d;
        }
    }
    if ((st->edit1 >= 0 || (st->kbd_on && st->kbd_level == level)) && !st->warned) {
        st->warned = 1;
        engine_log(e, "EditBox: movable segments / on-screen keyboard not ported");
    }
}

/* ---------------------------------------------------------------- host interface ----------- */

static void eb_depth_range(const Comp *c, int *lo, int *hi) /* [0x10002750] */
{
    const EditState *st = c->st;
    *lo = *hi = st->kbd_level;
    for (int i = 0; i < st->nbox; i++)
        if (st->box[i]) {
            if (st->box[i]->level < *lo)
                *lo = st->box[i]->level;
            if (st->box[i]->level > *hi)
                *hi = st->box[i]->level;
        }
    if (*lo == 100000 && *hi == 0)
        *lo = *hi = -1;
}

static void free_box(Box *b)
{
    if (!b)
        return;
    free(b->init);
    free(b->text);
    free(b->mask);
    free(b);
}

static void eb_activate(Engine *e, Comp *c) /* [0x10003d70] with 1 */
{
    EditState *st = c->st;
    st->active = 1;
    for (int i = 0; i < st->nbox; i++)
        if (st->box[i]) {
            sset(&st->box[i]->text, st->box[i]->init);
            st->box[i]->sx = st->box[i]->sy = 0;
        }
    st->overwrite = 0;
    st->seg = st->drag_box = st->edit1 = st->focus = st->focus_box = st->kbd_key = -1;
    st->nstored = st->nbox;
    st->blink_next = engine_now(e) + BLINK_MS;
}

static void eb_tick(Engine *e, Comp *c, uint32_t now) /* EBTimer [0x10008ec0 -> 0x10006260] */
{
    (void)e;
    EditState *st = c->st;
    while ((int32_t)(now - st->blink_next) >= 0) {
        st->blink_next += BLINK_MS;
        if (st->active && st->focus >= 0)
            st->blink = !st->blink;
    }
}

static int eb_mouse_move(Engine *e, Comp *c, int x, int y, int level) /* [0x10006dd0] */
{
    EditState *st = c->st;
    if (st->dragging) { /* the letter follows the pointer */
        int32_t w = st->dragr[2] - st->dragr[0], h = st->dragr[3] - st->dragr[1];
        st->dragr[0] = x - st->click_dx;
        st->dragr[1] = y - st->click_dy;
        st->dragr[2] = st->dragr[0] + w;
        st->dragr[3] = st->dragr[1] + h;
    }
    if (!st->active)
        return 0;
    for (int i = st->nbox - 1; i >= 0; i--) {
        Box *b = st->box[i];
        if (!b || !b->shown || b->level != level)
            continue;
        if (x >= b->r[0] && x < b->r[2] && y >= b->r[1] && y < b->r[3]) {
            if (i != st->hovered) {
                engine_release_hover(e);
                st->hovered = i;
                int32_t a = i;
                engine_fire(e, c, "MouseMoveIn", &a, 1);
            }
            return 1;
        }
    }
    return 0;
}

static void eb_mouse_leave(Engine *e, Comp *c) /* [0x100071f0] */
{
    EditState *st = c->st;
    if (st->hovered >= 0) {
        int32_t a = st->hovered;
        st->hovered = -1;
        engine_fire(e, c, "MouseMoveOut", &a, 1);
        return;
    }
    st->hovered = -1;
}

static int eb_button_down(Engine *e, Comp *c, int x, int y, int level) /* [0x10005250] */
{
    EditState *st = c->st;
    for (int i = st->nbox - 1; i >= 0; i--) {
        Box *b = st->box[i];
        if (!b || b->level != level || !(x >= b->r[0] && x < b->r[2] && y >= b->r[1] && y < b->r[3]))
            continue;
        if (!st->active) { /* editor: the box follows the mouse */
            st->drag_box = i;
            st->click_dx = x - b->r[0];
            st->click_dy = y - b->r[1];
            return 1;
        }
        int32_t saved = st->seg, R[4];
        if (!hit_field(st, i, x, y, R)) {
            int32_t a[2] = {i, st->seg};
            engine_fire(e, c, "ClickOnText", a, 2);
            st->seg = saved;
            if (st->focus_box != i && set_focus(e, c, st, i, 0))
                return 1;
            continue;
        }
        int32_t a[2] = {i, st->seg};
        engine_fire(e, c, "ClickOnText", a, 2);
        b = st->box[i];
        if (!b)
            return 1;
        st->cx0 = R[0] - b->r[0];
        st->cy0 = R[1] - b->r[1];
        st->click_dx = x - R[0];
        st->click_dy = y - R[1];
        memcpy(st->fieldr, R, sizeof st->fieldr);
        if (st->focus >= 0) {
            memcpy(st->caret, R, sizeof st->caret);
            st->caret[1]++;
            st->caret[3]--;
            Box *fb = st->box[st->focus];
            if (saved != st->seg) {
                if (st->cx0 < 0 && fb) {
                    st->caret[0] -= fb->sx;
                    st->cx0 -= fb->sx;
                    fb->sx = 0;
                }
            } else if (fb) { /* the same field again: the caret goes under the pointer */
                int32_t h;
                measure_select(st, fb, &h);
                st->caret[0] = b->r[0] + st->cx0;
                /* w starts as the line height (the select call's output), as in the original */
                int32_t w = h, n = (int32_t)slen(st->buf);
                while (st->idx < n && st->caret[0] < x) {
                    w = cwidth(st, fb, st->fstyle, (uint8_t)st->buf[st->idx]);
                    st->caret[0] += w;
                    st->idx++;
                }
                if (st->idx) {
                    st->idx--;
                    st->caret[0] -= w;
                }
                /* on the letter itself, with a dragging style: pick the letter up [0x1000565b] */
                if (st->caret[0] + w >= x && sty(fb, st->fstyle, 0x14) && n > st->idx) {
                    st->dragging = 1;
                    st->letter = (uint8_t)st->buf[st->idx];
                    st->click_dx = x - st->caret[0];
                    st->click_dy = y - st->caret[1];
                    int32_t lw = cwidth(st, fb, st->fstyle, st->letter);
                    st->dragr[0] = st->caret[0];
                    st->dragr[1] = st->caret[1] - 1;
                    st->dragr[2] = st->caret[0] + lw;
                    st->dragr[3] = st->caret[3] + 1;
                    memcpy(st->dfield, R, sizeof st->dfield);
                }
            }
            st->caret[2] = st->caret[0] + 2;
        }
        st->focus_box = i;
        return 1;
    }
    return 0;
}

static void eb_button_up(Engine *e, Comp *c, int x, int y) /* [0x100058b0] */
{
    EditState *st = c->st;
    st->drag_box = -1;
    if (!st->dragging)
        return;
    /* the dropped letter changes places with the letter under the pointer [0x10005bd7] */
    st->dragging = 0;
    Box *b = st->focus >= 0 ? st->box[st->focus] : NULL;
    if (!b || !st->buf || !(x >= b->r[0] && x < b->r[2] && y >= b->r[1] && y < b->r[3]) ||
        !(x >= st->dfield[0] && x < st->dfield[2] && y >= st->dfield[1] && y < st->dfield[3]))
        return;
    int32_t n = (int32_t)slen(st->buf), k = 0, x0 = st->dfield[0];
    /* every step is as wide as the dragged letter (its index, not k, is measured) */
    while (k < n && x0 < x) {
        x0 += cwidth(st, b, st->fstyle, (uint8_t)st->buf[st->idx]);
        k++;
    }
    if (k)
        k--;
    if (k == st->idx || x0 < x)
        return;
    char old = st->buf[k];
    st->buf[k] = (char)st->letter;
    st->buf[st->idx] = old;
    rebuild(b, st->start, st->buf, st->tail);
    mask_check(e, c, st, st->focus);
}

/* Keys [0x100062a0]: virtual-key codes on release (arrows, Home, End, Delete) and characters
 * (WM_CHAR: Backspace, Tab, Enter, printable ASCII). */
static int eb_key_down(Engine *e, Comp *c, uint32_t key, int level)
{
    EditState *st = c->st;
    if (!st->active || st->focus < 0 || !st->box[st->focus] || st->box[st->focus]->level != level)
        return 0;
    int bi = st->focus;
    Box *b = st->box[bi];
    int s = st->fstyle;
    int32_t h, wq = sfixed(b, s) ? sty(b, s, 0x20) : 0;
    if (!wq)
        fontctl_char(&st->fc, 'Q', 0, 0, &wq); /* measured before the select, as the original */
    measure_select(st, b, &h);
    int handled = 0, check = 0, n = (int32_t)slen(st->buf);
    int32_t w;
    switch (key) {
    case 8: /* Backspace */
        if (st->idx) {
            w = cwidth(st, b, s, (uint8_t)st->buf[st->idx - 1]);
            st->caret[0] -= w;
            st->caret[2] -= w;
            if (b->sx < 0 && st->caret[0] < b->r[0]) {
                b->sx += w;
                st->caret[0] += w;
                st->caret[2] += w;
            }
            memmove(st->buf + st->idx - 1, st->buf + st->idx, (size_t)(n - st->idx + 1));
            st->idx--;
            goto rebuild;
        }
        break;
    case 9: { /* Tab: the next editable field, or the first */
        const char *base = b->text ? b->text : "";
        size_t tl = strlen(base);
        long k = (long)tl - st->start;
        const char *p = base + (st->start < 0 ? 0 : st->start);
        for (; k >= 0; k--, p++)
            if (*p == '[' && isdigit((unsigned char)p[1]) && stype(b, p[1] - '0') == 2)
                break;
        if (k >= 0) {
            st->field++;
            set_focus(e, c, st, bi, st->field);
        } else {
            st->field = 0;
            set_focus(e, c, st, bi, 0);
        }
        break;
    }
    case 0x0d: { /* Enter */
        int32_t a = bi;
        engine_fire(e, c, "Enter", &a, 1);
        return 0;
    }
    case 0x23: /* End */
        while (st->idx < n) {
            w = cwidth(st, b, s, (uint8_t)st->buf[st->idx]);
            st->caret[0] += w;
            st->caret[2] += w;
            if (st->caret[0] > b->r[2] - wq) {
                b->sx -= w;
                st->caret[0] -= w;
                st->caret[2] -= w;
            }
            st->idx++;
        }
        handled = 1;
        break;
    case 0x24: /* Home */
        for (st->idx--; st->idx >= 0; st->idx--) {
            w = cwidth(st, b, s, (uint8_t)st->buf[st->idx]);
            st->caret[0] -= w;
            st->caret[2] -= w;
            if (st->caret[0] < b->r[0]) {
                b->sx += w;
                st->caret[0] += w;
                st->caret[2] += w;
            }
        }
        st->idx = 0;
        handled = 1;
        break;
    case 0x25: /* Left */
        if (st->idx) {
            st->idx--;
            w = cwidth(st, b, s, (uint8_t)st->buf[st->idx]);
            st->caret[0] -= w;
            st->caret[2] -= w;
            if (b->sx < 0 && st->caret[0] < b->r[0]) {
                b->sx += w;
                st->caret[0] += w;
                st->caret[2] += w;
            }
        }
        handled = 1;
        break;
    case 0x27: /* Right */
        if (st->idx < n) {
            w = cwidth(st, b, s, (uint8_t)st->buf[st->idx]);
            st->caret[0] += w;
            st->caret[2] += w;
            if (st->caret[0] > b->r[2] - wq) {
                b->sx -= w;
                st->caret[0] -= w;
                st->caret[2] -= w;
            }
            st->idx++;
        }
        handled = 1;
        break;
    case 0x26: case 0x28: case 0x2f: /* Up, Down, '/' */
        break;
    case 0x2e: /* Delete */
        if (st->idx < n) {
            memmove(st->buf + st->idx, st->buf + st->idx + 1, (size_t)(n - st->idx));
            check = 1;
            goto rebuild;
        }
        break;
    default: {
        if (key > 0xff || !(key >= 0x20 && key <= 0x7e)) /* MSVCRT isprint, "C" locale */
            break;
        int cs = sty(b, s, 0x10);
        uint8_t ch = (uint8_t)(cs == 1 ? tolower((int)key) : cs == 2 ? toupper((int)key) : (int)key);
        w = 0;
        if (!st->overwrite && n < st->limit) {
            char *p = realloc(st->buf, (size_t)n + 2);
            if (!p)
                break;
            st->buf = p;
            memmove(p + st->idx + 1, p + st->idx, (size_t)(n - st->idx + 1));
            p[st->idx] = (char)ch;
            st->idx++;
            w = cwidth(st, b, s, ch);
            st->caret[2] += w;
            st->caret[0] += w;
        } else {
            if (st->idx >= st->limit)
                break;
            if (n < st->limit && n <= st->idx) {
                char *p = realloc(st->buf, (size_t)n + 2);
                if (!p)
                    break;
                st->buf = p;
                p[n] = (char)ch;
                p[n + 1] = 0;
            } else if (st->idx < n) {
                st->buf[st->idx] = (char)ch;
            }
            if (st->idx < st->limit) {
                st->idx++;
                w = cwidth(st, b, s, ch);
                st->caret[0] += w;
                st->caret[2] += w;
            }
        }
        if (st->caret[0] > b->r[2] - wq) {
            b->sx -= w;
            st->caret[0] -= w;
            st->caret[2] -= w;
        }
        check = 1;
        goto rebuild;
    }
    }
    goto done;
rebuild:
    rebuild(b, st->start, st->buf, st->tail);
    handled = 1;
done:
    if (handled && check && st->box[bi])
        mask_check(e, c, st, bi);
    return handled;
}

/* ---------------------------------------------------------------- script methods ----------- */

static int32_t iarg(Value *a, int n, int i) { return i < n ? value_int(&a[i]) : 0; }

static const char *sarg(Value *a, int n, int i) { return i < n && a[i].str ? a[i].str : ""; }

static int eb_call(Engine *e, Comp *c, const char *m, Value *a, int n)
{
    EditState *st = c->st;
    if (strcmp(m, "Create") == 0) { /* (x, y, w, h, level, &id, editable, maxlen) [0x10007470] */
        if (st->nbox >= MAX_BOXES)
            return 1;
        Box *b = calloc(1, sizeof *b);
        if (!b)
            return 1;
        int32_t x = iarg(a, n, 0), y = iarg(a, n, 1);
        b->r[0] = x;
        b->r[1] = y;
        b->r[2] = x + iarg(a, n, 2);
        b->r[3] = y + iarg(a, n, 3);
        b->level = iarg(a, n, 4);
        b->f228 = b->shown = 1;
        memcpy(b->style[0], st->defstyle, 0x34);
        memset(b->style[0] + 0x0c, 0, 4);
        b->style[0][0x0c] = iarg(a, n, 6) ? 2 : 0; /* the editable flag replaces the type */
        int32_t maxlen = iarg(a, n, 7);
        sset(&b->init, "");
        sset(&b->text, "");
        sset(&b->mask, "");
        if (maxlen > 0) {
            char pre[32];
            snprintf(pre, sizeof pre, "[0/l%d ]", (int)maxlen);
            sset(&b->text, pre);
            sset(&b->init, pre);
            b->maxlen = maxlen;
        }
        b->font = st->deffont;
        st->box[st->nbox] = b;
        if (n > 5)
            value_set_ref(&a[5], st->nbox);
        st->nbox++;
        return 1;
    }
    int id = iarg(a, n, 0);
    Box *b = id >= 0 && id < st->nbox ? st->box[id] : NULL;
    if (strcmp(m, "SetText") == 0) { /* [0x10007740] */
        if (!b)
            return 1;
        if (b->maxlen) {
            const char *t = sarg(a, n, 1);
            size_t len = strlen(t) + 40;
            char *p = malloc(len);
            if (p) {
                snprintf(p, len, "[0/l%d %s]", (int)b->maxlen, t);
                free(b->init);
                b->init = p;
            }
        } else {
            sset(&b->init, sarg(a, n, 1));
        }
        sset(&b->text, b->init);
        mask_check(e, c, st, id);
        return 1;
    }
    if (strcmp(m, "SetMask") == 0) { /* [0x10007860] */
        if (b) {
            sset(&b->mask, sarg(a, n, 1));
            mask_check(e, c, st, id);
        }
        return 1;
    }
    if (strcmp(m, "GetText") == 0) { /* (id, &str, n) [0x10007940] */
        if (!b || n < 2)
            return 1;
        int32_t max = iarg(a, n, 2);
        const char *t = b->text ? b->text : "";
        size_t tl = strlen(t), from = 0, len = tl;
        if (id >= st->nstored) { /* "[0/l<n> " and the closing "]" stripped */
            char pre[32];
            snprintf(pre, sizeof pre, "[0/l%d ", (int)b->maxlen);
            from = strlen(pre);
            len = tl > from ? tl - from - 1 : 0;
        }
        if ((int32_t)len > max)
            len = max < 0 ? 0 : (size_t)max;
        char *p = sdup(t + (from < tl ? from : tl), len);
        if (p) {
            value_set_str(&a[1], p);
            free(p);
        }
        return 1;
    }
    if (strcmp(m, "MoveTo") == 0) { /* [0x10007a90] */
        if (b) {
            int32_t nx = iarg(a, n, 1), ny = iarg(a, n, 2);
            b->r[2] += nx - b->r[0];
            b->r[3] += ny - b->r[1];
            b->r[0] = nx;
            b->r[1] = ny;
        }
        return 1;
    }
    if (strcmp(m, "Destroy") == 0) { /* stored boxes stay [0x10007b40] */
        if (b && id >= st->nstored) {
            free_box(b);
            st->box[id] = NULL;
            if (st->focus == id)
                st->focus = -1;
            if (st->focus_box == id)
                st->focus_box = -1;
        }
        return 1;
    }
    if (strcmp(m, "SetFocus") == 0) { /* [0x10007c50] */
        if (b) {
            set_focus(e, c, st, id, iarg(a, n, 1));
        } else if (st->focus >= 0) {
            st->focus = -1;
            st->focus_box = -1;
        }
        return 1;
    }
    return 0;
}

static void eb_free(Comp *c)
{
    EditState *st = c->st;
    if (!st)
        return;
    for (int i = 0; i < st->nbox; i++)
        free_box(st->box[i]);
    fontctl_free(&st->fc);
    free(st->buf);
    free(st);
    c->st = NULL;
}

const CompOps edit_ops = {
    .activate = eb_activate,
    .depth_range = eb_depth_range,
    .draw = eb_draw,
    .tick = eb_tick,
    .mouse_move = eb_mouse_move,
    .mouse_leave = eb_mouse_leave,
    .button_down = eb_button_down,
    .button_up = eb_button_up,
    .key_down = eb_key_down,
    .call = eb_call,
    .free = eb_free,
};

/* Stored boxes [Serialize 0x10003ee0]: the record and its two strings (text, mask). */
int edit_create(Engine *e, Comp *c)
{
    const BdfEdit *d = NULL;
    for (size_t i = 0; i < c->src->nedits; i++)
        if (c->src->edits[i].comp == c->index)
            d = &c->src->edits[i];
    EditState *st = calloc(1, sizeof *st);
    if (!st)
        return -1;
    c->st = st;
    c->ops = &edit_ops;
    st->hovered = st->focus = st->focus_box = st->edit1 = st->drag_box = st->kbd_key = -1;
    if (!d)
        return 0;
    fontctl_init(&st->fc, d->fonts, engine_raster(e));
    st->caret_col = d->caret_colour;
    if (d->style)
        memcpy(st->defstyle, d->style, 0x34);
    st->deffont = (int32_t)d->u148;
    if (d->kbd) {
        st->kbd_on = ri32(d->kbd + 0x00);
        st->kbd_level = ri32(d->kbd + 0x08);
    }
    for (uint32_t i = 0; i < d->nboxes && st->nbox < MAX_BOXES; i++) {
        const uint8_t *r = d->boxes[i].rec;
        Box *b = calloc(1, sizeof *b);
        if (!b)
            break;
        b->maxlen = ri32(r + 0x00);
        for (int k = 0; k < 4; k++)
            b->r[k] = ri32(r + 0x08 + 4 * k);
        b->level = ri32(r + 0x18);
        b->font = ri32(r + 0x1c);
        memcpy(b->style, r + 0x20, sizeof b->style);
        b->f228 = ri32(r + 0x228);
        b->shown = ri32(r + 0x22c);
        b->nocase = ri32(r + 0x244);
        b->init = sdup((const char *)d->boxes[i].s230, d->boxes[i].s230_len);
        b->text = sdup((const char *)d->boxes[i].s230, d->boxes[i].s230_len);
        b->mask = sdup((const char *)d->boxes[i].s238, d->boxes[i].s238_len);
        st->box[st->nbox++] = b;
    }
    st->nstored = st->nbox;
    /* features the data asks for that are not ported yet (the page survey lists them) */
    int mov = 0;
    for (int i = 0; i < st->nbox; i++)
        for (int s = 0; s < 10; s++)
            mov |= stype(st->box[i], s) == 1;
    if (st->kbd_on)
        engine_log(e, "EditBox: on-screen keyboard not ported");
    if (mov)
        engine_log(e, "EditBox: movable segments not ported");
    return 0;
}
