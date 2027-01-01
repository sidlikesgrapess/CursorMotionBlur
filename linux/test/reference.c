// The Windows app's own drawing, run on a recorded pointer path, to check the Linux plugin draws the same picture.
//
// The path rules and Render() are src/engine.c's, Blend() is src/render.c's, copied with the Win32 calls taken out (the
// marked lines). The trail canvas is put over the background the way Windows shows a layered window (premultiplied
// "over"), the cursor on top when it is showing, and the result is compared with a screenshot of the plugin's frame.
//
//   reference --sprite black.ppm white.ppm <hotspot x> <hotspot y>   the cursor shot on black and on white (its box only) and
//                                                                     its hotspot in monitor pixels (Hyprland's may be fractional)
//             --bg <r> <g> <b>                                        the uniform background
//             --path <x0> <y0> <dx> <dy> <n> <dt> <t0> <t1> <T>       a report at x0,y0 at t0, then n reports of dx,dy every dt ms
//                                                                     from t1 on (monitor pixels), drawn at time T
//             --set <opacity> <drawSpeedCm> <trailMs> <hide 0/1> <hideSpeedCm> --pxpercm <v>
//             --shot shot.ppm [--diff diff.ppm]                       the plugin's frame (whole monitor) and where to put a diff
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

typedef int BOOL;
typedef long long LONGLONG;
typedef uint32_t UINT32;
#define TRUE 1
#define FALSE 0

#define HOLD_MS        10
#define SHOW_WINDOW_MS 12
#define COVER_PX       10.0
#define MAX_SAMPLES    512
#define MAX_COPIES     100
#define COPY_BUF       612

typedef struct { int x, y; LONGLONG t; } Sample;
typedef struct { int x, y; float a; } Copy;
typedef struct { int w, h, hx, hy, id; UINT32 *px; } Sprite;
// Windows hotspots are whole pixels, Hyprland's can be fractional (hotspot x scale): positions are rounded after taking the
// hotspot off, lround(x - hx), which is engine.c's lround(x) - hx whenever hx is whole.
static double hotX, hotY;
static int floorPlace;   // --floor: copies (and the cursor) at floor(x - hx), as GNOME's mutter places its cursor
static double Place(double v) { return floorPlace ? floor(v) : lround(v); }

static struct { int opacity, drawSpeedCm, trailMs, hideWhenFast, hideSpeedCm; } g_set;
static Sample hist[MAX_SAMPLES];
static int histN;
static BOOL hideWanted, fastEnough, drawFailed;
static LONGLONG lastMove, lastFast, lastDrawn, crossedAt;
static int drawing;
static double hidePxPerCm;
static int vw, vh;   // the desktop's size (engine.c asks GetSystemMetrics); here the screenshot's

static double Dist(Sample a, Sample b) { double dx = b.x - a.x, dy = b.y - a.y; return sqrt(dx * dx + dy * dy); }

