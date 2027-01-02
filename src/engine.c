// The engine: three threads.
//   sampler  reads the cursor position on every raw mouse report and decides when the blur is drawn and when the real
//            cursor should be hidden
//   render   works out the fading copies along the recent path and hands them to the renderer; it owns the overlay window
//   hider    swaps the system cursors for an invisible one and back, on its own as that can take some ms
#include "app.h"
#include <shellapi.h>
#include <shellscalingapi.h>
#include <mmsystem.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define HOLD_MS        10      // how long after the last fast moment the cursor may come back
#define SHOW_WINDOW_MS 12      // the speed that brings the cursor back is measured over just this many ms
#define COVER_PX       10.0    // ~how many px of travel one copy covers at cursor size 32 (keeps the opacity independent of copy density)
#define MAX_SAMPLES    512
#define MAX_SPRITES    16      // cursor pictures kept before the cache is emptied

typedef struct { int x, y; LONGLONG t; } Sample;

// shared between the threads (guarded by gate)
static CRITICAL_SECTION gate;
static Sample hist[MAX_SAMPLES];
static int histN;
static HCURSOR curHandle;
static BOOL curVisible;
static int baseSize = 32;            // the pointer size set in Windows, at 100% scaling
static int monCursor = 32;           // a standard cursor's width on the monitor the cursor is on
static int monPicture = 32;          // the size its picture is taken at: the same, or size 1 for a smaller pointer
static volatile int monGap = 7;      // ms between frames: half a refresh of the monitor the cursor is on
static volatile LONG hideWanted;     // the real cursor should be hidden (written by the sampler)
static volatile LONG blankActive;    // the system cursors are currently swapped for an invisible one
static HCURSOR volatile pictureOf;   // the cursor whose blur is on screen: hiding waits until it is the current one
static volatile LONG drawFailed;     // the renderer could not draw: then never hide the real cursor
static volatile LONG monStale, spritesStale;   // display or cursor settings changed: measure the monitor / take the pictures again
static volatile LONG recheck;        // settings or the active window changed: look at the window in front now
static volatile LONG drawing;        // the blur is drawn: above the minimum blur speed, or while the cursor is hidden
static volatile LONG stopping;
static volatile LONG ended;          // exit, a crash or the end of the session: never hide the real cursor again

static HANDLE moved, mouseWake, hideChanged;   // auto-reset events
static HANDLE swapLock;              // mutex: held while the system cursors are swapped or put back
static HANDLE threads[3];
static LARGE_INTEGER freq, start;
static int ownIntegrity;

static LONGLONG Now(void)   // ms since start
{
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    return (t.QuadPart - start.QuadPart) * 1000 / freq.QuadPart;
}

void Engine_Wake(void) { if (mouseWake) SetEvent(mouseWake); }
void Engine_Recheck(void) { recheck = 1; Engine_Wake(); }
void Engine_DisplayChanged(void) { monStale = spritesStale = 1; }

static double Dist(Sample a, Sample b) { double dx = b.x - a.x, dy = b.y - a.y; return sqrt(dx * dx + dy * dy); }
static int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// A monitor's refresh rate.
static int RefreshRate(HMONITOR mon)
{
    MONITORINFOEXW mi; mi.cbSize = sizeof mi;
    DEVMODEW dm = { .dmSize = sizeof dm };
    if (GetMonitorInfoW(mon, (MONITORINFO *)&mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
        return dm.dmDisplayFrequency;
    return 60;
}

// A monitor's physical pixel density, from the size Windows reports for it (its DPI setting if that looks wrong).
static double PixelsPerCm(HMONITOR mon, UINT dpi)
{
    double fallback = dpi / 2.54 < 20 ? 20 : dpi / 2.54;
    MONITORINFOEXW mi; mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(mon, (MONITORINFO *)&mi)) return fallback;
    HDC dc = CreateDCW(L"DISPLAY", mi.szDevice, NULL, NULL);
    if (!dc) return fallback;
    int mm = GetDeviceCaps(dc, HORZSIZE), px = GetDeviceCaps(dc, HORZRES);
    DeleteDC(dc);
    return mm >= 150 && mm <= 2500 && px >= 320 ? px / (mm / 10.0) : fallback;
}

static BOOL FullscreenAppRunning(void)
{
    QUERY_USER_NOTIFICATION_STATE s;
    return SHQueryUserNotificationState(&s) == S_OK && (s == QUNS_BUSY || s == QUNS_RUNNING_D3D_FULL_SCREEN || s == QUNS_PRESENTATION_MODE);
}

// The pointer size from Settings > Accessibility > Mouse pointer and touch, at 100% scaling: 32 px at size 1 and 16 px more
// per step. It can be set smaller than 32 in the registry, and Windows draws the pointer smaller then. (The cursor pictures
// Windows hands out can stay at size 1 whatever this is.)
static int PointerSize(void)
{
    DWORD size = 0, len = sizeof size;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", L"CursorBaseSize", RRF_RT_REG_DWORD, NULL, &size, &len) == ERROR_SUCCESS &&
        size >= 1 && size <= 256)
        return (int)size;
    return 32;
}

// A process's integrity level (medium for normal apps, high for administrator ones), or -1 if its token can't be read.
static int Integrity(HANDLE process)
{
    int level = -1;
    HANDLE token;
    if (OpenProcessToken(process, TOKEN_QUERY, &token))
    {
        union { TOKEN_MANDATORY_LABEL label; BYTE bytes[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_MANDATORY_LABEL)]; } buf;
        DWORD len;
        if (GetTokenInformation(token, TokenIntegrityLevel, &buf, sizeof buf, &len))
        {
            PSID sid = buf.label.Label.Sid;
            level = (int)*GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
        }
        CloseHandle(token);
    }
    return level;
}

