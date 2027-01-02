// cursormotionblur-engine: the process that draws. Once per screen refresh while the mouse moves it looks where the cursor is, runs
// the engine's rules and shows the frame; at rest it sleeps until the desktop reports input.
//
// It may crash or hang without harm: the desktop removes its surface, the helper brings the cursor back, and the kernel kills it if
// its loop stands still for half a second. The tray starts it again.
#include "app.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>

#define EXIT_LOST  75       // the desktop is gone: start again once it is back
#define EXIT_CANT  78       // this machine or desktop can't do it: don't start again
#define TRIM_MS    2000     // the surface goes this long after the last movement

static volatile sig_atomic_t quit;
static void OnQuit(int s) { (void)s; quit = 1; }

static int64_t NowMs(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }

static timer_t hang;
void Alive(int ms)
{
    struct itimerspec t = { .it_value = { ms / 1000, ms % 1000 * 1000000L } };
    timer_settime(hang, 0, &t, NULL);
}

static CmbSettings set;
static int watch = -1;
static void LoadSettings(void)
{
    char buf[4096];
    while (read(watch, buf, sizeof buf) > 0) ;
    cmb_settings_load(&set);
    Desk_Settings(&set);
}

static Engine e;
static int shown;
static int64_t usedLast;

static void Stop(void)   // no blur and the real cursor back
{
    Cur_Hide(0);
    Engine_Reset(&e);
    if (shown) { Ov_Hide(); shown = 0; }
}

// Waits for the next screen refresh, and then for most of the time to the one after it: the later the cursor is looked at, the less
// the blur is behind it, and the desktop needs only the rest to show it with that one. 0: the desktop is gone.
static int NextFrame(int hz)
{
    int fds[2] = { watch, Cur_NextFrame() };
    int64_t until = NowMs() + (fds[1] >= 0 ? 1000 / hz + 20 : 1000 / hz);
    while (!quit)
    {
        int64_t left = until - NowMs();
        if (left <= 0) return 1;
        int r = Ov_Wait((int)left, fds, fds[1] >= 0 ? 2 : 1);
        if (r < 0) return 0;
        if (r & 1) LoadSettings();
        if (r & 2) { Cur_FrameTaken(); fds[1] = -1; until = NowMs() + 600 / hz; }
    }
    return 1;
}

