// leon360: the picture on the Xbox 360. CubeEvil4's GX renderer (gx_gl.h; its Vulkan backend on vulkan4xenon with the
// changes of patches/port/0004) on a thread of its own: every chunk the core finishes (one game frame, re4_gx_frame.h)
// is drawn, and the game's display copy shown on the console's 1280 x 720 screen.
//
// The picture's shape and scale (game:\leon360.env):
//   L360_ASPECT=16:9 (the default): CubeEvil4's "16:9": the game's letterboxed rows 56..391 of 448, which a 4:3
//     television showed as 16:9, fill the screen; no bars, nothing cut at the sides. Menus are cut to those rows too,
//     as in that format of CubeEvil4's app. L360_ASPECT=4:3: all 448 rows in a 4:3 box, black at the sides.
//   L360_SCALE=2 (the default): the EFB at twice the GameCube's resolution, 1280 x 960 (patch 0006 caps its rows at
//     480: at 528 colour and depth would pass eDRAM's 2048 tiles and every EFB pass would be a tiled pass), so the
//     16:9 rows are 1280 x 672 pixels on the 720-row screen. L360_SCALE=1: the GameCube's own 640 x 480.
// Every EFB pass covers the whole EFB (RE4_GX_VK_PART=0, console/xsdk/main.cpp), as dusklight-xenon's renderer draws;
// boot test 4 drew most EFB passes on a part of the EFB, and its 3D stayed black.
//
// Both off unless leon360.env asks (boot test 8: a play build; boot test 7's shots and dumps were its first hitches):
// L360_SHOTS="900,2700" (picture numbers; 0: none): those pictures are read back and saved to game:\shots as BMPs, the
// display copy as drawn (-xfb) and as presented on the screen (-screen), and their brightness logged; each costs the
// render thread about half a second, the USB write runs on a thread of its own.
// L360_DUMPS="150,600" (game frames, 30 a second, after the player first became free; 0: none): at that frame the
// game thread marks the chunk (re4_gx_mark, as state_trace.cpp does), so the next one starts over with the whole state
// and its textures, and that chunk is saved to game:\shots as a GX dump (gx-NNNNN.bin, NNNNN the picture, about
// 10 MB; re4_gx_frame_io.h's file, in the console's byte order), with the shots of the same picture.
// tools/gx_pictures.sh draws it on the PC, so a picture wrong on the console tells wrong data (wrong on the PC too)
// from a wrong draw (right on the PC).
// Both sticks pressed in: the same for the next picture, whenever the player sees something wrong (up to 20 a run).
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
#include "re4_gx_frame_io.h"

#include <vulkan4xenon.h>
#include <xsdk/thread.h>

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <string>
#include <vector>

// the core's log (re4_runtime.h needs the game's headers, which this group is built without)
extern "C" void re4_log(const char* format, ...);
// the game's room at its last frame (console/xsdk/main.cpp)
extern "C" unsigned l360_game_room(void);
// the game frame the player first became free at, -1 before (state_trace.cpp)
extern "C" long re4_trace_free_at(void);
// the chunk being recorded marked, the next one starting over (gx_decode.cpp; on the game thread)
extern "C" void re4_gx_mark(void);
// a function the game thread calls at each of its frames (pad.cpp)
extern "C" void re4_add_frame_hook(void (*hook)(unsigned));
// the game's GXPeekZ (gx_fifo.cpp): peeks answered from the renderer's depth map, answered "far" (no map yet, or one
// too old for too long), pictures that asked for a map; peeks answered "hidden" (a map of an older view)
extern "C" void re4_gx_peek_stats(unsigned int* answered, unsigned int* far, unsigned int* marked);
extern "C" unsigned int re4_gx_peek_hidden(void);
namespace re4gx {
// the Vulkan renderer's SPIR-V store opened (gx_vk.cpp, patches/port/0007)
void VkOpenSpirvStore(const std::string& folder);
}  // namespace re4gx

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
// the EFB's rows at 1x (patch 0006, tools/build.py)
#ifdef LEON360_EFB_ROWS
const int kEfbRows = LEON360_EFB_ROWS;
#else
const int kEfbRows = 528;
#endif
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

// The picture's shape and scale from game:\leon360.env (see the top)
struct View {
    bool wide = true;  // 16:9
    int scale = 2;     // the EFB at 2x
};

View readView()
{
    View v;
    if (const char* a = getenv("L360_ASPECT")) {
        v.wide = strcmp(a, "4:3") != 0;
    }
    if (const char* s = getenv("L360_SCALE")) {
        v.scale = atoi(s) == 1 ? 1 : 2;
    }
    return v;
}

// ---- pictures saved for checking (L360_SHOTS)
const char* const kShotFolder = "game:/shots";

