/* wsm: the player (engine front end).
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 *   wsm [--fonts DIR] [--fullscreen] [--scale pixelart|nearest|linear|integer] DISC
 *                                play; DISC = .iso image or extracted disc directory; Alt+Enter
 *                                or F11 switches between the window and full screen (port
 *                                addition: the 640x480 picture is scaled, letterboxed); --scale
 *                                or F10 picks how it is scaled (remembered in scale.txt in the
 *                                user data folder; default pixelart, see SCALE_NAMES)
 *   wsm --headless DISC --out DIR [--until S] [--every S] [--seed N] [--mouse X Y] [--rest X Y] [--click S X Y]
 *       [--drag S "X,Y X,Y…"] [--type S TEXT] [--key S VK] [--move S X Y] [--wav FILE] [--save DIR] [--fonts DIR]
 *       [--goto PAGE] [--only S0 S1] [--quit S]...
 *                                run on a virtual clock without window or sound and save the
 *                                screen as DIR/t-XXXs.bmp every S seconds (regression shots;
 *                                DIR/t-XXXXXXms.bmp when S is not a whole number);
 *                                --type presses keys for TEXT from S on ("\n" Enter, "\b" Backspace);
 *                                --drag presses at the first point at S, moves through the others
 *                                20 ms apart and releases at the last;
 *                                --goto PAGE starts there (after START.PRJ) instead of the first page;
 *                                --only S0 S1 saves shots only between S0 and S1 (repeatable);
 *                                --quit S closes the program at S (the close page runs, as after
 *                                Exit(); a run that only reaches --until is cut off like a killed one);
 *                                --var S SPEC prints "var S SPEC VALUE" at S on stdout, a script
 *                                variable (NAME, NAME[i], NAME[VAR], NAME[i].left …) or a sprite's
 *                                place (@Sprite_Holder.ID.x|y|v, hx|hy a point on its picture; engine_var_text)
 *
 * Without DISC the first .iso image next to the program is played (the release packages); if
 * there is none, the image chosen last time (disc.txt in the user data folder), else an
 * open-file dialog asks for one and remembers it.
 *
 * Fonts for glyphs the pages lack (typed text): DIR from --fonts, the "fonts" folder in the
 * user data directory, the "fonts" folder next to the program, then the system's font folders; the Windows fonts are preferred over
 * the free metric-compatible ones wherever they are found (decision D6).
 *
 * The engine (src/engine) runs the original's document/view logic; this file only maps SDL to it:
 * the clock, mouse in page coordinates, keys as Windows virtual-key codes, movie sound, the frame.
 * A script error ends the program after a "Script code error" box, as in the original. */
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "engine/engine.h"
#include "player/png.h"
#include "util/cp1250.h"
#include "vfs/vfs.h"
#include "player/icon.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    Vfs *vfs;
    Engine *eng;
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex;
    SDL_AudioStream *audio;
    SDL_AudioSpec spec;
    uint64_t aud_win;  /* start of the current second of queue watching (on_audio) */
    size_t aud_min;    /* the least queued in it, bytes */
    size_t aud_debt;   /* incoming sound still to drop, bytes */
    uint8_t rgb[ENGINE_W * ENGINE_H * 3];
    int sys_cursor;
    SDL_Keycode swallow; /* the key whose release the fullscreen toggle keeps from the engine */
    int scale; /* SCALE_* */
    char pref[512]; /* user data folder: CVarStorage files, printed diplomas */
} App;

/* How the 640x480 picture fills the window (port addition). Nearest sampling by a factor that is
 * not whole (1080/480 = 2.25) draws source pixels 2 or 3 screen pixels wide, so 1-pixel font
 * strokes look uneven; pixel-art sampling keeps them even and blends only the pixel edges. */
enum { SCALE_PIXELART, SCALE_NEAREST, SCALE_LINEAR, SCALE_INTEGER, SCALE_COUNT };
static const char *const SCALE_NAMES[SCALE_COUNT] = {"pixelart", "nearest", "linear", "integer"};

static int scale_of(const char *name)
{
    for (int i = 0; i < SCALE_COUNT; i++)
        if (strncmp(name, SCALE_NAMES[i], strlen(SCALE_NAMES[i])) == 0)
            return i;
    return -1;
}

static void apply_scale(App *a)
{
    static const SDL_ScaleMode mode[SCALE_COUNT] = {SDL_SCALEMODE_PIXELART, SDL_SCALEMODE_NEAREST,
                                                    SDL_SCALEMODE_LINEAR, SDL_SCALEMODE_NEAREST};
    SDL_SetRenderLogicalPresentation(a->ren, ENGINE_W, ENGINE_H,
                                     a->scale == SCALE_INTEGER ? SDL_LOGICAL_PRESENTATION_INTEGER_SCALE
                                                               : SDL_LOGICAL_PRESENTATION_LETTERBOX);
    if (!SDL_SetTextureScaleMode(a->tex, mode[a->scale]))
        SDL_SetTextureScaleMode(a->tex, SDL_SCALEMODE_NEAREST); /* a renderer without pixel-art sampling */
}

