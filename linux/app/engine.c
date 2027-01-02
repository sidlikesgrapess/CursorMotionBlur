// The engine: SampleLoop's rules and Render() of the Windows src/engine.c, without the system calls. Where Linux needs
// something else it is behind e->fixes:
//   - the pointer is looked at once per refresh, not on every mouse report, so the path keeps one sample older than the trail;
//     without it the trail would be cut off at half strength instead of fading out
//   - desktops move a resting pointer themselves (a focus keybind): such a jump is not a movement
#include "app.h"
#include <limits.h>
#include <math.h>
#include <string.h>

#define HOLD_MS        10     // keep the cursor hidden this long after the last fast moment
#define SHOW_WINDOW_MS 12     // bringing it back looks at the speed over only this long
#define COVER_PX       10.0   // how much of a 32 px cursor covers one point as it passes

static double Dist(Sample a, Sample b) { double dx = b.x - a.x, dy = b.y - a.y; return sqrt(dx * dx + dy * dy); }

void Engine_Reset(Engine *e)
{
    e->histN = 0;
    e->fastEnough = e->hideWanted = e->drawing = 0;
    e->crossedAt = 0;
    e->moves = 0;
}

void Engine_Shift(Engine *e, double x, double y)
{
    // The position is the picture's corner, so another picture moves it by the difference of their hotspots. That difference is
    // what is left of the step after taking off the last movement.
    if (!e->histN) return;
    Sample a = e->hist[e->histN - 1], b = e->histN > 1 ? e->hist[e->histN - 2] : a;
    double dx = x - a.x - (a.x - b.x), dy = y - a.y - (a.y - b.y);
    for (int i = 0; i < e->histN; i++) { e->hist[i].x += dx; e->hist[i].y += dy; }
}

int Engine_Awake(const Engine *e, const CmbSettings *set, int64_t now)
{
    return now - e->lastDrawn < set->trailMs + 40 || e->hideWanted;
}

void Engine_Sample(Engine *e, const CmbSettings *set, double x, double y, int64_t now)
{
    Sample *hist = e->hist;
    // The mouse moved at the last look, and this one comes late: on a busy computer that is no rest, however long it took.
    int late = e->fixes && e->histN && hist[e->histN - 1].t <= e->lastMove && now - e->lastMove < 500;
    if (!Engine_Awake(e, set, now) && e->fastEnough && !late) { e->fastEnough = 0; e->drawing = 0; e->crossedAt = 0; }   // start below the minimum again

    int changed = e->histN == 0 || hist[e->histN - 1].x != x || hist[e->histN - 1].y != y;
    if (e->fixes && changed && e->histN)
    {
        double jump = Dist(hist[e->histN - 1], (Sample){ x, y, now });
        int still = now - e->lastMove > 30 && !late;   // nobody gets from rest to this speed within one refresh
        if (still && jump > (e->w > e->h ? e->w : e->h) / 12) Engine_Reset(e);
    }
    // Over 40% of the desktop in one step is no hand movement: drop the trail. The desktop is one monitor here: positions are
    // taken on one at a time, and the trail is dropped when it changes. A late look may find the hand further on.
    double room = e->fixes && late ? fmax(1, (now - e->lastMove) / 33.0) : 1;
    if (changed && e->histN && (fabs(x - hist[e->histN - 1].x) * 5 > e->w * 2 * room || fabs(y - hist[e->histN - 1].y) * 5 > e->h * 2 * room))
    {
        if (e->fixes) Engine_Reset(e);   // the next look is a whole refresh away: show the cursor, as there is no blur till then
        else e->histN = 0;
    }
    if (changed && e->histN && hist[e->histN - 1].t == now)   // several reports within a ms: keep the newest
    {
        hist[e->histN - 1].x = x; hist[e->histN - 1].y = y;
    }
    else if (changed || e->histN == 0 || now - hist[e->histN - 1].t >= 4)
    {
        if (e->histN == MAX_SAMPLES) { memmove(hist, hist + 1, (MAX_SAMPLES - 1) * sizeof *hist); e->histN--; }
        hist[e->histN++] = (Sample){ x, y, now };
    }
    if (changed) { e->moves = now - e->lastMove <= 40 || late ? e->moves + 1 : 1; e->lastMove = now; }
    int drop = 0;
    while (e->histN - drop > 1 && now - hist[drop].t > set->trailMs) drop++;
    if (e->fixes && drop && hist[drop].t - hist[drop - 1].t < 500) drop--;
    if (drop) { memmove(hist, hist + drop, (e->histN - drop) * sizeof *hist); e->histN -= drop; }

    // Speed over the trail window: the blur is drawn above the draw speed and stops below half of it, each only once the speed
    // has stayed past that line for 16 ms. The real cursor is hidden when very fast; bringing it back looks at only the last few
    // ms (from sample j on), so it returns as soon as the mouse stops or slows.
    int histN = e->histN;
    int64_t dt = hist[histN - 1].t - hist[0].t;
    int j = histN - 1;
    while (j > 0 && now - hist[j - 1].t <= SHOW_WINDOW_MS) j--;
    double path = 0, recentPath = 0;
    for (int i = 1; i < histN; i++)
    {
        double d = Dist(hist[i - 1], hist[i]);
        path += d;
        if (i > j) recentPath += d;
    }
    int real = !e->fixes || e->moves > 1 || e->drawing;   // one lone step may be the desktop moving the pointer
    double speed = dt >= 4 ? path * 1000.0 / dt : 0;
    double drawAt = set->drawSpeedCm * e->pxPerCm * (e->fastEnough ? 0.5 : 1);
    int want = real && histN > 1 && (set->drawSpeedCm == 0 || (dt >= 4 && speed >= drawAt));
    if (want == e->fastEnough || histN < 2 || set->drawSpeedCm == 0) { e->crossedAt = 0; e->fastEnough = want; }
    else if (!e->crossedAt) e->crossedAt = now;
    else if (now - e->crossedAt >= 16) { e->crossedAt = 0; e->fastEnough = want; }
    int wasHidden = e->hideWanted;
    if (!set->hideWhenFast || e->drawFailed) e->hideWanted = 0;
    else if (dt >= 8)
    {
        double hide = set->hideSpeedCm * e->pxPerCm;
        int64_t recentDt = now - hist[j].t;
        double recent = recentDt >= 4 ? recentPath * 1000.0 / recentDt : speed;
        if (real && speed > hide) { e->hideWanted = 1; e->lastFast = now; }
        else if (e->hideWanted && recent < hide * 0.5 && now - e->lastFast > HOLD_MS) e->hideWanted = 0;
    }
    if (e->hideWanted && now - e->lastMove > HOLD_MS + SHOW_WINDOW_MS) e->hideWanted = 0;   // stopped
    // The minimum blur speed only decides drawing; hiding goes by its own speed. A hidden cursor always gets its blur, so the
    // pointer never disappears.
    e->drawing = e->fastEnough || e->hideWanted;
    if ((changed || e->hideWanted != wasHidden) && e->drawing) e->lastDrawn = now;
}

