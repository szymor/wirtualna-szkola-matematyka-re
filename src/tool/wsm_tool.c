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
 *                                        page OnOpenPage and every other page/component handler
 *   wsm-tool fontcheck DISC [FONTDIR]    renders the glyphs the pages store (GDI output of the real
 *                                        fonts) with the port's glyph renderer and compares them
 *   wsm-tool survey DISC [SECONDS [PAGE]] opens every page in the engine (after START.PRJ) and runs
 *                                        it for SECONDS (default 15) on a virtual clock: script
 *                                        errors, crashes, component classes and methods the port
 *                                        lacks, pages it moves on to by itself */
#include "engine/engine.h"
#include "engine/font.h"
#include "formats/bdf.h"
#include "formats/bvf.h"
#include "formats/grp.h"
#include "script/bind.h"
#include "script/interp.h"
#include "script/precompile.h"
#include "util/dump.h"
#include "vfs/vfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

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

/* ------------------------------------------------------------------ fontcheck --------------- */

typedef struct {
    char key[96];
    unsigned long glyphs, widths, bitmaps, fonts;
} FontStat;

/* One font slot: its stored glyphs re-rendered from the LOGFONT (the space stays: it gives the
 * background index), widths and pixels compared. */
static void check_slot(const BdfFont *src, Raster *ra, FontStat *fs)
{
    BdfFont copy = *src;
    for (int g = 0; g < 256; g++)
        if (g != 0x20)
            copy.glyph[g] = NULL;
    BdfFont *fonts[BDF_FONT_SLOTS] = {&copy};
    FontCtl fc;
    fontctl_init(&fc, fonts, ra);
    int32_t h, r[4] = {0, 0, 640, 480};
    fontctl_select(&fc, 0, NULL, 0, 0, 0, r, &h);
    FontSlot *s = fontctl_get(&fc, 0);
    for (int g = 0; g < 256 && s; g++) {
        if (g == 0x20 || !src->glyph[g])
            continue;
        uint32_t w0 = le16(src->rec + 0x800 + 4 * (size_t)g);
        int32_t w;
        fontctl_char(&fc, (uint32_t)g, 0, 0, &w);
        fs->glyphs++;
        if (!s->owned[g] || (uint32_t)s->width[g] != w0)
            continue;
        fs->widths++;
        size_t stride = (w0 + 3) & ~3u; /* the row padding holds leftovers in the stored glyphs */
        int same = 1;
        for (int y = 0; same && y < s->height; y++)
            same = memcmp(s->glyph[g] + (size_t)y * stride, src->glyph[g] + (size_t)y * stride, w0) == 0;
        fs->bitmaps += (unsigned long)same;
    }
    fontctl_free(&fc);
}

static int cmd_fontcheck(Vfs *v, const char *fontdir)
{
    const char *dirs[] = {fontdir, "/usr/share/fonts/TTF", "/usr/share/fonts/truetype/msttcorefonts",
                          "/usr/share/fonts/liberation", "/usr/share/fonts/truetype/liberation",
                          "/usr/share/fonts/truetype/liberation2"};
    int first = fontdir ? 0 : 1;
    Raster *ra = raster_new(dirs + first, (int)(sizeof dirs / sizeof dirs[0]) - first, NULL, NULL);
    if (!ra) {
        fprintf(stderr, "wsm-tool: no glyph renderer (built without FreeType?)\n");
        return 1;
    }
    FontStat st[96];
    size_t nst = 0;
    for (size_t i = 0; i < vfs_count(v); i++) {
        const char *name = vfs_name(v, i);
        if (!is_page(name))
            continue;
        uint8_t *data;
        size_t len;
        char err[256];
        BdfPage pg;
        if (vfs_read(v, name, &data, &len, err, sizeof err) != 0)
            continue;
        if (bdf_parse(data, len, &pg, NULL, err, sizeof err) != 0) {
            free(data);
            continue;
        }
        for (size_t k = 0; k < pg.nedits + pg.ntexts; k++) {
            BdfFont *const *fonts = k < pg.nedits ? pg.edits[k].fonts : pg.texts[k - pg.nedits].fonts;
            for (int j = 0; j < BDF_FONT_SLOTS; j++) {
                if (!fonts[j])
                    continue;
                RasterFont lf;
                raster_font_from_logfont(&lf, fonts[j]->rec + 0xc48);
                char key[96];
                snprintf(key, sizeof key, "%s %d w%d%s%s", lf.face, (int)lf.height, (int)lf.weight,
                         le32(fonts[j]->rec + 0xc0c) ? " outline" : "", lf.italic ? " italic" : "");
                size_t f = 0;
                while (f < nst && strcmp(st[f].key, key) != 0)
                    f++;
                if (f == nst) {
                    if (nst == sizeof st / sizeof st[0])
                        continue;
                    memset(&st[nst], 0, sizeof st[0]);
                    snprintf(st[nst++].key, sizeof st[0].key, "%s", key);
                }
                st[f].fonts++;
                check_slot(fonts[j], ra, &st[f]);
            }
        }
        bdf_free(&pg);
        free(data);
    }
    unsigned long g = 0, w = 0, b = 0;
    for (size_t f = 0; f < nst; f++) {
        printf("%-40s %4lu slots %6lu glyphs %6lu widths %6lu bitmaps   file %s\n", st[f].key, st[f].fonts,
               st[f].glyphs, st[f].widths, st[f].bitmaps, "");
        g += st[f].glyphs, w += st[f].widths, b += st[f].bitmaps;
    }
    printf("total: %lu glyphs, %lu same width (%.1f%%), %lu same bitmap (%.1f%%)\n", g, w, g ? 100.0 * w / g : 0, b,
           g ? 100.0 * b / g : 0);
    raster_free(ra);
    return 0;
}