bool shotWanted(unsigned picture)
{
    static const char* list = getenv("L360_SHOTS") ? getenv("L360_SHOTS") : "0";
    for (const char* p = list; *p;) {
        char* end = 0;
        const unsigned long n = strtoul(p, &end, 10);
        if (end == p) {
            break;
        }
        if (n && n == picture) {
            return true;
        }
        p = *end == ',' ? end + 1 : end;
    }
    return false;
}

struct Shot {
    std::string path;
    std::vector<uint8_t> rgba;  // row 0 at the top
    unsigned width, height;
};

// A whole file to the USB: unbuffered, in pieces of 256 KB with a pause between them, so the game's reads from the same
// drive get through, then synced (boot test 9: the BMPs, written a row at a time through stdio, came out cut short)
bool writeWhole(const std::string& path, const std::vector<uint8_t>& bytes)
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) {
        return false;
    }
    setvbuf(f, 0, _IONBF, 0);
    const size_t piece = 256 * 1024;
    size_t at = 0;
    while (at < bytes.size()) {
        const size_t n = bytes.size() - at < piece ? bytes.size() - at : piece;
        if (fwrite(&bytes[at], 1, n, f) != n) {
            break;
        }
        at += n;
        xsdk_thread_sleep(5);
    }
    bool ok = at == bytes.size();
    ok = fsync(fileno(f)) == 0 && ok;
    return fclose(f) == 0 && ok;
}

// A 24-bit BMP (bottom-up, BGR), built whole and then written
void* writeShot(void* arg)
{
    Shot* s = (Shot*) arg;
    const unsigned rowBytes = (s->width * 3 + 3) & ~3u;
    const uint32_t imageBytes = rowBytes * s->height, fileBytes = 54 + imageBytes;
    std::vector<uint8_t> file(fileBytes, 0);
    uint8_t* head = file.data();
    head[0] = 'B';
    head[1] = 'M';
    const uint32_t words[] = {fileBytes, 0, 54, 40, s->width, s->height};
    for (int i = 0; i < 6; i++) {
        for (int b = 0; b < 4; b++) {
            head[2 + i * 4 + b] = (uint8_t) (words[i] >> (8 * b));
        }
    }
    head[26] = 1;   // planes
    head[28] = 24;  // bits a pixel
    for (int b = 0; b < 4; b++) {
        head[34 + b] = (uint8_t) (imageBytes >> (8 * b));
    }
    for (unsigned y = 0; y < s->height; y++) {
        const uint8_t* src = &s->rgba[(size_t) (s->height - 1 - y) * s->width * 4];
        uint8_t* row = &file[54 + (size_t) y * rowBytes];
        for (unsigned x = 0; x < s->width; x++) {
            row[x * 3] = src[x * 4 + 2];
            row[x * 3 + 1] = src[x * 4 + 1];
            row[x * 3 + 2] = src[x * 4];
        }
    }
    std::vector<uint8_t>().swap(s->rgba);
    const bool ok = writeWhole(s->path, file);
    re4_log("leon360: shot %s (%u KB) %s", s->path.c_str(), fileBytes / 1024, ok ? "written" : "NOT written");
    delete s;
    return 0;
}

// The mean brightness (0..255) of the middle half and of the whole picture, for the log
void brightness(const std::vector<uint8_t>& rgba, unsigned w, unsigned h, float* middle, float* all)
{
    double m = 0, a = 0;
    unsigned nm = 0, na = 0;
    for (unsigned y = 0; y < h; y += 4) {
        for (unsigned x = 0; x < w; x += 4) {
            const uint8_t* p = &rgba[((size_t) y * w + x) * 4];
            const double v = (p[0] + p[1] + p[2]) / 3.0;
            a += v;
            na++;
            if (x >= w / 4 && x < w * 3 / 4 && y >= h / 4 && y < h * 3 / 4) {
                m += v;
                nm++;
            }
        }
    }
    *middle = nm ? (float) (m / nm) : 0.0f;
    *all = na ? (float) (a / na) : 0.0f;
}

void saveShot(const char* kind, unsigned picture, std::vector<uint8_t>& rgba, unsigned w, unsigned h)
{
    float middle = 0, all = 0;
    brightness(rgba, w, h, &middle, &all);
    Shot* s = new Shot;
    char path[96];
    snprintf(path, sizeof path, "%s/shot-%05u-%s.bmp", kShotFolder, picture, kind);
    s->path = path;
    s->rgba.swap(rgba);
    s->width = w;
    s->height = h;
    re4_log("leon360: picture %u, %s %ux%u: brightness %.1f in the middle, %.1f overall; saved to %s", picture, kind, w,
            h, middle, all, path);
    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &attr, writeShot, s) != 0) {
        writeShot(s);
    }
    pthread_attr_destroy(&attr);
}

