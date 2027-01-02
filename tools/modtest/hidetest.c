// Checks how the app hides the real cursor: engine.c's BlankCursors / UnblankCursors and its cursor pictures, on the machine's
// real system cursors. Prints "ok ..." or "FAIL ..." per check and returns the number of failures. It takes about half a
// minute; leave the mouse settings alone meanwhile. At the end the cursor scheme is reloaded, whatever happened.
//
// Build and run it from the repository's folder, with clang from llvm-mingw:
//   clang -O2 -Wall -DUNICODE -D_UNICODE -Isrc -Itools/modtest tools/modtest/hidetest.c tools/modtest/fake.c src/render.c -luser32 -lgdi32 -lshell32 -ladvapi32 -lwinmm -lshcore -o hidetest.exe
//   .\hidetest.exe
#include "app.h"
#undef APP_NAME
#define APP_NAME L"CursorMotionBlurHideTest"   // the crash-recovery flag goes under a key of its own, never the real app's
#include "fake.h"
#include "engine.c"
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>

Settings g_set;
HWND g_main;
volatile BOOL g_rawInput = TRUE;
void Log(const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    printf("log: "); vprintf(fmt, a); printf("\n");
    va_end(a);
}

static int failures;

static BOOL Check(BOOL ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    fflush(stdout);
    if (!ok) failures++;
    return ok;
}

// ---- the system cursors, and what they look like ----

typedef struct { int w, h; POINT hot; DWORD frames; UINT32 *px; } Look;   // px: NULL if it could not be read

static int Index(WORD id)   // in standardCursors
{
    for (int i = 0; i < STANDARD_CURSORS; i++) if (standardCursors[i].id == id) return i;
    return -1;
}

static HCURSOR System(int i) { return LoadCursorW(NULL, MAKEINTRESOURCEW(standardCursors[i].id)); }

static Look LookAt(HCURSOR h)
{
    Look l = { 0 };
    BOOL empty;
    if (!h || !CursorInfo(h, &l.w, &l.h, &l.hot)) return l;
    l.frames = FrameCount(h);
    l.px = Pixels(h, l.w, l.h, &empty);
    return l;
}

static BOOL SameLook(const Look *a, const Look *b)
{
    if (a->w != b->w || a->h != b->h || a->hot.x != b->hot.x || a->hot.y != b->hot.y || a->frames != b->frames) return FALSE;
    if (!a->px || !b->px) return a->px == b->px;
    return !memcmp(a->px, b->px, a->w * a->h * 4);
}

static void LookAtAll(Look *all) { for (int i = 0; i < STANDARD_CURSORS; i++) all[i] = LookAt(System(i)); }

static void FreeAll(Look *all) { for (int i = 0; i < STANDARD_CURSORS; i++) { free(all[i].px); all[i].px = NULL; } }

// Whether every system cursor but one (-1: none) looks as it did; names those that don't.
static BOOL AllAsBefore(const Look *before, int except)
{
    BOOL same = TRUE;
    for (int i = 0; i < STANDARD_CURSORS; i++)
    {
        if (i == except) continue;
        Look now = LookAt(System(i));
        if (!SameLook(&before[i], &now))
        {
            printf("     %ls changed: %dx%d hotspot %ld,%ld, was %dx%d hotspot %ld,%ld\n", standardCursors[i].name, now.w, now.h,
                   now.hot.x, now.hot.y, before[i].w, before[i].h, before[i].hot.x, before[i].hot.y);
            same = FALSE;
        }
        free(now.px);
    }
    return same;
}

// ---- cursors made here ----

// The made-up picture: a solid square in the middle, every pixel of another colour, with nothing around it.
static UINT32 MadePixel(int x, int y, int size, UINT32 tint)
{
    int edge = size / 8;
    if (x < edge || y < edge || x >= size - edge || y >= size - edge) return 0;
    UINT32 r = x * 5 & 255, g = y * 5 & 255, b = (x ^ y) * 3 & 255;
    return 0xFF000000 | ((r << 16 | g << 8 | b) ^ tint);
}

