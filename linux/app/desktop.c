// What each desktop has its own way for. Hyprland: its request socket. The others: whichever window list they offer to programs, and
// on KDE the screen locker's D-Bus service.
#include "app.h"
#include "cosmic-toplevel-info-unstable-v1-client-protocol.h"
#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "plasma-window-management-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

static int hyprland;   // the variable alone may be a leftover: it outlives a crash of Hyprland and gets into desktops started from it
static int OnHyprland(void) { return hyprland && getenv("HYPRLAND_INSTANCE_SIGNATURE"); }

// Sends a request to Hyprland; the length of the answer, or -1. Never waits longer than 100 ms.
static int Ask(const char *req, char *ans, size_t n)
{
    const char *run = getenv("XDG_RUNTIME_DIR"), *sig = getenv("HYPRLAND_INSTANCE_SIGNATURE");
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    if (!run || !sig || snprintf(a.sun_path, sizeof a.sun_path, "%s/hypr/%s/.socket.sock", run, sig) >= (int)sizeof a.sun_path) return -1;
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0), got = -1;
    if (s < 0) return -1;
    if (!connect(s, (struct sockaddr *)&a, sizeof a) && send(s, req, strlen(req), MSG_NOSIGNAL) == (ssize_t)strlen(req))
    {
        got = 0;
        struct pollfd p = { s, POLLIN, 0 };
        while (got < (int)n - 1 && poll(&p, 1, 100) > 0)
        {
            ssize_t r = read(s, ans + got, n - 1 - got);
            if (r <= 0) break;
            got += (int)r;
        }
        ans[got] = 0;
    }
    close(s);
    return got;
}

void Desk_LayerRule(void)
{
    // Lua config, the current text config, the older one. Set only in the running Hyprland, for our surface alone; a reload of the
    // config forgets it, so it is asked for each time (and set only if it isn't there:
    // Hyprland would add to it). The text configs can't tell, so there it is set once.
    static const char *const say[] = {
        "/eval if not cursormotionblur_rule then cursormotionblur_rule = hl.layer_rule({ name = \"cursormotionblur\", "
            "match = { namespace = \"^(cursormotionblur)$\" }, no_anim = true }) end",
        "/keyword layerrule no_anim on, match:namespace ^(cursormotionblur)$",
        "/keyword layerrule noanim, ^(cursormotionblur)$",
    };
    static int way, done;
    if (done) return;
    char ans[256];
    for (; way < 3; way++)
    {
        if (Ask(say[way], ans, sizeof ans) < 0) return;
        if (!strncmp(ans, "ok", 2)) { done = way > 0; return; }
    }
    way = 0;
}

int Desk_MovesAlone(void)
{
    // Wayland says the parent has to be committed too. Hyprland redraws the whole screen for that (half the frame rate on a small
    // graphics chip), and applies the move without it.
    return OnHyprland();
}

// ---- elsewhere: the window list ----

// The first one the desktop has is used. All of them say the same: which window is in front, and whether it is fullscreen.
static struct { const struct wl_interface *iface; uint32_t maxV, name, v; } lists[] = {
    { &zwlr_foreign_toplevel_manager_v1_interface, 2, 0, 0 },    // Sway, labwc, niri and the like
    { &org_kde_plasma_window_management_interface, 16, 0, 0 },   // KDE; Plasma 6.0 has 16. Not below 13: the old way to ask for a
                                                                 // window makes KWin 6.8 crash later
    { &zcosmic_toplevel_info_v1_interface, 2, 0, 0 },            // COSMIC, which adds the state to the windows of the next one
    { &ext_foreign_toplevel_list_v1_interface, 1, 0, 0 },
};
static int kde, lockTold;

void Desk_Offers(const char *iface, uint32_t name, uint32_t v)
{
    if (!strncmp(iface, "org_kde_plasma_", 15)) kde = 1;
    if (!strncmp(iface, "hyprland_", 9)) hyprland = 1;
    for (int i = 0; i < 4; i++)
        if (!strcmp(iface, lists[i].iface->name)) { lists[i].name = name; lists[i].v = v < lists[i].maxV ? v : lists[i].maxV; }
}

const char *Desk_LayerName(void) { return kde ? "utility" : "cursormotionblur"; }   // KDE animates surfaces with names it doesn't know

static struct wl_proxy *made[512];   // everything of one look, to be freed after it
static int nMade, frontFull, answered, stateless;   // the last: COSMIC windows whose state is still to come

static int OnEvent(const void *what, void *from, uint32_t op, const struct wl_message *m, union wl_argument *a);
static struct wl_proxy *Keep(void *p)
{
    wl_proxy_add_dispatcher(p, OnEvent, NULL, NULL);
    return made[nMade++] = p;
}

static int Is(void *proxy, const char *name) { return !strcmp(wl_proxy_get_class(proxy), name); }   // (wl_proxy_get_interface needs Wayland 1.24)