// engine.c SampleLoop, the part between EnterCriticalSection and LeaveCriticalSection for a showing cursor
static void Step(int px, int py, LONGLONG now)
{
    // (the idle branch at the end of the loop, before the next report)
    if (!(now - lastDrawn < g_set.trailMs + 40 || hideWanted)) { if (fastEnough) { fastEnough = FALSE; drawing = 0; crossedAt = 0; } }

    BOOL changed = histN == 0 || hist[histN - 1].x != px || hist[histN - 1].y != py;
    BOOL jumped = FALSE;
    if (changed && histN)
    {
        int dx = abs(px - hist[histN - 1].x), dy = abs(py - hist[histN - 1].y);
        jumped = dx * 5 > vw * 2 || dy * 5 > vh * 2;
    }
    if (jumped) histN = 0;
    if (changed && histN && hist[histN - 1].t == now)
    {
        hist[histN - 1].x = px; hist[histN - 1].y = py;
    }
    else if (changed || histN == 0 || now - hist[histN - 1].t >= 4)
    {
        if (histN == MAX_SAMPLES) { memmove(hist, hist + 1, (MAX_SAMPLES - 1) * sizeof *hist); histN--; }
        hist[histN++] = (Sample){ px, py, now };
    }
    if (changed) lastMove = now;
    int drop = 0;
    while (histN - drop > 1 && now - hist[drop].t > g_set.trailMs) drop++;
    if (drop) { memmove(hist, hist + drop, (histN - drop) * sizeof *hist); histN -= drop; }

    LONGLONG dt = hist[histN - 1].t - hist[0].t;
    int j = histN - 1;
    while (j > 0 && now - hist[j - 1].t <= SHOW_WINDOW_MS) j--;
    double path = 0, recentPath = 0;
    for (int i = 1; i < histN; i++)
    {
        double d = Dist(hist[i - 1], hist[i]);
        path += d;
        if (i > j) recentPath += d;
    }
    double speed = dt >= 4 ? path * 1000.0 / dt : 0;
    double drawAt = g_set.drawSpeedCm * hidePxPerCm * (fastEnough ? 0.5 : 1);
    BOOL want = histN > 1 && (g_set.drawSpeedCm == 0 || (dt >= 4 && speed >= drawAt));
    if (want == fastEnough || histN < 2 || g_set.drawSpeedCm == 0) { crossedAt = 0; fastEnough = want; }
    else if (!crossedAt) crossedAt = now;
    else if (now - crossedAt >= 16) { crossedAt = 0; fastEnough = want; }
    BOOL wasHidden = hideWanted;
    if (!g_set.hideWhenFast || drawFailed) hideWanted = FALSE;
    else if (dt >= 8)
    {
        double hide = g_set.hideSpeedCm * hidePxPerCm;
        LONGLONG recentDt = now - hist[j].t;
        double recent = recentDt >= 4 ? recentPath * 1000.0 / recentDt : speed;
        if (speed > hide) { hideWanted = TRUE; lastFast = now; }
        else if (hideWanted && recent < hide * 0.5 && now - lastFast > HOLD_MS) hideWanted = FALSE;
    }
    if (hideWanted && now - lastMove > HOLD_MS + SHOW_WINDOW_MS) hideWanted = FALSE;
    drawing = fastEnough || hideWanted;
    if ((changed || hideWanted != wasHidden) && drawing) lastDrawn = now;
}

// render.c
static UINT32 *bits;
static int canvasW;
static UINT32 *pic;
static int *span;
static int picW, picH;

static void Blend(int a, int ox, int oy)
{
    UINT32 k = (UINT32)a + 1;
    for (int y = 0; y < picH; y++)
    {
        UINT32 *row = bits + (oy + y) * canvasW + ox;
        const UINT32 *src = pic + y * picW;
        for (int x = span[2 * y]; x < span[2 * y + 1]; x++)
        {
            UINT32 s = src[x];
            if (!s) continue;
            s = ((s & 0xFF00FF) * k >> 8 & 0xFF00FF) | ((s >> 8 & 0xFF00FF) * k & 0xFF00FF00);
            UINT32 inv = 256 - (s >> 24), d = row[x];
            row[x] = s + (((d & 0xFF00FF) * inv >> 8 & 0xFF00FF) | ((d >> 8 & 0xFF00FF) * inv & 0xFF00FF00));
        }
    }
}

static int frameX, frameY, frameW, frameH;
static Copy keptCopies[COPY_BUF];   // for --gpu
static int keptN;

