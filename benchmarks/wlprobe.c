/* Sends input to, and timestamps the frames of, a wlroots compositor.
 *
 * Every frame the compositor shows is copied with wlr-screencopy
 * (copy_with_damage, so nothing is polled) and reduced to one hash per
 * TILE x TILE pixels. Input is sent from the same process, so input and
 * frames share one clock (CLOCK_MONOTONIC).
 *
 * Commands on stdin, one JSON reply per line on stdout:
 *   keys <gap_ms> <token>...    token: a, G, ctrl+g, Return, text:word
 *   wheel <clicks> <gap_ms>     scroll down at the middle of the screen
 *   wait <t0_ns> <cgroup_dir> <quiet_ms> <timeout_ms> <out.ppm|-> <still_ms>
 *   shot <out.ppm>
 *   quit
 */
#define _GNU_SOURCE
#include "screencopy.h"
#include "virtual-keyboard.h"
#include "virtual-pointer.h"

#include <linux/input-event-codes.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#define TILE 20
#define MAX_TILES 8192
#define MS 1000000LL
#define DONE_FRACTION 0.995 /* tiles equal to the final image */
#define FIRST_FRACTION 0.005 /* tiles that differ from the image before */

typedef struct
{
    int64_t t;
    uint64_t *h;
} Frame;

static struct wl_display *dpy;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct wl_output *output;
static struct zwlr_screencopy_manager_v1 *scm;
static struct zwp_virtual_keyboard_manager_v1 *vkm;
static struct zwlr_virtual_pointer_manager_v1 *vpm;
static struct zwp_virtual_keyboard_v1 *kbd;
static struct zwlr_virtual_pointer_v1 *ptr;
static struct xkb_keymap *keymap;

static struct wl_buffer *buf;
static uint8_t *px;
static uint32_t W, H, stride, fmt;
static bool yinv, copy_failed;
static int cols, rows;
static int cx0, cy0, cx1, cy1; /* measured region, in tiles */

static Frame *frames;
static int nframes, capframes;

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void die(const char *m)
{
    fprintf(stderr, "wlprobe: %s\n", m);
    exit(1);
}

/* ---- capture ---- */

static void request_frame(void);

static void f_buffer(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t format,
                     uint32_t w, uint32_t h, uint32_t s)
{
    (void)d; (void)f;
    if (buf)
        return;
    W = w, H = h, stride = s, fmt = format;
    cols = W / TILE, rows = H / TILE;
    if (cols * rows > MAX_TILES)
        die("screen too large");
    int fd = memfd_create("probe", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)s * h) < 0)
        die("memfd");
    px = mmap(NULL, (size_t)s * h, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, s * h);
    buf = wl_shm_pool_create_buffer(pool, 0, w, h, s, format);
    wl_shm_pool_destroy(pool);
    close(fd);
}
static void f_flags(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t flags)
{
    (void)d; (void)f;
    yinv = flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT;
}
static void f_ready(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t hi, uint32_t lo,
                    uint32_t ns)
{
    (void)d;
    int64_t t = ((((int64_t)hi) << 32) | lo) * 1000000000LL + ns;
    zwlr_screencopy_frame_v1_destroy(f);

    uint64_t *h = malloc(sizeof(uint64_t) * cols * rows);
    for (int i = 0; i < cols * rows; i++)
        h[i] = 1469598103934665603ULL;
    for (uint32_t y = 0; y < (uint32_t)rows * TILE; y++)
    {
        const uint8_t *row = px + (size_t)stride * (yinv ? H - 1 - y : y);
        uint64_t *hr = h + (y / TILE) * cols;
        for (int c = 0; c < cols; c++)
        {
            const uint8_t *p = row + (size_t)c * TILE * 4;
            uint64_t v, a = hr[c];
            for (int k = 0; k < TILE * 4; k += 8)
            {
                memcpy(&v, p + k, 8);
                a = (a ^ (v & 0x00ffffff00ffffffULL)) * 1099511628211ULL;
                a ^= a >> 29;
            }
            hr[c] = a;
        }
    }
    if (nframes && !memcmp(frames[nframes - 1].h, h, sizeof(uint64_t) * cols * rows))
        free(h);
    else
    {
        if (nframes == capframes)
            frames = realloc(frames, sizeof(Frame) * (capframes = capframes ? capframes * 2 : 256));
        frames[nframes++] = (Frame){t, h};
    }
    request_frame();
}
static void f_failed(void *d, struct zwlr_screencopy_frame_v1 *f)
{
    (void)d;
    zwlr_screencopy_frame_v1_destroy(f);
    copy_failed = true;
}
static void f_damage(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t x, uint32_t y,
                     uint32_t w, uint32_t h)
{
    (void)d; (void)f; (void)x; (void)y; (void)w; (void)h;
}
static void f_dmabuf(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t a, uint32_t b,
                     uint32_t c)
{
    (void)d; (void)f; (void)a; (void)b; (void)c;
}
static void f_done(void *d, struct zwlr_screencopy_frame_v1 *f)
{
    (void)d;
    if (nframes)
        zwlr_screencopy_frame_v1_copy_with_damage(f, buf);
    else
        zwlr_screencopy_frame_v1_copy(f, buf);
}
static const struct zwlr_screencopy_frame_v1_listener fl
    = {.buffer = f_buffer, .flags = f_flags, .ready = f_ready, .failed = f_failed,
       .damage = f_damage, .linux_dmabuf = f_dmabuf, .buffer_done = f_done};

