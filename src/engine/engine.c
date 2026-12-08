/* SPDX-License-Identifier: GPL-3.0-or-later
 * Engine: document/view behaviour of WSMatem.exe as traced in docs/script.md §5e, §6 and
 * docs/engine.md. Addresses are in WSMatem.exe unless noted. */
#include "engine/engine.h"

#include "engine/comp.h"
#include "engine/raster.h"
#include "engine/storage.h"

#include "formats/bdf.h"
#include "formats/grp.h"
#include "media/avi.h"
#include "media/indeo.h"
#include "script/bind.h"
#include "script/interp.h"
#include "script/precompile.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W ENGINE_W
#define H ENGINE_H
#define MAX_COMPS 128
#define HOUSEKEEPING_MS 100 /* view timer id 1 [code 0x40c17b] */
#define MOUSE_STOP_MS 500   /* [code 0x40db50] */

enum { CL_OTHER, CL_VIDEO, CL_SPRITE, CL_BITMAP, CL_TVIDEO, CL_HOTSPOT, CL_SOUND, CL_EDIT, CL_TEXT, CL_MULTI, CL_REGION, CL_PANORAMA, CL_SYNCHRO, CL_VR };

/* VideoHolder movie in its MCI window [VideoHolder.dll 0x10003c70, 0x10003b90]. */
typedef struct {
    int active;        /* window exists (from Play until Stop/page change) */
    Comp *comp;        /* its page component */
    uint32_t index;    /* movie index within the component (event argument) */
    uint8_t *file;
    AviFile avi;
    IndeoDecoder *dec;
    uint8_t *rgb;      /* current picture, avi.width x avi.height */
    size_t shown;      /* frames decoded */
    int16_t *audio;    /* the soundtrack, concatenated */
    uint32_t audio_voice;
    uint64_t start;
    int ended;
} Movie;

typedef struct {
    int kind, x, y;
    int key, down; /* key: 1 key, 2 character (WM_CHAR) */
    uint32_t vk;
} Input;

struct Engine {
    Vfs *vfs;
    EngineHost host;
    uint32_t lcg;
    Interp *in;
    uint8_t *prj_data;
    PrjFile prj;
    int have_prj;
    /* page */
    uint8_t *page_data;
    BdfPage page;
    int have_page, loaded;
    char page_name[64];
    CompTable page_ct;
    /* group */
    int have_grp;
    char grp_name[64];
    uint8_t *grp_data;
    GrpFile grp;
    CompTable grp_ct;
    /* precompiler tables in use (page + group components) */
    PreResult pre;
    int have_pre;
    /* components: page and group lists keep their state while the other list changes */
    Comp pcomps[MAX_COMPS], gcomps[MAX_COMPS];
    size_t npc, ngc;
    Comp *hovered, *pressed; /* view +0xb4, +0xa4 */
    /* deferred actions, run on the next WM_TIMER [code 0x40ccc0] */
    char msgbox[256];
    int msgbox_pending, close_group_pending, page_change_pending;
    char next_page[64];
    /* timers */
    uint64_t now, hk_next, script_next;
    uint32_t script_period;
    /* FadeScreen 0/1 [code 0x40e230]: blocking in the original; input waits in a queue */
    int fade_active, fade_kind, faded_out;
    uint64_t fade_start;
    uint32_t fade_ms;
    Input queue[64];
    size_t nqueue;
    /* screen */
    int screen_enabled;
    uint8_t frame[W * H], frozen[W * H];
    int have_frozen;
    /* cursor [code 0x40eba0] */
    int cursor;
    uint32_t cursor_frame;
    int mx, my;
    /* input state [code 0x40ed60, 0x40f000, 0x40db40] */
    uint32_t held_key;
    Comp *key_taker; /* view +0xa8 */
    uint64_t move_deadline;
    int move_stopped;
    Movie mv;
    Mixer mixer;
    Store stores[16]; /* CVarStorage objects, by variable */
    char save_dir[512];
    int have_save_dir;
    int dsound;     /* DirectSound open (ReleaseDirectSound closes it) */
    Raster *raster;
    int trace;
    int16_t audio_buf[2 * 8192];
    int finished;
    int quit_done; /* engine_quit ran (the original: DAT_0043afdc) */
    int route_x;   /* the POINT the button-down pass hands from component to component */
    /* A palette fade blocks the original's handler: the clock (now) moves to the fade's end at
     * once, the screen shows the frame composed at the call, faded by the real time. */
    uint64_t real_now;
    uint8_t fade_frame[W * H];
    char err[320];
    EngineStats st;
    char unimpl[32][48];
    size_t nunimpl;
};

/* ------------------------------------------------------------------ helpers ------------------ */

static void elog(Engine *e, const char *fmt, ...)
{
    if (!e->host.log)
        return;
    char buf[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    e->host.log(e->host.ud, buf);
}

static void fail(Engine *e, const char *fmt, ...)
{
    if (e->finished && e->err[0])
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->err, sizeof e->err, fmt, ap);
    va_end(ap);
    e->finished = 1;
    elog(e, "error: %s", e->err);
}

static int ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        int x = (unsigned char)*a, y = (unsigned char)*b;
        if (x >= 'a' && x <= 'z')
            x -= 32;
        if (y >= 'a' && y <= 'z')
            y -= 32;
        if (x != y)
            return 0;
    }
    return *a == *b;
}

/* "page1.bdf" → "DATA/PAGE1.BDF" (the disc's names are upper case). */
static void data_path(char *out, size_t n, const char *name)
{
    snprintf(out, n, "DATA/%s", name);
    for (char *q = out; *q; q++)
        if (*q >= 'a' && *q <= 'z')
            *q -= 32;
}

static int read_data(Engine *e, const char *name, uint8_t **data, size_t *len)
{
    char path[300], err[256];
    data_path(path, sizeof path, name);
    if (vfs_read(e->vfs, path, data, len, err, sizeof err) != 0) {
        elog(e, "%s: %s", path, err);
        return -1;
    }
    return 0;
}

static int cls_of(const BdfComponent *c)
{
    if (strcmp(c->cls, "VideoHolder") == 0)
        return CL_VIDEO;
    if (strcmp(c->cls, "SpriteHolder") == 0)
        return CL_SPRITE;
    if (strcmp(c->cls, "BitmapHolder") == 0)
        return CL_BITMAP;
    if (strcmp(c->cls, "TransparentVideoHolder") == 0)
        return CL_TVIDEO;
    if (strcmp(c->cls, "HotSpotHolder") == 0)
        return CL_HOTSPOT;
    if (strcmp(c->cls, "AudioHolder") == 0 || strcmp(c->cls, "Sound") == 0)
        return CL_SOUND;
    if (strcmp(c->cls, "EditBox") == 0)
        return CL_EDIT;
    if (strcmp(c->cls, "TextHolder") == 0)
        return CL_TEXT;
    if (strcmp(c->cls, "MultiBmp") == 0)
        return CL_MULTI;
    if (strcmp(c->cls, "RegionHolder") == 0)
        return CL_REGION;
    if (strcmp(c->cls, "Panorama") == 0)
        return CL_PANORAMA;
    if (strcmp(c->cls, "SynchroText") == 0)
        return CL_SYNCHRO;
    if (strcmp(c->cls, "VirtualRealityHolder") == 0)
        return CL_VR;
    return CL_OTHER;
}

static void free_comps(Engine *e, Comp *list, size_t *n)
{
    for (size_t i = 0; i < *n; i++) {
        if (list[i].cls == CL_SOUND)
            sound_stop_voices(e, &list[i]);
        if (list[i].cls == CL_TVIDEO)
            tvideo_stop_voices(e, &list[i]);
        if (list[i].ops && list[i].ops->free)
            list[i].ops->free(&list[i]);
    }
    memset(list, 0, *n * sizeof *list);
    *n = 0;
}

