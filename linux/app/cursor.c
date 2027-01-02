// The hardware cursor, from the kernel's display driver: any program may ask where the cursor plane is, on every desktop, and it is
// what the screen really shows. Its picture comes from the helper (helper.c), which also hides it.
#include "app.h"
#include "helper.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

typedef struct { uint32_t id, fb, crtc, x, y; } Plane;   // the plane and the ids of its properties
static int card = -1;
static char cardPath[64];
static Plane planes[32];
static int nPlanes, active = -1, sure;   // sure: this card was driving a screen when it was picked
static int showing;             // a cursor was, when last looked at
static int sleeping;            // a card was left out because it sleeps
static struct { uint32_t crtc; char name[32]; int w, h, hz, mmW; } out;   // the output the cursor is on

static int sock = -1, shmFd = -1;
static pid_t helper;
static HelperShared *shared;
static int frameAsked;          // the next screen refresh, not come yet
static int hiding;              // the cursor is hidden, as far as we asked
static uint32_t picSerial;
static uint32_t picFb;          // the framebuffer the picture is from
static uint32_t owed;           // a helper died and left this framebuffer blank
static uint32_t tried;          // and it was asked for already
static uint32_t bad;            // this framebuffer can't be read: don't ask on every frame
static int helperErr;
static Sprite sprite;
static uint32_t *spritePx;

// ---- helper ----

static void helper_stop(void)
{
    if (sock >= 0) close(sock);
    sock = -1;
    if (helper > 0)
    {
        for (int i = 0; i < 50 && waitpid(helper, NULL, WNOHANG) == 0; i++) { usleep(1000); if (i == 40) kill(helper, SIGKILL); }
        waitpid(helper, NULL, WNOHANG);
    }
    helper = 0;
    if (__atomic_load_n(&shared->hidden, __ATOMIC_ACQUIRE)) owed = shared->fb;
}

static int helper_start(void)
{
    char path[PATH_MAX];
    const char *e = getenv("CMB_HELPER");
    if (e) snprintf(path, sizeof path, "%s", e);
    else
    {
        ssize_t n = readlink("/proc/self/exe", path, sizeof path - 32);
        if (n <= 0) return 0;
        path[n] = 0;
        strcpy(strrchr(path, '/') + 1, "cursormotionblur-cursor");
        // Installed for one user: the helper sits where only root can change it, or anything running as that user could put its
        // own code into a program with that right.
        struct stat st;
        if (stat(path, &st) || st.st_uid != 0) strcpy(path, HELPER_PATH);
    }
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv)) return 0;
    helper = fork();
    if (helper == 0)
    {
        int s = fcntl(sv[1], F_DUPFD, 10), m = fcntl(shmFd, F_DUPFD, 10);
        dup2(s, 3); dup2(m, 4);
        close_range(5, ~0U, 0);
        execl(path, "cursormotionblur-cursor", cardPath, (char *)NULL);
        _exit(127);
    }
    close(sv[1]);
    if (helper < 0) { close(sv[0]); helper = 0; return 0; }
    sock = sv[0];
    return 1;
}

static int tell(uint32_t op, uint32_t fb)
{
    HelperMsg m = { op, fb };
    return sock >= 0 && send(sock, &m, sizeof m, MSG_NOSIGNAL | MSG_DONTWAIT) == sizeof m;
}

static int ask(uint32_t op, uint32_t fb)   // 0, or an errno; EPIPE: the helper is gone
{
    HelperReply a;
    if (!tell(op, fb)) return EPIPE;
    struct pollfd p = { sock, POLLIN, 0 };
    if (poll(&p, 1, 200) <= 0) return EPIPE;
    return recv(sock, &a, sizeof a, MSG_DONTWAIT) == sizeof a ? a.err : EPIPE;
}

// Takes the picture in fb. A helper that died is started again; if it died with the cursor hidden, the new one repairs it first.
static int take_picture(uint32_t fb)
{
    static struct timespec failed;   // no helper: don't try again on every frame
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (failed.tv_sec && now.tv_sec - failed.tv_sec < 2) return EPIPE;
    failed.tv_sec = 0;
    for (int i = 0; i < 2; i++)
    {
        if (sock < 0 && !helper_start()) break;
        int err = ask(fb == owed ? HELPER_REPAIR : HELPER_READ, fb);
        if (err != EPIPE)
        {
            if (!err) owed = tried = 0;
            if (!err && hiding) tell(HELPER_HIDE, 0);
            return err;
        }
        helper_stop();
    }
    failed = now;
    return EPIPE;
}

