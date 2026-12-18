// leon360 on the Xbox 360 (xSDK): the console host. The game core (CubeEvil4's runtime with the decompiled game,
// tools/build.py --profile xsdk) runs on a thread of its own; this file starts it and gives it what the console has.
//
//   game:\default.xex
//   game:\<any name>.iso   the player's disc 1, a plain GameCube image (dvd.cpp finds it by its header)
//   game:\leon360.log      the core's log, replaced at each start
//   game:\leon360.env      optional: KEY=VALUE lines set before the core starts (CubeEvil4's RE4_* switches)
//   game:\memcard\         the memory card (CubeEvil4's memcard.cpp)
//   default.log            the SDK's own log: a fault's report
//
//   game:\shaders\        vulkan4xenon's compiled shaders (the first time a shader is used it is compiled here)
//
// The threads, by hardware thread (Xenon: three cores of two): 0 this one, 1 the log and the video clock, 2 the game,
// 4 the picture (core/render/l360_render.cpp), 5 the sound and the controller.
//
// The log is kept in memory and written when the game waits (no frame for 150 ms), at 512 KB, every 30 s at most, at
// a fault and at the end: the USB drive serves the disc image too, one request at a time.
#include "l360_console_io.h"
#include "leon360_modules.h"
#include "re4_runtime.h"

#include "re4_core.h"

#include <xsdk/audio.h>
#include <xsdk/kernel.h>
#include <xsdk/log.h>
#include <xsdk/thread.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <atomic>

#ifndef L360_COMMIT
#define L360_COMMIT "unknown"
#endif

extern "C" void re4_vi_vsync(long long ns);
extern "C" void re4_add_frame_hook(void (*hook)(unsigned));
extern "C" int l360_log_write(int fd, const char* text, int length);
extern "C" int l360_render_start(void);
extern "C" void l360_capture_request(void);  // l360_render.cpp: the next picture kept for checking
extern "C" unsigned re4_core_room(void);  // core_bridge.cpp, patches/port/0005
extern "C" void re4_state_trace_reconfigure(void);  // state_trace.cpp: its switches read again

namespace {

const char* const kLog = "game:/leon360.log";

long long monoNs()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long) ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

void sleepNs(long long ns)
{
    if (ns <= 0) {
        return;
    }
    timespec ts = {(time_t) (ns / 1000000000LL), (long) (ns % 1000000000LL)};
    nanosleep(&ts, 0);
}

// ------------------------------------------------------------------------------------------------ the log
// CubeEvil4's log.cpp formats each line and hands it here (patches/port/0003) instead of writing it to the file.
// The lines collect in one buffer while the log thread writes the other: no thread that logs ever waits for the USB
// drive (boot test 6: a line written at once took some 25 ms, so the start's lines alone took seconds, and a load
// that logged waited for each write of the log thread, which held the lock through the write and its fsync).
const size_t kLogRing = 1u << 20;
char gRingA[kLogRing], gRingB[kLogRing];
char* gRing = gRingA;  // the lines being collected (the other buffer: the log thread's, being written)
size_t gRingUsed;
int gRingFd = -1;
pthread_mutex_t gRingLock = PTHREAD_MUTEX_INITIALIZER;
volatile bool gLogThreadUp;
volatile unsigned gFrame;
volatile long long gFrameNs;
volatile bool gGameStarted;
unsigned gDropped;
// the game's room at its last frame (frameHook), for the render thread's shader caches (l360_game_room)
std::atomic<unsigned> gRoom(~0u);

void writeAll(int fd, const char* p, size_t n)
{
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w <= 0) {
            return;
        }
        p += w;
        n -= (size_t) w;
    }
}

// the lines held so far, to the drive (gRingLock held: only when the log's file changes, which is at its start)
void flushLocked()
{
    if (gRingFd >= 0 && gRingUsed > 0) {
        writeAll(gRingFd, gRing, gRingUsed);
        fsync(gRingFd);
    }
    gRingUsed = 0;
}

// the log thread's write: the lines held so far, to the drive, the buffers swapped under gRingLock and the write
// without it (only this thread writes a swapped buffer, so the next swap finds the other one written)
void flushSwapped()
{
    pthread_mutex_lock(&gRingLock);
    char* const lines = gRing;
    const size_t used = gRingUsed;
    const int fd = gRingFd;
    gRing = lines == gRingA ? gRingB : gRingA;
    gRingUsed = 0;
    pthread_mutex_unlock(&gRingLock);
    if (fd >= 0 && used > 0) {
        writeAll(fd, lines, used);
        fsync(fd);
    }
}