// Whether a window belongs to a process with a higher integrity level than this one (an administrator app such as Task
// Manager or an admin terminal): Windows sends this process no raw mouse input meanwhile.
static BOOL HigherRights(HWND w)
{
    DWORD pid = 0;
    if (!w || !GetWindowThreadProcessId(w, &pid)) return FALSE;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return TRUE;
    int level = Integrity(p);
    CloseHandle(p);
    return level < 0 || level > ownIntegrity;
}

// ---- sampler ----

static DWORD WINAPI SampleLoop(void *unused)
{
    (void)unused;
    RECT monRect = { 0 };       // the monitor the cursor is on
    HWND lastFront = NULL;
    int pointerSize = 0;        // the pointer size set in Windows, at 100% scaling (0: not read yet)
    POINT lastPt = { LONG_MIN, LONG_MIN };   // where the cursor was at the last look
    UINT mainDpi = 96;
    double mainPxPerCm = 0;     // pixel density of the main monitor (0: not measured yet)
    double hidePxPerCm = 38;    // turns the hide speed (cm/s on the main monitor) into px/s on the monitor in use
    LONGLONG lastMove = 0, lastFast = 0, lastDrawn = 0, lastLook = -1000, crossedAt = 0;
    BOOL paused = FALSE, timerHigh = FALSE, adminFront = FALSE;
    BOOL fastEnough = FALSE;    // above the minimum blur speed (switched only after 16 ms past the line)
    while (!stopping)
    {
        // The window in front: whenever another window is activated (the shell hook says so, administrator windows included),
        // and every half second while the mouse moves, as an app can also go fullscreen in place.
        BOOL forced = InterlockedExchange(&recheck, 0) != 0;
        LONGLONG t = Now();
        if (forced || t - lastLook >= 500)
        {
            lastLook = t;
            HWND front = GetForegroundWindow();
            BOOL frontChanged = front != lastFront;
            if (frontChanged)
            {
                lastFront = front;
                adminFront = HigherRights(front);
            }
            // A fullscreen app: looked for when the front window changes, and while the mouse moves or the app is paused.
            if (forced || frontChanged || paused || t - lastMove < 1000)
            {
                BOOL was = paused;
                paused = g_set.pauseFullscreen && FullscreenAppRunning();
                if (paused != was) PostMessageW(g_main, WM_APP_PAUSED, paused, 0);   // stop listening to the mouse during the game
            }
        }
        if (paused || !g_set.enabled)
        {
            EnterCriticalSection(&gate);
            curVisible = FALSE; histN = 0;
            if (InterlockedExchange(&hideWanted, FALSE)) SetEvent(hideChanged);
            LeaveCriticalSection(&gate);
            fastEnough = FALSE; drawing = 0; crossedAt = 0;
            if (timerHigh) { timeEndPeriod(1); timerHigh = FALSE; }
            // nothing to do: look for the fullscreen app leaving twice a second, or sleep until switched back on
            WaitForSingleObject(mouseWake, g_set.enabled ? 500 : INFINITE);
            continue;
        }

        CURSORINFO ci; ci.cbSize = sizeof ci;
        BOOL showing = GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING);
        // Crossing to another monitor (or display or cursor settings changed): measure it here, outside the lock, as some of
        // these calls are slow.
        BOOL stale = showing && InterlockedExchange(&monStale, 0);
        // Windows tells no one when the pointer size changes, or when a tool replaces the system cursors (their handles stay the
        // same): look at both again when the mouse moves after a pause.
        BOOL resized = FALSE;
        if (showing && (ci.ptScreenPos.x != lastPt.x || ci.ptScreenPos.y != lastPt.y))
        {
            if (pointerSize && Now() - lastMove >= 1000)
            {
                int size = PointerSize();
                resized = size != pointerSize;
                spritesStale = 1;
                pointerSize = size;
            }
            lastPt = ci.ptScreenPos;
        }
        BOOL newMon = showing && (stale || resized || !PtInRect(&monRect, ci.ptScreenPos));
        int newCursor = 32, newPicture = 32;
        if (newMon)
        {
            HMONITOR mon = MonitorFromPoint(ci.ptScreenPos, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi; mi.cbSize = sizeof mi;
            if (GetMonitorInfoW(mon, &mi)) monRect = mi.rcMonitor;
            UINT dpi = 96, dy;
            GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dy);
            if (stale || !pointerSize) pointerSize = PointerSize();
            // Windows scales the pointer in steps, not with the monitor's scaling: x1 up to 125%, x1.5 up to 175%... (SM_CXCURSOR
            // is 32 px at size 1, rounded down to 16 px steps).
            int normal = GetSystemMetricsForDpi(SM_CXCURSOR, dpi);
            newCursor = MulDiv(pointerSize, normal, 32);
            // A pointer smaller than size 1 is the size-1 picture shrunk, by Windows too: loading a cursor at a small size gives
            // another size than asked, a hotspot that is off, or (below 8 px) a picture of 1024 px or more.
            newPicture = newCursor > normal ? newCursor : normal;
            int hz = RefreshRate(mon);
            // The hide speed is set in cm/s as measured on the main monitor. Windows moves the pointer further on a monitor with
            // more scaling (twice the pixels at 200%), so scale it by the DPI to hide at the same hand speed on every monitor.
            if (stale || !mainPxPerCm)
            {
                HMONITOR mainMon = MonitorFromPoint((POINT){ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
                GetDpiForMonitor(mainMon, MDT_EFFECTIVE_DPI, &mainDpi, &dy);
                mainPxPerCm = PixelsPerCm(mainMon, mainDpi);
            }
            hidePxPerCm = mainPxPerCm * dpi / mainDpi;
            // Half a refresh: frames are not timed to the screen's refreshes, so a whole one would leave the blur fresh on some
            // refreshes and almost a refresh old on others, and it would jitter against the pointer.
            monGap = 500 / hz > 3 ? 500 / hz : 3;
        }

        EnterCriticalSection(&gate);
        if (!showing)
        {
            curVisible = FALSE; histN = 0;
            if (InterlockedExchange(&hideWanted, FALSE)) SetEvent(hideChanged);
        }
        else
        {
            curVisible = TRUE;
            if (!blankActive) curHandle = ci.hCursor;   // keep the real cursor while it is hidden
            BOOL changed = histN == 0 || hist[histN - 1].x != ci.ptScreenPos.x || hist[histN - 1].y != ci.ptScreenPos.y;

            // The pointer jumped across a large part of the desktop in one step: not a hand movement (PowerToys Cursor Wrap sends it
            // from one edge to the other, an app can call SetCursorPos). No hand covers 40% of the desktop between two mouse reports.
            BOOL jumped = FALSE;
            if (changed && histN)
            {
                int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
                int dx = abs(ci.ptScreenPos.x - hist[histN - 1].x), dy = abs(ci.ptScreenPos.y - hist[histN - 1].y);
                jumped = dx * 5 > vw * 2 || dy * 5 > vh * 2;
            }

            if (newMon)   // drop the trail so it doesn't smear across the gap between monitors
            {
                histN = 0;
                baseSize = pointerSize;
                monCursor = newCursor;
                monPicture = newPicture;
            }
            else if (jumped) histN = 0;   // likewise across a jump

            LONGLONG now = Now();
            if (changed && histN && hist[histN - 1].t == now)   // several reports within a ms (fast mice): keep the newest
            {
                hist[histN - 1].x = ci.ptScreenPos.x; hist[histN - 1].y = ci.ptScreenPos.y;
            }
            else if (changed || histN == 0 || now - hist[histN - 1].t >= 4)
            {
                if (histN == MAX_SAMPLES) { memmove(hist, hist + 1, (MAX_SAMPLES - 1) * sizeof *hist); histN--; }
                hist[histN++] = (Sample){ ci.ptScreenPos.x, ci.ptScreenPos.y, now };
            }
            if (changed)
            {
                if (now - lastMove >= 1000) lastLook = -1000;   // moving again: first see what is in front
                lastMove = now;
            }
            int drop = 0;
            while (histN - drop > 1 && now - hist[drop].t > g_set.trailMs) drop++;
            if (drop) { memmove(hist, hist + drop, (histN - drop) * sizeof *hist); histN -= drop; }

            // Speed over the trail window: the blur is drawn above the draw speed and stops below half of it, each only once the
            // speed has stayed past that line for 16 ms (mouse reports arrive unevenly, so a single reading can be a third off).
            // The real cursor is hidden when very fast; bringing it back looks at only the last few ms (from sample j on), so it
            // returns as soon as the mouse stops or slows.
            LONGLONG dt = hist[histN - 1].t - hist[0].t;
            int j = histN - 1;
            while (j > 0 && now - hist[j - 1].t <= SHOW_WINDOW_MS) j--;
            double path = 0, recentPath = 0;
            for (int i = 1; i < histN; i++)
            {
                double d = Dist(hist[i - 1], hist[i]);
                path += d;
                if (i > j) recentPath += d;
            }
            double speed = dt >= 4 ? path * 1000.0 / dt : 0;
            double drawAt = g_set.drawSpeedCm * hidePxPerCm * (fastEnough ? 0.5 : 1);
            BOOL want = histN > 1 && (g_set.drawSpeedCm == 0 || (dt >= 4 && speed >= drawAt));
            if (want == fastEnough || histN < 2 || g_set.drawSpeedCm == 0) { crossedAt = 0; fastEnough = want; }
            else if (!crossedAt) crossedAt = now;
            else if (now - crossedAt >= 16) { crossedAt = 0; fastEnough = want; }
            BOOL wasHidden = hideWanted != 0, hideIt = wasHidden;   // stored once below: the hider acts on it at any time
            if (!g_set.hideWhenFast || drawFailed) hideIt = FALSE;
            else if (dt >= 8)
            {
                double hide = g_set.hideSpeedCm * hidePxPerCm;   // px/s on this monitor, the same hand speed everywhere
                LONGLONG recentDt = now - hist[j].t;
                double recent = recentDt >= 4 ? recentPath * 1000.0 / recentDt : speed;
                if (speed > hide) { hideIt = TRUE; lastFast = now; }
                else if (hideIt && recent < hide * 0.5 && now - lastFast > HOLD_MS) hideIt = FALSE;
            }
            if (now - lastMove > HOLD_MS + SHOW_WINDOW_MS) hideIt = FALSE;   // stopped
            hideWanted = hideIt;
            if (hideIt != wasHidden) SetEvent(hideChanged);
            // The minimum blur speed only decides drawing; hiding goes by its own speed. A hidden cursor always gets its blur, so
            // the pointer never disappears.
            drawing = fastEnough || hideIt;
            if ((changed || hideIt != wasHidden) && drawing) { lastDrawn = now; SetEvent(moved); }   // draw now
        }
        BOOL hidden = hideWanted != 0;
        LeaveCriticalSection(&gate);

        // drawing (or the trail still fading), or the real cursor hidden: look often; below the draw speed, only on reports
        if (Now() - lastDrawn < g_set.trailMs + 40 || hidden)
        {
            if (!timerHigh) { timeBeginPeriod(1); timerHigh = TRUE; }
            // look again on every mouse report; the timeout keeps the path ageing after a stop, and checks every 2 ms while the
            // real cursor is hidden so it comes back quickly
            WaitForSingleObject(mouseWake, hidden || !g_rawInput ? 2 : 10);
        }
        else
        {
            if (timerHigh) { timeEndPeriod(1); timerHigh = FALSE; }
            // Sleep until the mouse moves or another window is activated. While a window with more rights is in front no mouse
            // reports arrive, so look at the cursor every 10 ms instead, and every 100 ms once the mouse has been still for a
            // second. Without raw input, look every 10 ms.
            if (fastEnough) { fastEnough = FALSE; drawing = 0; crossedAt = 0; }   // the trail has faded: start below the minimum again
            DWORD poll = INFINITE;
            if (adminFront) poll = Now() - lastMove < 1000 ? 10 : 100;
            else if (!g_rawInput) poll = 10;
            WaitForSingleObject(mouseWake, poll);
        }
    }
    if (timerHigh) timeEndPeriod(1);
    return 0;
}

// ---- cursor pictures (render thread only) ----

static struct { HCURSOR h; int size; Sprite *sp; } sprites[MAX_SPRITES];   // keyed by cursor and picture size
static int nSprites, nextId;
// Cursors an app made invisible on purpose: no blur for them. Checked again after a while, because a tool that hides the cursor by
// swapping the system cursors for an invisible one would otherwise switch the blur off for good.
static struct { HCURSOR h; LONGLONG t; } empties[MAX_SPRITES];
static int nEmpties;
static Sprite *lastSprite;             // the last picture, for when one can't be taken

// The standard cursors, with their names in the cursor scheme (HKCU\Control Panel\Cursors).
static const struct { WORD id; PCWSTR name; } standardCursors[] = {
    { 32512, L"Arrow" },    { 32513, L"IBeam" },    { 32514, L"Wait" },     { 32515, L"Crosshair" }, { 32516, L"UpArrow" },
    { 32631, L"NWPen" },    { 32642, L"SizeNWSE" }, { 32643, L"SizeNESW" }, { 32644, L"SizeWE" },    { 32645, L"SizeNS" },
    { 32646, L"SizeAll" },  { 32648, L"No" },       { 32649, L"Hand" },     { 32650, L"AppStarting" }, { 32651, L"Help" },
    { 32671, L"Pin" },      { 32672, L"Person" },
};
enum { STANDARD_CURSORS = sizeof standardCursors / sizeof *standardCursors };

// A cursor's picture size and hotspot.
static BOOL CursorInfo(HCURSOR h, int *w, int *ht, POINT *hot)
{
    ICONINFO ii;
    if (!GetIconInfo(h, &ii)) return FALSE;
    BITMAP bm = { 0 };
    GetObjectW(ii.hbmColor ? ii.hbmColor : ii.hbmMask, sizeof bm, &bm);
    *w = bm.bmWidth;
    *ht = ii.hbmColor ? bm.bmHeight : bm.bmHeight / 2;   // a monochrome cursor's mask holds AND and XOR halves
    hot->x = (LONG)ii.xHotspot; hot->y = (LONG)ii.yHotspot;
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return TRUE;
}

// The cursor's pixels (w x h of them, to free), by drawing it on black and on white: what shows through gives the opacity.
// NULL if that fails; *empty: nothing of it can be seen.
static UINT32 *Pixels(HCURSOR h, int w, int ht, BOOL *empty)
{
    *empty = FALSE;
    if (w <= 0 || ht <= 0 || w > 256 || ht > 256) return NULL;
    int n = w * ht;
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), w, -ht, 1, 32 } };
    void *bits;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP dib = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0) : NULL;
    UINT32 *px = dib ? malloc(n * 4) : NULL;
    if (px)
    {
        HGDIOBJ old = SelectObject(dc, dib);
        UINT32 *onWhite = bits;
        memset(bits, 0, n * 4); DrawIconEx(dc, 0, 0, h, w, ht, 0, NULL, DI_NORMAL); GdiFlush();
        memcpy(px, bits, n * 4);   // on black
        memset(bits, 0xFF, n * 4); DrawIconEx(dc, 0, 0, h, w, ht, 0, NULL, DI_NORMAL); GdiFlush();
        BOOL any = FALSE;
        for (int i = 0; i < n; i++)
        {
            UINT32 b = px[i];
            int a = 255 - ((int)(onWhite[i] >> 8 & 255) - (int)(b >> 8 & 255));   // how much of the background shows through
            a = Clamp(a, 0, 255);
            UINT32 r = b >> 16 & 255, g = b >> 8 & 255, bl = b & 255, ua = (UINT32)a;   // on black = the premultiplied colour
            px[i] = ua << 24 | (r < ua ? r : ua) << 16 | (g < ua ? g : ua) << 8 | (bl < ua ? bl : ua);
            any |= a != 0;
        }
        SelectObject(dc, old);
        *empty = !any;
    }
    if (dib) DeleteObject(dib);
    if (dc) DeleteDC(dc);
    return px;
}

