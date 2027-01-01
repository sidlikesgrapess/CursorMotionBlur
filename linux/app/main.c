// cursormotionblur: the tray icon (a StatusNotifierItem with a dbusmenu), and the parent of the engine, which it starts again if it
// dies. The engine and the settings window only hear from it through the settings file. Event-driven: no timers, idle = zero CPU.
#include "cmb.h"
#include "helper.h"
#include "icon_pixmaps.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <systemd/sd-bus.h>
#include <systemd/sd-event.h>
#include <sys/wait.h>
#include <unistd.h>

#define BUS_NAME  "io.github.sidlikesgrapess.CursorMotionBlur.Tray"
#define WATCHER   "org.kde.StatusNotifierWatcher"
#define MENU_IFACE "com.canonical.dbusmenu"

static sd_bus *bus;
static sd_event *ev;
static CmbSettings set;
static char exedir[PATH_MAX];
static unsigned menuRev = 1;

static void update_menu(void);

static void notify(const char *body)
{
    fprintf(stderr, "%s\n", body);
    if (bus) sd_bus_call_method_async(bus, NULL, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications",
                                      "Notify", NULL, NULL, "susssasa{sv}i", CMB_NAME, 0u, "cursormotionblur", CMB_NAME, body, 0, 0, -1);
}

// ---- the engine: a process of its own, started again if it dies ----

#define EXIT_LOST 75        // see loop.c
#define EXIT_CANT 78

static pid_t engine;
static sd_event_source *saysSource;
static int engineErr = -1, shared = -1;     // what it prints; the cursor picture, kept here so that the next engine can put back
                                            // a cursor that the last one and its helper left hidden
static int stopping, lost;                  // lost: how often in a row it ended because the desktop was gone
static uint64_t started;                    // when it last did, in us
static uint64_t died[4];                    // the last times it did, in us
static sd_event_source *again;

static int engine_exited(sd_event_source *s, const siginfo_t *si, void *ud);

static int engine_says(sd_event_source *s, int fd, uint32_t rev, void *ud)   // why there is no blur, in plain words
{
    (void)s; (void)rev; (void)ud;
    char why[600];
    ssize_t n = read(fd, why, sizeof why - 1);
    if (n == 0 && s) sd_event_source_set_enabled(s, SD_EVENT_OFF);   // it is gone
    if (n <= 0) return 0;
    why[n] = 0;
    if (why[n - 1] == '\n') why[n - 1] = 0;
    notify(why);
    return 1;
}

static const char *engine_name(void)   // X11 has its own; under Wayland DISPLAY is set too, for older apps
{
    const char *way = getenv("WAYLAND_DISPLAY"), *x = getenv("DISPLAY"), *type = getenv("XDG_SESSION_TYPE");
    return !(way && *way) && x && *x && !(type && !strcmp(type, "wayland")) ? "cursormotionblur-engine-x11" : "cursormotionblur-engine";
}

static void engine_start(void)
{
    if (engine > 0 || stopping) return;
    char path[PATH_MAX + 32], fd[16];
    snprintf(path, sizeof path, "%s/%s", exedir, engine_name());
    snprintf(fd, sizeof fd, "%d", shared);
    int p[2];
    if (pipe2(p, O_CLOEXEC | O_NONBLOCK)) return;
    engine = fork();
    if (engine == 0)
    {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        dup2(p[1], 2);
        setenv("CMB_TRAY", "1", 1);
        if (shared >= 0) { fcntl(shared, F_SETFD, 0); setenv("CMB_SHM_FD", fd, 1); }
        execl(path, path, (char *)NULL);
        dprintf(2, "%s is missing. Install " CMB_NAME " again.\n", path);
        _exit(EXIT_CANT);
    }
    close(p[1]);
    saysSource = sd_event_source_disable_unref(saysSource);
    if (engineErr >= 0) close(engineErr);
    engineErr = p[0];
    sd_event_add_io(ev, &saysSource, engineErr, EPOLLIN, engine_says, NULL);
    sd_event_now(ev, CLOCK_MONOTONIC, &started);
    if (engine > 0) sd_event_add_child(ev, NULL, engine, WEXITED, engine_exited, NULL);
}

