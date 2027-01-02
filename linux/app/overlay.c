// The surface the blur is shown on: a layer-shell surface over the whole output that takes no clicks and no keys and shows nothing
// itself (one transparent pixel, stretched), with the blur in a small subsurface that is moved about inside it.
#include "app.h"
#include "ext-idle-notify-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

typedef struct
{
    struct wl_output *o;
    struct zxdg_output_v1 *logical;
    uint32_t global;
    char name[32];
    int w, h, transform, scale;
    int mm, x, y, logicalW, logicalH;   // the longer side; place and size in the layout
    int64_t closed;
} Output;
typedef struct { int fd; uint8_t *map; size_t cap; struct wl_shm_pool *pool; struct wl_buffer *buf; int w, h, busy; } Slot;

static struct wl_display *dpy;
static struct wl_compositor *comp;
static struct wl_subcompositor *subcomp;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct wp_viewporter *porter;
static struct zwlr_layer_shell_v1 *shell;
static struct ext_idle_notifier_v1 *notifier;
static uint32_t notifierV;
static Output outputs[16];
static int idle, gtkShell;

static struct wl_buffer *clear;     // one transparent pixel
static Output *on;                  // where the surface is
static struct wl_surface *base, *blur;
static struct zwlr_layer_surface_v1 *layer;
static struct wl_subsurface *sub;
static struct wp_viewport *baseView, *blurView;
static int logicalW, logicalH, configured, shown;
static Slot slots[3], *drawingTo;
static Box place;                   // of drawingTo, in the output's pixels
static struct wl_callback *frames[3];   // shown, and not taken by the desktop yet
static struct wl_callback *first;   // the first frame of a blur, until the desktop has taken it
static int64_t shownAt, waitFrom;   // waitFrom: since when frames are waiting to be taken
static struct wl_callback *ping;    // a frame of the empty surface, to find out whether the desktop shows it
static int64_t takenAt, seenAt;     // the last frame taken; the last one that came soon after another

static int64_t Now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }

// ---- outputs, idle, registry ----

static void o_geometry(void *d, struct wl_output *w, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t s, const char *mk, const char *md, int32_t t)
{ (void)w; (void)x; (void)y; (void)s; (void)mk; (void)md; ((Output *)d)->transform = t; ((Output *)d)->mm = pw > ph ? pw : ph; }
static void o_mode(void *d, struct wl_output *w, uint32_t f, int32_t mw, int32_t mh, int32_t r)
{ (void)w; (void)r; if (f & WL_OUTPUT_MODE_CURRENT) { ((Output *)d)->w = mw; ((Output *)d)->h = mh; } }
static void o_done(void *d, struct wl_output *w) { (void)d; (void)w; }
static void o_scale(void *d, struct wl_output *w, int32_t s) { (void)w; ((Output *)d)->scale = s; }
static void o_name(void *d, struct wl_output *w, const char *n) { (void)w; snprintf(((Output *)d)->name, 32, "%s", n); }
static void o_desc(void *d, struct wl_output *w, const char *n) { (void)d; (void)w; (void)n; }
static const struct wl_output_listener outputL = { o_geometry, o_mode, o_done, o_scale, o_name, o_desc };

static struct zxdg_output_manager_v1 *logicals;
static void x_position(void *d, struct zxdg_output_v1 *l, int32_t x, int32_t y) { (void)l; ((Output *)d)->x = x; ((Output *)d)->y = y; }
static void x_size(void *d, struct zxdg_output_v1 *l, int32_t w, int32_t h) { (void)l; ((Output *)d)->logicalW = w; ((Output *)d)->logicalH = h; }
static void x_done(void *d, struct zxdg_output_v1 *l) { (void)d; (void)l; }
static const struct zxdg_output_v1_listener logicalL = { x_position, x_size, x_done, NULL, NULL };   // version 1 has no more
static void AskLogical(void)   // the outputs and this may be told in any order
{
    for (int k = 0; logicals && k < 16; k++)
        if (outputs[k].o && !outputs[k].logical)
        {
            outputs[k].logical = zxdg_output_manager_v1_get_xdg_output(logicals, outputs[k].o);
            zxdg_output_v1_add_listener(outputs[k].logical, &logicalL, &outputs[k]);
        }
}