static HCURSOR MakeCursor(int size, int hx, int hy, UINT32 tint)
{
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), size, -size, 1, 32 } };
    void *bits = NULL;
    HBITMAP color = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    int maskSize = (size + 15) / 16 * 2 * size;
    BYTE *maskBits = malloc(maskSize);
    HCURSOR h = NULL;
    if (color && maskBits)
    {
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++) ((UINT32 *)bits)[y * size + x] = MadePixel(x, y, size, tint);
        GdiFlush();
        memset(maskBits, 0xFF, maskSize);
        HBITMAP mask = CreateBitmap(size, size, 1, 1, maskBits);
        ICONINFO ii = { FALSE, (DWORD)hx, (DWORD)hy, mask, color };
        if (mask) h = CreateIconIndirect(&ii);
        if (mask) DeleteObject(mask);
    }
    free(maskBits);
    if (color) DeleteObject(color);
    return h;
}

static BOOL IsMade(HCURSOR h, int size, int hx, int hy, UINT32 tint)
{
    Look l = LookAt(h);
    BOOL same = l.px && l.w == size && l.h == size && l.hot.x == hx && l.hot.y == hy;
    for (int i = 0; same && i < size * size; i++) same = l.px[i] == MadePixel(i % size, i / size, size, tint);
    free(l.px);
    return same;
}

// What another tool does: sets a system cursor for the session.
static BOOL SetMade(int i, int size, int hx, int hy, UINT32 tint)
{
    HCURSOR h = MakeCursor(size, hx, hy, tint);
    if (!h) return FALSE;
    if (SetSystemCursor(h, standardCursors[i].id)) return TRUE;
    DestroyCursor(h);
    return FALSE;
}

// An animated cursor of two frames, by way of a small .ani file in the temp folder. NULL if that can't be done.
static HCURSOR MakeAnimated(void)
{
#pragma pack(push, 1)
    typedef struct
    {
        WORD reserved, type, count;
        BYTE w, h, colors, zero;
        WORD hx, hy;
        DWORD size, offset;
        BITMAPINFOHEADER bi;
        UINT32 px[32 * 32];
        BYTE mask[4 * 32];
    } Frame;   // a .cur file
    static struct
    {
        char riff[4]; DWORD riffSize; char acon[4];
        char anih[4]; DWORD anihSize, header[9];
        char list[4]; DWORD listSize; char fram[4];
        struct { char icon[4]; DWORD size; Frame f; } frames[2];
    } ani;
#pragma pack(pop)
    memset(&ani, 0, sizeof ani);
    memcpy(ani.riff, "RIFF", 4); ani.riffSize = sizeof ani - 8; memcpy(ani.acon, "ACON", 4);
    memcpy(ani.anih, "anih", 4); ani.anihSize = sizeof ani.header;
    ani.header[0] = sizeof ani.header;
    ani.header[1] = ani.header[2] = 2;   // frames, steps
    ani.header[7] = 10;                  // 1/60 s per step
    ani.header[8] = 1;                   // the frames are cursor files
    memcpy(ani.list, "LIST", 4); ani.listSize = 4 + sizeof ani.frames; memcpy(ani.fram, "fram", 4);
    for (int i = 0; i < 2; i++)
    {
        Frame *f = &ani.frames[i].f;
        memcpy(ani.frames[i].icon, "icon", 4); ani.frames[i].size = sizeof *f;
        f->type = 2; f->count = 1;
        f->w = f->h = 32;
        f->hx = 3; f->hy = 4;
        f->size = sizeof *f - offsetof(Frame, bi); f->offset = offsetof(Frame, bi);
        f->bi.biSize = sizeof f->bi; f->bi.biWidth = 32; f->bi.biHeight = 64; f->bi.biPlanes = 1; f->bi.biBitCount = 32;
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 32; x++) f->px[(31 - y) * 32 + x] = MadePixel(x, y, 32, i ? 0x00FFFF : 0);
        memset(f->mask, 0xFF, sizeof f->mask);
    }
    WCHAR path[MAX_PATH + 20];
    if (!GetTempPathW(MAX_PATH, path)) return NULL;
    wcscat(path, L"cmb-hidetest.ani");
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    HCURSOR h = NULL;
    if (file != INVALID_HANDLE_VALUE)
    {
        DWORD written = 0;
        BOOL ok = WriteFile(file, &ani, sizeof ani, &written, NULL) && written == sizeof ani;
        CloseHandle(file);
        if (ok) h = LoadCursorFromFileW(path);
    }
    DeleteFileW(path);
    return h;
}