static int engine_again(sd_event_source *s, uint64_t t, void *ud) { (void)s; (void)t; (void)ud; engine_start(); return 0; }

static void engine_later(uint64_t us)
{
    again = sd_event_source_unref(again);
    sd_event_add_time_relative(ev, &again, CLOCK_MONOTONIC, us, 0, engine_again, NULL);
}

static int engine_exited(sd_event_source *s, const siginfo_t *si, void *ud)
{
    (void)s; (void)ud;
    engine_says(NULL, engineErr, 0, NULL);
    saysSource = sd_event_source_disable_unref(saysSource);
    engine = 0;
    int code = si->si_code == CLD_EXITED ? si->si_status : -1;
    if (stopping) { sd_event_exit(ev, 0); return 0; }
    if (code == EXIT_CANT) return 0;   // it has said why
    uint64_t now;
    sd_event_now(ev, CLOCK_MONOTONIC, &now);
    if (now - started > 10 * 1000000ull) lost = 0;   // it had worked
    if (code == EXIT_LOST)   // logging out, or the desktop restarts itself
    {
        // An X server doesn't come back within a session, and the tray of the next one needs our place.
        if (strstr(engine_name(), "x11") || ++lost > 5) sd_event_exit(ev, 0); else engine_later(2000000);
        return 0;
    }
    lost = 0;
    fprintf(stderr, "the engine ended (%s %d)\n", code < 0 ? "signal" : "code", si->si_status);
    memmove(died, died + 1, sizeof died - sizeof *died);
    died[3] = now;
    if (died[0] && now - died[0] < 60 * 1000000ull)
    {
        memset(died, 0, sizeof died);
        notify("The blur keeps stopping, so it stays off. Switch Enabled off and on to try again.");
        return 0;
    }
    engine_later(1000000);
    return 0;
}

static int engine_stuck(sd_event_source *s, uint64_t t, void *ud)
{
    (void)s; (void)t; (void)ud;
    if (engine > 0) kill(engine, SIGKILL);
    sd_event_exit(ev, 0);
    return 0;
}

static void quit(void)
{
    if (stopping) return;
    stopping = 1;
    if (engine <= 0) { sd_event_exit(ev, 0); return; }
    kill(engine, SIGTERM);
    sd_event_add_time_relative(ev, NULL, CLOCK_MONOTONIC, 1000000, 0, engine_stuck, NULL);
}

static void enabled_changed(void)
{
    update_menu();
    if (set.enabled && engine <= 0) { lost = 0; engine_start(); }   // it had given up: try again
}

// ---- helpers ----

static void spawn_settings(void)   // detached (double fork): the tray never waits for it
{
    pid_t p = fork();
    if (p < 0) return;
    if (p > 0) { waitpid(p, NULL, 0); return; }
    if (fork() != 0) _exit(0);
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);   // the event loop blocks SIGTERM/SIGINT; don't hand that on
    setsid();
    char path[PATH_MAX + 32];
    snprintf(path, sizeof path, "%s/cursormotionblur-settings", exedir);
    execl(path, path, (char *)NULL);
    execlp("cursormotionblur-settings", "cursormotionblur-settings", (char *)NULL);
    _exit(1);
}

// ---- StatusNotifierItem ----

