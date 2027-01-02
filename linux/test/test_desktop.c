// What desktop.c learns from desktops that aren't here: small imitations of their window lists and of KDE's screen locker, and what
// the engine says where it can't work.   test_desktop <path of an engine>
#include "../app/desktop.c"
#include <signal.h>
#include <sys/wait.h>
#include <wayland-server-core.h>

static int fails;
#define CHECK(c, ...) do { int ok_ = (c); fails += !ok_; printf("%s ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

// ---- the desktop: a process that offers some interfaces and has some windows ----

enum { ACTIVE = 1, FULL = 2 };
static const int *windows;      // ends with -1
static int late;                // tells a window's state one step later
static struct wl_display *srv;
static struct wl_resource *waiting[8];
static int nWaiting;
static const struct wl_interface gtk = { "gtk_shell1", 1, 0, NULL, 0, NULL };

static int OnRequest(const void *what, void *to, uint32_t op, const struct wl_message *m, union wl_argument *a);
static struct wl_resource *Make(struct wl_client *c, const struct wl_interface *i, int v, uint32_t id, int w)
{
    struct wl_resource *r = wl_resource_create(c, i, v, id);
    wl_resource_set_dispatcher(r, OnRequest, NULL, (void *)(intptr_t)w, NULL);
    return r;
}

static void SendState(struct wl_resource *r, int w)   // wlroots and COSMIC
{
    struct wl_array s;
    wl_array_init(&s);
    *(uint32_t *)wl_array_add(&s, 4) = 0;
    if (w & ACTIVE) *(uint32_t *)wl_array_add(&s, 4) = 2;
    if (w & FULL) *(uint32_t *)wl_array_add(&s, 4) = 3;
    int cosmic = !strcmp(wl_resource_get_class(r), "zcosmic_toplevel_handle_v1");
    wl_resource_post_event(r, cosmic ? 2 : 0, "a window");
    wl_resource_post_event(r, cosmic ? 8 : 4, &s);
    wl_resource_post_event(r, cosmic ? 1 : 5);
    wl_array_release(&s);
}

static int OnRequest(const void *what, void *to, uint32_t op, const struct wl_message *m, union wl_argument *a)
{
    (void)what; (void)op;
    struct wl_client *c = wl_resource_get_client(to);
    if (!strcmp(m->name, "get_window_by_uuid"))
    {
        int w = windows[atoi(a[1].s)];
        struct wl_resource *r = Make(c, &org_kde_plasma_window_interface, wl_resource_get_version(to), a[0].n, w);
        wl_resource_post_event(r, 0, "a window");
        wl_resource_post_event(r, 2, 0x100u | (w & ACTIVE ? 1 : 0) | (w & FULL ? 8 : 0));
        wl_resource_post_event(r, 6);
    }
    else if (!strcmp(m->name, "get_cosmic_toplevel"))
    {
        int w = (int)(intptr_t)wl_resource_get_user_data((struct wl_resource *)a[1].o);
        struct wl_resource *r = Make(c, &zcosmic_toplevel_handle_v1_interface, 2, a[0].n, w);
        if (late) waiting[nWaiting++] = r; else SendState(r, w);
    }
    return 0;
}

static void OnBind(struct wl_client *c, void *iface, uint32_t v, uint32_t id)
{
    struct wl_resource *r = Make(c, iface, (int)v, id, 0);
    for (int i = 0; windows[i] >= 0; i++)
    {
        char uuid[8];
        snprintf(uuid, sizeof uuid, "%d", i);
        if (iface == &org_kde_plasma_window_management_interface) wl_resource_post_event(r, 4, 70 + i, uuid);
        const struct wl_interface *h = iface == &zwlr_foreign_toplevel_manager_v1_interface ? &zwlr_foreign_toplevel_handle_v1_interface
                                     : iface == &ext_foreign_toplevel_list_v1_interface ? &ext_foreign_toplevel_handle_v1_interface : NULL;
        if (!h) continue;
        struct wl_resource *t = Make(c, h, (int)v, 0, windows[i]);
        wl_resource_post_event(r, 0, t);
        if (h == &zwlr_foreign_toplevel_handle_v1_interface) SendState(t, windows[i]);
    }
}

static pid_t Desktop(const struct wl_interface *const *has, const int *w)
{
    int p[2];
    char ok = 0;
    if (pipe(p)) exit(2);
    pid_t kid = fork();
    if (kid) { close(p[1]); if (read(p[0], &ok, 1) != 1) exit(2); close(p[0]); return kid; }
    windows = w;
    srv = wl_display_create();
    if (wl_display_add_socket(srv, "test")) _exit(1);
    for (; *has; has++) wl_global_create(srv, *has, (*has)->version, (void *)*has, OnBind);
    if (write(p[1], "k", 1) != 1) _exit(1);
    for (;;)
    {
        int n = nWaiting;
        wl_event_loop_dispatch(wl_display_get_event_loop(srv), nWaiting ? 0 : -1);
        for (int i = 0; i < n; i++) SendState(waiting[i], (int)(intptr_t)wl_resource_get_user_data(waiting[i]));
        if (n) nWaiting = 0;
        wl_display_flush_clients(srv);
    }
}

