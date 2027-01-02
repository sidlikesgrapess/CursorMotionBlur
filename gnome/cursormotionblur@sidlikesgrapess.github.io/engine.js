// linux/app/engine.c in JavaScript, line for line: the cursor path, when to blur, when to hide the real cursor, and the copies
// of each frame. test/engine.mjs compares the two bit for bit. No GNOME imports: positions are whole pixels of the monitor (the
// picture's top-left corner), times whole ms.
const HOLD_MS = 10;          // keep the cursor hidden this long after the last fast moment
const SHOW_WINDOW_MS = 12;   // bringing it back looks at the speed over only this long
const COVER_PX = 10;         // how much of a 32 px cursor covers one point as it passes
const MAX_SAMPLES = 512;
const MAX_COPIES = 100;      // the most copies spread along the trail in one frame
const COPY_BUF = 612;        // room for the copies of one frame: MAX_COPIES, plus one for each of the 511 segments of a full path

// C's lround(): halves away from zero.
export function lround(v) {
    const t = Math.trunc(v);
    return Math.abs(v - t) >= 0.5 ? t + Math.sign(v) : t;
}

function dist(a, b) {
    const dx = b.x - a.x, dy = b.y - a.y;
    return Math.sqrt(dx * dx + dy * dy);
}

export class Engine {
    constructor() {
        this.hist = [];            // {x, y, t}
        this.fastEnough = false;   // above the minimum blur speed (switched only after 16 ms past the line)
        this.hideWanted = false;   // the real cursor should be hidden
        this.drawing = false;
        this.drawFailed = false;   // set by the caller when a frame couldn't be shown: never hide the cursor then
        this.moves = 0;            // looks in a row at which the pointer had moved
        this.lastMove = this.lastDrawn = -100000;
        this.lastFast = this.crossedAt = 0;
        this.pxPerCm = 38;         // turns the speeds of the settings into px/s
        this.w = this.h = 1;       // the monitor's size, in px
        this.fixes = true;         // what looking once per refresh needs on top of the Windows rules; false to compare with Windows
    }

    reset() {
        this.hist = [];
        this.fastEnough = this.hideWanted = this.drawing = false;
        this.crossedAt = this.moves = 0;
    }

    // Another picture, now at (x, y): its hotspot is elsewhere, so the path moves by what is left of the step after taking off
    // the last movement.
    shift(x, y) {
        const h = this.hist, n = h.length;
        if (!n)
            return;
        const a = h[n - 1], b = n > 1 ? h[n - 2] : a;
        const dx = x - a.x - (a.x - b.x), dy = y - a.y - (a.y - b.y);
        for (const s of h) {
            s.x += dx;
            s.y += dy;
        }
    }

    awake(set, now) {
        return now - this.lastDrawn < set.trailMs + 40 || this.hideWanted;
    }

