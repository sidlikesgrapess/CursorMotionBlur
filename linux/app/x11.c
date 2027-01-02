// cursor.c, overlay.c and desktop.c for X11 (cursormotionblur-engine-x11). The X server tells where the cursor is and what it looks
// like, and hides it; nothing needs a special right, and what a program that dies had hidden or shown, the server puts back.
//
// The blur is in a window over the whole monitor that takes no clicks. It needs a compositor: without one there is no transparency.
#include "app.h"
#include <X11/XKBlib.h>
#include <X11/Xproto.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/shape.h>
#include <math.h>
#include <poll.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <time.h>
#include <xcb/present.h>

#define EXIT_LOST 75        // see loop.c

typedef struct { char name[32]; int x, y, w, h, hz; } Monitor;

static Display *dpy;
static Window root, win;
static int compositeOp, shmOp, xiOp, fixesEv, rrEv, xkbEv;
static Atom aActive, aState, aFullscreen, aManager;
static CmbSettings cfg;

static Monitor mons[16], *mon;      // mon: the one the cursor is on
static int nMons;
static double pxPerCm;              // of the main monitor: X11 moves the pointer by the same number of pixels on all of them
static int lastX, lastY;
static int64_t lastMove;
static int rests;                   // the last look found it where it was
static int awake;                   // the mouse moves: we look where it is; asleep, the server tells when it moves

static Window under;                // what the pointer is over
static int covered;                 // that covers the monitor and goes round the window manager: it may be a lock screen, above the blur
static int hiding, picStale = 1;
static Sprite sprite;
static uint32_t *spritePx;

static int64_t mapAt;
static int composited, mapped, away;    // away: a fullscreen app or the lock screen is in front
static int up, settled;             // the window covers the monitor; and the server has done so
static int shown, taken;
static Box drawn, next, place;      // on screen; about to be; what is sent for it (both, so that the old picture goes with it)
static GC gc;
static XImage *image;
static XShmSegmentInfo shm;
static int shmOk;

static int64_t Now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }

static int OnError(Display *d, XErrorEvent *e)   // windows and cursors come and go: an error is only an answer
{
    (void)d;
    if (e->request_code == compositeOp && e->error_code == BadAccess) composited = 1;
    if (e->request_code == X_GrabKey) taken = 1;
    if (e->request_code == shmOp) shmOk = 0;
    return 0;
}

static int OnLost(Display *d) { (void)d; _exit(EXIT_LOST); }   // the X server is gone

// ---- the mouse, the hotkey ----

// Asleep: any movement is reported. Awake: only another cursor picture. Switched off: nothing.
static void Listen(void)
{
    static int was = -1;
    int now = !cfg.enabled ? 0 : awake ? 2 : 1;
    if (now == was) return;
    was = now;
    unsigned char bits[XIMaskLen(XI_RawMotion)] = { 0 };
    if (now == 1) XISetMask(bits, XI_RawMotion);
    XIEventMask m = { XIAllMasterDevices, sizeof bits, bits };
    XISelectEvents(dpy, root, &m, 1);
    XFixesSelectCursorInput(dpy, root, now == 2 ? XFixesDisplayCursorNotifyMask : 0);
    if (now == 2) picStale = 1;
}

static void Wake(void) { lastMove = Now(); awake = 1; rests = 0; Listen(); }

