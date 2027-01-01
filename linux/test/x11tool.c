// Helpers for x11.py, on the X server in $DISPLAY. Those that show something stay until they are killed.
//
//   x11tool comp                          a small compositing manager: draws all windows, blended, whenever one changes
//   x11tool win X Y W H RRGGBB [KIND]     a window; it says "click" for each click. KIND: full (fullscreen, in front, without a
//                                         window manager), wmfull (the same, asked of the window manager), dock (a panel), lock (like
//                                         a lock screen: round the window manager)
//   x11tool cursor RRGGBB W H HX HY [A [gone]]   the cursor becomes a block of that colour (A: opacity, 0-255; gone:
//                                         and this program ends); "cursor busy": animated,
//                                         "cursor pattern": 40x30, hotspot 7 5, every pixel another colour and opacity
//   x11tool key [SECONDS [caps|- [CODE]]] presses Ctrl+Alt+B, and holds it; caps: with Caps Lock on; CODE: another key than B
//   x11tool circle CX CY R PX/S SECONDS   moves the pointer in circles, 125 times a second
//   x11tool line X Y X2 Y2 SECONDS        moves it from one place to another in that time, after resting at the first for 0.7 s
//   x11tool hold SECONDS                  has the X server to itself: it answers nobody else
//   x11tool group N                       switches to that keyboard layout (0: the first)
//   x11tool click                         clicks where the pointer is
//   x11tool mode W H                      gives the monitor this size
//   x11tool look                          the blur's window: X Y W H and whether it is mapped
//   x11tool grab                          takes Ctrl+Alt+B for itself
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xcursor/Xcursor.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/Xrender.h>
#include <X11/extensions/shape.h>
#include <X11/keysym.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "x11pattern.h"

static Display *d;
static Window root;
static int Ignore(Display *x, XErrorEvent *e) { (void)x; (void)e; return 0; }
static void Say(const char *s) { XSync(d, False); puts(s); fflush(stdout); }

static void Comp(void)
{
    int damageEv, i, W = DisplayWidth(d, 0), H = DisplayHeight(d, 0);
    XDamageQueryExtension(d, &damageEv, &i);
    XSetErrorHandler(Ignore);
    XSetSelectionOwner(d, XInternAtom(d, "_NET_WM_CM_S0", False), XCreateSimpleWindow(d, root, -5, -5, 1, 1, 0, 0, 0), CurrentTime);
    XCompositeRedirectSubwindows(d, root, CompositeRedirectManual);
    Window over = XCompositeGetOverlayWindow(d, root);
    XserverRegion none = XFixesCreateRegion(d, NULL, 0);
    XFixesSetWindowShapeRegion(d, over, ShapeInput, 0, 0, none);
    XSelectInput(d, root, SubstructureNotifyMask);
    XRenderPictureAttributes inf = { .subwindow_mode = IncludeInferiors };
    XRenderPictFormat *rf = XRenderFindVisualFormat(d, DefaultVisual(d, 0));
    Pixmap back = XCreatePixmap(d, root, W, H, DefaultDepth(d, 0));
    Picture out = XRenderCreatePicture(d, over, rf, CPSubwindowMode, &inf), buf = XRenderCreatePicture(d, back, rf, 0, NULL);
    static Window seen[4096];
    static Damage damage[4096];
    Say("ready");
    for (int first = 1; ; first = 0)
    {
        XEvent e;
        if (!first) XNextEvent(d, &e);
        while (XPending(d)) XNextEvent(d, &e);
        XRenderColor grey = { 0x8080, 0x8080, 0x8080, 0xFFFF };
        XRenderFillRectangle(d, PictOpSrc, buf, &grey, 0, 0, W, H);
        Window r, p, *kids = NULL;
        unsigned n = 0;
        XQueryTree(d, root, &r, &p, &kids, &n);
        for (unsigned k = 0; k < n; k++)
        {
            XWindowAttributes a;
            if (kids[k] == over || !XGetWindowAttributes(d, kids[k], &a) || a.class != InputOutput) continue;
            unsigned h = kids[k] % 4096;
            if (seen[h] != kids[k]) { seen[h] = kids[k]; damage[h] = XDamageCreate(d, kids[k], XDamageReportNonEmpty); }
            XDamageSubtract(d, damage[h], None, None);
            if (a.map_state != IsViewable) continue;
            Pixmap pix = XCompositeNameWindowPixmap(d, kids[k]);
            XRenderPictFormat *f = XRenderFindVisualFormat(d, a.visual);
            Picture pic = XRenderCreatePicture(d, pix, f, 0, NULL);
            XRenderComposite(d, f->direct.alphaMask ? PictOpOver : PictOpSrc, pic, None, buf, 0, 0, 0, 0, a.x, a.y, a.width, a.height);
            XRenderFreePicture(d, pic);
            XFreePixmap(d, pix);
        }
        if (kids) XFree(kids);
        XRenderComposite(d, PictOpSrc, buf, None, out, 0, 0, 0, 0, 0, 0, W, H);
        XSync(d, False);
        usleep(8000);
    }
}