// ------------------------------------------------------------------------------------------------ the memory gauge
// The title's free memory (MmQueryStatistics, 4 KB pages), read by the log thread every quarter second. Boot test 8
// froze on a load after the opening movie had filled the renderer with its frames: under kTightMb the GX decoder
// halves its texture budgets (l360_memory_tight, patch 0010), and the log has a line every 10 s and at each change of
// state.
const unsigned kTightMb = 48;
std::atomic<unsigned> gFreeMb(0);
std::atomic<int> gMemoryTight(0);

unsigned freeMemoryMb()
{
    MM_QUERY_STATISTICS_RESULT s;
    memset(&s, 0, sizeof s);
    s.size = sizeof s;
    if (!NT_SUCCESS(MmQueryStatistics(&s))) {
        return 0;
    }
    return (unsigned) ((unsigned long long) s.title.available_pages * 4096u >> 20);
}

}  // namespace

extern "C" int l360_memory_tight(void)
{
    return gMemoryTight.load(std::memory_order_relaxed);
}

namespace {

void* logThread(void*)
{
    xsdk_thread_move(1);
    long long last = monoNs();
    long long gaugeAt = 0, gaugeLogAt = 0;
    unsigned lowest = ~0u;
    gLogThreadUp = true;
    for (;;) {
        sleepNs(50 * 1000000LL);
        const long long now = monoNs();
        if (now - gaugeAt >= 250 * 1000000LL) {
            gaugeAt = now;
            const unsigned mb = freeMemoryMb();
            gFreeMb.store(mb);
            lowest = mb < lowest ? mb : lowest;
            const int tight = mb && mb < kTightMb ? 1 : 0;
            if (tight != gMemoryTight.load() || now - gaugeLogAt >= 10 * 1000000000LL) {
                re4_log("leon360: memory: %u MB free (the least in the last 10 s %u MB)%s", mb, lowest,
                        tight ? "; little left: the GX textures' budgets halved" : "");
                gaugeLogAt = now;
                lowest = ~0u;
                gMemoryTight.store(tight);
            }
        }
        pthread_mutex_lock(&gRingLock);
        const size_t used = gRingUsed;
        pthread_mutex_unlock(&gRingLock);
        // before the game's first frame every quarter second, while it waits or loads (no frame for 150 ms) every
        // second, during play every 30 s or at half a buffer: a start or load that stops still leaves its lines, and
        // a load's reads of the disc image (on the same drive) aren't cut into by a write every 50 ms
        const bool waiting = now - gFrameNs > 150 * 1000000LL;
        const long long every = gFrame == 0 ? 250 * 1000000LL : waiting ? 1000 * 1000000LL : 30 * 1000000000LL;
        if (used > 0 && (used >= (512u << 10) || now - last >= every)) {
            flushSwapped();
            last = now;
        }
    }
    return 0;
}

// ------------------------------------------------------------------------------------------------ faults
// As the user's other xSDK ports do (forever360, isaac360): RtlSetVectoredExceptionHandler (xboxkrnl ordinal 0x36D),
// given the handler as both arguments; the kernel calls it on the faulting thread with its first argument pointing
// to {record, context}: IAR at 0x08, LR at 0x0C, r0-r31 as doublewords from 0x18. Only faults of the title's own code
// are taken: a report to default.log, the core's held lines to leon360.log, and back to the dashboard. The build's
// leon360.map names the addresses.
volatile uint32_t gInFault;

uint32_t rd32(uint32_t a)
{
    return *(volatile const uint32_t*) (uintptr_t) a;
}

uint32_t gpr(uint32_t ctx, unsigned r)
{
    return rd32(ctx + 0x18 + 8 * r + 4);
}

bool faultCode(uint32_t code)
{
    switch (code) {
    case 0xC0000005u: case 0xC000001Du: case 0xC0000096u: case 0x80000002u: case 0x80000001u:
    case 0xC0000094u: case 0xC0000095u: case 0xC00000FDu: case 0xC0000025u: case 0xC0000026u:
        return true;
    default:
        return code >= 0xC000008Cu && code <= 0xC0000093u;  // floating point
    }
}

int32_t faultHandler(uint32_t first, uint32_t, uint32_t, uint32_t)
{
    const uint32_t rec = rd32(first), ctx = rd32(first + 4);
    const uint32_t code = rd32(rec), nparams = rd32(rec + 16);
    const uint32_t p0 = nparams > 0 ? rd32(rec + 20) : 0, p1 = nparams > 1 ? rd32(rec + 24) : 0;
    const uint32_t iar = rd32(ctx + 0x08), lr = rd32(ctx + 0x0C);
    if (!faultCode(code) || !(iar < 0x80000000u || iar >= 0x82000000u)) {
        return 0;  // the kernel's or XAM's own: searched on
    }
    if (__atomic_exchange_n(&gInFault, 1u, __ATOMIC_ACQUIRE)) {
        return 0;
    }
    xsdk_log_write("fault: code %08X at %08X, lr %08X; %s %08X; hardware thread %u, frame %u", (unsigned) code,
                   (unsigned) iar, (unsigned) lr, code == 0xC0000005u ? (p0 ? "a write to" : "a read of") : "parameter",
                   (unsigned) (nparams > 1 ? p1 : p0), (unsigned) xsdk_thread_hardware_thread(), gFrame);
    xsdk_log_write("fault: r1 %08X r3 %08X r4 %08X r5 %08X r6 %08X r7 %08X r8 %08X r9 %08X r10 %08X r11 %08X",
                   (unsigned) gpr(ctx, 1), (unsigned) gpr(ctx, 3), (unsigned) gpr(ctx, 4), (unsigned) gpr(ctx, 5),
                   (unsigned) gpr(ctx, 6), (unsigned) gpr(ctx, 7), (unsigned) gpr(ctx, 8), (unsigned) gpr(ctx, 9),
                   (unsigned) gpr(ctx, 10), (unsigned) gpr(ctx, 11));
    // the back chain (each stwu keeps the caller's frame at 0, its LR at 4 of the caller's frame)
    uint32_t frame = gpr(ctx, 1);
    for (int i = 0; i < 12 && frame >= 0x00070000u && frame < 0x7FFF0000u && !(frame & 3); ++i) {
        uint32_t next = rd32(frame);
        if (next <= frame || next - frame > 0x100000u || next >= 0x7FFF0000u) {
            break;
        }
        xsdk_log_write("fault: frame %08X returns to %08X", (unsigned) next, (unsigned) rd32(next + 4));
        frame = next;
    }
    // the core's held lines (no lock: the faulting thread may hold it)
    if (gRingFd >= 0 && gRingUsed > 0 && gRingUsed <= kLogRing) {
        writeAll(gRingFd, gRing, gRingUsed);
        fsync(gRingFd);
    }
    xsdk_log_write("fault: ending the title");
    xsdk_log_close();
    XamLoaderTerminateTitle();
    return 0;
}

void installFaultHandler()
{
    HANDLE kernel = 0;
    void* set = 0;
    const uint32_t err = XexGetModuleHandle("xboxkrnl.exe", &kernel);
    if (err != 0 || XexGetProcedureAddress(kernel, 0x36D, &set) < 0 || !set) {
        xsdk_log_write("fault: no RtlSetVectoredExceptionHandler (0x%08X): faults stay silent", (unsigned) err);
        return;
    }
    typedef uint32_t (*SetHandler)(uint32_t first, uint32_t handler);
    const uint32_t h = (uint32_t) (uintptr_t) faultHandler;
    ((SetHandler) set)(h, h);
}

// ------------------------------------------------------------------------------------------------ the game
// game:\leon360.env: KEY=VALUE lines (# starts a comment), for CubeEvil4's switches on the console
void readEnvironment()
{
    FILE* f = fopen("game:/leon360.env", "r");
    if (!f) {
        return;
    }
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char* end = line + strcspn(line, "\r\n");
        *end = 0;
        char* eq = strchr(line, '=');
        if (line[0] == '#' || !eq || eq == line) {
            continue;
        }
        *eq = 0;
        setenv(line, eq + 1, 1);
        re4_log("leon360: %s=%s (leon360.env)", line, eq + 1);
    }
    fclose(f);
}

