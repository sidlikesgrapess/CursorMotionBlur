// A Wayland app that gives the cursor pictures of its own (wl_pointer.set_cursor with shm buffers), for the visual test: the
// plugin must blur whatever picture an app sets, which it reads back from the GPU. Its one window fills the monitor (the test
// config has no gaps or borders) in a colour given on stdin.
//
//   cursorclient          commands on stdin, one per line; prints "ready" once the window is up and "ok" after each command
//     bg <r> <g> <b>      paint the window
//     cursor <n>          use picture n now: 0 a 32 x 32 (logical) gradient arrow, 1 a 24 x 24 ring, both with soft edges
//     fullscreen <0|1>    leave or enter fullscreen
//     maximize <0|1>      unmaximize or maximize
#define _GNU_SOURCE
#include "xdg-shell-client-protocol.h"
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct xdg_wm_base *wm;
static struct wl_surface *surface, *cursorSurface;
static struct wl_pointer *pointer;
static struct xdg_toplevel *toplevel;
static uint32_t enterSerial;
static int width = 0, height = 0, configured = 0, shown = 0, picture = 0;
static unsigned char bgColor[3] = { 0x80, 0x80, 0x80 };

static struct wl_buffer *NewBuffer(int w, int h, uint32_t **px)
{
    int stride = w * 4, size = stride * h;
    int fd = memfd_create("cursorclient", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, size) < 0) exit(1);
    *px = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    return b;
}

static void Paint(void)
{
    if (!configured) return;
    if (width <= 0 || height <= 0) { width = 640; height = 480; }   // the compositor leaves the size to us
    uint32_t *px;
    struct wl_buffer *b = NewBuffer(width, height, &px);
    uint32_t c = 0xFF000000u | bgColor[0] << 16 | bgColor[1] << 8 | bgColor[2];
    for (int i = 0; i < width * height; i++) px[i] = c;
    munmap(px, width * height * 4);
    wl_surface_attach(surface, b, 0, 0);
    wl_surface_damage_buffer(surface, 0, 0, width, height);
    wl_surface_commit(surface);
    wl_buffer_destroy(b);   // the compositor keeps what it needs
    shown = 1;
}

static uint32_t Premul(double r, double g, double b, double a)
{
    if (a < 0) a = 0;
    if (a > 1) a = 1;
    return (uint32_t)lround(a * 255) << 24 | (uint32_t)lround(r * a * 255) << 16 | (uint32_t)lround(g * a * 255) << 8 | (uint32_t)lround(b * a * 255);
}

// Buffer scale 2: 64 x 64 px for picture 0, 48 x 48 px for picture 1. Hotspots in logical px.
static void SetCursor(void)
{
    if (!pointer || !enterSerial) return;
    int n = picture ? 48 : 64, hx = picture ? 12 : 2, hy = picture ? 12 : 2;
    uint32_t *px;
    struct wl_buffer *b = NewBuffer(n, n, &px);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++)
        {
            double v;
            if (picture == 0)   // a wedge from the top-left corner, red to green, edges fading out
            {
                double d = (x - y * 0.45) / 3.0, e = (n - 2 - x - y * 0.6) / 3.0;
                v = fmin(fmin(d, e), fmin(x / 2.0, y / 2.0) + 1);
                px[y * n + x] = Premul(1.0 - (double)y / n, (double)y / n, 0.2, v);
            }
            else   // a ring, blue, half see-through inside
            {
                double r = hypot(x - n / 2 + 0.5, y - n / 2 + 0.5);
                v = fmin(r - n * 0.2, n * 0.45 - r) / 1.5;
                px[y * n + x] = v > 0 ? Premul(0.1, 0.3, 1.0, fmin(v, 1) * 0.9) : Premul(0.1, 0.3, 1.0, r < n * 0.2 ? 0.25 : 0);
            }
        }
    munmap(px, n * n * 4);
    wl_surface_set_buffer_scale(cursorSurface, 2);
    wl_surface_attach(cursorSurface, b, 0, 0);
    wl_surface_damage_buffer(cursorSurface, 0, 0, n, n);
    wl_surface_commit(cursorSurface);
    wl_buffer_destroy(b);
    wl_pointer_set_cursor(pointer, enterSerial, cursorSurface, hx, hy);
}

static void p_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{ (void)d; (void)p; (void)s; (void)x; (void)y; enterSerial = serial; SetCursor(); if (getenv("CC_DEBUG")) fprintf(stderr, "enter %u\n", serial); }
static void p_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) { (void)d; (void)p; (void)serial; (void)s; }
static void p_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)t; (void)x; (void)y; }
static void p_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t b, uint32_t s) { (void)d; (void)p; (void)serial; (void)t; (void)b; if (getenv("CC_DEBUG")) fprintf(stderr, "button %u\n", s); }
static void p_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
static void p_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void p_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void p_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void p_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener pointerL = { p_enter, p_leave, p_motion, p_button, p_axis, p_frame, p_axis_source, p_axis_stop, p_axis_discrete, NULL, NULL };

