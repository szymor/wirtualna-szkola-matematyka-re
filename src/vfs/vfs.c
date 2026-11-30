/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "vfs/vfs.h"

#include "util/bytes.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define SECTOR 2048u
#define MAX_PATH_LEN 260

typedef struct {
    char name[MAX_PATH_LEN]; /* normalised */
    uint32_t lba;            /* ISO: first sector */
    uint32_t size;
    char *host;              /* directory back end: host path */
} Entry;

struct Vfs {
    FILE *iso; /* NULL for the directory back end */
    uint64_t iso_size;
    char volume_id[33];
    Entry *e;
    size_t n, cap;
};

static void seterr(char *err, size_t errlen, const char *msg, const char *arg)
{
    if (err && errlen)
        snprintf(err, errlen, "%s%s%s", msg, arg ? ": " : "", arg ? arg : "");
}

/* Same rules as tools/iso9660.py: separators -> '/', strip leading/trailing '/', per component cut
 * at ';', drop one trailing '.', upper-case. Returns 0 if the result does not fit. */
static int normalise(const char *in, size_t inlen, char *out, size_t outlen)
{
    size_t o = 0, i = 0;
    while (i < inlen && (in[i] == '/' || in[i] == '\\'))
        i++;
    while (i < inlen) {
        size_t start = i;
        while (i < inlen && in[i] != '/' && in[i] != '\\')
            i++;
        size_t end = i;
        for (size_t k = start; k < end; k++)
            if (in[k] == ';') {
                end = k;
                break;
            }
        if (end > start && in[end - 1] == '.')
            end--;
        while (i < inlen && (in[i] == '/' || in[i] == '\\'))
            i++;
        if (end == start)
            continue;
        if (o && o + 1 < outlen)
            out[o++] = '/';
        for (size_t k = start; k < end; k++) {
            if (o + 1 >= outlen)
                return 0;
            out[o++] = (char)toupper((unsigned char)in[k]);
        }
    }
    if (o >= outlen)
        return 0;
    out[o] = 0;
    return 1;
}

static Entry *add(Vfs *v)
{
    if (v->n == v->cap) {
        size_t cap = v->cap ? v->cap * 2 : 256;
        Entry *e = realloc(v->e, cap * sizeof *e);
        if (!e)
            return NULL;
        v->e = e;
        v->cap = cap;
    }
    Entry *e = &v->e[v->n++];
    memset(e, 0, sizeof *e);
    return e;
}

static int cmp_entry(const void *a, const void *b)
{
    return strcmp(((const Entry *)a)->name, ((const Entry *)b)->name);
}

/* --- ISO 9660 back end ------------------------------------------------------------------------ */

static int iso_read(Vfs *v, uint32_t lba, uint32_t size, uint8_t *buf)
{
    uint64_t off = (uint64_t)lba * SECTOR;
    if (off + size > v->iso_size)
        return -1;
    if (fseek(v->iso, (long)off, SEEK_SET) != 0) /* image < 2 GB (CD) */
        return -1;
    return fread(buf, 1, size, v->iso) == size ? 0 : -1;
}

static int iso_walk(Vfs *v, const uint8_t *rec, const char *prefix, int depth, char *err, size_t errlen)
{
    uint32_t lba = le32(rec + 2), size = le32(rec + 10);
    if (depth > 16 || size > 16u << 20) {
        seterr(err, errlen, "ISO directory too deep or too large", prefix);
        return -1;
    }
    uint8_t *d = malloc(size ? size : 1);
    if (!d || iso_read(v, lba, size, d) != 0) {
        free(d);
        seterr(err, errlen, "cannot read ISO directory", prefix);
        return -1;
    }
    for (uint32_t pos = 0; pos < size;) {
        uint32_t n = d[pos];
        if (n == 0) { /* records never span sectors */
            pos = (pos / SECTOR + 1) * SECTOR;
            continue;
        }
        if (n < 34 || pos + n > size || 33u + d[pos + 32] > n) {
            free(d);
            seterr(err, errlen, "corrupt ISO directory record", prefix);
            return -1;
        }
        const uint8_t *r = d + pos;
        pos += n;
        uint32_t nl = r[32];
        if (nl == 1 && (r[33] == 0 || r[33] == 1))
            continue;
        char raw[MAX_PATH_LEN];
        int len = snprintf(raw, sizeof raw, "%s%.*s", prefix, (int)nl, (const char *)r + 33);
        Entry tmp;
        if (len < 0 || (size_t)len >= sizeof raw || !normalise(raw, (size_t)len, tmp.name, sizeof tmp.name)) {
            free(d);
            seterr(err, errlen, "ISO path too long", prefix);
            return -1;
        }
        if (r[25] & 2) {
            char sub[MAX_PATH_LEN + 1];
            snprintf(sub, sizeof sub, "%s/", tmp.name);
            if (iso_walk(v, r, sub, depth + 1, err, errlen) != 0) {
                free(d);
                return -1;
            }
        } else {
            Entry *e = add(v);
            if (!e) {
                free(d);
                seterr(err, errlen, "out of memory", NULL);
                return -1;
            }
            memcpy(e->name, tmp.name, sizeof e->name);
            e->lba = le32(r + 2);
            e->size = le32(r + 10);
        }
    }
    free(d);
    return 0;
}

