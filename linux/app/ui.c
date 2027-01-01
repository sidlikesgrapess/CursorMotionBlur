// The settings window (GTK4), mirroring src/ui.c. Every change is written to the settings file at once; the engine and the
// tray watch that file, and so does this window, so changes made elsewhere (the hotkey, the tray menu) show up here.
#include "cmb.h"
#include <gtk/gtk.h>
#include <limits.h>
#include <string.h>
#include <unistd.h>

enum { S_OPACITY, S_DRAW, S_TRAIL, S_SPEED, S_COUNT };

static GtkWidget *win, *cEnabled, *hotBtn, *cHide, *cPause, *cStartup, *updLabel, *updBtn, *bindLabel;
static GtkWidget *sLabel[S_COUNT], *sScale[S_COUNT];
static CmbSettings set;
static int loading;                 // values are being put into the controls: their signals must not save
static int capturing;               // waiting for the new shortcut
static guint swallow;               // hardware key that finished picking: its repeats are eaten (Space would click the button again)
static guint held;                  // hotkey already handled until the key is released (no auto-repeat toggling)
static guint saveTimer, reloadTimer;
static char updMsg[96], updUrl[256];
static int checking;

// ---- file ----

static int *field(int i) { return i == S_OPACITY ? &set.opacity : i == S_DRAW ? &set.drawSpeedCm : i == S_TRAIL ? &set.trailMs : &set.hideSpeedCm; }

static void save(void)
{
    if (saveTimer) { g_source_remove(saveTimer); saveTimer = 0; }
    cmb_settings_save(&set);
}

static gboolean save_now(gpointer d) { (void)d; saveTimer = 0; cmb_settings_save(&set); return G_SOURCE_REMOVE; }

// while dragging, save every ~60 ms (the last value always gets its turn), so the blur follows the slider
static void save_soon(void) { if (!saveTimer) saveTimer = g_timeout_add(60, save_now, NULL); }

static char *autostart_path(void)
{
    const char *x = g_get_user_config_dir();
    return g_build_filename(x, "autostart", "cursormotionblur.desktop", NULL);
}

