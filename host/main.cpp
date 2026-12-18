// leon360 test host: the game core as a big-endian 32-bit PowerPC Linux program, run under qemu-ppc.
//
//   qemu-ppc leon360_host [--data DIR] [--frames N]
//
// No picture (RE4_GX_DUMP=DIR dumps the GX chunks, CubeEvil4's core_api.cpp).
// Sound goes to a WAV when L360_AUDIO_OUT names one: 48 kHz, made by the console's resampler (l360_console_io.h).
// The controller: L360_PAD, a script of an Xbox 360 controller that goes through the console's mapping
// (l360_map_gamepad) to re4_core_pad, as the console's controller thread does; L360_PAD_FREE a second script that
// starts once the player is free in a room (the room's main loop, no HUD-less screen, for 300 frames: the state
// trace's measure, the opening event and the radio call follow each other within a few frames). L360_PAD stops when
// the first room after the boot room loads (as CubeEvil4's RE4_PAD_UNTIL_ROOM: Start in a room opens the game's
// menu), so the opening events end on their own. Without
// L360_PAD, CubeEvil4's RE4_PAD_SCRIPT (pad.cpp). Script entries: NAME@FROM-TO[/PERIOD], the frames of the game (of
// the free run for L360_PAD_FREE): without a period held from FROM to TO, with one tapped for 3 frames each period
// (as CubeEvil4's scripts); NAME one of A B X Y START BACK LB RB UP DOWN
// LEFT RIGHT LT RT, or a stick at full tilt: LX+ LX- LY+ LY- RX+ RX- RY+ RY-.
// While free, the room and the camera's position are logged every second ("host: free ..."): a camera that moves
// while the stick is held shows the player walking. L360_STOP_AFTER_FREE=N ends the run N frames after free.
// The log goes to stderr and to L360_LOG when set. It checks the big-endian path of the game before the console.
// L360_GX_CHECK=1 (with RE4_GX_DRAIN=1) checks the vertices the GX decoder makes, as the console's renderer would get
// them: positions finite, normals' lengths, and how far apart a mesh's neighbouring vertices lie against its size (the
// byte order of a vertex array wrong scatters them: "step against their box" 0.36 instead of 0.10). With
// L360_GX_VERIFY=1 the decoder also checks its fast converters against CubeEvil4's (patches/port/0005).
// l360_profile_mark: an empty function called when the player is free (0) and at L360_STOP_AFTER_FREE (1), where
// tools/profile's QEMU plugin takes its counts.
#include "l360_console_io.h"
#include "leon360_modules.h"
#include "re4_core.h"
#include "re4_gx_frame.h"
#include "re4_runtime.h"

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

extern "C" void re4_vi_vsync(long long ns);
extern "C" void re4_add_frame_hook(void (*hook)(unsigned));

static long long monoNs()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long) ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void sleepUntil(long long ns)
{
    timespec ts = {(time_t) (ns / 1000000000LL), (long) (ns % 1000000000LL)};
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, 0);
}

static void* displayThread(void*)
{
    const double period = 1e9 * 1001.0 / 60000.0;  // 59.94 Hz
    const long long t0 = monoNs();
    for (long long k = 1;; k++) {
        const long long at = t0 + (long long) (k * period);
        sleepUntil(at);
        re4_vi_vsync(at);
    }
    return 0;
}

static FILE* gWav;
static unsigned gWavFrames;

static void wavHeader()
{
    const unsigned bytes = gWavFrames * 4, riff = 36 + bytes, fmt = 16, rate = 32000, byteRate = 128000;
    const unsigned short pcm = 1, channels = 2, align = 4, bits = 16;
    // little-endian fields, written byte by byte (the host is big-endian)
    auto le32 = [](unsigned v) { for (int i = 0; i < 4; i++) fputc((v >> (8 * i)) & 0xFF, gWav); };
    auto le16 = [](unsigned v) { for (int i = 0; i < 2; i++) fputc((v >> (8 * i)) & 0xFF, gWav); };
    fseek(gWav, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, gWav);
    le32(riff);
    fwrite("WAVEfmt ", 1, 8, gWav);
    le32(fmt);
    le16(pcm);
    le16(channels);
    le32(rate);
    le32(byteRate);
    le16(align);
    le16(bits);
    fwrite("data", 1, 4, gWav);
    le32(bytes);
    fseek(gWav, 0, SEEK_END);
    fflush(gWav);
}

