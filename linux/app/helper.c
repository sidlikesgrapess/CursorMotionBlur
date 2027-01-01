// cursormotionblur-cursor: reads, blanks and restores the picture of the hardware cursor. It is the only part with a special right
// (CAP_SYS_ADMIN, which the kernel asks for to look into another program's framebuffer), so it does nothing else: only
// framebuffers that a cursor plane shows right now, no files, no arguments beyond the card, no network. The card is opened with
// the user's own rights, so it only works for the user sitting at the screen.
//
// Nobody is left without a cursor: it puts the picture back when told to, when the engine goes quiet for 100 ms, when the engine
// is gone, and when it is told to quit itself.
#include "helper.h"
#include <errno.h>
#if defined __x86_64__
#include <immintrin.h>
#endif
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

static int card;
static uint32_t planes[32], fbProp[32];
static int nPlanes;
static HelperShared *shared;
static int hidden;
static volatile sig_atomic_t quit;

// the buffer in use, mapped
static struct { uint32_t fb; int fd, pitch, w, h, x0, y0, x1, y1, blank; size_t len; uint8_t *map; } cur = { .fd = -1 };
static uint32_t saved[HELPER_MAX * HELPER_MAX];   // its picture, our own copy: never what the engine may have written

static void on_signal(int s) { (void)s; quit = 1; }

static int find_planes(void)
{
    drmModePlaneRes *r = drmModeGetPlaneResources(card);
    if (!r) return 0;
    for (uint32_t i = 0; i < r->count_planes && nPlanes < 32; i++)
    {
        drmModeObjectProperties *o = drmModeObjectGetProperties(card, r->planes[i], DRM_MODE_OBJECT_PLANE);
        if (!o) continue;
        int cursor = 0; uint32_t fb = 0;
        for (uint32_t j = 0; j < o->count_props; j++)
        {
            drmModePropertyRes *p = drmModeGetProperty(card, o->props[j]);
            if (!p) continue;
            if (!strcmp(p->name, "type")) cursor = o->prop_values[j] == DRM_PLANE_TYPE_CURSOR;
            if (!strcmp(p->name, "FB_ID")) fb = p->prop_id;
            drmModeFreeProperty(p);
        }
        if (cursor && fb) { planes[nPlanes] = r->planes[i]; fbProp[nPlanes++] = fb; }
        drmModeFreeObjectProperties(o);
    }
    drmModeFreePlaneResources(r);
    return nPlanes;
}

static int shown_by_cursor_plane(uint32_t fb)
{
    int yes = 0;
    for (int i = 0; i < nPlanes && !yes; i++)
    {
        drmModeObjectProperties *o = drmModeObjectGetProperties(card, planes[i], DRM_MODE_OBJECT_PLANE);
        if (!o) continue;
        for (uint32_t j = 0; j < o->count_props; j++) if (o->props[j] == fbProp[i] && o->prop_values[j] == fb) yes = 1;
        drmModeFreeObjectProperties(o);
    }
    return yes;
}

static void sync_buf(uint64_t flags)
{
    struct dma_buf_sync s = { flags };
    while (ioctl(cur.fd, DMA_BUF_IOCTL_SYNC, &s) < 0 && (errno == EINTR || errno == EAGAIN)) ;
}

static uint32_t *row(int y) { return (uint32_t *)(cur.map + (size_t)y * cur.pitch); }

// Copies out of the buffer. It is usually memory the processor doesn't cache, where plain reads take ~100 times longer than
// these made for it.
#if defined __x86_64__
__attribute__((target("sse4.1"))) static void fetch_fast(uint32_t *to, uint32_t *from, int n)
{
    int i = 0;
    for (; i + 4 <= n; i += 4) _mm_storeu_si128((__m128i *)(to + i), _mm_stream_load_si128((__m128i *)(from + i)));
    for (; i < n; i++) to[i] = from[i];
}
#endif
static void fetch(uint32_t *to, uint32_t *from, int n)
{
#if defined __x86_64__
    if (__builtin_cpu_supports("sse4.1") && !((uintptr_t)from & 15)) { fetch_fast(to, from, n); return; }
#endif
    memcpy(to, from, (size_t)n * 4);
}