static char *exe_dir(void)
{
    char p[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
    if (n <= 0) return g_strdup(".");
    p[n] = 0;
    return g_path_get_dirname(p);
}

// A package installs an entry for every user; the user's own file of the same name stands in for it.
static int system_entry(void)
{
    for (const char *const *d = g_get_system_config_dirs(); *d; d++)
    {
        char *p = g_build_filename(*d, "autostart", "cursormotionblur.desktop", NULL);
        int r = g_file_test(p, G_FILE_TEST_EXISTS);
        g_free(p);
        if (r) return 1;
    }
    return 0;
}

static void startup_set(int on)
{
    char *path = autostart_path();
    if (!on && !system_entry()) { unlink(path); g_free(path); return; }
    char *dir = exe_dir(), *tray = g_build_filename(dir, "cursormotionblur", NULL);
    if (!g_file_test(tray, G_FILE_TEST_IS_EXECUTABLE)) { g_free(tray); tray = g_find_program_in_path("cursormotionblur"); }
    char *d = g_path_get_dirname(path);
    g_mkdir_with_parents(d, 0755);
    char *exec = tray && strchr(tray, ' ') ? g_strdup_printf("\"%s\"", tray) : g_strdup(tray ? tray : "cursormotionblur");
    char *text = g_strdup_printf("[Desktop Entry]\nType=Application\nName=" CMB_NAME "\nExec=%s\nIcon=cursormotionblur\nX-GNOME-Autostart-enabled=true\n%s",
                                 exec, on ? "" : "Hidden=true\n");   // Hidden: switches off the system's entry too
    g_file_set_contents(path, text, -1, NULL);
    g_free(text); g_free(exec); g_free(d); g_free(tray); g_free(dir); g_free(path);
}

static int startup_get(void)
{
    char *p = autostart_path();
    GKeyFile *k = g_key_file_new();
    int r = g_file_test(p, G_FILE_TEST_EXISTS)
          ? !(g_key_file_load_from_file(k, p, G_KEY_FILE_NONE, NULL) && g_key_file_get_boolean(k, "Desktop Entry", "Hidden", NULL))
          : system_entry();
    g_key_file_free(k);
    g_free(p);
    return r;
}

// ---- showing values ----

// Under Hyprland the desktop owns global shortcuts: the line that binds the chosen one, for the config in use.
static void show_bind(void)
{
    if (!bindLabel) return;
    char key[32] = "";
    unsigned vk = set.hotKey;
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) snprintf(key, sizeof key, "%c", (char)vk);
    else if (vk >= 0x70 && vk <= 0x87) snprintf(key, sizeof key, "F%u", vk - 0x70 + 1);
    else
        for (size_t i = 0; i < sizeof CMB_KEYS / sizeof *CMB_KEYS; i++)
            if (CMB_KEYS[i].vk == vk) { snprintf(key, sizeof key, "%s", gdk_keyval_name(CMB_KEYS[i].keysym)); break; }
    int c = set.hotMods & CMB_MOD_CONTROL, a = set.hotMods & CMB_MOD_ALT, s = set.hotMods & CMB_MOD_SHIFT;
    char *lua = g_build_filename(g_get_user_config_dir(), "hypr", "hyprland.lua", NULL);
    char *line = g_file_test(lua, G_FILE_TEST_EXISTS)
        ? g_strdup_printf("hl.bind(\"%s%s%s%s\", hl.dsp.exec_cmd(\"cursormotionblur --toggle\"))", c ? "CTRL + " : "", a ? "ALT + " : "", s ? "SHIFT + " : "", key)
        : g_strdup_printf("bind = %s%s%s, %s, exec, cursormotionblur --toggle", c ? "CTRL " : "", a ? "ALT " : "", s ? "SHIFT" : "", key);
    char *text = g_strdup_printf("To use it everywhere, add this to your Hyprland config:\n%s", line);
    gtk_label_set_text(GTK_LABEL(bindLabel), text);
    g_free(text); g_free(line); g_free(lua);
}

static void show_hotkey(void)
{
    char t[64];
    cmb_hotkey_text(set.hotMods, set.hotKey, t, sizeof t);
    gtk_button_set_label(GTK_BUTTON(hotBtn), capturing ? "Press new keys..." : t);
    show_bind();
}

static void show_labels(void)
{
    char t[96];
    snprintf(t, sizeof t, "Trail opacity: %d%%", set.opacity);   gtk_label_set_text(GTK_LABEL(sLabel[S_OPACITY]), t);
    if (set.drawSpeedCm) snprintf(t, sizeof t, "Minimum blur speed: %d cm/s on the main screen", set.drawSpeedCm);
    else snprintf(t, sizeof t, "Minimum blur speed: none, blur at any speed");
    gtk_label_set_text(GTK_LABEL(sLabel[S_DRAW]), t);
    snprintf(t, sizeof t, "Trail length: %d ms", set.trailMs);   gtk_label_set_text(GTK_LABEL(sLabel[S_TRAIL]), t);
    snprintf(t, sizeof t, "Hide above speed: %d cm/s on the main screen", set.hideSpeedCm); gtk_label_set_text(GTK_LABEL(sLabel[S_SPEED]), t);
}

static void show_update(void)
{
    char t[128];
    snprintf(t, sizeof t, "Version " CMB_VERSION);
    gtk_label_set_text(GTK_LABEL(updLabel), updMsg[0] ? updMsg : t);
    gtk_button_set_label(GTK_BUTTON(updBtn), updUrl[0] ? "Download" : "Check for updates");
    gtk_widget_set_sensitive(updBtn, !checking);
}

static void load_values(void)
{
    loading++;
    gtk_check_button_set_active(GTK_CHECK_BUTTON(cEnabled), set.enabled);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(cHide), set.hideWhenFast);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(cPause), set.pauseFullscreen);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(cStartup), startup_get());
    for (int i = 0; i < S_COUNT; i++) gtk_range_set_value(GTK_RANGE(sScale[i]), *field(i));
    gtk_widget_set_sensitive(sScale[S_SPEED], set.hideWhenFast);
    show_hotkey();
    show_labels();
    loading--;
}