static void End(pid_t p) { kill(p, SIGKILL); waitpid(p, NULL, 0); unlink("test"); unlink("test.lock"); }

// ---- the engine's side ----

static void g_add(void *d, struct wl_registry *r, uint32_t n, const char *i, uint32_t v) { (void)d; (void)r; Desk_Offers(i, n, v); }
static void g_del(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static void Learn(void)
{
    static const struct wl_registry_listener l = { g_add, g_del };
    for (int i = 0; i < 4; i++) lists[i].v = 0;
    kde = 0;
    struct wl_display *d = wl_display_connect(NULL);
    struct wl_registry *r = wl_display_get_registry(d);
    wl_registry_add_listener(r, &l, NULL);
    wl_display_roundtrip(d);
    wl_registry_destroy(r);
    wl_display_disconnect(d);
}

static int Says(const char *exe, const struct wl_interface *const *has, char *what, size_t n)   // the engine's exit code and message
{
    static const int none[] = { -1 };
    pid_t p = Desktop(has, none);
    char cmd[4200];
    snprintf(cmd, sizeof cmd, "timeout 3 '%s' 2>&1", exe);
    FILE *f = popen(cmd, "r");
    size_t got = f ? fread(what, 1, n - 1, f) : 0;
    what[got] = 0;
    what[strcspn(what, "\n")] = 0;
    int r = pclose(f);
    End(p);
    return WIFEXITED(r) ? WEXITSTATUS(r) : -1;
}

static pid_t Locker(int answer)   // org.freedesktop.ScreenSaver as KDE has it; 2: hangs
{
    int p[2];
    char ok = 0;
    if (pipe(p)) exit(2);
    pid_t kid = fork();
    if (kid) { close(p[1]); if (read(p[0], &ok, 1) != 1) exit(2); close(p[0]); return kid; }
    sd_bus *b = NULL;
    sd_bus_message *m = NULL;
    if (sd_bus_open_user(&b) < 0 || sd_bus_request_name(b, "org.freedesktop.ScreenSaver", 0) < 0 || write(p[1], "k", 1) != 1) _exit(1);
    for (;; m = sd_bus_message_unref(m))
    {
        if (sd_bus_process(b, &m) == 0) sd_bus_wait(b, UINT64_MAX);
        if (m && answer < 2 && sd_bus_message_is_method_call(m, "org.freedesktop.ScreenSaver", "GetActive")
            && !strcmp(sd_bus_message_get_path(m), "/ScreenSaver")) sd_bus_reply_method_return(m, "b", answer);
    }
}

int main(int argc, char **argv)
{
    char dir[] = "/tmp/cmb-desktop-XXXXXX", *exe = argc > 1 ? realpath(argv[1], NULL) : NULL, what[600];
    if (!exe || !mkdtemp(dir) || chdir(dir)) return 2;
    setvbuf(stdout, NULL, _IONBF, 0);
    setenv("XDG_RUNTIME_DIR", dir, 1); setenv("XDG_CONFIG_HOME", dir, 1); setenv("WAYLAND_DISPLAY", "test", 1);
    unsetenv("HYPRLAND_INSTANCE_SIGNATURE"); unsetenv("WAYLAND_SOCKET"); unsetenv("DISPLAY"); unsetenv("CMB_TRAY");
    setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent", 1);

    const struct wl_interface *wlr[] = { &zwlr_foreign_toplevel_manager_v1_interface, NULL },
        *plasma[] = { &org_kde_plasma_window_management_interface, NULL },
        *cosmic[] = { &ext_foreign_toplevel_list_v1_interface, &zcosmic_toplevel_info_v1_interface, NULL };
    const struct { const char *name; const struct wl_interface *const *has; int late; } desks[] =
        { { "wlroots", wlr, 0 }, { "KDE", plasma, 0 }, { "COSMIC", cosmic, 0 }, { "COSMIC, a step later", cosmic, 1 } };
    static const struct { const char *name; int w[4], full; } cases[] = {
        { "no windows", { -1 }, 0 }, { "a window in front, a fullscreen one behind", { ACTIVE, FULL, 0, -1 }, 0 },
        { "a fullscreen window in front", { 0, 0, ACTIVE | FULL, -1 }, 1 } };
    int full, locked;
    for (int d = 0; d < 4; d++)
        for (int c = 0; c < 3; c++)
        {
            late = desks[d].late;
            pid_t p = Desktop(desks[d].has, cases[c].w);
            Learn();
            int64_t t = NowMs();
            int most = 0;
            for (int i = 0; i < 21; i++)
                while (1)   // as often as it says
                {
                    int64_t a = NowMs();
                    int later = Desk_State(&full, &locked);
                    if (NowMs() - a > most) most = (int)(NowMs() - a);
                    if (!later) break;
                    usleep(1000);
                }
            CHECK(full == cases[c].full && !locked, "%s: %s (%d looks in %d ms, the longest wait %d ms)", desks[d].name, cases[c].name, 21, (int)(NowMs() - t), most);
            if (c == 2)
            {
                kill(p, SIGSTOP); t = NowMs();
                int most = d < 2 ? 160 : 460;   // COSMIC: asked again and again, without waiting
                while (Desk_State(&full, &locked)) usleep(1000);
                t = NowMs() - t;
                CHECK(full && t >= (d < 2 ? 90 : 390) && t < most, "%s hangs: given up after %d ms, as it was before", desks[d].name, (int)t);
            }
            End(p);
        }

    pid_t p = Desktop(plasma, cases[1].w);
    Learn();
    CHECK(!strcmp(Desk_LayerName(), "utility"), "KDE: the surface is a \"utility\"");
    Desk_State(&full, &locked);
    CHECK(!locked && !Desk_TellsLock(), "no session bus: the lock can't be told");
    char addr[200] = "";
    FILE *f = fopen("bus.conf", "w");   // no services: it never starts anything of this computer
    if (!f) return 1;
    fprintf(f, "<busconfig><type>session</type><listen>unix:path=%s/bus</listen><auth>EXTERNAL</auth><policy context=\"default\">"
               "<allow send_destination=\"*\" eavesdrop=\"true\"/><allow eavesdrop=\"true\"/><allow own=\"*\"/></policy></busconfig>", dir);
    fclose(f);
    f = popen("dbus-daemon --config-file=bus.conf --fork --print-address=1 --print-pid=1", "r");
    int busPid = 0;
    if (!f || fscanf(f, "%199s %d", addr, &busPid) != 2) { printf("FAIL no dbus-daemon\n"); return 1; }
    pclose(f);
    setenv("DBUS_SESSION_BUS_ADDRESS", addr, 1);
    Desk_State(&full, &locked);
    CHECK(!locked && !Desk_TellsLock(), "no screen locker: neither");
    for (int a = 0; a < 3; a++)
    {
        pid_t l = Locker(a);
        int64_t t = NowMs();
        Desk_State(&full, &locked); t = NowMs() - t;
        if (a < 2) CHECK(locked == a && Desk_TellsLock(), "the locker says %s (%d ms)", a ? "locked" : "not locked", (int)t);
        else CHECK(!locked && !Desk_TellsLock() && t < 160, "the locker hangs: given up after %d ms", (int)t);
        kill(l, SIGKILL); waitpid(l, NULL, 0);
    }
    kill(busPid, SIGTERM);
    struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = "silent" };   // takes connections, never answers
    int mute = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (bind(mute, (struct sockaddr *)&a, sizeof a) || listen(mute, 8)) perror("silent");
    snprintf(addr, sizeof addr, "unix:path=%s/silent", dir);
    setenv("DBUS_SESSION_BUS_ADDRESS", addr, 1);
    alarm(5);   // it would wait for ever
    for (int i = 0; i < 2; i++)
    {
        int64_t t = NowMs();
        Desk_State(&full, &locked); t = NowMs() - t;
        CHECK(!locked && !Desk_TellsLock() && t < 160, "the bus itself is silent: given up after %d ms", (int)t);
    }
    alarm(0);
    close(mute); unlink("silent");
    End(p);

    setenv("HYPRLAND_INSTANCE_SIGNATURE", "deadbeef_1_2", 1);
    CHECK(!Desk_MovesAlone() && !Desk_TellsLock(), "Hyprland's variable left over on another desktop: not taken for Hyprland");
    Desk_Offers("hyprland_toplevel_export_manager_v1", 1, 1);
    CHECK(Desk_MovesAlone() && Desk_TellsLock(), "Hyprland is known by what it offers");
    unsetenv("HYPRLAND_INSTANCE_SIGNATURE");

    const struct wl_interface *gnome[] = { &wl_compositor_interface, &wl_subcompositor_interface, &wl_seat_interface, &gtk, NULL },
        *bare[] = { &wl_compositor_interface, &wl_subcompositor_interface, &wl_seat_interface, NULL };
    int code = Says(exe, gnome, what, sizeof what);
    CHECK(code == 78 && strstr(what, "extension for GNOME"), "GNOME: %d, \"%s\"", code, what);
    code = Says(exe, bare, what, sizeof what);
    CHECK(code == 78 && strstr(what, "wlr-layer-shell"), "no layer-shell: %d, \"%s\"", code, what);
    usleep(50000);
    unlink("bus"); unlink("bus.conf"); rmdir("CursorMotionBlur");
    if (chdir("/") || rmdir(dir)) perror(dir);
    free(exe);
    printf(fails ? "%d failures\n" : "all good\n", fails);
    return fails != 0;
}