static void ApplyHotkey(void)
{
    static unsigned mods, key, was[34];
    int same = mods == cfg.hotMods && key == cfg.hotKey, lo, hi, n = 0;
    mods = cfg.hotMods; key = cfg.hotKey;
    unsigned m = (mods & CMB_MOD_CONTROL ? ControlMask : 0) | (mods & CMB_MOD_ALT ? Mod1Mask : 0) | (mods & CMB_MOD_SHIFT ? ShiftMask : 0);
    unsigned locks = LockMask | XkbKeysymToModifiers(dpy, XKB_KEY_Num_Lock) | XkbKeysymToModifiers(dpy, XKB_KEY_Scroll_Lock);
    unsigned keys[34] = { [32] = m, [33] = locks };   // a mark for each key, then the modifiers
    XDisplayKeycodes(dpy, &lo, &hi);
    XkbStateRec now = { 0 };
    XkbGetState(dpy, XkbUseCoreKbd, &now);
    for (int g = 0; g < 4 && !n; g++)   // the keyboard layout in use, else the first one that has the key
        for (int k = lo; k <= hi; k++)
        {
            int group = (now.group + g) % 4;
            unsigned a = XkbKeycodeToKeysym(dpy, k, group, 0), b = XkbKeycodeToKeysym(dpy, k, group, 1);
            if (cmb_vk_from_keysym(a) != key && !(b >= XKB_KEY_KP_Space && b <= XKB_KEY_KP_9 && cmb_vk_from_keysym(b) == key)) continue;
            n++;
            keys[k / 8] |= 1u << k % 8;
        }
    if (!memcmp(keys, was, sizeof keys)) return;   // using another keyboard gets here too: a press between letting go and taking would be lost
    memcpy(was, keys, sizeof keys);
    XUngrabKey(dpy, AnyKey, AnyModifier, root);
    taken = 0;
    for (int k = lo; k <= hi; k++)
        for (unsigned l = locks; keys[k / 8] >> k % 8 & 1; l = (l - 1) & locks)   // whatever Caps Lock and Num Lock are
        {
            XGrabKey(dpy, k, m | l, root, False, GrabModeAsync, GrabModeAsync);
            if (!l) break;
        }
    XSync(dpy, False);
    if (!taken || same) return;
    char text[64];
    cmb_hotkey_text(mods, key, text, sizeof text);
    fprintf(stderr, "The hotkey %s is already used by another program. Please pick a different one in the settings.\n", text);
}

void Desk_Settings(const CmbSettings *set)
{
    int same = cfg.hotMods == set->hotMods && cfg.hotKey == set->hotKey;
    cfg = *set;
    if (!dpy) return;
    if (!same) ApplyHotkey();
    if (!cfg.enabled) awake = 0;
    Listen();
}

static void Event(void)
{
    static unsigned held;   // the hotkey, until it is released: no toggling by auto-repeat
    XEvent ev;
    XNextEvent(dpy, &ev);
    if (ev.type == GenericEvent && ev.xcookie.extension == xiOp) { if (ev.xcookie.evtype == XI_RawMotion) Wake(); }
    else if (ev.type == fixesEv + XFixesCursorNotify) picStale = 1;
    else if (ev.type == fixesEv + XFixesSelectionNotify)   // the compositor goes: our window would turn black
    {
        if (((XFixesSelectionNotifyEvent *)&ev)->owner == None) Ov_Trim();
    }
    else if (ev.type == rrEv + RRScreenChangeNotify || ev.type == rrEv + RRNotify || ev.type == ConfigureNotify)   // other monitors
    {
        XRRUpdateConfiguration(&ev);
        nMons = 0;
        Ov_Trim();
    }
    else if (ev.type == MappingNotify)
    {
        XRefreshKeyboardMapping(&ev.xmapping);
        if (ev.xmapping.request != MappingPointer) ApplyHotkey();
    }
    else if (ev.type == xkbEv) ApplyHotkey();   // another keyboard layout
    else if (ev.type == KeyPress && !held)
    {
        held = ev.xkey.keycode;
        CmbSettings s;   // the engine and the tray see the file change
        cmb_settings_load(&s);
        s.enabled = !s.enabled;
        cmb_settings_save(&s);
    }
    else if (ev.type == KeyRelease && ev.xkey.keycode == held) held = 0;
}

// ---- monitors ----

static void *Prop(Window w, Atom a, Atom type, unsigned long *n)   // to be freed with XFree; NULL: it has none
{
    Atom t;
    int f;
    unsigned long left;
    unsigned char *v = NULL;
    *n = 0;
    if (XGetWindowProperty(dpy, w, a, 0, 65536, False, type, &t, &f, n, &left, &v)) return NULL;
    if (t != type || !*n) { if (v) XFree(v); return NULL; }
    return v;
}

static int Resource(const char *name)   // 0: not set
{
    unsigned long n;
    char *res = Prop(root, XA_RESOURCE_MANAGER, XA_STRING, &n);
    const char *p = res ? strstr(res, name) : NULL;
    int v = p ? atoi(p + strlen(name)) : 0;
    if (res) XFree(res);
    return v;
}

static double PixelsPerCm(int px, int mm)
{
    int dpi = Resource("Xft.dpi:");
    double fallback = fmax(20, (dpi > 0 ? dpi : 96) / 2.54);
    return mm >= 150 && mm <= 2500 && px >= 320 ? px * 10.0 / mm : fallback;
}

