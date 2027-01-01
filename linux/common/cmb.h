// CursorMotionBlur for Linux: what the engine, the tray and the settings window share.
//
//   the settings file   ~/.config/CursorMotionBlur/settings.ini, the same Key=Value lines as the Windows app
//   the toggle hotkey   kept as Windows virtual-key codes and MOD_* flags (so the file reads the same everywhere), with
//                       the XKB keysyms they come from and the names shown for them
#pragma once
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#define CMB_NAME    "CursorMotionBlur"
#define CMB_VERSION "2.2.0-beta.1"
#define CMB_TITLE   CMB_NAME " v" CMB_VERSION
#define CMB_REPO    "sidlikesgrapess/CursorMotionBlur"
#define CMB_APP_ID  "io.github.sidlikesgrapess.CursorMotionBlur"   // the settings window's app id (Wayland class)

// MOD_* flags as in the Windows API
#define CMB_MOD_ALT     1
#define CMB_MOD_CONTROL 2
#define CMB_MOD_SHIFT   4

typedef struct
{
    int      enabled;
    int      opacity;           // 1-100: how solid the blur is right behind the pointer, in %
    int      drawSpeedCm;       // 0-50: pointer speed below which no blur is drawn, in cm/s on the main monitor (0: any speed)
    int      trailMs;           // 10-150: how far back in time the blur reaches
    int      hideWhenFast;      // hide the real cursor while moving very fast
    int      hideSpeedCm;       // 20-300: pointer speed above which it is hidden, in cm/s on the main monitor
    int      pauseFullscreen;   // no blur while a fullscreen app or game is in front
    unsigned hotMods, hotKey;   // the global on/off shortcut (CMB_MOD_* flags, Windows virtual key)
} CmbSettings;

static const CmbSettings CMB_DEFAULTS = { 1, 50, 29, 25, 1, 30, 1, CMB_MOD_CONTROL | CMB_MOD_ALT, 'B' };

static inline int cmb_clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// $XDG_CONFIG_HOME/CursorMotionBlur (or ~/.config/...), created if missing; then /settings.ini when file is set.
static inline int cmb_settings_path(char *out, size_t n, int file)
{
    const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    int len;
    if (xdg && xdg[0] == '/') len = snprintf(out, n, "%s/" CMB_NAME, xdg);
    else if (home && home[0]) len = snprintf(out, n, "%s/.config/" CMB_NAME, home);
    else return 0;
    if (len < 0 || (size_t)len + 16 >= n) return 0;
    char parent[4096];
    snprintf(parent, sizeof parent, "%.*s", (int)(strrchr(out, '/') - out), out);
    mkdir(parent, 0755);
    mkdir(out, 0755);
    if (file) strcat(out, "/settings.ini");
    return 1;
}

static const char *const CMB_FILE_KEYS[] = { "Enabled", "TrailOpacity", "DrawSpeedCm", "TrailMs", "HideWhenFast", "HideSpeedCm",
                                              "PauseInFullscreen", "HotkeyMods", "HotkeyKey" };

// The next whole line, however long, without its line end; 0 at the end.
static inline int cmb_line(FILE *f, char **line, size_t *cap)
{
    ssize_t n = getline(line, cap, f);
    if (n <= 0) return 0;
    while (n && ((*line)[n - 1] == '\n' || (*line)[n - 1] == '\r')) (*line)[--n] = 0;
    return 1;
}

// The value into *out, kept within lo..hi; anything that isn't a whole number leaves *out as it is.
static inline void cmb_number(const char *v, int *out, int lo, int hi)
{
    char *end;
    long n = strtol(v, &end, 10);
    if (end == v) return;
    while (*end == ' ' || *end == '\t') end++;
    if (!*end) *out = n < lo ? lo : n > hi ? hi : (int)n;
}

static inline void cmb_bool(const char *v, int *out)
{
    if (!strcasecmp(v, "true")) *out = 1;
    else if (!strcasecmp(v, "false")) *out = 0;
}