// engine.c Render(), from where it has the picture (sp) and the path (pts) on; R_Draw's blending inlined
static int Render(const Sprite *sp, LONGLONG now)
{
    static Sample pts[MAX_SAMPLES];
    static Copy copies[COPY_BUF];
    int np = histN, size = sp->w;
    memcpy(pts, hist, np * sizeof *pts);
    if (np < 2 || !drawing) return 0;

    Sample last = pts[np - 1];
    BOOL anyMove = FALSE;
    for (int i = 0; i < np && !anyMove; i++) anyMove = pts[i].x != last.x || pts[i].y != last.y;
    if (!anyMove) return 0;

    double f = (double)size / sp->w;
    int sw = size, sh = (int)lround(sp->h * f);
    double hx = hotX * f, hy = hotY * f;   // engine.c: int hx = (int)lround(sp->hx * f), hy = ...

    int minX = INT_MAX, minY = INT_MAX, maxX = INT_MIN, maxY = INT_MIN;
    double total = 0;
    for (int i = 0; i < np; i++)
    {
        int px = (int)Place(pts[i].x - hx), py = (int)Place(pts[i].y - hy);
        if (px < minX) minX = px;
        if (py < minY) minY = py;
        if (px + sw > maxX) maxX = px + sw;
        if (py + sh > maxY) maxY = py + sh;
        if (i) total += Dist(pts[i - 1], pts[i]);
    }
    double step = total / MAX_COPIES > 1 ? total / MAX_COPIES : 1;
    double cover = COVER_PX * size / 32.0, peak = g_set.opacity / 100.0, trail = g_set.trailMs;
    int n = 0;
    for (int i = 1; i < np && n < COPY_BUF; i++)
    {
        Sample a = pts[i - 1], b = pts[i];
        double dx = b.x - a.x, dy = b.y - a.y, d = sqrt(dx * dx + dy * dy);
        if (d < 0.5) continue;
        int k = (int)(d / step);
        if (k < 1) k = 1;
        for (int c = 0; c < k && n < COPY_BUF; c++)
        {
            double t = (double)c / k;
            double age = (now - (a.t + (b.t - a.t) * t)) / trail;
            if (age >= 1) continue;
            double life = 1.0 - age * age;
            double target = peak * life, overlap = cover / step;
            double alpha = overlap > 1 ? 1 - pow(1 - target, 1 / overlap) : target;
            if (alpha * 255 < 0.5) continue;
            copies[n].x = (int)Place(a.x + dx * t - hx) - minX;
            copies[n].y = (int)Place(a.y + dy * t - hy) - minY;
            copies[n].a = alpha > 1 ? 1.0f : (float)alpha;
            n++;
        }
    }
    if (!n) return 0;
    // R_Draw: a cleared canvas the size of the frame, every copy blended in
    frameX = minX; frameY = minY; frameW = maxX - minX; frameH = maxY - minY;
    canvasW = frameW;
    bits = calloc((size_t)frameW * frameH, 4);
    pic = sp->px; picW = sw; picH = sh;
    span = malloc(sh * 2 * sizeof(int));
    for (int y = 0; y < sh; y++)
    {
        int a = 0, b = sw;
        while (a < sw && !pic[y * sw + a]) a++;
        while (b > a && !pic[y * sw + b - 1]) b--;
        span[2 * y] = a; span[2 * y + 1] = b;
    }
    for (int i = 0; i < n; i++)
    {
        int a = (int)(copies[i].a * 255 + 0.5f);
        if (a > 0 && copies[i].x >= 0 && copies[i].y >= 0 && copies[i].x + sw <= frameW && copies[i].y + sh <= frameH) Blend(a, copies[i].x, copies[i].y);
    }
    memcpy(keptCopies, copies, n * sizeof *copies);
    keptN = n;
    if (getenv("CMB_REF_COPIES"))   // debugging: the copies, on stderr
        for (int i = 0; i < n; i++) fprintf(stderr, "%d %d %d\n", frameX + copies[i].x, frameY + copies[i].y, (int)(copies[i].a * 255 + 0.5f));
    return n;
}

// ---- images ----

typedef struct { int w, h; unsigned char *rgb; } Img;