// ---- the file changed elsewhere ----

static gboolean reload_now(gpointer d)
{
    (void)d;
    reloadTimer = 0;
    if (saveTimer) return G_SOURCE_REMOVE;   // our own write is still due: it wins
    CmbSettings s;
    cmb_settings_load(&s);
    if (memcmp(&s, &set, sizeof s)) { set = s; load_values(); }   // our own writes come back equal, so a drag isn't disturbed
    return G_SOURCE_REMOVE;
}

static void file_changed(GFileMonitor *m, GFile *f, GFile *other, GFileMonitorEvent ev, gpointer d)
{
    (void)m; (void)ev; (void)d;
    char *a = f ? g_file_get_basename(f) : NULL, *b = other ? g_file_get_basename(other) : NULL;   // rename-over: the name is on one of them
    if ((a && !strcmp(a, "settings.ini")) || (b && !strcmp(b, "settings.ini")))
    {
        if (reloadTimer) g_source_remove(reloadTimer);
        reloadTimer = g_timeout_add(100, reload_now, NULL);
    }
    g_free(a); g_free(b);
}

// ---- update check: the releases page redirects to the newest version's tag (no API, so no rate limit) ----

static void update_done(GObject *src, GAsyncResult *res, gpointer d)
{
    (void)d;
    GBytes *out = NULL;
    int ok = g_subprocess_communicate_finish(G_SUBPROCESS(src), res, &out, NULL, NULL) && g_subprocess_get_if_exited(G_SUBPROCESS(src)) &&
             g_subprocess_get_exit_status(G_SUBPROCESS(src)) == 0 && out;
    char *text = ok ? g_strndup(g_bytes_get_data(out, NULL), g_bytes_get_size(out)) : NULL;
    if (out) g_bytes_unref(out);
    int status = 0;
    char loc[256] = "";
    if (text)
    {
        char **lines = g_strsplit(text, "\n", -1);
        for (char **l = lines; *l; l++)
        {
            g_strchomp(*l);
            if (!strncmp(*l, "HTTP/", 5) && strchr(*l, ' ')) status = atoi(strchr(*l, ' '));
            else if (!g_ascii_strncasecmp(*l, "location:", 9)) snprintf(loc, sizeof loc, "%s", g_strstrip(*l + 9));
        }
        g_strfreev(lines);
    }
    const char *tag = strstr(loc, "/tag/v");
    int a = 0, b = 0, c = 0, x = 0, y = 0, z = 0;
    updUrl[0] = 0;
    if (!ok) snprintf(updMsg, sizeof updMsg, "Can't check (offline?)");
    else if (status == 403 || status == 429) snprintf(updMsg, sizeof updMsg, "GitHub is busy, try later");
    else if (!tag || sscanf(tag + 6, "%d.%d.%d", &a, &b, &c) < 2) snprintf(updMsg, sizeof updMsg, "Couldn't read version");
    else
    {
        sscanf(CMB_VERSION, "%d.%d.%d", &x, &y, &z);
        int release = c == z && strchr(CMB_VERSION, '-') && !strchr(tag, '-');   // newer than its own pre-release
        if (a != x ? a > x : b != y ? b > y : c > z || release)
        {
            snprintf(updMsg, sizeof updMsg, "v%.20s is available", tag + 6);
            snprintf(updUrl, sizeof updUrl, "%s", loc);
        }
        else snprintf(updMsg, sizeof updMsg, "Up to date (v" CMB_VERSION ")");
    }
    g_free(text);
    g_object_unref(src);
    checking = 0;
    show_update();
}

static void launch_done(GObject *src, GAsyncResult *res, gpointer d) { (void)d; gtk_uri_launcher_launch_finish(GTK_URI_LAUNCHER(src), res, NULL); g_object_unref(src); }