void frameHook(unsigned frame)
{
    gFrame = frame;
    gFrameNs = monoNs();
    gRoom.store(re4_core_room(), std::memory_order_relaxed);
    if (frame % 1800 == 0 && frame > 0) {
        re4_log("leon360: frame %u", frame);
    }
}

// the GameCube's video interrupt at 59.94 Hz (no picture yet: a clock stands in for the display's). Above the other
// threads of its hardware thread (a vertex thread works there: l360_gx_worker_started), so each retrace is on time.
void* vsyncThread(void*)
{
    xsdk_thread_move(1);
    xsdk_thread_set_priority(XSDK_CURRENT_THREAD, 8, 0);
    const double period = 1e9 * 1001.0 / 60000.0;
    const long long t0 = monoNs();
    for (long long k = 1;; k++) {
        const long long at = t0 + (long long) (k * period);
        sleepNs(at - monoNs());
        re4_vi_vsync(at);
    }
    return 0;
}

// ------------------------------------------------------------------------------------------------ the sound
// The core's sound is 32 kHz stereo (re4_core_audio: it keeps about 60 ms ahead and follows the reader's clock, so
// reading at the console's rate is all the matching there is). xsdk's output takes frames of 256 samples of six
// channels at 48 kHz: the front pair from L360Resampler (l360_console_io.h, as the test host records it); the other
// four silent. A frame
// is made in a buffer of this thread and copied whole (the output's memory may be write-combined, where a stray
// unaligned 64-bit store would stop the console: xsdk-stdio-and-edram-traps).
void* soundThread(void*)
{
    xsdk_thread_move(5);
    // above the GX decoder's thread, which shares this hardware thread (l360_gx_decoder_started)
    xsdk_thread_set_priority(XSDK_CURRENT_THREAD, 6, 0);
    NTSTATUS status = xsdk_audio_open(0);
    if (status < 0) {
        re4_log("leon360: no sound: xsdk_audio_open 0x%08X", (unsigned) status);
        return 0;
    }
    const int kOut = XSDK_AUDIO_FRAME_SAMPLES;
    static L360Resampler resampler;
    static float out[XSDK_AUDIO_FRAME_FLOATS];
    resampler.reset();
    unsigned frames = 0;
    re4_log("leon360: sound out (48 kHz)");
    for (;;) {
        float* frame = 0;
        status = xsdk_audio_next_frame(200, &frame);
        if (status == STATUS_IO_TIMEOUT) {
            continue;
        }
        if (status < 0 || !frame) {
            re4_log("leon360: the sound stopped: 0x%08X", (unsigned) status);
            break;
        }
        resampler.run(out + XSDK_AUDIO_FRONT_LEFT * kOut, out + XSDK_AUDIO_FRONT_RIGHT * kOut, kOut);
        memcpy(frame, out, sizeof out);
        xsdk_audio_queue_frame();
        if (++frames % (48000 / 256 * 600) == 0) {
            XsdkAudioStats stats;
            xsdk_audio_stats(&stats);
            re4_log("leon360: sound: %u frames played, %u silent (the feeder late), fewest queued %u",
                    (unsigned) stats.played, (unsigned) stats.silent, (unsigned) stats.fewest_queued);
        }
    }
    return 0;
}