/* ------------------------------------------------------------------ survey ------------------ */

typedef struct {
    char line[48][100];
    int n;
    char pages[200];
} SurveyLog;

static void survey_log(void *ud, const char *msg)
{
    SurveyLog *l = ud;
    if (strncmp(msg, "page ", 5) == 0) {
        size_t k = strlen(l->pages);
        snprintf(l->pages + k, sizeof l->pages - k, "%s%s", k ? " " : "", msg + 5);
        return;
    }
    if (strncmp(msg, "font:", 5) == 0)
        return;
    for (int i = 0; i < l->n; i++)
        if (strncmp(l->line[i], msg, sizeof l->line[0] - 1) == 0)
            return;
    if (l->n < 48)
        snprintf(l->line[l->n++], sizeof l->line[0], "%s", msg);
}

/* One page: the report lines ("E text" error, "M text" message, "P pages") into out. */
static void survey_page(Vfs *v, const char *page, unsigned secs, char *out, size_t outlen)
{
    SurveyLog lg;
    memset(&lg, 0, sizeof lg);
    const char *dirs[] = {"/usr/share/fonts/TTF", "/usr/share/fonts/liberation"};
    EngineHost host = {&lg, NULL, NULL, survey_log, NULL, NULL, dirs, 2, NULL};
    char err[256];
    Engine *e = engine_new(v, &host, 1, err, sizeof err);
    size_t k = 0;
    if (!e) {
        snprintf(out, outlen, "E %s\n", err);
        return;
    }
    static uint8_t rgb[ENGINE_W * ENGINE_H * 3];
    if (engine_start_at(e, 0, page) == 0) {
        engine_mouse(e, EM_MOVE, 320, 240, 0);
        for (uint64_t t = 0; t <= (uint64_t)secs * 1000 && !engine_finished(e); t += 10) {
            engine_update(e, t);
            if (t % 5000 == 0)
                engine_render(e, rgb, ENGINE_W * 3);
        }
        engine_render(e, rgb, ENGINE_W * 3);
    }
    if (engine_error(e)[0])
        k += (size_t)snprintf(out + k, outlen - k, "E %s\n", engine_error(e));
    for (int i = 0; i < lg.n && k < outlen; i++)
        k += (size_t)snprintf(out + k, outlen - k, "M %s\n", lg.line[i]);
    if (k < outlen)
        snprintf(out + k, outlen - k, "P %s\n", lg.pages);
    engine_free(e);
}

typedef struct {
    char text[100];
    int pages;
    char first[24];
} Tally;

static void tally(Tally *t, int *n, int max, const char *text, const char *page)
{
    for (int i = 0; i < *n; i++)
        if (strcmp(t[i].text, text) == 0) {
            t[i].pages++;
            return;
        }
    if (*n < max) {
        snprintf(t[*n].text, sizeof t[0].text, "%s", text);
        snprintf(t[*n].first, sizeof t[0].first, "%s", page);
        t[(*n)++].pages = 1;
    }
}

static int tally_cmp(const void *a, const void *b)
{
    const Tally *x = a, *y = b;
    return y->pages != x->pages ? y->pages - x->pages : strcmp(x->text, y->text);
}