static void on_update(GtkButton *b, gpointer d)
{
    (void)b; (void)d;
    if (updUrl[0])
    {
        GtkUriLauncher *l = gtk_uri_launcher_new(updUrl);
        gtk_uri_launcher_launch(l, GTK_WINDOW(win), NULL, launch_done, NULL);
        return;
    }
    if (checking) return;
    GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL,
                                      "curl", "-sI", "--max-time", "8", "https://github.com/" CMB_REPO "/releases/latest", NULL);
    if (!p) { snprintf(updMsg, sizeof updMsg, "Can't check (offline?)"); show_update(); return; }
    checking = 1;
    snprintf(updMsg, sizeof updMsg, "Checking...");
    show_update();
    g_subprocess_communicate_async(p, NULL, NULL, update_done, NULL);
}

// ---- hotkey picking ----

static void cancel_capture(void)
{
    if (!capturing) return;
    capturing = 0;
    show_hotkey();
}

static int is_modifier(guint k)
{
    return (k >= GDK_KEY_Shift_L && k <= GDK_KEY_Hyper_R) || k == GDK_KEY_ISO_Level3_Shift || k == GDK_KEY_ISO_Level5_Shift || k == GDK_KEY_Mode_switch;
}

static void capture(GtkEventControllerKey *c, guint keycode, GdkModifierType state)
{
    unsigned mods = ((state & GDK_CONTROL_MASK) ? CMB_MOD_CONTROL : 0) | ((state & GDK_ALT_MASK) ? CMB_MOD_ALT : 0) | ((state & GDK_SHIFT_MASK) ? CMB_MOD_SHIFT : 0);
    if (!mods) return;   // without Ctrl, Alt or Shift it would fire while typing in any program
    GdkEvent *e = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(c));
    guint sym = 0;
    // the key as the layout names it with no modifier held, so Shift+1 is "Shift+1", not "Shift+!"
    if (!e || !gdk_display_translate_key(gtk_widget_get_display(win), keycode, 0, gdk_key_event_get_layout(e), &sym, NULL, NULL, NULL)) return;
    unsigned vk = cmb_vk_from_keysym(sym);
    if (!vk) return;
    capturing = 0;
    swallow = keycode;
    set.hotMods = mods; set.hotKey = vk;
    save();
    show_hotkey();
}

static gboolean key_pressed(GtkEventControllerKey *c, guint keyval, guint keycode, GdkModifierType state, gpointer d)
{
    (void)d;
    if (swallow) return TRUE;
    if (capturing)
    {
        if (keyval == GDK_KEY_Escape) { cancel_capture(); swallow = keycode; }
        else if (!is_modifier(keyval)) capture(c, keycode, state);   // modifier-only: wait for the real key
        return TRUE;
    }
    if (keyval == GDK_KEY_Escape) { gtk_window_close(GTK_WINDOW(win)); return TRUE; }
    // a shortcut the desktop hasn't taken for itself arrives here, so it toggles here
    unsigned mods = ((state & GDK_CONTROL_MASK) ? CMB_MOD_CONTROL : 0) | ((state & GDK_ALT_MASK) ? CMB_MOD_ALT : 0) | ((state & GDK_SHIFT_MASK) ? CMB_MOD_SHIFT : 0);
    GdkEvent *e = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(c));
    guint sym = 0;
    if (mods == set.hotMods && !(state & GDK_SUPER_MASK) && e &&
        gdk_display_translate_key(gtk_widget_get_display(win), keycode, 0, gdk_key_event_get_layout(e), &sym, NULL, NULL, NULL) &&
        cmb_vk_from_keysym(sym) == set.hotKey)
    {
        if (held != keycode) { held = keycode; gtk_check_button_set_active(GTK_CHECK_BUTTON(cEnabled), !set.enabled); }   // its handler saves
        return TRUE;
    }
    return FALSE;
}

static void key_released(GtkEventControllerKey *c, guint keyval, guint keycode, GdkModifierType state, gpointer d)
{
    (void)c; (void)keyval; (void)state; (void)d;
    if (swallow == keycode) swallow = 0;
    if (held == keycode) held = 0;
}

static void on_hotkey(GtkButton *b, gpointer d)
{
    (void)d;
    capturing = 1;
    show_hotkey();
    gtk_widget_grab_focus(GTK_WIDGET(b));
}