// ------------------------------------------------------------------------------------------------ the controller
// The first connected controller as the GameCube's controller 1, every 8 ms (re4_core_pad; the game's PADRead takes
// the newest), mapped by l360_map_gamepad (l360_console_io.h, which the test host drives too). Rumble while the game
// drives the motor.
void* controllerThread(void*)
{
    xsdk_thread_move(5);
    xsdk_thread_set_priority(XSDK_CURRENT_THREAD, 4, 0);
    int user = -1;
    bool motor = false;
    unsigned lastFrames = 0;
    long long framesMoved = 0;
    bool captureHeld = false;
    for (;;) {
        INPUT_STATE state;
        memset(&state, 0, sizeof state);
        bool connected = user >= 0 && XamInputGetState((uint32_t) user, 0, &state) == 0;
        if (!connected) {
            const int before = user;
            user = -1;
            for (int u = 0; u < 4 && user < 0; u++) {
                memset(&state, 0, sizeof state);
                if (XamInputGetState((uint32_t) u, 0, &state) == 0) {
                    user = u;
                }
            }
            connected = user >= 0;
            if (user != before) {
                re4_log(connected ? "leon360: controller %d" : "leon360: no controller%.0d", user + 1);
            }
        }
        Re4CorePad pad;
        memset(&pad, 0, sizeof pad);
        if (connected) {
            const INPUT_GAMEPAD& g = state.gamepad;
            L360Gamepad x;
            x.buttons = g.buttons;  // (XInput's bits, which L360_PAD_* are)
            x.leftTrigger = g.left_trigger;
            x.rightTrigger = g.right_trigger;
            x.lx = g.thumb_lx;
            x.ly = g.thumb_ly;
            x.rx = g.thumb_rx;
            x.ry = g.thumb_ry;
            l360_map_gamepad(x, &pad);
            // both sticks pressed in (buttons the GameCube's controller has no place for): the picture kept for
            // checking, as a GX dump and two shots in game:\shots (l360_render.cpp, l360_capture_request)
            const bool capture = (g.buttons & (L360_PAD_LS | L360_PAD_RS)) == (L360_PAD_LS | L360_PAD_RS);
            if (capture && !captureHeld) {
                l360_capture_request();
            }
            captureHeld = capture;
        }
        re4_core_pad(&pad);
        // the motor: on while the game has it on and its frames go on (a paused game stops it)
        const unsigned rumble = re4_core_rumble();
        const long long now = monoNs();
        if ((rumble >> 8) != lastFrames) {
            lastFrames = rumble >> 8;
            framesMoved = now;
        }
        const bool on = connected && (rumble & 1) && now - framesMoved < 200 * 1000000LL;
        if (on != motor && user >= 0) {
            INPUT_VIBRATION v;
            v.left_motor_speed = on ? 26000 : 0;
            v.right_motor_speed = on ? 20000 : 0;
            XamInputSetState((uint32_t) user, 0, &v);
            motor = on;
        }
        sleepNs(8 * 1000000LL);
    }
    return 0;
}