// the console's sound thread without the console: 256 samples at 48 kHz at a time, from L360Resampler
static void* audioThread(void*)
{
    enum { kFrames = L360Resampler::kMaxOut };
    static L360Resampler resampler;
    static float left[kFrames], right[kFrames];
    static unsigned char le[kFrames * 4];
    resampler.reset();
    const double period = kFrames * 1e9 / 48000.0;
    const long long t0 = monoNs();
    double sum = 0.0;
    float peak = 0.0f;
    unsigned fromGame = 0;
    for (long long k = 1;; k++) {
        sleepUntil(t0 + (long long) (k * period));
        fromGame += (unsigned) resampler.run(left, right, kFrames);
        for (int i = 0; i < kFrames; i++) {
            const float v[2] = {left[i], right[i]};
            for (int c = 0; c < 2; c++) {
                const float a = v[c] < 0 ? -v[c] : v[c];
                peak = a > peak ? a : peak;
                sum += (double) v[c] * v[c];
                int q = (int) (v[c] * 32767.0f);
                q = q < -32768 ? -32768 : q > 32767 ? 32767 : q;
                le[4 * i + 2 * c] = (unsigned char) (q & 0xFF);
                le[4 * i + 2 * c + 1] = (unsigned char) ((unsigned) q >> 8);
            }
        }
        fwrite(le, sizeof le, 1, gWav);
        gWavFrames += kFrames;
        if (k % 1875 == 0) {  // every 10 s
            wavHeader();
            re4_log("host: sound, the last 10 s: peak %.3f, rms %.4f, %u frames from the game", peak,
                    __builtin_sqrt(sum / (2.0 * kFrames * 1875)), fromGame);
            sum = 0.0;
            peak = 0.0f;
            fromGame = 0;
        }
    }
    return 0;
}

// ------------------------------------------------------------------------------------------------ the controller
struct PadEntry {
    uint16_t button;  // L360_PAD_*, or 0 for a trigger or stick
    char axis;        // 'l' 'r' the triggers; 'x' 'y' 'X' 'Y' the left (lower case) and right sticks
    int sign;
    unsigned from, to, period;
};
static PadEntry gPad[64], gPadFree[64];
static int gPadN, gPadFreeN;
static volatile long gFreeFrame = -1;  // the game's frame at which the player was found free
static unsigned gStopAfterFree;

static int parsePad(const char* text, PadEntry* out, int max)
{
    static const struct {
        const char* name;
        uint16_t button;
        char axis;
        int sign;
    } kNames[] = {{"A", L360_PAD_A, 0, 0},         {"B", L360_PAD_B, 0, 0},       {"X", L360_PAD_X, 0, 0},
                  {"Y", L360_PAD_Y, 0, 0},         {"START", L360_PAD_START, 0, 0}, {"BACK", L360_PAD_BACK, 0, 0},
                  {"LB", L360_PAD_LB, 0, 0},       {"RB", L360_PAD_RB, 0, 0},     {"UP", L360_PAD_UP, 0, 0},
                  {"DOWN", L360_PAD_DOWN, 0, 0},   {"LEFT", L360_PAD_LEFT, 0, 0}, {"RIGHT", L360_PAD_RIGHT, 0, 0},
                  {"LT", 0, 'l', 1},               {"RT", 0, 'r', 1},             {"LX+", 0, 'x', 1},
                  {"LX-", 0, 'x', -1},             {"LY+", 0, 'y', 1},            {"LY-", 0, 'y', -1},
                  {"RX+", 0, 'X', 1},              {"RX-", 0, 'X', -1},           {"RY+", 0, 'Y', 1},
                  {"RY-", 0, 'Y', -1}};
    int n = 0;
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", text);
    for (char* tok = strtok(buf, " "); tok && n < max; tok = strtok(0, " ")) {
        char* at = strchr(tok, '@');
        if (!at) {
            continue;
        }
        *at = 0;
        PadEntry e = {};
        bool known = false;
        for (const auto& k : kNames) {
            if (strcmp(tok, k.name) == 0) {
                e.button = k.button;
                e.axis = k.axis;
                e.sign = k.sign;
                known = true;
            }
        }
        if (!known) {
            re4_log("host: unknown controller input \"%s\"", tok);
            continue;
        }
        e.from = (unsigned) strtoul(at + 1, &at, 10);
        e.to = *at == '-' ? (unsigned) strtoul(at + 1, &at, 10) : e.from + 5;
        e.period = *at == '/' ? (unsigned) strtoul(at + 1, &at, 10) : 0;
        out[n++] = e;
    }
    return n;
}

