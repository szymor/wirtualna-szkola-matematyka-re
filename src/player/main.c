/* wsm: player front end. M1: page viewer (not the engine yet).
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 *   wsm DISC [PAGE]                 window; DISC = .iso image or extracted disc directory
 *   wsm --shot OUT.bmp DISC PAGE [BITMAP]   render one frame headless and save it (no window)
 *
 * Keys: Left/Right previous/next page, Tab next bitmap item (BitmapHolder) shown alone over the
 * background, Backspace back to the background only, F integer scaling on/off, Esc quit.
 *
 * The frame is an indexed 640x480 buffer converted with the page palette only when presenting
 * (PORTING_GUIDELINES.md rule 7). Bitmap items are drawn opaque at their stored rectangle: their
 * transparency rule is not traced yet (BitmapHolder drawing code, M2), so this view is a decoder
 * check, not the game's composition. */
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "formats/bdf.h"
#include "vfs/vfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480

typedef struct {
    Vfs *vfs;
    char **pages; /* DATA/<name>.BDF that parse as pages */
    size_t npages, cur;
    uint8_t *file; /* current page file (BdfPage points into it) */
    BdfPage page;
    int loaded;
    long item; /* -1 = background only */
    uint8_t frame[W * H];
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex;
    int integer_scale;
} App;

static void blit8(uint8_t *dst, int dx, int dy, const uint8_t *src, int w, int h, int stride, int bottom_up)
{
    for (int y = 0; y < h; y++) {
        int ty = dy + y;
        if (ty < 0 || ty >= H)
            continue;
        const uint8_t *row = src + (size_t)(bottom_up ? h - 1 - y : y) * (size_t)stride;
        for (int x = 0; x < w; x++) {
            int tx = dx + x;
            if (tx >= 0 && tx < W)
                dst[ty * W + tx] = row[x];
        }
    }
}

static void compose(App *a)
{
    memset(a->frame, 0, sizeof a->frame);
    if (!a->loaded)
        return;
    const BdfPage *p = &a->page;
    if (p->has_dib && p->dib.bpp == 8 && p->dib.compression == 0) {
        int h = p->dib.height < 0 ? -p->dib.height : p->dib.height;
        int stride = ((p->dib.width * 8 + 31) >> 3) & ~3;
        blit8(a->frame, 0, 0, p->dib.bits, p->dib.width, h, stride, p->dib.height > 0);
    }
    if (a->item >= 0 && (size_t)a->item < p->nbitmaps) {
        const BdfBitmap *b = &p->bitmaps[a->item];
        /* Rows are the imported BMP's rows unchanged: bottom-up [code BitmapHolder 0x100043d0]. */
        blit8(a->frame, b->left, b->top, b->pixels, b->width, b->height, ((b->width & 0xffff) + 3) & ~3, 1);
    }
}

static void frame_rgb(const App *a, uint8_t *rgb, int pitch)
{
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint8_t i = a->frame[y * W + x];
            uint8_t *o = rgb + y * pitch + x * 3;
            if (a->loaded && a->page.palette) {
                o[0] = a->page.palette[i * 4 + 0];
                o[1] = a->page.palette[i * 4 + 1];
                o[2] = a->page.palette[i * 4 + 2];
            } else {
                o[0] = o[1] = o[2] = i;
            }
        }
}

static void unload(App *a)
{
    if (a->loaded)
        bdf_free(&a->page);
    free(a->file);
    a->file = NULL;
    a->loaded = 0;
}

static int load(App *a, size_t idx)
{
    unload(a);
    a->cur = idx;
    a->item = -1;
    char err[256];
    size_t len;
    if (vfs_read(a->vfs, a->pages[idx], &a->file, &len, err, sizeof err) != 0 ||
        bdf_parse(a->file, len, &a->page, NULL, err, sizeof err) != 0) {
        SDL_Log("%s: %s", a->pages[idx], err);
        return -1;
    }
    a->loaded = 1;
    return 0;
}

static void update_title(App *a)
{
    char t[160];
    if (a->item >= 0)
        snprintf(t, sizeof t, "wsm viewer - %s - bitmap %ld/%zu \"%s\" %dx%d at %d,%d", a->pages[a->cur] + 5,
                 a->item + 1, a->page.nbitmaps, a->page.bitmaps[a->item].name, a->page.bitmaps[a->item].width,
                 a->page.bitmaps[a->item].height, a->page.bitmaps[a->item].left, a->page.bitmaps[a->item].top);
    else
        snprintf(t, sizeof t, "wsm viewer - %s - background (%zu bitmap items)", a->pages[a->cur] + 5,
                 a->loaded ? a->page.nbitmaps : 0);
    SDL_SetWindowTitle(a->win, t);
}

static long find_page(App *a, const char *name)
{
    char want[300];
    snprintf(want, sizeof want, "DATA/%s", name);
    long i = vfs_find(a->vfs, want);
    if (i < 0)
        return -1;
    for (size_t k = 0; k < a->npages; k++)
        if (strcmp(a->pages[k], vfs_name(a->vfs, (size_t)i)) == 0)
            return (long)k;
    return -1;
}

