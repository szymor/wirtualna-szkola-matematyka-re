/* wsm-tool: headless checks and canonical dumps (links only the core).
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 *   wsm-tool ls DISC                     list files (DISC = .iso image or extracted directory)
 *   wsm-tool check DISC                  parse every DATA/<name>.BDF to its last byte
 *   wsm-tool dump DISC NAME              canonical dump of one page (same text as tools/bdf.py)
 *   wsm-tool dumpall DISC OUTDIR         canonical dumps: OUTDIR/<NAME>.txt for every page, group and
 *                                        START.PRJ, OUTDIR/<NAME>.bvf.txt with video frame/audio CRCs
 *   wsm-tool vfscmp IMAGE DIR            ISO back end vs directory back end: names, sizes, bytes
 *   wsm-tool scriptrun DISC [PAGE]       dry run of the scripts with a stub engine: START.PRJ, then per
 *                                        page OnOpenPage and every other page/component handler */
#include "formats/bdf.h"
#include "formats/bvf.h"
#include "formats/grp.h"
#include "script/interp.h"
#include "script/precompile.h"
#include "util/dump.h"
#include "vfs/vfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Vfs *open_disc(const char *path)
{
    char err[256];
    Vfs *v = vfs_open(path, err, sizeof err);
    if (!v)
        fprintf(stderr, "wsm-tool: %s\n", err);
    return v;
}

static int has_ext(const char *name, const char *ext)
{
    size_t n = strlen(name);
    return strncmp(name, "DATA/", 5) == 0 && n > 4 && strcmp(name + n - 4, ext) == 0;
}

static int is_page(const char *name) { return has_ext(name, ".BDF"); }

typedef struct {
    uint32_t crc;
    size_t n;
} AudioSum;

static void audio_sum(void *ud, const uint8_t *pcm, size_t n)
{
    /* CRC-32 over the concatenated audio, computed incrementally (same as zlib.crc32). */
    AudioSum *a = ud;
    static uint32_t table[256];
    if (!table[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++)
                c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    uint32_t c = a->crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++)
        c = table[(c ^ pcm[i]) & 0xFF] ^ (c >> 8);
    a->crc = c ^ 0xFFFFFFFFu;
    a->n += n;
}

/* Decodes every video of a container; writes the per-video lines of tools/bvf.py dumpall to out
 * (may be NULL). Returns number of failed videos. */
static int dump_videos(const BdfPage *pg, const char *name, FILE *out, size_t *nlines)
{
    int bad = 0;
    char err[256];
    for (size_t i = 0; i < pg->ntvideos; i++) {
        const BdfTVideo *t = &pg->tvideos[i];
        BvfDecoder v;
        if (bvf_open(&v, t->stream, t->stream_len, t->rec, err, sizeof err) != 0) {
            fprintf(stderr, "FAIL %s video %zu: %s\n", name, i, err);
            bad++;
            continue;
        }
        size_t cap = 64, n = 0;
        uint32_t *crcs = malloc(cap * sizeof *crcs);
        AudioSum a = {0, 0};
        int rc;
        while (crcs && (rc = bvf_next(&v, audio_sum, &a, err, sizeof err)) == 1) {
            if (n == 0) { /* frame 0 must equal the record's bottom-up bitmap [code 0x100020d0] */
                size_t stride = (v.width + 3) & ~3u;
                for (uint32_t y = 0; y < v.height && rc == 1; y++)
                    if (memcmp(t->bitmap + (size_t)(v.height - 1 - y) * stride, v.canvas + (size_t)y * v.width,
                               v.width) != 0) {
                        snprintf(err, sizeof err, "frame 0 differs from the record bitmap");
                        rc = -1;
                    }
                if (rc != 1)
                    break;
            }
            if (n == cap) {
                uint32_t *p = realloc(crcs, (cap *= 2) * sizeof *crcs);
                if (!p)
                    break;
                crcs = p;
            }
            crcs[n++] = crc32_iso(v.canvas, (size_t)v.width * v.height);
        }
        if (!crcs || rc != 0) {
            fprintf(stderr, "FAIL %s component %u video %u: %s\n", name, t->comp, t->index, crcs ? err : "oom");
            bad++;
        } else if (out) {
            fprintf(out, "component %u video %u: %ux%u %zu frames, audio %zu bytes crc32:%08x\n", t->comp,
                    t->index, v.width, v.height, n, a.n, a.crc);
            for (size_t k = 0; k < n; k++)
                fprintf(out, "  frame %zu crc32:%08x\n", k, crcs[k]);
            (*nlines)++;
        }
        free(crcs);
        bvf_close(&v);
    }
    return bad;
}

