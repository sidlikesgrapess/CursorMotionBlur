// Runs linux/app/engine.c on random paths and prints what went in and what came out, for engine.mjs to run through engine.js:
//   P <settings, engine and picture>     a new path
//   F <0/1>, R, H <x> <y>                drawFailed, Engine_Reset, Engine_Shift
//   S <x> <y> <now> <state> <frame>      Engine_Sample and Engine_Render: the box, then each copy's place and its opacity's bits
#include "../../linux/app/app.h"
#include <math.h>

static double rnd(double a, double b) { return a + (b - a) * rand() / RAND_MAX; }

int main(int argc, char **argv)
{
    int paths = argc > 1 ? atoi(argv[1]) : 400;
    for (int p = 0; p < paths; p++)
    {
        srand(p + 1);
        CmbSettings s = CMB_DEFAULTS;
        s.opacity = 1 + rand() % 100; s.drawSpeedCm = rand() % 5 ? rand() % 51 : 0; s.trailMs = 10 + rand() % 141;
        s.hideWhenFast = rand() % 4 > 0; s.hideSpeedCm = 20 + rand() % 281;
        Engine e = { .pxPerCm = rnd(30, 100), .w = 1000 + rand() % 3000, .h = 600 + rand() % 1800, .lastDrawn = -100000, .lastMove = -100000, .fixes = rand() % 4 > 0 };
        Sprite sp = { 8 + rand() % 90, 8 + rand() % 90, 0, 0, 8 + rand() % 120, 1, 0 };
        printf("P %d %d %d %d %d %.17g %.17g %.17g %d %d %d %d\n", s.opacity, s.drawSpeedCm, s.trailMs, s.hideWhenFast, s.hideSpeedCm,
               e.pxPerCm, e.w, e.h, e.fixes, sp.w, sp.h, sp.size);
        double x = rnd(-50, 3000), y = rnd(-50, 2000), vx = 0, vy = 0;
        int64_t t = 1000 + (int64_t)rand() * 1000;
        int usual = 2 + rand() % 16;   // ms between looks
        for (int i = 0; i < 150; i++)
        {
            if (!(rand() % 12)) { double v = rnd(0, 12) * (rand() % 4 > 0), a = rnd(0, 6.283); vx = v * cos(a); vy = v * sin(a); }
            int gap = rand() % 6 ? usual : rand() % (rand() % 10 ? 30 : 400);
            t += gap; x += vx * gap; y += vy * gap;
            if (!(rand() % 40)) { x += rnd(-1500, 1500); y += rnd(-900, 900); }   // a jump
            if (!(rand() % 60)) { e.drawFailed = !e.drawFailed; printf("F %d\n", e.drawFailed); }
            if (!(rand() % 90)) { Engine_Reset(&e); printf("R\n"); }
            if (!(rand() % 25)) { x += rand() % 41 - 20; y += rand() % 41 - 20; Engine_Shift(&e, (int)x, (int)y); printf("H %d %d\n", (int)x, (int)y); }
            Engine_Sample(&e, &s, (int)x, (int)y, t);
            static Copy c[COPY_BUF]; Box b = { 0 };
            int n = Engine_Render(&e, &s, &sp, t, c, &b);
            printf("S %d %d %lld %d %d %d %d %d %lld %lld %lld %lld %d", (int)x, (int)y, (long long)t, e.fastEnough, e.hideWanted, e.drawing, e.moves, e.histN,
                   (long long)e.lastMove, (long long)e.lastFast, (long long)e.lastDrawn, (long long)e.crossedAt, n);
            if (n) printf(" %d %d %d %d", b.x, b.y, b.w, b.h);
            for (int k = 0; k < n; k++) { union { float f; uint32_t u; } a = { c[k].a }; printf(" %d %d %u", c[k].x, c[k].y, a.u); }
            printf("\n");
        }
    }
    return 0;
}
