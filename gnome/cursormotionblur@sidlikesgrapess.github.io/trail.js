// Draws the trail on the graphics card: every copy is the live cursor's own picture, so nothing is ever read back from it.
//
// The copies go onto a clear canvas, oldest first, and the canvas over the screen, as src/render.c does. Its Blend() rounds down
// at each copy, which over a hundred faint ones shifts soft colours visibly. So the shader rounds each copy down too, and takes
// off what Blend() loses on average of what is under it. The canvas has fractions (16-bit floats): 8 bits would swallow that.
// Where the shell can't do this, the copies go straight onto the screen.
import Clutter from 'gi://Clutter';
import Cogl from 'gi://Cogl';
import GObject from 'gi://GObject';

const STEP = 256;   // the canvas grows by this many pixels, so it isn't made anew every frame
const BLEND = `
    if (cogl_color_out == vec4 (0.0))
        discard;
    cogl_color_out = (floor (floor (cogl_color_out * 255.0 + 0.5) * cmb_opacity / 256.0) - 0.45) / 255.0;`;

// One for as long as the shell runs: Cogl compiles the shader again for every new one, and keeps them all.
let snippet = null;

export const TrailContent = GObject.registerClass({
    Implements: [Clutter.Content],
}, class TrailContent extends GObject.Object {
    // cogl: mutter's CoglContext; safe: wraps what the shell calls
    _init(cogl, safe) {
        super._init();
        this.trail = null;    // {texture, copies, x, y, w, h, pw, ph, scale, smooth}: x, y in stage units inside the actor, the
                              // rest in the monitor's pixels: w, h of the trail, pw, ph of the cursor
        this.plain = false;   // no canvas here
        this._cogl = cogl;
        this._paint = safe(node => this._draw(node));
        this.free();
    }

    // Gives the canvas back.
    free() {
        this._canvas = null;   // {w, h, target, over: draws it on the screen}
        this._pipes = null;    // {texture, smooth, base, at: by opacity}
    }

    vfunc_get_preferred_size() {
        return [false, 0, 0];
    }

    vfunc_paint_content(actor, node, _paintContext) {
        this._paint(node);
    }

    _draw(node) {
        const t = this.trail;
        if (!t)
            return;
        if (!this.plain) {
            try {
                node.add_child(this._drawCanvas(t));
                return;
            } catch (e) {
                this.plain = true;
                this.free();
                console.warn(`CursorMotionBlur: drawing without a canvas: ${e.message}`);
            }
        }
        const Color = Clutter.Color ?? Cogl.Color, filter = t.smooth ? Clutter.ScalingFilter.LINEAR : Clutter.ScalingFilter.NEAREST;   // Clutter's until GNOME 46
        this._copies(node, t, t.x, t.y, t.scale, a =>   // multiplies the picture: white at the copy's opacity (TextureNode premultiplies it)
            new Clutter.TextureNode(t.texture, new Color({red: 255, green: 255, blue: 255, alpha: a}), filter, filter));
    }

    // One paint node per run of copies with the same opacity, in order.
    _copies(parent, t, x, y, scale, newNode) {
        const box = new Clutter.ActorBox();
        let run = null, opacity = 0;
        for (const c of t.copies) {
            const a = Math.floor(c.a * 255 + 0.5);
            if (a !== opacity) {
                opacity = a;
                run = newNode(a);
                parent.add_child(run);
            }
            box.x1 = x + c.x / scale;
            box.y1 = y + c.y / scale;
            box.x2 = x + (c.x + t.pw) / scale;
            box.y2 = y + (c.y + t.ph) / scale;
            run.add_rectangle(box);
        }
    }

    _drawCanvas(t) {
        if (!(this._canvas?.w >= t.w && this._canvas.h >= t.h))
            this._canvas = this._newCanvas(t);
        if (this._pipes?.texture !== t.texture || this._pipes.smooth !== t.smooth) {
            const base = this._newPipeline(t.texture, t.smooth);
            snippet ??= Cogl.Snippet.new(Cogl.SnippetHook.FRAGMENT, 'uniform float cmb_opacity;', BLEND);
            base.add_snippet(snippet);
            this._pipes = {texture: t.texture, smooth: t.smooth, base, at: []};
        }
        const {w, h, target, over} = this._canvas, {base, at} = this._pipes;
        const layer = Clutter.LayerNode.new_to_framebuffer(target, over);   // clears the canvas first
        this._copies(layer, t, 0, 0, 1, a => {
            if (!at[a]) {
                at[a] = base.copy();
                at[a].set_uniform_1f(at[a].get_uniform_location('cmb_opacity'), a + 1);   // 2-256, so full opacity is exact
            }
            return Clutter.PipelineNode.new(at[a]);
        });
        const box = new Clutter.ActorBox();
        box.x1 = t.x;
        box.y1 = t.y;
        box.x2 = t.x + t.w / t.scale;
        box.y2 = t.y + t.h / t.scale;
        layer.add_texture_rectangle(box, 0, 0, t.w / w, t.h / h);
        return layer;
    }

    _newCanvas(t) {
        const w = Math.max(this._canvas?.w ?? 0, Math.ceil(t.w / STEP) * STEP), h = Math.max(this._canvas?.h ?? 0, Math.ceil(t.h / STEP) * STEP);
        const texture = Cogl.Texture2D.new_with_format(this._cogl, w, h, Cogl.PixelFormat.RGBA_FP_16161616_PRE);
        const target = Cogl.Offscreen.new_with_texture(texture);
        target.allocate();
        target.orthographic(0, 0, w, h, -1, 1);
        target.set_viewport(0, 0, w, h);
        return {w, h, target, over: this._newPipeline(texture, false)};
    }

    _newPipeline(texture, smooth) {
        const p = Cogl.Pipeline.new(this._cogl), filter = smooth ? Cogl.PipelineFilter.LINEAR : Cogl.PipelineFilter.NEAREST;
        p.set_layer_texture(0, texture);
        p.set_layer_filters(0, filter, filter);
        p.set_layer_wrap_mode(0, Cogl.PipelineWrapMode.CLAMP_TO_EDGE);
        return p;
    }
});