static void request_frame(void)
{
    struct zwlr_screencopy_frame_v1 *f
        = zwlr_screencopy_manager_v1_capture_output(scm, 0, output);
    zwlr_screencopy_frame_v1_add_listener(f, &fl, NULL);
}

/* Handle wayland events until `until` (ns). */
static void pump(int64_t until)
{
    for (;;)
    {
        while (wl_display_prepare_read(dpy) != 0)
            wl_display_dispatch_pending(dpy);
        wl_display_flush(dpy);
        int64_t left = until - now_ns();
        if (left < 0)
            left = 0;
        struct pollfd p = {wl_display_get_fd(dpy), POLLIN, 0};
        struct timespec ts = {left / 1000000000LL, left % 1000000000LL};
        int r = ppoll(&p, 1, &ts, NULL);
        if (r > 0)
            wl_display_read_events(dpy);
        else
            wl_display_cancel_read(dpy);
        if (wl_display_dispatch_pending(dpy) < 0)
            die("compositor went away");
        if (copy_failed)
        {
            copy_failed = false;
            request_frame();
        }
        if (now_ns() >= until)
            return;
    }
}

/* ---- input ---- */

static uint32_t ms32(void) { return (uint32_t)(now_ns() / MS); }

static bool find_key(xkb_keysym_t sym, uint32_t *code, bool *shift)
{
    for (int level = 0; level < 2; level++)
        for (xkb_keycode_t k = xkb_keymap_min_keycode(keymap);
             k <= xkb_keymap_max_keycode(keymap); k++)
        {
            const xkb_keysym_t *s;
            int n = xkb_keymap_key_get_syms_by_level(keymap, k, 0, level, &s);
            if (n == 1 && s[0] == sym)
            {
                *code = k - 8;
                *shift = level == 1;
                return true;
            }
        }
    return false;
}

static int64_t press(xkb_keysym_t sym, uint32_t mods)
{
    uint32_t code;
    bool shift;
    if (!find_key(sym, &code, &shift))
    {
        fprintf(stderr, "wlprobe: no key for keysym %x\n", sym);
        return now_ns();
    }
    if (shift)
        mods |= 1;
    /* the modifier keys are pressed too: some toolkits track them by key */
    static const struct { uint32_t bit, key; } M[]
        = {{1, KEY_LEFTSHIFT}, {4, KEY_LEFTCTRL}, {8, KEY_LEFTALT}};
    uint32_t held = 0;
    for (int i = 0; i < 3; i++)
        if (mods & M[i].bit)
        {
            zwp_virtual_keyboard_v1_key(kbd, ms32(), M[i].key, 1);
            held |= M[i].bit;
            zwp_virtual_keyboard_v1_modifiers(kbd, held, 0, 0, 0);
        }
    int64_t t = now_ns();
    zwp_virtual_keyboard_v1_key(kbd, ms32(), code, 1);
    zwp_virtual_keyboard_v1_key(kbd, ms32(), code, 0);
    for (int i = 2; i >= 0; i--)
        if (mods & M[i].bit)
        {
            zwp_virtual_keyboard_v1_key(kbd, ms32(), M[i].key, 0);
            held &= ~M[i].bit;
            zwp_virtual_keyboard_v1_modifiers(kbd, held, 0, 0, 0);
        }
    wl_display_flush(dpy);
    return t;
}