static double RealScale(const Output *o)   // wl_output rounds 1.25 to 2
{
    int w = o->logicalW > o->logicalH ? o->logicalW : o->logicalH, px = o->w > o->h ? o->w : o->h;
    return w > 0 ? (double)px / w : o->scale > 0 ? o->scale : 1;
}

// The speeds are cm/s on the main monitor, the same hand speed on every screen. The pointer goes the same number of logical pixels
// everywhere, so another output needs the main one's pixels per cm, at its own scale. Without a believable size: 96 per inch at scale 1.
// Wayland doesn't tell which is the main one: the built-in one, else the one at 0,0, else the first.
double Ov_PxPerCm(const char *name)
{
    const Output *o = NULL, *best = NULL;
    int rank = -1;
    for (int k = 0; k < 16; k++)
    {
        const Output *c = &outputs[k];
        if (!c->o || c->w <= 0) continue;
        if (!strcmp(c->name, name)) o = c;
        int r = !strncmp(c->name, "eDP-", 4) || !strncmp(c->name, "LVDS-", 5) || !strncmp(c->name, "DSI-", 4) ? 2 : c->logicalW > 0 && !c->x && !c->y;
        if (r > rank) { rank = r; best = c; }
    }
    if (!o) return 0;
    int px = best->w > best->h ? best->w : best->h;
    double d = best->mm >= 150 && best->mm <= 2500 && px >= 320 ? px * 10.0 / best->mm : fmax(20, 96 * RealScale(best) / 2.54);
    return d * RealScale(o) / RealScale(best);
}

static void i_idled(void *d, struct ext_idle_notification_v1 *n) { (void)d; (void)n; idle = 1; }
static void Ping(void);
static void i_resumed(void *d, struct ext_idle_notification_v1 *n) { (void)d; (void)n; idle = 0; if (configured) Ping(); }
static const struct ext_idle_notification_v1_listener idleL = { i_idled, i_resumed };

static void r_global(void *d, struct wl_registry *r, uint32_t name, const char *i, uint32_t v)
{
    (void)d;
#define BIND(var, iface, max) if (!strcmp(i, iface.name)) { var = wl_registry_bind(r, name, &iface, v < max ? v : max); return; }
    BIND(comp, wl_compositor_interface, 4)
    BIND(subcomp, wl_subcompositor_interface, 1)
    BIND(shm, wl_shm_interface, 1)
    BIND(porter, wp_viewporter_interface, 1)
    BIND(shell, zwlr_layer_shell_v1_interface, 1)
    if (!strcmp(i, zxdg_output_manager_v1_interface.name)) { logicals = wl_registry_bind(r, name, &zxdg_output_manager_v1_interface, 1); AskLogical(); return; }
    if (!seat) BIND(seat, wl_seat_interface, 1)
    if (!strcmp(i, ext_idle_notifier_v1_interface.name)) notifierV = v < 2 ? v : 2;
    BIND(notifier, ext_idle_notifier_v1_interface, 2)
#undef BIND
    if (!strcmp(i, "gtk_shell1")) gtkShell = 1;
    Desk_Offers(i, name, v);
    if (!strcmp(i, wl_output_interface.name) && v >= 4)
        for (int k = 0; k < 16; k++)
            if (!outputs[k].o)
            {
                outputs[k].global = name;
                outputs[k].o = wl_registry_bind(r, name, &wl_output_interface, 4);
                wl_output_add_listener(outputs[k].o, &outputL, &outputs[k]);
                AskLogical();
                return;
            }
}

static void r_remove(void *d, struct wl_registry *r, uint32_t name)
{
    (void)d; (void)r;
    for (int k = 0; k < 16; k++)
        if (outputs[k].o && outputs[k].global == name)
        {
            if (on == &outputs[k]) Ov_Trim();
            if (outputs[k].logical) zxdg_output_v1_destroy(outputs[k].logical);
            wl_output_release(outputs[k].o);
            memset(&outputs[k], 0, sizeof outputs[k]);
        }
}
static const struct wl_registry_listener registryL = { r_global, r_remove };

// ---- buffers ----

static void b_release(void *d, struct wl_buffer *b) { (void)b; ((Slot *)d)->busy = 0; }
static const struct wl_buffer_listener bufferL = { b_release };