// ---- the display driver ----

static int asleep(int i)   // it shows nothing then, and opening it would wake it: up to a second, and battery
{
    char path[64], how[16] = "";
    snprintf(path, sizeof path, "/sys/class/drm/card%d/device/power/runtime_status", i);
    int f = open(path, O_RDONLY | O_CLOEXEC);
    if (f < 0) return 0;
    if (read(f, how, sizeof how - 1) < 0) how[0] = 0;
    close(f);
    return !strncmp(how, "suspended", 9);
}

static int try_card(int i, int want)   // want: 2 the cursor is showing on it, 1 it drives a screen, 0 it could
{
    if (asleep(i)) { sleeping = 1; return 0; }
    snprintf(cardPath, sizeof cardPath, "/dev/dri/card%d", i);
    int fd = open(cardPath, O_RDWR | O_CLOEXEC);
    if (fd < 0) return 0;
    if (drmIsMaster(fd)) drmDropMaster(fd);   // never stand in the desktop's way
    nPlanes = 0;
    int lit = 0;
    drmModePlaneRes *r = NULL;
    if (!drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) && !drmSetClientCap(fd, DRM_CLIENT_CAP_ATOMIC, 1)) r = drmModeGetPlaneResources(fd);
    for (uint32_t k = 0; r && k < r->count_planes && nPlanes < 32; k++)
    {
        drmModeObjectProperties *o = drmModeObjectGetProperties(fd, r->planes[k], DRM_MODE_OBJECT_PLANE);
        if (!o) continue;
        Plane pl = { .id = r->planes[k] };
        int type = -1, used = 0;
        for (uint32_t j = 0; j < o->count_props; j++)
        {
            drmModePropertyRes *p = drmModeGetProperty(fd, o->props[j]);
            if (!p) continue;
            if (!strcmp(p->name, "type")) type = (int)o->prop_values[j];
            else if (!strcmp(p->name, "FB_ID")) { pl.fb = p->prop_id; used = o->prop_values[j] != 0; }
            else if (!strcmp(p->name, "CRTC_ID")) pl.crtc = p->prop_id;
            else if (!strcmp(p->name, "CRTC_X")) pl.x = p->prop_id;
            else if (!strcmp(p->name, "CRTC_Y")) pl.y = p->prop_id;
            drmModeFreeProperty(p);
        }
        if (used && lit < 2) lit = type == DRM_PLANE_TYPE_CURSOR ? 2 : 1;
        if (type == DRM_PLANE_TYPE_CURSOR && pl.fb && pl.crtc && pl.x && pl.y) planes[nPlanes++] = pl;
        drmModeFreeObjectProperties(o);
    }
    if (r) drmModeFreePlaneResources(r);
    if (nPlanes && lit >= want) { card = fd; sure = lit > 0; return 1; }
    close(fd);
    nPlanes = 0;
    return 0;
}

static int open_card(void)   // the card that drives a screen; with all screens off, the first that could
{
    char path[64];
    int cards = 0;
    sleeping = 0;
    for (int i = 0; i < 16; i++) { snprintf(path, sizeof path, "/dev/dri/card%d", i); cards += !access(path, F_OK); }
    for (int want = cards > 1 ? 2 : 1; want >= 0; want--) for (int i = 0; i < 16; i++) if (try_card(i, want)) return 1;
    card = -1;
    return 0;
}

static void follow_cursor(void)   // to a screen on another card, if it is there now
{
    Plane p[32];
    char path[64];
    int n = nPlanes, was = card, s = sure;
    memcpy(p, planes, sizeof p);
    memcpy(path, cardPath, sizeof path);
    for (int i = 0; i < 16; i++) if (i != atoi(path + 13) && try_card(i, 2)) { helper_stop(); close(was); active = -1; frameAsked = 0; return; }
    memcpy(planes, p, sizeof p);
    memcpy(cardPath, path, sizeof path);
    nPlanes = n; sure = s;
}