static void seat_caps(void *d, struct wl_seat *s, uint32_t caps)
{
    (void)d;
    if (!(caps & WL_SEAT_CAPABILITY_POINTER) && pointer) { wl_pointer_destroy(pointer); pointer = NULL; }   // the test's mouse comes and goes
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !pointer)
    {
        pointer = wl_seat_get_pointer(s);
        wl_pointer_add_listener(pointer, &pointerL, NULL);
    }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seatL = { seat_caps, seat_name };

static void wm_ping(void *d, struct xdg_wm_base *w, uint32_t serial) { (void)d; xdg_wm_base_pong(w, serial); }
static const struct xdg_wm_base_listener wmL = { wm_ping };

static void xs_configure(void *d, struct xdg_surface *s, uint32_t serial)
{
    (void)d;
    xdg_surface_ack_configure(s, serial);
    configured = 1;
    Paint();
}
static const struct xdg_surface_listener xsL = { xs_configure };

static void tl_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *st)
{ (void)d; (void)t; (void)st; if (w > 0 && h > 0) { width = w; height = h; } }
static void tl_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; exit(0); }
static void tl_bounds(void *d, struct xdg_toplevel *t, int32_t w, int32_t h) { (void)d; (void)t; (void)w; (void)h; }
static void tl_caps(void *d, struct xdg_toplevel *t, struct wl_array *c) { (void)d; (void)t; (void)c; }
static const struct xdg_toplevel_listener tlL = { tl_configure, tl_close, tl_bounds, tl_caps };

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t v)
{
    (void)d;
    if (!strcmp(iface, wl_compositor_interface.name)) compositor = wl_registry_bind(r, name, &wl_compositor_interface, v < 4 ? v : 4);
    else if (!strcmp(iface, wl_shm_interface.name)) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, wl_seat_interface.name) && !seat)
    {
        seat = wl_registry_bind(r, name, &wl_seat_interface, v < 5 ? v : 5);
        wl_seat_add_listener(seat, &seatL, NULL);
    }
    else if (!strcmp(iface, xdg_wm_base_interface.name))
    {
        wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(wm, &wmL, NULL);
    }
}
static void global_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }
static const struct wl_registry_listener regL = { global, global_remove };

int main(void)
{
    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) { fprintf(stderr, "no display\n"); return 1; }
    wl_registry_add_listener(wl_display_get_registry(dpy), &regL, NULL);
    wl_display_roundtrip(dpy);
    if (!compositor || !shm || !seat || !wm) { fprintf(stderr, "missing globals\n"); return 1; }
    surface = wl_compositor_create_surface(compositor);
    cursorSurface = wl_compositor_create_surface(compositor);
    struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(wm, surface);
    xdg_surface_add_listener(xs, &xsL, NULL);
    struct xdg_toplevel *tl = toplevel = xdg_surface_get_toplevel(xs);
    xdg_toplevel_add_listener(tl, &tlL, NULL);
    xdg_toplevel_set_app_id(tl, "cursorclient");
    wl_surface_commit(surface);
    while (!shown && wl_display_dispatch(dpy) >= 0) {}
    wl_display_roundtrip(dpy);
    printf("ready\n");
    fflush(stdout);

    char line[256];
    size_t have = 0;
    for (;;)
    {
        wl_display_flush(dpy);
        struct pollfd fds[2] = { { wl_display_get_fd(dpy), POLLIN, 0 }, { 0, POLLIN, 0 } };
        if (poll(fds, 2, -1) < 0) break;
        if (fds[0].revents & POLLIN && wl_display_dispatch(dpy) < 0) break;
        if (fds[1].revents & (POLLIN | POLLHUP))
        {
            ssize_t r = read(0, line + have, sizeof line - 1 - have);
            if (r <= 0) break;
            have += r;
            line[have] = 0;
            char *nl;
            while ((nl = strchr(line, '\n')))
            {
                *nl = 0;
                int a, b, c;
                if (sscanf(line, "bg %d %d %d", &a, &b, &c) == 3) { bgColor[0] = a; bgColor[1] = b; bgColor[2] = c; Paint(); }
                else if (sscanf(line, "cursor %d", &a) == 1) { picture = a; SetCursor(); }
                else if (sscanf(line, "fullscreen %d", &a) == 1) { if (a) xdg_toplevel_set_fullscreen(toplevel, NULL); else xdg_toplevel_unset_fullscreen(toplevel); }
                else if (sscanf(line, "maximize %d", &a) == 1) { if (a) xdg_toplevel_set_maximized(toplevel); else xdg_toplevel_unset_maximized(toplevel); }
                wl_display_roundtrip(dpy);
                printf("ok\n");
                fflush(stdout);
                size_t used = nl + 1 - line;
                memmove(line, nl + 1, have - used + 1);
                have -= used;
            }
        }
    }
    return 0;
}