static void applyPad(const PadEntry* entries, int n, unsigned frame, L360Gamepad* g)
{
    for (int i = 0; i < n; i++) {
        const PadEntry& e = entries[i];
        if (frame < e.from || frame > e.to || (e.period && (frame - e.from) % e.period >= (e.period < 6 ? e.period : 3))) {
            continue;
        }
        g->buttons |= e.button;
        const int16_t tilt = (int16_t) (e.sign > 0 ? 32767 : -32767);
        switch (e.axis) {
        case 'l': g->leftTrigger = 255; break;
        case 'r': g->rightTrigger = 255; break;
        case 'x': g->lx = tilt; break;
        case 'y': g->ly = tilt; break;
        case 'X': g->rx = tilt; break;
        case 'Y': g->ry = tilt; break;
        default: break;
        }
    }
}

// the player free in a room, read on the game's thread every 15 frames (re4_bridge_capture, what the core's
// snapshots hold): the room's main loop (Rno0 3) without a HUD-less screen (a cutscene, a menu, a movie:
// RE4_CORE_SCREEN_NOHUD) for 300 frames; then the room and the camera every second
static Re4CoreSnapshot gSnap;
static unsigned gFreeSince, gLastLog;
static bool gWasFree;
static unsigned gLastRoom = 0xFFFFFFFFu;
static volatile bool gWayInDone;  // the first room after the boot room loaded: L360_PAD ends

extern "C" void l360_profile_mark(unsigned what);

static void watchFrame(unsigned frame)
{
    if (frame % 15 != 0) {
        return;
    }
    re4_bridge_capture(&gSnap);
    const bool free = gSnap.rno[0] == 3 && !(gSnap.screen & RE4_CORE_SCREEN_NOHUD);
    const unsigned room = gSnap.room;
    if (room != gLastRoom) {
        re4_log("host: room r%03x at frame %u (step %u, %s)", room, frame, (unsigned) gSnap.rno[0],
                free ? "free" : "not free");
        if (gLastRoom != 0xFFFFFFFFu && !gWayInDone) {
            gWayInDone = true;
            re4_log("host: the first room after the boot room: L360_PAD ends at frame %u", frame);
        }
        gLastRoom = room;
    }
    if (!free) {
        gWasFree = false;
        return;
    }
    if (!gWasFree) {
        gWasFree = true;
        gFreeSince = frame;
    }
    if (gFreeFrame < 0 && frame - gFreeSince >= 300) {
        gFreeFrame = (long) frame;
        re4_log("host: the player is free in room r%03x at frame %u", room, frame);
        l360_profile_mark(0);
    }
    if (gFreeFrame >= 0 && frame - gLastLog >= 30) {
        gLastLog = frame;
        re4_log("host: free +%ld: room r%03x, camera %s (%.1f, %.1f, %.1f), %u models", (long) frame - gFreeFrame,
                room, gSnap.cameraValid ? "at" : "unknown", gSnap.cameraEye[0], gSnap.cameraEye[1],
                gSnap.cameraEye[2], (unsigned) gSnap.nModels);
    }
}

// tools/profile/tbprof.c (mark=): each call writes a snapshot of the instruction counts. Called when the player is
// found free (snapshot 0) and when L360_STOP_AFTER_FREE ends the run (snapshot 1): their difference is the play.
extern "C" __attribute__((noinline)) void l360_profile_mark(unsigned what)
{
    __asm__ __volatile__("" : : "r"(what) : "memory");
}