/* scale.txt in the user data folder: the mode chosen last (--scale or F10) */
static void remembered_scale(App *a, int save)
{
    char file[1200];
    snprintf(file, sizeof file, "%sscale.txt", a->pref);
    if (!a->pref[0])
        return;
    if (save) {
        SDL_SaveFile(file, SCALE_NAMES[a->scale], strlen(SCALE_NAMES[a->scale]));
        return;
    }
    size_t len = 0;
    char *text = SDL_LoadFile(file, &len);
    int s = text ? scale_of(text) : -1;
    if (s >= 0)
        a->scale = s;
    SDL_free(text);
}

/* PrintBuffer: the original prints (the print dialog, then the page); the port saves the same
 * picture as a PNG in the user data folder and says where (port addition, decision recorded in
 * docs/engine.md §Printing). */
static void on_print(void *ud, const uint8_t *rgb, int w, int h)
{
    App *a = ud;
    char path[640];
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    snprintf(path, sizeof path, "%swydruk-%04d%02d%02d-%02d%02d%02d.png", a->pref, tm->tm_year + 1900, tm->tm_mon + 1,
             tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec);
    char msg[700];
    if (png_write(path, rgb, w, h) == 0)
        snprintf(msg, sizeof msg, "Dyplom zapisano w pliku:\n%s", path);
    else
        snprintf(msg, sizeof msg, "Nie można zapisać pliku:\n%s", path);
    SDL_Log("%s", msg);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Wydruk", msg, a->win);
}

/* Headless: DIR/print-<ms>.png. */
static const char *print_dir;
static uint64_t print_now;

/* Headless log lines carry the virtual time (sound starts are compared with Wine's trace). */
static void on_log_headless(void *ud, const char *msg)
{
    (void)ud;
    fprintf(stderr, "%8.3f %s\n", (double)print_now / 1000, msg);
}

static void on_print_headless(void *ud, const uint8_t *rgb, int w, int h)
{
    (void)ud;
    char path[600];
    snprintf(path, sizeof path, "%s/print-%06lums.png", print_dir, (unsigned long)print_now);
    if (png_write(path, rgb, w, h) != 0)
        fprintf(stderr, "wsm: cannot write %s\n", path);
    printf("%6.2fs print %s %dx%d\n", (double)print_now / 1000, path, w, h);
}

static void on_log(void *ud, const char *msg)
{
    (void)ud;
    SDL_Log("%s", msg);
}

static void on_audio(void *ud, const int16_t *pcm, size_t samples, int rate, int channels)
{
    App *a = ud;
    if (!a->audio)
        return;
    if (a->spec.freq != rate || a->spec.channels != channels) {
        a->spec = (SDL_AudioSpec){SDL_AUDIO_S16LE, channels, rate};
        SDL_SetAudioStreamFormat(a->audio, &a->spec, NULL);
    }
    /* The engine mixes up to 60 ms ahead of its clock. After the program stood still (the print
     * message box, a window being dragged, any hitch) it mixes the time missed at once; queued
     * behind what the device still holds, that would delay every later sound by as much, for
     * good (the radio on PAGE5A seconds late after printing): what goes in and what the device
     * plays match afterwards, so nothing ever takes the extra back. The original's sounds play
     * on in DirectSound meanwhile, so that time is the past and is dropped:
     * - more than 250 ms waiting (a long stall): cleared down to the engine's 60 ms lead;
     * - the least waiting during a whole second above 100 ms (lasting lag left by a shorter
     *   hitch; steady play stays below, its short peaks are no reason): the extra over 50 ms is
     *   left out of the sound coming in, so the device's queue is not cut. */
    size_t frame = (size_t)channels * 2, bytes = samples * frame;
    size_t ms = (size_t)rate * frame / 1000;
    int queued = SDL_GetAudioStreamQueued(a->audio);
    size_t q = queued > 0 ? (size_t)queued : 0;
    uint64_t now = SDL_GetTicks();
    if (q + bytes > 250 * ms) {
        if (q > 60 * ms) {
            SDL_ClearAudioStream(a->audio);
            q = 0;
        }
        if (bytes > 60 * ms - q) {
            pcm += (bytes - (60 * ms - q)) / 2;
            bytes = 60 * ms - q;
        }
        a->aud_debt = 0;
        a->aud_win = now;
        a->aud_min = (size_t)-1;
    } else {
        if (q < a->aud_min)
            a->aud_min = q;
        if (now - a->aud_win >= 1000) {
            if (a->aud_min != (size_t)-1 && a->aud_min > 100 * ms)
                a->aud_debt = (a->aud_min - 50 * ms) / frame * frame;
            a->aud_win = now;
            a->aud_min = (size_t)-1;
        }
    }
    if (a->aud_debt) {
        size_t d = a->aud_debt < bytes ? a->aud_debt : bytes;
        pcm += d / 2;
        bytes -= d;
        a->aud_debt -= d;
    }
    if (!bytes)
        return;
    SDL_PutAudioStreamData(a->audio, pcm, (int)bytes);
}

static void on_audio_clear(void *ud)
{
    App *a = ud;
    if (a->audio)
        SDL_ClearAudioStream(a->audio);
}