static int Run(void)
{
    CurState s = { 0 }, was = { 0 };
    int paused = 0, resting = 1, picture = 0, later = 0, dozing = 0;
    int faint = 0;   // the blur became too faint to draw in this fast movement: the cursor stays until it ends, or it would blink
    int64_t looked = 0;
    while (!quit)
    {
        Alive(HANG_MS);
        int64_t now = NowMs();
        int busy = shown || e.hideWanted || Engine_Awake(&e, &set, now) || later;

        if (!set.enabled || (Ov_Idle() == 1 && !busy))
        {
            Stop();
            if (!resting) { Alive(10000); Cur_Idle(); resting = 1; }   // a card may be slow to open
            int left = -1;
            if (Ov_Up())
            {
                left = set.enabled ? (int)(usedLast + TRIM_MS - now) : 0;
                if (left <= 0) { Ov_Trim(); left = -1; }
            }
            Alive(0);
            int r = Ov_Wait(left, &watch, 1);
            if (r < 0) return EXIT_LOST;
            if (r & 1) LoadSettings();
            continue;
        }

        // A fullscreen app: looked for when the mouse starts moving and every half second while it does, as on Windows.
        if (resting || later || (now - looked >= 500 && !dozing))
        {
            looked = now;
            int full, locked;
            later = Desk_State(&full, &locked);
            paused = locked || (set.pauseFullscreen && full);
            if (paused) { Stop(); Ov_Trim(); }
        }
        resting = 0;
        if (paused)
        {
            Alive(0);
            int r = Ov_Wait(later ? 20 : (int)(looked + 500 - now), &watch, 1);
            if (r < 0) return EXIT_LOST;
            if (r & 1) { LoadSettings(); looked = 0; }
            continue;
        }

        if (!Cur_Poll(&s)) return EXIT_LOST;
        if (s.visible && strcmp(s.output, was.output)) { Stop(); Ov_Trim(); }
        const Sprite *sp = NULL;
        if (s.visible)
        {
            double pxPerCm = s.pxPerCm > 0 ? s.pxPerCm : s.mmW > 0 ? s.modeW * 10.0 / s.mmW : 0;
            if (pxPerCm <= 0) pxPerCm = 96 / 2.54;
            e.pxPerCm = pxPerCm;
            e.w = s.modeW; e.h = s.modeH;
            sp = Cur_Picture(&s, Ov_Scale(s.output));
            if (!sp && Cur_Error() == EPERM) { fprintf(stderr, "The cursor helper lacks its right, so there is no blur. Install CursorMotionBlur again.\n"); return EXIT_CANT; }
            static int said;
            if (!sp && Cur_Error() && !said++) fprintf(stderr, "No blur: the cursor's picture can't be read (%s).\n", Cur_Error() == EPIPE ? "the helper doesn't start" : strerror(Cur_Error()));
        }
        if (!sp) { Stop(); was = s; }   // no cursor, or one its app made invisible
        else
        {
            if (was.visible && was.fb != s.fb && picture != sp->id) Engine_Shift(&e, s.x, s.y);
            picture = sp->id;
            int moved = was.visible && (was.x != s.x || was.y != s.y);
            was = s;
            now = NowMs();
            Engine_Sample(&e, &set, s.x, s.y, now);
            if (e.moves == 1 && moved && !e.hideWanted) Ov_Forget();   // the screen may have been locked since the last movement
            // Made on the first movement, to be there for a short flick; a step sooner where it has to be seen before the cursor may go.
            int ready = e.moves > 1 || e.drawing || (moved && !Desk_TellsLock()) ? Ov_Ready(s.output) : 0;
            if (e.moves > 1) usedLast = now;
            e.drawFailed = e.drawing && (!ready || Ov_Unseen());
            if (e.drawFailed) e.hideWanted = 0;   // never hide the cursor without its blur
            if (!e.hideWanted) faint = 0;
            // Only once the desktop has taken a frame of the blur, or there would be a moment with neither. Asked again at every look.
            Cur_Hide(e.hideWanted && !faint && Ov_Seen());
            Cur_Tick();
            if (Ov_FrameDue())
            {
                static Copy copies[COPY_BUF];
                Box box, got;
                int stride, n = ready ? Engine_Render(&e, &set, sp, now, copies, &box) : 0;
                uint32_t *bits = n ? Ov_Begin(&box, &got, &stride) : NULL;
                if (bits)
                {
                    for (int i = 0; i < n; i++) { copies[i].x += box.x - got.x; copies[i].y += box.y - got.y; }
                    R_Draw(bits, stride, got.w, got.h, sp, copies, n);
                    Ov_Show();
                    shown = 1;
                }
                else if (!n && shown)
                {
                    faint = e.hideWanted && e.histN > 1 && e.lastMove == now;   // not for want of a path, as after a hiccup
                    Cur_Hide(0); Ov_Hide(); shown = 0;
                }
            }
        }
        // At rest as far as we can see, but the desktop can't tell: a look every 50 ms has to do.
        if (Ov_Idle() < 0 && !busy && now - e.lastMove > 1000)
        {
            if (!dozing) { Alive(10000); Cur_Idle(); e.moves = 0; dozing = 1; }
            if (now - usedLast > TRIM_MS) Ov_Trim();
            int r = Ov_Wait(50, &watch, 1);
            if (r < 0) return EXIT_LOST;
            if (r & 1) LoadSettings();
            continue;
        }
        dozing = 0;
        if (!NextFrame(s.hz > 0 ? s.hz : 60)) return EXIT_LOST;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1) { printf("cursormotionblur-engine %s, started by cursormotionblur\n", CMB_VERSION); return strcmp(argv[1], "--version") != 0; }
    struct sigaction sa = { .sa_handler = OnQuit };
    sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL); sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    if (getenv("CMB_TRAY")) { prctl(PR_SET_PDEATHSIG, SIGTERM); if (getppid() == 1) return 0; }

    struct sigevent ev = { .sigev_notify = SIGEV_SIGNAL, .sigev_signo = SIGKILL };
    if (timer_create(CLOCK_MONOTONIC, &ev, &hang)) { perror("timer"); return 1; }

    char dir[4200], err[200] = "";
    watch = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (cmb_settings_path(dir, sizeof dir, 0)) inotify_add_watch(watch, dir, IN_CLOSE_WRITE | IN_MOVED_TO);
    LoadSettings();
    e.fixes = 1;
    e.lastDrawn = e.lastMove = -100000;
    e.pxPerCm = 38;
    int up = Ov_Open(err, sizeof err);
    if (up <= 0 || !Cur_Open(err, sizeof err)) { if (up >= 0) fprintf(stderr, "%s\n", err); return up < 0 ? EXIT_LOST : EXIT_CANT; }
    int code = Run();
    Alive(HANG_MS);
    if (code != EXIT_LOST) { Stop(); Ov_Trim(); int none; Ov_Wait(0, &none, 0); }
    Cur_Close();
    return code;
}