/* Builds the runtime components of a page or a group (without activating them). */
static void build_comps(Engine *e, Comp *list, size_t *n, const BdfPage *src, int group)
{
    free_comps(e, list, n);
    for (size_t i = 0; i < src->ncomponents && *n < MAX_COMPS; i++) {
        Comp *c = &list[(*n)++];
        c->bc = &src->components[i];
        c->src = src;
        c->cls = cls_of(c->bc);
        c->group = group;
        c->index = i;
        int rc = 0;
        if (c->cls == CL_SPRITE)
            rc = sprite_create(c);
        else if (c->cls == CL_BITMAP)
            rc = bitmap_create(c);
        else if (c->cls == CL_HOTSPOT)
            rc = hotspot_create(c);
        else if (c->cls == CL_SOUND)
            rc = sound_create(c);
        else if (c->cls == CL_TVIDEO)
            rc = tvideo_create(c);
        else if (c->cls == CL_EDIT)
            rc = edit_create(e, c);
        else if (c->cls == CL_TEXT)
            rc = text_create(e, c);
        else if (c->cls == CL_MULTI)
            rc = multi_create(c);
        else if (c->cls == CL_REGION)
            rc = region_create(c);
        else if (c->cls == CL_PANORAMA)
            rc = panorama_create(c);
        else if (c->cls == CL_SYNCHRO)
            rc = synchro_create(e, c);
        else if (c->cls == CL_VR)
            rc = vr_create(c);
        else if (c->cls == CL_OTHER)
            elog(e, "no runtime yet for class %s (%s)", c->bc->cls, c->bc->name);
        if (rc != 0)
            elog(e, "%s: cannot create component", c->bc->name);
    }
}

static void activate_comps(Engine *e, Comp *list, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (list[i].ops && list[i].ops->activate)
            list[i].ops->activate(e, &list[i]);
}

/* Event slots: page components, then group components, in list order. */
static void event_bases(Engine *e)
{
    size_t base = 0;
    for (size_t i = 0; i < e->npc; i++) {
        e->pcomps[i].event_base = base;
        base += e->pcomps[i].bc->nevents;
    }
    for (size_t i = 0; i < e->ngc; i++) {
        e->gcomps[i].event_base = base;
        base += e->gcomps[i].bc->nevents;
    }
}

static Comp *find_comp(Engine *e, int group, size_t index)
{
    if (group)
        return index < e->ngc ? &e->gcomps[index] : NULL;
    return index < e->npc ? &e->pcomps[index] : NULL;
}

/* Re-runs the precompiler over the page script with page + group components [code 0x425fd0]. */
static int precompile_all(Engine *e)
{
    PreList l;
    PreResult pre;
    memset(&pre, 0, sizeof pre);
    if (prelist_build(&l, &e->page, e->have_grp ? &e->grp.comps : NULL) != 0) {
        fail(e, "out of memory");
        return -1;
    }
    int rc = precompile(e->page.script, e->page.script_len, l.pc, l.n, &pre);
    prelist_free(&l);
    if (rc != 0) {
        fail(e, "%s", pre.err);
        precompile_free(&pre);
        return -1;
    }
    /* swap; the interpreter holds no table pointers across a call (docs/script.md §6) */
    PreResult old = e->pre;
    int had = e->have_pre;
    e->pre = pre;
    e->have_pre = 1;
    event_bases(e);
    interp_set_page(e->in, e->page.script, e->page.script_len, &e->pre, e->page_ct.sc, e->page_ct.n);
    interp_set_groups(e->in, e->have_grp ? e->grp_ct.sc : NULL, e->have_grp ? e->grp_ct.n : 0);
    if (had)
        precompile_free(&old);
    return 0;
}

/* ------------------------------------------------------------------ movies ------------------- */

static void movie_stop(Engine *e)
{
    Movie *m = &e->mv;
    if (!m->active)
        return;
    if (m->audio_voice)
        mixer_stop(&e->mixer, m->audio_voice);
    free(m->audio);
    indeo_free(m->dec);
    avi_close(&m->avi);
    free(m->file);
    free(m->rgb);
    memset(m, 0, sizeof *m);
}

static void movie_start(Engine *e, const Comp *c, int32_t index)
{
    movie_stop(e);
    const BdfPage *pg = c->group ? &e->grp.comps : &e->page;
    const BdfMovie *bm = NULL;
    for (size_t i = 0; i < pg->nmovies; i++)
        if (pg->movies[i].comp == c->index && (int32_t)pg->movies[i].index == index)
            bm = &pg->movies[i];
    if (!bm) {
        elog(e, "%s.Play(%d): no such movie", c->bc->name, index);
        return;
    }
    char name[80], err[200];
    snprintf(name, sizeof name, "%.*s", (int)bm->file_len, (const char *)bm->file);
    Movie *m = &e->mv;
    size_t len;
    if (read_data(e, name, &m->file, &len) != 0)
        return;
    if (avi_open(&m->avi, m->file, len, err, sizeof err) != 0) {
        elog(e, "%s: %s", name, err);
        free(m->file);
        m->file = NULL;
        return;
    }
    m->rgb = calloc((size_t)m->avi.width * m->avi.height, 3);
    m->dec = indeo_new(m->avi.width, m->avi.height, err, sizeof err);
    if (!m->dec)
        elog(e, "%s: %s", name, err);
    if (m->avi.audio_rate && m->avi.audio_bits == 16 && m->avi.naudio) {
        size_t total = 0;
        for (size_t i = 0; i < m->avi.naudio; i++)
            total += m->avi.audio[i].len;
        m->audio = malloc(total + 2);
        if (m->audio) {
            size_t at = 0;
            for (size_t i = 0; i < m->avi.naudio; i++) {
                memcpy((uint8_t *)m->audio + at, m->avi.audio[i].data, m->avi.audio[i].len);
                at += m->avi.audio[i].len;
            }
            uint32_t ch = m->avi.audio_channels ? m->avi.audio_channels : 1;
            m->audio_voice = mixer_play(&e->mixer, m->audio, (uint32_t)(total / (2 * ch)), (int)ch,
                                        (int)m->avi.audio_rate, 0);
        }
    }
    m->active = 1;
    m->comp = (Comp *)c;
    m->index = (uint32_t)index;
    m->start = e->now;
}

static void fire_event(Engine *e, const Comp *c, const char *name, const int32_t *args, int nargs);

static void movie_update(Engine *e)
{
    Movie *m = &e->mv;
    if (!m->active || m->ended)
        return;
    uint64_t t = e->now - m->start;
    uint64_t us = m->avi.usec_per_frame ? m->avi.usec_per_frame : 100000;
    size_t want = (size_t)(t * 1000 / us) + 1;
    if (want > m->avi.nframes)
        want = m->avi.nframes;
    while (m->shown < want) {
        const AviChunk *f = &m->avi.frames[m->shown++];
        if (m->dec && m->rgb)
            indeo_decode(m->dec, f->data, f->len, m->rgb);
    }
    if (t * 1000 >= (uint64_t)m->avi.nframes * us) {
        /* MCIWNDM_NOTIFYMODE → stopped: the TheEnd event; the window keeps the last picture */
        m->ended = 1;
        int32_t arg = (int32_t)m->index;
        fire_event(e, m->comp, "TheEnd", &arg, 1);
    }
}

static int movie_covers(const Engine *e, int x, int y)
{
    const Movie *m = &e->mv;
    return m->active && x >= 0 && y >= 0 && (uint32_t)x < m->avi.width && (uint32_t)y < m->avi.height;
}

/* ------------------------------------------------------------------ script calls ------------- */

static int check(Engine *e, int ok)
{
    if (!ok)
        fail(e, "Script code error: %s", interp_error(e->in));
    return ok;
}

static void call_handler(Engine *e, uint32_t at, const int32_t *args, int nargs)
{
    if (!at || !e->loaded || e->finished)
        return;
    e->st.handlers++;
    check(e, interp_call(e->in, at, args, nargs));
}

