// What the engine (cursor.c) and the helper (helper.c) say to each other. The helper gets a SOCK_SEQPACKET socket as fd 3 and the
// shared picture as fd 4.
#pragma once
#include <stdint.h>

#define HELPER_PATH     "/usr/local/lib/cursormotionblur/cursormotionblur-cursor"   // where install.sh puts it
#define HELPER_MAX      512         // the largest cursor buffer handled, pixels a side
#define HELPER_LEASE_MS 100         // hidden and nothing heard for this long: the cursor comes back

typedef struct { uint32_t op, fb; } HelperMsg;
enum
{
    HELPER_READ = 'P',      // take the picture in framebuffer fb into the shared memory; answered
    HELPER_REPAIR = 'R',    // fb was left blank by a helper that died: write the shared picture back, then as HELPER_READ; answered
    HELPER_HIDE = 'H',      // blank the picture, and any later one, until HELPER_SHOW; again on every frame, see HELPER_LEASE_MS
    HELPER_SHOW = 'S',
};
typedef struct { int32_t err; } HelperReply;   // 0, or an errno; EPERM: the program lacks its right (setcap)

typedef struct
{
    uint32_t serial;        // goes up with every picture; odd while one is being written
    uint32_t hidden, fb;    // fb is blank right now and px is what belongs in it
    int32_t w, h;           // of the buffer
    int32_t x0, y0, x1, y1; // the visible part (x1, y1 past the end); empty if the picture is fully transparent
    uint32_t px[HELPER_MAX * HELPER_MAX];   // w x h, premultiplied ARGB
} HelperShared;