    sample(set, x, y, now) {
        let last = this.hist.at(-1);
        // The mouse moved at the last look, and this one comes late: on a busy computer that is no rest, however long it took.
        const late = this.fixes && !!last && last.t <= this.lastMove && now - this.lastMove < 500;
        if (!this.awake(set, now) && this.fastEnough && !late) {   // start below the minimum again
            this.fastEnough = this.drawing = false;
            this.crossedAt = 0;
        }

        const changed = !last || last.x !== x || last.y !== y;
        if (this.fixes && changed && last) {   // the desktop moved a resting pointer: not a movement
            const still = now - this.lastMove > 30 && !late;   // nobody gets from rest to this speed within one refresh
            if (still && dist(last, {x, y}) > Math.max(this.w, this.h) / 12) {
                this.reset();
                last = undefined;
            }
        }
        // Over 40% of the desktop in one step is no hand movement: drop the trail. The desktop is one monitor here: positions are
        // taken on one at a time, and the trail is dropped when it changes. A late look may find the hand further on.
        const room = late ? Math.max(1, (now - this.lastMove) / 33) : 1;
        if (changed && last && (Math.abs(x - last.x) * 5 > this.w * 2 * room || Math.abs(y - last.y) * 5 > this.h * 2 * room)) {
            if (this.fixes)
                this.reset();   // the next look is a whole refresh away: show the cursor, as there is no blur till then
            else
                this.hist = [];
            last = undefined;
        }
        const hist = this.hist;
        if (changed && last && last.t === now) {   // several looks within a ms: keep the newest
            last.x = x;
            last.y = y;
        } else if (changed || !last || now - last.t >= 4) {
            if (hist.length === MAX_SAMPLES)
                hist.shift();
            hist.push({x, y, t: now});
        }
        if (changed) {
            this.moves = now - this.lastMove <= 40 || late ? this.moves + 1 : 1;
            this.lastMove = now;
        }
        let drop = 0;
        while (hist.length - drop > 1 && now - hist[drop].t > set.trailMs)
            drop++;
        // keep one sample older than the trail, or it is cut off at half strength instead of fading out
        if (this.fixes && drop && hist[drop].t - hist[drop - 1].t < 500)
            drop--;
        hist.splice(0, drop);

        // Speed over the trail window: the blur is drawn above the draw speed and stops below half of it, each only once the
        // speed has stayed past that line for 16 ms. The real cursor is hidden when very fast; bringing it back looks at only
        // the last few ms (from sample j on), so it returns as soon as the mouse stops or slows.
        const n = hist.length, dt = hist[n - 1].t - hist[0].t;
        let j = n - 1;
        while (j > 0 && now - hist[j - 1].t <= SHOW_WINDOW_MS)
            j--;
        let path = 0, recentPath = 0;
        for (let i = 1; i < n; i++) {
            const d = dist(hist[i - 1], hist[i]);
            path += d;
            if (i > j)
                recentPath += d;
        }
        const real = !this.fixes || this.moves > 1 || this.drawing;   // one lone step may be the desktop moving the pointer
        const speed = dt >= 4 ? path * 1000 / dt : 0;
        const drawAt = set.drawSpeedCm * this.pxPerCm * (this.fastEnough ? 0.5 : 1);
        const want = real && n > 1 && (set.drawSpeedCm === 0 || (dt >= 4 && speed >= drawAt));
        if (want === this.fastEnough || n < 2 || set.drawSpeedCm === 0) {
            this.crossedAt = 0;
            this.fastEnough = want;
        } else if (!this.crossedAt) {
            this.crossedAt = now;
        } else if (now - this.crossedAt >= 16) {
            this.crossedAt = 0;
            this.fastEnough = want;
        }
        const wasHidden = this.hideWanted;
        if (!set.hideWhenFast || this.drawFailed) {
            this.hideWanted = false;
        } else if (dt >= 8) {
            const hide = set.hideSpeedCm * this.pxPerCm, recentDt = now - hist[j].t;
            const recent = recentDt >= 4 ? recentPath * 1000 / recentDt : speed;
            if (real && speed > hide) {
                this.hideWanted = true;
                this.lastFast = now;
            } else if (this.hideWanted && recent < hide * 0.5 && now - this.lastFast > HOLD_MS) {
                this.hideWanted = false;
            }
        }
        if (this.hideWanted && now - this.lastMove > HOLD_MS + SHOW_WINDOW_MS)
            this.hideWanted = false;   // stopped
        // The minimum blur speed only decides drawing; hiding goes by its own speed. A hidden cursor always gets its blur, so
        // the pointer never disappears.
        this.drawing = this.fastEnough || this.hideWanted;
        if ((changed || this.hideWanted !== wasHidden) && this.drawing)
            this.lastDrawn = now;
    }

    // This frame's copies of a w x h picture, oldest first: {copies: [{x, y, a: opacity 0-1}], x, y, w, h}, the copies relative
    // to that box; null: nothing to draw. sp.size: the cursor size the picture belongs to (32 px on Windows at 100%).
    render(set, sp, now) {
        const pts = this.hist, np = pts.length;
        if (np < 2 || !this.drawing)
            return null;
        const last = pts[np - 1];
        if (pts.every(p => p.x === last.x && p.y === last.y))
            return null;   // stationary: nothing to blur

        let minX = Infinity, minY = Infinity, maxX = -Infinity, maxY = -Infinity, total = 0;
        for (let i = 0; i < np; i++) {
            const x = lround(pts[i].x), y = lround(pts[i].y);
            minX = Math.min(minX, x);
            minY = Math.min(minY, y);
            maxX = Math.max(maxX, x + sp.w);
            maxY = Math.max(maxY, y + sp.h);
            if (i)
                total += dist(pts[i - 1], pts[i]);
        }
        const step = Math.max(total / MAX_COPIES, 1);   // dense, faint copies read as a smooth blur, not separate ghosts
        const cover = COVER_PX * sp.size / 32, peak = set.opacity / 100;
        const copies = [];
        for (let i = 1; i < np && copies.length < COPY_BUF; i++) {
            const a = pts[i - 1], b = pts[i], dx = b.x - a.x, dy = b.y - a.y, d = Math.sqrt(dx * dx + dy * dy);
            if (d < 0.5)
                continue;
            const k = Math.max(Math.trunc(d / step), 1);
            for (let c = 0; c < k && copies.length < COPY_BUF; c++) {
                const t = c / k;
                const age = (now - (a.t + (b.t - a.t) * t)) / set.trailMs;   // 0 at the pointer, 1 at the end of the trail
                if (age >= 1)
                    continue;
                const life = 1 - age * age;   // nearly full strength behind the pointer, fading out toward the end
                // About cover/step copies overlap at each point; layered on top of each other they add up to the target opacity
                // when each has 1 - (1 - target)^(step/cover).
                const target = peak * life, overlap = cover / step;
                const alpha = overlap > 1 ? 1 - Math.pow(1 - target, 1 / overlap) : target;
                if (alpha * 255 < 0.5)
                    continue;
                copies.push({x: lround(a.x + dx * t) - minX, y: lround(a.y + dy * t) - minY, a: Math.fround(Math.min(alpha, 1))});
            }
        }
        return copies.length ? {copies, x: minX, y: minY, w: maxX - minX, h: maxY - minY} : null;
    }
}