/* Returns 0 ok, 1 parse failure, 2 skipped (not a page: the MZ marker copy PAGE7A.BDF). */
static int parse_one(Vfs *v, const char *name, FILE *out, char *err, size_t errlen)
{
    uint8_t *data;
    size_t len;
    if (vfs_read(v, name, &data, &len, err, errlen) != 0)
        return 1;
    if (len >= 2 && data[0] == 'M' && data[1] == 'Z') {
        free(data);
        return 2;
    }
    BdfPage page;
    Dump dump = {out, 0};
    int rc = bdf_parse(data, len, &page, out ? &dump : NULL, err, errlen) == 0 ? 0 : 1;
    if (rc == 0)
        bdf_free(&page);
    free(data);
    return rc;
}

static int cmd_ls(Vfs *v)
{
    for (size_t i = 0; i < vfs_count(v); i++)
        printf("%10u  %s\n", vfs_size(v, i), vfs_name(v, i));
    return 0;
}

static int cmd_check(Vfs *v)
{
    int ok = 0, bad = 0;
    char err[256];
    for (size_t i = 0; i < vfs_count(v); i++) {
        const char *name = vfs_name(v, i);
        if (!is_page(name))
            continue;
        int rc = parse_one(v, name, NULL, err, sizeof err);
        if (rc == 2)
            printf("skip %s: executable (CD marker copy)\n", name);
        else if (rc == 1) {
            printf("FAIL %s: %s\n", name, err);
            bad++;
        } else
            ok++;
    }
    printf("%d ok, %d failed\n", ok, bad);
    return bad ? 1 : 0;
}

static int cmd_dump(Vfs *v, const char *name)
{
    char err[256];
    int rc = parse_one(v, name, stdout, err, sizeof err);
    if (rc == 1)
        fprintf(stderr, "wsm-tool: %s: %s\n", name, err);
    return rc;
}

/* Recomputes the precompiler tables of a page (same text as tools/script_pre.py dumpall). */
static void dump_precompile(const BdfPage *pg, FILE *f)
{
    PreComponent *pc = calloc(pg->ncomponents + 1, sizeof *pc);
    const uint8_t **names = NULL;
    size_t *lens = NULL, total = 0;
    for (size_t i = 0; i < pg->ncomponents; i++)
        total += pg->components[i].nevents;
    names = calloc(total + 1, sizeof *names);
    lens = calloc(total + 1, sizeof *lens);
    if (!pc || !names || !lens) {
        fputs("error: out of memory\n", f);
        free(pc);
        free(names);
        free(lens);
        return;
    }
    size_t k = 0;
    for (size_t i = 0; i < pg->ncomponents; i++) {
        const BdfComponent *c = &pg->components[i];
        pc[i].name = (const uint8_t *)c->name;
        pc[i].name_len = strlen(c->name);
        pc[i].events = names + k;
        pc[i].event_lens = lens + k;
        pc[i].nevents = c->nevents;
        for (uint32_t e = 0; e < c->nevents; e++, k++) {
            names[k] = c->events[e].name;
            lens[k] = c->events[e].name_len;
        }
    }
    PreResult r;
    if (precompile(pg->script, pg->script_len, pc, pg->ncomponents, &r) != 0) {
        fprintf(f, "error: %s\n", r.err);
    } else {
        fputs("handlers:", f);
        for (int e = 0; e < EV_COUNT; e++)
            fprintf(f, " %s=%u", pre_event_names[e], r.handlers[e]);
        fputc('\n', f);
        size_t base = 0;
        for (size_t i = 0; i < pg->ncomponents; i++) {
            for (size_t e = 0; e < pc[i].nevents; e++)
                if (r.event_offsets[base + e])
                    fprintf(f, "event %zu %zu %u\n", i, e, r.event_offsets[base + e]);
            base += pc[i].nevents;
        }
        for (size_t i = 0; i < r.nswitches; i++) {
            const PreSwitch *w = &r.switches[i];
            fprintf(f, "switch %zu %u %u %u\n", i, w->start, w->end, w->deflt);
            for (size_t c = 0; c < w->ncases; c++)
                fprintf(f, "  case %u %u\n", w->cases[c].value, w->cases[c].offset);
        }
        for (size_t i = 0; i < r.nfuncs; i++)
            fprintf(f, "function %u %u\n", r.funcs[i].offset, r.funcs[i].type);
    }
    precompile_free(&r);
    free(pc);
    free(names);
    free(lens);
}