static int all_blank(void)   // the whole buffer, between sync_buf calls
{
    static uint32_t line[HELPER_MAX];
    for (int y = 0; y < cur.h; y++)
    {
        uint32_t any = 0;
        fetch(line, row(y), cur.w);
        for (int x = 0; x < cur.w; x++) any |= line[x];
        if (any) return 0;
    }
    return 1;
}

static void put_back(void)
{
    if (!cur.map || !cur.blank) return;
    sync_buf(DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW);
    if (all_blank())   // else the desktop has drawn another picture into it since
        for (int y = cur.y0; y < cur.y1; y++) memcpy(row(y) + cur.x0, saved + y * cur.w + cur.x0, (size_t)(cur.x1 - cur.x0) * 4);
    sync_buf(DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW);
    cur.blank = 0;
    shared->hidden = 0;
}

// Takes the picture in the mapped buffer into saved and the shared memory; between sync_buf calls.
static void take(void)
{
    int x0 = cur.w, y0 = cur.h, x1 = 0, y1 = 0;
    for (int y = 0; y < cur.h; y++)
    {
        uint32_t *s = saved + y * cur.w;
        fetch(s, row(y), cur.w);
        for (int x = 0; x < cur.w; x++)
            if (s[x]) { if (x < x0) x0 = x; if (x >= x1) x1 = x + 1; if (y < y0) y0 = y; y1 = y + 1; }
    }
    if (x1 <= x0) x0 = y0 = x1 = y1 = 0;
    cur.x0 = x0; cur.y0 = y0; cur.x1 = x1; cur.y1 = y1;
    uint32_t serial = shared->serial | 1;
    __atomic_store_n(&shared->serial, serial, __ATOMIC_SEQ_CST);
    shared->fb = cur.fb;
    shared->w = cur.w; shared->h = cur.h;
    shared->x0 = x0; shared->y0 = y0; shared->x1 = x1; shared->y1 = y1;
    memcpy(shared->px, saved, (size_t)cur.w * cur.h * 4);
    __atomic_store_n(&shared->serial, serial + 1, __ATOMIC_SEQ_CST);
}

static void blank(void)
{
    if (!cur.map || cur.blank) return;
    sync_buf(DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW);
    take();   // again: the desktop uses its few buffers in turn, so another picture may be in this one by now
    if (cur.x1 <= cur.x0) { sync_buf(DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW); return; }
    shared->hidden = 1;   // before the picture goes: whoever finds this after our death may write it back
    for (int y = cur.y0; y < cur.y1; y++) memset(row(y) + cur.x0, 0, (size_t)(cur.x1 - cur.x0) * 4);
    sync_buf(DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW);
    cur.blank = 1;
}

static void unmap(void)
{
    put_back();
    if (cur.map) munmap(cur.map, cur.len);
    if (cur.fd >= 0) close(cur.fd);
    memset(&cur, 0, sizeof cur);
    cur.fd = -1;
}

