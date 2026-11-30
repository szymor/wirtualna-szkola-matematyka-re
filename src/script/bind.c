/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "script/bind.h"

#include <stdlib.h>
#include <string.h>

void comptable_free(CompTable *t)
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

int comptable_build(const BdfPage *pg, CompTable *t)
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

void prelist_free(PreList *l)
{
    free(l->pc);
    free(l->evn);
    free(l->evl);
    memset(l, 0, sizeof *l);
}

int prelist_build(PreList *l, const BdfPage *page, const BdfPage *group)
{
    const BdfPage *src[2] = {page, group};
    size_t n = 0, total = 0;
    memset(l, 0, sizeof *l);
    for (int g = 0; g < 2; g++)
        for (size_t i = 0; src[g] && i < src[g]->ncomponents; i++, n++)
            total += src[g]->components[i].nevents;
    l->pc = calloc(n + 1, sizeof *l->pc);
    l->evn = calloc(total + 1, sizeof *l->evn);
    l->evl = calloc(total + 1, sizeof *l->evl);
    if (!l->pc || !l->evn || !l->evl) {
        prelist_free(l);
        return -1;
    }
    size_t k = 0;
    for (int g = 0; g < 2; g++)
        for (size_t i = 0; src[g] && i < src[g]->ncomponents; i++) {
            const BdfComponent *c = &src[g]->components[i];
            PreComponent *q = &l->pc[l->n++];
            q->name = (const uint8_t *)c->name;
            q->name_len = strlen(c->name);
            q->events = l->evn + k;
            q->event_lens = l->evl + k;
            q->nevents = c->nevents;
            for (uint32_t e = 0; e < c->nevents; e++, k++) {
                l->evn[k] = c->events[e].name;
                l->evl[k] = c->events[e].name_len;
            }
        }
    return 0;
}