static int cmd_survey(Vfs *v, unsigned secs, const char *only)
{
    static Tally t[512];
    int nt = 0, pages = 0, bad = 0, crashes = 0;
    for (size_t i = 0; i < vfs_count(v); i++) {
        const char *name = vfs_name(v, i);
        if (!is_page(name) || (only && strcmp(name + 5, only) != 0 && strcmp(name, only) != 0))
            continue;
        const char *page = name + 5; /* without DATA/ */
        char out[8192] = "";
        {
            uint8_t *d;
            size_t n;
            char err[256];
            int exe = 0;
            if (vfs_read(v, name, &d, &n, err, sizeof err) == 0) {
                exe = n >= 2 && d[0] == 'M' && d[1] == 'Z';
                free(d);
            }
            if (exe)
                continue; /* the CD check's executable under a page name (PAGE7A.BDF) */
        }
#ifndef _WIN32
        int fd[2];
        if (pipe(fd) != 0)
            return 1;
        fflush(stdout);
        pid_t pid = fork();
        if (pid == 0) {
            close(fd[0]);
            alarm(secs + 120);
            survey_page(v, page, secs, out, sizeof out);
            ssize_t w = write(fd[1], out, strlen(out));
            (void)w;
            _exit(0);
        }
        close(fd[1]);
        size_t got = 0;
        ssize_t r;
        while (got + 1 < sizeof out && (r = read(fd[0], out + got, sizeof out - 1 - got)) > 0)
            got += (size_t)r;
        out[got] = 0;
        close(fd[0]);
        int status = 0;
        waitpid(pid, &status, 0);
        if (WIFSIGNALED(status)) {
            size_t k = strlen(out);
            snprintf(out + k, sizeof out - k, "E crashed (signal %d)\n", WTERMSIG(status));
            crashes++;
        }
#else
        survey_page(v, page, secs, out, sizeof out);
#endif
        pages++;
        int has_err = strstr(out, "E ") == out || strstr(out, "\nE ") != NULL;
        bad += has_err;
        char shown[512] = "";
        for (char *line = strtok(out, "\n"); line; line = strtok(NULL, "\n")) {
            if (line[0] == 'P') {
                snprintf(shown, sizeof shown, "%s", line + 2);
                continue;
            }
            tally(t, &nt, 512, line, page);
            if (line[0] == 'E')
                printf("%-14s ERROR %s\n", page, line + 2);
        }
        if (only)
            printf("%-14s pages: %s\n", page, shown);
    }
    qsort(t, (size_t)nt, sizeof t[0], tally_cmp);
    printf("\n%d pages surveyed for %u s each: %d with errors (%d crashes)\n", pages, secs, bad, crashes);
    printf("pages  first page      finding\n");
    for (int i = 0; i < nt; i++)
        printf("%5d  %-14s  %s %s\n", t[i].pages, t[i].first, t[i].text[0] == 'E' ? "ERROR" : "-", t[i].text + 2);
    return bad ? 1 : 0;
}

/* ------------------------------------------------------------------ scriptrun --------------- */

typedef struct {
    Vfs *v;
    Interp *in;
    /* page */
    const BdfPage *page;
    const CompTable *page_comps;
    PreResult *page_pre;
    const PreResult *pre; /* tables in use: page_pre, or grp_pre while a group is loaded */
    /* loaded group (LoadGroup 0x412750); it would survive page changes, the dry run starts each
     * page without one */
    int have_grp, close_pending;
    char grp_name[64];
    GrpFile grp;
    uint8_t *grp_data;
    CompTable grp_comps;
    PreResult grp_pre;
    unsigned seed;
    unsigned long calls[18];
    unsigned long comp_calls, group_handlers, not_run;
} Stub;

static void stub_use_tables(Stub *st)
{
    st->pre = st->have_grp ? &st->grp_pre : st->page_pre;
    if (st->page)
        interp_set_page(st->in, st->page->script, st->page->script_len, st->pre, st->page_comps->sc,
                        st->page_comps->n);
    if (st->have_grp)
        interp_set_groups(st->in, st->grp_comps.sc, st->grp_comps.n);
    else
        interp_set_groups(st->in, NULL, 0);
}

static void stub_unload_group(Stub *st)
{
    int had = st->have_grp;
    st->have_grp = st->close_pending = 0;
    stub_use_tables(st);
    if (had) {
        comptable_free(&st->grp_comps);
        grp_free(&st->grp);
        free(st->grp_data);
        precompile_free(&st->grp_pre);
    }
}

/* CloseGroup is carried out after the handler, on the next timer tick (0x40ccc0 → 0x40a980). */
static void stub_after_handler(Stub *st)
{
    if (st->close_pending)
        stub_unload_group(st);
}