static void FindMonitors(void)
{
    int n = 0;
    XRRScreenResources *r = XRRGetScreenResourcesCurrent(dpy, root);
    XRRMonitorInfo *m = XRRGetMonitors(dpy, root, True, &n);
    nMons = 0;
    for (int i = 0; m && i < n && nMons < 16; i++)
    {
        Monitor *o = &mons[nMons++];
        char *name = XGetAtomName(dpy, m[i].name);
        *o = (Monitor){ .x = m[i].x, .y = m[i].y, .w = m[i].width, .h = m[i].height, .hz = 60 };
        snprintf(o->name, sizeof o->name, "%s", name ? name : "");
        if (name) XFree(name);
        if (i == 0 || m[i].primary)
        {
            // the size may be given as if the monitor wasn't rotated
            int mm = (m[i].width > m[i].height) == (m[i].mwidth > m[i].mheight) ? m[i].mwidth : m[i].mheight;
            pxPerCm = PixelsPerCm(m[i].width, mm);
        }
        XRROutputInfo *out = r && m[i].noutput ? XRRGetOutputInfo(dpy, r, m[i].outputs[0]) : NULL;
        XRRCrtcInfo *c = out && out->crtc ? XRRGetCrtcInfo(dpy, r, out->crtc) : NULL;
        for (int k = 0; c && k < r->nmode; k++)
            if (r->modes[k].id == c->mode && r->modes[k].hTotal && r->modes[k].vTotal)
            {
                double hz = (double)r->modes[k].dotClock / r->modes[k].hTotal / r->modes[k].vTotal;
                if (r->modes[k].modeFlags & RR_Interlace) hz *= 2;
                if (r->modes[k].modeFlags & RR_DoubleScan) hz /= 2;
                if (hz >= 20 && hz <= 1000) o->hz = (int)(hz + 0.5);
            }
        if (c) XRRFreeCrtcInfo(c);
        if (out) XRRFreeOutputInfo(out);
    }
    if (m) XRRFreeMonitors(m);
    if (r) XRRFreeScreenResources(r);
}

static Monitor *MonitorAt(int x, int y)
{
    if (!nMons) FindMonitors();
    for (int i = 0; i < nMons; i++)
        if (x >= mons[i].x && y >= mons[i].y && x < mons[i].x + mons[i].w && y < mons[i].y + mons[i].h) return &mons[i];
    return NULL;
}

// ---- the cursor ----

int Cur_Open(char *err, int n) { (void)err; (void)n; return 1; }   // Ov_Open did it

// Only one program may show the windows of others: asking to do that for our own is refused while a compositor does. Taken back
// before the server hears anyone else: a compositor that starts in between would be refused, and end (xfwm4 with all it is).
static void AskComposited(void)
{
    composited = 0;
    XGrabServer(dpy);
    XCompositeRedirectWindow(dpy, win, CompositeRedirectManual);
    XCompositeUnredirectWindow(dpy, win, CompositeRedirectManual);
    XUngrabServer(dpy);
}

static void Map(void)   // out of sight at first: compositors may fade a new window in, and that is over when it is needed
{
    if (!composited || mapped || away) return;
    XMapWindow(dpy, win);
    mapped = 1;
    mapAt = Now();
}

// Whether w, below the pointer, takes the mouse all over the monitor without being a normal window: a lock screen, an old game, or the
// desktop's shell while it is locked or shows a menu. The shell's window is the compositor's, made by the X server (its number has no
// program's part), and takes the mouse only where its panels are otherwise.
static int Covers(Window w, const Monitor *m)
{
    if (!w || !m) return 0;
    if (w >> 18)
    {
        XWindowAttributes a;
        return XGetWindowAttributes(dpy, w, &a) && a.override_redirect && a.class == InputOutput && a.x <= m->x && a.y <= m->y &&
               a.x + a.width >= m->x + m->w && a.y + a.height >= m->y + m->h;
    }
    int n = 0, order, yes = 0;
    XRectangle *r = XShapeGetRectangles(dpy, w, ShapeInput, &n, &order);
    for (int i = 0; r && i < n; i++) yes |= r[i].x <= m->x && r[i].y <= m->y && r[i].x + r[i].width >= m->x + m->w && r[i].y + r[i].height >= m->y + m->h;
    if (r) XFree(r);
    return yes;
}

