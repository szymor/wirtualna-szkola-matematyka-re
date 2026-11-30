/* wsm-tool: headless checks and canonical dumps (links only the core).
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 *   wsm-tool ls DISC                     list files (DISC = .iso image or extracted directory)
 *   wsm-tool check DISC                  parse every DATA/<name>.BDF to its last byte
 *   wsm-tool dump DISC NAME              canonical dump of one page (same text as tools/bdf.py)
 *   wsm-tool dumpall DISC OUTDIR         canonical dumps: OUTDIR/<NAME>.txt for every page, group and
 *                                        START.PRJ, OUTDIR/<NAME>.bvf.txt with video frame/audio CRCs
 *   wsm-tool vfscmp IMAGE DIR            ISO back end vs directory back end: names, sizes, bytes */
#include "formats/bdf.h"
#include "formats/bvf.h"
#include "formats/grp.h"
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

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: wsm-tool ls|check DISC | dump DISC NAME | dumpall DISC OUTDIR | "
                        "vfscmp IMAGE DIR\n");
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
    else if (strcmp(argv[1], "vfscmp") == 0 && argc == 4) {
        Vfs *w = open_disc(argv[3]);
        rc = w ? cmd_vfscmp(v, w) : 1;
        vfs_close(w);
    } else
        fprintf(stderr, "wsm-tool: unknown command or wrong arguments\n");
    vfs_close(v);
    return rc;
}