static int open_disc(App *a, const char *path)
{
    char err[256];
    a->vfs = vfs_open(path, err, sizeof err);
    if (!a->vfs) {
        SDL_Log("%s", err);
        return -1;
    }
    a->pages = calloc(vfs_count(a->vfs) + 1, sizeof *a->pages);
    for (size_t i = 0; a->pages && i < vfs_count(a->vfs); i++) {
        const char *n = vfs_name(a->vfs, i);
        size_t l = strlen(n);
        if (strncmp(n, "DATA/", 5) == 0 && l > 4 && strcmp(n + l - 4, ".BDF") == 0 &&
            strcmp(n, "DATA/PAGE7A.BDF") != 0) /* byte copy of DIRS.EXE (CD marker) */
            a->pages[a->npages++] = (char *)n;
    }
    if (!a->npages) {
        SDL_Log("no DATA/<name>.BDF pages on %s", path);
        return -1;
    }
    return 0;
}

/* Headless: render one frame to a 24-bit BMP. */
static int shot(int argc, char **argv)
{
    if (argc < 5) {
        fprintf(stderr, "usage: wsm --shot OUT.bmp DISC PAGE [BITMAP]\n");
        return 2;
    }
    static App a;
    if (open_disc(&a, argv[3]) != 0)
        return 1;
    long p = find_page(&a, argv[4]);
    if (p < 0 || load(&a, (size_t)p) != 0) {
        fprintf(stderr, "page not found or unreadable: %s\n", argv[4]);
        return 1;
    }
    if (argc > 5)
        for (size_t i = 0; i < a.page.nbitmaps; i++)
            if (SDL_strcasecmp(a.page.bitmaps[i].name, argv[5]) == 0)
                a.item = (long)i;
    compose(&a);
    SDL_Surface *s = SDL_CreateSurface(W, H, SDL_PIXELFORMAT_RGB24);
    if (!s)
        return 1;
    frame_rgb(&a, s->pixels, s->pitch);
    int rc = SDL_SaveBMP(s, argv[2]) ? 0 : 1;
    if (rc)
        fprintf(stderr, "SDL_SaveBMP: %s\n", SDL_GetError());
    SDL_DestroySurface(s);
    unload(&a);
    vfs_close(a.vfs);
    free(a.pages);
    return rc;
}

SDL_AppResult SDL_AppInit(void **state, int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "--shot") == 0) {
        int rc = shot(argc, argv);
        return rc == 0 ? SDL_APP_SUCCESS : SDL_APP_FAILURE;
    }
    if (argc < 2) {
        SDL_Log("usage: wsm DISC [PAGE] | wsm --shot OUT.bmp DISC PAGE [BITMAP]");
        return SDL_APP_FAILURE;
    }
    App *a = calloc(1, sizeof *a);
    if (!a || open_disc(a, argv[1]) != 0)
        return SDL_APP_FAILURE;
    *state = a;
    long start = argc > 2 ? find_page(a, argv[2]) : find_page(a, "PAGE3.BDF");
    load(a, start >= 0 ? (size_t)start : 0);
    if (!SDL_Init(SDL_INIT_VIDEO) ||
        !SDL_CreateWindowAndRenderer("wsm viewer", W * 2, H * 2, SDL_WINDOW_RESIZABLE, &a->win, &a->ren)) {
        SDL_Log("SDL: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }
    SDL_SetRenderLogicalPresentation(a->ren, W, H, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    a->tex = SDL_CreateTexture(a->ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, W, H);
    SDL_SetTextureScaleMode(a->tex, SDL_SCALEMODE_NEAREST);
    compose(a);
    update_title(a);
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void *state, SDL_Event *e)
{
    App *a = state;
    if (e->type == SDL_EVENT_QUIT)
        return SDL_APP_SUCCESS;
    if (e->type != SDL_EVENT_KEY_DOWN)
        return SDL_APP_CONTINUE;
    switch (e->key.key) {
    case SDLK_ESCAPE: return SDL_APP_SUCCESS;
    case SDLK_RIGHT: load(a, (a->cur + 1) % a->npages); break;
    case SDLK_LEFT: load(a, (a->cur + a->npages - 1) % a->npages); break;
    case SDLK_TAB:
        if (a->loaded && a->page.nbitmaps)
            a->item = (a->item + 1) % (long)a->page.nbitmaps;
        break;
    case SDLK_BACKSPACE: a->item = -1; break;
    case SDLK_F:
        a->integer_scale = !a->integer_scale;
        SDL_SetRenderLogicalPresentation(a->ren, W, H,
                                         a->integer_scale ? SDL_LOGICAL_PRESENTATION_INTEGER_SCALE
                                                          : SDL_LOGICAL_PRESENTATION_LETTERBOX);
        break;
    default: return SDL_APP_CONTINUE;
    }
    compose(a);
    update_title(a);
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void *state)
{
    App *a = state;
    void *px;
    int pitch;
    if (SDL_LockTexture(a->tex, NULL, &px, &pitch)) {
        frame_rgb(a, px, pitch);
        SDL_UnlockTexture(a->tex);
    }
    SDL_SetRenderDrawColor(a->ren, 0, 0, 0, 255);
    SDL_RenderClear(a->ren);
    SDL_RenderTexture(a->ren, a->tex, NULL, NULL);
    SDL_RenderPresent(a->ren);
    SDL_Delay(16);
    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void *state, SDL_AppResult result)
{
    (void)result;
    App *a = state;
    if (!a)
        return;
    unload(a);
    vfs_close(a->vfs);
    free(a->pages);
    free(a);
}