/* SDL key → Windows virtual-key code (WM_KEYDOWN wParam). */
static uint32_t vk_of(SDL_Keycode k)
{
    if (k >= 'a' && k <= 'z')
        return (uint32_t)(k - 'a' + 'A');
    if (k >= '0' && k <= '9')
        return (uint32_t)k;
    if (k >= SDLK_F1 && k <= SDLK_F12)
        return 0x70 + (uint32_t)(k - SDLK_F1);
    if (k >= SDLK_KP_1 && k <= SDLK_KP_9)
        return 0x61 + (uint32_t)(k - SDLK_KP_1);
    switch (k) {
    case SDLK_KP_0: return 0x60;
    case SDLK_RETURN:
    case SDLK_KP_ENTER: return 0x0D;
    case SDLK_ESCAPE: return 0x1B;
    case SDLK_BACKSPACE: return 0x08;
    case SDLK_TAB: return 0x09;
    case SDLK_SPACE: return 0x20;
    case SDLK_PAGEUP: return 0x21;
    case SDLK_PAGEDOWN: return 0x22;
    case SDLK_END: return 0x23;
    case SDLK_HOME: return 0x24;
    case SDLK_LEFT: return 0x25;
    case SDLK_UP: return 0x26;
    case SDLK_RIGHT: return 0x27;
    case SDLK_DOWN: return 0x28;
    case SDLK_INSERT: return 0x2D;
    case SDLK_DELETE: return 0x2E;
    case SDLK_LSHIFT:
    case SDLK_RSHIFT: return 0x10;
    case SDLK_LCTRL:
    case SDLK_RCTRL: return 0x11;
    case SDLK_LALT:
    case SDLK_RALT: return 0x12;
    case SDLK_KP_MULTIPLY: return 0x6A;
    case SDLK_KP_PLUS: return 0x6B;
    case SDLK_KP_MINUS: return 0x6D;
    case SDLK_KP_PERIOD: return 0x6E;
    case SDLK_KP_DIVIDE: return 0x6F;
    case SDLK_SEMICOLON: return 0xBA;
    case SDLK_EQUALS: return 0xBB;
    case SDLK_COMMA: return 0xBC;
    case SDLK_MINUS: return 0xBD;
    case SDLK_PERIOD: return 0xBE;
    case SDLK_SLASH: return 0xBF;
    case SDLK_GRAVE: return 0xC0;
    case SDLK_LEFTBRACKET: return 0xDB;
    case SDLK_BACKSLASH: return 0xDC;
    case SDLK_RIGHTBRACKET: return 0xDD;
    case SDLK_APOSTROPHE: return 0xDE;
    default: return 0;
    }
}

/* Font directories: the given one, the user data folder's "fonts", the "fonts" folder next to the
 * program (the release packages bundle the Liberation fonts there), the system's. */
typedef struct {
    char buf[16][512];
    const char *ptr[16];
    int n;
} FontDirs;

static void add_dir(FontDirs *d, const char *a, const char *b)
{
    if (!a || !a[0] || d->n >= 16)
        return;
    snprintf(d->buf[d->n], sizeof d->buf[0], "%s%s", a, b ? b : "");
    d->ptr[d->n] = d->buf[d->n];
    d->n++;
}

static void font_dirs(FontDirs *d, const char *user, const char *pref)
{
    d->n = 0;
    add_dir(d, user, NULL);
    add_dir(d, pref, "fonts");
    add_dir(d, SDL_GetBasePath(), "fonts");
#ifdef _WIN32
    add_dir(d, getenv("WINDIR"), "\\Fonts");
#else
    const char *home = getenv("HOME");
    add_dir(d, home, "/.local/share/fonts");
    add_dir(d, home, "/.fonts");
    static const char *sys[] = {"/usr/share/fonts/TTF", "/usr/share/fonts/truetype/msttcorefonts",
                                "/usr/share/fonts/msttcore", "/usr/share/fonts/liberation",
                                "/usr/share/fonts/truetype/liberation", "/usr/share/fonts/liberation-fonts",
                                "/usr/share/fonts/truetype/liberation2", "/usr/local/share/fonts"};
    for (size_t i = 0; i < sizeof sys / sizeof sys[0]; i++)
        add_dir(d, sys[i], NULL);
#endif
}

/* UTF-8 text from SDL to WM_CHAR bytes (CP1250; characters it lacks are dropped). */
static void send_text(Engine *e, const char *t, uint64_t now)
{
    const unsigned char *p = (const unsigned char *)t;
    while (*p) {
        uint32_t c = *p++;
        int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        c &= more == 3 ? 0x07 : more == 2 ? 0x0f : more == 1 ? 0x1f : 0x7f;
        for (; more && (*p & 0xc0) == 0x80; more--)
            c = c << 6 | (*p++ & 0x3f);
        int b = ucs_to_cp1250(c);
        if (b >= 0x20)
            engine_char(e, (uint8_t)b, now);
    }
}

/* Keys whose WM_CHAR SDL does not report as text: Backspace, Tab, Enter, Esc. */
static int control_char(uint32_t vk) { return vk == 0x08 || vk == 0x09 || vk == 0x0d || vk == 0x1b ? (int)vk : 0; }