static void page_event(Engine *e, int ev, const int32_t *args, int nargs)
{
    if (e->have_pre)
        call_handler(e, e->pre.handlers[ev], args, nargs);
}

/* Component event [code 0x42a850]: bound handler of the event with this name, int arguments. */
static void fire_event(Engine *e, const Comp *c, const char *name, const int32_t *args, int nargs)
{
    if (!e->have_pre)
        return;
    size_t n = strlen(name);
    for (uint32_t i = 0; i < c->bc->nevents; i++) {
        const BdfEvent *ev = &c->bc->events[i];
        if (ev->name_len == n && memcmp(ev->name, name, n) == 0) {
            size_t slot = c->event_base + i;
            if (slot < e->pre.nevent_offsets)
                call_handler(e, e->pre.event_offsets[slot], args, nargs);
            return;
        }
    }
}

/* ------------------------------------------------------------------ pages and groups --------- */

static void free_group(Engine *e)
{
    if (!e->have_grp)
        return;
    e->have_grp = 0;
    interp_set_groups(e->in, NULL, 0);
    if (e->hovered && e->hovered->group)
        e->hovered = NULL;
    if (e->pressed && e->pressed->group)
        e->pressed = NULL;
    free_comps(e, e->gcomps, &e->ngc);
    event_bases(e);
    comptable_free(&e->grp_ct);
    grp_free(&e->grp);
    free(e->grp_data);
    e->grp_data = NULL;
    if (e->cursor >= 0)
        e->cursor = -1; /* the cursors belong to the group [code 0x40a980] */
}

/* LoadGroup [code 0x412750]: same file name (case-sensitive) → nothing to load. */
static int load_group(Engine *e, const char *name, char *err, size_t errlen)
{
    if (e->have_grp && strcmp(e->grp_name, name) == 0) {
        activate_comps(e, e->gcomps, e->ngc); /* vtable +0x3c(1) in both cases */
        return 1;
    }
    uint8_t *data;
    size_t len;
    GrpFile g;
    CompTable ct;
    if (read_data(e, name, &data, &len) != 0) {
        snprintf(err, errlen, "Can't open group file %s", name);
        return 0;
    }
    if (grp_parse(data, len, &g, NULL, err, errlen) != 0) {
        free(data);
        return 0;
    }
    if (comptable_build(&g.comps, &ct) != 0) {
        grp_free(&g);
        free(data);
        snprintf(err, errlen, "out of memory");
        return 0;
    }
    free_group(e);
    e->grp = g;
    e->grp_data = data;
    e->grp_ct = ct;
    e->have_grp = 1;
    snprintf(e->grp_name, sizeof e->grp_name, "%s", name);
    build_comps(e, e->gcomps, &e->ngc, &e->grp.comps, 1);
    if (precompile_all(e) != 0)
        return 0;
    activate_comps(e, e->gcomps, e->ngc);
    return 1;
}

/* Page change [code 0x407c10] (also the first page). */
static void open_page(Engine *e, const char *name)
{
    e->script_period = 0; /* KillTimer */
    if (e->have_page && ieq(name, e->page_name))
        return;
    uint8_t *data;
    size_t len;
    char err[256];
    BdfPage pg;
    CompTable ct;
    if (read_data(e, name, &data, &len) != 0) {
        fail(e, "Can't open page data file: %s", name);
        return;
    }
    if (bdf_parse(data, len, &pg, NULL, err, sizeof err) != 0) {
        free(data);
        fail(e, "Can't open page data file: %s (%s)", name, err);
        return;
    }
    if (comptable_build(&pg, &ct) != 0) {
        bdf_free(&pg);
        free(data);
        fail(e, "out of memory");
        return;
    }
    movie_stop(e);
    uint8_t *old_data = e->page_data;
    BdfPage old_page = e->page;
    CompTable old_ct = e->page_ct;
    int had_page = e->have_page;
    e->page_data = data;
    e->page = pg;
    e->page_ct = ct;
    e->have_page = 1;
    snprintf(e->page_name, sizeof e->page_name, "%s", name);
    e->hovered = e->pressed = NULL;
    free_comps(e, e->pcomps, &e->npc);
    build_comps(e, e->pcomps, &e->npc, &e->page, 0);
    if (precompile_all(e) != 0)
        return;
    activate_comps(e, e->pcomps, e->npc);
    if (had_page) {
        comptable_free(&old_ct);
        bdf_free(&old_page);
        free(old_data);
    }
    e->st.page_changes++;
    /* the new page brings its palette: a fade-out's black ends here (a page that does not fade
     * in shows at once: PAGE5A after a town or page16, as under Wine, town_return); one that
     * fades in from its OnOpenPage starts that fade from black as before */
    e->faded_out = 0;
    elog(e, "page %s", name);
    e->loaded = 1;
    e->st.handlers++;
    check(e, interp_open_page(e->in));
}

/* ------------------------------------------------------------------ script host -------------- */

static void compose_into(Engine *e, uint8_t *frame, int fh);

/* PrintBuffer(width, height) [code 0x4121e0]: view +0xc0 = width, +0xc4 = height (-1 when not
 * given), then CView::OnFilePrint (the print dialog) and the view's print routine [0x40f5b0]: an
 * 8-bit DIB of that size (a value <= 0: the page's own), the page's colours, the background and
 * every component drawn into it at their page positions (no pointer), sent to the printer. On the
 * diploma page, 595 x 842: the A4 diploma bitmap whole, though the screen shows 480 rows. Port:
 * the same picture to the host (saved as a PNG). */
static void print_buffer(Engine *e, int32_t width, int32_t height)
{
    if (!e->host.print || !e->have_page)
        return;
    int w = width > 0 ? width : e->page.width, h = height > 0 ? height : e->page.height;
    if (w > W)
        w = W; /* the port's components draw with the frame's stride (640) */
    if (w <= 0 || h <= 0 || h > 4096)
        return;
    uint8_t *rgb = malloc((size_t)w * (size_t)h * 3), *buf = malloc((size_t)W * (size_t)h);
    if (!rgb || !buf) {
        free(rgb);
        free(buf);
        return;
    }
    engine_frame_h = h; /* components clip to the print picture's height */
    compose_into(e, buf, h);
    engine_frame_h = ENGINE_H;
    const uint8_t *pal = e->page.palette;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t i = buf[y * W + x], *o = rgb + ((size_t)y * (size_t)w + (size_t)x) * 3;
            o[0] = pal ? pal[i * 4 + 0] : 0;
            o[1] = pal ? pal[i * 4 + 1] : 0;
            o[2] = pal ? pal[i * 4 + 2] : 0;
        }
    elog(e, "PrintBuffer: %d x %d", w, h);
    e->host.print(e->host.ud, rgb, w, h);
    free(rgb);
    free(buf);
}

static void note_unimplemented(Engine *e, const char *comp, const char *method)
{
    char key[48];
    snprintf(key, sizeof key, "%.20s.%.24s", comp, method);
    e->st.unimplemented_calls++;
    for (size_t i = 0; i < e->nunimpl; i++)
        if (strcmp(e->unimpl[i], key) == 0)
            return;
    if (e->nunimpl < 32)
        snprintf(e->unimpl[e->nunimpl++], sizeof e->unimpl[0], "%s", key);
    elog(e, "not implemented yet: %s", key);
}

static void compose(Engine *e);

/* FadeScreen(0|1, ms) [code 0x40e230]: the page is composed at the call and the palette animated
 * over it in a blocking loop; the statements after it in the handler run after the loop. The port
 * keeps that frame, moves the clock to the fade's end (so what the handler starts afterwards, a
 * timer, a video, a sound, starts there) and shows the kept frame faded by the real time. */
