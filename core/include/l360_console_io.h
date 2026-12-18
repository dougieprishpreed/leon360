// leon360: the console's controller mapping and sound resampling, shared by the Xbox 360 build (console/xsdk/main.cpp)
// and the test host (host/main.cpp), so a host run drives the game and records its sound through the same code.
#ifndef L360_CONSOLE_IO_H
#define L360_CONSOLE_IO_H

#include "re4_core.h"

#include <stdint.h>
#include <string.h>

// An Xbox 360 controller's state, the buttons as XInput's (xsdk kernel.h INPUT_GAMEPAD).
struct L360Gamepad {
    uint16_t buttons;
    uint8_t leftTrigger, rightTrigger;
    int16_t lx, ly, rx, ry;
};

enum {
    L360_PAD_UP = 0x0001,
    L360_PAD_DOWN = 0x0002,
    L360_PAD_LEFT = 0x0004,
    L360_PAD_RIGHT = 0x0008,
    L360_PAD_START = 0x0010,
    L360_PAD_BACK = 0x0020,
    L360_PAD_LS = 0x0040,  // the left stick pressed in
    L360_PAD_RS = 0x0080,  // the right stick pressed in
    L360_PAD_LB = 0x0100,
    L360_PAD_RB = 0x0200,
    L360_PAD_A = 0x1000,
    L360_PAD_B = 0x2000,
    L360_PAD_X = 0x4000,
    L360_PAD_Y = 0x8000,
};

inline int8_t l360_stick(int v, int full)
{
    const int s = v * full / 32767;
    return (int8_t) (s < -127 ? -127 : s > 127 ? 127 : s);
}

// The Xbox 360 controller as the GameCube's (re4_core.h's bits): A B X Y, Start and the D-pad in their places; the
// triggers L and R (analog, and their click past half way); the left bumper the L button, the right bumper and Back
// the Z button; the sticks at the GameCube's raw scale (the game clamps them itself: dead zones, octagon).
inline void l360_map_gamepad(const L360Gamepad& g, Re4CorePad* pad)
{
    memset(pad, 0, sizeof *pad);
    uint16_t b = 0;
    if (g.buttons & L360_PAD_LEFT) b |= 0x0001;
    if (g.buttons & L360_PAD_RIGHT) b |= 0x0002;
    if (g.buttons & L360_PAD_DOWN) b |= 0x0004;
    if (g.buttons & L360_PAD_UP) b |= 0x0008;
    if (g.buttons & (L360_PAD_RB | L360_PAD_BACK)) b |= 0x0010;  // Z
    if (g.rightTrigger > 128) b |= 0x0020;                     // R
    if (g.leftTrigger > 128 || (g.buttons & L360_PAD_LB)) b |= 0x0040;  // L
    if (g.buttons & L360_PAD_A) b |= 0x0100;
    if (g.buttons & L360_PAD_B) b |= 0x0200;
    if (g.buttons & L360_PAD_X) b |= 0x0400;
    if (g.buttons & L360_PAD_Y) b |= 0x0800;
    if (g.buttons & L360_PAD_START) b |= 0x1000;
    pad->buttons = b;
    pad->stickX = l360_stick(g.lx, 100);
    pad->stickY = l360_stick(g.ly, 100);
    pad->substickX = l360_stick(g.rx, 90);
    pad->substickY = l360_stick(g.ry, 90);
    pad->triggerL = (g.buttons & L360_PAD_LB) ? 255 : g.leftTrigger;
    pad->triggerR = g.rightTrigger;
}

// The core's 32 kHz stereo (re4_core_audio) as 48 kHz: linear, three out for two in. Each call reads what the next
// `n` output samples need and leaves the rest for the next call.
struct L360Resampler {
    enum { kMaxOut = 256 };
    int16_t in[2 * (kMaxOut + 8)];  // the input not yet used up, from in[0]
    int have;                       // stereo frames in `in`
    double phase;                   // where the next output sample lies in `in`

    void reset()
    {
        have = 0;
        phase = 0.0;
    }
    // n <= kMaxOut output samples into left[] and right[], -1..1; returns how many input frames came from the game
    int run(float* left, float* right, int n)
    {
        const double step = 32000.0 / 48000.0;
        int fromGame = 0;
        const int need = (int) (phase + (n - 1) * step) + 2;
        if (need > have) {
            fromGame = re4_core_audio(in + 2 * have, need - have);
            have = need;
        }
        double at = phase;
        for (int i = 0; i < n; i++, at += step) {
            const int k = (int) at;
            const float f = (float) (at - k);
            const float l0 = in[2 * k], l1 = in[2 * k + 2], r0 = in[2 * k + 1], r1 = in[2 * k + 3];
            left[i] = (l0 + (l1 - l0) * f) * (1.0f / 32768.0f);
            right[i] = (r0 + (r1 - r0) * f) * (1.0f / 32768.0f);
        }
        const int used = (int) at;
        memmove(in, in + 2 * used, (size_t) (have - used) * 2 * sizeof(int16_t));
        have -= used;
        phase = at - used;
        return fromGame;
    }
};

#endif