static int cmd_dumpall(Vfs *v, const char *outdir)
{
    int bad = 0;
    char err[256], path[1024];
    for (size_t i = 0; i < vfs_count(v); i++) {
        const char *name = vfs_name(v, i);
        int page = is_page(name), group = has_ext(name, ".GRP"), prj = strcmp(name, "DATA/START.PRJ") == 0;
        if (!page && !group && !prj)
            continue;
        uint8_t *data;
        size_t len;
        if (vfs_read(v, name, &data, &len, err, sizeof err) != 0) {
            fprintf(stderr, "FAIL %s: %s\n", name, err);
            bad++;
            continue;
        }
        if (len >= 2 && data[0] == 'M' && data[1] == 'Z') { /* PAGE7A.BDF: CD marker copy */
            free(data);
            continue;
        }
        snprintf(path, sizeof path, "%s/%s.txt", outdir, name + 5);
        FILE *f = fopen(path, "wb");
        if (!f) {
            fprintf(stderr, "wsm-tool: cannot write %s\n", path);
            free(data);
            return 1;
        }
        Dump dump = {f, 0};
        BdfPage pg, *comps = NULL;
        GrpFile g;
        PrjFile p;
        int rc;
        if (page) {
            rc = bdf_parse(data, len, &pg, &dump, err, sizeof err);
            comps = rc == 0 ? &pg : NULL;
        } else if (group) {
            rc = grp_parse(data, len, &g, &dump, err, sizeof err);
            comps = rc == 0 ? &g.comps : NULL;
        } else {
            rc = prj_parse(data, len, &p, &dump, err, sizeof err);
            if (rc == 0)
                prj_free(&p);
        }
        fclose(f);
        if (rc != 0) {
            fprintf(stderr, "FAIL %s: %s\n", name, err);
            bad++;
        }
        if (comps && comps->ntvideos) {
            snprintf(path, sizeof path, "%s/%s.bvf.txt", outdir, name + 5);
            FILE *vf = fopen(path, "wb");
            size_t nl = 0;
            bad += dump_videos(comps, name, vf, &nl);
            if (vf)
                fclose(vf);
        }
        if (page && rc == 0) {
            snprintf(path, sizeof path, "%s/%s.pre.txt", outdir, name + 5);
            FILE *pf = fopen(path, "wb");
            if (pf) {
                dump_precompile(&pg, pf);
                fclose(pf);
            }
            bdf_free(&pg);
        }
        if (group && rc == 0)
            grp_free(&g);
        free(data);
    }
    return bad ? 1 : 0;
}

static int cmd_vfscmp(Vfs *a, Vfs *b)
{
    int diff = 0;
    if (vfs_count(a) != vfs_count(b)) {
        printf("file count differs: %zu vs %zu\n", vfs_count(a), vfs_count(b));
        diff = 1;
    }
    char err[256];
    for (size_t i = 0; i < vfs_count(a); i++) {
        const char *name = vfs_name(a, i);
        long j = vfs_find(b, name);
        if (j < 0) {
            printf("missing in directory: %s\n", name);
            diff = 1;
            continue;
        }
        uint8_t *da, *db;
        size_t la, lb;
        if (vfs_read(a, name, &da, &la, err, sizeof err) != 0 ||
            vfs_read(b, name, &db, &lb, err, sizeof err) != 0) {
            printf("read error %s: %s\n", name, err);
            return 1;
        }
        if (la != lb || memcmp(da, db, la) != 0) {
            printf("content differs: %s\n", name);
            diff = 1;
        }
        free(da);
        free(db);
    }
    printf(diff ? "DIFFERENT\n" : "identical: %zu files\n", vfs_count(a));
    return diff;
}