static void fade_begin(Engine *e, int kind, int32_t ms)
{
    if (kind == 0 && e->faded_out)
        return; /* already faded out [code 0x40e230] */
    compose(e);
    memcpy(e->fade_frame, e->frame, sizeof e->fade_frame);
    e->fade_active = 1;
    e->fade_kind = kind;
    e->fade_start = e->now;
    e->fade_ms = ms > 0 ? (uint32_t)ms : 0;
    e->real_now = e->now;
    e->now += e->fade_ms;
}

static int host_rand(void *ud);

static int host_builtin(void *ud, int index, Value *args, int nargs, Value *ret, char *err, size_t errlen)
{
    Engine *e = ud;
    int32_t a0 = nargs > 0 ? value_int(&args[0]) : 0, a1 = nargs > 1 ? value_int(&args[1]) : 0;
    switch (index) {
    case 0: /* MessageBox: the first text is kept until the next timer tick */
        if (!e->msgbox_pending && nargs && args[0].str) {
            snprintf(e->msgbox, sizeof e->msgbox, "%s", args[0].str);
            e->msgbox_pending = 1;
        }
        return 1;
    case 2: /* FadeScreen(kind, ms[, x]) [code 0x40eaf0] */
        if (a0 == 0 || a0 == 1) {
            fade_begin(e, a0, a1);
        } else if (a0 >= 2 && a0 <= 5) {
            /* random-block dissolve [code 0x40e890]: drawn at once here; the rand() calls are
             * kept so that Random() continues the same sequence */
            int bw = W, bh = H, blk = a1 ? a1 : (W < H ? W : H);
            int n = (bw / blk) * (bh / blk);
            for (int i = 0; i < 2 * n; i++)
                host_rand(e);
        }
        return 1;
    case 3: /* LoadPage(name) */
        if (nargs && args[0].str)
            snprintf(e->next_page, sizeof e->next_page, "%s", args[0].str);
        movie_stop(e); /* components are notified (vtable +0x40) */
        e->page_change_pending = 1;
        return 2;
    case 4: /* Exit */
        e->finished = 1;
        return 2;
    case 5: /* SetTimer(ms) [code 0x40eb30] */
        e->script_period = a0 > 0 ? (uint32_t)a0 : 0;
        e->script_next = e->now + e->script_period;
        return 1;
    case 6: /* SetCursor(i) [code 0x40eba0] */
        e->cursor = a0;
        if (e->trace)
            fprintf(stderr, "%8.3f SetCursor(%d)\n", e->now / 1000.0, (int)a0);
        e->cursor_frame = 0;
        return 1;
    case 7: /* CreateDirectSound */
        e->dsound = 1;
        return 1;
    case 8: /* ReleaseDirectSound: stops all DirectSound sounds [guess: buffers are lost] */
        e->dsound = 0;
        return 1;
    case 9: /* EnableScreen */
        e->screen_enabled = 1;
        return 1;
    case 10: /* DisableScreen: the screen keeps its picture */
        if (e->screen_enabled) {
            memcpy(e->frozen, e->frame, sizeof e->frozen);
            e->have_frozen = 1;
        }
        e->screen_enabled = 0;
        return 1;
    case 12: /* IsProject */
        ret->type = T_INT;
        ret->bits = 1;
        return 1;
    case 14: /* LoadGroup */
        if (nargs && args[0].str && !load_group(e, args[0].str, err, errlen))
            return 0;
        return 1;
    case 15: /* CloseGroup: on the next timer tick */
        e->close_group_pending = 1;
        return 1;
    case 17: /* PrintBuffer(width[, height]) */
        print_buffer(e, nargs > 0 ? value_int(&args[0]) : 0, nargs > 1 ? value_int(&args[1]) : 0);
        return 1;
    default: /* Random (computed by the interpreter), CreateDirectSound, ReleaseDirectSound,
              * ShowBuffer, Debug, SetDisplayMode */
        return 1;
    }
}

static int host_component(void *ud, int group, int comp, const char *method, Value *args, int nargs, char *err,
                          size_t errlen)
{
    (void)err, (void)errlen;
    Engine *e = ud;
    Comp *c = find_comp(e, group, (size_t)comp);
    if (!c)
        return 1;
    if (c->cls == CL_VIDEO && strcmp(method, "Play") == 0 && nargs >= 1) {
        movie_start(e, c, value_int(&args[0]));
        return 1;
    }
    if (c->cls == CL_VIDEO && strcmp(method, "Stop") == 0) {
        /* [VideoHolder.dll 0x10003b00]: hides the window and sends MCI_STOP; the MCI window's
         * mode change to stopped (MCIWNDM_NOTIFYMODE 0x20d, handler 0x10001120 → 0x10003b90)
         * fires TheEnd as a movie's own end does. PAGE8, PAGE9 and PAGE11 skip their movie on a
         * click with Stop() alone and go on from TheEnd. A movie already at its end does not
         * change mode, so it fires nothing. [guess: the notification comes during Stop (MCIWnd
         * checks the mode after its commands); Wine does not deliver clicks to the MCI window, W2] */
        Movie *m = &e->mv;
        int notify = m->active && !m->ended && m->comp == c;
        int32_t idx = (int32_t)m->index;
        movie_stop(e);
        if (notify)
            fire_event(e, c, "TheEnd", &idx, 1);
        return 1;
    }
    if (c->ops && c->ops->call && c->ops->call(e, c, method, args, nargs))
        return 1;
    note_unimplemented(e, c->bc->name, method);
    return 1;
}

static int host_rand(void *ud)
{
    Engine *e = ud;
    if (e->host.rand)
        return e->host.rand(e->host.ud);
    e->lcg = e->lcg * 214013u + 2531011u; /* MSVCRT */
    int r = (int)((e->lcg >> 16) & 0x7fff);
    if (e->trace)
        fprintf(stderr, "%8.3f rand() = %04x\n", e->now / 1000.0, r);
    return r;
}

static int host_storage(void *ud, int method, Var *obj, const char *name, Var *var, int32_t *ret)
{
    Engine *e = ud;
    Store *s = NULL, *free_slot = NULL;
    for (size_t i = 0; i < sizeof e->stores / sizeof e->stores[0]; i++) {
        if (e->stores[i].owner == obj)
            s = &e->stores[i];
        else if (!e->stores[i].owner && !free_slot)
            free_slot = &e->stores[i];
    }
    *ret = 0;
    if (method == -1) { /* the variable goes away: nothing is written (no destructor closes) */
        if (s) {
            store_discard(s);
            memset(s, 0, sizeof *s);
        }
        return 1;
    }
    if (!s) {
        if (!free_slot)
            return 1;
        s = free_slot;
        memset(s, 0, sizeof *s);
        s->owner = obj;
    }
    switch (method) {
    case 0: *ret = store_open(s, e->have_save_dir ? e->save_dir : NULL, name ? name : ""); break;
    case 1: store_close(s); break;
    case 2: store_empty(s); break;
    case 3: store_section(s, name ? name : ""); break;
    case 4: store_close_section(s); break;
    case 5: store_delete_section(s, name ? name : ""); break;
    case 6: if (var) store_save(s, var); break;
    case 7: if (var) store_load(s, var); break;
    default: break;
    }
    return 1;
}

static int host_close_page(void *ud)
{
    Engine *e = ud;
    if (!e->have_pre || !e->pre.handlers[EV_ONCLOSEPAGE])
        return 1;
    e->st.handlers++;
    return check(e, interp_call(e->in, e->pre.handlers[EV_ONCLOSEPAGE], NULL, 0));
}

/* ------------------------------------------------------------------ timers ------------------- */

/* WM_TIMER [code 0x40ccc0]: deferred actions first (a group close or a page change ends the
 * tick), then OnTimer for the script timer, then the animated cursor. */