// A standard cursor at size x size from its scheme file, for the caller to destroy. NULL if the scheme has no file for it
// (Windows' built-in one is used then, which can't be loaded at another size).
static HCURSOR FromScheme(int i, int size)
{
    WCHAR path[MAX_PATH];
    DWORD len = sizeof path;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", standardCursors[i].name, RRF_RT_REG_SZ, NULL, path, &len) == ERROR_SUCCESS && path[0])
        return (HCURSOR)LoadImageW(NULL, path, IMAGE_CURSOR, size, size, LR_LOADFROMFILE);
    return NULL;
}

// The width of the pictures Windows gives this process of the standard cursors: size 1 at the main monitor's scaling when the
// process started. They stay that size when the scaling changes later.
static int StandardWidth(void) { return GetSystemMetricsForDpi(SM_CXCURSOR, GetDpiForSystem()); }

// Takes the cursor's picture. A standard cursor's is taken at the given size: when it has another one, it is loaded again from
// the scheme, so a large pointer stays sharp - unless a tool has replaced it, then the scheme's is not the one on screen. Any
// other cursor (an app's own, or a standard one that a tool has replaced by a larger one) is taken as it is. *empty = it is
// invisible.
static Sprite *Grab(HCURSOR h, int size, BOOL *empty)
{
    *empty = FALSE;
    if (size > 256) size = 256;
    int w, ht, standard = -1;
    POINT hot;
    if (!CursorInfo(h, &w, &ht, &hot)) return NULL;
    for (int i = 0; i < STANDARD_CURSORS && standard < 0; i++)
        if (LoadCursorW(NULL, MAKEINTRESOURCEW(standardCursors[i].id)) == h) standard = i;
    if (standard >= 0 && w != StandardWidth()) standard = -1;
    int full = w;
    HCURSOR reduced = NULL;
    if (w > 256 || ht > 256)   // very large: a picture of at most 256 px, drawn enlarged
    {
        double f = 256.0 / (w > ht ? w : ht);
        reduced = (HCURSOR)CopyImage(h, IMAGE_CURSOR, Clamp((int)(w * f), 1, 256), Clamp((int)(ht * f), 1, 256), 0);
        if (!reduced || !CursorInfo(reduced, &w, &ht, &hot)) w = 0;
    }
    UINT32 *px = Pixels(reduced ? reduced : h, w, ht, empty);
    if (reduced) DestroyCursor(reduced);
    if (px && !*empty && standard >= 0 && w != size)
    {
        int w2, ht2;
        POINT hot2;
        BOOL none;
        HCURSOR same = FromScheme(standard, w), sized = NULL;
        UINT32 *px2 = same && CursorInfo(same, &w2, &ht2, &hot2) && w2 == w && ht2 == ht ? Pixels(same, w, ht, &none) : NULL;
        if (px2 && !memcmp(px, px2, w * ht * 4)) sized = FromScheme(standard, size);
        free(px2);
        px2 = sized && CursorInfo(sized, &w2, &ht2, &hot2) ? Pixels(sized, w2, ht2, &none) : NULL;
        if (px2)
        {
            free(px);
            px = px2;
            w = w2; ht = ht2; hot = hot2;
        }
        if (same) DestroyCursor(same);
        if (sized) DestroyCursor(sized);
    }
    Sprite *sp = px && !*empty ? malloc(sizeof *sp) : NULL;
    if (sp) *sp = (Sprite){ w, ht, (int)hot.x, (int)hot.y, ++nextId, standard < 0 ? full : 0, px };
    else free(px);
    return sp;
}