// The X server may be busy for a while (another program holds it, a monitor comes up): no reason to be killed. But not for ever: the
// engine itself may have been stopped while it waits, and the cursor is hidden until it ends.
#define BUSY_MS 5000

int Cur_Poll(CurState *s)
{
    // The position is the hotspot, as on Windows, and the picture knows its hotspot. So a new picture doesn't move the path, and fb
    // stays the same.
    *s = (CurState){ .fb = 1, .hz = 60 };
    Window w;
    int x, y, i;
    unsigned u;
    AskComposited();
    Alive(BUSY_MS);
    int here = XQueryPointer(dpy, root, &w, &w, &x, &y, &i, &i, &u);   // its answer comes after the refusal
    Alive(HANG_MS);
    settled = up;
    while (XEventsQueued(dpy, QueuedAlready)) Event();
    Map();
    if (x != lastX || y != lastY) { lastX = x; lastY = y; Wake(); } else rests = 1;
    const Monitor *was = mon;
    mon = here ? MonitorAt(x, y) : NULL;
    if (!mon) return 1;
    if (w != under || mon != was || !(w >> 18)) { under = w; covered = Covers(w, mon); }
    s->visible = 1;
    s->x = x - mon->x; s->y = y - mon->y;
    memcpy(s->output, mon->name, sizeof s->output);
    s->modeW = mon->w; s->modeH = mon->h; s->hz = mon->hz; s->pxPerCm = pxPerCm;
    return 1;
}

static int CursorSize(void)   // the size set in the desktop: the X resources follow a change, the environment doesn't
{
    const char *e = getenv("XCURSOR_SIZE");
    int size = Resource("Xcursor.size:");
    if (!size && e) size = atoi(e);
    return size < 8 || size > 256 ? 24 : size;
}

static XFixesCursorImage *ReadPicture(void)
{
    // The X server gives no program the picture of a cursor whose own program has ended (xsetroot), unless another one has taken
    // that one's place in its list. New ones get the free places in turn, so a few more connections find it.
    XFixesCursorImage *c = XFixesGetCursorImage(dpy);
    Display *more[24];
    int n = 0;
    while (!c && n < 24 && (more[n] = XOpenDisplay(NULL))) c = XFixesGetCursorImage(more[n++]);
    while (n) XCloseDisplay(more[--n]);
    return c;
}

const Sprite *Cur_Picture(const CurState *s, double scale)
{
    (void)s; (void)scale;
    if (!picStale) return sprite.px ? &sprite : NULL;
    free(spritePx);
    spritePx = NULL;
    sprite.px = NULL;
    XFixesCursorImage *c = ReadPicture();
    picStale = 0;
    if (!c) return NULL;
    int x0 = c->width, y0 = c->height, x1 = 0, y1 = 0;   // what is visible of it
    for (int y = 0; y < c->height; y++)
        for (int x = 0; x < c->width; x++)
            if (c->pixels[y * c->width + x] >> 24 & 255)
            {
                if (x < x0) x0 = x;
                if (x >= x1) x1 = x + 1;
                if (y < y0) y0 = y;
                y1 = y + 1;
            }
    int w = x1 - x0, h = y1 - y0;
    if (w > 0 && h > 0 && h <= 512 && (spritePx = malloc((size_t)w * h * 4)))   // else its app made it invisible: no blur for it
    {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) spritePx[y * w + x] = (uint32_t)c->pixels[(y0 + y) * c->width + x0 + x];
        // Windows' 32 px pointer shows an arrow 19 px high, and Linux themes one about that size at 24.
        int size = (CursorSize() * 32 + 12) / 24, seen = w > h ? w : h;
        sprite = (Sprite){ w, h, c->xhot - x0, c->yhot - y0, size > seen ? size : seen, sprite.id + 1, spritePx };
    }
    XFree(c);
    picStale = !sprite.px;   // look again next time: an animated cursor has none until its first step, and that isn't reported
    return sprite.px ? &sprite : NULL;
}

int Cur_Error(void) { return 0; }

int Cur_Hide(int on)
{
    if (covered) on = 0;
    if (on == hiding) return 1;
    if (on && Now() - mapAt < 500) return 0;   // picom may still be fading our window in, too faint to stand for the cursor
    if (on) XFixesHideCursor(dpy, root); else XFixesShowCursor(dpy, root);
    XFlush(dpy);
    hiding = on;
    return 1;
}