/* ------------------------------------------------------------------ scriptrun --------------- */

typedef struct {
    ScriptComponent *sc;
    char **names; /* owned NUL-terminated copies */
    size_t n;
} CompTable;

static void comptable_free(CompTable *t)
{
    for (size_t i = 0; t->sc && i < t->n; i++) {
        for (size_t m = 0; m < t->sc[i].nmethods; m++)
            free((char *)t->sc[i].methods[m]);
        free((void *)t->sc[i].methods);
        free((void *)t->sc[i].method_argtypes);
    }
    free(t->sc);
    memset(t, 0, sizeof *t);
}

static int comptable_build(const BdfPage *pg, CompTable *t)
{
    memset(t, 0, sizeof *t);
    t->sc = calloc(pg->ncomponents + 1, sizeof *t->sc);
    if (!t->sc)
        return -1;
    t->n = pg->ncomponents;
    for (size_t i = 0; i < pg->ncomponents; i++) {
        const BdfComponent *c = &pg->components[i];
        char **names = calloc(c->nmethods + 1, sizeof *names);
        const uint8_t **types = calloc(c->nmethods + 1, sizeof *types);
        t->sc[i].name = c->name;
        t->sc[i].methods = (const char *const *)names;
        t->sc[i].method_argtypes = (const uint8_t *const *)types;
        if (!names || !types)
            return -1;
        for (uint32_t m = 0; m < c->nmethods; m++) {
            if (!(names[m] = malloc(c->methods[m].name_len + 1)))
                return -1;
            memcpy(names[m], c->methods[m].name, c->methods[m].name_len);
            names[m][c->methods[m].name_len] = 0;
            types[m] = c->methods[m].arg_types;
            t->sc[i].nmethods++;
        }
    }
    return 0;
}

typedef struct {
    Vfs *v;
    Interp *in;
    const PreResult *pre;
    GrpFile grp;
    uint8_t *grp_data;
    int have_grp;
    CompTable grp_comps;
    unsigned seed;
    unsigned long calls[18];
    unsigned long comp_calls;
} Stub;

static void stub_unload_group(Stub *st)
{
    if (st->have_grp) {
        comptable_free(&st->grp_comps);
        grp_free(&st->grp);
        free(st->grp_data);
        st->have_grp = 0;
    }
    interp_set_groups(st->in, NULL, 0);
}

static int stub_builtin(void *ud, int index, Value *args, int nargs, Value *ret, char *err, size_t errlen)
{
    Stub *st = ud;
    st->calls[index]++;
    if (index == 12) /* IsProject */
        ret->type = T_INT, ret->bits = 1;
    if (index == 14 && nargs == 1 && args[0].str) { /* LoadGroup: makes Group.X names callable */
        char path[300];
        size_t len;
        stub_unload_group(st);
        snprintf(path, sizeof path, "DATA/%s", args[0].str);
        for (char *q = path; *q; q++)
            if (*q >= 'a' && *q <= 'z')
                *q -= 32;
        if (vfs_read(st->v, path, &st->grp_data, &len, err, errlen) != 0)
            return 0;
        if (grp_parse(st->grp_data, len, &st->grp, NULL, err, errlen) != 0) {
            free(st->grp_data);
            return 0;
        }
        st->have_grp = 1;
        if (comptable_build(&st->grp.comps, &st->grp_comps) != 0) {
            snprintf(err, errlen, "out of memory");
            return 0;
        }
        interp_set_groups(st->in, st->grp_comps.sc, st->grp_comps.n);
    }
    if (index == 15) /* CloseGroup */
        stub_unload_group(st);
    return 1;
}

