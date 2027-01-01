// The pixels of "x11tool cursor pattern": premultiplied, with a transparent edge of 3 on the left and 2 at the top.
#define P_A(x, y) ((x) < 3 || (y) < 2 ? 0u : 40u + (x) * 5u)
#define PATTERN(x, y) (P_A(x, y) << 24 | P_A(x, y) * ((y) * 8u) / 255 << 16 | P_A(x, y) * ((x) * 6u) / 255 << 8 | P_A(x, y) * (255u - (y) * 8u) / 255)