static int sni_prop(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *m, void *ud, sd_bus_error *err)
{
    (void)b; (void)path; (void)iface; (void)ud; (void)err;
    if (!strcmp(prop, "Category")) return sd_bus_message_append(m, "s", "ApplicationStatus");
    if (!strcmp(prop, "Id")) return sd_bus_message_append(m, "s", "cursormotionblur");
    if (!strcmp(prop, "Title")) return sd_bus_message_append(m, "s", CMB_NAME);
    if (!strcmp(prop, "Status")) return sd_bus_message_append(m, "s", "Active");
    if (!strcmp(prop, "WindowId")) return sd_bus_message_append(m, "i", 0);
    // No icon name: the bar draws the pictures below. A name is looked up in the icon theme, and a bar started before the
    // icon was installed (or one whose theme cache doesn't list it) shows a "missing" picture instead.
    if (!strcmp(prop, "IconName")) return sd_bus_message_append(m, "s", "");
    if (!strcmp(prop, "ItemIsMenu")) return sd_bus_message_append(m, "b", 0);
    if (!strcmp(prop, "Menu")) return sd_bus_message_append(m, "o", "/MenuBar");
    if (!strcmp(prop, "IconPixmap"))
    {
        sd_bus_message_open_container(m, 'a', "(iiay)");
        for (size_t i = 0; i < sizeof icon_pixmaps / sizeof *icon_pixmaps; i++)
        {
            int s = icon_pixmaps[i].size;
            sd_bus_message_open_container(m, 'r', "iiay");
            sd_bus_message_append(m, "ii", s, s);
            sd_bus_message_append_array(m, 'y', icon_pixmaps[i].data, (size_t)s * s * 4);
            sd_bus_message_close_container(m);
        }
        return sd_bus_message_close_container(m);
    }
    if (!strcmp(prop, "ToolTip"))
        return sd_bus_message_append(m, "(sa(iiay)ss)", "cursormotionblur", 0, set.enabled ? CMB_TITLE " - on" : CMB_TITLE " - off", "");
    if (strstr(prop, "Pixmap")) return sd_bus_message_append(m, "a(iiay)", 0);   // Overlay/Attention: none
    return sd_bus_message_append(m, "s", "");                                    // Overlay/Attention icon and movie names
}

static int sni_open(sd_bus_message *m, void *ud, sd_bus_error *err)
{
    (void)ud; (void)err;
    spawn_settings();
    return sd_bus_reply_method_return(m, NULL);
}

static int sni_nothing(sd_bus_message *m, void *ud, sd_bus_error *err)
{
    (void)ud; (void)err;
    return sd_bus_reply_method_return(m, NULL);
}