// ---- GX dumps of chosen frames after the player became free (L360_DUMPS), and on the player's request
std::vector<unsigned> gDumpFrames;     // set before the game starts
size_t gDumpNext;                      // the game thread's
std::atomic<int> gDumpAsked(0);        // the game thread marked a chunk: the render thread dumps the next full one
std::atomic<int> gCaptureAsked(0);     // both sticks pressed in (console/xsdk/main.cpp's controller thread)
unsigned gCaptures;                    // the game thread's: captures made (at most kMostCaptures a run)
const unsigned kMostCaptures = 20;     // ~10 MB each on the USB

// The game thread, at each frame: a capture the player asked for, and the chosen frames after the player became
// free, mark the chunk
void dumpFrameHook(unsigned frame)
{
    if (gCaptureAsked.exchange(0)) {
        if (gDumpAsked.load() || gCaptures >= kMostCaptures) {
            re4_log("leon360: capture at game frame %u not made (%s)", frame,
                    gDumpAsked.load() ? "the one before still being saved" : "20 made in this run already");
            return;
        }
        gCaptures++;
        re4_log("leon360: capture %u asked for at game frame %u (both sticks pressed in): the next picture is kept as a "
                "GX dump with its shots in game:\\shots",
                gCaptures, frame);
        re4_gx_mark();
        gDumpAsked.store(1);
        return;
    }
    if (gDumpNext >= gDumpFrames.size()) {
        return;
    }
    const long freeAt = re4_trace_free_at();
    if (freeAt < 0 || (long) frame < freeAt + (long) gDumpFrames[gDumpNext]) {
        return;
    }
    re4_log("leon360: game frame %u (%u after the player became free): the next picture is kept as a GX dump", frame,
            gDumpFrames[gDumpNext]);
    gDumpNext++;
    re4_gx_mark();
    gDumpAsked.store(1);
}

std::vector<unsigned> dumpOffsets()
{
    std::vector<unsigned> offsets;
    const char* list = getenv("L360_DUMPS") ? getenv("L360_DUMPS") : "0";
    for (const char* p = list; *p;) {
        char* end = 0;
        const unsigned long n = strtoul(p, &end, 10);
        if (end == p) {
            break;
        }
        if (n) {
            offsets.push_back((unsigned) n);
        }
        p = *end == ',' ? end + 1 : end;
    }
    return offsets;
}

struct Dump {
    std::string path;
    std::vector<uint8_t> bytes;
};

void append(std::vector<uint8_t>& out, const void* data, size_t bytes)
{
    if (bytes) {
        const uint8_t* p = (const uint8_t*) data;
        out.insert(out.end(), p, p + bytes);
    }
}

// The chunk as re4gxio::Write writes it, in host order (big-endian here, as the test host's dumps: tools/gx_dump_le.py)
void serializeChunk(const Re4GxChunk& c, uint32_t frame, std::vector<uint8_t>& out)
{
    const uint32_t head[14] = {c.version,    c.sequence,  c.flags,      c.opWords,   c.vertexBytes,
                               c.indexCount, c.blobBytes, c.xfbAddress, c.xfbWidth,  c.xfbHeight,
                               c.draws,      c.vertexCount, c.textureBytes, frame};
    out.clear();
    out.reserve(8 + sizeof head + (size_t) c.opWords * 4 + c.vertexBytes + (size_t) c.indexCount * 2 + c.blobBytes);
    append(out, re4gxio::kMagic, 8);
    append(out, head, sizeof head);
    append(out, c.ops, (size_t) c.opWords * 4);
    append(out, c.vertices, c.vertexBytes);
    append(out, c.indices, (size_t) c.indexCount * 2);
    append(out, c.blob, c.blobBytes);
}

void* writeDump(void* arg)
{
    Dump* d = (Dump*) arg;
    const bool ok = writeWhole(d->path, d->bytes);
    re4_log("leon360: GX dump %s (%u KB) %s", d->path.c_str(), (unsigned) (d->bytes.size() / 1024),
            ok ? "written" : "NOT written");
    delete d;
    return 0;
}