// Reads the file over the defaults; 0 if there is no file yet. What is missing or unreadable in it stays at the default.
static inline int cmb_settings_load(CmbSettings *s)
{
    *s = CMB_DEFAULTS;
    char path[4200];
    if (!cmb_settings_path(path, sizeof path, 1)) return 0;
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char *line = NULL;
    size_t cap = 0;
    int mods = 0, key = 0;
    while (cmb_line(f, &line, &cap))
    {
        char *v = strchr(line, '=');
        if (!v) continue;
        *v++ = 0;
        if      (!strcmp(line, "Enabled"))           cmb_bool(v, &s->enabled);
        else if (!strcmp(line, "TrailOpacity"))      cmb_number(v, &s->opacity, 1, 100);
        else if (!strcmp(line, "DrawSpeedCm"))       cmb_number(v, &s->drawSpeedCm, 0, 50);
        else if (!strcmp(line, "TrailMs"))           cmb_number(v, &s->trailMs, 10, 150);
        else if (!strcmp(line, "HideWhenFast"))      cmb_bool(v, &s->hideWhenFast);
        else if (!strcmp(line, "HideSpeedCm"))       cmb_number(v, &s->hideSpeedCm, 20, 300);
        else if (!strcmp(line, "PauseInFullscreen")) cmb_bool(v, &s->pauseFullscreen);
        else if (!strcmp(line, "HotkeyMods"))        cmb_number(v, &mods, 0, 0xFFFF);
        else if (!strcmp(line, "HotkeyKey"))         cmb_number(v, &key, 0, 0xFFFF);
    }
    free(line);
    fclose(f);
    if ((mods & 7) && key > 0 && key <= 0xFF) { s->hotMods = mods & 7; s->hotKey = key; }
    return 1;
}

// The lines of the old file with keys this program doesn't know, in their order.
static inline void cmb_keep_unknown(const char *path, FILE *out)
{
    FILE *f = fopen(path, "r");
    if (!f) return;
    char *line = NULL;
    size_t cap = 0;
    while (cmb_line(f, &line, &cap))
    {
        const char *v = strchr(line, '=');
        if (!v || v == line) continue;
        size_t i = 0, count = sizeof CMB_FILE_KEYS / sizeof *CMB_FILE_KEYS;
        while (i < count && !(strlen(CMB_FILE_KEYS[i]) == (size_t)(v - line) && !memcmp(line, CMB_FILE_KEYS[i], v - line))) i++;
        if (i == count) fprintf(out, "%s\n", line);
    }
    free(line);
    fclose(f);
}

// Writes the whole file: to a temporary one of its own first, then renamed over it, so a reader never sees half a file and
// two programs saving at once don't write into each other's.
static inline int cmb_settings_save(const CmbSettings *s)
{
    char path[4200], tmp[4300];
    if (!cmb_settings_path(path, sizeof path, 1)) return 0;
    snprintf(tmp, sizeof tmp, "%s.XXXXXX", path);
    int fd = mkstemp(tmp);   // not mkostemp: that one needs _GNU_SOURCE, which not every program including this sets
    if (fd < 0) return 0;
    FILE *f = fchmod(fd, 0644) == 0 ? fdopen(fd, "w") : NULL;
    if (!f) { close(fd); remove(tmp); return 0; }
#define CMB_B(x) ((x) ? "True" : "False")
    fprintf(f, "Enabled=%s\nTrailOpacity=%d\nDrawSpeedCm=%d\nTrailMs=%d\nHideWhenFast=%s\nHideSpeedCm=%d\nPauseInFullscreen=%s\nHotkeyMods=%u\nHotkeyKey=%u\n",
            CMB_B(s->enabled), s->opacity, s->drawSpeedCm, s->trailMs, CMB_B(s->hideWhenFast), s->hideSpeedCm, CMB_B(s->pauseFullscreen),
            s->hotMods, s->hotKey);
#undef CMB_B
    cmb_keep_unknown(path, f);
    int ok = fflush(f) == 0 && !ferror(f);
    ok = fclose(f) == 0 && ok;
    if (!ok || rename(tmp, path) != 0) { remove(tmp); return 0; }
    return 1;
}

// ---- hotkey keys: keysym <-> Windows virtual key, and the name shown (as Windows names it) ----

typedef struct { unsigned vk, keysym; const char *name; } CmbKey;