int Engine_Render(const Engine *e, const CmbSettings *set, const Sprite *sp, int64_t now, Copy *copies, Box *box)
{
    const Sample *pts = e->hist;
    int np = e->histN;
    if (np < 2 || !e->drawing) return 0;

    Sample last = pts[np - 1];
    int anyMove = 0;
    for (int i = 0; i < np && !anyMove; i++) anyMove = pts[i].x != last.x || pts[i].y != last.y;
    if (!anyMove) return 0;   // stationary: nothing to blur

    int sw = sp->w, sh = sp->h, hx = sp->hx, hy = sp->hy;
    int minX = INT_MAX, minY = INT_MAX, maxX = INT_MIN, maxY = INT_MIN;
    double total = 0;
    for (int i = 0; i < np; i++)
    {
        int px = (int)lround(pts[i].x) - hx, py = (int)lround(pts[i].y) - hy;
        if (px < minX) minX = px;
        if (py < minY) minY = py;
        if (px + sw > maxX) maxX = px + sw;
        if (py + sh > maxY) maxY = py + sh;
        if (i) total += Dist(pts[i - 1], pts[i]);
    }
    double step = total / MAX_COPIES > 1 ? total / MAX_COPIES : 1;   // dense, faint copies read as a smooth blur, not separate ghosts
    double cover = COVER_PX * sp->size / 32.0, peak = set->opacity / 100.0, trail = set->trailMs;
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
            double age = (now - (a.t + (b.t - a.t) * t)) / trail;   // 0 at the pointer, 1 at the end of the trail
            if (age >= 1) continue;
            double life = 1.0 - age * age;   // nearly full strength behind the pointer, fading out toward the end
            // About cover/step copies overlap at each point; layered on top of each other they add up to the target opacity when
            // each has 1 - (1 - target)^(step/cover).
            double target = peak * life, overlap = cover / step;
            double alpha = overlap > 1 ? 1 - pow(1 - target, 1 / overlap) : target;
            if (alpha * 255 < 0.5) continue;
            copies[n].x = (int)lround(a.x + dx * t) - hx - minX;
            copies[n].y = (int)lround(a.y + dy * t) - hy - minY;
            copies[n].a = alpha > 1 ? 1.0f : (float)alpha;
            n++;
        }
    }
    *box = (Box){ minX, minY, maxX - minX, maxY - minY };
    return n;
}