static void crashHandler(int sig, siginfo_t* si, void* context)
{
    ucontext_t* uc = (ucontext_t*) context;
    unsigned long nip = 0, lr = 0, r1 = 0;
#if defined(__powerpc__)
    nip = uc->uc_mcontext.uc_regs->gregs[32];
    lr = uc->uc_mcontext.uc_regs->gregs[36];
    r1 = uc->uc_mcontext.uc_regs->gregs[1];
#endif
    char text[200];
    int n = snprintf(text, sizeof(text), "leon360 host: signal %d at address %p, nip 0x%08lx lr 0x%08lx r1 0x%08lx\n",
                     sig, si->si_addr, nip, lr, r1);
    write(2, text, n);
    re4_log("leon360 host: signal %d at address %p, nip 0x%08lx lr 0x%08lx r1 0x%08lx", sig, si->si_addr, nip, lr,
            r1);
    _exit(128 + sig);
}

static unsigned gStopFrame;
// L360_PROFILE_AT="a,b,...": l360_profile_mark(2, 3, ...) at those frames (a window that is not play, such as a movie)
static unsigned gProfileAt[8];
static unsigned gProfileAtN, gProfileNext;

// L360_GX_CHECK=1: the GX chunks are taken as the console's renderer takes them (the decoder records every picture,
// converting its vertices), and what it decoded is checked: the normals of the draws that have them unit length (the
// game's are; a misread byte order gives anything), positions and the XF words (matrices, lights) finite and below
// 1e7. A line every 300 pictures: "host: GX check ...".
static bool gGxCheck;
static unsigned gGxPictures;
static double gNrm, gNrmUnit, gPos, gPosOk, gXf, gXfOk, gDraws, gVertices;
// the meshes' coherence: in a draw of 32 vertices or more, the mean step from one vertex to the next against the
// diagonal of its box (a mesh's neighbours are close; misread 16-bit positions scatter over the box)
static double gMeshes, gCoherent, gStepRatio;
static double gLen[7];  // normals' lengths: < 0.1, < 0.5, < 0.9, < 1.1, < 1.5, < 2.5, more

static bool plausible(float v)
{
    return v == v && v < 1e7f && v > -1e7f;
}

// L360_GX_HASHES=file (with L360_GX_CHECK=1): a line per chunk taken, its sequence, flags and a hash of its ops,
// vertices, indices and blob, so two runs (RE4_VI_FAST=1: no clock in the game's pace) can be compared chunk for chunk:
// the GX decoder on the game's thread against its own thread (patches/port/0009)
static FILE* gGxHashes;

static uint64_t fnvBytes(uint64_t h, const void* data, size_t n)
{
    const uint8_t* p = (const uint8_t*) data;
    for (size_t i = 0; i < n; i++) {
        h = (h ^ p[i]) * 1099511628211ull;
    }
    return h;
}

static void hashChunk(const Re4GxChunk* c)
{
    uint64_t h = 1469598103934665603ull;
    h = fnvBytes(h, c->ops, (size_t) c->opWords * 4);
    h = fnvBytes(h, c->vertices, c->vertexBytes);
    h = fnvBytes(h, c->indices, (size_t) c->indexCount * 2);
    h = fnvBytes(h, c->blob, c->blobBytes);
    fprintf(gGxHashes, "%u %08x %u %u %u %016llx\n", (unsigned) c->sequence, (unsigned) c->flags,
            (unsigned) c->opWords, (unsigned) c->vertexBytes, (unsigned) c->blobBytes, (unsigned long long) h);
}

