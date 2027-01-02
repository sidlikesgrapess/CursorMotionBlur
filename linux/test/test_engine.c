// Checks engine.c and render.c against the Windows code in reference.c, bit for bit, on random paths; then the Linux additions.
#define main reference_main
#define Sample WinSample
#define Copy WinCopy
#define Sprite WinSprite
#include "reference.c"
#undef main
#undef Sample
#undef Copy
#undef Sprite
#undef MAX_SAMPLES
#undef MAX_COPIES
#undef COPY_BUF
#include "../app/app.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL " __VA_ARGS__); printf("\n"); } } while (0)
static double rnd(double a, double b) { return a + (b - a) * rand() / RAND_MAX; }

static void against_windows(int paths)
{
    static uint32_t px[48 * 48];
    long frames = 0, hidden = 0, jumps[2][2] = { 0 };   // jumps: x or y, just under or over the limit
    for (int p = 0; p < paths; p++)
    {
        srand(p + 1);
        int w = 8 + rand() % 41, h = 8 + rand() % 41;
        for (int i = 0; i < w * h; i++)
        {
            uint32_t a = rand() % 3 ? rand() % 256 : 0, c = a ? rand() % (a + 1) : 0;
            px[i] = a << 24 | c << 16 | (a ? rand() % (a + 1) : 0) << 8 | c;
        }
        CmbSettings s = CMB_DEFAULTS;
        s.opacity = 1 + rand() % 100; s.drawSpeedCm = rand() % 5 ? rand() % 51 : 0; s.trailMs = 10 + rand() % 141;
        s.hideWhenFast = rand() % 4 > 0; s.hideSpeedCm = 20 + rand() % 281;
        g_set.opacity = s.opacity; g_set.drawSpeedCm = s.drawSpeedCm; g_set.trailMs = s.trailMs; g_set.hideWhenFast = s.hideWhenFast; g_set.hideSpeedCm = s.hideSpeedCm;
        histN = hideWanted = fastEnough = drawFailed = drawing = 0; lastMove = lastFast = crossedAt = 0; lastDrawn = -100000;
        vw = 800 + rand() % 1600; vh = 600 + rand() % 1000;
        Engine e = { .pxPerCm = rnd(30, 100), .w = vw, .h = vh, .lastDrawn = -100000 };
        hidePxPerCm = e.pxPerCm; hotX = rand() % w; hotY = rand() % h;
        WinSprite ws = { w, h, (int)hotX, (int)hotY, p, px };
        Sprite ls = { w, h, (int)hotX, (int)hotY, w, p, px };
        double x = 50000, y = 50000, vx = 0, vy = 0;   // stays positive: reference.c rounds halves below zero its own way
        int64_t t = 1000;
        for (int i = 0; i < 120; i++)
        {
            if (!(rand() % 12)) { double v = rnd(0, 12) * (rand() % 4 > 0); double a = rnd(0, 6.283); vx = v * cos(a); vy = v * sin(a); }
            int gap = rand() % 6 ? 8 : rand() % 30;
            t += gap; x += vx * gap; y += vy * gap;
            int over = 0;
            if (i && !(rand() % 40))   // a jump along one axis from the last position, within 3 px of the limit
            {
                int down = rand() % 2, limit = (down ? vh : vw) * 2 / 5, d = (over = rand() % 2) ? limit + 1 + rand() % 3 : limit - rand() % 3;
                x = e.hist[e.histN - 1].x; y = e.hist[e.histN - 1].y;
                *(down ? &y : &x) += rand() % 2 ? d : -d;
                jumps[down][over]++;
            }
            int ix = (int)x, iy = (int)y;
            Step(ix, iy, t);
            CHECK(!over || histN == 1, "path %d step %d: the Windows code keeps the trail across a jump", p, i);
            Engine_Sample(&e, &s, ix, iy, t);
            CHECK(e.hideWanted == hideWanted && e.drawing == drawing && e.histN == histN, "path %d step %d: state differs", p, i);
            Copy c[COPY_BUF]; Box b;
            int wn = Render(&ws, t), ln = Engine_Render(&e, &s, &ls, t, c, &b);
            CHECK(wn == ln, "path %d step %d: %d copies, Windows %d", p, i, ln, wn);
            if (wn > 0 && wn == ln)
            {
                frames++; hidden += e.hideWanted;
                CHECK(b.x == frameX && b.y == frameY && b.w == frameW && b.h == frameH, "path %d step %d: box differs", p, i);
                uint32_t *o = calloc((size_t)b.w * b.h, 4);
                R_Draw(o, b.w, b.w, b.h, &ls, c, ln);
                CHECK(!memcmp(o, bits, (size_t)b.w * b.h * 4), "path %d step %d: pixels differ", p, i);
                free(o);
            }
            if (wn > 0) { free(bits); free(span); }
            if (fails > 5) return;
        }
    }
    CHECK(frames > 1000 && hidden > 100, "too few frames compared");
    CHECK(jumps[0][0] && jumps[0][1] && jumps[1][0] && jumps[1][1], "no jumps compared");
    printf("identical to Windows: %d paths, %ld frames (%ld with the cursor hidden), %ld jumps just under the limit and %ld over\n",
           paths, frames, hidden, jumps[0][0] + jumps[1][0], jumps[0][1] + jumps[1][1]);
}