static int OnEvent(const void *what, void *from, uint32_t op, const struct wl_message *m, union wl_argument *a)
{
    (void)what; (void)op;
    int room = nMade < 508;   // more windows than that aren't looked at
    if (!strcmp(m->name, "toplevel"))
    {
        struct wl_proxy *w = (struct wl_proxy *)a[0].o;
        if (!room) wl_proxy_destroy(w);
        else if (Keep(w) && Is(from, "ext_foreign_toplevel_list_v1"))
        {
            Keep(zcosmic_toplevel_info_v1_get_cosmic_toplevel((void *)made[1], (void *)w));
            stateless++;
        }
    }
    else if (!strcmp(m->name, "window_with_uuid")) { if (room) Keep(org_kde_plasma_window_management_get_window_by_uuid(from, a[1].s)); }
    else if (!strcmp(m->name, "state_changed"))
    {
        uint32_t both = ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_ACTIVE | ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_FULLSCREEN;
        if ((a[0].u & both) == both) frontFull = 1;
    }
    else if (!strcmp(m->name, "state"))   // the same numbers in both protocols
    {
        int active = 0, full = 0;
        uint32_t *v;
        wl_array_for_each(v, a[0].a)
        {
            active |= *v == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED;
            full |= *v == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN;
        }
        if (active && full) frontFull = 1;
        if (Is(from, "zcosmic_toplevel_handle_v1") && !wl_proxy_get_user_data(from)) { stateless--; wl_proxy_set_user_data(from, made); }
    }
    else if (!strcmp(m->name, "done") && Is(from, "wl_callback")) answered = 1;
    return 0;
}

static int64_t NowMs(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }

static int Answer(struct wl_display *d, int64_t until)   // 1: all of it is here, 0: not by then, -1: the desktop hung up
{
    for (;;)
    {
        while (wl_display_prepare_read(d)) if (wl_display_dispatch_pending(d) < 0) return -1;
        int64_t left = until - NowMs();
        struct pollfd p = { wl_display_get_fd(d), POLLIN, 0 };
        if ((answered && !stateless) || (wl_display_flush(d) < 0 && errno != EAGAIN) || poll(&p, 1, left > 0 ? (int)left : 0) <= 0)
        {
            wl_display_cancel_read(d);
            return answered && !stateless;
        }
        if (wl_display_read_events(d) < 0 || wl_display_dispatch_pending(d) < 0) return -1;
    }
}

// Over a connection of its own that ends right after: a list that stays open would wake the engine whenever a window changes its
// title, and KDE's can't even be closed. Never waits longer than 100 ms, and not at all for COSMIC, which tells the states only when it
// goes through its windows, up to 0.2 s later: until then *later is 1 and the answer the last one.
static int FrontIsFull(int *later)
{
    static struct wl_display *d;
    static int64_t since;
    static int last;
    int i = lists[0].v ? 0 : lists[1].v >= 13 ? 1 : lists[2].v > 1 && lists[3].v ? 2 : -1, got = 1;
    if (i < 0) return 0;
    if (!d)
    {
        if (!(d = wl_display_connect(NULL))) return 0;
        since = NowMs();
        frontFull = stateless = answered = nMade = 0;
        struct wl_registry *r = (void *)Keep(wl_display_get_registry(d));
        Keep(wl_registry_bind(r, lists[i].name, lists[i].iface, lists[i].v));
        if (i == 2) Keep(wl_registry_bind(r, lists[3].name, lists[3].iface, lists[3].v));
        Keep(wl_display_sync(d));
    }
    if (i < 2) got = Answer(d, since + 100);
    if (i == 1 && got > 0) { answered = 0; Keep(wl_display_sync(d)); got = Answer(d, since + 100); }   // the windows it asked for
    if (i == 2)
    {
        got = Answer(d, 0);
        *later = !got && NowMs() - since < 400;
        if (*later) return last;
    }
    while (nMade) wl_proxy_destroy(made[--nMade]);
    wl_display_disconnect(d);
    d = NULL;
    if (got > 0) last = frontFull;
    return last;
}

// ---- elsewhere: the lock screen ----

static int KdeLocked(void)
{
    static sd_bus *bus;
    int on = 0;
    sd_bus_message *m = NULL, *q = NULL;
    lockTold = 0;
    if (!bus)
    {
        if (sd_bus_open_user(&bus) < 0) { bus = NULL; return 0; }
        int64_t until = NowMs() + 100, left;   // the time limit of a call doesn't count for the connection
        int r = 0;
        while (r >= 0 && !(r = sd_bus_is_ready(bus)) && (left = until - NowMs()) > 0)
            if (!(r = sd_bus_process(bus, NULL))) r = sd_bus_wait(bus, (uint64_t)left * 1000);
        if (r < 0 || sd_bus_is_ready(bus) <= 0) { bus = sd_bus_close_unref(bus); return 0; }
    }
    if (sd_bus_message_new_method_call(bus, &q, "org.freedesktop.ScreenSaver", "/ScreenSaver", "org.freedesktop.ScreenSaver", "GetActive") >= 0
        && sd_bus_message_set_auto_start(q, 0) >= 0 && sd_bus_call(bus, q, 100000, NULL, &m) >= 0 && sd_bus_message_read(m, "b", &on) >= 0) lockTold = 1;
    sd_bus_message_unref(q);
    sd_bus_message_unref(m);
    if (!lockTold) bus = sd_bus_close_unref(bus);   // a new one next time
    return on;
}

int Desk_TellsLock(void) { return OnHyprland() || lockTold; }

int Desk_State(int *fullscreen, int *locked)
{
    char ans[16384];
    int later = 0;
    *fullscreen = *locked = 0;
    if (!OnHyprland()) { *fullscreen = FrontIsFull(&later); *locked = kde && KdeLocked(); return later; }
    if (Ask("[[BATCH]]j/activewindow;j/locked", ans, sizeof ans) <= 0) return 0;
    const char *f = strstr(ans, "\"fullscreen\":"), *l = strstr(ans, "\"locked\": true");
    *fullscreen = f && atoi(f + 13) & 2;   // 1: only maximized
    *locked = l != NULL;
    return 0;
}

void Desk_Settings(const CmbSettings *set) { (void)set; }   // no app can have a hotkey of its own on Wayland