static void FreeSprite(Sprite *sp)
{
    free(sp->px);
    free(sp);
}

static void FreeSprites(void)
{
    for (int i = 0; i < nSprites; i++) FreeSprite(sprites[i].sp);
    nSprites = nEmpties = 0;
    lastSprite = NULL;
}

static BOOL IsEmpty(HCURSOR h)
{
    for (int i = 0; i < nEmpties; i++)
        if (empties[i].h == h)
        {
            if (Now() - empties[i].t < 2000) return TRUE;
            empties[i] = empties[--nEmpties];   // look at it again
            return FALSE;
        }
    return FALSE;
}

static Sprite *GetSprite(HCURSOR h, int size)
{
    for (int i = 0; i < nSprites; i++) if (sprites[i].h == h && sprites[i].size == size) return sprites[i].sp;
    if (IsEmpty(h)) return NULL;
    BOOL hiddenBefore = blankActive != 0, empty;
    Sprite *sp = Grab(h, size, &empty);
    // Only a picture taken while the real cursor is showing: hiding replaces the content under the same handle.
    if (hiddenBefore || blankActive)
    {
        if (sp) FreeSprite(sp);
        return NULL;
    }
    if (sp)
    {
        if (nSprites == MAX_SPRITES) FreeSprites();
        sprites[nSprites].h = h; sprites[nSprites].size = size; sprites[nSprites].sp = sp; nSprites++;
    }
    if (empty)   // the app itself shows an invisible cursor
    {
        if (nEmpties == MAX_SPRITES) nEmpties = 0;
        empties[nEmpties].h = h; empties[nEmpties].t = Now(); nEmpties++;
    }
    return sp;
}