static void timer_tick(Engine *e, int script)
{
    e->st.ticks++;
    if (e->msgbox_pending) {
        elog(e, "MessageBox: %s", e->msgbox);
        e->msgbox_pending = 0;
    }
    if (e->close_group_pending) {
        e->close_group_pending = 0;
        free_group(e);
        return;
    }
    if (e->page_change_pending) {
        e->page_change_pending = 0;
        open_page(e, e->next_page);
        return;
    }
    if (script && e->loaded && e->have_pre && e->pre.handlers[EV_ONTIMER]) {
        e->st.handlers++;
        /* re-entry guard +0x14e0; a failing OnTimer also kills the timer */
        if (!check(e, interp_call(e->in, e->pre.handlers[EV_ONTIMER], NULL, 0)))
            e->script_period = 0;
    }
    if (e->loaded && e->cursor >= 0 && e->have_grp && (size_t)e->cursor < e->grp.ncursors) {
        uint32_t n = e->grp.cursors[e->cursor].frames;
        e->cursor_frame = n ? (e->cursor_frame + 1) % n : 0;
    }
}

static void replay_input(Engine *e);
static void tick_comps(Engine *e);
static Comp *route(Engine *e, int x, int y, int click);

static void render_audio(Engine *e, uint64_t now)
{
    /* mixed sound up to 60 ms ahead of the clock (the device plays it after its own latency) */
    for (;;) {
        size_t n = mixer_render(&e->mixer, now + 60, e->audio_buf, 8192);
        if (!n)
            break;
        if (e->host.audio)
            e->host.audio(e->host.ud, e->audio_buf, n, MIXER_RATE, 2);
    }
}

void engine_update(Engine *e, uint64_t now)
{
    if (e->finished)
        return;
    if (e->fade_active) {
        if (now > e->real_now)
            e->real_now = now;
        render_audio(e, e->real_now); /* sounds started before the fade play on */
        if (e->real_now - e->fade_start < e->fade_ms)
            return; /* the original is inside its fade loop: no messages */
    }
    if (now < e->now)
        now = e->now;
    e->now = now;
    movie_update(e);
    render_audio(e, now);
    if (e->fade_active) {
        e->fade_active = 0;
        e->faded_out = e->fade_kind == 0;
        /* timers that fell due meanwhile deliver one WM_TIMER each (Windows coalesces them) */
        if (e->hk_next < now)
            e->hk_next = now;
        if (e->script_period && e->script_next < now)
            e->script_next = now;
        replay_input(e);
    }
    for (int guard = 0; guard < 1000 && !e->finished; guard++) {
        int script_due = e->script_period && e->script_next <= now;
        int hk_due = e->hk_next <= now;
        if (!script_due && !hk_due)
            break;
        if (script_due && (!hk_due || e->script_next <= e->hk_next)) {
            e->script_next += e->script_period;
            timer_tick(e, 1);
        } else {
            e->hk_next += HOUSEKEEPING_MS;
            timer_tick(e, 0);
        }
        if (e->fade_active)
            return;
    }
    if (!e->fade_active && !e->finished)
        tick_comps(e);
    /* mouse stop timeout, checked by the message loop [code 0x4054e0] */
    if (!e->move_stopped && now > e->move_deadline && !e->fade_active) {
        e->move_stopped = 1;
        page_event(e, EV_ONMOUSEMOVESTOP, NULL, 0);
    }
}

/* ------------------------------------------------------------------ input -------------------- */

static void do_mouse(Engine *e, int kind, int x, int y)
{
    e->mx = x;
    e->my = y;
    if (movie_covers(e, x, y)) {
        /* the MCI window takes the mouse; a left or right press is MouseClickOn
         * [VideoHolder.dll 0x10003470] */
        if (kind == EM_LDOWN || kind == EM_RDOWN || kind == EM_LDBLCLK) {
            int32_t arg = (int32_t)e->mv.index;
            fire_event(e, e->mv.comp, "MouseClickOn", &arg, 1);
        }
        return;
    }
    int inside = x >= 0 && y >= 0 && x < W && y < H; /* doc+0x108 [guess: the page rectangle] */
    int32_t xy[2] = {x, y};
    switch (kind) {
    case EM_MOVE: {
        e->move_deadline = e->now + MOUSE_STOP_MS;
        if (e->move_stopped) {
            e->move_stopped = 0;
            page_event(e, EV_ONMOUSEMOVESTART, NULL, 0);
        }
        if (!e->loaded)
            break;
        Comp *h = route(e, x, y, 0);
        if (h != e->hovered) {
            Comp *old = e->hovered;
            e->hovered = h;
            if (old && old->ops && old->ops->mouse_leave)
                old->ops->mouse_leave(e, old);
        }
        break;
    }
    case EM_LDOWN:
        if (inside)
            page_event(e, EV_ONLBUTTONDOWN, xy, 2);
        if (e->loaded && !e->finished)
            e->pressed = route(e, x, y, 1);
        break;
    case EM_LDBLCLK: /* components only: a down and an up, then the double click [code 0x40d610] */
        if (e->loaded) {
            Comp *c = route(e, x, y, 1);
            if (c && c->ops && c->ops->button_up && !e->finished)
                c->ops->button_up(e, c, x, y);
            if (!e->finished)
                route(e, x, y, 2);
        }
        break;
    case EM_LUP:
        if (inside)
            page_event(e, EV_ONLBUTTONUP, xy, 2);
        if (e->pressed && e->pressed->ops && e->pressed->ops->button_up && !e->finished)
            e->pressed->ops->button_up(e, e->pressed, x, y);
        e->pressed = NULL;
        break;
    case EM_RUP:
        if (inside)
            page_event(e, EV_ONRBUTTONUP, xy, 2);
        break;
    default: /* WM_RBUTTONDOWN has no handler; a double click goes to the components only */
        break;
    }
}

static int level_range(Engine *e, int *lo, int *hi);

/* The component key pass [code 0x40ed60]: from the highest depth level down, page components
 * before the group's; the first that takes the key is remembered for the key up. */
static void comp_keys(Engine *e, uint32_t key)
{
    int lo, hi;
    if (!e->loaded || !level_range(e, &lo, &hi))
        return;
    for (int level = hi; level >= lo; level--) {
        Comp *lists[2] = {e->pcomps, e->gcomps};
        size_t ns[2] = {e->npc, e->ngc};
        for (int g = 0; g < 2; g++)
            for (size_t i = 0; i < ns[g]; i++) {
                Comp *c = &lists[g][i];
                if (c->ops && c->ops->key_down && c->ops->key_down(e, c, key, level)) {
                    e->key_taker = c;
                    return;
                }
                if (e->finished)
                    return;
            }
    }
}

/* Keys [code 0x40ed60 / 0x40f000]: OnKeyDown and the component pass on auto-repeat and at
 * release; the component that took the key gets the key up. */
static void do_key(Engine *e, int down, uint32_t vk)
{
    int32_t arg = (int32_t)vk;
    if (down) {
        e->key_taker = NULL;
        if (e->held_key == vk) {
            page_event(e, EV_ONKEYDOWN, &arg, 1);
            if (!e->finished)
                comp_keys(e, vk);
        }
        e->held_key = vk;
    } else {
        if (e->held_key) {
            page_event(e, EV_ONKEYDOWN, &arg, 1);
            if (!e->finished)
                comp_keys(e, vk);
            e->held_key = 0;
        }
        page_event(e, EV_ONKEYUP, &arg, 1);
        Comp *t = e->key_taker;
        if (t && !e->finished && t->ops && t->ops->key_up)
            t->ops->key_up(e, t, vk);
    }
}

/* WM_CHAR [code 0x40eec0]: OnKeyDown with the character, the component pass, and the remembered
 * key is forgotten (so a typed letter's key release fires no second OnKeyDown). */
static void do_char(Engine *e, uint8_t ch)
{
    int32_t arg = ch;
    page_event(e, EV_ONKEYDOWN, &arg, 1);
    if (!e->finished)
        comp_keys(e, ch);
    e->held_key = 0;
}