static int map_fb(uint32_t fb)
{
    unmap();
    if (!shown_by_cursor_plane(fb)) return ENOENT;
    drmModeFB2 *f = drmModeGetFB2(card, fb);
    if (!f) return errno ? errno : EIO;
    int err = 0;
    int linear = !(f->flags & DRM_MODE_FB_MODIFIERS) || f->modifier == DRM_FORMAT_MOD_LINEAR;
    if (!f->handles[0]) err = EPERM;   // nothing else may answer that: it means our right is missing
    else if (!linear || f->pixel_format != DRM_FORMAT_ARGB8888 || !f->width || !f->height || f->width > HELPER_MAX || f->height > HELPER_MAX
             || f->pitches[0] < f->width * 4 || f->offsets[0]) err = ENOTSUP;
    else if (drmPrimeHandleToFD(card, f->handles[0], DRM_CLOEXEC | DRM_RDWR, &cur.fd)) { err = ENOTSUP; cur.fd = -1; }   // some drivers don't share it
    else
    {
        cur.len = (size_t)f->pitches[0] * f->height;
        void *m = mmap(NULL, cur.len, PROT_READ | PROT_WRITE, MAP_SHARED, cur.fd, 0);
        if (m == MAP_FAILED) { err = ENOTSUP; close(cur.fd); cur.fd = -1; }
        else { cur.map = m; cur.fb = fb; cur.pitch = f->pitches[0]; cur.w = f->width; cur.h = f->height; }
    }
    if (f->handles[0]) drmCloseBufferHandle(card, f->handles[0]);
    drmModeFreeFB2(f);
    return err;
}

static int read_fb(uint32_t fb, int repair)
{
    int err = map_fb(fb);
    if (err) return err;
    sync_buf(DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW);
    if (repair && shared->w == cur.w && shared->h == cur.h)
    {
        if (all_blank()) for (int y = 0; y < cur.h; y++) memcpy(row(y), shared->px + y * cur.w, (size_t)cur.w * 4);
    }
    take();
    sync_buf(DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW);
    shared->hidden = 0;
    if (hidden) blank();
    return 0;
}

int main(int argc, char **argv)
{
    prctl(PR_SET_DUMPABLE, 0);
    setrlimit(RLIMIT_CORE, &(struct rlimit){ 0, 0 });
    struct sigaction sa = { .sa_handler = on_signal };
    sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL); sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    int type = 0; socklen_t tl = sizeof type;
    struct stat st;
    if (argc != 2 || strncmp(argv[1], "/dev/dri/card", 13) || strspn(argv[1] + 13, "0123456789") != strlen(argv[1] + 13) || !argv[1][13]
        || getsockopt(3, SOL_SOCKET, SO_TYPE, &type, &tl) || type != SOCK_SEQPACKET || fstat(4, &st) || st.st_size != sizeof(HelperShared))
    {
        static const char why[] = "cursormotionblur-cursor is started by cursormotionblur-engine\n";
        if (write(2, why, sizeof why - 1)) { }
        return 2;
    }
    shared = mmap(NULL, sizeof *shared, PROT_READ | PROT_WRITE, MAP_SHARED, 4, 0);
    if (shared == MAP_FAILED) return 1;
    card = open(argv[1], O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (card < 0) return 1;
    if (drmIsMaster(card)) drmDropMaster(card);   // never stand in the desktop's way
    drmSetClientCap(card, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    drmSetClientCap(card, DRM_CLIENT_CAP_ATOMIC, 1);
    if (!find_planes()) return 1;

    while (!quit)
    {
        struct pollfd p = { 3, POLLIN, 0 };
        int r = poll(&p, 1, hidden ? HELPER_LEASE_MS : -1);
        if (r < 0) { if (errno == EINTR) continue; break; }
        if (r == 0) { hidden = 0; put_back(); continue; }
        HelperMsg m;
        ssize_t n = recv(3, &m, sizeof m, 0);
        if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN)) break;   // the engine is gone
        if (n != sizeof m) continue;
        // The card stays open when another user takes the screen: only go on while this one may open it.
        if (m.op != HELPER_SHOW && access(argv[1], R_OK | W_OK)) break;
        if (m.op == HELPER_HIDE) { hidden = 1; blank(); }
        else if (m.op == HELPER_SHOW) { hidden = 0; put_back(); }
        else if (m.op == HELPER_READ || m.op == HELPER_REPAIR)
        {
            HelperReply a = { read_fb(m.fb, m.op == HELPER_REPAIR) };
            if (send(3, &a, sizeof a, MSG_NOSIGNAL) != sizeof a) break;
        }
    }
    unmap();
    return 0;
}
