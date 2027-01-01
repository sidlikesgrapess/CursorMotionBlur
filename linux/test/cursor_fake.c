// Stands in for cursor.c in a hidden desktop, which has no display driver: the position comes from Hyprland, or from the file
// CMB_FAKE_POS that vpointer writes, with the outputs in CMB_FAKE_OUTPUTS ("name x y w h scale;...", logical position, real size); the
// picture is a plain square. Each hiding (1) and showing (0) is written to CMB_FAKE_LOG, with the time.
#include "../app/app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <time.h>

static uint32_t px[24 * 24];
static Sprite sp = { 24, 24, 0, 0, 24, 1, px };

int Cur_Open(char *err, int n) { (void)err; (void)n; for (int i = 0; i < 24 * 24; i++) px[i] = 0xFFFF0000; return 1; }
static int FromFile(const char *path, CurState *s)
{
    double p[2] = { 0, 0 };
    FILE *f = fopen(path, "rb");
    if (!f) return 1;   // nothing has moved yet
    size_t got = fread(p, sizeof *p, 2, f);
    fclose(f);
    char name[32];
    int x, y, w, h, n;
    double k;
    for (const char *o = getenv("CMB_FAKE_OUTPUTS"); got == 2 && o && sscanf(o, "%31s %d %d %d %d %lf;%n", name, &x, &y, &w, &h, &k, &n) == 6; o += n)
        if (p[0] >= x && p[1] >= y && p[0] < x + w / k && p[1] < y + h / k)
        {
            *s = (CurState){ .visible = 1, .x = (int)((p[0] - x) * k), .y = (int)((p[1] - y) * k), .fb = 1, .modeW = w, .modeH = h, .hz = 60, .mmW = 500 };
            strcpy(s->output, name);
            s->pxPerCm = Ov_PxPerCm(name);
        }
    return 1;
}

int Cur_Poll(CurState *s)
{
    memset(s, 0, sizeof *s);
    if (getenv("CMB_FAKE_POS")) return FromFile(getenv("CMB_FAKE_POS"), s);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s/hypr/%s/.socket.sock", getenv("XDG_RUNTIME_DIR"), getenv("HYPRLAND_INSTANCE_SIGNATURE"));
    int k = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    char b[64] = "";
    struct timeval tv = { 0, 100000 };
    setsockopt(k, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    if (connect(k, (struct sockaddr *)&a, sizeof a) || write(k, "/cursorpos", 10) != 10 || read(k, b, 63) < 3) { close(k); return 0; }
    close(k);
    const char *hz = getenv("CMB_FAKE_HZ"), *out = getenv("CMB_FAKE_OUTPUT");
    *s = (CurState){ .visible = 1, .fb = 1, .modeW = 1920, .modeH = 1080, .hz = hz ? atoi(hz) : 60, .mmW = 500 };
    snprintf(s->output, sizeof s->output, "%s", out ? out : "HEADLESS-1");
    const char *scale = getenv("CMB_FAKE_SCALE");
    double x, y, f = scale ? atof(scale) : 1;
    if (sscanf(b, "%lf, %lf", &x, &y) != 2) return 0;
    s->x = (int)(x * f); s->y = (int)(y * f);
    return 1;
}
const Sprite *Cur_Picture(const CurState *s, double scale) { (void)s; (void)scale; return &sp; }
int Cur_Error(void) { return 0; }
int Cur_Hide(int on)
{
    static int was;
    if (on != was && getenv("CMB_FAKE_LOG")) { FILE *f = fopen(getenv("CMB_FAKE_LOG"), "a"); if (f) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); fprintf(f, "%d@%lld\n", on, t.tv_sec * 1000LL + t.tv_nsec / 1000000); fclose(f); } }
    was = on;
    return 1;
}
void Cur_Tick(void) { }
int Cur_NextFrame(void) { return -1; }
void Cur_FrameTaken(void) { }
void Cur_Idle(void) { }
void Cur_Close(void) { }