static void replay_input(Engine *e)
{
    size_t n = e->nqueue;
    Input q[64];
    memcpy(q, e->queue, n * sizeof q[0]);
    e->nqueue = 0;
    for (size_t i = 0; i < n && !e->fade_active && !e->finished; i++) {
        if (q[i].key == 2)
            do_char(e, (uint8_t)q[i].vk);
        else if (q[i].key)
            do_key(e, q[i].down, q[i].vk);
        else
            do_mouse(e, q[i].kind, q[i].x, q[i].y);
    }
}

static void enqueue(Engine *e, Input in)
{
    if (e->nqueue < sizeof e->queue / sizeof e->queue[0])
        e->queue[e->nqueue++] = in;
}

/* Where the page lies in the window: MFC's scroll view centres a document smaller than the client
 * area (Wine: the 638x478 pages 14_3_4_* are drawn at (1,1) with black borders; doc+0x108..0x114
 * is the header rectangle as stored [code 0x406c2b]). */
static void doc_offset(const Engine *e, int *ox, int *oy)
{
    *ox = *oy = 0;
    if (!e->have_page)
        return;
    if (e->page.width > 0 && e->page.width < W)
        *ox = (W - e->page.width) / 2;
    if (e->page.height > 0 && e->page.height < H)
        *oy = (H - e->page.height) / 2;
}

void engine_mouse(Engine *e, int kind, int x, int y, uint64_t now)
{
    engine_update(e, now);
    int ox, oy;
    doc_offset(e, &ox, &oy);
    x -= ox, y -= oy; /* window to page coordinates */
    if (e->finished)
        return;
    if (e->fade_active) {
        e->mx = x, e->my = y;
        enqueue(e, (Input){kind, x, y, 0, 0, 0});
        return;
    }
    do_mouse(e, kind, x, y);
}

void engine_pointer_at(Engine *e, int x, int y)
{
    int ox, oy;
    doc_offset(e, &ox, &oy);
    e->mx = x - ox, e->my = y - oy;
}

void engine_key(Engine *e, int down, uint32_t vk, uint64_t now)
{
    engine_update(e, now);
    if (e->finished)
        return;
    if (e->fade_active) {
        enqueue(e, (Input){0, 0, 0, 1, down, vk});
        return;
    }
    do_key(e, down, vk);
}

void engine_char(Engine *e, uint8_t ch, uint64_t now)
{
    engine_update(e, now);
    if (e->finished)
        return;
    if (e->fade_active) {
        enqueue(e, (Input){0, 0, 0, 2, 1, ch});
        return;
    }
    do_char(e, ch);
}

/* ------------------------------------------------------------------ rendering ---------------- */

int engine_frame_h = ENGINE_H;

void blit8(uint8_t *dst, int dx, int dy, const uint8_t *src, int sx, int w, int h, int stride, int key)
{
    for (int y = 0; y < h; y++) {
        int ty = dy + y;
        if (ty < 0 || ty >= FRAME_H)
            continue;
        const uint8_t *row = src + (size_t)(h - 1 - y) * (size_t)stride + sx;
        for (int x = 0; x < w; x++) {
            int tx = dx + x;
            if (tx >= 0 && tx < W && (key >= 0x100 || row[x] != (uint8_t)key))
                dst[ty * W + tx] = row[x];
        }
    }
}

/* Depth levels to draw: from the lowest to the highest any component reports [doc+0x100/0x104]. */
static int level_range(Engine *e, int *lo, int *hi)
{
    int found = 0;
    *lo = 0;
    *hi = -1;
    Comp *lists[2] = {e->pcomps, e->gcomps};
    size_t ns[2] = {e->npc, e->ngc};
    for (int g = 0; g < 2; g++)
        for (size_t i = 0; i < ns[g]; i++) {
            Comp *c = &lists[g][i];
            if (!c->ops || !c->ops->depth_range)
                continue;
            int a, b;
            c->ops->depth_range(c, &a, &b);
            if (a == -1 && b == -1)
                continue;
            if (!found || a < *lo)
                *lo = a;
            if (!found || b > *hi)
                *hi = b;
            found = 1;
        }
    return found;
}

/* View draw [code 0x40c950]: background, then each depth level with the group's components
 * first and the page's after them (so page components lie on top within a level). */
static void compose_into(Engine *e, uint8_t *frame, int fh)
{
    memset(frame, 0, (size_t)W * (size_t)fh);
    if (!e->have_page)
        return;
    const BdfPage *p = &e->page;
    if (p->has_dib && p->dib.bpp == 8 && p->dib.compression == 0) {
        int h = p->dib.height < 0 ? -p->dib.height : p->dib.height;
        int stride = ((p->dib.width * 8 + 31) >> 3) & ~3;
        for (int y = 0; y < h && y < fh; y++) {
            const uint8_t *row = p->dib.bits + (size_t)(p->dib.height > 0 ? h - 1 - y : y) * (size_t)stride;
            memcpy(frame + (size_t)y * W, row, (size_t)(p->dib.width < W ? p->dib.width : W));
        }
    }
    int lo, hi;
    if (!level_range(e, &lo, &hi))
        return;
    for (int level = lo; level <= hi; level++) {
        for (size_t i = 0; i < e->ngc; i++)
            if (e->gcomps[i].ops && e->gcomps[i].ops->draw)
                e->gcomps[i].ops->draw(e, &e->gcomps[i], frame, level);
        for (size_t i = 0; i < e->npc; i++)
            if (e->pcomps[i].ops && e->pcomps[i].ops->draw)
                e->pcomps[i].ops->draw(e, &e->pcomps[i], frame, level);
    }
}

static void compose(Engine *e)
{
    compose_into(e, e->frame, H);
}

/* Component tick from the idle loop [code 0x40550d]: page components, then the group's. */
static void tick_comps(Engine *e)
{
    uint32_t now = (uint32_t)e->now;
    for (size_t i = 0; i < e->npc && !e->finished; i++)
        if (e->pcomps[i].ops && e->pcomps[i].ops->tick)
            e->pcomps[i].ops->tick(e, &e->pcomps[i], now);
    for (size_t i = 0; i < e->ngc && !e->finished; i++)
        if (e->gcomps[i].ops && e->gcomps[i].ops->tick)
            e->gcomps[i].ops->tick(e, &e->gcomps[i], now);
}

/* Hover and click routing [code 0x40dd29, 0x40d8b0]: from the highest level down, page
 * components before the group's; the first component that takes the point wins. */
/* click: 0 hover (+0x54), 1 button down (+0x48), 2 double click (+0x50) */
static Comp *route(Engine *e, int x, int y, int click)
{
    e->route_x = x;
    int lo, hi;
    if (!level_range(e, &lo, &hi))
        return NULL;
    for (int level = hi; level >= lo; level--) {
        Comp *lists[2] = {e->pcomps, e->gcomps};
        size_t ns[2] = {e->npc, e->ngc};
        for (int g = 0; g < 2; g++)
            for (size_t i = 0; i < ns[g]; i++) {
                Comp *c = &lists[g][i];
                if (!c->ops)
                    continue;
                if (click == 1)
                    x = e->route_x; /* a component before may have written into the point */
                int took = click == 1   ? c->ops->button_down && c->ops->button_down(e, c, x, y, level)
                           : click == 2 ? c->ops->dblclk && c->ops->dblclk(e, c, x, y, level)
                                        : c->ops->mouse_move && c->ops->mouse_move(e, c, x, y, level);
                if (took)
                    return c;
                if (e->finished)
                    return NULL;
            }
    }
    return NULL;
}