static const CmbKey CMB_KEYS[] = {
    { 0x08, XKB_KEY_BackSpace, "Backspace" }, { 0x09, XKB_KEY_Tab, "Tab" }, { 0x0D, XKB_KEY_Return, "Enter" },
    { 0x0D, XKB_KEY_KP_Enter, "Enter" }, { 0x13, XKB_KEY_Pause, "Pause" }, { 0x1B, XKB_KEY_Escape, "Esc" },
    { 0x20, XKB_KEY_space, "Space" }, { 0x21, XKB_KEY_Prior, "Page Up" }, { 0x22, XKB_KEY_Next, "Page Down" },
    { 0x23, XKB_KEY_End, "End" }, { 0x24, XKB_KEY_Home, "Home" }, { 0x25, XKB_KEY_Left, "Left" }, { 0x26, XKB_KEY_Up, "Up" },
    { 0x27, XKB_KEY_Right, "Right" }, { 0x28, XKB_KEY_Down, "Down" }, { 0x2C, XKB_KEY_Print, "Prnt Scrn" },
    { 0x2D, XKB_KEY_Insert, "Insert" }, { 0x2E, XKB_KEY_Delete, "Delete" },
    // numpad with Num Lock off: the keys they stand for
    { 0x21, XKB_KEY_KP_Prior, "Page Up" }, { 0x22, XKB_KEY_KP_Next, "Page Down" }, { 0x23, XKB_KEY_KP_End, "End" },
    { 0x24, XKB_KEY_KP_Home, "Home" }, { 0x25, XKB_KEY_KP_Left, "Left" }, { 0x26, XKB_KEY_KP_Up, "Up" },
    { 0x27, XKB_KEY_KP_Right, "Right" }, { 0x28, XKB_KEY_KP_Down, "Down" }, { 0x2D, XKB_KEY_KP_Insert, "Insert" },
    { 0x2E, XKB_KEY_KP_Delete, "Delete" }, { 0x0C, XKB_KEY_KP_Begin, "Num 5" },
    { 0x60, XKB_KEY_KP_0, "Num 0" }, { 0x61, XKB_KEY_KP_1, "Num 1" }, { 0x62, XKB_KEY_KP_2, "Num 2" }, { 0x63, XKB_KEY_KP_3, "Num 3" },
    { 0x64, XKB_KEY_KP_4, "Num 4" }, { 0x65, XKB_KEY_KP_5, "Num 5" }, { 0x66, XKB_KEY_KP_6, "Num 6" }, { 0x67, XKB_KEY_KP_7, "Num 7" },
    { 0x68, XKB_KEY_KP_8, "Num 8" }, { 0x69, XKB_KEY_KP_9, "Num 9" }, { 0x6A, XKB_KEY_KP_Multiply, "Num *" },
    { 0x6B, XKB_KEY_KP_Add, "Num +" }, { 0x6D, XKB_KEY_KP_Subtract, "Num -" }, { 0x6E, XKB_KEY_KP_Decimal, "Num Del" },
    { 0x6F, XKB_KEY_KP_Divide, "Num /" }, { 0x90, XKB_KEY_Num_Lock, "Num Lock" }, { 0x91, XKB_KEY_Scroll_Lock, "Scroll Lock" },
    { 0xBA, XKB_KEY_semicolon, ";" }, { 0xBB, XKB_KEY_equal, "=" }, { 0xBC, XKB_KEY_comma, "," }, { 0xBD, XKB_KEY_minus, "-" },
    { 0xBE, XKB_KEY_period, "." }, { 0xBF, XKB_KEY_slash, "/" }, { 0xC0, XKB_KEY_grave, "`" }, { 0xDB, XKB_KEY_bracketleft, "[" },
    { 0xDC, XKB_KEY_backslash, "\\" }, { 0xDD, XKB_KEY_bracketright, "]" }, { 0xDE, XKB_KEY_apostrophe, "'" },
};

// The virtual key for a keysym taken without modifiers (0: not usable as a hotkey).
static inline unsigned cmb_vk_from_keysym(unsigned sym)
{
    if (sym >= XKB_KEY_a && sym <= XKB_KEY_z) return 'A' + (sym - XKB_KEY_a);
    if (sym >= XKB_KEY_A && sym <= XKB_KEY_Z) return sym;
    if (sym >= XKB_KEY_0 && sym <= XKB_KEY_9) return sym;
    if (sym >= XKB_KEY_F1 && sym <= XKB_KEY_F24) return 0x70 + (sym - XKB_KEY_F1);
    for (size_t i = 0; i < sizeof CMB_KEYS / sizeof *CMB_KEYS; i++)
        if (CMB_KEYS[i].keysym == sym) return CMB_KEYS[i].vk;
    return 0;
}

// "Ctrl+Alt+B", like the Windows app shows it.
static inline void cmb_hotkey_text(unsigned mods, unsigned vk, char *out, size_t n)
{
    char name[32] = "";
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) snprintf(name, sizeof name, "%c", (char)vk);
    else if (vk >= 0x70 && vk <= 0x87) snprintf(name, sizeof name, "F%u", vk - 0x70 + 1);
    else
        for (size_t i = 0; i < sizeof CMB_KEYS / sizeof *CMB_KEYS; i++)
            if (CMB_KEYS[i].vk == vk) { snprintf(name, sizeof name, "%s", CMB_KEYS[i].name); break; }
    if (!name[0]) snprintf(name, sizeof name, "Key %u", vk);
    snprintf(out, n, "%s%s%s%s", (mods & CMB_MOD_CONTROL) ? "Ctrl+" : "", (mods & CMB_MOD_ALT) ? "Alt+" : "", (mods & CMB_MOD_SHIFT) ? "Shift+" : "", name);
}
