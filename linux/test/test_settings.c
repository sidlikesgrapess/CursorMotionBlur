// Checks the settings file (common/cmb.h): round trip, bad files, and several programs saving at once. Uses a folder of its own.
#include "../common/cmb.h"
#include <dirent.h>
#include <sys/wait.h>

static int fails;
#define CHECK(c, ...) do { int ok_ = (c); fails += !ok_; printf("%s ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

static char path[4200];

static void put(const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f || fputs(text, f) < 0 || fclose(f)) exit(2);
}

static const char *get(void)
{
    static char buf[16384];
    FILE *f = fopen(path, "r");
    size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    buf[n] = 0;
    if (f) fclose(f);
    return buf;
}

static int same(const CmbSettings *a, const CmbSettings *b) { return !memcmp(a, b, sizeof *a); }

// settings that all follow from k, so a mix of two saves or a fallback to a default shows
static CmbSettings numbered(int k)
{
    CmbSettings s = { k & 1, 60 + k, 1 + k, 40 + k, !(k & 1), 100 + k, k & 1, CMB_MOD_SHIFT, 'C' + k };
    return s;
}

static int files_in(const char *dir)
{
    int n = 0;
    DIR *d = opendir(dir);
    if (!d) return -1;
    for (struct dirent *e; (e = readdir(d));) n += strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
    closedir(d);
    return n;
}

int main(void)
{
    char home[4096], dir[4200];
    const char *tmp = getenv("TMPDIR");
    snprintf(home, sizeof home, "%s/cmb-settings-XXXXXX", tmp && tmp[0] == '/' ? tmp : "/tmp");
    if (!mkdtemp(home) || setenv("XDG_CONFIG_HOME", home, 1) || !cmb_settings_path(path, sizeof path, 1) || !cmb_settings_path(dir, sizeof dir, 0)) return 2;

    CmbSettings s, d = CMB_DEFAULTS;
    CHECK(!cmb_settings_load(&s) && same(&s, &d), "no file: defaults");

    CmbSettings all = { 0, 77, 0, 150, 0, 300, 0, CMB_MOD_SHIFT | CMB_MOD_ALT, 0x70 };
    CHECK(cmb_settings_save(&all) && cmb_settings_load(&s) && same(&s, &all), "all values come back");
    struct stat st;
    CHECK(!stat(path, &st) && (st.st_mode & 0777) == 0644, "the file is 0644");

    put("");
    CHECK(cmb_settings_load(&s) && same(&s, &d), "empty file: defaults");
    put("\x01\x02 garbage\n=\n===\nEnabled=\nTrailOpacity=abc\nTrailMs=12x\nHideWhenFast=Fal\nHotkeyKey=999999999999\nHotkeyMods=3\n");
    CHECK(cmb_settings_load(&s) && same(&s, &d), "garbage: defaults");
    put("Enabled=False\nTrailMs=\nTrailOpacity=70");
    CmbSettings half = d;
    half.enabled = 0;
    half.opacity = 70;
    CHECK(cmb_settings_load(&s) && same(&s, &half), "a value missing, no newline at the end: the rest counts");
    put("Enabled=False\r\nTrailOpacity=70\r\n");
    CHECK(cmb_settings_load(&s) && same(&s, &half), "Windows line ends");

    char longLine[1200];
    memset(longLine, 'x', sizeof longLine);
    memcpy(longLine, "Note=", 5);
    strcpy(longLine + 1000, "TrailOpacity=5\n");
    put(longLine);
    CHECK(cmb_settings_load(&s) && same(&s, &d), "a long line is one line");
    CHECK(cmb_settings_save(&s) && strstr(get(), longLine), "a long unknown line survives a save whole");

    put("Zeta=1\nTrailMs=40\n; a comment\nAlpha=two words\n");
    CHECK(cmb_settings_load(&s) && cmb_settings_save(&s) && cmb_settings_save(&s), "save over unknown keys");
    CHECK(strstr(get(), "HotkeyKey=66\nZeta=1\nAlpha=two words\n") && !strstr(strstr(get(), "Zeta") + 1, "Zeta") && s.trailMs == 40,
          "unknown keys stay, in order, after the known ones");

    put("TrailOpacity=1000\nDrawSpeedCm=-5\nTrailMs=1\nHideSpeedCm=99999999999999999999\nHotkeyMods=11\nHotkeyKey=65\n");
    cmb_settings_load(&s);
    CHECK(s.opacity == 100 && s.drawSpeedCm == 0 && s.trailMs == 10 && s.hideSpeedCm == 300 && s.hotMods == 3 && s.hotKey == 'A',
          "out-of-range values are clamped");

    CmbSettings first = numbered(0);
    put("Other=kept\n");
    cmb_settings_save(&first);
    fflush(stdout);
    int running = 8, childFails = 0;
    for (int k = 0; k < 8; k++)
    {
        pid_t p = fork();
        if (p < 0) return 2;
        if (p) continue;
        CmbSettings mine = numbered(k);
        for (int i = 0; i < 200; i++)
            if (!cmb_settings_save(&mine)) _exit(1);
        _exit(0);
    }
    long loads = 0, bad = 0;
    while (running)
    {
        int ok = cmb_settings_load(&s) && s.opacity >= 60 && s.opacity < 68;
        if (ok) { CmbSettings want = numbered(s.opacity - 60); ok = same(&s, &want); }
        bad += !ok;
        loads++;
        int status;
        while (running && waitpid(-1, &status, WNOHANG) > 0) { running--; childFails += !WIFEXITED(status) || WEXITSTATUS(status); }
    }
    CHECK(!childFails, "8 processes saved 200 times each");
    CHECK(!bad, "%ld loads meanwhile, %ld bad", loads, bad);
    CHECK(strstr(get(), "Other=kept\n") != NULL, "the unknown key is still there");
    CHECK(files_in(dir) == 1, "no temporary files left");

    remove(path);
    rmdir(dir);
    rmdir(home);
    printf("%s\n", fails ? "FAILED" : "all ok");
    return fails != 0;
}