static int64_t cmd_keys(char *args)
{
    char *save, *tok = strtok_r(args, " ", &save);
    int64_t gap = tok ? atoi(tok) * MS : 0, t = now_ns(), mark = 0;
    bool first = true;
    while ((tok = strtok_r(NULL, " ", &save)))
    {
        if (!strncmp(tok, "text:", 5))
        {
            for (const char *c = tok + 5; *c; c++)
            {
                if (!first)
                    pump(now_ns() + gap);
                first = false;
                t = press(xkb_utf32_to_keysym((unsigned char)*c), 0);
            }
            continue;
        }
        if (!strcmp(tok, "mark")) /* time from the key before this, not the last */
        {
            mark = t;
            continue;
        }
        if (!strncmp(tok, "sleep:", 6))
        {
            pump(now_ns() + atoi(tok + 6) * MS);
            first = true;
            continue;
        }
        uint32_t mods = 0;
        for (;;)
        {
            if (!strncmp(tok, "ctrl+", 5)) mods |= 4, tok += 5;
            else if (!strncmp(tok, "shift+", 6)) mods |= 1, tok += 6;
            else if (!strncmp(tok, "alt+", 4)) mods |= 8, tok += 4;
            else break;
        }
        if (!first)
            pump(now_ns() + gap);
        first = false;
        t = press(xkb_keysym_from_name(tok, XKB_KEYSYM_NO_FLAGS), mods);
    }
    return mark ? mark : t;
}

static int64_t cmd_wheel(int n, int gap)
{
    /* Nudge the pointer first: some toolkits lose track of it when a dialog
     * closes, until it moves again. */
    zwlr_virtual_pointer_v1_motion_absolute(ptr, ms32(), W / 2 + 2, H / 2 + 2, W, H);
    zwlr_virtual_pointer_v1_frame(ptr);
    pump(now_ns() + 50 * MS);
    zwlr_virtual_pointer_v1_motion_absolute(ptr, ms32(), W / 2, H / 2, W, H);
    zwlr_virtual_pointer_v1_frame(ptr);
    pump(now_ns() + 50 * MS);
    int64_t t = now_ns();
    for (int i = 0; i < n; i++)
    {
        if (i)
            pump(now_ns() + gap * MS);
        t = now_ns();
        zwlr_virtual_pointer_v1_axis_source(ptr, WL_POINTER_AXIS_SOURCE_WHEEL);
        zwlr_virtual_pointer_v1_axis_discrete(ptr, ms32(), WL_POINTER_AXIS_VERTICAL_SCROLL,
                                              wl_fixed_from_int(15), 1);
        zwlr_virtual_pointer_v1_frame(ptr);
        wl_display_flush(dpy);
    }
    return t;
}

/* ---- analysis ---- */

static double same(const uint64_t *a, const uint64_t *b)
{
    int eq = 0, n = 0;
    for (int y = cy0; y < cy1; y++)
        for (int x = cx0; x < cx1; x++, n++)
            eq += a[y * cols + x] == b[y * cols + x];
    return (double)eq / n;
}

static int64_t cg_cpu_us(const char *cg)
{
    char p[1024];
    snprintf(p, sizeof p, "%s/cpu.stat", cg);
    FILE *f = fopen(p, "r");
    long long v = -1;
    if (f)
    {
        if (fscanf(f, "usage_usec %lld", &v) != 1)
            v = -1;
        fclose(f);
    }
    return v;
}