static void draw_cursor(Engine *e, uint8_t *f, uint8_t *border, int ox, int oy)
{
    if (e->cursor < 0 || !e->have_grp || (size_t)e->cursor >= e->grp.ncursors)
        return;
    const GrpCursor *c = &e->grp.cursors[e->cursor];
    int stride = (int)((c->strip_w + 3) & ~3u);
    uint32_t fr = c->frames ? e->cursor_frame % c->frames : 0;
    /* frames side by side; rows bottom-up like the other strips [guess, as sprites] */
    for (uint32_t y = 0; y < c->height; y++) {
        int ty = e->my + oy - (int)c->hot_y + (int)y;
        if (ty < 0 || ty >= H)
            continue;
        const uint8_t *row = c->pixels + (size_t)(c->height - 1 - y) * (size_t)stride + fr * c->frame_w;
        for (uint32_t x = 0; x < c->frame_w; x++) {
            int tx = e->mx + ox - (int)c->hot_x + (int)x;
            if (tx >= 0 && tx < W && row[x] != (uint8_t)c->key) {
                f[ty * W + tx] = row[x];
                border[ty * W + tx] = 0;
            }
        }
    }
}

void engine_render(Engine *e, uint8_t *rgb, int pitch)
{
    static uint8_t f[W * H], border[W * H];
    if (e->fade_active) {
        memcpy(f, e->fade_frame, sizeof f); /* the frame composed when the fade began */
    } else if (e->screen_enabled || !e->have_frozen) {
        compose(e);
        memcpy(f, e->frame, sizeof f);
    } else {
        memcpy(f, e->frozen, sizeof f);
    }
    /* a page smaller than the window: its own size, centred, black around it (the window's
     * background, not a palette entry) */
    int ox, oy;
    doc_offset(e, &ox, &oy);
    memset(border, 0, sizeof border);
    if (ox || oy) {
        int dw = W - 2 * ox, dh = H - 2 * oy;
        if (e->page.width < dw)
            dw = e->page.width;
        if (e->page.height < dh)
            dh = e->page.height;
        memset(border, 1, sizeof border);
        for (int y = dh - 1; y >= 0; y--) {
            memmove(f + (size_t)(y + oy) * W + ox, f + (size_t)y * W, (size_t)dw);
            memset(border + (size_t)(y + oy) * W + ox, 0, (size_t)dw);
        }
    }
    draw_cursor(e, f, border, ox, oy);
    /* palette with the fade factor (the original animates the palette; intermediate steps
     * depend on machine speed, the end states are exact) */
    const uint8_t *pal = e->have_page && e->page.palette ? e->page.palette : NULL;
    uint32_t num = 256, den = 256;
    if (e->fade_active) {
        uint64_t t = e->real_now - e->fade_start;
        uint32_t k = e->fade_ms ? (uint32_t)(t * 256 / e->fade_ms) : 256;
        if (k > 256)
            k = 256;
        num = e->fade_kind ? k : 256 - k;
        /* a fade-in goes to the current page's palette [guess: the original keeps the palette
         * saved at the fade-out (view +0x68); whether opening a page replaces it is open,
         * docs/engine.md] */
    } else if (e->faded_out) {
        num = 0;
    }
    for (int y = 0; y < H; y++) {
        uint8_t *o = rgb + (size_t)y * (size_t)pitch;
        for (int x = 0; x < W; x++, o += 3) {
            uint8_t i = f[y * W + x];
            if (pal && !border[y * W + x]) {
                o[0] = (uint8_t)(pal[i * 4 + 0] * num / den);
                o[1] = (uint8_t)(pal[i * 4 + 1] * num / den);
                o[2] = (uint8_t)(pal[i * 4 + 2] * num / den);
            } else {
                o[0] = o[1] = o[2] = 0;
            }
        }
    }
    /* the MCI window is a separate window above the view: not faded, not in the 8-bit frame */
    const Movie *m = &e->mv;
    if (m->active && m->rgb && m->shown) {
        uint32_t mw = m->avi.width < W ? m->avi.width : W, mh = m->avi.height < H ? m->avi.height : H;
        for (uint32_t y = 0; y < mh; y++)
            memcpy(rgb + (size_t)y * (size_t)pitch, m->rgb + (size_t)y * m->avi.width * 3, (size_t)mw * 3);
    }
}

/* ------------------------------------------------------------------ component callbacks ------ */

void engine_fire(Engine *e, const Comp *c, const char *event, const int32_t *args, int nargs)
{
    if (e->trace) { /* WSM_TRACE_EVENTS: component events with the clock (debugging aid) */
        char buf[160];
        int k = snprintf(buf, sizeof buf, "%7.2fs %s.%s(", (double)e->now / 1000, c->bc->name, event);
        for (int i = 0; i < nargs && k > 0 && (size_t)k < sizeof buf; i++)
            k += snprintf(buf + k, sizeof buf - (size_t)k, "%s%d", i ? "," : "", (int)args[i]);
        elog(e, "%s)", buf);
    }
    fire_event(e, c, event, args, nargs);
}

uint32_t engine_now(const Engine *e) { return (uint32_t)e->now; }
Mixer *engine_mixer(Engine *e) { return &e->mixer; }
int engine_dsound(const Engine *e) { return e->dsound; }

void engine_release_hover(Engine *e)
{
    Comp *h = e->hovered;
    e->hovered = NULL;
    if (h && h->ops && h->ops->mouse_leave)
        h->ops->mouse_leave(e, h);
}

int engine_hit_rect(Engine *e, const int32_t r[4], int depth)
{
    for (size_t i = 0; i < e->ngc; i++)
        if (e->gcomps[i].ops && e->gcomps[i].ops->hit_rect && e->gcomps[i].ops->hit_rect(e, &e->gcomps[i], r, depth))
            return 1;
    for (size_t i = 0; i < e->npc; i++)
        if (e->pcomps[i].ops && e->pcomps[i].ops->hit_rect && e->pcomps[i].ops->hit_rect(e, &e->pcomps[i], r, depth))
            return 1;
    return 0;
}