static void find_output(uint32_t crtc)
{
    memset(&out, 0, sizeof out);
    drmModeRes *r = drmModeGetResources(card);
    for (int i = 0; r && i < r->count_connectors && !out.crtc; i++)
    {
        drmModeConnector *c = drmModeGetConnectorCurrent(card, r->connectors[i]);
        if (!c) continue;
        drmModeEncoder *e = c->encoder_id ? drmModeGetEncoder(card, c->encoder_id) : NULL;
        if (e && e->crtc_id == crtc)
        {
            const char *t = drmModeGetConnectorTypeName(c->connector_type);
            snprintf(out.name, sizeof out.name, "%.20s-%u", t ? t : "Unknown", c->connector_type_id);
            out.mmW = (int)c->mmWidth;
            out.crtc = crtc;
        }
        if (e) drmModeFreeEncoder(e);
        drmModeFreeConnector(c);
    }
    if (r) drmModeFreeResources(r);
    drmModeCrtc *k = drmModeGetCrtc(card, crtc);
    if (k)
    {
        out.w = k->mode.hdisplay; out.h = k->mode.vdisplay; out.hz = (int)k->mode.vrefresh;
        drmModeFreeCrtc(k);
    }
}

static int read_plane(int i, CurState *s)   // 1: showing a cursor, 0: not, -1: the card is gone
{
    drmModeObjectProperties *o = drmModeObjectGetProperties(card, planes[i].id, DRM_MODE_OBJECT_PLANE);
    if (!o) return -1;
    uint32_t crtc = 0;
    s->fb = 0;
    for (uint32_t j = 0; j < o->count_props; j++)
    {
        uint32_t p = o->props[j]; uint64_t v = o->prop_values[j];
        if (p == planes[i].fb) s->fb = (uint32_t)v;
        else if (p == planes[i].crtc) crtc = (uint32_t)v;
        else if (p == planes[i].x) s->x = (int)(int64_t)v;
        else if (p == planes[i].y) s->y = (int)(int64_t)v;
    }
    drmModeFreeObjectProperties(o);
    if (!s->fb || !crtc) return 0;
    if (crtc != out.crtc) find_output(crtc);
    return 1;
}

// ---- for the engine ----

int Cur_Open(char *err, int n)
{
    if (!open_card() && !sleeping) { snprintf(err, n, "No display driver with a hardware cursor was found."); return 0; }
    const char *e = getenv("CMB_SHM_FD");   // from the tray: it outlives us, so a cursor we left hidden can be repaired
    if (e) shmFd = atoi(e);
    if (shmFd < 0)
    {
        shmFd = memfd_create("cursormotionblur", MFD_CLOEXEC);
        if (shmFd < 0 || ftruncate(shmFd, sizeof *shared)) { snprintf(err, n, "Out of memory."); return 0; }
    }
    shared = mmap(NULL, sizeof *shared, PROT_READ | PROT_WRITE, MAP_SHARED, shmFd, 0);
    if (shared == MAP_FAILED) { snprintf(err, n, "Out of memory."); return 0; }
    CurState s;
    if (shared->hidden) owed = shared->fb;
    if (owed && Cur_Poll(&s) && s.visible) Cur_Picture(&s, 1);
    return 1;
}

int Cur_Poll(CurState *s)
{
    memset(s, 0, sizeof *s);
    int r = active >= 0 ? read_plane(active, s) : 0;
    for (int i = 0; i < nPlanes && r == 0; i++) if (i != active && (r = read_plane(i, s)) == 1) active = i;
    if (r < 0) return 0;
    showing = r == 1;
    s->visible = r == 1 && out.crtc && out.w > 0;
    memcpy(s->output, out.name, sizeof s->output);
    s->modeW = out.w; s->modeH = out.h; s->hz = out.hz > 0 ? out.hz : 60; s->mmW = out.mmW;
    s->pxPerCm = Ov_PxPerCm(out.name);
    return 1;
}