static int save_bmp(const uint8_t *rgb, const char *path)
{
    SDL_Surface *s = SDL_CreateSurfaceFrom(ENGINE_W, ENGINE_H, SDL_PIXELFORMAT_RGB24, (void *)rgb, ENGINE_W * 3);
    if (!s)
        return -1;
    int ok = SDL_SaveBMP(s, path);
    SDL_DestroySurface(s);
    return ok ? 0 : -1;
}

/* Headless sound capture (--wav): the mixed output, appended. */
typedef struct {
    FILE *f;
    uint32_t bytes;
    int rate, channels;
} WavOut;

static void wav_audio(void *ud, const int16_t *pcm, size_t samples, int rate, int channels)
{
    WavOut *w = ud;
    if (!w->f)
        return;
    w->rate = rate;
    w->channels = channels;
    fwrite(pcm, 2, samples * (size_t)channels, w->f);
    w->bytes += (uint32_t)(samples * (size_t)channels * 2);
}

static void wav_close(WavOut *w)
{
    if (!w->f)
        return;
    uint8_t h[44];
    uint32_t rate = (uint32_t)(w->rate ? w->rate : 44100), ch = (uint32_t)(w->channels ? w->channels : 2);
    uint32_t v[] = {36 + w->bytes, 16, 1 | (ch << 16), rate, rate * ch * 2, (ch * 2) | (16u << 16), w->bytes};
    memcpy(h, "RIFF", 4);
    memcpy(h + 4, &v[0], 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    memcpy(h + 16, &v[1], 4);
    memcpy(h + 20, &v[2], 4);
    memcpy(h + 24, &v[3], 4);
    memcpy(h + 28, &v[4], 4);
    memcpy(h + 32, &v[5], 4);
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &v[6], 4);
    fseek(w->f, 0, SEEK_SET);
    fwrite(h, 1, 44, w->f);
    fclose(w->f);
    w->f = NULL;
}

/* Virtual clock run: 10 ms steps, optional clicks (down, up 50 ms later). */
/* A time in seconds from the command line on the headless clock's 10 ms steps: rounded to the
 * nearest step (atof("32.01") * 1000 is 32009.99…, which truncated would never be reached). */
static uint64_t at_ms(const char *arg) { return (uint64_t)(atof(arg) * 100 + 0.5) * 10; }