// ---- hiding ----

static void Blank(void)   // as the hider does, once the blur of the arrow is on screen
{
    HCURSOR cur = System(0);
    pictureOf = cur;
    hideWanted = TRUE;
    BlankCursors(cur);
}

static void Unblank(void)
{
    hideWanted = FALSE;
    UnblankCursors();
}

static void Restore(void)   // the machine's own cursors again, on every way out
{
    ReloadCursors();
    RegDeleteKeyW(HKEY_CURRENT_USER, FLAG_KEY);
}

static LONG WINAPI Crashed(EXCEPTION_POINTERS *e)
{
    (void)e;
    printf("FAIL crashed\n");
    fflush(stdout);
    Restore();
    return EXCEPTION_CONTINUE_SEARCH;
}

static BOOL WINAPI Interrupted(DWORD event)   // Ctrl+C, on a thread of its own
{
    (void)event;
    ended = 1;    // the checks hide nothing more
    Sleep(200);
    Restore();
    return FALSE;
}

int main(void)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);   // like the app
    SetUnhandledExceptionFilter(Crashed);
    SetConsoleCtrlHandler(Interrupted, TRUE);
    atexit(Restore);
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    InitializeCriticalSection(&gate);
    swapLock = CreateMutexW(NULL, FALSE, NULL);
    ReloadCursors();   // start from the scheme, whatever an earlier run left behind

    const int arrow = Index(32512), hand = Index(32649);
    Look before[STANDARD_CURSORS];
    BOOL empty;

    // (d) pointer sizes
    g_fakeBase = 16;  Check(PointerSize() == 16, "pointer size 16 is taken");
    g_fakeBase = 1;   Check(PointerSize() == 1, "pointer size 1 is taken");
    g_fakeBase = 256; Check(PointerSize() == 256, "pointer size 256 is taken");
    g_fakeBase = -1;  Check(PointerSize() == 32, "pointer size 0 is refused");
    g_fakeBase = 300; Check(PointerSize() == 32, "pointer size 300 is refused");
    g_fakeBase = 0;

    // (e) a cursor's own size
    Sprite *sp = Grab(System(arrow), StandardWidth(), &empty);
    Check(sp && sp->own == 0, "the scheme's arrow has no size of its own");
    if (sp) FreeSprite(sp);
    int size = StandardWidth() == 48 ? 40 : 48;   // another width than the standard cursors have here
    Check(SetMade(arrow, size, 7, 5, 0) && IsMade(System(arrow), size, 7, 5, 0), "setup: a custom arrow is set");
    sp = Grab(System(arrow), StandardWidth(), &empty);
    Check(sp && sp->own == size && sp->w == size && sp->hx == 7 && sp->hy == 5, "a custom arrow is taken at its own size");
    if (sp) FreeSprite(sp);

    // (a) hidden and back, with that custom arrow
    LookAtAll(before);
    Blank();
    Check(blankActive && IsBlank(System(arrow)), "hiding makes the arrow invisible");
    Check(IsBlank(System(hand)), "hiding makes the hand invisible");
    Check(BlankFlag(), "the crash-recovery flag is set while hidden");
    Unblank();
    Check(!blankActive && IsMade(System(arrow), size, 7, 5, 0), "the same custom arrow is back");
    Check(AllAsBefore(before, arrow), "the other cursors are back unchanged");
    Check(!BlankFlag(), "the crash-recovery flag is cleared");

    // the same at a larger pointer size, where the scheme's cursors are loaded from their files
    g_fakeBase = 64;
    Blank();
    Check(blankActive && IsBlank(System(arrow)), "pointer size 64: hiding makes the arrow invisible");
    Unblank();
    Check(AllAsBefore(before, -1), "pointer size 64: all cursors are back unchanged");
    g_fakeBase = 0;

    // the mouse stopped, or the cursor changed, while the cursors were being saved
    HCURSOR cur = System(arrow);
    pictureOf = cur; hideWanted = FALSE;
    BlankCursors(cur);
    Check(!blankActive && AllAsBefore(before, -1), "nothing is hidden when hiding is no longer wanted");
    pictureOf = NULL; hideWanted = TRUE;
    BlankCursors(cur);
    Check(!blankActive && AllAsBefore(before, -1), "nothing is hidden when its blur is no longer on screen");

    // (b) another tool sets a cursor while ours are hidden
    Blank();
    Check(SetMade(arrow, size, 2, 9, 0x00FF00) && !IsBlank(System(arrow)), "setup: another arrow is set while hidden");
    Unblank();
    Check(IsMade(System(arrow), size, 2, 9, 0x00FF00), "the arrow set while hidden is kept");
    Check(AllAsBefore(before, arrow), "the other cursors are back unchanged after that");

    // (c) an animated replacement
    HCURSOR moving = MakeAnimated();
    BOOL set = moving && FrameCount(moving) > 1 && SetSystemCursor(moving, standardCursors[arrow].id);
    if (moving && !set) DestroyCursor(moving);
    if (!set || FrameCount(System(arrow)) < 2) printf("skip an animated cursor could not be made here\n");
    else
    {
        Look was = LookAt(System(arrow));
        Blank();
        Look now = LookAt(System(arrow));
        Check(blankActive && !saved[arrow] && SameLook(&was, &now), "an animated arrow is not hidden");
        Check(IsBlank(System(hand)), "the hand still is");
        free(now.px);
        Unblank();
        now = LookAt(System(arrow));
        Check(SameLook(&was, &now), "the animated arrow is the same afterwards");
        free(now.px);
        free(was.px);
    }

    // (f) many rounds
    Check(SetMade(arrow, size, 7, 5, 0), "setup: the custom arrow is set again");
    for (int i = 0; i < 5; i++) { Blank(); Unblank(); }   // what Windows sets up once
    HANDLE me = GetCurrentProcess();
    int gdi = (int)GetGuiResources(me, GR_GDIOBJECTS), user = (int)GetGuiResources(me, GR_USEROBJECTS), hidden = 0;
    for (int i = 0; i < 500; i++)
    {
        Blank();
        hidden += blankActive && IsBlank(System(arrow));
        Unblank();
    }
    int gdi2 = (int)GetGuiResources(me, GR_GDIOBJECTS), user2 = (int)GetGuiResources(me, GR_USEROBJECTS);
    printf("     GDI objects %d -> %d, USER objects %d -> %d\n", gdi, gdi2, user, user2);
    Check(hidden == 500, "500 rounds: hidden every time");
    Check(abs(gdi2 - gdi) <= 5 && abs(user2 - user) <= 5, "500 rounds: no GDI or USER objects are leaked");
    Check(IsMade(System(arrow), size, 7, 5, 0) && AllAsBefore(before, -1), "500 rounds: all cursors are back unchanged");

    // (g) the end of the session while hidden. Last, as nothing is hidden after it.
    Blank();
    Check(blankActive && IsBlank(System(arrow)), "setup: hidden again");
    Engine_RestoreCursors();
    Check(!blankActive && AllAsBefore(before, -1), "Engine_RestoreCursors gives the cursors back");
    Blank();
    Check(!blankActive && AllAsBefore(before, -1), "nothing is hidden after that");

    FreeAll(before);
    if (failures) printf("%d FAILED\n", failures);
    else printf("all checks passed\n");
    return failures;   // Restore runs now (atexit)
}