const Sprite *Cur_Picture(const CurState *s, double scale)
{
    if (s->fb != picFb || sock < 0)
    {
        if (s->fb == bad) return NULL;
        helperErr = take_picture(s->fb);
        bad = helperErr && helperErr != EPIPE && helperErr != ENOENT && helperErr != EPERM ? s->fb : 0;
        if (helperErr == ENOENT) { helperErr = 0; return sprite.px ? &sprite : NULL; }   // changed again meanwhile: next time
        if (helperErr) return NULL;
        picFb = s->fb;
        picSerial = 0;
    }
    uint32_t serial = __atomic_load_n(&shared->serial, __ATOMIC_SEQ_CST);
    if (serial != picSerial && !(serial & 1))   // a new picture, asked for or found by the helper on hiding
    {
        int w = shared->x1 - shared->x0, h = shared->y1 - shared->y0;
        if (w < 0 || h < 0 || shared->x1 > HELPER_MAX || shared->y1 > HELPER_MAX || shared->w > HELPER_MAX) w = h = 0;
        uint32_t *px = w && h ? malloc((size_t)w * h * 4) : NULL;
        int x0 = shared->x0, y0 = shared->y0;
        if (px) for (int y = 0; y < h; y++) memcpy(px + y * w, shared->px + (y0 + y) * shared->w + x0, (size_t)w * 4);
        if (serial != __atomic_load_n(&shared->serial, __ATOMIC_SEQ_CST)) free(px);   // written meanwhile: next time
        else if (px && sprite.px && sprite.w == w && sprite.h == h && sprite.hx == -x0 && sprite.hy == -y0 && !memcmp(px, sprite.px, (size_t)w * h * 4))
        {
            free(px);   // the desktop drew the same picture into another of its buffers: nothing changed
            picSerial = serial;
        }
        else
        {
            free(spritePx);
            spritePx = px;
            sprite = (Sprite){ px ? w : 0, px ? h : 0, -x0, -y0, 0, sprite.id + 1, px };
            picSerial = serial;
        }
    }
    if (!sprite.px) return NULL;   // the app made its cursor invisible: no blur for it
    const char *e = getenv("XCURSOR_SIZE");
    int nominal = e ? atoi(e) : 0;
    if (nominal < 8 || nominal > 256) nominal = 24;
    // Windows' 32 px pointer shows an arrow 19 px high, and Linux themes one about that size at 24.
    int size = (int)(nominal * scale * 32 / 24 + 0.5), seen = sprite.w > sprite.h ? sprite.w : sprite.h;
    sprite.size = size > seen ? size : seen;
    return &sprite;
}

int Cur_Error(void) { return helperErr; }

int Cur_Hide(int on)
{
    if (!on && !hiding && owed && owed != tried) { tried = owed; take_picture(owed); picFb = 0; }
    if (on == hiding) return 1;
    if (on && (!sprite.px || sock < 0)) return 0;   // never hide what we have no picture of
    hiding = on;
    if (tell(on ? HELPER_HIDE : HELPER_SHOW, 0) && on) return 1;
    if (on) { hiding = 0; helper_stop(); picFb = 0; return 0; }
    // The cursor has to come back, whatever state the helper is in: if it doesn't answer, another one does it.
    for (int i = 0; i < 100 && sock >= 0; i++)
    {
        if (!__atomic_load_n(&shared->hidden, __ATOMIC_ACQUIRE)) return 1;
        struct pollfd p = { sock, 0, 0 };
        if (poll(&p, 1, 0) > 0) break;   // it is gone
        usleep(200);
    }
    if (!shared->hidden) return 1;
    uint32_t fb = shared->fb;
    helper_stop();
    picFb = 0;
    return take_picture(fb) == 0;
}

void Cur_Tick(void)
{
    if (!hiding) return;
    // Not only that we are still here: if we were held up for too long, the cursor is back by now.
    if (!tell(HELPER_HIDE, 0)) { helper_stop(); hiding = 0; picFb = 0; }   // the next picture starts it again, and repairs
}

int Cur_NextFrame(void)
{
    if (!frameAsked && (!out.crtc || drmCrtcQueueSequence(card, out.crtc, DRM_CRTC_SEQUENCE_RELATIVE, 1, NULL, 0))) return -1;
    frameAsked = 1;
    return card;
}

void Cur_FrameTaken(void)
{
    drmEventContext none = { .version = 4 };
    drmHandleEvent(card, &none);
    frameAsked = 0;
}

void Cur_Idle(void)   // look at everything again next time: it may have changed
{
    out.crtc = 0;
    picFb = 0;
    bad = 0;
    if (!sure) { helper_stop(); close(card); active = -1; frameAsked = 0; open_card(); }
    else if (!showing) follow_cursor();
}

void Cur_Close(void)
{
    Cur_Hide(0);
    helper_stop();
    if (card >= 0) close(card);
    card = -1;
}
