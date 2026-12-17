// leon360: the picture on the Xbox 360. CubeEvil4's GX renderer (gx_gl.h; its Vulkan backend on vulkan4xenon with the
// changes of patches/port/0004) on a thread of its own: every chunk the core finishes (one game frame, re4_gx_frame.h)
// is drawn, and the game's display copy shown in a 4:3 box in the middle of the console's 1280 x 720 screen.
//
// vulkan4xenon compiles each shader on the console the first time (glslang, then xost) and keeps the result in
// game:\shaders, so a shader costs that once per install.
#include "gx_gl.h"
#include "re4_core.h"
#include "re4_gx_frame.h"

#include <vulkan4xenon.h>
#include <xsdk/thread.h>

#include <pthread.h>
#include <stdint.h>

#include <string>

// the core's log (re4_runtime.h needs the game's headers, which this group is built without)
extern "C" void re4_log(const char* format, ...);

namespace {

// The renderer's "window": vulkan4xenon has one display, which gx_vk.cpp's xsdk swapchain takes (any pointer but null)
int gWindowToken;

const int kScreenW = 1280, kScreenH = 720;
// the hardware thread of the render thread: the third core's first (the game runs on the second core's, console/xsdk)
const uint32_t kRenderHardwareThread = 4;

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
    // the 4:3 box: the game's picture as a television showed it, the sides black
    const int boxH = kScreenH, boxW = kScreenH * 4 / 3;
    unsigned pictures = 0;
    for (;;) {
        const Re4GxChunk* chunk = re4_core_gx_acquire();
        if (!chunk) {
            xsdk_thread_sleep(1);
            continue;
        }
        gx.Run(*chunk);
        re4_core_gx_release(chunk);
        gx.Present((kScreenW - boxW) / 2, (kScreenH - boxH) / 2, boxW, boxH);
        if (++pictures == 1 || pictures % 3600 == 0) {
            const V4xShaderCounts shaders = v4x_shader_counts();
            re4_log("leon360: picture %u; shaders compiled %u, from the cache %u", pictures,
                    (unsigned) shaders.compiled, (unsigned) shaders.read);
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