void* gameThread(void*)
{
    xsdk_thread_move(2);
    gGameStarted = true;
    const int ret = re4_os_run(re4_game_main);
    re4_log("leon360: re4_game_main returned %d", ret);
    return 0;
}

}  // namespace

// The room the game was in at its last frame (stage << 8 | room, ~0 before the first): l360_render.cpp's shader caches
// keep each room's programs and make them ahead of their first draw at the next visit.
extern "C" unsigned l360_game_room(void)
{
    return gRoom.load(std::memory_order_relaxed);
}

// The GX decoder's vertex threads (gx_decode.cpp; patches/port/0005): the console keeps a new thread on its creator's
// hardware thread, which for these is the game's, so each moves to one of its own: the first core's two (this file's
// main thread only waits there; the log and the video clock wake briefly), then the game core's second. The game
// thread hands them the vertices of its draws in batches and converts with them when it has to wait.
extern "C" void l360_gx_worker_started(int slot)
{
    static const uint32_t kHardwareThread[] = {0, 1, 3};
    const uint32_t hw = kHardwareThread[(unsigned) slot % 3];
    xsdk_thread_move(hw);
    re4_log("leon360: vertex thread %d on hardware thread %u", slot + 1, (unsigned) hw);
}

// The GX decoder's own thread (patches/port/0009, RE4_GX_DECODER_THREAD=1): the game queues its commands and this
// thread decodes them while the game runs its logic. Its place: L360_GX_DECODER_HW (0..5), by default 5, the third
// core's second thread beside the render thread (4); the sound and the controller there run above it.
extern "C" void l360_gx_decoder_started(void)
{
    const char* v = getenv("L360_GX_DECODER_HW");
    const uint32_t hw = v && *v >= '0' && *v <= '5' ? (uint32_t) (*v - '0') : 5u;
    xsdk_thread_move(hw);
    re4_log("leon360: the GX decoder's thread on hardware thread %u", (unsigned) hw);
}

// log.cpp's file writes (patches/port/0003): held until the log thread writes them (above). The few lines before
// the log thread runs are written at once.
extern "C" int l360_log_write(int fd, const char* text, int length)
{
    if (length <= 0) {
        return length;
    }
    pthread_mutex_lock(&gRingLock);
    if (fd != gRingFd) {
        flushLocked();
        gRingFd = fd;
    }
    if (!gLogThreadUp) {
        writeAll(fd, text, (size_t) length);
    } else if (gRingUsed + (size_t) length <= kLogRing) {
        memcpy(gRing + gRingUsed, text, (size_t) length);
        gRingUsed += (size_t) length;
    } else {
        gDropped++;  // the ring is full: dropped, never written during play
    }
    pthread_mutex_unlock(&gRingLock);
    return length;
}