static void checkChunk(const Re4GxChunk* c)
{
    if (gGxHashes) {
        hashChunk(c);
    }
    const uint32_t* w = c->ops;
    const uint32_t* end = c->ops + c->opWords;
    while (w < end) {
        const uint32_t op = *w & 0xFF, n = *w >> 8;
        const uint32_t* p = w + 1;
        w = p + n;
        if (op == RE4_GX_OP_DRAW && n * 4 >= sizeof(Re4GxDraw)) {
            Re4GxDraw d;
            memcpy(&d, p, sizeof d);
            gDraws++;
            gVertices += d.vertexCount;
            const uint8_t* v = c->vertices + d.vertexOffset;
            if (d.vertexCount >= 32 && d.vertexOffset + d.vertexCount * d.stride <= c->vertexBytes) {
                float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f}, last[3] = {0, 0, 0};
                double steps = 0;
                for (uint32_t i = 0; i < d.vertexCount; i++) {
                    float q[3];
                    memcpy(q, v + i * d.stride, 12);
                    for (int k = 0; k < 3; k++) {
                        lo[k] = q[k] < lo[k] ? q[k] : lo[k];
                        hi[k] = q[k] > hi[k] ? q[k] : hi[k];
                    }
                    if (i) {
                        const double dx = q[0] - last[0], dy = q[1] - last[1], dz = q[2] - last[2];
                        steps += __builtin_sqrt(dx * dx + dy * dy + dz * dz);
                    }
                    memcpy(last, q, 12);
                }
                const double dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
                const double diag = __builtin_sqrt(dx * dx + dy * dy + dz * dz);
                if (diag > 0) {
                    const double ratio = steps / (d.vertexCount - 1) / diag;
                    gMeshes++;
                    gStepRatio += ratio;
                    gCoherent += ratio < 0.2;
                }
            }
            for (uint32_t i = 0; i < d.vertexCount && d.vertexOffset + (i + 1) * d.stride <= c->vertexBytes; i++) {
                float f[6];
                memcpy(f, v + i * d.stride, (d.layout & RE4_GX_V_NORMAL) ? 24 : 12);
                gPos++;
                gPosOk += plausible(f[0]) && plausible(f[1]) && plausible(f[2]);
                if (d.layout & RE4_GX_V_NORMAL) {
                    const float len2 = f[3] * f[3] + f[4] * f[4] + f[5] * f[5];
                    gNrm++;
                    gNrmUnit += len2 > 0.64f && len2 < 1.44f;
                    const float len = __builtin_sqrtf(len2);
                    gLen[len < 0.1f ? 0 : len < 0.5f ? 1 : len < 0.9f ? 2 : len < 1.1f ? 3 : len < 1.5f ? 4
                         : len < 2.5f ? 5 : 6]++;
                }
            }
        } else if (op == RE4_GX_OP_XF && n >= 2 && p[0] < 0x0800) {
            for (uint32_t i = 1; i < n; i++) {
                float f;
                memcpy(&f, &p[i], 4);
                gXf++;
                gXfOk += plausible(f);
            }
        }
    }
    if (++gGxPictures % 300 == 0) {
        re4_log("host: GX check, %u pictures: %.0f draws and %.0f vertices each; normals unit length %.1f %% (%.0f), "
                "positions plausible %.1f %%, XF memory words plausible %.1f %% (%.0f)",
                gGxPictures, gDraws / 300, gVertices / 300, gNrm ? 100 * gNrmUnit / gNrm : 0, gNrm,
                gPos ? 100 * gPosOk / gPos : 0, gXf ? 100 * gXfOk / gXf : 0, gXf);
        re4_log("host: GX check: meshes of 32+ vertices %.0f, their step against their box %.3f on average, %.1f %% "
                "under 0.2; normals' lengths <0.1 %.0f, <0.5 %.0f, <0.9 %.0f, <1.1 %.0f, <1.5 %.0f, <2.5 %.0f, more %.0f",
                gMeshes, gMeshes ? gStepRatio / gMeshes : 0, gMeshes ? 100 * gCoherent / gMeshes : 0, gLen[0], gLen[1],
                gLen[2], gLen[3], gLen[4], gLen[5], gLen[6]);
        gNrm = gNrmUnit = gPos = gPosOk = gXf = gXfOk = gDraws = gVertices = 0;
        gMeshes = gCoherent = gStepRatio = 0;
        memset(gLen, 0, sizeof gLen);
    }
}