static void write_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    bool bgr = fmt == WL_SHM_FORMAT_XBGR8888 || fmt == WL_SHM_FORMAT_ABGR8888;
    fprintf(f, "P6\n%u %u\n255\n", W, H);
    uint8_t *line = malloc(W * 3);
    for (uint32_t y = 0; y < H; y++)
    {
        const uint8_t *p = px + (size_t)stride * (yinv ? H - 1 - y : y);
        for (uint32_t x = 0; x < W; x++, p += 4)
        {
            line[x * 3] = bgr ? p[0] : p[2];
            line[x * 3 + 1] = p[1];
            line[x * 3 + 2] = bgr ? p[2] : p[0];
        }
        fwrite(line, 3, W, f);
    }
    free(line);
    fclose(f);
}

/* Wait until the measured region has been still for `quiet` ms while the
 * viewer used (almost) no CPU, so a slow render that shows nothing is not
 * mistaken for a finished one. If the picture changed and then stayed still
 * for `still` ms, stop even though the viewer is busy (0: never). */
static void cmd_wait(int64_t t0, const char *cg, int quiet, int timeout, const char *out,
                     int still)
{
    int64_t start = now_ns(), last_change = t0;
    int64_t cpu0 = cg_cpu_us(cg), win_t = start, win_cpu = cpu0;
    bool busy = true, timed_out = false, died = false;
    int seen = 0;
    bool any = false;

    for (;;)
    {
        pump(now_ns() + 10 * MS);
        for (; seen < nframes; seen++)
            if (frames[seen].t > t0 && seen && same(frames[seen].h, frames[seen - 1].h) < 1.0)
                last_change = frames[seen].t, any = true;
        int64_t n = now_ns(), c = cg_cpu_us(cg);
        if (c < 0)
        {
            died = true;
            break;
        }
        if (n - win_t >= 500 * MS)
        {
            busy = (c - win_cpu) * 1000.0 / (n - win_t) > 0.10;
            win_t = n, win_cpu = c;
        }
        if (!busy && n - last_change > quiet * MS && n - start > quiet * MS)
            break;
        if (busy && any && still && n - last_change > still * MS)
            break;
        if (n - t0 > timeout * MS)
        {
            timed_out = true;
            break;
        }
    }

    int base = -1;
    for (int i = 0; i < nframes; i++)
        if (frames[i].t <= t0)
            base = i;
    const Frame *fin = nframes ? &frames[nframes - 1] : NULL;
    int first = -1, done = -1, exact = -1;
    for (int i = base + 1; i < nframes; i++)
        if (first < 0 && base >= 0 && same(frames[i].h, frames[base].h) < 1 - FIRST_FRACTION)
            first = i;
    for (int i = nframes - 1; i > base && i >= 0; i--)
    {
        double s = same(frames[i].h, fin->h);
        if (s >= DONE_FRACTION && (done < 0 || done == i + 1))
            done = i;
        if (s == 1.0 && (exact < 0 || exact == i + 1))
            exact = i;
    }
    double changed = base >= 0 && fin ? 1 - same(fin->h, frames[base].h) : 0;

#define REL(i) ((i) < 0 ? -1.0 : (frames[i].t - t0) / 1e6)
    printf("{\"first_ms\":%.3f,\"done_ms\":%.3f,\"exact_ms\":%.3f,\"changed\":%.4f,"
           "\"timed_out\":%s,\"died\":%s,\"busy_at_end\":%s,\"cpu_ms\":%.1f,\"frames\":[",
           REL(first), REL(done), REL(exact), changed, timed_out ? "true" : "false",
           died ? "true" : "false", busy ? "true" : "false",
           cpu0 < 0 ? -1.0 : (cg_cpu_us(cg) - cpu0) / 1000.0);
    bool comma = false;
    for (int i = base + 1; i < nframes; i++)
    {
        printf("%s[%.1f,%.4f]", comma ? "," : "", REL(i), same(frames[i].h, fin->h));
        comma = true;
    }
    if (strcmp(out, "-"))
        write_ppm(out); /* before the reply, which says the file is there */
    printf("]}\n");

    /* keep only the newest frame: it is the "before" of the next action */
    for (int i = 0; i < nframes - 1; i++)
        free(frames[i].h);
    if (nframes)
        frames[0] = frames[nframes - 1], nframes = 1;
}

