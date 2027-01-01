// Draws the copies: blends them by hand, with Blend() of the Windows src/render.c.
#include "app.h"
#include <stddef.h>

static const uint32_t *pic;     // the cursor picture
static int picW, picH;
static int span[2 * 512];       // per row of pic: first and one-past-last visible pixel (most of a cursor is transparent)

// Draws the picture at (ox, oy) at opacity a (1-255): premultiplied "source over", two channels per multiplication. What falls
// outside the w x h canvas (the screen's edge) is left out.
static void Blend(int a, int ox, int oy, uint32_t *bits, int stride, int w, int h)
{
    uint32_t k = (uint32_t)a + 1;   // 2-256, so full opacity is exact
    for (int y = oy < 0 ? -oy : 0; y < picH && oy + y < h; y++)
    {
        uint32_t *row = bits + (ptrdiff_t)(oy + y) * stride + ox;
        const uint32_t *src = pic + y * picW;
        int from = span[2 * y], to = span[2 * y + 1];
        if (from < -ox) from = -ox;
        if (to > w - ox) to = w - ox;
        for (int x = from; x < to; x++)
        {
            uint32_t s = src[x];
            if (!s) continue;
            s = ((s & 0xFF00FF) * k >> 8 & 0xFF00FF) | ((s >> 8 & 0xFF00FF) * k & 0xFF00FF00);
            uint32_t inv = 256 - (s >> 24), d = row[x];
            row[x] = s + (((d & 0xFF00FF) * inv >> 8 & 0xFF00FF) | ((d >> 8 & 0xFF00FF) * inv & 0xFF00FF00));
        }
    }
}

void R_Draw(uint32_t *bits, int stride, int w, int h, const Sprite *sp, const Copy *c, int n)
{
    static int id = -1;
    if (sp->h > 512) return;
    if (id != sp->id || pic != sp->px || picW != sp->w || picH != sp->h)
    {
        pic = sp->px; picW = sp->w; picH = sp->h; id = sp->id;
        for (int y = 0; y < picH; y++)
        {
            int a = 0, b = picW;
            while (a < picW && !pic[y * picW + a]) a++;
            while (b > a && !pic[y * picW + b - 1]) b--;
            span[2 * y] = a; span[2 * y + 1] = b;
        }
    }
    for (int i = 0; i < n; i++)
    {
        int a = (int)(c[i].a * 255 + 0.5f);
        if (a > 0) Blend(a, c[i].x, c[i].y, bits, stride, w, h);
    }
}