static int stub_component(void *ud, int group, int comp, const char *method, Value *args, int nargs, char *err,
                          size_t errlen)
{
    (void)group, (void)comp, (void)method, (void)err, (void)errlen;
    Stub *st = ud;
    st->comp_calls++;
    for (int i = 0; i < nargs; i++) /* answers through references: 0 */
        if (args[i].type == T_REFNUM && args[i].ref) {
            Var *r = args[i].ref;
            if (r->count && args[i].ref_index >= 0)
                r->nums[args[i].ref_index] = 0;
            else
                r->bits = 0;
        }
    return 1;
}

static int stub_rand(void *ud)
{
    Stub *st = ud;
    st->seed = st->seed * 214013u + 2531011u; /* MSVCRT */
    return (int)((st->seed >> 16) & 0x7fff);
}

static int stub_storage(void *ud, int method, Var *obj, const char *name, Var *var, int32_t *ret)
{
    (void)ud, (void)method, (void)obj, (void)name, (void)var;
    *ret = 0;
    return 1;
}

static int stub_close_page(void *ud)
{
    Stub *st = ud;
    uint32_t h = st->pre ? st->pre->handlers[EV_ONCLOSEPAGE] : 0;
    return h ? interp_call(st->in, h, NULL, 0) : 1;
}

/* Number of parameters declared at a handler (text between its parentheses). */
static int handler_params(const uint8_t *s, size_t len, uint32_t at)
{
    size_t p = at;
    while (p < len && s[p] != '(')
        p++;
    int n = 0, word = 0;
    for (p++; p < len && s[p] != ')'; p++) {
        if (s[p] == ',')
            n++;
        else if (s[p] != ' ' && s[p] != '\t' && s[p] != '\r' && s[p] != '\n')
            word = 1;
    }
    if (!word)
        return 0;
    size_t q = at;
    while (q < len && s[q] != '(')
        q++;
    q++;
    while (q < len && (s[q] == ' ' || s[q] == '\t'))
        q++;
    if (n == 0 && len - q >= 4 && memcmp(s + q, "void", 4) == 0)
        return 0;
    return n + 1;
}

typedef struct {
    uint32_t at;
    char what[200];
} Handler;

static int call_handler(Stub *st, uint32_t at, const BdfPage *pg, int32_t val)
{
    int32_t args[16];
    for (int i = 0; i < 16; i++)
        args[i] = val;
    interp_set_step_limit(st->in, 5000000);
    int ok = interp_call(st->in, at, args, handler_params(pg->script, pg->script_len, at));
    interp_set_step_limit(st->in, 0);
    return ok;
}

/* Runs handler h with all arguments = val on a freshly opened page; with `warm`, every other
 * handler runs first (errors ignored) so that page variables hold values set by earlier events. */
static int try_handler(Stub *st, const Handler *hs, size_t nh, size_t h, const BdfPage *pg, int32_t val,
                       int warm, char *err, size_t errlen)
{
    if (!interp_open_page(st->in)) {
        snprintf(err, errlen, "OnOpenPage: %s", interp_error(st->in));
        return 0;
    }
    for (size_t i = 0; warm && i < nh && !interp_stopped(st->in); i++)
        if (i != h)
            call_handler(st, hs[i].at, pg, val);
    if (interp_stopped(st->in))
        return 1;
    int ok = call_handler(st, hs[h].at, pg, val);
    if (!ok)
        snprintf(err, errlen, "%s", interp_error(st->in));
    return ok;
}

/* Event arguments are ids/coordinates the stub cannot know, and handlers depend on what earlier
 * events did: a handler is reported only if it fails with arguments 0, 3 and 10, cold and warm. */
static void run_handler(Stub *st, const char *page, const Handler *hs, size_t nh, size_t h, const BdfPage *pg,
                        int *bad, int *dep)
{
    static const int32_t vals[3] = {0, 3, 10};
    char err[300], first[300] = "";
    for (int warm = 0; warm < 2; warm++)
        for (int k = 0; k < 3; k++) {
            if (try_handler(st, hs, nh, h, pg, vals[k], warm, err, sizeof err)) {
                if (k || warm)
                    ++*dep;
                return;
            }
            if (!first[0])
                snprintf(first, sizeof first, "%s", err);
        }
    if (strstr(first, "negative index")) { /* needs game state the stub cannot produce */
        ++*dep;
        printf("state %s %s: %s\n", page, hs[h].what, first);
        return;
    }
    printf("FAIL %s %s: %s\n", page, hs[h].what, first);
    ++*bad;
}

