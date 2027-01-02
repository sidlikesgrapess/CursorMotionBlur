// The blur's way to the screen on X11, with a path and times of our own: the cursor's picture is read right, and what is on the
// screen is what the engine and the renderer make of it. Needs "x11tool comp" and "x11tool cursor pattern"; started by x11.py.
//   x11draw [SIZE]   with "x11tool cursor FF00FF SIZE SIZE 4 3" instead
#include "../app/app.h"
#include "x11pattern.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>

void Alive(int ms) { (void)ms; }   // loop.c isn't here

static int fails;
static void Check(int ok, const char *what, long n) { fails += !ok; printf("%s %s (%ld)\n", ok ? "ok  " : "FAIL", what, n); }

int main(int argc, char **argv)
{
    int size = argc > 1 ? atoi(argv[1]) : 0, w = size ? size : 37, h = size ? size : 28;
    char err[200] = "";
    CmbSettings set = CMB_DEFAULTS;
    CurState s;
    const Sprite *sp = NULL;
    int none, stride;
    Desk_Settings(&set);
    if (Ov_Open(err, sizeof err) <= 0) { printf("FAIL %s\n", err); return 1; }
    Desk_Settings(&(CmbSettings){ 1, 50, 29, 25, 1, 30, 1, CMB_MOD_CONTROL | CMB_MOD_ALT, 'B' });
    for (int i = 0; i < 50 && !sp; i++) { Cur_Poll(&s); if (s.visible) sp = Cur_Picture(&s, 1); Ov_Wait(20, &none, 0); }
    if (!sp) { printf("FAIL no picture\n"); return 1; }
    long wrong = 0;
    for (int y = 0; y < sp->h; y++) for (int x = 0; x < sp->w; x++) wrong += sp->px[y * sp->w + x] != (size ? 0xFFFF00FF : PATTERN(x + 3, y + 2));
    Check(sp->w == w && sp->h == h && sp->hx == 4 && sp->hy == 3 && !wrong, "the picture, its size and hotspot; wrong pixels", wrong);

    Display *d = XOpenDisplay(NULL);
    int W = s.modeW, H = s.modeH, shows = 0;
    static uint32_t want[4096 * 2304];
    static const struct { double x, y, dx, dy; } paths[] = { { 300, 300, 61, 23 }, { 1700, 900, 47, 35 }, { 40, 60, -9, -14 }, { 900, 500, -80, 3 } };
    long most = 0, drawn = 0, off = 0, late = 0;
    for (int p = 0; p < 4; p++)
    {
        static Engine e;
        static Copy copies[COPY_BUF];
        e = (Engine){ .pxPerCm = 38, .w = W, .h = H, .fixes = 1 };
        for (int k = 0; k < 9; k++)
        {
            int64_t t = 1000 + k * 16;
            Box box, got;
            Cur_Poll(&s);
            Engine_Sample(&e, &set, paths[p].x + k * paths[p].dx, paths[p].y + k * paths[p].dy, t);
            int n = Ov_Ready(s.output) ? Engine_Render(&e, &set, sp, t, copies, &box) : 0;
            uint32_t *bits = n ? Ov_Begin(&box, &got, &stride) : NULL;
            memset(want, 0, sizeof want);
            if (bits)
            {
                for (int i = 0; i < n; i++) { copies[i].x += box.x; copies[i].y += box.y; }
                R_Draw(want, W, W, H, sp, copies, n);
                for (int i = 0; i < n; i++) { copies[i].x -= got.x; copies[i].y -= got.y; }
                R_Draw(bits, stride, got.w, got.h, sp, copies, n);
                Ov_Show();
                shows++;
            }
            else Ov_Hide();
            Ov_Wait(0, &none, 0);
            long bad = 1, worst = 0, some = 0, first = 0;
            uint32_t seen = 0;
            for (int tries = 0; bad && tries < 20; tries++)   // on a busy computer the compositor takes longer than 120 ms
            {
                late += tries == 1;
                Ov_Wait(120, &none, 0);
                bad = worst = some = 0;
                XImage *im = XGetImage(d, DefaultRootWindow(d), 0, 0, W, H, AllPlanes, ZPixmap);
                for (int y = 0; y < H; y++)
                    for (int x = 0; x < W; x++)
                    {
                        uint32_t c = want[y * W + x], have = ((uint32_t *)(im->data + y * im->bytes_per_line))[x], inv = 255 - (c >> 24);
                        some += c != 0;
                        for (int sh = 0; sh < 24; sh += 8)
                        {
                            long diff = labs((long)(have >> sh & 255) - (long)((c >> sh & 255) + (0x80 * inv + 127) / 255));
                            if (diff > worst) worst = diff;
                            if (diff > 1 && !bad++) { first = y * W + x; seen = have; }
                        }
                    }
                XDestroyImage(im);
            }
            off += bad; drawn += some;
            if (bad)
            {
                printf("     screen %d of path %d: %ld wrong, the first at %ld,%ld: %06x on screen, %08x drawn\n", k, p, bad, first % W, first / W, seen & 0xFFFFFF, want[first]);
                p = 4;   // it won't get better: no use waiting for the others
                break;
            }
            if (worst > most) most = worst;
        }
        Ov_Hide();
    }
    Check(shows > 20 && drawn > 50000L * w / 37, "frames shown", shows);
    Check(!off, "36 screens as the engine and the renderer make them, over grey; channels off by more than 1", off);
    printf("     largest difference: %ld; %ld screens were late\n", most, late);
    Ov_Trim();
    Cur_Close();
    return fails != 0;
}
