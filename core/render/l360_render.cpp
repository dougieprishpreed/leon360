// leon360: the picture on the Xbox 360. CubeEvil4's GX renderer (gx_gl.h; its Vulkan backend on vulkan4xenon with the
// changes of patches/port/0004) on a thread of its own: every chunk the core finishes (one game frame, re4_gx_frame.h)
// is drawn, and the game's display copy shown in a 4:3 box in the middle of the console's 1280 x 720 screen.
//
// A GX program's shaders cost three steps the first time: CubeEvil4 writes their GLSL and glslang makes SPIR-V of it,
// then vulkan4xenon has xost make Xenos microcode of that. Both results are kept on the USB: the microcode by
// vulkan4xenon in game:\shaders\xsc-..., the SPIR-V by CubeEvil4's Vulkan backend in game:\shaders\gx (vk-spirv.bin,
// its program cache), so a later run makes a program from the two files without glslang or xost. The backend also
// keeps the programs each room drew with (room-NNN.keys); at the next visit to a room, while the render thread waits
// for the game, Prewarm makes them a few milliseconds at a time, before their first draw.
#include "gx_gl.h"
#include "re4_core.h"
#include "re4_gx_frame.h"

#include <vulkan4xenon.h>
#include <xsdk/thread.h>

#include <pthread.h>
#include <stdint.h>
#include <sys/stat.h>
#include <time.h>

#include <string>

// the core's log (re4_runtime.h needs the game's headers, which this group is built without)
extern "C" void re4_log(const char* format, ...);
// the game's room at its last frame (console/xsdk/main.cpp)
extern "C" unsigned l360_game_room(void);

namespace {

// The renderer's "window": vulkan4xenon has one display, which gx_vk.cpp's xsdk swapchain takes (any pointer but null)
int gWindowToken;

long long nowNs()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long) ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

const int kScreenW = 1280, kScreenH = 720;
// the hardware thread of the render thread: the third core's first (the game runs on the second core's, console/xsdk)
const uint32_t kRenderHardwareThread = 4;
// the backend's program cache (SetProgramCache), beside vulkan4xenon's shader cache
const char* const kShaderFolder = "game:/shaders";
const char* const kProgramFolder = "game:/shaders/gx";
// Prewarm's time while the render thread waits for the game (CubeEvil4's core_mode.cpp: 4 ms a refresh)
const double kPrewarmMs = 4.0;

bool folderThere(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 || mkdir(path, 0777) == 0;
}

void* renderThread(void*)
{
    xsdk_thread_move(kRenderHardwareThread);
    v4x_set_shader_cache("game:/shaders");
    re4gx::GxRenderer gx(re4gx::GxApi::kVulkan);
    if (gx.Api() != re4gx::GxApi::kVulkan) {
        re4_log("leon360: this build has no Vulkan renderer: no picture");
        return 0;
    }
    gx.SetWindow(&gWindowToken, kScreenW, kScreenH);
    re4gx::GxOptions options;
    options.samples = 1;
    options.anisotropy = 1.0f;
    options.centroid = false;
    gx.SetOptions(options);
    // the depth of the pictures whose chunks peeked (GXPeekZ): the torches' glow stays behind walls
    gx.SetDepthSink([](const std::uint32_t* cells, std::uint32_t serial) { re4_core_gx_depth(cells, serial); });
    std::string error;
    if (!gx.InitHalves(2, &error)) {
        re4_log("leon360: the renderer did not start: %s", error.c_str());
        return 0;
    }
    re4_log("leon360: the renderer runs (vulkan4xenon), the GameCube's resolution, 4:3 in %dx%d", kScreenW, kScreenH);
    const bool programCache = folderThere(kShaderFolder) && folderThere(kProgramFolder) &&
                              gx.SetProgramCache(kProgramFolder);
    re4_log("leon360: GX programs kept in %s: %s", kProgramFolder, programCache ? "yes" : "no (the folder is not there)");
    // the 4:3 box: the game's picture as a television showed it, the sides black
    const int boxH = kScreenH, boxW = kScreenH * 4 / 3;
    unsigned pictures = 0;
    // the render thread's time per picture, logged every 900 pictures (30 s at 30 a second): drawing (gx.Run: the
    // chunk's work into Vulkan), presenting, waiting for the next chunk; the longest picture; shaders made meanwhile
    long long runNs = 0, presentNs = 0, waitNs = 0, longestNs = 0;
    unsigned compiledBefore = 0;
    long long waitFrom = nowNs();
    for (;;) {
        gx.SetRoom(l360_game_room());
        const Re4GxChunk* chunk = re4_core_gx_acquire();
        if (!chunk) {
            // waiting for the game: the room's programs from a visit before, ahead of their first draw
            if (!programCache || !gx.Prewarm(kPrewarmMs)) {
                xsdk_thread_sleep(1);
            }
            continue;
        }
        const long long t0 = nowNs();
        waitNs += t0 - waitFrom;
        gx.Run(*chunk);
        re4_core_gx_release(chunk);
        const long long t1 = nowNs();
        gx.Present((kScreenW - boxW) / 2, (kScreenH - boxH) / 2, boxW, boxH);
        const long long t2 = nowNs();
        waitFrom = t2;
        runNs += t1 - t0;
        presentNs += t2 - t1;
        if (t2 - t0 > longestNs) {
            longestNs = t2 - t0;
        }
        if (++pictures == 1 || pictures % 900 == 0) {
            const V4xShaderCounts shaders = v4x_shader_counts();
            const unsigned n = pictures == 1 ? 1 : 900;
            re4_log("leon360: picture %u: %.1f ms drawing, %.1f ms presenting, %.1f ms waiting for the game each, "
                    "longest %.1f ms; shaders compiled %u (%u new), from the cache %u",
                    pictures, runNs / 1e6 / n, presentNs / 1e6 / n, waitNs / 1e6 / n, longestNs / 1e6,
                    (unsigned) shaders.compiled, (unsigned) shaders.compiled - compiledBefore,
                    (unsigned) shaders.read);
            compiledBefore = (unsigned) shaders.compiled;
            runNs = presentNs = waitNs = longestNs = 0;
            // CubeEvil4's Vulkan line: waits for the GPU, programs compiled and from the SPIR-V store, pipelines
            re4_log("leon360: %s", gx.TimingLine().c_str());
        }
    }
    return 0;
}

}  // namespace

// Starts the render thread (console/xsdk/main.cpp, before the game starts). 1 = started.
extern "C" int l360_render_start(void)
{
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 1u << 20);
    pthread_t t;
    const bool started = pthread_create(&t, &attr, renderThread, 0) == 0;
    pthread_attr_destroy(&attr);
    if (!started) {
        re4_log("leon360: no render thread: no picture");
    }
    return started ? 1 : 0;
}