static void on_active(GObject *o, GParamSpec *p, gpointer d)   // losing focus cancels picking
{
    (void)p; (void)d;
    if (!gtk_window_is_active(GTK_WINDOW(o))) { cancel_capture(); swallow = 0; held = 0; }
}

static void on_hot_leave(GtkEventControllerFocus *c, gpointer d) { (void)c; (void)d; cancel_capture(); }

// ---- controls ----

static void on_enabled(GtkCheckButton *b, gpointer d) { (void)d; if (loading) return; set.enabled = gtk_check_button_get_active(b); save(); }
static void on_hide(GtkCheckButton *b, gpointer d)
{
    (void)d;
    if (loading) return;
    set.hideWhenFast = gtk_check_button_get_active(b);
    gtk_widget_set_sensitive(sScale[S_SPEED], set.hideWhenFast);
    save();
}
static void on_pause(GtkCheckButton *b, gpointer d) { (void)d; if (loading) return; set.pauseFullscreen = gtk_check_button_get_active(b); save(); }
static void on_startup(GtkCheckButton *b, gpointer d) { (void)d; if (loading) return; startup_set(gtk_check_button_get_active(b)); }

static void on_scale(GtkRange *r, gpointer d)
{
    if (loading) return;
    *field(GPOINTER_TO_INT(d)) = (int)gtk_range_get_value(r);
    show_labels();
    save_soon();
}

static void on_reset(GtkButton *b, gpointer d)   // everything except on/off
{
    (void)b; (void)d;
    int on = set.enabled;
    set = CMB_DEFAULTS;
    set.enabled = on;
    save();
    load_values();
}

static void on_close(GtkButton *b, gpointer d) { (void)b; (void)d; gtk_window_close(GTK_WINDOW(win)); }

static gboolean on_close_request(GtkWindow *w, gpointer d)
{
    (void)w; (void)d;
    if (saveTimer) save();
    return FALSE;
}

static GtkWidget *check(GtkWidget *box, const char *text, GCallback cb)
{
    GtkWidget *c = gtk_check_button_new_with_label(text);
    g_signal_connect(c, "toggled", cb, NULL);
    gtk_box_append(GTK_BOX(box), c);
    return c;
}

static void slider(GtkWidget *box, int i, int lo, int hi, int tick)
{
    sLabel[i] = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(sLabel[i]), 0);
    sScale[i] = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, lo, hi, 1);
    gtk_scale_set_draw_value(GTK_SCALE(sScale[i]), FALSE);
    gtk_range_set_increments(GTK_RANGE(sScale[i]), tick / 5 > 1 ? tick / 5 : 1, tick);
    for (int v = (lo + tick - 1) / tick * tick; v <= hi; v += tick) gtk_scale_add_mark(GTK_SCALE(sScale[i]), v, GTK_POS_BOTTOM, NULL);
    g_signal_connect(sScale[i], "value-changed", G_CALLBACK(on_scale), GINT_TO_POINTER(i));
    gtk_box_append(GTK_BOX(box), sLabel[i]);
    gtk_box_append(GTK_BOX(box), sScale[i]);
}

static GtkWidget *row(GtkWidget *box, GtkWidget *left, GtkWidget *right)
{
    GtkWidget *r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_hexpand(left, TRUE);
    gtk_widget_set_halign(right, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(r), left);
    gtk_box_append(GTK_BOX(r), right);
    gtk_box_append(GTK_BOX(box), r);
    return r;
}