static int scriptrun_page(Stub *st, const char *name, const PrjFile *prj, int *handlers, int *bad,
                          int *argdep)
{
    char err[256];
    uint8_t *data;
    size_t len;
    if (vfs_read(st->v, name, &data, &len, err, sizeof err) != 0) {
        printf("FAIL %s: %s\n", name, err);
        ++*bad;
        return 0;
    }
    if (len >= 2 && data[0] == 'M' && data[1] == 'Z') {
        free(data);
        return 0;
    }
    BdfPage pg;
    if (bdf_parse(data, len, &pg, NULL, err, sizeof err) != 0) {
        printf("FAIL %s: %s\n", name, err);
        ++*bad;
        free(data);
        return 0;
    }
    PreComponent *pc = calloc(pg.ncomponents + 1, sizeof *pc);
    size_t total = 0;
    for (size_t i = 0; i < pg.ncomponents; i++)
        total += pg.components[i].nevents;
    const uint8_t **evn = calloc(total + 1, sizeof *evn);
    size_t *evl = calloc(total + 1, sizeof *evl);
    CompTable ct;
    PreResult pre;
    memset(&pre, 0, sizeof pre);
    int ok = pc && evn && evl && comptable_build(&pg, &ct) == 0;
    if (ok) {
        size_t k = 0;
        for (size_t i = 0; i < pg.ncomponents; i++) {
            pc[i].name = (const uint8_t *)pg.components[i].name;
            pc[i].name_len = strlen(pg.components[i].name);
            pc[i].events = evn + k;
            pc[i].event_lens = evl + k;
            pc[i].nevents = pg.components[i].nevents;
            for (uint32_t e = 0; e < pg.components[i].nevents; e++, k++) {
                evn[k] = pg.components[i].events[e].name;
                evl[k] = pg.components[i].events[e].name_len;
            }
        }
        if (precompile(pg.script, pg.script_len, pc, pg.ncomponents, &pre) != 0) {
            printf("FAIL %s precompile: %s\n", name, pre.err);
            ++*bad;
            ok = 0;
        }
    }
    if (ok) {
        /* fresh globals per page, as after the project load */
        interp_load_project(st->in, prj->script, prj->script_len);
        stub_unload_group(st);
        st->pre = &pre;
        interp_set_page(st->in, pg.script, pg.script_len, &pre, ct.sc, ct.n);
        interp_set_step_limit(st->in, 5000000);
        if (!interp_open_page(st->in)) {
            printf("FAIL %s OnOpenPage: %s\n", name, interp_error(st->in));
            ++*bad;
        } else {
            ++*handlers;
            interp_set_step_limit(st->in, 0);
            size_t nh = 0, cap = EV_COUNT + pre.nevent_offsets;
            Handler *hs = calloc(cap + 1, sizeof *hs);
            for (int e = 0; hs && e < EV_COUNT; e++) {
                if (e == EV_ONOPENPAGE || e == EV_ONCLOSEPAGE || !pre.handlers[e])
                    continue;
                hs[nh].at = pre.handlers[e];
                snprintf(hs[nh++].what, sizeof hs->what, "%s", pre_event_names[e]);
            }
            size_t base = 0;
            for (size_t i = 0; hs && i < pg.ncomponents; i++) {
                for (size_t e = 0; e < pg.components[i].nevents; e++) {
                    uint32_t at = pre.event_offsets[base + e];
                    if (!at)
                        continue;
                    hs[nh].at = at;
                    snprintf(hs[nh++].what, sizeof hs->what, "%s.%.*s", pg.components[i].name,
                             (int)pg.components[i].events[e].name_len,
                             (const char *)pg.components[i].events[e].name);
                }
                base += pg.components[i].nevents;
            }
            if (pre.handlers[EV_ONCLOSEPAGE]) { /* last, so warm runs do not close the page first */
                hs[nh].at = pre.handlers[EV_ONCLOSEPAGE];
                snprintf(hs[nh++].what, sizeof hs->what, "%s", pre_event_names[EV_ONCLOSEPAGE]);
            }
            for (size_t h = 0; h < nh; h++) {
                ++*handlers;
                run_handler(st, name, hs, nh, h, &pg, bad, argdep);
            }
            free(hs);
        }
        interp_set_step_limit(st->in, 0);
        stub_unload_group(st);
        st->pre = NULL;
        interp_set_page(st->in, NULL, 0, NULL, NULL, 0);
    }
    if (ct.sc)
        comptable_free(&ct);
    precompile_free(&pre);
    free(pc);
    free(evn);
    free(evl);
    bdf_free(&pg);
    free(data);
    return 1;
}

