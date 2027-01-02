// A virtual mouse for the benchmarks, like tools/speedcpu.py on Windows: circles the pointer at a set speed with absolute
// positions at ~125 reports per second, through the wlr virtual-pointer protocol, or KDE's fake-input.
//
//   vpointer <cx> <cy> <radius> <px/s> <seconds> [hz [stay]]     positions in logical px of the whole layout; stay: seconds to keep
//                                                         the mouse plugged in afterwards (without one sway shows no cursor)
//   vpointer --to <x> <y>                                 just put the pointer there
//   vpointer --click <x> <y>                              and click
// The position is also written into the file CMB_FAKE_POS, for cursor_fake.c.
#include "fake-input-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

static struct zwlr_virtual_pointer_manager_v1 *mgr;
static struct org_kde_kwin_fake_input *kde;
static struct zwlr_virtual_pointer_v1 *p;
static struct wl_seat *seat;
static struct wl_output *outputs[8];
static int nOutputs, extentW, extentH;

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sp, const char *make, const char *model, int32_t t)
{ (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sp; (void)make; (void)model; (void)t; }
static void out_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r) { (void)d; (void)o; (void)f; (void)w; (void)h; (void)r; }
static void out_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void out_scale(void *d, struct wl_output *o, int32_t s) { (void)d; (void)o; (void)s; }
static const struct wl_output_listener outL = { out_geometry, out_mode, out_done, out_scale, NULL, NULL };

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t v)
{
    (void)d;
    if (!strcmp(iface, zwlr_virtual_pointer_manager_v1_interface.name)) mgr = wl_registry_bind(r, name, &zwlr_virtual_pointer_manager_v1_interface, v < 2 ? v : 2);
    else if (!strcmp(iface, org_kde_kwin_fake_input_interface.name)) kde = wl_registry_bind(r, name, &org_kde_kwin_fake_input_interface, 3);
    else if (!strcmp(iface, wl_seat_interface.name) && !seat) seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
    else if (!strcmp(iface, wl_output_interface.name) && nOutputs < 8)
    {
        outputs[nOutputs] = wl_registry_bind(r, name, &wl_output_interface, 2);
        wl_output_add_listener(outputs[nOutputs++], &outL, NULL);
    }
}
static void global_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }
static const struct wl_registry_listener regL = { global, global_remove };

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

static void Tell(double x, double y)
{
    static int f = -1;
    double p[2] = { x, y };
    if (f < 0 && getenv("CMB_FAKE_POS")) f = open(getenv("CMB_FAKE_POS"), O_CREAT | O_WRONLY, 0600);
    if (f >= 0 && pwrite(f, p, sizeof p, 0) < 0) perror("position");
}

static void Move(uint32_t ms, double x, double y)
{
    if (kde) { org_kde_kwin_fake_input_pointer_motion_absolute(kde, wl_fixed_from_double(x), wl_fixed_from_double(y)); return; }
    zwlr_virtual_pointer_v1_motion_absolute(p, ms, (uint32_t)lround(x), (uint32_t)lround(y), extentW, extentH);
    zwlr_virtual_pointer_v1_frame(p);
}

int main(int argc, char **argv)
{
    struct wl_display *dpy = wl_display_connect(getenv("CMB_MOUSE_DISPLAY"));   // another than the apps', if that one runs inside it
    if (!dpy) { fprintf(stderr, "no wayland display\n"); return 1; }
    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &regL, NULL);
    wl_display_roundtrip(dpy);
    wl_display_roundtrip(dpy);
    if (argc == 2 && !strcmp(argv[1], "--hello")) return 0;   // the desktop answers
    if (kde) org_kde_kwin_fake_input_authenticate(kde, "vpointer", "test");
    else if (!mgr) { fprintf(stderr, "no virtual pointer support\n"); return 1; }
    // absolute positions are mapped over the whole layout; the extent is given in logical px (env CMB_EXTENT=WxH)
    const char *ext = getenv("CMB_EXTENT");
    if (!ext || sscanf(ext, "%dx%d", &extentW, &extentH) != 2) { fprintf(stderr, "set CMB_EXTENT=WxH (layout size in logical px)\n"); return 1; }
    if (mgr) p = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(mgr, seat);
    double t0 = now();
    if (argc >= 4 && (!strcmp(argv[1], "--to") || !strcmp(argv[1], "--click")))
    {
        Tell(atoi(argv[2]), atoi(argv[3]));
        if (argv[1][2] == 'c') { wl_display_roundtrip(dpy); usleep(100000); }   // apps have to notice the new mouse first
        Move(0, atoi(argv[2]), atoi(argv[3]));
        for (int down = 1; down >= 0 && argv[1][2] == 'c'; down--)
        {
            if (kde) { org_kde_kwin_fake_input_button(kde, 0x110, down); continue; }
            zwlr_virtual_pointer_v1_button(p, 0, 0x110, down);
            zwlr_virtual_pointer_v1_frame(p);
        }
        wl_display_roundtrip(dpy);
        return 0;
    }
    if (argc < 6) { fprintf(stderr, "usage: vpointer cx cy r px/s seconds [hz]\n"); return 1; }
    double cx = atof(argv[1]), cy = atof(argv[2]), r = atof(argv[3]), speed = atof(argv[4]), secs = atof(argv[5]);
    int hz = argc > 6 ? atoi(argv[6]) : 125;
    struct timespec gap = { 0, 1000000000L / hz };
    int reports = 0;
    for (double t; (t = now() - t0) < secs; reports++)
    {
        double a = speed / r * t;
        uint32_t ms = (uint32_t)(now() * 1000);
        Tell(cx + r * cos(a), cy + r * sin(a));
        Move(ms, cx + r * cos(a), cy + r * sin(a));
        wl_display_flush(dpy);
        nanosleep(&gap, NULL);
    }
    wl_display_roundtrip(dpy);
    printf("%d reports in %.2f s\n", reports, now() - t0);
    fflush(stdout);
    if (argc > 7) usleep((useconds_t)(atof(argv[7]) * 1e6));
    if (p) zwlr_virtual_pointer_v1_destroy(p);
    wl_display_roundtrip(dpy);
    wl_display_disconnect(dpy);
    return 0;
}