void Cur_Tick(void) { }
void Cur_Idle(void) { }

// ---- the screen's refresh: the Present extension tells of it, on a connection of its own so that it can be waited for ----

static xcb_connection_t *pace;
static int asked, bad;      // bad: times in a row that it came too late or too soon; some servers only make it up
static uint64_t lastRefresh, askedAt;   // us

static uint64_t NowUs(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000ull + t.tv_nsec / 1000; }

int Cur_NextFrame(void)
{
    if (!settled || bad >= 5 || (asked && ++bad >= 5)) return -1;
    if (!pace)
    {
        pace = xcb_connect(DisplayString(dpy), NULL);
        const xcb_query_extension_reply_t *q = xcb_connection_has_error(pace) ? NULL : xcb_get_extension_data(pace, &xcb_present_id);
        if (!q || !q->present) { bad = 5; return -1; }
        xcb_present_select_input(pace, xcb_generate_id(pace), (xcb_window_t)win, XCB_PRESENT_EVENT_MASK_COMPLETE_NOTIFY);
    }
    if (!asked) { xcb_present_notify_msc(pace, (xcb_window_t)win, 0, 0, 1, 0); askedAt = NowUs(); }
    asked = 1;
    return xcb_flush(pace) > 0 ? xcb_get_file_descriptor(pace) : -1;
}

void Cur_FrameTaken(void)
{
    xcb_generic_event_t *ev;
    while ((ev = xcb_poll_for_event(pace)))
    {
        if (ev->response_type == 0) bad = 5;   // refused
        else if ((ev->response_type & 127) == XCB_GE_GENERIC)
        {
            uint64_t t = ((xcb_present_complete_notify_event_t *)ev)->ust;   // a real one is never more than one refresh away
            bad = mon && (t - lastRefresh < 800000u / mon->hz || t > askedAt + 1200000u / mon->hz) ? bad + 1 : 0;
            lastRefresh = t;
            asked = 0;
        }
        free(ev);
    }
    if (xcb_connection_has_error(pace)) bad = 5;
}

// ---- the overlay ----