void saveDump(const Re4GxChunk& chunk, unsigned picture)
{
    Dump* d = new Dump;
    char path[96];
    snprintf(path, sizeof path, "%s/gx-%05u.bin", kShotFolder, picture);
    d->path = path;
    serializeChunk(chunk, picture, d->bytes);
    re4_log("leon360: picture %u kept as a GX dump: %u draws, %u vertices, %u KB of textures", picture,
            (unsigned) chunk.draws, (unsigned) chunk.vertexCount, (unsigned) (chunk.textureBytes / 1024));
    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &attr, writeDump, d) != 0) {
        writeDump(d);
    }
    pthread_attr_destroy(&attr);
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
    const View view = readView();
    if (view.wide) {
        // CubeEvil4's "16:9" (core_mode.cpp drawGx, format 0): texture copies repeat the shown band's edge rows
        // rather than read the letterbox bars, and the life gauge in the band's bottom right corner
        gx.SetShownRows(56, 392);
        re4_core_set_hud_layout(56 | 392 << 16, 10000, 0);
    }
    // the SPIR-V store before the renderer starts, so the fixed shaders it makes now come from it (patch 0007)
    if (folderThere(kShaderFolder) && folderThere(kProgramFolder)) {
        re4gx::VkOpenSpirvStore(kProgramFolder);
    }
    std::string error;
    if (!gx.InitHalves(2 * view.scale, &error)) {
        re4_log("leon360: the renderer did not start: %s", error.c_str());
        return 0;
    }
    re4_log("leon360: the renderer runs (vulkan4xenon), %s (the EFB %dx%d), %s in %dx%d",
            view.scale == 2 ? "twice the GameCube's resolution" : "the GameCube's resolution", 640 * view.scale,
            kEfbRows * view.scale, view.wide ? "16:9 (the letterboxed rows)" : "4:3", kScreenW, kScreenH);
    const bool programCache = folderThere(kShaderFolder) && folderThere(kProgramFolder) &&
                              gx.SetProgramCache(kProgramFolder);
    re4_log("leon360: GX programs kept in %s: %s", kProgramFolder, programCache ? "yes" : "no (the folder is not there)");
    // the 4:3 box: the game's picture as a television showed it, the sides black
    const int boxH = kScreenH, boxW = kScreenH * 4 / 3;
    const bool shots = folderThere(kShotFolder);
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
        // the dump asked for (dumpFrameHook): the first chunk that starts over (the whole state) after the mark
        bool dumped = false;
        if (gDumpAsked.load() && (chunk->flags & RE4_GX_CHUNK_RESET)) {
            saveDump(*chunk, pictures + 1);
            gDumpAsked.store(0);
            dumped = true;
        }
        gx.Run(*chunk);
        re4_core_gx_release(chunk);
        const long long t1 = nowNs();
        // the box (x, y from the screen's bottom left) and the XFB rows shown
        unsigned xw = 0, xh = 0;
        gx.Xfb(&xw, &xh);
        int x = (kScreenW - boxW) / 2, y = (kScreenH - boxH) / 2, w = boxW, h = boxH;
        unsigned top = 0, rows = 0;
        if (view.wide) {
            x = y = 0;
            w = kScreenW;
            h = kScreenH;
            top = xh * 56 / 448;
            rows = xh * 336 / 448;
        }
        gx.Present(x, y, w, h, top, rows);
        const long long t2 = nowNs();
        if (shots && (dumped || shotWanted(pictures + 1))) {
            std::vector<uint8_t> rgba;
            unsigned rw = 0, rh = 0;
            if (gx.ReadXfb(&rgba, &rw, &rh)) {
                saveShot("xfb", pictures + 1, rgba, rw, rh);
            }
            rgba.clear();
            if (gx.ReadPresented(kScreenW, kScreenH, x, y, w, h, top, rows, &rgba)) {
                saveShot("screen", pictures + 1, rgba, kScreenW, kScreenH);
            }
        }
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
            // the glows' and flares' depth tests (GXPeekZ) so far: answered from a depth map, "far" without one,
            // "hidden" from an old one; the pictures that asked (boot test 7's white screen by the window light)
            unsigned answered = 0, far = 0, marked = 0;
            re4_gx_peek_stats(&answered, &far, &marked);
            re4_log("leon360: depth peeks so far: %u answered from a map, %u far, %u hidden; %u pictures asked", answered,
                    far, re4_gx_peek_hidden(), marked);
        }
    }
    return 0;
}

}  // namespace

// The player asked for the picture to be kept (console/xsdk/main.cpp: both sticks pressed in): dumpFrameHook marks the
// game's next frame, and the render thread saves its chunk as a GX dump and its shots, as for L360_DUMPS.
extern "C" void l360_capture_request(void)
{
    gCaptureAsked.store(1);
}

// Starts the render thread (console/xsdk/main.cpp, before the game starts). 1 = started.
extern "C" int l360_render_start(void)
{
    // the GX dumps (L360_DUMPS and the player's captures), when the shots folder is there
    gDumpFrames = dumpOffsets();
    if (folderThere(kShotFolder)) {
        re4_add_frame_hook(dumpFrameHook);
    }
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