static int cmd_scriptrun(Vfs *v, const char *only)
{
    char err[256];
    uint8_t *pdata;
    size_t plen;
    PrjFile prj;
    if (vfs_read(v, "DATA/START.PRJ", &pdata, &plen, err, sizeof err) != 0 ||
        prj_parse(pdata, plen, &prj, NULL, err, sizeof err) != 0) {
        fprintf(stderr, "wsm-tool: START.PRJ: %s\n", err);
        return 1;
    }
    Stub st;
    memset(&st, 0, sizeof st);
    st.v = v;
    ScriptHost host = {&st, stub_builtin, stub_component, stub_rand, stub_storage, stub_close_page};
    st.in = interp_new(&host);
    int bad = 0, pages = 0, handlers = 0, argdep = 0;
    if (!interp_load_project(st.in, prj.script, prj.script_len)) {
        printf("FAIL START.PRJ: %s\n", interp_error(st.in));
        bad++;
    } else {
        printf("START.PRJ: %zu globals\n", interp_var_count(st.in));
    }
    for (size_t i = 0; i < vfs_count(v); i++) {
        const char *name = vfs_name(v, i);
        if (!is_page(name) || (only && strcmp(name + 5, only) != 0 && strcmp(name, only) != 0))
            continue;
        pages += scriptrun_page(&st, name, &prj, &handlers, &bad, &argdep);
    }
    printf("%d pages, %d handlers run, %d failures, %d pass only with other arguments or after other events; %lu component calls; built-ins:",
           pages, handlers, bad, argdep, st.comp_calls);
    static const char *const bn[18] = {"MessageBox", "Random", "FadeScreen", "LoadPage", "Exit", "SetTimer",
                                       "SetCursor", "CreateDirectSound", "ReleaseDirectSound", "EnableScreen",
                                       "DisableScreen", "ShowBuffer", "IsProject", "Debug", "LoadGroup",
                                       "CloseGroup", "SetDisplayMode", "PrintBuffer"};
    for (int b = 0; b < 18; b++)
        if (st.calls[b])
            printf(" %s=%lu", bn[b], st.calls[b]);
    putchar('\n');
    stub_unload_group(&st);
    interp_free(st.in);
    prj_free(&prj);
    free(pdata);
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: wsm-tool ls|check DISC | dump DISC NAME | dumpall DISC OUTDIR | "
                        "vfscmp IMAGE DIR | scriptrun DISC [PAGE]\n");
        return 2;
    }
    Vfs *v = open_disc(argv[2]);
    if (!v)
        return 1;
    int rc = 2;
    if (strcmp(argv[1], "ls") == 0)
        rc = cmd_ls(v);
    else if (strcmp(argv[1], "check") == 0)
        rc = cmd_check(v);
    else if (strcmp(argv[1], "dump") == 0 && argc == 4)
        rc = cmd_dump(v, argv[3]);
    else if (strcmp(argv[1], "dumpall") == 0 && argc == 4)
        rc = cmd_dumpall(v, argv[3]);
    else if (strcmp(argv[1], "scriptrun") == 0 && (argc == 3 || argc == 4))
        rc = cmd_scriptrun(v, argc == 4 ? argv[3] : NULL);
    else if (strcmp(argv[1], "vfscmp") == 0 && argc == 4) {
        Vfs *w = open_disc(argv[3]);
        rc = w ? cmd_vfscmp(v, w) : 1;
        vfs_close(w);
    } else
        fprintf(stderr, "wsm-tool: unknown command or wrong arguments\n");
    vfs_close(v);
    return rc;
}
