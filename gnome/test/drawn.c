// What linux/app draws (engine.c and render.c, whose blend is the Windows app's) for a path, against a screenshot. For visual.py:
//   drawn <black.ppm> <white.ppm> <size> <hx> <hy> <shot.ppm> <out.ppm> <gray> <pxPerCm> <screen w> <screen h> <opacity> <drawCm> <trailMs> <hide> <hideCm> <t,x,y> ...
// black and white show the cursor on those colours, x and y are the pointer's pixels. Prints the copies, whether the cursor should be
// hidden, and how far the screenshot is from two ways to blend the same copies, over the pixels they touch (of 255):
//   win     render.c on a clear canvas, then over the screen
//   ideal   without any rounding
#include "../../linux/app/app.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct { int w, h; unsigned char *p; } Img;

static Img Read(const char *path)
{
    Img m; int max;
    FILE *f = fopen(path, "rb");
    if (!f || fscanf(f, "P6 %d %d %d", &m.w, &m.h, &max) != 3 || max != 255) { fprintf(stderr, "can't read %s\n", path); exit(2); }
    fgetc(f);
    size_t n = (size_t)m.w * m.h * 3;
    m.p = malloc(n);
    if (fread(m.p, 1, n, f) != n) { fprintf(stderr, "%s is short\n", path); exit(2); }
    fclose(f);
    return m;
}

int main(int argc, char **argv)
{
    if (argc < 18) return 2;
    Img b = Read(argv[1]), w = Read(argv[2]), s = Read(argv[6]);
    int gray = atoi(argv[8]), hx = atoi(argv[4]), hy = atoi(argv[5]);
    uint32_t *px = malloc((size_t)b.w * b.h * 4);
    for (int i = 0; i < b.w * b.h; i++)   // as Grab() in src/engine.c: what shows through on white is the opacity
    {
        int a = 255 - (w.p[3 * i + 1] - b.p[3 * i + 1]);
        px[i] = (uint32_t)a << 24;
        for (int k = 0; k < 3; k++) px[i] |= (uint32_t)(b.p[3 * i + k] < a ? b.p[3 * i + k] : a) << (16 - 8 * k);
    }
    Sprite sp = { b.w, b.h, 0, 0, atoi(argv[3]), 1, px };
    Engine e = { .pxPerCm = atof(argv[9]), .w = atof(argv[10]), .h = atof(argv[11]), .lastDrawn = -100000, .fixes = 1 };
    CmbSettings set = { .enabled = 1, .opacity = atoi(argv[12]), .drawSpeedCm = atoi(argv[13]), .trailMs = atoi(argv[14]), .hideWhenFast = atoi(argv[15]), .hideSpeedCm = atoi(argv[16]) };
    int x = 0, y = 0;
    long long t = 0;
    for (int i = 17; i < argc; i++)
    {
        if (sscanf(argv[i], "%lld,%d,%d", &t, &x, &y) != 3) return 2;
        x -= hx; y -= hy;
        Engine_Sample(&e, &set, x, y, t);
    }
    static Copy c[COPY_BUF];
    Box box = { 0 };
    int n = Engine_Render(&e, &set, &sp, t, c, &box);
    uint32_t *canvas = calloc((size_t)s.w * s.h, 4);
    for (int i = 0; i < n; i++) { c[i].x += box.x; c[i].y += box.y; }
    R_Draw(canvas, s.w, s.w, s.h, &sp, c, n);
    size_t vals = (size_t)s.w * s.h * 3;
    double *win = malloc(vals * sizeof *win), *ideal = malloc(vals * sizeof *ideal);
    for (size_t i = 0; i < vals; i++)
    {
        uint32_t p = canvas[i / 3];
        ideal[i] = gray;
        win[i] = round((p >> (16 - 8 * (i % 3)) & 255) + gray * (255 - (p >> 24)) / 255.0);
    }
    if (!e.hideWanted) { c[n].x = x; c[n].y = y; c[n].a = 1; }   // the cursor itself, over everything
    for (int i = 0; i < n + !e.hideWanted; i++)
        for (int yy = 0; yy < sp.h; yy++)
            for (int xx = 0; xx < sp.w; xx++)
            {
                int X = c[i].x + xx, Y = c[i].y + yy;
                uint32_t p = px[yy * sp.w + xx];
                double a = floor(c[i].a * 255 + 0.5) / 255;
                if (X < 0 || Y < 0 || X >= s.w || Y >= s.h || !p) continue;
                for (int k = 0; k < 3; k++)
                {
                    size_t at = 3 * ((size_t)Y * s.w + X) + k;
                    double v = (p >> (16 - 8 * k) & 255) * a, keep = 1 - (p >> 24) * a / 255;
                    ideal[at] = v + ideal[at] * keep;
                    if (i == n) win[at] = round(v + win[at] * keep);
                }
            }
    double *ways[2] = { win, ideal }, sum[2] = { 0 }, max[2] = { 0 }, change = 0;
    long touched = 0;
    for (size_t i = 0; i < vals; i++)
    {
        if (win[i] == gray && fabs(ideal[i] - gray) < 0.5 && s.p[i] == gray) continue;
        touched++;
        change += fabs(ideal[i] - gray);
        for (int k = 0; k < 2; k++) { double d = fabs(s.p[i] - ways[k][i]); sum[k] += d; if (d > max[k]) max[k] = d; }
    }
    if (!touched) touched = 1;
    printf("{\"copies\": %d, \"hidden\": %d, \"box\": [%d, %d, %d, %d], \"touched\": %ld, \"change\": %.2f", n, e.hideWanted, box.x, box.y, box.w, box.h, touched / 3, change / touched);
    for (int k = 0; k < 2; k++) printf(", \"%s\": [%.2f, %.1f]", (const char *[]){ "win", "ideal" }[k], sum[k] / touched, max[k]);
    printf("}\n");
    FILE *f = fopen(argv[7], "wb");   // the Windows picture, to look at
    if (!f) return 2;
    fprintf(f, "P6\n%d %d\n255\n", s.w, s.h);
    for (size_t i = 0; i < vals; i++) fputc((int)win[i], f);
    return fclose(f) ? 2 : 0;
}