/* LoadGroup: same file name (case-sensitive) → nothing to load; otherwise load the group and
 * re-run the precompiler over the page script with page + group components. */
static int stub_load_group(Stub *st, const char *name, char *err, size_t errlen)
{
    if (st->have_grp && strcmp(st->grp_name, name) == 0)
        return 1;
    char path[300];
    size_t len;
    snprintf(path, sizeof path, "DATA/%s", name);
    for (char *q = path; *q; q++)
        if (*q >= 'a' && *q <= 'z')
            *q -= 32;
    uint8_t *data;
    GrpFile g;
    if (vfs_read(st->v, path, &data, &len, err, errlen) != 0)
        return 0;
    if (grp_parse(data, len, &g, NULL, err, errlen) != 0) {
        free(data);
        return 0;
    }
    PreList l;
    PreResult pre;
    CompTable ct;
    memset(&pre, 0, sizeof pre);
    if (prelist_build(&l, st->page, &g.comps) != 0 || comptable_build(&g.comps, &ct) != 0) {
        snprintf(err, errlen, "out of memory");
        prelist_free(&l);
        grp_free(&g);
        free(data);
        return 0;
    }
    int rc = precompile(st->page->script, st->page->script_len, l.pc, l.n, &pre);
    prelist_free(&l);
    if (rc != 0) {
        snprintf(err, errlen, "%s", pre.err);
        precompile_free(&pre);
        comptable_free(&ct);
        grp_free(&g);
        free(data);
        return 0;
    }
    stub_unload_group(st);
    st->grp = g;
    st->grp_data = data;
    st->grp_comps = ct;
    st->grp_pre = pre;
    snprintf(st->grp_name, sizeof st->grp_name, "%s", name);
    st->have_grp = 1;
    stub_use_tables(st);
    return 1;
}

static int stub_builtin(void *ud, int index, Value *args, int nargs, Value *ret, char *err, size_t errlen)
{
    Stub *st = ud;
    st->calls[index]++;
    if (index == 12) /* IsProject */
        ret->type = T_INT, ret->bits = 1;
    if (index == 14 && nargs == 1 && args[0].str && !stub_load_group(st, args[0].str, err, errlen))
        return 0;
    if (index == 15) /* CloseGroup */
        st->close_pending = 1;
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
    stub_after_handler(st);
    return ok;
}

/* Runs handler h with all arguments = val on a freshly opened page; with `warm`, every other
 * handler runs first (errors ignored) so that page variables hold values set by earlier events.
 * A warm-up handler that leaves the page (LoadPage/Exit) is excluded and the warm-up restarts.
 * Returns 1 pass, 0 fail, 2 not run (OnOpenPage itself leaves the page). */
static int try_handler(Stub *st, const Handler *hs, size_t nh, size_t h, const BdfPage *pg, int32_t val,
                       int warm, unsigned char *leaves, char *err, size_t errlen)
{
    for (size_t attempt = 0; attempt <= nh; attempt++) {
        int opened = interp_open_page(st->in);
        stub_after_handler(st);
        if (!opened) {
            snprintf(err, errlen, "OnOpenPage: %s", interp_error(st->in));
            return 0;
        }
        if (interp_stopped(st->in))
            return 2;
        int restart = 0;
        for (size_t i = 0; warm && i < nh && !restart; i++) {
            if (i == h || leaves[i])
                continue;
            call_handler(st, hs[i].at, pg, val);
            if (interp_stopped(st->in))
                leaves[i] = 1, restart = 1;
        }
        if (restart)
            continue;
        int ok = call_handler(st, hs[h].at, pg, val);
        if (!ok)
            snprintf(err, errlen, "%s", interp_error(st->in));
        return ok;
    }
    snprintf(err, errlen, "warm-up did not settle");
    return 0;
}

/* Event arguments are ids/coordinates the stub cannot know, and handlers depend on what earlier
 * events did: a handler is reported only if it fails with arguments 0, 3 and 10, cold and warm. */