// ---- hider ----

// Goes back to the cursors in the registry. Only for when the ones in use can't be put back: it drops those another tool set
// (SetSystemCursor changes them for the session only), so it also announces the change, without waiting for anyone, and a tool
// like Mouse Cursor Themes then sets its own again.
static void ReloadCursors(void)
{
    SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, 0);
    SendNotifyMessageW(HWND_BROADCAST, WM_SETTINGCHANGE, SPI_SETCURSORS, 0);
}

// Whether our invisible cursor is in place, also kept in the registry: if the app is ever killed while hiding, the next start
// knows to put the user's cursors back (and otherwise leaves them alone). It is written once per hide and per restore, only
// while hiding is switched on.
#define FLAG_KEY  L"Software\\" APP_NAME
#define FLAG_NAME L"CursorsHidden"

static void SetBlank(BOOL on)
{
    InterlockedExchange(&blankActive, on);
    DWORD v = on;
    RegSetKeyValueW(HKEY_CURRENT_USER, FLAG_KEY, FLAG_NAME, REG_DWORD, &v, sizeof v);
}

static BOOL BlankFlag(void)
{
    DWORD v = 0, len = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, FLAG_KEY, FLAG_NAME, RRF_RT_REG_DWORD, NULL, &v, &len) == ERROR_SUCCESS && v;
}