static void slot_free(Slot *s)
{
    if (s->buf) wl_buffer_destroy(s->buf);
    if (s->pool) wl_shm_pool_destroy(s->pool);
    if (s->map) munmap(s->map, s->cap);
    if (s->cap) close(s->fd);
    memset(s, 0, sizeof *s);
}

static int slot_size(Slot *s, int w, int h)
{
    size_t need = (size_t)w * h * 4;
    if (need > s->cap)
    {
        slot_free(s);
        int fd = memfd_create("cursormotionblur", MFD_CLOEXEC);
        if (fd < 0) return 0;
        size_t cap = need + need / 2;
        void *m = ftruncate(fd, (off_t)cap) ? MAP_FAILED : mmap(NULL, cap, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (m == MAP_FAILED) { close(fd); return 0; }
        s->fd = fd; s->map = m; s->cap = cap;
        s->pool = wl_shm_create_pool(shm, fd, (int32_t)cap);
    }
    if (s->buf && s->w == w && s->h == h) return 1;
    if (s->buf) wl_buffer_destroy(s->buf);
    s->buf = wl_shm_pool_create_buffer(s->pool, 0, w, h, w * 4, WL_SHM_FORMAT_ARGB8888);
    wl_buffer_add_listener(s->buf, &bufferL, s);
    s->w = w; s->h = h;
    return 1;
}

// ---- the surface ----

static void f_done(void *d, struct wl_callback *c, uint32_t t);
static const struct wl_callback_listener frameL = { f_done };

// Where the desktop can't be asked whether the screen is locked, the frames tell: those of a surface that isn't shown are not
// taken, or only one a second (niri, COSMIC). So two in a row are waited for when a movement starts, before the cursor may go.
static void Ping(void)
{
    if (ping || Desk_TellsLock() || Now() - seenAt < 300) return;
    ping = wl_surface_frame(base);
    wl_callback_add_listener(ping, &frameL, &ping);
    wl_surface_commit(base);
}

static void f_done(void *d, struct wl_callback *c, uint32_t t)
{
    static uint32_t frame;
    wl_callback_destroy(c);
    *(struct wl_callback **)d = NULL;
    waitFrom = Now();
    if (t != frame)   // several surfaces taken in one frame are one
    {
        if (waitFrom - takenAt < 200) seenAt = waitFrom;
        takenAt = waitFrom;
        frame = t;
    }
    if (d == &ping) Ping();
}

static void l_configure(void *d, struct zwlr_layer_surface_v1 *l, uint32_t serial, uint32_t w, uint32_t h)
{
    (void)d;
    zwlr_layer_surface_v1_ack_configure(l, serial);
    if (!w || !h) return;
    logicalW = (int)w; logicalH = (int)h;
    wp_viewport_set_destination(baseView, logicalW, logicalH);
    wl_surface_attach(base, clear, 0, 0);
    wl_surface_damage_buffer(base, 0, 0, 1, 1);
    wl_surface_commit(base);
    configured = 1;
    Ping();
}
static void l_closed(void *d, struct zwlr_layer_surface_v1 *l) { (void)d; (void)l; on->closed = Now(); Ov_Trim(); }
static const struct zwlr_layer_surface_v1_listener layerL = { l_configure, l_closed };

double Ov_Scale(const char *name)
{
    if (configured && !strcmp(on->name, name)) return (double)on->w / logicalW;
    for (int k = 0; k < 16; k++) if (outputs[k].o && !strcmp(outputs[k].name, name) && outputs[k].scale > 0) return outputs[k].scale;
    return 1;
}

int Ov_Up(void) { return layer != NULL; }

int Ov_Ready(const char *name)
{
    Output *o = NULL;
    for (int k = 0; k < 16; k++) if (outputs[k].o && !strcmp(outputs[k].name, name)) o = &outputs[k];
    if (!o || o->transform || o->w <= 0) return 0;   // shortcut: no blur on rotated screens until one could be tried
    if (layer && on == o) { if (configured) Ping(); return configured; }
    if (o->closed && Now() - o->closed < 1000) return 0;   // the desktop doesn't want it there: don't ask on every frame
    Ov_Trim();
    Desk_LayerRule();
    on = o;
    base = wl_compositor_create_surface(comp);
    blur = wl_compositor_create_surface(comp);
    struct wl_region *none = wl_compositor_create_region(comp);
    wl_surface_set_input_region(base, none);
    wl_surface_set_input_region(blur, none);
    wl_region_destroy(none);
    baseView = wp_viewporter_get_viewport(porter, base);
    blurView = wp_viewporter_get_viewport(porter, blur);
    sub = wl_subcompositor_get_subsurface(subcomp, blur, base);
    if (Desk_MovesAlone()) wl_subsurface_set_desync(sub);
    layer = zwlr_layer_shell_v1_get_layer_surface(shell, base, o->o, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, Desk_LayerName());
    zwlr_layer_surface_v1_add_listener(layer, &layerL, NULL);
    zwlr_layer_surface_v1_set_anchor(layer, 15);
    zwlr_layer_surface_v1_set_exclusive_zone(layer, -1);
    wl_surface_commit(base);
    return 0;
}

void Ov_Trim(void)
{
    if (!layer) return;
    for (int i = 0; i < 3; i++) if (frames[i]) { wl_callback_destroy(frames[i]); frames[i] = NULL; }
    if (ping) wl_callback_destroy(ping);
    if (first) wl_callback_destroy(first);
    ping = first = NULL;
    wp_viewport_destroy(blurView);
    wp_viewport_destroy(baseView);
    wl_subsurface_destroy(sub);
    wl_surface_destroy(blur);
    zwlr_layer_surface_v1_destroy(layer);
    wl_surface_destroy(base);
    layer = NULL; on = NULL; drawingTo = NULL;
    configured = shown = 0;
    for (int i = 0; i < 3; i++) slot_free(&slots[i]);
}

// The smallest number of logical pixels that is a whole number of real ones at this scale (1.25: 4 are 5).
static int Grid(double scale, int *real)
{
    for (int k = 1; k <= 64; k++)
        if (fabs(k * scale - lround(k * scale)) < 0.002) { *real = (int)lround(k * scale); return k; }
    *real = (int)lround(scale) > 0 ? (int)lround(scale) : 1;
    return 1;
}

uint32_t *Ov_Begin(const Box *want, Box *got, int *stride)
{
    if (!configured) return NULL;
    int real;
    Grid((double)on->w / logicalW, &real);
    int step = real * ((63 + real) / real);   // sizes in steps, so that a buffer fits the next frame too
    int x0 = want->x < 0 ? 0 : want->x / real * real, y0 = want->y < 0 ? 0 : want->y / real * real;
    int x1 = want->x + want->w, y1 = want->y + want->h;
    if (x1 <= 0 || y1 <= 0 || x0 >= on->w || y0 >= on->h) return NULL;
    x1 = x0 + (x1 - x0 + step - 1) / step * step;
    y1 = y0 + (y1 - y0 + step - 1) / step * step;
    if (x1 > on->w) x1 = on->w;
    if (y1 > on->h) y1 = on->h;
    int w = x1 - x0, h = y1 - y0;
    Slot *s = NULL;
    for (int i = 0; i < 3; i++) if (!slots[i].busy && (!s || (slots[i].w == w && slots[i].h == h))) s = &slots[i];
    if (!s || !slot_size(s, w, h)) return NULL;
    memset(s->map, 0, (size_t)w * h * 4);
    drawingTo = s;
    place = *got = (Box){ x0, y0, w, h };
    *stride = w;
    return (uint32_t *)s->map;
}

static void Put(struct wl_buffer *b, int x, int y, int w, int h)   // logical position and size
{
    if (!frames[0] && !frames[1] && !frames[2]) waitFrom = Now();
    wl_surface_attach(blur, b, 0, 0);
    wl_surface_damage_buffer(blur, 0, 0, INT32_MAX, INT32_MAX);
    wp_viewport_set_destination(blurView, w < 1 ? 1 : w, h < 1 ? 1 : h);
    wl_subsurface_set_position(sub, x, y);
    for (int i = 0; i < 3; i++)
        if (!frames[i]) { frames[i] = wl_surface_frame(blur); wl_callback_add_listener(frames[i], &frameL, &frames[i]); break; }
    wl_surface_commit(blur);
    if (!Desk_MovesAlone()) wl_surface_commit(base);   // the picture and its place change together now
}

void Ov_Show(void)
{
    if (!configured || !drawingTo) return;
    double sx = (double)on->w / logicalW, sy = (double)on->h / logicalH;
    drawingTo->busy = 1;
    if (!shown) { first = wl_surface_frame(blur); wl_callback_add_listener(first, &frameL, &first); }
    int x = (int)lround(place.x / sx), y = (int)lround(place.y / sy);
    Put(drawingTo->buf, x, y, (int)lround((place.x + place.w) / sx) - x, (int)lround((place.y + place.h) / sy) - y);
    drawingTo = NULL;
    shownAt = Now();
    shown = 1;
}

void Ov_Hide(void)
{
    if (!shown) return;
    shown = 0;
    if (first) wl_callback_destroy(first);
    first = NULL;
    if (configured) Put(clear, 0, 0, 1, 1);
}

// A few frames may be on their way: waiting for the screen, for the desktop. Waiting for each would halve the frame rate.
int Ov_FrameDue(void)
{
    int n = 0;
    for (int i = 0; i < 3; i++) n += frames[i] != NULL;
    return n < 3 || Now() - shownAt > 50;
}

int Ov_Seen(void) { return shown && !first; }

void Ov_Forget(void) { seenAt = takenAt = 0; }

int Ov_Unseen(void)
{
    if (!Desk_TellsLock() && Now() - seenAt > 500) return 1;
    for (int i = 0; i < 3; i++) if (!frames[i]) return 0;
    return Now() - waitFrom > 100;
}

int Ov_Idle(void) { return idle ? 1 : notifierV < 2 ? -1 : 0; }   // version 1 stays silent while an app keeps the screen on

// ---- connection ----

int Ov_Open(char *err, int n)
{
    dpy = wl_display_connect(NULL);
    if (!dpy) { snprintf(err, n, "No Wayland desktop is running."); return -1; }
    struct wl_registry *r = wl_display_get_registry(dpy);
    wl_registry_add_listener(r, &registryL, NULL);
    wl_display_roundtrip(dpy);
    if (!shell && gtkShell)
    {
        snprintf(err, n, "GNOME doesn't let programs draw over the screen. Use the CursorMotionBlur extension for GNOME instead.");
        return 0;
    }
    if (!comp || !subcomp || !shm || !porter || !shell || !notifier || !seat)
    {
        snprintf(err, n, "This desktop lacks something CursorMotionBlur needs (%s).",
                 !shell ? "wlr-layer-shell" : !notifier ? "ext-idle-notify" : !porter ? "viewporter" : "a basic Wayland interface");
        return 0;
    }
    struct ext_idle_notification_v1 *in = notifierV >= 2 ? ext_idle_notifier_v1_get_input_idle_notification(notifier, 50, seat)
                                                         : ext_idle_notifier_v1_get_idle_notification(notifier, 50, seat);
    ext_idle_notification_v1_add_listener(in, &idleL, NULL);
    int fd = memfd_create("cursormotionblur", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, 4)) { snprintf(err, n, "Out of memory."); return 0; }
    struct wl_shm_pool *p = wl_shm_create_pool(shm, fd, 4);
    clear = wl_shm_pool_create_buffer(p, 0, 1, 1, 4, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(p);
    close(fd);
    wl_display_roundtrip(dpy);
    return 1;
}

int Ov_Wait(int timeoutMs, const int *fds, int n)
{
    struct pollfd p[9] = { { wl_display_get_fd(dpy), POLLIN, 0 } };
    for (int i = 0; i < n; i++) p[i + 1] = (struct pollfd){ fds[i], POLLIN, 0 };
    if (wl_display_prepare_read(dpy))   // some are waiting already
    {
        if (wl_display_dispatch_pending(dpy) < 0) return -1;
        timeoutMs = 0;
        if (wl_display_prepare_read(dpy)) return 0;
    }
    if (wl_display_flush(dpy) < 0)
    {
        if (errno != EAGAIN) { wl_display_cancel_read(dpy); return -1; }
        p[0].events |= POLLOUT;
    }
    int r = poll(p, n + 1, timeoutMs);
    if (r > 0 && p[0].revents & (POLLIN | POLLERR | POLLHUP)) { if (wl_display_read_events(dpy) < 0) return -1; }
    else wl_display_cancel_read(dpy);
    if (wl_display_dispatch_pending(dpy) < 0) return -1;
    int bits = 0;
    for (int i = 0; r > 0 && i < n; i++) if (p[i + 1].revents) bits |= 1 << i;
    return bits;
}
