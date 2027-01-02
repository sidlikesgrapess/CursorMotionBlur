// Locks a test desktop as a lock screen does (ext-session-lock-v1), without any login: every output turns 0x202020 until SIGUSR1, or for
// 20 s at most. The display has to be named, so that it is never the real one by accident.
//   locker <wayland display>
#define _GNU_SOURCE
#include "ext-session-lock-v1-client-protocol.h"
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct ext_session_lock_manager_v1 *mgr;
static struct wl_output *outputs[8];
static int nOutputs, refused;
static volatile sig_atomic_t done;
static void OnSignal(int s) { (void)s; done = 1; }

static void s_configure(void *d, struct ext_session_lock_surface_v1 *l, uint32_t serial, uint32_t w, uint32_t h)
{
    ext_session_lock_surface_v1_ack_configure(l, serial);
    int size = (int)(w * h * 4), fd = memfd_create("locker", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, size)) return;
    uint32_t *px = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (px == MAP_FAILED) return;
    for (uint32_t i = 0; i < w * h; i++) px[i] = 0xFF202020;
    munmap(px, size);
    struct wl_shm_pool *p = wl_shm_create_pool(shm, fd, size);
    wl_surface_attach(d, wl_shm_pool_create_buffer(p, 0, w, h, w * 4, WL_SHM_FORMAT_XRGB8888), 0, 0);
    wl_surface_damage_buffer(d, 0, 0, w, h);
    wl_surface_commit(d);
    wl_shm_pool_destroy(p);
    close(fd);
}
static const struct ext_session_lock_surface_v1_listener surfaceL = { s_configure };
static void l_locked(void *d, struct ext_session_lock_v1 *l) { (void)d; (void)l; puts("locked"); fflush(stdout); }
static void l_finished(void *d, struct ext_session_lock_v1 *l) { (void)d; (void)l; refused = done = 1; }
static const struct ext_session_lock_v1_listener lockL = { l_locked, l_finished };

static void global(void *d, struct wl_registry *r, uint32_t name, const char *i, uint32_t v)
{
    (void)d; (void)v;
    if (!strcmp(i, wl_compositor_interface.name)) comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    else if (!strcmp(i, wl_shm_interface.name)) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(i, ext_session_lock_manager_v1_interface.name)) mgr = wl_registry_bind(r, name, &ext_session_lock_manager_v1_interface, 1);
    else if (!strcmp(i, wl_output_interface.name) && nOutputs < 8) outputs[nOutputs++] = wl_registry_bind(r, name, &wl_output_interface, 1);
}
static void gone(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }
static const struct wl_registry_listener registryL = { global, gone };

int main(int argc, char **argv)
{
    struct wl_display *dpy = argc == 2 ? wl_display_connect(argv[1]) : NULL;
    if (!dpy) { fprintf(stderr, "usage: locker <wayland display of a test desktop>\n"); return 2; }
    signal(SIGUSR1, OnSignal); signal(SIGALRM, OnSignal);
    alarm(20);
    wl_registry_add_listener(wl_display_get_registry(dpy), &registryL, NULL);
    wl_display_roundtrip(dpy);
    if (!comp || !shm || !mgr) { fprintf(stderr, "no ext-session-lock here\n"); return 1; }
    struct ext_session_lock_v1 *lock = ext_session_lock_manager_v1_lock(mgr);
    ext_session_lock_v1_add_listener(lock, &lockL, NULL);
    for (int i = 0; i < nOutputs; i++)
    {
        struct wl_surface *s = wl_compositor_create_surface(comp);
        ext_session_lock_surface_v1_add_listener(ext_session_lock_v1_get_lock_surface(lock, s, outputs[i]), &surfaceL, s);
    }
    while (!done)
    {
        wl_display_flush(dpy);
        struct pollfd p = { wl_display_get_fd(dpy), POLLIN, 0 };
        if (poll(&p, 1, 100) > 0 && wl_display_dispatch(dpy) < 0) return 1;
    }
    if (!refused) ext_session_lock_v1_unlock_and_destroy(lock);
    wl_display_roundtrip(dpy);
    return refused;
}