static void run_handler(Stub *st, const char *page, const Handler *hs, size_t nh, size_t h, const BdfPage *pg,
                        int *bad, int *dep)
{
    static const int32_t vals[3] = {0, 3, 10};
    char err[300], first[300] = "";
    unsigned long neg0 = interp_negative_reads(st->in);
    unsigned char *leaves = calloc(nh + 1, 1);
    for (int warm = 0; warm < 2; warm++)
        for (int k = 0; k < 3; k++) {
            int r = try_handler(st, hs, nh, h, pg, vals[k], warm, leaves, err, sizeof err);
            if (r == 2) {
                st->not_run++;
                free(leaves);
                return;
            }
            if (r) {
                if (k || warm)
                    ++*dep;
                free(leaves);
                return;
            }
            if (!first[0])
                snprintf(first, sizeof first, "%s", err);
        }
    free(leaves);
    /* needs game state the stub cannot produce (also: a run that went on with stand-in values
     * after a negative index on a CRect array) */
    if (strstr(first, "negative index") || interp_negative_reads(st->in) > neg0) {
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
    PreList l;
    CompTable ct;
    PreResult pre;
    memset(&pre, 0, sizeof pre);
    memset(&ct, 0, sizeof ct);
    int ok = prelist_build(&l, &pg, NULL) == 0 && comptable_build(&pg, &ct) == 0;
    if (ok && precompile(pg.script, pg.script_len, l.pc, l.n, &pre) != 0) {
        printf("FAIL %s precompile: %s\n", name, pre.err);
        ++*bad;
        ok = 0;
    }
    prelist_free(&l);
    if (ok) {
        /* fresh globals and no group per page, as after the project load */
        interp_load_project(st->in, prj->script, prj->script_len);
        st->page = &pg;
        st->page_comps = &ct;
        st->page_pre = &pre;
        stub_unload_group(st);
        interp_set_step_limit(st->in, 5000000);
        int opened = interp_open_page(st->in);
        stub_after_handler(st);
        if (!opened) {
            printf("FAIL %s OnOpenPage: %s\n", name, interp_error(st->in));
            ++*bad;
        } else {
            ++*handlers;
            interp_set_step_limit(st->in, 0);
            /* handlers bound now: page events, page components, and the group's components if
             * OnOpenPage loaded one (their tables persist while the same group stays loaded) */
            const PreResult *cur = st->pre;
            const BdfPage *src[2] = {&pg, st->have_grp ? &st->grp.comps : NULL};
            size_t nh = 0, cap = EV_COUNT + cur->nevent_offsets;
            Handler *hs = calloc(cap + 1, sizeof *hs);
            for (int e = 0; hs && e < EV_COUNT; e++) {
                if (e == EV_ONOPENPAGE || e == EV_ONCLOSEPAGE || !cur->handlers[e])
                    continue;
                hs[nh].at = cur->handlers[e];
                snprintf(hs[nh++].what, sizeof hs->what, "%s", pre_event_names[e]);
            }
            size_t base = 0;
            for (int g = 0; g < 2; g++)
                for (size_t i = 0; hs && src[g] && i < src[g]->ncomponents; i++) {
                    const BdfComponent *c = &src[g]->components[i];
                    for (size_t e = 0; e < c->nevents; e++) {
                        uint32_t at = base + e < cur->nevent_offsets ? cur->event_offsets[base + e] : 0;
                        if (!at)
                            continue;
                        hs[nh].at = at;
                        snprintf(hs[nh++].what, sizeof hs->what, "%s.%.*s", c->name, (int)c->events[e].name_len,
                                 (const char *)c->events[e].name);
                        if (g)
                            st->group_handlers++;
                    }
                    base += c->nevents;
                }
            if (cur->handlers[EV_ONCLOSEPAGE]) { /* last, so warm runs do not close the page first */
                hs[nh].at = cur->handlers[EV_ONCLOSEPAGE];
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
        st->page = NULL;
        st->page_comps = NULL;
        st->page_pre = NULL;
        st->pre = NULL;
        interp_set_page(st->in, NULL, 0, NULL, NULL, 0);
    }
    comptable_free(&ct);
    precompile_free(&pre);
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
    printf("%d pages, %d handlers run (%lu of group components), %d failures, %d pass only with other arguments "
           "or after other events, %lu not reachable (OnOpenPage leaves the page); %lu component calls; built-ins:",
           pages, handlers, st.group_handlers, bad, argdep, st.not_run, st.comp_calls);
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
                        "vfscmp IMAGE DIR | scriptrun DISC [PAGE] | fontcheck DISC [FONTDIR] | "
                        "survey DISC [SECONDS [PAGE]]\n");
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
    else if (strcmp(argv[1], "survey") == 0 && argc >= 3 && argc <= 5)
        rc = cmd_survey(v, argc >= 4 ? (unsigned)atoi(argv[3]) : 15, argc == 5 ? argv[4] : NULL);
    else if (strcmp(argv[1], "fontcheck") == 0 && (argc == 3 || argc == 4))
        rc = cmd_fontcheck(v, argc == 4 ? argv[3] : NULL);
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