static int headless(int argc, char **argv)
{
    const char *disc = NULL, *out = NULL;
    double until = 120, every = 2, quit_at = -1;
    uint32_t seed = 1;
    int mx = -1, my = -1, rest = 0;
    WavOut wav = {NULL, 0, 0, 0};
    const char *save = NULL;
    static double clicks[256][3];
    int nclicks = 0;
    /* --only: shots are saved only inside these windows (ms) */
    uint64_t only[64][2];
    int nonly = 0;
    /* --var: script variables printed at a time */
    static struct { uint64_t t; const char *spec; } vars[4096];
    int nvars = 0;
    /* scheduled mouse drags: time (ms), kind, x, y */
    static struct { uint64_t t; int kind, x, y; } drags[4096];
    int ndrags = 0;
    /* scheduled keys: time (ms), down/up/char, value */
    struct { uint64_t t; int kind; uint32_t v; } keys[512];
    int nkeys = 0;
    const char *fonts = NULL, *start = NULL;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            out = argv[++i];
        else if (strcmp(argv[i], "--until") == 0 && i + 1 < argc)
            until = atof(argv[++i]);
        else if (strcmp(argv[i], "--every") == 0 && i + 1 < argc)
            every = atof(argv[++i]);
        else if (strcmp(argv[i], "--save") == 0 && i + 1 < argc)
            save = argv[++i];
        else if (strcmp(argv[i], "--wav") == 0 && i + 1 < argc) {
            wav.f = fopen(argv[++i], "wb");
            if (wav.f)
                fseek(wav.f, 44, SEEK_SET);
        } else if (strcmp(argv[i], "--mouse") == 0 && i + 2 < argc) {
            mx = atoi(argv[i + 1]);
            my = atoi(argv[i + 2]);
            i += 2;
        } else if (strcmp(argv[i], "--rest") == 0 && i + 2 < argc) {
            mx = atoi(argv[i + 1]);
            my = atoi(argv[i + 2]);
            rest = 1;
            i += 2;
        } else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc)
            seed = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--click") == 0 && i + 3 < argc && nclicks < 256) {
            clicks[nclicks][0] = atof(argv[i + 1]);
            clicks[nclicks][1] = atof(argv[i + 2]);
            clicks[nclicks][2] = atof(argv[i + 3]);
            nclicks++;
            i += 3;
        } else if (strcmp(argv[i], "--type") == 0 && i + 2 < argc) {
            uint64_t t = at_ms(argv[i + 1]);
            const char *txt = argv[i + 2];
            i += 2;
            for (const char *q = txt; *q && nkeys + 3 <= 512; q++, t += 150) {
                uint32_t ch = (unsigned char)*q, vk = 0;
                if (ch == '\\' && (q[1] == 'n' || q[1] == 'b')) {
                    ch = q[1] == 'n' ? 13 : 8;
                    q++;
                }
                if (ch >= 'a' && ch <= 'z')
                    vk = ch - 'a' + 'A';
                else if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == ' ' || ch == 13 || ch == 8)
                    vk = ch;
                if (vk) {
                    keys[nkeys].t = t, keys[nkeys].kind = 1, keys[nkeys++].v = vk;
                }
                keys[nkeys].t = t, keys[nkeys].kind = 2, keys[nkeys++].v = ch;
                if (vk) {
                    keys[nkeys].t = t + 50, keys[nkeys].kind = 0, keys[nkeys++].v = vk;
                }
            }
        } else if (strcmp(argv[i], "--key") == 0 && i + 2 < argc && nkeys + 2 <= 512) {
            uint64_t t = at_ms(argv[i + 1]);
            uint32_t vk = (uint32_t)strtoul(argv[i + 2], NULL, 0);
            keys[nkeys].t = t, keys[nkeys].kind = 1, keys[nkeys++].v = vk;
            keys[nkeys].t = t + 50, keys[nkeys].kind = 0, keys[nkeys++].v = vk;
            i += 2;
        } else if (strcmp(argv[i], "--fonts") == 0 && i + 1 < argc) {
            fonts = argv[++i];
        } else if (strcmp(argv[i], "--drag") == 0 && i + 2 < argc) {
            uint64_t t = at_ms(argv[i + 1]);
            const char *q = argv[i + 2];
            int first = ndrags, x, y, used;
            while (ndrags < 4096 && sscanf(q, " %d,%d%n", &x, &y, &used) == 2) {
                drags[ndrags].t = t, drags[ndrags].kind = ndrags == first ? EM_LDOWN : EM_MOVE;
                drags[ndrags].x = x, drags[ndrags].y = y;
                ndrags++, t += 20, q += used;
            }
            if (ndrags > first && ndrags < 4096) {
                drags[ndrags] = drags[ndrags - 1];
                drags[ndrags].t = t, drags[ndrags].kind = EM_LUP;
                ndrags++;
            }
            i += 2;
        } else if (strcmp(argv[i], "--move") == 0 && i + 3 < argc && ndrags < 4096) {
            drags[ndrags].t = at_ms(argv[i + 1]), drags[ndrags].kind = EM_MOVE;
            drags[ndrags].x = atoi(argv[i + 2]), drags[ndrags].y = atoi(argv[i + 3]);
            ndrags++;
            i += 3;
        } else if (strcmp(argv[i], "--var") == 0 && i + 2 < argc && nvars < 4096) {
            vars[nvars].t = at_ms(argv[i + 1]), vars[nvars].spec = argv[i + 2];
            nvars++;
            i += 2;
        } else if (strcmp(argv[i], "--quit") == 0 && i + 1 < argc) {
            quit_at = atof(argv[++i]);
        } else if (strcmp(argv[i], "--only") == 0 && i + 2 < argc && nonly < 64) {
            only[nonly][0] = (uint64_t)(atof(argv[i + 1]) * 1000 + 0.5);
            only[nonly][1] = (uint64_t)(atof(argv[i + 2]) * 1000 + 0.5);
            nonly++;
            i += 2;
        } else if (strcmp(argv[i], "--goto") == 0 && i + 1 < argc) {
            start = argv[++i];
        } else if (!disc)
            disc = argv[i];
        else {
            fprintf(stderr, "wsm: unknown argument %s\n", argv[i]);
            return 2;
        }
    }
    if (!disc || !out) {
        fprintf(stderr, "usage: wsm --headless DISC --out DIR [--until S] [--every S] [--seed N] [--mouse X Y] [--rest X Y] [--click S X Y] [--type S TEXT] [--key S VK] [--wav FILE] [--save DIR] [--fonts DIR] [--goto PAGE] [--only S0 S1] [--quit S]...\n");
        return 2;
    }
    char err[256];
    Vfs *v = vfs_open(disc, err, sizeof err);
    if (!v) {
        fprintf(stderr, "wsm: %s\n", err);
        return 1;
    }
    char savedir[512] = "";
    if (save)
        snprintf(savedir, sizeof savedir, "%s/", save);
    FontDirs fd;
    font_dirs(&fd, fonts, NULL);
    EngineHost host = {&wav, wav_audio, NULL, on_log_headless, NULL, save ? savedir : NULL, fd.ptr, fd.n, on_print_headless};
    print_dir = out;
    Engine *e = engine_new(v, &host, seed, err, sizeof err);
    static uint8_t rgb[ENGINE_W * ENGINE_H * 3];
    int rc = 0;
    if (!e || engine_start_at(e, 0, start) != 0) {
        fprintf(stderr, "wsm: %s\n", e ? engine_error(e) : err);
        rc = 1;
    }
    uint64_t next_shot = (uint64_t)(every * 1000);
    if (!rc && mx >= 0 && rest)
        engine_pointer_at(e, mx, my); /* there, but not moved since the page opened */
    else if (!rc && mx >= 0)
        engine_mouse(e, EM_MOVE, mx, my, 0); /* where the pointer rests (Wine: screen centre) */
    for (uint64_t t = 0; !rc && t <= (uint64_t)(until * 1000 + 0.5); t += 10) {
        print_now = t;
        for (int c = 0; c < nclicks; c++) {
            uint64_t at = (uint64_t)(clicks[c][0] * 100 + 0.5) * 10;
            int x = (int)clicks[c][1], y = (int)clicks[c][2];
            if (t == at) {
                engine_mouse(e, EM_MOVE, x, y, t);
                engine_mouse(e, EM_LDOWN, x, y, t);
            } else if (t == at + 50) {
                engine_mouse(e, EM_LUP, x, y, t);
            }
        }
        for (int k = 0; k < ndrags; k++)
            if (drags[k].t == t) {
                if (drags[k].kind == EM_LDOWN)
                    engine_mouse(e, EM_MOVE, drags[k].x, drags[k].y, t);
                engine_mouse(e, drags[k].kind, drags[k].x, drags[k].y, t);
            }
        for (int k = 0; k < nkeys; k++)
            if (keys[k].t == t) {
                if (keys[k].kind == 2)
                    engine_char(e, (uint8_t)keys[k].v, t);
                else
                    engine_key(e, keys[k].kind, keys[k].v, t);
            }
        engine_update(e, t);
        for (int k = 0; k < nvars; k++)
            if (vars[k].t == t) {
                char val[256];
                if (engine_var_text(e, vars[k].spec, val, sizeof val))
                    printf("var %.2f %s %s\n", t / 1000.0, vars[k].spec, val);
                else
                    printf("var %.2f %s ?\n", t / 1000.0, vars[k].spec);
                fflush(stdout);
            }
        int keep = !nonly;
        for (int k = 0; k < nonly && !keep; k++)
            keep = t >= only[k][0] && t <= only[k][1];
        if (t >= next_shot && !keep)
            next_shot += (uint64_t)(every * 1000);
        else if (t >= next_shot) {
            char path[512];
            if ((uint64_t)(every * 1000) % 1000)
                snprintf(path, sizeof path, "%s/t-%06ums.bmp", out, (unsigned)t);
            else
                snprintf(path, sizeof path, "%s/t-%03us.bmp", out, (unsigned)(t / 1000));
            engine_render(e, rgb, ENGINE_W * 3);
            if (save_bmp(rgb, path) != 0) {
                fprintf(stderr, "wsm: cannot write %s\n", path);
                rc = 1;
            }
            printf("%6.2fs %s\n", (double)t / 1000, engine_page(e));
            next_shot += (uint64_t)(every * 1000);
        }
        if (quit_at >= 0 && t >= (uint64_t)(quit_at * 1000 + 0.5) && !engine_finished(e)) {
            engine_quit(e); /* the window is closed */
            printf("%6.2fs quit\n", (double)t / 1000);
            break;
        }
        if (engine_finished(e)) {
            if (engine_error(e)[0]) {
                fprintf(stderr, "wsm: Script code error: %s\n", engine_error(e));
                rc = 1;
            }
            engine_quit(e); /* Exit() or the error's message box: the program closes */
            printf("%6.2fs quit\n", (double)t / 1000);
            break;
        }
    }
    if (e) {
        EngineStats st = engine_stats(e);
        printf("pages %lu, handlers %lu, timer ticks %lu, unimplemented component calls %lu\n", st.page_changes,
               st.handlers, st.ticks, st.unimplemented_calls);
    }
    engine_free(e);
    wav_close(&wav);
    vfs_close(v);
    return rc;
}

