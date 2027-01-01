// helper.c with a pretend display driver, so that hiding and restoring can be tested without its right: framebuffer N is the file
// fbN (64x64 ARGB) in the current folder, the cursor plane shows the number in the file "shown", and a file "away" means that the
// screen now belongs to another user. Used by test_restore.c.
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

static int f_open(const char *p, int fl) { (void)p; return open("/dev/null", fl & ~O_NOFOLLOW); }
static int f_access(const char *p, int m) { (void)p; (void)m; return access("away", F_OK) ? 0 : -1; }
static uint32_t on_screen(void)
{
    char b[16] = "";
    int f = open("shown", O_RDONLY);
    if (read(f, b, 15) < 0) b[0] = 0;
    close(f);
    return (uint32_t)atoi(b);
}
static drmModePlaneRes *f_res(int c)
{ (void)c; static uint32_t id = 1; static drmModePlaneRes r; r.count_planes = 1; r.planes = &id; return &r; }
static drmModeObjectProperties *f_props(int c, uint32_t i, uint32_t t)
{
    (void)c; (void)i; (void)t;
    static uint32_t p[2] = { 1, 2 };
    static uint64_t v[2];
    static drmModeObjectProperties o;
    v[0] = DRM_PLANE_TYPE_CURSOR; v[1] = on_screen();
    o.count_props = 2; o.props = p; o.prop_values = v;
    return &o;
}
static drmModePropertyRes *f_prop(int c, uint32_t i)
{ (void)c; static drmModePropertyRes r; r.prop_id = i; strcpy(r.name, i == 1 ? "type" : "FB_ID"); return &r; }
static drmModeFB2 *f_fb(int c, uint32_t fb)
{
    (void)c;
    static drmModeFB2 f;
    memset(&f, 0, sizeof f);
    f.fb_id = fb; f.width = f.height = 64; f.pixel_format = DRM_FORMAT_ARGB8888; f.handles[0] = fb; f.pitches[0] = 256;
    return &f;
}
static int f_prime(int c, uint32_t h, uint32_t fl, int *fd)
{ (void)c; (void)fl; char n[16]; snprintf(n, 16, "fb%u", h); *fd = open(n, O_RDWR | O_CLOEXEC); return *fd < 0 ? -1 : 0; }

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
#define drmModeGetFB2 f_fb
#define drmModeFreeFB2(x)
#define drmPrimeHandleToFD f_prime
#define drmCloseBufferHandle(a, b)
#include "../app/helper.c"