static void Win(char **v, int n)
{
    const char *kind = n > 5 ? v[5] : "";
    XSetWindowAttributes a = { .background_pixel = strtoul(v[4], NULL, 16), .override_redirect = !strcmp(kind, "lock"), .event_mask = ButtonPressMask };
    Window w = XCreateWindow(d, root, atoi(v[0]), atoi(v[1]), atoi(v[2]), atoi(v[3]), 0, CopyFromParent, InputOutput, CopyFromParent,
                             CWBackPixel | CWOverrideRedirect | CWEventMask, &a);
    if (!strcmp(kind, "dock"))
    {
        Atom dock = XInternAtom(d, "_NET_WM_WINDOW_TYPE_DOCK", False);
        XChangeProperty(d, w, XInternAtom(d, "_NET_WM_WINDOW_TYPE", False), XA_ATOM, 32, PropModeReplace, (unsigned char *)&dock, 1);
    }
    XSizeHints at = { .flags = USPosition | USSize, .x = atoi(v[0]), .y = atoi(v[1]), .width = atoi(v[2]), .height = atoi(v[3]) };
    XSetWMNormalHints(d, w, &at);
    if (strstr(kind, "full"))
    {
        Atom full = XInternAtom(d, "_NET_WM_STATE_FULLSCREEN", False);
        XChangeProperty(d, w, XInternAtom(d, "_NET_WM_STATE", False), XA_ATOM, 32, PropModeReplace, (unsigned char *)&full, 1);
        if (!strcmp(kind, "full")) XChangeProperty(d, root, XInternAtom(d, "_NET_ACTIVE_WINDOW", False), XA_WINDOW, 32, PropModeReplace, (unsigned char *)&w, 1);
    }
    XMapWindow(d, w);
    Say("ready");
    for (XEvent e; ; ) { XNextEvent(d, &e); if (e.type == ButtonPress) Say("click"); }
}

static void Everywhere(Window w, Cursor c)   // window managers give their frames cursors of their own
{
    Window r, p, *kids = NULL;
    unsigned n = 0;
    XDefineCursor(d, w, c);
    XQueryTree(d, w, &r, &p, &kids, &n);
    for (unsigned k = 0; k < n; k++) Everywhere(kids[k], c);
    if (kids) XFree(kids);
}

static void SetCursor(char **v, int n)
{
    XSetErrorHandler(Ignore);
    XcursorImages *all = XcursorImagesCreate(2);
    if (!strcmp(v[0], "pattern"))
    {
        XcursorImage *m = all->images[all->nimage++] = XcursorImageCreate(40, 30);
        m->xhot = 7; m->yhot = 5;
        for (int i = 0; i < 1200; i++) m->pixels[i] = PATTERN(i % 40, i / 40);
        Everywhere(root, XcursorImagesLoadCursor(d, all));
        Say("ready");
        pause();
    }
    int busy = !strcmp(v[0], "busy"), w = busy ? 24 : atoi(v[1]), h = busy ? 24 : atoi(v[2]), a = n > 5 ? atoi(v[5]) : 255;
    unsigned c = busy ? 0xFF00FF : strtoul(v[0], NULL, 16);
    c = (unsigned)a << 24 | (c >> 16 & 255) * a / 255 << 16 | (c >> 8 & 255) * a / 255 << 8 | (c & 255) * a / 255;
    for (int k = 0; k <= busy; k++)
    {
        XcursorImage *m = all->images[all->nimage++] = XcursorImageCreate(w, h);
        m->xhot = busy ? 0 : atoi(v[3]); m->yhot = busy ? 0 : atoi(v[4]); m->delay = 100;
        for (int i = 0; i < w * h; i++) m->pixels[i] = c;
    }
    Everywhere(root, XcursorImagesLoadCursor(d, all));
    Say("ready");
    if (n < 7) pause();   // "gone": its program ends, like xsetroot
}

static int Key(double secs, int caps, int b)
{
    int i;
    if (!b) b = XKeysymToKeycode(d, XK_b);
    unsigned state = 0;
    Window w;
    XTestFakeKeyEvent(d, XKeysymToKeycode(d, XK_Control_L), True, 0);
    XTestFakeKeyEvent(d, XKeysymToKeycode(d, XK_Alt_L), True, 0);
    XSync(d, False);
    XQueryPointer(d, root, &w, &w, &i, &i, &i, &i, &state);
    int real = (state & ControlMask) && (state & Mod1Mask);   // Xwayland doesn't count modifiers pressed this way: lock them there
    XkbLockModifiers(d, XkbUseCoreKbd, ControlMask | Mod1Mask | LockMask, (real ? 0 : ControlMask | Mod1Mask) | (caps ? LockMask : 0));
    XTestFakeKeyEvent(d, b, True, 0);
    XSync(d, False);
    usleep((useconds_t)(secs * 1e6));
    XTestFakeKeyEvent(d, b, False, 0);
    XTestFakeKeyEvent(d, XKeysymToKeycode(d, XK_Alt_L), False, 0);
    XTestFakeKeyEvent(d, XKeysymToKeycode(d, XK_Control_L), False, 0);
    XkbLockModifiers(d, XkbUseCoreKbd, ControlMask | Mod1Mask | LockMask, 0);
    return 0;
}

