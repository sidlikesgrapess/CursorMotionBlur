// CursorMotionBlur for Linux (Wayland): shared types of the engine process. The files match the Windows app's src/:
//
//   engine.c      the cursor path, when to blur, when to hide the real cursor, and the copies of each frame
//   render.c      blends those copies by hand
//   cursor.c      where the hardware cursor is and what it looks like (kernel display driver), hiding it through helper.c
//   helper.c      cursormotionblur-cursor: the one program with a special right; reads, blanks and restores the cursor picture
//   overlay.c     the click-through surface the blur is shown on
//   desktop.c     the few things each desktop has its own way for
//   x11.c         those three for X11, in cursormotionblur-engine-x11
//   loop.c        cursormotionblur-engine: ties these together
//   main.c, ui.c  the tray and the settings window, programs of their own
#pragma once
#include <stdint.h>
#include "../common/cmb.h"

// ---- engine (engine.c): no system calls, the time is passed in ----
#define MAX_SAMPLES 512
#define MAX_COPIES  100     // the most copies spread along the trail in one frame
#define COPY_BUF    612     // room for the copies of one frame: MAX_COPIES, plus one for each of the 511 segments of a full path

typedef struct { double x, y; int64_t t; } Sample;                      // screen pixels, ms
typedef struct { int w, h, hx, hy, size, id; const uint32_t *px; } Sprite;   // the cursor picture as it is drawn: premultiplied ARGB;
                                                                        // size: the cursor size it belongs to (32 px on Windows at 100%)
typedef struct { int x, y; float a; } Copy;                             // one copy: top-left (relative to the box), opacity 0-1
typedef struct { int x, y, w, h; } Box;

typedef struct
{
    Sample hist[MAX_SAMPLES];
    int histN;
    int fastEnough;         // above the minimum blur speed (switched only after 16 ms past the line)
    int hideWanted;         // the real cursor should be hidden
    int drawing;
    int drawFailed;         // set by the caller when a frame couldn't be shown: never hide the cursor then
    int moves;              // looks in a row at which the pointer had moved
    int64_t lastMove, lastFast, lastDrawn, crossedAt;
    double pxPerCm;         // turns the speeds of the settings into px/s
    double w, h;            // the monitor's size, in px
    int fixes;              // what Linux needs on top of the Windows rules (see engine.c); 0 to compare with Windows
} Engine;

void Engine_Reset(Engine *e);                                           // forget the path (paused, cursor gone, other monitor)
void Engine_Sample(Engine *e, const CmbSettings *set, double x, double y, int64_t now);
void Engine_Shift(Engine *e, double x, double y);                       // the picture changed: (x, y) is its new position
int  Engine_Awake(const Engine *e, const CmbSettings *set, int64_t now);   // something is drawn, fading or hidden
int  Engine_Render(const Engine *e, const CmbSettings *set, const Sprite *sp, int64_t now, Copy *copies, Box *box);   // copies, or 0

// ---- renderer (render.c) ----
void R_Draw(uint32_t *bits, int stride, int w, int h, const Sprite *sp, const Copy *c, int n);   // over what is there; stride in px

// ---- the real cursor (cursor.c; test/cursor_fake.c in the tests) ----
typedef struct
{
    int visible;            // a hardware cursor is showing
    int x, y;               // its picture's top-left on the output, in the output's pixels
    uint32_t fb;            // changes with the picture
    char output[32];        // the connector, as Wayland names it (eDP-1)
    int modeW, modeH, hz, mmW;
    double pxPerCm;         // turns the speeds of the settings into px/s, where that isn't up to this output's own size; else 0
} CurState;

int  Cur_Open(char *err, int n);            // 0 if this machine can't do it, with the reason
int  Cur_Poll(CurState *s);                 // 0 if the display driver is gone
const Sprite *Cur_Picture(const CurState *s, double scale);   // the picture showing (the one from before, while hidden); NULL: none
int  Cur_Error(void);                        // why there was no picture: 0 it is invisible, EPERM the helper lacks its right, ...
int  Cur_Hide(int on);                      // 0 if it couldn't
void Cur_Tick(void);                        // call at least every 50 ms while hidden, or the helper puts the cursor back
int  Cur_NextFrame(void);                   // asks for the next screen refresh: a descriptor that becomes readable then, or -1
void Cur_FrameTaken(void);                  // it did
void Cur_Idle(void);                        // nothing to do for a while
void Cur_Close(void);

// ---- the engine process (loop.c) ----
#define HANG_MS 500
void Alive(int ms);                         // still running; the next sign of life comes within ms, or the kernel kills it (0: may take forever)

// ---- the overlay (overlay.c) ----
int  Ov_Open(char *err, int n);             // 0: this desktop can't do it; -1: there is none
int  Ov_Wait(int timeoutMs, const int *fds, int n);   // handles events until one of fds (n <= 8) is readable, something came in, or the
                                            // time is up (-1: never); the bits of the readable fds, or -1: the connection is lost
int  Ov_Idle(void);                         // no input for 50 ms; -1: it wasn't, but the desktop won't tell while a video plays
int  Ov_Ready(const char *output);          // the surface is up on this output; if not, it is made: ask again after Ov_Wait
double Ov_Scale(const char *output);         // real pixels per logical one
uint32_t *Ov_Begin(const Box *want, Box *got, int *stride);   // a cleared buffer covering what is on screen of want, or NULL
void Ov_Show(void);                         // shows it
int  Ov_FrameDue(void);                     // the last frame has been taken: time for the next
double Ov_PxPerCm(const char *output);      // for CurState
int  Ov_Unseen(void);                       // frames aren't taken, or not known to be yet: a locked or dark screen
void Ov_Forget(void);                       // ...as far as is known: wait for new frames before trusting it
int  Ov_Seen(void);                         // the blur is on screen: a frame of it was taken since it was last hidden
void Ov_Hide(void);
void Ov_Trim(void);                         // take the surface away and free the memory
int  Ov_Up(void);                           // there is a surface

// ---- what only the desktop knows (desktop.c) ----
void Desk_Offers(const char *iface, uint32_t name, uint32_t version);   // a Wayland interface the desktop has
const char *Desk_LayerName(void);
void Desk_LayerRule(void);                  // no open/close animation for our surface
int  Desk_MovesAlone(void);                 // a subsurface moves without a commit of its parent
int  Desk_State(int *fullscreen, int *locked);   // a fullscreen app is in front; the screen is locked. 1: ask again in the next frame,
                                                 // that was the answer of last time
int  Desk_TellsLock(void);                  // locked can be relied on
void Desk_Settings(const CmbSettings *set);      // the settings were read; X11: the hotkey is one of them