static void frameHook(unsigned frame)
{
    if (gGxCheck) {
        while (const Re4GxChunk* c = re4_core_gx_acquire()) {
            checkChunk(c);
            re4_core_gx_release(c);
        }
    }
    watchFrame(frame);
    if (gPadN || gPadFreeN) {
        L360Gamepad g;
        memset(&g, 0, sizeof g);
        const long freeAt = gFreeFrame;
        if (freeAt < 0) {
            if (!gWayInDone) {
                applyPad(gPad, gPadN, frame, &g);  // the way in, until the first room
            }
        } else {
            applyPad(gPadFree, gPadFreeN, frame - (unsigned) freeAt, &g);
        }
        Re4CorePad pad;
        l360_map_gamepad(g, &pad);
        re4_core_pad(&pad);
    }
    if (gStopAfterFree && gFreeFrame >= 0 && frame >= (unsigned) gFreeFrame + gStopAfterFree) {
        re4_log("leon360 host: %u frames after the player was free, stopping", gStopAfterFree);
        l360_profile_mark(1);
        if (gWav) {
            wavHeader();
        }
        _exit(0);
    }
    if (gProfileNext < gProfileAtN && frame >= gProfileAt[gProfileNext]) {
        re4_log("leon360 host: profile mark %u at frame %u", gProfileNext + 2, frame);
        l360_profile_mark(gProfileNext + 2);
        gProfileNext++;
    }
    if (gStopFrame && frame >= gStopFrame) {
        re4_log("leon360 host: %u frames, stopping", frame);
        if (gWav) {
            wavHeader();
        }
        _exit(0);
    }
}

int main(int argc, char** argv)
{
    const char* data = "data";
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--data") == 0 && i + 1 < argc) {
            data = argv[++i];
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            gStopFrame = (unsigned) strtoul(argv[++i], 0, 10);
        }
    }
    if (const char* log = getenv("L360_LOG")) {
        re4_log_file(log);
    }
    re4_set_data_dir(data);
    struct sigaction crash;
    memset(&crash, 0, sizeof(crash));
    crash.sa_sigaction = crashHandler;
    crash.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &crash, 0);
    sigaction(SIGBUS, &crash, 0);
    sigaction(SIGILL, &crash, 0);
    sigaction(SIGFPE, &crash, 0);
    sigaction(SIGABRT, &crash, 0);
    l360_modules_init();
    if (const char* pad = getenv("L360_PAD")) {
        gPadN = parsePad(pad, gPad, 64);
        if (const char* free = getenv("L360_PAD_FREE")) {
            gPadFreeN = parsePad(free, gPadFree, 64);
        }
        re4_log("host: the controller from L360_PAD (%d entries, %d once free), through re4_core_pad", gPadN,
                gPadFreeN);
    }
    if (const char* stop = getenv("L360_STOP_AFTER_FREE")) {
        gStopAfterFree = (unsigned) strtoul(stop, 0, 10);
    }
    if (const char* at = getenv("L360_PROFILE_AT")) {
        for (char* e = (char*) at; *at && gProfileAtN < 8; at = *e ? e + 1 : e) {
            gProfileAt[gProfileAtN++] = (unsigned) strtoul(at, &e, 10);
        }
    }
    if (const char* check = getenv("L360_GX_CHECK")) {
        gGxCheck = *check == '1';
    }
    if (const char* hashes = getenv("L360_GX_HASHES")) {
        gGxHashes = gGxCheck && *hashes ? fopen(hashes, "w") : 0;
        if (gGxHashes) {
            setvbuf(gGxHashes, 0, _IOLBF, 0);  // the run ends in _exit
        }
    }
    re4_add_frame_hook(frameHook);
    pthread_t t;
    pthread_create(&t, 0, displayThread, 0);
    if (const char* out = getenv("L360_AUDIO_OUT")) {
        if ((gWav = fopen(out, "wb")) != 0) {
            static const char header[44] = {0};
            fwrite(header, 1, sizeof header, gWav);
            pthread_create(&t, 0, audioThread, 0);
        }
    }
    re4_log("leon360 host: starting re4_game_main (data %s)", data);
    int ret = re4_os_run(re4_game_main);
    re4_log("leon360 host: re4_game_main returned %d", ret);
    _exit(ret);
}
