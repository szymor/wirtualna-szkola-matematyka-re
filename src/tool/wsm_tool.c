/* wsm-tool: headless checks and canonical dumps (links only the core).
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 *   wsm-tool ls DISC                     list files (DISC = .iso image or extracted directory)
 *   wsm-tool check DISC                  parse every DATA/<name>.BDF to its last byte
 *   wsm-tool dump DISC NAME              canonical dump of one page (same text as tools/bdf.py)
 *   wsm-tool dumpall DISC OUTDIR         one dump per page: OUTDIR/<NAME>.txt
 *   wsm-tool vfscmp IMAGE DIR            ISO back end vs directory back end: names, sizes, bytes */
#include "formats/bdf.h"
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

static int is_page(const char *name)
{
    size_t n = strlen(name);
    return strncmp(name, "DATA/", 5) == 0 && n > 4 && strcmp(name + n - 4, ".BDF") == 0;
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

static int cmd_dumpall(Vfs *v, const char *outdir)
{
    int bad = 0;
    char err[256], path[1024];
    for (size_t i = 0; i < vfs_count(v); i++) {
        const char *name = vfs_name(v, i);
        if (!is_page(name))
            continue;
        snprintf(path, sizeof path, "%s/%s.txt", outdir, name + 5);
        FILE *f = fopen(path, "wb");
        if (!f) {
            fprintf(stderr, "wsm-tool: cannot write %s\n", path);
            return 1;
        }
        int rc = parse_one(v, name, f, err, sizeof err);
        fclose(f);
        if (rc == 2)
            remove(path);
        else if (rc == 1) {
            fprintf(stderr, "FAIL %s: %s\n", name, err);
            bad++;
        }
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