/* ---- setup ---- */

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *i, uint32_t v)
{
    (void)d;
    if (!strcmp(i, "wl_shm")) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(i, "wl_seat") && !seat) seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
    else if (!strcmp(i, "wl_output") && !output) output = wl_registry_bind(r, name, &wl_output_interface, 1);
    else if (!strcmp(i, "zwlr_screencopy_manager_v1"))
        scm = wl_registry_bind(r, name, &zwlr_screencopy_manager_v1_interface, v < 3 ? v : 3);
    else if (!strcmp(i, "zwp_virtual_keyboard_manager_v1"))
        vkm = wl_registry_bind(r, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
    else if (!strcmp(i, "zwlr_virtual_pointer_manager_v1"))
        vpm = wl_registry_bind(r, name, &zwlr_virtual_pointer_manager_v1_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener rl = {reg_global, reg_remove};

int main(int argc, char **argv)
{
    if (argc != 5)
        die("usage: wlprobe x0 y0 x1 y1   (measured region, pixels)");
    cx0 = atoi(argv[1]) / TILE, cy0 = atoi(argv[2]) / TILE;
    cx1 = atoi(argv[3]) / TILE, cy1 = atoi(argv[4]) / TILE;
    setvbuf(stdout, NULL, _IOLBF, 0);

    dpy = wl_display_connect(NULL);
    if (!dpy)
        die("no display");
    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &rl, NULL);
    wl_display_roundtrip(dpy);
    if (!shm || !seat || !output || !scm || !vkm || !vpm)
        die("compositor lacks a needed protocol");

    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_rule_names names = {.rules = "evdev", .model = "pc105", .layout = "us"};
    keymap = xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
    char *ks = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    size_t kl = strlen(ks) + 1;
    int kfd = memfd_create("keymap", MFD_CLOEXEC);
    if (write(kfd, ks, kl) != (ssize_t)kl)
        die("keymap");
    kbd = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(vkm, seat);
    zwp_virtual_keyboard_v1_keymap(kbd, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, kfd, kl);
    ptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(vpm, seat);

    request_frame();
    while (!nframes)
        if (wl_display_dispatch(dpy) < 0)
            die("dispatch");
    printf("{\"ready\":true,\"width\":%u,\"height\":%u}\n", W, H);

    static char in[65536];
    size_t have = 0;
    for (;;)
    {
        char *nl;
        while (!(nl = memchr(in, '\n', have)))
        {
            pump(now_ns() + 2 * MS);
            struct pollfd p = {0, POLLIN, 0};
            if (poll(&p, 1, 0) > 0)
            {
                ssize_t r = read(0, in + have, sizeof in - have);
                if (r <= 0)
                    return 0;
                have += r;
            }
        }
        *nl = 0;
        char *line = strdup(in);
        have -= nl + 1 - in;
        memmove(in, nl + 1, have);

        if (!strncmp(line, "keys ", 5))
            printf("{\"t\":%lld}\n", (long long)cmd_keys(line + 5));
        else if (!strncmp(line, "wheel ", 6))
        {
            int n = 0, g = 0;
            sscanf(line + 6, "%d %d", &n, &g);
            printf("{\"t\":%lld}\n", (long long)cmd_wheel(n, g));
        }
        else if (!strncmp(line, "center", 6))
        {
            zwlr_virtual_pointer_v1_motion_absolute(ptr, ms32(), W / 2, H / 2, W, H);
            zwlr_virtual_pointer_v1_frame(ptr);
            printf("{}\n");
        }
        else if (!strncmp(line, "wait ", 5))
        {
            long long t0;
            char cg[1024], out[1024];
            int q, to, still;
            if (sscanf(line + 5, "%lld %1023s %d %d %1023s %d", &t0, cg, &q, &to, out, &still) == 6)
                cmd_wait(t0, cg, q, to, out, still);
            else
                printf("{\"error\":\"bad wait\"}\n");
        }
        else if (!strncmp(line, "shot ", 5))
        {
            write_ppm(line + 5);
            printf("{}\n");
        }
        else if (!strcmp(line, "quit"))
            return 0;
        else
            printf("{\"error\":\"unknown command\"}\n");
        free(line);
    }
}
