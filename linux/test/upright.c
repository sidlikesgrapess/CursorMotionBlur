// Tests only, LD_PRELOADed into the engine on a nested cosmic-comp: its window claims to be a screen standing on its head (an OpenGL matter),
// and the engine leaves turned screens alone. Says that it isn't turned.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <string.h>
#include <wayland-client.h>

static struct wl_output_listener upright;
static void (*geometry)(void *, struct wl_output *, int32_t, int32_t, int32_t, int32_t, int32_t, const char *, const char *, int32_t);
static void Geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t w, int32_t h, int32_t s, const char *mk, const char *md, int32_t t)
{ (void)t; geometry(d, o, x, y, w, h, s, mk, md, 0); }

int wl_proxy_add_listener(struct wl_proxy *p, void (**l)(void), void *data)
{
    int (*real)(struct wl_proxy *, void (**)(void), void *) = dlsym(RTLD_NEXT, "wl_proxy_add_listener");
    if (strcmp(wl_proxy_get_interface(p)->name, "wl_output")) return real(p, l, data);
    upright = *(struct wl_output_listener *)l;
    geometry = upright.geometry;
    upright.geometry = Geometry;
    return real(p, (void (**)(void))&upright, data);
}