int Ov_Open(char *err, int n)
{
    XSetErrorHandler(OnError);
    XSetIOErrorHandler(OnLost);
    dpy = XOpenDisplay(NULL);
    if (!dpy) { snprintf(err, n, "No X11 desktop is running."); return -1; }
    int s = DefaultScreen(dpy), i, major = 2, minor = 2, fixes = 5, fixesMinor = 0, rr = 1, rrMinor = 5;
    root = RootWindow(dpy, s);
    XVisualInfo v;
    // XInput before 2.1 says nothing of the mouse while another program holds it
    const char *lacks = !XQueryExtension(dpy, "XInputExtension", &xiOp, &i, &i) || XIQueryVersion(dpy, &major, &minor) || major * 10 + minor < 21 ? "XInput 2.1"
                      : !XFixesQueryExtension(dpy, &fixesEv, &i) || !XFixesQueryVersion(dpy, &fixes, &fixesMinor) || fixes < 4 ? "XFixes 4"
                      : !XRRQueryExtension(dpy, &rrEv, &i) || !XRRQueryVersion(dpy, &rr, &rrMinor) || rr * 10 + rrMinor < 15 ? "RandR 1.5"
                      : !XQueryExtension(dpy, "Composite", &compositeOp, &i, &i) ? "Composite"
                      : !XMatchVisualInfo(dpy, s, 32, TrueColor, &v) ? "transparent windows" : NULL;
    if (lacks) { snprintf(err, n, "This X server lacks something CursorMotionBlur needs (%s).", lacks); return 0; }
    aActive = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    aState = XInternAtom(dpy, "_NET_WM_STATE", False);
    aFullscreen = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    char cm[32];
    snprintf(cm, sizeof cm, "_NET_WM_CM_S%d", s);
    aManager = XInternAtom(dpy, cm, False);

    XSetWindowAttributes a = { .override_redirect = True, .colormap = XCreateColormap(dpy, root, v.visual, AllocNone) };
    win = XCreateWindow(dpy, root, -10, -10, 1, 1, 0, 32, InputOutput, v.visual, CWOverrideRedirect | CWColormap | CWBackPixel | CWBorderPixel, &a);
    XserverRegion none = XFixesCreateRegion(dpy, NULL, 0);
    XFixesSetWindowShapeRegion(dpy, win, ShapeInput, 0, 0, none);
    XFixesDestroyRegion(dpy, none);
    XStoreName(dpy, win, CMB_NAME);
    XClassHint hint = { "cursormotionblur", "cursormotionblur" };
    XSetClassHint(dpy, win, &hint);
    // what compositors go by: no fading (KWin), no shadow (picom), and it is no reason to stop compositing
    Atom utility = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_UTILITY", False);
    unsigned long keep = 2, no = 0;
    XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False), XA_ATOM, 32, PropModeReplace, (unsigned char *)&utility, 1);
    XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_BYPASS_COMPOSITOR", False), XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&keep, 1);
    XChangeProperty(dpy, win, XInternAtom(dpy, "_COMPTON_SHADOW", False), XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&no, 1);
    gc = XCreateGC(dpy, win, 0, NULL);
    image = XCreateImage(dpy, v.visual, 32, ZPixmap, 0, NULL, 1, 1, 32, 0);
    if (!image) { snprintf(err, n, "Out of memory."); return 0; }
    image->obdata = (char *)&shm;
    XQueryExtension(dpy, "MIT-SHM", &shmOp, &i, &i);

    XSelectInput(dpy, root, StructureNotifyMask);   // monitors set with xrandr --setmonitor are told of only here
    XRRSelectInput(dpy, root, RRScreenChangeNotifyMask | RRCrtcChangeNotifyMask | RROutputChangeNotifyMask);
    XFixesSelectSelectionInput(dpy, root, aManager, XFixesSetSelectionOwnerNotifyMask | XFixesSelectionWindowDestroyNotifyMask | XFixesSelectionClientCloseNotifyMask);
    XkbSetDetectableAutoRepeat(dpy, True, NULL);
    if (!XkbQueryExtension(dpy, &i, &xkbEv, &i, &major, &minor)) xkbEv = -1;
    XkbSelectEventDetails(dpy, XkbUseCoreKbd, XkbStateNotify, XkbAllStateComponentsMask, XkbGroupStateMask);
    ApplyHotkey();
    Listen();
    AskComposited();
    XSync(dpy, False);
    Map();
    return 1;
}

int Ov_Wait(int timeoutMs, const int *fds, int n)
{
    struct pollfd p[9] = { { ConnectionNumber(dpy), POLLIN, 0 } };
    for (int i = 0; i < n; i++) p[i + 1] = (struct pollfd){ fds[i], POLLIN, 0 };
    if (XPending(dpy)) timeoutMs = 0;   // some are waiting already; this sends our requests too
    int r = poll(p, n + 1, timeoutMs), bits = 0;
    while (XPending(dpy)) Event();
    for (int i = 0; r > 0 && i < n; i++) if (p[i + 1].revents) bits |= 1 << i;
    return bits;
}

int Ov_Idle(void)
{
    if (awake && rests && Now() - lastMove > 50) { awake = 0; Listen(); }
    return !awake;
}

double Ov_Scale(const char *output) { (void)output; return 1; }   // X11 has only real pixels

int Ov_Up(void) { return up; }

int Ov_Ready(const char *output)
{
    static int64_t missing;
    static int said;
    (void)output;
    if (!composited)
    {
        Ov_Trim();
        if (!missing) missing = Now();
        if (Now() - missing > 3000 && !said++)   // at log-in it may only be late
            fprintf(stderr, "No blur: it needs a compositor, and none is running. Switch on compositing in your desktop's window settings, or start picom.\n");
        return 0;
    }
    missing = 0;
    if (up) return 1;
    size_t size = (size_t)mon->w * mon->h * 4;
    shm.shmid = shmget(IPC_PRIVATE, size, IPC_CREAT | 0600);
    shm.shmaddr = shm.shmid < 0 ? (char *)-1 : shmat(shm.shmid, NULL, 0);
    if (shm.shmid >= 0) shmctl(shm.shmid, IPC_RMID, NULL);   // goes with the last program using it, however that ends
    shmOk = shm.shmaddr != (char *)-1;
    if (shmOk)
    {
        if (!XShmAttach(dpy, &shm)) shmOk = 0;
        XSync(dpy, False);
        if (!shmOk) shmdt(shm.shmaddr);
    }
    image->data = shmOk ? shm.shmaddr : malloc(size);   // an X server on another computer can't share memory
    if (!image->data) return 0;
    // One row more than the monitor: desktops take a window of just its size for a fullscreen app.
    XMoveResizeWindow(dpy, win, mon->x, mon->y, mon->w, mon->h + 1);
    Map();
    up = 1;
    return 1;
}