static void activate(GtkApplication *app, gpointer d)
{
    (void)d;
    if (win) { gtk_window_present(GTK_WINDOW(win)); return; }
    char *dir = exe_dir(), *icons = g_build_filename(dir, "..", "data", "icons", NULL);
    gtk_icon_theme_add_search_path(gtk_icon_theme_get_for_display(gdk_display_get_default()), icons);   // running from the build tree
    g_free(icons); g_free(dir);

    win = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(win), CMB_TITLE);
    gtk_window_set_resizable(GTK_WINDOW(win), FALSE);
    gtk_window_set_icon_name(GTK_WINDOW(win), "cursormotionblur");

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_size_request(box, 300, -1);
    gtk_widget_set_margin_top(box, 12); gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12); gtk_widget_set_margin_end(box, 12);
    gtk_window_set_child(GTK_WINDOW(win), box);

    cEnabled = check(box, "Enable motion blur", G_CALLBACK(on_enabled));
    GtkWidget *l = gtk_label_new("Toggle hotkey");
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    hotBtn = gtk_button_new();
    g_signal_connect(hotBtn, "clicked", G_CALLBACK(on_hotkey), NULL);
    GtkEventController *fc = gtk_event_controller_focus_new();
    g_signal_connect(fc, "leave", G_CALLBACK(on_hot_leave), NULL);
    gtk_widget_add_controller(hotBtn, fc);
    row(box, l, hotBtn);
    if (g_getenv("HYPRLAND_INSTANCE_SIGNATURE"))
    {
        bindLabel = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(bindLabel), 0);
        gtk_label_set_wrap(GTK_LABEL(bindLabel), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(bindLabel), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_max_width_chars(GTK_LABEL(bindLabel), 36);
        gtk_label_set_selectable(GTK_LABEL(bindLabel), TRUE);   // to copy it
        gtk_box_append(GTK_BOX(box), bindLabel);
    }
    slider(box, S_OPACITY, 1, 100, 10);
    slider(box, S_DRAW, 0, 50, 5);
    slider(box, S_TRAIL, 10, 150, 10);
    cHide = check(box, "Hide the real cursor when moving very fast", G_CALLBACK(on_hide));
    slider(box, S_SPEED, 20, 300, 20);
    cPause = check(box, "Pause in fullscreen apps and games", G_CALLBACK(on_pause));
    cStartup = check(box, "Launch " CMB_NAME " when you log in", G_CALLBACK(on_startup));
    updLabel = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(updLabel), 0);
    gtk_label_set_ellipsize(GTK_LABEL(updLabel), PANGO_ELLIPSIZE_END);
    updBtn = gtk_button_new();
    g_signal_connect(updBtn, "clicked", G_CALLBACK(on_update), NULL);
    GtkWidget *ur = row(box, updLabel, updBtn);
    gtk_widget_set_margin_top(ur, 6);
    GtkWidget *reset = gtk_button_new_with_label("Reset to defaults"), *close = gtk_button_new_with_label("Close");
    g_signal_connect(reset, "clicked", G_CALLBACK(on_reset), NULL);
    g_signal_connect(close, "clicked", G_CALLBACK(on_close), NULL);
    GtkWidget *br = row(box, reset, close);
    gtk_widget_set_margin_top(br, 6);
    gtk_widget_set_halign(reset, GTK_ALIGN_START);
    gtk_window_set_default_widget(GTK_WINDOW(win), close);

    cmb_settings_load(&set);
    load_values();
    show_update();

    GtkEventController *kc = gtk_event_controller_key_new();   // capture phase: sees the keys before the focused button does
    gtk_event_controller_set_propagation_phase(kc, GTK_PHASE_CAPTURE);
    g_signal_connect(kc, "key-pressed", G_CALLBACK(key_pressed), NULL);
    g_signal_connect(kc, "key-released", G_CALLBACK(key_released), NULL);
    gtk_widget_add_controller(win, kc);
    g_signal_connect(win, "notify::is-active", G_CALLBACK(on_active), NULL);
    g_signal_connect(win, "close-request", G_CALLBACK(on_close_request), NULL);

    char path[4200];
    if (cmb_settings_path(path, sizeof path, 0))
    {
        GFile *f = g_file_new_for_path(path);
        GFileMonitor *m = g_file_monitor_directory(f, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
        if (m) g_signal_connect(m, "changed", G_CALLBACK(file_changed), NULL);   // lives as long as the app
        g_object_unref(f);
    }
    gtk_window_present(GTK_WINDOW(win));
}

int main(int argc, char **argv)
{
    GtkApplication *app = gtk_application_new(CMB_APP_ID, 0);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    int r = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return r;
}
