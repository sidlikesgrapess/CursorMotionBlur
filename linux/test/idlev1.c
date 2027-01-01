// Tests only, LD_PRELOADed into the engine: the desktop seems to offer only version 1 of ext-idle-notify, as older ones do.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <string.h>
#include <wayland-client.h>

static struct wl_registry_listener older;
static void (*global)(void *, struct wl_registry *, uint32_t, const char *, uint32_t);
static void Global(void *d, struct wl_registry *r, uint32_t name, const char *i, uint32_t v) { global(d, r, name, i, strcmp(i, "ext_idle_notifier_v1") ? v : 1); }

int wl_proxy_add_listener(struct wl_proxy *p, void (**l)(void), void *data)
{
    int (*real)(struct wl_proxy *, void (**)(void), void *) = dlsym(RTLD_NEXT, "wl_proxy_add_listener");
    if (strcmp(wl_proxy_get_interface(p)->name, "wl_registry")) return real(p, l, data);
    older = *(struct wl_registry_listener *)l;
    global = older.global;
    older.global = Global;
    return real(p, (void (**)(void))&older, data);
}