int main()
{
    installFaultHandler();
    unlink(kLog);
    re4_log_file(kLog);
    re4_log("leon360 %s: Xbox 360 (xSDK), hardware thread %u; main memory at 0x%08X", L360_COMMIT,
            (unsigned) xsdk_thread_hardware_thread(), (unsigned) RE4_MEM1_ADDR);
    readEnvironment();
    // CubeEvil4's app defaults (core_mode.cpp CoreBridge_start): the debug build's own displays off (its process time
    // and pad meters at the picture's edges, which boot test 4 showed as a frame, its heap numbers and debug text:
    // state_trace.cpp), and New Game straight into the game, without the debug build's room menu (dolphin_os.cpp)
    setenv("RE4_DEBUG_HUD", "0", 0);
    setenv("RE4_ROOM_MENU", "0", 0);
    // two vertex threads, on the first core (l360_gx_worker_started); leon360.env may say otherwise
    setenv("RE4_GX_THREADS", "2", 0);
    // CubeEvil4's frame skip "as needed" (cpu_skip.cpp): while the player plays, a picture is left out once the game
    // is a whole frame behind, so the game keeps its speed when a frame runs late; and its line every 300 frames of
    // play (game frames and pictures a second, the time between pictures). RE4_CPU_SKIP=0 in leon360.env: off.
    setenv("RE4_CPU_SKIP", "2", 0);
    setenv("RE4_CPU_SKIP_STATS", "1", 0);
    // every EFB pass on the whole EFB (gx_vk.cpp BeginEfbArea), as dusklight-xenon's renderer begins every pass. Boot
    // test 4 drew most EFB passes on a part of the EFB and its 3D stayed black; vulkan4xenon took those passes (its
    // render areas path: a part is loaded, drawn and resolved alone), so this rules that path out. A part pass on a
    // framebuffer past eDRAM would be refused outright (vulkan4xenon docs/SUPPORT.md, "Render areas")
    setenv("RE4_GX_VK_PART", "0", 0);
    // CubeEvil4's gameplay autofocus off (runtime/dof.cpp: an app effect, "not a GameCube effect"; the game's own
    // depth of field stays): xost refuses its focus shader, so on the console it only cost the joints' scan every
    // frame and the failed set-up (four shaders compiled) at the first free frame (boot test 6)
    setenv("RE4_DOF_AUTOFOCUS", "0", 0);
    // CubeEvil4's mipmaps for the game's textures without (gx_core.cpp Upload, an app enhancement; the GameCube drew
    // them without) off: each cost ~1.1 ms of the render thread to make and its levels a CPU tiling at submit, and
    // boot test 7 made 4500 of them. RE4_GX_MAKE_MIPS=1 in leon360.env: on again
    setenv("RE4_GX_MAKE_MIPS", "0", 0);
    // the GX commands decoded on a thread of their own while the game runs its logic (patches/port/0009; boot test 7:
    // decoding in Render held the game at 25 frames a second); RE4_GX_DECODER_THREAD=0: on the game's thread again
    setenv("RE4_GX_DECODER_THREAD", "1", 0);
    // the core's switches read when its library loads (state_trace.cpp configure(): RE4_DEBUG_HUD among them) read
    // again, as CubeEvil4's re4_core_start does after the app sets them: boot test 5 still showed the debug meters
    re4_state_trace_reconfigure();
    re4_set_data_dir("game:");
    l360_modules_init();
    re4_add_frame_hook(frameHook);
    gFrameNs = monoNs();
    pthread_t t;
    pthread_create(&t, 0, logThread, 0);
    pthread_create(&t, 0, vsyncThread, 0);
    l360_render_start();
    pthread_create(&t, 0, soundThread, 0);
    pthread_create(&t, 0, controllerThread, 0);
    // the core on a thread with a large stack (its OS threads run on fibers with their own: stack_context.cpp)
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 4u << 20);
    pthread_t game;
    if (pthread_create(&game, &attr, gameThread, 0) != 0) {
        gameThread(0);
    } else {
        pthread_join(game, 0);
    }
    pthread_mutex_lock(&gRingLock);
    flushLocked();
    pthread_mutex_unlock(&gRingLock);
    xsdk_log_close();
    return 0;
}