#define P(n, t) SD_BUS_PROPERTY(n, t, sni_prop, 0, SD_BUS_VTABLE_PROPERTY_CONST)
static const sd_bus_vtable sni_vt[] = {
    SD_BUS_VTABLE_START(0),
    P("Category", "s"), P("Id", "s"), P("Title", "s"), P("WindowId", "i"), P("IconName", "s"), P("IconPixmap", "a(iiay)"),
    P("OverlayIconName", "s"), P("OverlayIconPixmap", "a(iiay)"), P("AttentionIconName", "s"), P("AttentionIconPixmap", "a(iiay)"),
    P("AttentionMovieName", "s"), P("ItemIsMenu", "b"), P("Menu", "o"),
    SD_BUS_PROPERTY("Status", "s", sni_prop, 0, 0),
    SD_BUS_PROPERTY("ToolTip", "(sa(iiay)ss)", sni_prop, 0, 0),
    SD_BUS_METHOD("Activate", "ii", NULL, sni_open, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SecondaryActivate", "ii", NULL, sni_nothing, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ContextMenu", "ii", NULL, sni_nothing, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Scroll", "is", NULL, sni_nothing, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("NewIcon", "", 0), SD_BUS_SIGNAL("NewToolTip", "", 0), SD_BUS_SIGNAL("NewStatus", "s", 0),
    SD_BUS_VTABLE_END
};
#undef P

// ---- dbusmenu: 0 root, 1 Enabled (checkmark), 2 Settings..., 3 separator, 4 Exit ----

static const char *KEYS[] = { "type", "label", "toggle-type", "toggle-state", "children-display" };

static int item_has(int id, const char *k)
{
    if (id == 0) return !strcmp(k, "children-display");
    if (id == 3) return !strcmp(k, "type");
    if (id == 2 || id == 4) return !strcmp(k, "label");
    return id == 1 && (!strcmp(k, "label") || !strcmp(k, "toggle-type") || !strcmp(k, "toggle-state"));
}

static int item_val(sd_bus_message *m, int id, const char *k)   // appends the value as a variant
{
    if (!strcmp(k, "type")) return sd_bus_message_append(m, "v", "s", "separator");
    if (!strcmp(k, "toggle-type")) return sd_bus_message_append(m, "v", "s", "checkmark");
    if (!strcmp(k, "toggle-state")) return sd_bus_message_append(m, "v", "i", set.enabled ? 1 : 0);
    if (!strcmp(k, "children-display")) return sd_bus_message_append(m, "v", "s", "submenu");
    return sd_bus_message_append(m, "v", "s", id == 1 ? "Enabled" : id == 2 ? "Settings..." : "Exit");
}

static int wanted(char **f, const char *k)
{
    if (!f || !*f) return 1;
    for (; *f; f++) if (!strcmp(*f, k)) return 1;
    return 0;
}

static void item_props(sd_bus_message *m, int id, char **f)
{
    sd_bus_message_open_container(m, 'a', "{sv}");
    for (size_t i = 0; i < sizeof KEYS / sizeof *KEYS; i++)
    {
        if (!item_has(id, KEYS[i]) || !wanted(f, KEYS[i])) continue;
        sd_bus_message_open_container(m, 'e', "sv");
        sd_bus_message_append(m, "s", KEYS[i]);
        item_val(m, id, KEYS[i]);
        sd_bus_message_close_container(m);
    }
    sd_bus_message_close_container(m);
}

static void node(sd_bus_message *m, int id, int depth, char **f)
{
    sd_bus_message_open_container(m, 'r', "ia{sv}av");
    sd_bus_message_append(m, "i", id);
    item_props(m, id, f);
    sd_bus_message_open_container(m, 'a', "v");
    if (id == 0 && depth != 0)
        for (int c = 1; c <= 4; c++)
        {
            sd_bus_message_open_container(m, 'v', "(ia{sv}av)");
            node(m, c, depth > 0 ? depth - 1 : depth, f);
            sd_bus_message_close_container(m);
        }
    sd_bus_message_close_container(m);
    sd_bus_message_close_container(m);
}

static void free_strv(char **v) { if (v) { for (char **p = v; *p; p++) free(*p); free(v); } }

static int menu_layout(sd_bus_message *m, void *ud, sd_bus_error *err)
{
    (void)ud; (void)err;
    int id, depth;
    char **f = NULL;
    if (sd_bus_message_read(m, "ii", &id, &depth) < 0 || sd_bus_message_read_strv(m, &f) < 0) return -EINVAL;
    sd_bus_message *r;
    sd_bus_message_new_method_return(m, &r);
    sd_bus_message_append(r, "u", menuRev);
    if (id < 0 || id > 4) id = 0;
    node(r, id, depth, f);
    free_strv(f);
    int ret = sd_bus_send(NULL, r, NULL);
    sd_bus_message_unref(r);
    return ret;
}

static int menu_group_props(sd_bus_message *m, void *ud, sd_bus_error *err)
{
    (void)ud; (void)err;
    char **f = NULL;
    int ids[5], n = 0, id;
    sd_bus_message_enter_container(m, 'a', "i");
    while (sd_bus_message_read(m, "i", &id) > 0 && n < 5) ids[n++] = id;
    sd_bus_message_exit_container(m);
    if (sd_bus_message_read_strv(m, &f) < 0) return -EINVAL;
    sd_bus_message *r;
    sd_bus_message_new_method_return(m, &r);
    sd_bus_message_open_container(r, 'a', "(ia{sv})");
    for (int i = 0; i < n; i++)
    {
        if (ids[i] < 0 || ids[i] > 4) continue;
        sd_bus_message_open_container(r, 'r', "ia{sv}");
        sd_bus_message_append(r, "i", ids[i]);
        item_props(r, ids[i], f);
        sd_bus_message_close_container(r);
    }
    sd_bus_message_close_container(r);
    free_strv(f);
    int ret = sd_bus_send(NULL, r, NULL);
    sd_bus_message_unref(r);
    return ret;
}

static int menu_get_property(sd_bus_message *m, void *ud, sd_bus_error *err)
{
    (void)ud;
    int id;
    const char *k;
    if (sd_bus_message_read(m, "is", &id, &k) < 0) return -EINVAL;
    if (id < 0 || id > 4 || !item_has(id, k)) return sd_bus_error_setf(err, SD_BUS_ERROR_INVALID_ARGS, "no such property");
    sd_bus_message *r;
    sd_bus_message_new_method_return(m, &r);
    item_val(r, id, k);
    int ret = sd_bus_send(NULL, r, NULL);
    sd_bus_message_unref(r);
    return ret;
}

static void update_menu(void)   // Enabled changed: new tooltip, new check mark
{
    sd_bus_message *s;
    if (!bus) return;
    menuRev++;
    sd_bus_emit_signal(bus, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "NewToolTip", "");
    if (sd_bus_message_new_signal(bus, &s, "/MenuBar", MENU_IFACE, "ItemsPropertiesUpdated") >= 0)
    {
        sd_bus_message_open_container(s, 'a', "(ia{sv})");
        sd_bus_message_open_container(s, 'r', "ia{sv}");
        sd_bus_message_append(s, "i", 1);
        sd_bus_message_open_container(s, 'a', "{sv}");
        sd_bus_message_open_container(s, 'e', "sv");
        sd_bus_message_append(s, "s", "toggle-state");
        item_val(s, 1, "toggle-state");
        sd_bus_message_close_container(s);
        sd_bus_message_close_container(s);
        sd_bus_message_close_container(s);
        sd_bus_message_close_container(s);
        sd_bus_message_open_container(s, 'a', "(ias)");
        sd_bus_message_close_container(s);
        sd_bus_send(bus, s, NULL);
        sd_bus_message_unref(s);
    }
    sd_bus_emit_signal(bus, "/MenuBar", MENU_IFACE, "LayoutUpdated", "ui", menuRev, 0);
}

static void set_enabled(int on)   // the file is the truth: take the other settings from it, not from our copy
{
    CmbSettings s;
    cmb_settings_load(&s);
    s.enabled = on;
    cmb_settings_save(&s);
    int changed = set.enabled != on;
    set = s;
    if (changed) enabled_changed();
}

static void menu_action(int id, const char *type)
{
    if (strcmp(type, "clicked")) return;
    if (id == 1) set_enabled(!set.enabled);
    if (id == 2) spawn_settings();
    if (id == 4) quit();
}

static int menu_event(sd_bus_message *m, void *ud, sd_bus_error *err)
{
    (void)ud; (void)err;
    int id;
    const char *type;
    unsigned ts;
    if (sd_bus_message_read(m, "is", &id, &type) < 0 || sd_bus_message_skip(m, "v") < 0 || sd_bus_message_read(m, "u", &ts) < 0) return -EINVAL;
    char t[16];
    snprintf(t, sizeof t, "%s", type);
    int ret = sd_bus_reply_method_return(m, NULL);   // answer first: an Exit stops the loop
    menu_action(id, t);
    return ret;
}

static int menu_event_group(sd_bus_message *m, void *ud, sd_bus_error *err)
{
    (void)ud; (void)err;
    int id[16], n = 0, cur;
    char ty[16][16];
    const char *type;
    unsigned ts;
    if (sd_bus_message_enter_container(m, 'a', "(isvu)") < 0) return -EINVAL;
    while (sd_bus_message_enter_container(m, 'r', "isvu") > 0)
    {
        if (sd_bus_message_read(m, "is", &cur, &type) < 0 || sd_bus_message_skip(m, "v") < 0 || sd_bus_message_read(m, "u", &ts) < 0) return -EINVAL;
        if (n < 16) { id[n] = cur; snprintf(ty[n++], 16, "%s", type); }
        sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
    sd_bus_message *r;
    sd_bus_message_new_method_return(m, &r);
    sd_bus_message_append(r, "ai", 0);
    int ret = sd_bus_send(NULL, r, NULL);
    sd_bus_message_unref(r);
    for (int i = 0; i < n; i++) menu_action(id[i], ty[i]);
    return ret;
}

static int menu_about(sd_bus_message *m, void *ud, sd_bus_error *err)
{
    (void)ud; (void)err;
    return sd_bus_reply_method_return(m, "b", 0);
}

static int menu_about_group(sd_bus_message *m, void *ud, sd_bus_error *err)
{
    (void)ud; (void)err;
    return sd_bus_reply_method_return(m, "aiai", 0, 0);
}

static int menu_prop(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *m, void *ud, sd_bus_error *err)
{
    (void)b; (void)path; (void)iface; (void)ud; (void)err;
    if (!strcmp(prop, "Version")) return sd_bus_message_append(m, "u", 3u);
    if (!strcmp(prop, "TextDirection")) return sd_bus_message_append(m, "s", "ltr");
    if (!strcmp(prop, "Status")) return sd_bus_message_append(m, "s", "normal");
    return sd_bus_message_append(m, "as", 0);   // IconThemePath
}

static const sd_bus_vtable menu_vt[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("Version", "u", menu_prop, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("TextDirection", "s", menu_prop, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Status", "s", menu_prop, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("IconThemePath", "as", menu_prop, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_METHOD_WITH_NAMES("GetLayout", "iias", SD_BUS_PARAM(parentId) SD_BUS_PARAM(recursionDepth) SD_BUS_PARAM(propertyNames),
                             "u(ia{sv}av)", SD_BUS_PARAM(revision) SD_BUS_PARAM(layout), menu_layout, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD_WITH_NAMES("GetGroupProperties", "aias", SD_BUS_PARAM(ids) SD_BUS_PARAM(propertyNames),
                             "a(ia{sv})", SD_BUS_PARAM(properties), menu_group_props, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD_WITH_NAMES("GetProperty", "is", SD_BUS_PARAM(id) SD_BUS_PARAM(name), "v", SD_BUS_PARAM(value), menu_get_property,
                             SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD_WITH_NAMES("Event", "isvu", SD_BUS_PARAM(id) SD_BUS_PARAM(eventId) SD_BUS_PARAM(data) SD_BUS_PARAM(timestamp), "", ,
                             menu_event, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD_WITH_NAMES("EventGroup", "a(isvu)", SD_BUS_PARAM(events), "ai", SD_BUS_PARAM(idErrors), menu_event_group,
                             SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD_WITH_NAMES("AboutToShow", "i", SD_BUS_PARAM(id), "b", SD_BUS_PARAM(needUpdate), menu_about, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD_WITH_NAMES("AboutToShowGroup", "ai", SD_BUS_PARAM(ids), "aiai", SD_BUS_PARAM(updatesNeeded) SD_BUS_PARAM(idErrors),
                             menu_about_group, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL_WITH_NAMES("ItemsPropertiesUpdated", "a(ia{sv})a(ias)", SD_BUS_PARAM(updatedProps) SD_BUS_PARAM(removedProps), 0),
    SD_BUS_SIGNAL_WITH_NAMES("LayoutUpdated", "ui", SD_BUS_PARAM(revision) SD_BUS_PARAM(parent), 0),
    SD_BUS_SIGNAL_WITH_NAMES("ItemActivationRequested", "iu", SD_BUS_PARAM(id) SD_BUS_PARAM(timestamp), 0),
    SD_BUS_VTABLE_END
};

// ---- registering with the host, the settings file, signals ----

static void register_item(void)
{
    sd_bus_call_method_async(bus, NULL, WATCHER, "/StatusNotifierWatcher", WATCHER, "RegisterStatusNotifierItem", NULL, NULL, "s", BUS_NAME);
}

static int watcher_changed(sd_bus_message *m, void *ud, sd_bus_error *err)   // a host (re)appeared, e.g. the bar restarted
{
    (void)ud; (void)err;
    const char *name, *old, *new;
    if (sd_bus_message_read(m, "sss", &name, &old, &new) >= 0 && new[0]) register_item();
    return 0;
}

static int file_changed(sd_event_source *s, int fd, uint32_t rev, void *ud)
{
    (void)s; (void)rev; (void)ud;
    char buf[4096] __attribute__((aligned(8)));
    int hit = 0;
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0)
        for (char *p = buf; p < buf + n; p += sizeof(struct inotify_event) + ((struct inotify_event *)p)->len)
        {
            struct inotify_event *e = (struct inotify_event *)p;
            if (e->len && !strcmp(e->name, "settings.ini")) hit = 1;
        }
    if (hit)
    {
        int was = set.enabled;
        cmb_settings_load(&set);
        if (set.enabled != was) enabled_changed();
    }
    return 0;
}

static int on_signal(sd_event_source *s, const struct signalfd_siginfo *si, void *ud)
{
    (void)s; (void)si; (void)ud;
    quit();
    return 0;
}

int main(int argc, char **argv)
{
    ssize_t n = readlink("/proc/self/exe", exedir, sizeof exedir - 1);
    exedir[n > 0 ? n : 0] = 0;
    char *slash = strrchr(exedir, '/');
    if (slash) *slash = 0;
    signal(SIGPIPE, SIG_IGN);

    if (argc > 1 && !strcmp(argv[1], "--version")) { printf("%s\n", CMB_TITLE); return 0; }
    if (argc > 1 && !strcmp(argv[1], "--toggle"))   // for a shortcut of the desktop; a running copy sees the file change
    {
        cmb_settings_load(&set);
        set.enabled = !set.enabled;
        return !cmb_settings_save(&set);
    }
    if (argc > 1 && strcmp(argv[1], "--settings")) { fprintf(stderr, "usage: cursormotionblur [--toggle | --settings | --version]\n"); return 2; }

    // one copy per desktop session: a second one just shows the window
    char lock[PATH_MAX];
    const char *run = getenv("XDG_RUNTIME_DIR"), *dpy = getenv("WAYLAND_DISPLAY");
    if (!dpy || !*dpy) dpy = getenv("DISPLAY");
    snprintf(lock, sizeof lock, "%s/cursormotionblur-%s.lock", run ? run : "/tmp", dpy ? dpy : "0");
    for (char *c = strrchr(lock, '/') + 1; *c; c++) if (*c == ':') *c = '_';
    int only = open(lock, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (only >= 0 && flock(only, LOCK_EX | LOCK_NB)) { spawn_settings(); return 0; }
    if (sd_bus_open_user(&bus) < 0) bus = NULL;   // no tray icon then, but a blur
    if (bus && sd_bus_request_name(bus, BUS_NAME, 0) < 0) { spawn_settings(); return 0; }
    sigset_t sigs;
    sigemptyset(&sigs);
    sigaddset(&sigs, SIGTERM);
    sigaddset(&sigs, SIGINT);
    sigaddset(&sigs, SIGCHLD);
    sigprocmask(SIG_BLOCK, &sigs, NULL);
    sd_event_default(&ev);
    if (bus) sd_bus_attach_event(bus, ev, 0);
    sd_event_add_signal(ev, NULL, SIGTERM, on_signal, NULL);
    sd_event_add_signal(ev, NULL, SIGINT, on_signal, NULL);

    int firstRun = !cmb_settings_load(&set);
    if (firstRun) cmb_settings_save(&set);   // so the settings window only opens by itself once

    if (bus)
    {
        sd_bus_add_object_vtable(bus, NULL, "/StatusNotifierItem", "org.kde.StatusNotifierItem", sni_vt, NULL);
        sd_bus_add_object_vtable(bus, NULL, "/MenuBar", MENU_IFACE, menu_vt, NULL);
        sd_bus_add_match(bus, NULL, "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',"
                                    "arg0='" WATCHER "'", watcher_changed, NULL);
        register_item();
    }

    char dir[4200];
    int in = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (in >= 0 && cmb_settings_path(dir, sizeof dir, 0) && inotify_add_watch(in, dir, IN_CLOSE_WRITE | IN_MOVED_TO) >= 0)
        sd_event_add_io(ev, NULL, in, EPOLLIN, file_changed, NULL);

    shared = memfd_create("cursormotionblur", MFD_CLOEXEC);
    if (shared >= 0 && ftruncate(shared, sizeof(HelperShared))) { close(shared); shared = -1; }
    engine_start();
    if (firstRun || (argc > 1 && !strcmp(argv[1], "--settings"))) spawn_settings();

    sd_event_loop(ev);

    if (bus)
    {
        sd_bus_release_name(bus, BUS_NAME);
        sd_bus_flush_close_unref(bus);
    }
    sd_event_unref(ev);
    return 0;
}