void Ov_Trim(void)
{
    if (up)
    {
        XMoveResizeWindow(dpy, win, -10, -10, 1, 1);
        if (shmOk) { XShmDetach(dpy, &shm); shmdt(shm.shmaddr); } else free(image->data);
        image->data = NULL;
        up = settled = shown = 0;
    }
    if (away && mapped) { XUnmapWindow(dpy, win); mapped = 0; }   // not to stand in a game's way
}

static Box Clip(Box b, int w, int h)
{
    int x0 = b.x < 0 ? 0 : b.x, y0 = b.y < 0 ? 0 : b.y, x1 = b.x + b.w > w ? w : b.x + b.w, y1 = b.y + b.h > h ? h : b.y + b.h;
    return (Box){ x0, y0, x1 - x0, y1 - y0 };
}

uint32_t *Ov_Begin(const Box *want, Box *got, int *stride)
{
    if (!up) return NULL;
    next = Clip(*want, mon->w, mon->h);
    if (next.w <= 0 || next.h <= 0) return NULL;
    place = next;
    if (shown)
    {
        int x1 = place.x + place.w, y1 = place.y + place.h, dx = drawn.x + drawn.w, dy = drawn.y + drawn.h;
        if (drawn.x < place.x) place.x = drawn.x;
        if (drawn.y < place.y) place.y = drawn.y;
        place.w = (x1 > dx ? x1 : dx) - place.x;
        place.h = (y1 > dy ? y1 : dy) - place.y;
    }
    // The server has read the last frame out of it by now: Cur_Poll has had an answer since.
    memset(image->data, 0, (size_t)place.w * place.h * 4);
    *got = place;
    *stride = place.w;
    return (uint32_t *)image->data;
}

void Ov_Show(void)
{
    XRaiseWindow(dpy, win);   // a menu may have opened above it; nothing happens if none has
    image->width = place.w; image->height = place.h; image->bytes_per_line = place.w * 4;
    if (shmOk) XShmPutImage(dpy, win, gc, image, 0, 0, place.x, place.y, place.w, place.h, False);
    else XPutImage(dpy, win, gc, image, 0, 0, place.x, place.y, place.w, place.h);
    drawn = next;
    shown = 1;
}

void Ov_Hide(void)
{
    if (shown) XClearArea(dpy, win, drawn.x, drawn.y, drawn.w, drawn.h, False);
    shown = 0;
}

int Ov_FrameDue(void) { return 1; }   // the loop keeps to the screen's refresh
int Ov_Unseen(void) { return 0; }
int Ov_Seen(void) { return shown; }   // asked before the next one is drawn: the server has had that one for a refresh

void Cur_Close(void)
{
    if (pace) xcb_disconnect(pace);
    XCloseDisplay(dpy);
}

// ---- the desktop ----

int Desk_State(int *fullscreen, int *locked)
{
    unsigned long n;
    *fullscreen = *locked = 0;
    Alive(BUSY_MS);
    Window w = 0, *front = Prop(root, aActive, XA_WINDOW, &n);
    if (front) { w = *front; XFree(front); }
    Atom *state = w ? Prop(w, aState, XA_ATOM, &n) : NULL;
    for (unsigned long i = 0; state && i < n; i++) *fullscreen |= state[i] == aFullscreen;
    if (state) XFree(state);

    // Lock screens and old games go round the window manager. They can't be told apart, so both count as fullscreen; with that pause
    // switched off they get a blur, but the cursor stays (covered).
    int x, y, i;
    unsigned u;
    if (XQueryPointer(dpy, root, &w, &w, &x, &y, &i, &i, &u) && w >> 18) *fullscreen |= Covers(w, MonitorAt(x, y));
    under = 0;
    away = cfg.pauseFullscreen && *fullscreen;
    if (away) rests = 1;   // nobody looks at the mouse until this is asked again
    Alive(HANG_MS);
    return 0;
}

int  Desk_TellsLock(void) { return 1; }
void Ov_Forget(void) {}   // the server answers at once whether our window can be seen