void engine_log(Engine *e, const char *fmt, ...)
{
    char buf[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    elog(e, "%s", buf);
}

void value_set_str(Value *v, const char *str)
{
    Var *r = v->ref;
    if (!r || r->type != T_CSTRING || !r->strs)
        return;
    int32_t i = r->count && v->ref_index >= 0 && v->ref_index < r->count ? v->ref_index : 0;
    size_t n = strlen(str);
    char *p = malloc(n + 1);
    if (!p)
        return;
    memcpy(p, str, n + 1);
    free(r->strs[i]);
    r->strs[i] = p;
}

Raster *engine_raster(Engine *e) { return e->raster; }
const uint8_t *engine_palette(const Engine *e) { return e->have_page ? e->page.palette : NULL; }

void value_set_ref(Value *v, int32_t x)
{
    Var *r = v->ref;
    if (!r || r->type > T_BOOL)
        return;
    uint32_t *slot = r->count && v->ref_index >= 0 && v->ref_index < r->count ? &r->nums[v->ref_index] : &r->bits;
    if (r->type == T_CHAR || r->type == T_BYTE)
        *slot = (*slot & ~0xffu) | ((uint32_t)x & 0xff);
    else if (r->type == T_FLOAT) {
        float f = (float)x;
        memcpy(slot, &f, 4);
    } else
        *slot = (uint32_t)x;
}

/* ------------------------------------------------------------------ lifecycle ---------------- */

Engine *engine_new(Vfs *vfs, const EngineHost *host, uint32_t seed, char *err, size_t errlen)
{
    Engine *e = calloc(1, sizeof *e);
    if (!e) {
        snprintf(err, errlen, "out of memory");
        return NULL;
    }
    e->vfs = vfs;
    if (host)
        e->host = *host;
    if (host && host->save_dir) {
        snprintf(e->save_dir, sizeof e->save_dir, "%s", host->save_dir);
        e->have_save_dir = 1;
    }
    e->lcg = seed; /* srand(time(0)) in the original [code script object constructor] */
    e->cursor = -1;
    e->screen_enabled = 1;
    e->dsound = 1;
    e->trace = getenv("WSM_TRACE_EVENTS") != NULL;
    if (host && host->nfont_dirs)
        e->raster = raster_new(host->font_dirs, host->nfont_dirs, host->log, host->ud);
    ScriptHost sh = {e, host_builtin, host_component, host_rand, host_storage, host_close_page};
    e->in = interp_new(&sh);
    if (!e->in) {
        free(e);
        snprintf(err, errlen, "out of memory");
        return NULL;
    }
    return e;
}

int engine_start(Engine *e, uint64_t now) { return engine_start_at(e, now, NULL); }

int engine_start_at(Engine *e, uint64_t now, const char *page)
{
    size_t len;
    char err[256];
    e->now = now;
    e->hk_next = now + HOUSEKEEPING_MS;
    e->mixer.cursor = now * MIXER_RATE / 1000;
    if (read_data(e, "START.PRJ", &e->prj_data, &len) != 0) {
        fail(e, "Can't open START.PRJ");
        return -1;
    }
    if (prj_parse(e->prj_data, len, &e->prj, NULL, err, sizeof err) != 0) {
        fail(e, "START.PRJ: %s", err);
        return -1;
    }
    e->have_prj = 1;
    if (!interp_load_project(e->in, e->prj.script, e->prj.script_len)) {
        fail(e, "START.PRJ: %s", interp_error(e->in));
        return -1;
    }
    open_page(e, page ? page : e->prj.first_page);
    return e->finished && e->err[0] ? -1 : 0;
}

void engine_free(Engine *e)
{
    if (!e)
        return;
    movie_stop(e);
    free_group(e);
    free_comps(e, e->pcomps, &e->npc);
    interp_free(e->in); /* frees the variables: an unclosed storage file is not written */
    for (size_t i = 0; i < sizeof e->stores / sizeof e->stores[0]; i++)
        store_discard(&e->stores[i]);
    if (e->have_pre)
        precompile_free(&e->pre);
    if (e->have_page) {
        comptable_free(&e->page_ct);
        bdf_free(&e->page);
    }
    free(e->page_data);
    if (e->have_prj)
        prj_free(&e->prj);
    free(e->prj_data);
    raster_free(e->raster);
    free(e);
}

int engine_system_cursor(const Engine *e) { return e->cursor < 0 && e->cursor != -2; }
int engine_finished(const Engine *e) { return e->finished; }

void engine_set_click_x(Engine *e, int x) { e->route_x = x; }

void engine_logf(Engine *e, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    elog(e, "%s", buf);
}

/* CMainDoc::OnCloseDocument [code 0x4091e0], reached by closing the window and by Exit() (which
 * posts WM_CLOSE): OnClosePage of the current page [0x410960], then, once and in player mode, the
 * project's close page (doc+0x1f4) is loaded as a page change [0x407c10] (its OnOpenPage runs; the
 * same page is not reloaded) and its OnClosePage runs. A script error before keeps its message. */
void engine_quit(Engine *e)
{
    if (!e || e->quit_done || !e->have_prj)
        return;
    e->quit_done = 1;
    char err[sizeof e->err];
    snprintf(err, sizeof err, "%s", e->err);
    e->err[0] = 0;
    e->finished = 0;
    e->fade_active = 0;
    if (e->loaded)
        host_close_page(e);
    if (!e->finished && e->prj.close_page[0]) {
        open_page(e, e->prj.close_page);
        if (!e->finished && e->loaded)
            host_close_page(e);
    }
    movie_stop(e);
    if (err[0])
        snprintf(e->err, sizeof e->err, "%s", err);
    e->finished = 1;
}
const char *engine_error(const Engine *e) { return e->err; }

/* @NAME.ID.x|y|v|hx|hy (NAME a SpriteHolder of the page, Group.NAME of the group): a sprite's
 * position, visibility or a point to press on it, for the test harness. */
static int sprite_var_text(const Engine *e, const char *spec, char *out, size_t n)
{
    int group = strncmp(spec, "Group.", 6) == 0;
    const char *name = spec + (group ? 6 : 0);
    const char *dot = strchr(name, '.');
    if (!dot)
        return 0;
    char *end;
    long id = strtol(dot + 1, &end, 10);
    const char *f = end + 1;
    if (end == dot + 1 || *end != '.' || (strcmp(f, "x") && strcmp(f, "y") && strcmp(f, "v") && strcmp(f, "hx") &&
                                          strcmp(f, "hy")))
        return 0;
    size_t cnt = group ? e->ngc : e->npc;
    for (size_t i = 0; i < cnt; i++) {
        const Comp *c = group ? &e->gcomps[i] : &e->pcomps[i];
        if (c->ops != &sprite_ops || strlen(c->bc->name) != (size_t)(dot - name) ||
            strncmp(c->bc->name, name, (size_t)(dot - name)) != 0)
            continue;
        int32_t x, y;
        int vis;
        if (f[0] == 'h') { /* a point to press on its picture (sprite_hit_point) */
            if (!sprite_hit_point(c, (int)id, &x, &y))
                return 0;
            snprintf(out, n, "%d", (int)(f[1] == 'x' ? x : y));
            return 1;
        }
        if (!sprite_position(c, (int)id, &x, &y, &vis))
            return 0;
        snprintf(out, n, "%d", (int)(f[0] == 'x' ? x : f[0] == 'y' ? y : vis));
        return 1;
    }
    return 0;
}

int engine_var_text(const Engine *e, const char *spec, char *out, size_t n)
{
    if (spec[0] == '@')
        return sprite_var_text(e, spec + 1, out, n);
    char name[128];
    size_t k = strcspn(spec, "[.");
    if (k == 0 || k >= sizeof name)
        return 0;
    memcpy(name, spec, k);
    name[k] = 0;
    const char *p = spec + k;
    long idx = -1;
    if (*p == '[') {
        char *end;
        idx = strtol(p + 1, &end, 10);
        if (end == p + 1) { /* NAME[VAR]: the index is another (plain) variable's value */
            char sub[128], val[32];
            size_t m = 0;
            for (int depth = 1; p[1 + m]; m++) { /* the matching ]: the index may be NAME[i] too */
                if (p[1 + m] == '[')
                    depth++;
                else if (p[1 + m] == ']' && --depth == 0)
                    break;
            }
            if (m == 0 || m >= sizeof sub || p[1 + m] != ']')
                return 0;
            memcpy(sub, p + 1, m);
            sub[m] = 0;
            if (!engine_var_text(e, sub, val, sizeof val))
                return 0;
            idx = strtol(val, NULL, 10);
            end = (char *)p + 1 + m;
        }
        if (*end != ']' || idx < 0)
            return 0;
        p = end + 1;
    }
    int field = -1;
    if (*p == '.') {
        static const char *const fields[] = {"left", "top", "right", "bottom"};
        for (int f = 0; f < 4; f++)
            if (strcmp(p + 1, fields[f]) == 0)
                field = f;
        if (field < 0)
            return 0;
    } else if (*p) {
        return 0;
    }
    const Var *v = NULL;
    for (size_t i = interp_var_count(e->in); i-- > 0;) {
        const Var *w = interp_var(e->in, i);
        if (w && w->name && strcmp(w->name, name) == 0) {
            v = w;
            break;
        }
    }
    if (!v || (idx >= 0 && idx >= (v->count ? v->count : 1)))
        return 0;
    size_t i = idx < 0 ? 0 : (size_t)idx;
    if (v->type == T_CRECT) {
        if (field < 0 || !v->rects)
            return 0;
        snprintf(out, n, "%d", (int)v->rects[i][field]);
    } else if (v->type == T_CSTRING) {
        snprintf(out, n, "%s", v->strs && v->strs[i] ? v->strs[i] : "");
    } else {
        uint32_t x = v->count ? (v->nums ? v->nums[i] : 0) : v->bits;
        snprintf(out, n, "%d", (int)x);
    }
    return 1;
}
const char *engine_page(const Engine *e) { return e->have_page ? e->page_name : ""; }
EngineStats engine_stats(const Engine *e) { return e->st; }