static Img ReadPPM(const char *path)
{
    Img im = { 0 };
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "can't open %s\n", path); exit(2); }
    int maxv;
    if (fscanf(f, "P6 %d %d %d", &im.w, &im.h, &maxv) != 3 || maxv != 255) { fprintf(stderr, "bad ppm %s\n", path); exit(2); }
    fgetc(f);
    im.rgb = malloc((size_t)im.w * im.h * 3);
    if (fread(im.rgb, 3, (size_t)im.w * im.h, f) != (size_t)im.w * im.h) { fprintf(stderr, "short ppm %s\n", path); exit(2); }
    fclose(f);
    return im;
}

static void WritePPM(const char *path, const Img *im)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", im->w, im->h);
    fwrite(im->rgb, 3, (size_t)im->w * im->h, f);
    fclose(f);
}

// engine.c Grab(): what shows through on white gives the opacity, the picture on black is the premultiplied colour
static Sprite FromShots(const Img *black, const Img *white, int hx, int hy)
{
    Sprite sp = { black->w, black->h, hx, hy, 1, malloc((size_t)black->w * black->h * 4) };
    for (int i = 0; i < black->w * black->h; i++)
    {
        int r = black->rgb[3 * i], g = black->rgb[3 * i + 1], bl = black->rgb[3 * i + 2];
        int a = 255 - (white->rgb[3 * i + 1] - g);
        a = a < 0 ? 0 : a > 255 ? 255 : a;
        UINT32 ua = (UINT32)a;
        sp.px[i] = ua << 24 | (UINT32)(r < a ? r : a) << 16 | (UINT32)(g < a ? g : a) << 8 | (UINT32)(bl < a ? bl : a);
    }
    return sp;
}