// The cursors swapped for an invisible one while the mouse is fast, in standardCursors: all but the busy ones, which are animated.
static BOOL Hides(int i) { return standardCursors[i].id != 32514 && standardCursors[i].id != 32650; }

static HCURSOR saved[STANDARD_CURSORS];   // the cursors to put back (NULL: not swapped); only touched with swapLock held

// How many frames a cursor's animation has (1: not animated).
static DWORD FrameCount(HCURSOR h)
{
    typedef HCURSOR (WINAPI *FrameInfo)(HCURSOR, LPCWSTR, DWORD, DWORD *, DWORD *);
    static FrameInfo frameInfo;   // not in the headers
    if (!frameInfo) frameInfo = (FrameInfo)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetCursorFrameInfo");
    DWORD rate = 0, frames = 0;
    return frameInfo && frameInfo(h, NULL, 0, &rate, &frames) && frames ? frames : 1;
}

static BOOL IsBlank(HCURSOR h)   // an invisible cursor: ours, or another tool's; also TRUE if it can't be read
{
    ICONINFO ii;
    if (!GetIconInfo(h, &ii)) return TRUE;
    BOOL mono = !ii.hbmColor;
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    if (!mono) return FALSE;
    int w, ht;
    POINT hot;
    BOOL empty = TRUE;
    UINT32 *px = CursorInfo(h, &w, &ht, &hot) ? Pixels(h, w, ht, &empty) : NULL;
    BOOL blank = !px || empty;
    free(px);
    return blank;
}

static BOOL SameCursor(HCURSOR a, HCURSOR b)
{
    int w, ht, w2, ht2;
    POINT hot, hot2;
    if (!CursorInfo(a, &w, &ht, &hot) || !CursorInfo(b, &w2, &ht2, &hot2) || w != w2 || ht != ht2 || hot.x != hot2.x ||
        hot.y != hot2.y || FrameCount(a) != FrameCount(b)) return FALSE;
    BOOL none;
    UINT32 *pa = Pixels(a, w, ht, &none), *pb = Pixels(b, w, ht, &none);
    BOOL same = pa && pb && !memcmp(pa, pb, w * ht * 4);
    free(pa);
    free(pb);
    return same;
}

static BOOL CALLBACK OtherScaling(HMONITOR mon, HDC dc, LPRECT rc, LPARAM found)
{
    (void)dc; (void)rc;
    UINT dpi = 96, dy;
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dy);
    if (GetSystemMetricsForDpi(SM_CXCURSOR, dpi) != StandardWidth()) *(BOOL *)found = TRUE;
    return TRUE;
}

// Whether Windows draws the pointer at another size than its pictures have: a larger pointer, or a monitor whose scaling is not
// the one this process started with.
static BOOL DrawnAtOtherSize(void)
{
    BOOL other = PointerSize() > 32;
    if (!other) EnumDisplayMonitors(NULL, NULL, OtherScaling, (LPARAM)&other);
    return other;
}

// The cursor to put back for a system cursor, whoever set the one in use: the registry only knows the Windows scheme. A copy is
// exact, except that Windows draws it less sharply at another size than one from its file, and that it has only the first frame
// of an animation. So then it is loaded from where the scheme has it, if that is the one in use (not always, as that takes a few
// times longer). NULL: leave this one alone.
static HCURSOR SaveCursor(int i, BOOL otherSize)
{
    HCURSOR h = LoadCursorW(NULL, MAKEINTRESOURCEW(standardCursors[i].id));
    if (!h || IsBlank(h)) return NULL;
    BOOL animated = FrameCount(h) > 1;
    if (otherSize || animated)
    {
        WCHAR path[MAX_PATH] = L"";
        DWORD len = sizeof path;
        RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", standardCursors[i].name, RRF_RT_REG_SZ, NULL, path, &len);
        HCURSOR own = NULL;
        int res = standardCursors[i].id == 32513 ? 101 : standardCursors[i].id == 32515 ? 103 : 0;   // built in
        if (path[0]) own = LoadCursorFromFileW(path);
        else if (res) own = (HCURSOR)LoadImageW(GetModuleHandleW(L"user32.dll"), MAKEINTRESOURCEW(res), IMAGE_CURSOR, 0, 0, LR_DEFAULTSIZE);
        if (own && SameCursor(h, own)) return own;
        if (own) DestroyCursor(own);
        if (animated) return NULL;
    }
    return (HCURSOR)CopyImage(h, IMAGE_CURSOR, 0, 0, 0);
}