static int Circle(char **v)
{
    double cx = atof(v[0]), cy = atof(v[1]), r = atof(v[2]), speed = atof(v[3]), secs = atof(v[4]);
    struct timespec t0, t;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;)
    {
        clock_gettime(CLOCK_MONOTONIC, &t);
        double at = t.tv_sec - t0.tv_sec + (t.tv_nsec - t0.tv_nsec) / 1e9;
        if (at >= secs) return 0;
        XTestFakeMotionEvent(d, 0, (int)lround(cx + r * cos(speed / r * at)), (int)lround(cy + r * sin(speed / r * at)), 0);
        XFlush(d);
        usleep(8000);
    }
}

static int Line(char **v)
{
    double x = atof(v[0]), y = atof(v[1]), secs = atof(v[4]);
    int steps = (int)(secs * 125);
    for (int i = 0; i <= steps; i++)
    {
        XTestFakeMotionEvent(d, 0, (int)(x + (atof(v[2]) - x) * i / steps), (int)(y + (atof(v[3]) - y) * i / steps), 0);
        XSync(d, False);
        if (!i) { usleep(700000); Say("ready"); }
        usleep(8000);
    }
    return 0;
}

static int Mode(int w, int h)   // Xvfb says its monitor is 1280x1024, whatever its screen is
{
    XRRScreenResources *r = XRRGetScreenResources(d, root);
    char name[32];
    snprintf(name, sizeof name, "%dx%d", w, h);
    XRRModeInfo m = { .width = w, .height = h, .hTotal = w + 100, .vTotal = h + 50, .hSyncStart = w + 10, .hSyncEnd = w + 20, .vSyncStart = h + 10,
                      .vSyncEnd = h + 20, .dotClock = (w + 100ul) * (h + 50) * 60, .name = name, .nameLength = strlen(name) };
    RRMode id = XRRCreateMode(d, root, &m);
    XRRAddOutputMode(d, r->outputs[0], id);
    return XRRSetCrtcConfig(d, r, r->crtcs[0], CurrentTime, 0, 0, id, RR_Rotate_0, r->outputs, 1);
}

static int Look(void)
{
    Window r, p, *kids;
    unsigned n = 0, found = 0;
    XQueryTree(d, root, &r, &p, &kids, &n);
    for (unsigned k = 0; k < n; k++)
    {
        XClassHint c = { 0 };
        XWindowAttributes a;
        if (!XGetClassHint(d, kids[k], &c) || !c.res_name || strcmp(c.res_name, "cursormotionblur") || !XGetWindowAttributes(d, kids[k], &a)) continue;
        printf("%d %d %d %d %s\n", a.x, a.y, a.width, a.height, a.map_state == IsViewable ? "mapped" : "unmapped");
        found++;
    }
    return !found;
}

int main(int argc, char **argv)
{
    const char *what = argc > 1 ? argv[1] : "";
    int n = argc - 2, r = 2;
    if (!(d = XOpenDisplay(NULL))) { fprintf(stderr, "no X server\n"); return 1; }
    root = DefaultRootWindow(d);
    if (!strcmp(what, "comp")) Comp();
    else if (!strcmp(what, "win") && n >= 5) Win(argv + 2, n);
    else if (!strcmp(what, "cursor") && n >= 1) SetCursor(argv + 2, n);
    else if (!strcmp(what, "key")) r = Key(n > 0 ? atof(argv[2]) : 0.05, n > 1 && !strcmp(argv[3], "caps"), n > 2 ? atoi(argv[4]) : 0);
    else if (!strcmp(what, "circle") && n >= 5) r = Circle(argv + 2);
    else if (!strcmp(what, "line") && n >= 5) r = Line(argv + 2);
    else if (!strcmp(what, "hold")) { XGrabServer(d); Say("ready"); usleep((useconds_t)(atof(argv[2]) * 1e6)); r = 0; }
    else if (!strcmp(what, "dpi") && n >= 1)
    {
        char s[40];
        XChangeProperty(d, root, XA_RESOURCE_MANAGER, XA_STRING, 8, PropModeReplace, (unsigned char *)s, snprintf(s, sizeof s, "Xft.dpi:\t%s\n", argv[2]));
        r = 0;
    }
    else if (!strcmp(what, "group")) { XkbLockGroup(d, XkbUseCoreKbd, atoi(argv[2])); r = 0; }
    else if (!strcmp(what, "click")) { XTestFakeButtonEvent(d, 1, True, 0); XTestFakeButtonEvent(d, 1, False, 0); r = 0; }
    else if (!strcmp(what, "mode") && n >= 2) r = Mode(atoi(argv[2]), atoi(argv[3]));
    else if (!strcmp(what, "look")) { XSetErrorHandler(Ignore); r = Look(); }
    else if (!strcmp(what, "grab")) { XGrabKey(d, XKeysymToKeycode(d, XK_b), ControlMask | Mod1Mask, root, False, GrabModeAsync, GrabModeAsync); Say("ready"); pause(); }
    XCloseDisplay(d);
    return r;
}
