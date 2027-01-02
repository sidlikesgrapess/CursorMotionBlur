// Which graphics card cursor.c looks at, with pretend ones: a sleeping card must never be opened, and one plugged in later is found.
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

static struct { int there, asleep, lit, cursor, opened; } c[16];   // lit: drives a screen; cursor: shows it
static int fdOf[16];
static int Card(int fd) { for (int i = 0; i < 16; i++) if (fdOf[i] == fd) return i; return -1; }
static int f_open(const char *p, int fl)
{
    int i;
    char how[32] = "";
    if (sscanf(p, "/sys/class/drm/card%d/%*s", &i) == 1)
    {
        if (!c[i].there) return -1;
        strcpy(how, c[i].asleep ? "suspended\n" : "active\n");
        int f = memfd_create("status", 0);
        if (write(f, how, strlen(how)) < 0) return -1;
        lseek(f, 0, SEEK_SET);
        return f;
    }
    if (sscanf(p, "/dev/dri/card%d", &i) != 1 || !c[i].there) return -1;
    c[i].opened++;
    return fdOf[i] = open("/dev/null", fl);
}
static int f_access(const char *p, int m) { (void)m; int i; return sscanf(p, "/dev/dri/card%d", &i) == 1 && c[i].there ? 0 : -1; }
static drmModePlaneRes *f_res(int fd)
{ (void)fd; static uint32_t id[2] = { 1, 2 }; static drmModePlaneRes r; r.count_planes = 2; r.planes = id; return &r; }   // 1 the picture, 2 the cursor
static drmModeObjectProperties *f_props(int fd, uint32_t plane, uint32_t t)
{
    (void)t;
    static uint32_t p[5] = { 1, 2, 3, 4, 5 };
    static uint64_t v[5];
    static drmModeObjectProperties o;
    int i = Card(fd);
    if (i < 0) return NULL;
    v[0] = plane == 2 ? DRM_PLANE_TYPE_CURSOR : DRM_PLANE_TYPE_PRIMARY;
    v[1] = v[2] = plane == 2 ? c[i].cursor : c[i].lit;
    o.count_props = 5; o.props = p; o.prop_values = v;
    return &o;
}
static drmModePropertyRes *f_prop(int fd, uint32_t i)
{
    (void)fd;
    static const char *const names[] = { "", "type", "FB_ID", "CRTC_ID", "CRTC_X", "CRTC_Y" };
    static drmModePropertyRes r;
    r.prop_id = i; strcpy(r.name, names[i]);
    return &r;
}

#define open(...) f_open(__VA_ARGS__)
#define access f_access
#define drmIsMaster(c) 0
#define drmDropMaster(c) 0
#define drmSetClientCap(a, b, c) 0
#define drmModeGetPlaneResources f_res
#define drmModeFreePlaneResources(x)
#define drmModeObjectGetProperties f_props
#define drmModeFreeObjectProperties(x)
#define drmModeGetProperty f_prop
#define drmModeFreeProperty(x)
#define drmModeGetResources(c) NULL
#define drmModeGetCrtc(a, b) NULL
#include "../app/cursor.c"
double Ov_PxPerCm(const char *output) { (void)output; return 0; }

static int fails;
#define CHECK(c, ...) do { int ok_ = (c); fails += !ok_; printf("%s ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)
static int Start(void)
{
    char err[200];
    if (card >= 0) close(card);
    card = active = -1; nPlanes = sure = showing = 0;
    for (int i = 0; i < 16; i++) c[i].opened = 0;
    return Cur_Open(err, sizeof err);
}
static int Pause(int n) { CurState s; int ok = 1; while (n--) { ok &= Cur_Poll(&s); Cur_Idle(); } return ok & Cur_Poll(&s) ? showing : -1; }

int main(void)
{
    memset(fdOf, -1, sizeof fdOf);
    c[0].there = c[0].lit = c[0].cursor = 1; c[1].there = c[1].asleep = 1;
    CHECK(Start() && !strcmp(cardPath, "/dev/dri/card0") && !c[1].opened, "a second card sleeps: not woken at the start");
    c[0].cursor = 0;
    CHECK(Pause(10) == 0 && !c[1].opened && !strcmp(cardPath, "/dev/dri/card0"), "nor in 10 pauses with the cursor hidden (%d times)", c[1].opened);
    c[0].cursor = 1; CHECK(Pause(1) == 1, "the cursor is back: seen");
    c[0].cursor = 0; c[1].asleep = 0; c[1].lit = c[1].cursor = 1;
    CHECK(Pause(1) == 1 && !strcmp(cardPath, "/dev/dri/card1"), "it wakes and has the cursor: followed");

    memset(c, 0, sizeof c); c[0].there = c[0].lit = c[0].cursor = 1;
    Start(); int once = c[0].opened; c[0].cursor = 0; Pause(5);
    CHECK(c[0].opened == once, "one card: not opened again in every pause (%d)", c[0].opened - once);
    c[1].there = c[1].lit = c[1].cursor = 1;
    CHECK(Pause(1) == 1 && !strcmp(cardPath, "/dev/dri/card1"), "a card plugged in later has the cursor: followed");

    memset(c, 0, sizeof c); c[0].there = c[0].asleep = 1;
    CHECK(Start() && Pause(3) == 0 && !c[0].opened, "the only card sleeps, all screens off: waits for it (%d times woken)", c[0].opened);
    c[0].asleep = 0; c[0].lit = c[0].cursor = 1; CHECK(Pause(1) == 1, "and finds it when it wakes");
    memset(c, 0, sizeof c); CHECK(!Start(), "no card at all: said so");
    printf(fails ? "%d failures\n" : "all good\n", fails);
    return fails != 0;
}
