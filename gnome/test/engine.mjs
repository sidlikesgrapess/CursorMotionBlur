// engine.js against linux/app/engine.c, bit for bit: `engine_ref | node engine.mjs` (engine_ref.c says what comes in).
import fs from 'node:fs';
import {Engine} from '../cursormotionblur@sidlikesgrapess.github.io/engine.js';

const bits = new DataView(new ArrayBuffer(4));
const float = u => (bits.setUint32(0, u), bits.getFloat32(0));
let e, set, sp, path = 0, looks = 0, frames = 0, copies = 0, hidden = 0, bad = 0, lastBit = 0;
for (const line of fs.readFileSync(0, 'latin1').split('\n')) {
    const what = line[0], v = line.slice(2).split(' ').map(Number);
    if (what === 'P') {
        path++;
        e = new Engine();
        set = {opacity: v[0], drawSpeedCm: v[1], trailMs: v[2], hideWhenFast: !!v[3], hideSpeedCm: v[4]};
        Object.assign(e, {pxPerCm: v[5], w: v[6], h: v[7], fixes: !!v[8]});
        sp = {w: v[9], h: v[10], size: v[11]};
    } else if (what === 'F') {
        e.drawFailed = !!v[0];
    } else if (what === 'R') {
        e.reset();
    } else if (what === 'H') {
        e.shift(v[0], v[1]);
    } else if (what === 'S') {
        looks++;
        e.sample(set, v[0], v[1], v[2]);
        const f = e.render(set, sp, v[2]);
        const got = [e.fastEnough, e.hideWanted, e.drawing, e.moves, e.hist.length, e.lastMove, e.lastFast, e.lastDrawn, e.crossedAt,
            f ? f.copies.length : 0, ...f ? [f.x, f.y, f.w, f.h] : []].map(Number);
        let ok = got.every((g, i) => g === v[3 + i]) && v.length === 3 + got.length + 3 * v[12];
        for (let i = 0; ok && i < v[12]; i++) {
            const c = f.copies[i], o = 17 + 3 * i, a = float(v[o + 2]);
            ok = c.x === v[o] && c.y === v[o + 1];
            if (c.a !== a) {   // pow() of another maths library: may be off in the last bit
                lastBit++;
                ok &&= Math.abs(c.a - a) <= a * 2 ** -22 && Math.floor(c.a * 255 + 0.5) === Math.floor(a * 255 + 0.5);
            }
        }
        if (f) {
            frames++;
            copies += f.copies.length;
            hidden += e.hideWanted;
        }
        if (!ok && ++bad <= 5)
            console.log(`path ${path}, at ${v[2]} ms: differs`, got.slice(0, 14).join(' '), '| engine.c', v.slice(3, 17).join(' '));
    }
}
if (frames < 1000 || hidden < 100)
    bad++, console.log('too few frames compared');
console.log(`${bad ? `${bad} looks differ` : 'engine.js is engine.c'}: ${path} paths, ${looks} looks, ${frames} frames (${hidden} with the cursor hidden), ` +
    `${copies} copies, ${lastBit} opacities off in the last bit`);
process.exit(bad ? 1 : 0);