static int iso_open(Vfs *v, char *err, size_t errlen)
{
    uint8_t pvd[SECTOR];
    if (iso_read(v, 16, SECTOR, pvd) != 0 || pvd[0] != 1 || memcmp(pvd + 1, "CD001", 5) != 0) {
        seterr(err, errlen, "no ISO 9660 primary volume descriptor at sector 16", NULL);
        return -1;
    }
    if (le16(pvd + 128) != SECTOR) {
        seterr(err, errlen, "unsupported ISO logical block size", NULL);
        return -1;
    }
    memcpy(v->volume_id, pvd + 40, 32);
    v->volume_id[32] = 0;
    for (int i = 31; i >= 0 && (v->volume_id[i] == ' ' || v->volume_id[i] == 0); i--)
        v->volume_id[i] = 0;
    return iso_walk(v, pvd + 156, "", 0, err, errlen);
}

/* --- directory back end ----------------------------------------------------------------------- */

static int dir_walk(Vfs *v, const char *host, const char *prefix, int depth, char *err, size_t errlen)
{
    if (depth > 16)
        return 0;
    DIR *dir = opendir(host);
    if (!dir) {
        seterr(err, errlen, "cannot open directory", host);
        return -1;
    }
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        if (de->d_name[0] == '.')
            continue; /* ".", "..", and host-only files such as .windows-label */
        char hp[4096], raw[MAX_PATH_LEN];
        snprintf(hp, sizeof hp, "%s/%s", host, de->d_name);
        int len = snprintf(raw, sizeof raw, "%s%s", prefix, de->d_name);
        struct stat st;
        if (stat(hp, &st) != 0)
            continue;
        Entry tmp;
        if (len < 0 || (size_t)len >= sizeof raw || !normalise(raw, (size_t)len, tmp.name, sizeof tmp.name))
            continue;
        if (S_ISDIR(st.st_mode)) {
            char sub[MAX_PATH_LEN + 1];
            snprintf(sub, sizeof sub, "%s/", tmp.name);
            if (dir_walk(v, hp, sub, depth + 1, err, errlen) != 0) {
                closedir(dir);
                return -1;
            }
        } else if (S_ISREG(st.st_mode) && st.st_size <= 0x7fffffff) {
            Entry *e = add(v);
            if (!e || !(e->host = malloc(strlen(hp) + 1))) {
                closedir(dir);
                seterr(err, errlen, "out of memory", NULL);
                return -1;
            }
            memcpy(e->name, tmp.name, sizeof e->name);
            strcpy(e->host, hp);
            e->size = (uint32_t)st.st_size;
        }
    }
    closedir(dir);
    return 0;
}

/* --- public API ------------------------------------------------------------------------------- */

Vfs *vfs_open(const char *path, char *err, size_t errlen)
{
    struct stat st;
    if (stat(path, &st) != 0) {
        seterr(err, errlen, "not found", path);
        return NULL;
    }
    Vfs *v = calloc(1, sizeof *v);
    if (!v) {
        seterr(err, errlen, "out of memory", NULL);
        return NULL;
    }
    int rc;
    if (S_ISDIR(st.st_mode)) {
        rc = dir_walk(v, path, "", 0, err, errlen);
    } else {
        v->iso = fopen(path, "rb");
        v->iso_size = (uint64_t)st.st_size;
        rc = v->iso ? iso_open(v, err, errlen) : (seterr(err, errlen, "cannot open", path), -1);
    }
    if (rc != 0) {
        vfs_close(v);
        return NULL;
    }
    qsort(v->e, v->n, sizeof *v->e, cmp_entry);
    for (size_t i = 1; i < v->n; i++)
        if (strcmp(v->e[i - 1].name, v->e[i].name) == 0) {
            seterr(err, errlen, "duplicate path (differs only in case?)", v->e[i].name);
            vfs_close(v);
            return NULL;
        }
    return v;
}

void vfs_close(Vfs *v)
{
    if (!v)
        return;
    for (size_t i = 0; i < v->n; i++)
        free(v->e[i].host);
    free(v->e);
    if (v->iso)
        fclose(v->iso);
    free(v);
}

size_t vfs_count(const Vfs *v) { return v->n; }
const char *vfs_name(const Vfs *v, size_t i) { return i < v->n ? v->e[i].name : NULL; }
uint32_t vfs_size(const Vfs *v, size_t i) { return i < v->n ? v->e[i].size : 0; }
const char *vfs_volume_id(const Vfs *v) { return v->volume_id; }

long vfs_find(const Vfs *v, const char *name)
{
    Entry key;
    if (!normalise(name, strlen(name), key.name, sizeof key.name))
        return -1;
    const Entry *e = bsearch(&key, v->e, v->n, sizeof *v->e, cmp_entry);
    return e ? (long)(e - v->e) : -1;
}

int vfs_read(Vfs *v, const char *name, uint8_t **data, size_t *len, char *err, size_t errlen)
{
    *data = NULL;
    *len = 0;
    long i = vfs_find(v, name);
    if (i < 0) {
        seterr(err, errlen, "file not found", name);
        return -1;
    }
    const Entry *e = &v->e[i];
    uint8_t *buf = malloc(e->size ? e->size : 1);
    if (!buf) {
        seterr(err, errlen, "out of memory", name);
        return -1;
    }
    int rc;
    if (v->iso) {
        rc = iso_read(v, e->lba, e->size, buf);
    } else {
        FILE *f = fopen(e->host, "rb");
        rc = f && fread(buf, 1, e->size, f) == e->size ? 0 : -1;
        if (f)
            fclose(f);
    }
    if (rc != 0) {
        free(buf);
        seterr(err, errlen, "read error", name);
        return -1;
    }
    *data = buf;
    *len = e->size;
    return 0;
}