static void BlankCursors(HCURSOR cur)
{
    BYTE andMask[128], xorMask[128];
    memset(andMask, 0xFF, sizeof andMask); memset(xorMask, 0, sizeof xorMask);
    BOOL otherSize = DrawnAtOtherSize();
    for (int i = 0; i < STANDARD_CURSORS; i++) saved[i] = Hides(i) ? SaveCursor(i, otherSize) : NULL;
    if (!hideWanted || ended || pictureOf != cur)   // that took some ms: the mouse has stopped, or the cursor changed
    {
        for (int i = 0; i < STANDARD_CURSORS; i++)
        {
            if (saved[i]) DestroyCursor(saved[i]);
            saved[i] = NULL;
        }
        return;
    }
    SetBlank(TRUE);
    for (int i = 0; i < STANDARD_CURSORS; i++)
    {
        if (!saved[i]) continue;
        HCURSOR c = CreateCursor(NULL, 0, 0, 32, 32, andMask, xorMask);
        if (c && SetSystemCursor(c, standardCursors[i].id)) continue;   // the system owns it now
        if (c) DestroyCursor(c);
        DestroyCursor(saved[i]);
        saved[i] = NULL;
    }
}

static void UnblankCursors(void)
{
    BOOL failed = FALSE;
    for (int i = 0; i < STANDARD_CURSORS; i++)
    {
        if (!saved[i]) continue;
        // Another tool may have set its own meanwhile: then that one stays.
        HCURSOR now = LoadCursorW(NULL, MAKEINTRESOURCEW(standardCursors[i].id));
        BOOL ours = !now || IsBlank(now);
        if (!ours || !SetSystemCursor(saved[i], standardCursors[i].id))
        {
            DestroyCursor(saved[i]);
            failed |= ours;
        }
        saved[i] = NULL;
    }
    if (failed)   // never leave the user with an invisible cursor
    {
        Log("could not put a cursor back, reloading the cursor scheme");
        ReloadCursors();
    }
    SetBlank(FALSE);
}

static DWORD WINAPI HideLoop(void *unused)
{
    (void)unused;
    while (!stopping)
    {
        EnterCriticalSection(&gate);
        BOOL want = hideWanted && !ended;
        HCURSOR cur = curHandle;
        LeaveCriticalSection(&gate);
        // Swap only once the blur of this cursor is on screen: from the invisible one its picture can't be taken. The render
        // thread wakes this one then.
        BOOL hide = want && !blankActive && cur && pictureOf == cur, show = !want && blankActive;
        if (!hide && !show) { WaitForSingleObject(hideChanged, INFINITE); continue; }
        WaitForSingleObject(swapLock, INFINITE);
        if (hide) BlankCursors(cur);
        else UnblankCursors();
        ReleaseMutex(swapLock);
    }
    WaitForSingleObject(swapLock, INFINITE);
    if (blankActive) UnblankCursors();
    ReleaseMutex(swapLock);
    return 0;
}

// On the main thread, maybe with the hider still running: the lock waits out a swap it is in the middle of, and it starts no
// new one after that.
void Engine_RestoreCursors(void)
{
    ended = 1;
    DWORD r = WaitForSingleObject(swapLock, 2000);
    if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED)
    {
        if (blankActive) UnblankCursors();
        ReleaseMutex(swapLock);
    }
    else if (blankActive) ReloadCursors();   // the hider hangs: the saved cursors are its own, and the flag stays for the next start
}

// In the crash handler: no memory is allocated or freed here, so the scheme is reloaded instead of putting the saved cursors
// back. The flag stays set, so the next start checks again. The lock is kept: the hider must not swap anything after this.
void Engine_CrashRestore(void)
{
    ended = 1;
    WaitForSingleObject(swapLock, 100);
    if (blankActive) ReloadCursors();
}

// ---- render ----

static BOOL shown;

static BOOL Hide(void)
{
    if (shown) { R_Hide(); shown = FALSE; }
    pictureOf = NULL;
    return FALSE;
}

