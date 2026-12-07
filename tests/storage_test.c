/* CVarStorage file tests (docs/components.md §CVarStorage).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "engine/storage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(c, msg)                                                                                                  \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            printf("FAIL %s\n", msg);                                                                                  \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

static Var mkint(const char *name, int32_t count)
{
    Var v;
    memset(&v, 0, sizeof v);
    v.name = (char *)name;
    v.type = T_INT;
    v.count = count;
    if (count)
        v.nums = calloc((size_t)count, 4);
    return v;
}

static Var mkstr(const char *name, int32_t count)
{
    Var v;
    memset(&v, 0, sizeof v);
    v.name = (char *)name;
    v.type = T_CSTRING;
    v.count = count;
    int32_t k = count ? count : 1;
    v.strs = calloc((size_t)k, sizeof *v.strs);
    for (int32_t i = 0; i < k; i++)
        v.strs[i] = calloc(1, 1);
    return v;
}

static void varfree(Var *v)
{
    int32_t k = v->count ? v->count : 1;
    for (int32_t i = 0; v->strs && i < k; i++)
        free(v->strs[i]);
    free(v->strs);
    free(v->nums);
}

static void setstr(Var *v, int i, const char *s)
{
    free(v->strs[i]);
    v->strs[i] = malloc(strlen(s) + 1);
    strcpy(v->strs[i], s);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : NULL;
    char d[512] = "";
    if (dir)
        snprintf(d, sizeof d, "%s/", dir);
    Store s;
    memset(&s, 0, sizeof s);
    CHECK(store_open(&s, dir ? d : NULL, "test.dat"), "open");
    Var faces = mkint("faceTab", 7), names = mkstr("userLog", 7), score = mkint("score", 0);
    for (int i = 0; i < 7; i++)
        faces.nums[i] = (uint32_t)(i * 3);
    setstr(&names, 0, "Ala");
    setstr(&names, 2, "Janek");
    score.bits = 1234;
    store_section(&s, "login");
    store_save(&s, &faces);
    store_save(&s, &names);
    store_close_section(&s);
    store_section(&s, "Ala");
    store_save(&s, &score);
    store_close(&s);

    /* reopen (from the file when a directory is given, otherwise everything is gone) */
    CHECK(store_open(&s, dir ? d : NULL, "test.dat"), "reopen");
    Var f2 = mkint("faceTab", 7), n2 = mkstr("userLog", 7), s2 = mkint("score", 0);
    s2.bits = 99;
    store_section(&s, "login");
    store_load(&s, &f2);
    store_load(&s, &n2);
    store_load(&s, &s2); /* not in this section: cleared */
    if (dir) {
        CHECK(f2.nums[6] == 18 && f2.nums[1] == 3, "array of ints round trip");
        CHECK(strcmp(n2.strs[0], "Ala") == 0 && strcmp(n2.strs[2], "Janek") == 0 && n2.strs[1][0] == 0,
              "array of strings round trip");
    }
    CHECK(s2.bits == 0, "missing record clears the variable");
    store_section(&s, "Ala");
    store_load(&s, &s2);
    if (dir)
        CHECK(s2.bits == 1234, "scalar in its own section");
    /* prefix match of section names (the original compares strlen(name) bytes) */
    s2.bits = 7;
    store_section(&s, "Al");
    store_load(&s, &s2);
    CHECK(dir ? s2.bits == 0 : 1, "prefix-matched section starts inside the name");
    store_delete_section(&s, "Ala");
    store_section(&s, "Ala");
    store_load(&s, &s2);
    CHECK(s2.bits == 0, "deleted section is empty");
    /* replacing a record: same size in place; another size grows the file by 8 more bytes (the
     * original's length arithmetic, 0x42c5f0; Wine's save_relogin file has them) */
    if (dir) { /* in memory the reopened file is empty: nothing to replace */
        store_section(&s, "login");
        size_t len0 = s.len;
        store_save(&s, &faces);
        CHECK(s.len == len0, "same-size record replaced in place");
        setstr(&names, 1, "Ola");
        store_section(&s, "login");
        store_save(&s, &names);
        CHECK(s.len == len0 + 3 + 8, "a record 3 bytes longer: the file grows by 3 + 8");
        CHECK(memcmp(s.buf + s.len - 8, "\0\0\0\0\0\0\0\0", 8) == 0 &&
                  memcmp(s.buf + s.len - 22, "[SectionClose]", 14) == 0,
              "the 8 bytes are at the end, after the last section");
    }
    store_close(&s);
    Var *all[] = {&faces, &names, &score, &f2, &n2, &s2};
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++)
        varfree(all[i]);
    if (failures)
        printf("%d failures\n", failures);
    else
        printf("all storage tests passed\n");
    return failures != 0;
}