/* Start-up failures in a box: a player started from a file manager has no console. */
static void fail_box(const char *msg)
{
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Wirtualna Szkoła – Matematyka", msg, NULL);
}

/* No DISC given: the first .iso next to the program (port addition, for the release packages). */
static int find_image(char *path, size_t n)
{
    const char *base = SDL_GetBasePath();
    int count = 0;
    char **list = base ? SDL_GlobDirectory(base, "*.iso", SDL_GLOB_CASEINSENSITIVE, &count) : NULL;
    int ok = 0;
    if (list && count > 0) {
        const char *best = list[0];
        for (int i = 1; i < count; i++)
            if (strcmp(list[i], best) < 0)
                best = list[i];
        snprintf(path, n, "%s%s", base, best);
        ok = 1;
    }
    SDL_free(list);
    return ok;
}

/* The image chosen last time (port addition): DISC.txt in the user data folder. */
static void remembered_image(char *path, size_t n, int save)
{
    char *pref = SDL_GetPrefPath("YDP", "WSMatem");
    if (!pref)
        return;
    char file[1200];
    snprintf(file, sizeof file, "%sdisc.txt", pref);
    SDL_free(pref);
    if (save) {
        SDL_SaveFile(file, path, strlen(path));
        return;
    }
    size_t len = 0;
    char *text = SDL_LoadFile(file, &len);
    path[0] = 0;
    if (text && len > 0 && len < n) {
        memcpy(path, text, len);
        path[len] = 0;
        path[strcspn(path, "\r\n")] = 0;
        SDL_PathInfo info;
        if (!SDL_GetPathInfo(path, &info))
            path[0] = 0; /* moved or deleted since */
    }
    SDL_free(text);
}

typedef struct {
    char path[1024];
    int done;
} Pick;