// Draws one frame of the blur; FALSE if there is nothing to draw (then the overlay is hidden).
static BOOL Render(void)
{
    static Sample pts[MAX_SAMPLES];
    static Copy copies[COPY_BUF];
    int np, size, picture, pointerSize; HCURSOR handle; BOOL visible;
    EnterCriticalSection(&gate);
    visible = curVisible; handle = curHandle; size = monCursor; picture = monPicture; pointerSize = baseSize; np = histN;
    memcpy(pts, hist, np * sizeof *pts);
    LeaveCriticalSection(&gate);
    if (!visible || np < 2 || !drawing) return Hide();
    Sprite *sp = NULL;
    if (!blankActive)   // while the real cursor is hidden, keep drawing the picture taken before
    {
        if (InterlockedExchange(&spritesStale, 0))   // the cursor scheme, size or colour may have changed
        {
            pictureOf = NULL;   // no hiding until a new picture has been drawn
            FreeSprites();
        }
        if (IsEmpty(handle)) return Hide();   // the app hid its cursor: don't blur the previous one
        sp = GetSprite(handle, picture);
    }
    BOOL taken = sp || blankActive;   // the picture is this cursor's, not the previous one's
    if (sp) lastSprite = sp;
    else sp = lastSprite;
    if (!sp) return Hide();

    Sample last = pts[np - 1];
    BOOL anyMove = FALSE;
    for (int i = 0; i < np && !anyMove; i++) anyMove = pts[i].x != last.x || pts[i].y != last.y;
    if (!anyMove) return Hide();   // stationary: nothing to blur

    // The picture at the size Windows draws the cursor on this monitor. A cursor with a size of its own is only scaled by the
    // pointer size.
    if (sp->own) size = Clamp(MulDiv(sp->own, pointerSize, 32), 1, 512);
    double f = (double)size / sp->w;
    int sw = size, sh = (int)lround(sp->h * f), hx = (int)lround(sp->hx * f), hy = (int)lround(sp->hy * f);
    if (sh < 1) sh = 1;

    int minX = INT_MAX, minY = INT_MAX, maxX = INT_MIN, maxY = INT_MIN;
    double total = 0;
    for (int i = 0; i < np; i++)
    {
        if (pts[i].x - hx < minX) minX = pts[i].x - hx;
        if (pts[i].y - hy < minY) minY = pts[i].y - hy;
        if (pts[i].x - hx + sw > maxX) maxX = pts[i].x - hx + sw;
        if (pts[i].y - hy + sh > maxY) maxY = pts[i].y - hy + sh;
        if (i) total += Dist(pts[i - 1], pts[i]);
    }
    double step = total / MAX_COPIES > 1 ? total / MAX_COPIES : 1;   // dense, faint copies read as a smooth blur, not separate ghosts
    double cover = COVER_PX * size / 32.0, peak = g_set.opacity / 100.0, trail = g_set.trailMs;
    LONGLONG now = Now();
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
    if (!n) return Hide();
    drawFailed = !R_Draw(sp, sw, sh, copies, n, minX, minY, maxX - minX, maxY - minY, (POINT){ last.x, last.y });
    if (drawFailed) return Hide();
    // The real cursor may be hidden from the second frame on, and only with the window really there.
    HCURSOR there = taken && shown && R_Visible() ? handle : NULL;
    shown = TRUE;
    if (InterlockedExchangePointer((PVOID volatile *)&pictureOf, there) != there && there) SetEvent(hideChanged);
    return TRUE;
}

// Draws when the mouse moves, at most once per half refresh of the monitor, and keeps drawing until the trail has faded after a
// stop. Idle, it wakes once more to give back memory, then sleeps until the mouse moves. It also runs the overlay window's messages.
static DWORD WINAPI RenderLoop(void *unused)
{
    (void)unused;
    LONGLONG lastDraw = -1000;
    BOOL trimmed = TRUE, pending = FALSE;   // pending: the mouse moved, but too soon after the last frame
    while (!stopping)
    {
        LONGLONG wait = monGap - (Now() - lastDraw);
        DWORD timeout = pending || shown ? (wait > 0 ? (DWORD)wait : 0) : trimmed ? INFINITE : 1500;
        DWORD r = MsgWaitForMultipleObjects(1, &moved, FALSE, timeout, QS_ALLINPUT);
        if (stopping) break;
        if (r == WAIT_OBJECT_0 + 1)
        {
            MSG m;
            while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
            continue;
        }
        if (r == WAIT_OBJECT_0) pending = TRUE;
        if (!pending && !shown) { R_Trim(); trimmed = TRUE; continue; }
        if (Now() - lastDraw < monGap) continue;
        pending = FALSE;
        if (Render()) { lastDraw = Now(); trimmed = FALSE; }
    }
    Hide();
    R_Trim();
    FreeSprites();
    return 0;
}

void Engine_Start(void)
{
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    InitializeCriticalSection(&gate);
    ownIntegrity = Integrity(GetCurrentProcess());
    if (BlankFlag())   // an earlier run was killed while hiding the cursor
    {
        Log("restoring the cursors after an earlier run");
        ReloadCursors();
        RegDeleteKeyValueW(HKEY_CURRENT_USER, FLAG_KEY, FLAG_NAME);
    }
    // Windows 11 ignores a finer timer for a process with no visible window; the short waits here need it while the mouse moves
    PROCESS_POWER_THROTTLING_STATE pt = { PROCESS_POWER_THROTTLING_CURRENT_VERSION, PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION, 0 };
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof pt);
    moved = CreateEventW(NULL, FALSE, FALSE, NULL);
    mouseWake = CreateEventW(NULL, FALSE, FALSE, NULL);
    hideChanged = CreateEventW(NULL, FALSE, FALSE, NULL);
    swapLock = CreateMutexW(NULL, FALSE, NULL);
    threads[0] = CreateThread(NULL, 0, SampleLoop, NULL, 0, NULL);
    threads[1] = CreateThread(NULL, 0, RenderLoop, NULL, 0, NULL);
    threads[2] = CreateThread(NULL, 0, HideLoop, NULL, 0, NULL);
    if (threads[0]) SetThreadPriority(threads[0], THREAD_PRIORITY_ABOVE_NORMAL);
    if (threads[1]) SetThreadPriority(threads[1], THREAD_PRIORITY_ABOVE_NORMAL);
}

// Stops the threads, and makes sure the user's cursors are back and nothing is left behind in the registry.
void Engine_Stop(void)
{
    stopping = 1;
    SetEvent(mouseWake); SetEvent(moved); SetEvent(hideChanged);
    for (int i = 0; i < 3; i++)
        if (threads[i])
        {
            WaitForSingleObject(threads[i], 5000);
            CloseHandle(threads[i]);
            threads[i] = NULL;
        }
    Engine_RestoreCursors();
    if (!blankActive) RegDeleteKeyW(HKEY_CURRENT_USER, FLAG_KEY);
}