int main(int argc, char **argv)
{
    const char *black = 0, *white = 0, *shot = 0, *diff = 0;
    int hx = 0, hy = 0, bg[3] = { 0 }, x0 = 0, y0 = 0, dx = 0, dy = 0, n = 0, dt = 8, cursorShown = -1, gpu = 0, alpha255 = 0;
    LONGLONG t0 = 0, t1 = 0, T = 0;
    for (int i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--sprite")) { black = argv[++i]; white = argv[++i]; hotX = atof(argv[++i]); hotY = atof(argv[++i]); hx = (int)ceil(hotX - 0.5); hy = (int)ceil(hotY - 0.5); }
        else if (!strcmp(argv[i], "--bg")) for (int c = 0; c < 3; c++) bg[c] = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--path")) { x0 = atoi(argv[++i]); y0 = atoi(argv[++i]); dx = atoi(argv[++i]); dy = atoi(argv[++i]); n = atoi(argv[++i]); dt = atoi(argv[++i]); t0 = atoll(argv[++i]); t1 = atoll(argv[++i]); T = atoll(argv[++i]); }
        else if (!strcmp(argv[i], "--set")) { g_set.opacity = atoi(argv[++i]); g_set.drawSpeedCm = atoi(argv[++i]); g_set.trailMs = atoi(argv[++i]); g_set.hideWhenFast = atoi(argv[++i]); g_set.hideSpeedCm = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--pxpercm")) hidePxPerCm = atof(argv[++i]);
        else if (!strcmp(argv[i], "--shot")) shot = argv[++i];
        else if (!strcmp(argv[i], "--diff")) diff = argv[++i];
        else if (!strcmp(argv[i], "--cursor")) cursorShown = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--gpu")) gpu = 1;
        else if (!strcmp(argv[i], "--float")) gpu = 2;   // each copy straight onto the frame (8 bits after each), like a GPU
        else if (!strcmp(argv[i], "--alpha255")) alpha255 = 1;
        else if (!strcmp(argv[i], "--floor")) floorPlace = 1;   // with --gpu: a copy's opacity is a / 255 (GNOME), not (a + 1) / 256
        else if (!strcmp(argv[i], "--gpucanvas")) gpu = 3;      // like --gpu, but into a clear 8-bit canvas first (an offscreen), then over the frame
    }
    Img b = ReadPPM(black), w = ReadPPM(white), s = ReadPPM(shot);
    if (floorPlace) { hx = (int)ceil(hotX); hy = (int)ceil(hotY); }   // floor(x - h) = x - ceil(h) for a whole x
    Sprite sp = FromShots(&b, &w, hx, hy);

    vw = s.w; vh = s.h;
    lastDrawn = -100000;
    Step(x0, y0, t0);
    int x = x0, y = y0;
    LONGLONG t = t1;
    for (int i = 0; i < n; i++) { t += dt; x += dx; y += dy; Step(x, y, t); }
    Step(x, y, T);   // the plugin's sampler also looks once more when it draws the frame
    int copies = Render(&sp, T);
    BOOL hidden = hideWanted;
    if (cursorShown >= 0) hidden = !cursorShown;

    // the expected frame: background, the trail canvas over it, the cursor over that unless hidden
    Img e = { s.w, s.h, malloc((size_t)s.w * s.h * 3) };
    for (int i = 0; i < s.w * s.h; i++) memcpy(e.rgb + 3 * i, (unsigned char[]){ bg[0], bg[1], bg[2] }, 3);
    double *acc = NULL;   // --gpu 2: blended in floating point, rounded once at the end
    if (copies && gpu == 2)
    {
        acc = malloc(sizeof(double) * 3 * s.w * s.h);
        for (int i = 0; i < 3 * s.w * s.h; i++) acc[i] = e.rgb[i];
    }
    if (copies && gpu == 3)
    {
        // each copy onto a transparent 8-bit premultiplied canvas, rounded after each like a GPU, then the canvas over the frame
        unsigned char *cv = calloc((size_t)frameW * frameH, 4);
        for (int i = 0; i < keptN; i++)
        {
            const Copy *c = &keptCopies[i];
            int a8 = (int)(c->a * 255 + 0.5f);
            if (a8 <= 0) continue;
            double ca = alpha255 ? a8 / 255.0 : (a8 + 1) / 256.0;
            for (int yy = 0; yy < sp.h; yy++)
                for (int xx = 0; xx < sp.w; xx++)
                {
                    int X = c->x + xx, Y = c->y + yy;
                    if (X < 0 || Y < 0 || X >= frameW || Y >= frameH) continue;
                    UINT32 p = sp.px[yy * sp.w + xx];
                    double sa = (p >> 24) * ca;
                    unsigned char *o = cv + 4 * (Y * frameW + X);
                    int cc[4] = { p >> 16 & 255, p >> 8 & 255, p & 255, p >> 24 };
                    for (int k = 0; k < 4; k++) o[k] = (unsigned char)lround(cc[k] * ca + o[k] * (1 - sa / 255.0));
                }
        }
        for (int yy = 0; yy < frameH; yy++)
            for (int xx = 0; xx < frameW; xx++)
            {
                int X = frameX + xx, Y = frameY + yy;
                if (X < 0 || Y < 0 || X >= s.w || Y >= s.h) continue;
                unsigned char *p = cv + 4 * (yy * frameW + xx), *o = e.rgb + 3 * (Y * s.w + X);
                for (int k = 0; k < 3; k++) o[k] = (unsigned char)lround(p[k] + o[k] * (255 - p[3]) / 255.0);
            }
        free(cv);
    }
    else if (copies && gpu)
        for (int i = 0; i < keptN; i++)
        {
            const Copy *c = &keptCopies[i];
            for (int yy = 0; yy < sp.h; yy++)
                for (int xx = 0; xx < sp.w; xx++)
                {
                    int X = frameX + c->x + xx, Y = frameY + c->y + yy;
                    if (X < 0 || Y < 0 || X >= s.w || Y >= s.h) continue;
                    UINT32 p = sp.px[yy * sp.w + xx];
                    int a8 = (int)(c->a * 255 + 0.5f);
                    if (a8 <= 0) continue;
                    double ca = alpha255 ? a8 / 255.0 : (a8 + 1) / 256.0, a = (p >> 24) / 255.0 * ca;   // the plugin's opacity for this copy
                    unsigned char *o = e.rgb + 3 * (Y * s.w + X);
                    int cc[3] = { p >> 16 & 255, p >> 8 & 255, p & 255 };
                    if (acc)
                        for (int k = 0; k < 3; k++) { double *v = acc + 3 * (Y * s.w + X) + k; *v = cc[k] * ca + *v * (1 - a); }
                    else
                        for (int k = 0; k < 3; k++) o[k] = (unsigned char)lround(cc[k] * ca + o[k] * (1 - a));
                }
        }
    if (acc)
        for (int i = 0; i < 3 * s.w * s.h; i++) e.rgb[i] = (unsigned char)lround(acc[i]);
    else if (copies && !gpu)
        for (int yy = 0; yy < frameH; yy++)
            for (int xx = 0; xx < frameW; xx++)
            {
                int X = frameX + xx, Y = frameY + yy;
                if (X < 0 || Y < 0 || X >= s.w || Y >= s.h) continue;
                UINT32 p = bits[yy * frameW + xx];
                int a = p >> 24;
                unsigned char *o = e.rgb + 3 * (Y * s.w + X);
                int c[3] = { p >> 16 & 255, p >> 8 & 255, p & 255 };
                for (int k = 0; k < 3; k++) o[k] = (unsigned char)lround(c[k] + o[k] * (255 - a) / 255.0);
            }
    if (!hidden)
        for (int yy = 0; yy < sp.h; yy++)
            for (int xx = 0; xx < sp.w; xx++)
            {
                int X = x - sp.hx + xx, Y = y - sp.hy + yy;
                if (X < 0 || Y < 0 || X >= s.w || Y >= s.h) continue;
                UINT32 p = sp.px[yy * sp.w + xx];
                int a = p >> 24;
                unsigned char *o = e.rgb + 3 * (Y * s.w + X);
                int c[3] = { p >> 16 & 255, p >> 8 & 255, p & 255 };
                for (int k = 0; k < 3; k++) o[k] = (unsigned char)lround(c[k] + o[k] * (255 - a) / 255.0);
            }

    // compare: the whole frame
    long long sum = 0, over2 = 0, trailPx = 0, trailSum = 0;
    int maxd = 0;
    Img d = { s.w, s.h, calloc((size_t)s.w * s.h, 3) };
    for (int i = 0; i < s.w * s.h; i++)
    {
        int m = 0;
        for (int k = 0; k < 3; k++) { int v = abs(s.rgb[3 * i + k] - e.rgb[3 * i + k]); if (v > m) m = v; }
        sum += m;
        if (m > 2) over2++;
        if (m > maxd) maxd = m;
        int de = 0;
        for (int k = 0; k < 3; k++) { int v = abs(e.rgb[3 * i + k] - bg[k]); if (v > de) de = v; }
        if (de > 0) { trailPx++; trailSum += de; }
        d.rgb[3 * i] = (unsigned char)(m * 20 > 255 ? 255 : m * 20);
        d.rgb[3 * i + 1] = (unsigned char)(de > 0 ? 60 : 0);
    }
    printf("{\"copies\": %d, \"hidden\": %d, \"drawing\": %d, \"expectedChangedPx\": %lld, \"expectedMeanChange\": %.2f, \"maxDiff\": %d, \"meanDiff\": %.4f, \"pxOver2\": %lld, "
           "\"frame\": [%d, %d, %d, %d]}\n",
           copies, hidden, drawing, trailPx, trailPx ? (double)trailSum / trailPx : 0.0, maxd, (double)sum / (s.w * s.h), over2, frameX, frameY, frameW, frameH);
    if (diff) WritePPM(diff, &d);
    char ep[512];
    snprintf(ep, sizeof ep, "%s.expected.ppm", shot);
    WritePPM(ep, &e);
    return 0;
}