static double strongest(const Copy *c, int n) { double m = 0; for (int i = 0; i < n; i++) if (c[i].a > m) m = c[i].a; return m; }

static void additions(void)
{
    static uint32_t px[48 * 48]; memset(px, 255, sizeof px);
    Sprite sp = { 48, 48, 0, 0, 48, 1, px };
    CmbSettings s = CMB_DEFAULTS;
    Copy c[COPY_BUF]; Box b;
    // fades out after a stop, with a look every 8 ms
    for (int fixes = 0; fixes < 2; fixes++)
    {
        Engine e = { .pxPerCm = 96, .w = 2880, .h = 1800, .fixes = fixes, .lastDrawn = -100000, .lastMove = -100000 };
        int64_t t = 1000; double first = 0, last = 0; int n;
        for (int i = 0; i < 20; i++, t += 8) Engine_Sample(&e, &s, 500 + 92 * i, 500, t);
        first = strongest(c, Engine_Render(&e, &s, &sp, t - 8, c, &b));
        for (int i = 0; i < 12; i++, t += 8) { Engine_Sample(&e, &s, 500 + 92 * 19, 500, t); if ((n = Engine_Render(&e, &s, &sp, t, c, &b))) last = strongest(c, n); }
        printf("last frame after a stop, %s: %.0f%% of full strength\n", fixes ? "Linux" : "Windows rules at 120 Hz", 100 * last / first);
        if (fixes) CHECK(last < 0.35 * first, "the trail does not fade out");
        CHECK(!e.drawing && !e.hideWanted, "still drawing after a stop");
    }
    // the desktop moves the pointer
    for (int jump = 60; jump <= 2400; jump += 60)
    {
        Engine e = { .pxPerCm = 96, .w = 2880, .h = 1800, .fixes = 1, .lastDrawn = -100000, .lastMove = -100000 };
        int64_t t = 1000; int drawn = 0;
        for (int i = 0; i < 10; i++, t += 8) Engine_Sample(&e, &s, 500, 500, t);
        for (int i = 0; i < 10; i++, t += 8) { Engine_Sample(&e, &s, 500 + jump, 500, t); drawn += Engine_Render(&e, &s, &sp, t, c, &b) > 0 || e.hideWanted; }
        CHECK(!drawn, "a lone jump of %d px is drawn", jump);
    }
    // a jump over the limit while the cursor is hidden: it never stays away without its blur
    {
        Engine e = { .pxPerCm = 96, .w = 2880, .h = 1800, .fixes = 1, .lastDrawn = -100000, .lastMove = -100000 };
        int64_t t = 1000; double x = 100;
        for (int i = 0; i < 10; i++, t += 8) Engine_Sample(&e, &s, x += 92, 500, t);
        CHECK(e.hideWanted, "a fast movement does not hide the cursor");
        Engine_Sample(&e, &s, x, 500 + 800, t);
        CHECK(!e.hideWanted && !Engine_Render(&e, &s, &sp, t, c, &b), "a jump over the limit: cursor and blur both gone, or a smear");
    }
    // another picture: its corner sits 15 px elsewhere
    Engine e = { .pxPerCm = 96, .w = 2880, .h = 1800, .fixes = 1, .lastDrawn = -100000, .lastMove = -100000 };
    for (int i = 0; i < 5; i++) Engine_Sample(&e, &s, 500 + 10 * i, 500, 1000 + 8 * i);
    Engine_Shift(&e, 550 - 15, 500 - 21);
    Engine_Sample(&e, &s, 550 - 15, 500 - 21, 1040);
    double len = 0; for (int i = 1; i < e.histN; i++) len += hypot(e.hist[i].x - e.hist[i - 1].x, e.hist[i].y - e.hist[i - 1].y);
    CHECK(fabs(len - 10.0 * (e.histN - 1)) < 1e-6, "a new picture adds to the path (%.1f)", len);
    // a real flick from rest starts within three looks
    Engine f = { .pxPerCm = 96, .w = 2880, .h = 1800, .fixes = 1, .lastDrawn = -100000, .lastMove = -100000 };
    int64_t t = 1000; int start = -1;
    for (int i = 0; i < 5; i++, t += 8) Engine_Sample(&f, &s, 500, 500, t);
    for (int i = 1; i < 10; i++, t += 8) { Engine_Sample(&f, &s, 500 + 60 * i, 500, t); if (start < 0 && f.drawing) start = i; }
    CHECK(start > 0 && start <= 3, "a flick starts at look %d", start);
    // a busy computer: no look for up to 100 ms in the middle of a fast movement
    for (int up = 0; up < 2; up++) for (int late = 20; late <= 100; late += 10)
    {
        Engine g = { .pxPerCm = 48, .w = 1920, .h = 1080, .fixes = 1, .lastDrawn = -100000, .lastMove = -100000 };
        double x = 100; int64_t at = 1000; int back = 0;
        for (int i = 0; i < 20; i++) { int step = i == 10 ? late : 16; at += step; x += 4.5 * step; Engine_Sample(&g, &s, up ? 500 : x, up ? x : 500, at); back += i > 5 && !g.hideWanted; }
        CHECK(!back, "%d ms without a look%s: the cursor comes back", late, up ? ", up and down" : "");
    }
    // a very busy one: every look comes late, from the first on
    for (int up = 0; up < 2; up++) for (int gap = 30; gap <= 200; gap += 10)
    {
        Engine g = { .pxPerCm = 48, .w = 1920, .h = 1080, .fixes = 1, .lastDrawn = -100000, .lastMove = -100000 };
        double x = 100; int64_t at = 1000; int bad = 0;
        for (int i = 0; i < 20; i++) { at += gap; if (i > 2) x += 3 * gap; Engine_Sample(&g, &s, up ? 500 : x, up ? x : 500, at); if (i > 5) bad += !g.hideWanted || !Engine_Render(&g, &s, &sp, at, c, &b); }
        CHECK(!bad, "a look every %d ms%s: no blur or the cursor there in %d of 14", gap, up ? ", up and down" : "", bad);
        for (int i = 0; i < 3; i++) { at += gap; Engine_Sample(&g, &s, up ? 500 : x, up ? x : 500, at); }
        CHECK(!g.drawing && !g.hideWanted, "a look every %d ms: still drawing after a stop", gap);
    }
    // every trail length works at every refresh rate
    for (int hz = 60; hz <= 240; hz += 30) for (s.trailMs = 10; s.trailMs <= 150; s.trailMs += 2)
    {
        Engine g = { .pxPerCm = 96, .w = 2880, .h = 1800, .fixes = 1, .lastDrawn = -100000, .lastMove = -100000 };
        int drawn = 0, hid = 0;
        for (int i = 0; i < 40; i++)
        {
            int64_t at = 1000 + i * 1000 / hz;
            Engine_Sample(&g, &s, 500 + i * 5000.0 / hz, 500, at);
            drawn += Engine_Render(&g, &s, &sp, at, c, &b) > 0; hid += g.hideWanted;
        }
        CHECK(drawn > 20 && hid > 20, "%d Hz, trail %d ms: %d frames drawn, %d hidden", hz, s.trailMs, drawn, hid);
    }
}

int main(int argc, char **argv)
{
    against_windows(argc > 1 ? atoi(argv[1]) : 2000);
    additions();
    printf(fails ? "%d failures\n" : "all good\n", fails);
    return fails != 0;
}