static void SDLCALL picked(void *ud, const char *const *files, int filter)
{
    (void)filter;
    Pick *p = ud;
    if (files && files[0])
        snprintf(p->path, sizeof p->path, "%s", files[0]);
    else if (!files)
        SDL_Log("file dialog: %s", SDL_GetError());
    p->done = 1;
}

/* No image given or found: an open-file dialog (port addition). Needs the video subsystem. */
static int ask_image(char *path, size_t n)
{
    static const SDL_DialogFileFilter filters[] = {{"Obraz płyty (*.iso)", "iso"}, {"Wszystkie pliki", "*"}};
    Pick p = {{0}, 0};
    SDL_ShowOpenFileDialog(picked, &p, NULL, filters, 2, SDL_GetUserFolder(SDL_FOLDER_HOME), false);
    while (!p.done) {
        SDL_Event ev;
        if (SDL_WaitEventTimeout(&ev, 100) && ev.type == SDL_EVENT_QUIT)
            break;
    }
    if (!p.path[0])
        return 0;
    snprintf(path, n, "%s", p.path);
    return 1;
}

SDL_AppResult SDL_AppInit(void **state, int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "--headless") == 0) {
        int rc = headless(argc, argv);
        return rc == 0 ? SDL_APP_SUCCESS : SDL_APP_FAILURE;
    }
    const char *disc = NULL, *fonts = NULL;
    int fullscreen = 0, scale = -1;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--fonts") == 0 && i + 1 < argc)
            fonts = argv[++i];
        else if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
            const char *name = argv[++i];
            scale = scale_of(name);
            if (scale < 0 || strlen(name) != strlen(SCALE_NAMES[scale])) {
                SDL_Log("--scale: pixelart, nearest, linear or integer, not \"%s\"", name);
                return SDL_APP_FAILURE;
            }
        }
        else if (strcmp(argv[i], "--fullscreen") == 0)
            fullscreen = 1;
        else if (!disc)
            disc = argv[i];
        else
            disc = NULL, i = argc;
    }
    App *a = SDL_calloc(1, sizeof *a);
    if (!a)
        return SDL_APP_FAILURE;
    *state = a;
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        SDL_Log("SDL_Init: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }
    /* No DISC argument: an .iso next to the program, else the image chosen last time, else a dialog */
    char found[1024];
    int chosen = 0;
    if (!disc && argc <= 1 && find_image(found, sizeof found))
        disc = found;
    if (!disc && argc <= 1) {
        remembered_image(found, sizeof found, 0);
        if (found[0])
            disc = found;
        else if (ask_image(found, sizeof found))
            disc = found, chosen = 1;
    }
    if (!disc) {
        SDL_Log("usage: wsm [--fonts DIR] [--fullscreen] [--scale pixelart|nearest|linear|integer] DISC | wsm --headless DISC --out DIR [--until S] [--every S] [--click S X Y]...");
        fail_box("Podaj obraz płyty „Wirtualna Szkoła – Matematyka” (plik .iso albo katalog z zawartością płyty):\n"
                 "  wsm YDP_WS_MAT.iso\n"
                 "albo umieść plik .iso obok programu.");
        return SDL_APP_FAILURE;
    }
    char err[256];
    a->vfs = vfs_open(disc, err, sizeof err);
    if (!a->vfs && disc == found && !chosen && ask_image(found, sizeof found)) /* remembered, gone bad */
        a->vfs = vfs_open(disc, err, sizeof err), chosen = 1;
    if (a->vfs && chosen)
        remembered_image(found, sizeof found, 1);
    if (!a->vfs) {
        SDL_Log("%s", err);
        char msg[1400];
        snprintf(msg, sizeof msg, "Nie można otworzyć obrazu płyty:\n%s\n\n%s", disc, err);
        fail_box(msg);
        return SDL_APP_FAILURE;
    }
    if (!SDL_CreateWindowAndRenderer("Wirtualna Szkoła – Matematyka", ENGINE_W, ENGINE_H, SDL_WINDOW_RESIZABLE,
                                     &a->win, &a->ren)) {
        SDL_Log("window: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }
    SDL_Surface *icon = SDL_CreateSurfaceFrom(48, 48, SDL_PIXELFORMAT_RGBA32, (void *)wsm_icon_rgba, 48 * 4);
    if (icon) { /* the port's own icon (tools/make_icon.py) */
        SDL_SetWindowIcon(a->win, icon);
        SDL_DestroySurface(icon);
    }
    if (fullscreen)
        SDL_SetWindowFullscreen(a->win, true);
    a->tex = SDL_CreateTexture(a->ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, ENGINE_W, ENGINE_H);
    a->spec = (SDL_AudioSpec){SDL_AUDIO_S16LE, 1, 22050};
    a->audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &a->spec, NULL, NULL);
    if (a->audio)
        SDL_ResumeAudioStreamDevice(a->audio);
    else
        SDL_Log("no sound: %s", SDL_GetError());
    char *pref = SDL_GetPrefPath("YDP", "WSMatem"); /* user data (CVarStorage files) */
    FontDirs fd;
    font_dirs(&fd, fonts, pref);
    snprintf(a->pref, sizeof a->pref, "%s", pref ? pref : "");
    remembered_scale(a, 0);
    if (scale >= 0) {
        a->scale = scale;
        remembered_scale(a, 1);
    }
    apply_scale(a);
    EngineHost host = {a, on_audio, on_audio_clear, on_log, NULL, pref, fd.ptr, fd.n, on_print};
    /* srand(time(NULL)) as the original's script object does [WSMatem.exe 0x40fd45] */
    a->eng = engine_new(a->vfs, &host, (uint32_t)time(NULL), err, sizeof err);
    if (!a->eng) {
        SDL_Log("%s", err);
        return SDL_APP_FAILURE;
    }
    SDL_free(pref);
    SDL_StartTextInput(a->win); /* WM_CHAR for the edit boxes */
    engine_start(a->eng, SDL_GetTicks());
    a->sys_cursor = 1;
    return SDL_APP_CONTINUE;
}

static void mouse_pos(App *a, float wx, float wy, int *x, int *y)
{
    float lx = wx, ly = wy;
    SDL_RenderCoordinatesFromWindow(a->ren, wx, wy, &lx, &ly);
    *x = (int)lx;
    *y = (int)ly;
}

SDL_AppResult SDL_AppEvent(void *state, SDL_Event *ev)
{
    App *a = state;
    uint64_t now = SDL_GetTicks();
    int x, y;
    switch (ev->type) {
    case SDL_EVENT_QUIT:
        return SDL_APP_SUCCESS;
    case SDL_EVENT_MOUSE_MOTION:
        mouse_pos(a, ev->motion.x, ev->motion.y, &x, &y);
        engine_mouse(a->eng, EM_MOVE, x, y, now);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        int down = ev->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
        mouse_pos(a, ev->button.x, ev->button.y, &x, &y);
        int kind = -1;
        if (ev->button.button == SDL_BUTTON_LEFT)
            kind = down ? (ev->button.clicks == 2 ? EM_LDBLCLK : EM_LDOWN) : EM_LUP;
        else if (ev->button.button == SDL_BUTTON_RIGHT)
            kind = down ? EM_RDOWN : EM_RUP;
        if (kind >= 0)
            engine_mouse(a->eng, kind, x, y, now);
        break;
    }
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        SDL_Keycode k = ev->key.key;
        int enter = k == SDLK_RETURN || k == SDLK_KP_ENTER;
        if (ev->type == SDL_EVENT_KEY_DOWN && (k == SDLK_F11 || (enter && (ev->key.mod & SDL_KMOD_ALT)))) {
            /* fullscreen toggle (port addition): neither the key nor its release reaches the page */
            if (!ev->key.repeat)
                SDL_SetWindowFullscreen(a->win, !(SDL_GetWindowFlags(a->win) & SDL_WINDOW_FULLSCREEN));
            a->swallow = k;
            break;
        }
        if (ev->type == SDL_EVENT_KEY_DOWN && k == SDLK_F10) {
            /* next scaling mode (port addition): the key and its release stay away from the page */
            if (!ev->key.repeat) {
                a->scale = (a->scale + 1) % SCALE_COUNT;
                apply_scale(a);
                remembered_scale(a, 1);
                SDL_Log("scale: %s", SCALE_NAMES[a->scale]);
            }
            a->swallow = k;
            break;
        }
        if (ev->type == SDL_EVENT_KEY_UP && a->swallow && k == a->swallow) {
            a->swallow = 0;
            break;
        }
        uint32_t vk = vk_of(ev->key.key);
        if (vk)
            engine_key(a->eng, ev->type == SDL_EVENT_KEY_DOWN, vk, now);
        if (ev->type == SDL_EVENT_KEY_DOWN && control_char(vk))
            engine_char(a->eng, (uint8_t)control_char(vk), now);
        break;
    }
    case SDL_EVENT_TEXT_INPUT:
        send_text(a->eng, ev->text.text, now);
        break;
    default:
        break;
    }
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void *state)
{
    App *a = state;
    engine_update(a->eng, SDL_GetTicks());
    if (engine_finished(a->eng)) {
        if (engine_error(a->eng)[0])
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Script code error", engine_error(a->eng), a->win);
        return SDL_APP_SUCCESS;
    }
    int sys = engine_system_cursor(a->eng);
    if (sys != a->sys_cursor) {
        if (sys)
            SDL_ShowCursor();
        else
            SDL_HideCursor();
        a->sys_cursor = sys;
    }
    engine_render(a->eng, a->rgb, ENGINE_W * 3);
    SDL_UpdateTexture(a->tex, NULL, a->rgb, ENGINE_W * 3);
    SDL_SetRenderDrawColor(a->ren, 0, 0, 0, 255);
    SDL_RenderClear(a->ren);
    SDL_RenderTexture(a->ren, a->tex, NULL, NULL);
    SDL_RenderPresent(a->ren);
    SDL_Delay(5);
    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void *state, SDL_AppResult result)
{
    (void)result;
    App *a = state;
    if (!a)
        return;
    engine_quit(a->eng); /* window closed or Exit(): the close page saves the player's data */
    engine_free(a->eng);
    if (a->audio)
        SDL_DestroyAudioStream(a->audio);
    vfs_close(a->vfs);
    SDL_free(a);
}
