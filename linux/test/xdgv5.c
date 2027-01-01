// Tests only, LD_PRELOADed into the nested Hyprland so it runs inside the headless sway host:
// - sway offers xdg_wm_base version 5 while Aquamarine's Wayland backend binds version 6 (which only adds the
//   "suspended" toplevel state, no requests), so binds of xdg_wm_base are lowered to 5;
// - Aquamarine only flushes its requests when the host has sent something, and an idle headless sway sends nothing, so
//   the first window never reaches sway: every wl_surface.commit is flushed right away.
// Every other request passes through unchanged.
//
//   cc -O2 -shared -fPIC xdgv5.c -o xdgv5.so -ldl `pkg-config --cflags --libs wayland-client`
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <string.h>
#include <wayland-client-core.h>

struct wl_proxy *wl_proxy_marshal_flags(struct wl_proxy *proxy, uint32_t opcode, const struct wl_interface *interface,
                                        uint32_t version, uint32_t flags, ...)
{
    static struct wl_proxy *(*real)(struct wl_proxy *, uint32_t, const struct wl_interface *, uint32_t, uint32_t,
                                    union wl_argument *);
    if (!real)
        real = dlsym(RTLD_NEXT, "wl_proxy_marshal_array_flags");
    const struct wl_interface *iface = wl_proxy_get_interface(proxy);
    union wl_argument args[20];
    int n = 0;
    va_list ap;
    va_start(ap, flags);
    // same unpacking as libwayland's wl_argument_from_va_list
    for (const char *s = iface->methods[opcode].signature; *s && n < 20; s++) {
        switch (*s) {
        case 'i': args[n++].i = va_arg(ap, int32_t); break;
        case 'u': args[n++].u = va_arg(ap, uint32_t); break;
        case 'f': args[n++].f = va_arg(ap, wl_fixed_t); break;
        case 's': args[n++].s = va_arg(ap, const char *); break;
        case 'o': args[n++].o = va_arg(ap, struct wl_object *); break;
        case 'n': args[n++].o = va_arg(ap, struct wl_object *); break;
        case 'a': args[n++].a = va_arg(ap, struct wl_array *); break;
        case 'h': args[n++].h = va_arg(ap, int32_t); break;
        default: break;   // '?' and the "since" version digits
        }
    }
    va_end(ap);
    // wl_registry.bind is "usun": name, interface name, version, new id
    if (opcode == 0 && !strcmp(iface->name, "wl_registry") && args[1].s && !strcmp(args[1].s, "xdg_wm_base") && version > 5)
        version = args[2].u = 5;
    struct wl_proxy *r = real(proxy, opcode, interface, version, flags, args);
    if (!strcmp(iface->methods[opcode].name, "commit") && !strcmp(iface->name, "wl_surface"))
        wl_display_flush(wl_proxy_get_display(proxy));
    return r;
}
