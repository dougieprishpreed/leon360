// leon360: the console's shaders compiled ahead on the PC, so the first run on the Xbox 360 doesn't stop to compile
// them (boot test 6: glslang and xost took 100 to 300 ms a shader there, each the first time a picture needed it).
// For every GX shader a key list makes (CubeEvil4's asset gx-programs.keys: a whole run of the game) and the fixed
// programs the console draws with, it makes the Vulkan GLSL as the console's renderer does (LEON360_FLOAT_TEV) and
// compiles it with CubeEvil4's own CompileGlsl (vk_shader.cpp), on the glslang the console links (the same version):
//
//   shader_pack KEYLIST OUTDIR
//
// writes OUTDIR/vk-spirv.bin, CubeEvil4's SPIR-V store (gx_vk.cpp SpirvStore) as the console reads it: big-endian,
// each record keyed by the hash Module() takes of its GLSL; staged to game:\shaders\gx. And OUTDIR/spv/*.spv, the
// SPIR-V words little-endian, which tools/shader_bundle.py compiles with xost into vulkan4xenon's bundle in the xex.
// tools/shader_bundle.py builds this against the prepared tree (tools/prepare.py).
#include "gx_fixed_shaders.h"
#include "gx_gl_shader.h"
#include "gx_vk_shader.h"
#include "vk_shader.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace re4gx;

namespace {

struct Head {
  char magic[4];
  std::uint32_t keyBytes, count;
};

// gx_vk.cpp's Fnv: FNV-1a over the bytes from `seed`
std::uint64_t Fnv(const void *data, std::size_t bytes, std::uint64_t seed = 1469598103934665603ull) {
  const unsigned char *p = static_cast<const unsigned char *>(data);
  std::uint64_t h = seed;
  for (std::size_t i = 0; i < bytes; i++)
    h = (h ^ p[i]) * 1099511628211ull;
  return h;
}

struct Pack {
  std::string dir;
  std::map<std::uint64_t, std::vector<std::uint32_t>> store;  // by Module()'s hash
  unsigned vertex = 0, fragment = 0, failed = 0;

  // as GxVk::Module: its SPIR-V under the hash of its GLSL
  void Add(const std::string &glsl, bool vertex) {
    static const std::uint64_t compiler = Fnv(re4vk::CompilerName(), std::strlen(re4vk::CompilerName()));
    const std::uint64_t h = Fnv(glsl.data(), glsl.size(), compiler ^ (vertex ? 0x5653ull : 0x4653ull));
    if (store.count(h))
      return;
    std::vector<std::uint32_t> spirv;
    std::string log;
    if (!re4vk::CompileGlsl(vertex ? re4vk::ShaderStage::kVertex : re4vk::ShaderStage::kFragment, glsl, &spirv,
                            &log)) {
      std::fprintf(stderr, "shader_pack: glslang refused a %s shader:\n%s\n", vertex ? "vertex" : "fragment",
                   log.c_str());
      failed++;
      return;
    }
    store[h] = spirv;
    (vertex ? this->vertex : fragment)++;
    char name[64];
    std::snprintf(name, sizeof(name), "/spv/%016llx.%s.spv", static_cast<unsigned long long>(h),
                  vertex ? "vert" : "frag");
    if (FILE *f = std::fopen((dir + name).c_str(), "wb")) {
      std::fwrite(spirv.data(), 4, spirv.size(), f);
      std::fclose(f);
    }
    // (L360_PACK_GLSL=1: the GLSL beside it, to check the hashes against the renderer's text)
    static const bool glslToo = std::getenv("L360_PACK_GLSL") != nullptr;
    if (glslToo)
      if (FILE *f = std::fopen((dir + name + ".glsl").c_str(), "wb")) {
        std::fwrite(glsl.data(), 1, glsl.size(), f);
        std::fclose(f);
      }
  }
  // as GxVk::MakeFixed without vkGlsl
  void AddFixed(const std::string &vsEs, const std::string &fsEs) {
    std::string vs, fs;
    VulkanFixedProgram(vsEs, fsEs, &vs, &fs);
    Add(vs, true);
    Add(fs, false);
  }
  // SpirvStore's file as the big-endian console reads it: "RE4SPV01", then each record's hash (low word, high word),
  // its word count and its words, every one a native (big-endian) word
  bool WriteStore() const {
    FILE *f = std::fopen((dir + "/vk-spirv.bin").c_str(), "wb");
    if (!f)
      return false;
    std::fwrite("RE4SPV01", 8, 1, f);
    auto put = [f](std::uint32_t w) {
      const unsigned char b[4] = {static_cast<unsigned char>(w >> 24), static_cast<unsigned char>(w >> 16),
                                  static_cast<unsigned char>(w >> 8), static_cast<unsigned char>(w)};
      std::fwrite(b, 4, 1, f);
    };
    for (const auto &r : store) {
      put(static_cast<std::uint32_t>(r.first));
      put(static_cast<std::uint32_t>(r.first >> 32));
      put(static_cast<std::uint32_t>(r.second.size()));
      for (std::uint32_t w : r.second)
        put(w);
    }
    return std::fclose(f) == 0;
  }
};

} // namespace

int main(int argc, char **argv) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: shader_pack KEYLIST OUTDIR\n");
    return 2;
  }
  FILE *f = std::fopen(argv[1], "rb");
  if (!f) {
    std::fprintf(stderr, "shader_pack: cannot open %s\n", argv[1]);
    return 1;
  }
  Head head{};
  if (std::fread(&head, sizeof(head), 1, f) != 1 || std::memcmp(head.magic, "RE4L", 4) != 0 ||
      head.keyBytes != sizeof(ShaderKey)) {
    std::fprintf(stderr, "shader_pack: %s is not a key list of this ShaderKey\n", argv[1]);
    return 1;
  }
  std::vector<ShaderKey> keys(head.count);
  keys.resize(std::fread(keys.data(), sizeof(ShaderKey), keys.size(), f));
  std::fclose(f);
  Pack pack;
  pack.dir = argv[2];
  // the fixed programs: the EFB copy (the shared one and each copy's own, kCopyBodyX, as GxVk::CopyProgram makes
  // them), the palette read, the display (GxVk::Init turns its rows: no flip), the depth peek
  pack.AddFixed(fixed::kQuadVs, fixed::kCopyFs);
  for (unsigned mode = 0; mode <= 16; mode++)
    for (unsigned v = 0; v < 16; v++) {
      char head[192];
      std::snprintf(head, sizeof(head),
                    "#version 300 es\n#define MODE %u\n#define HALF %d\n#define NEAREST %d\n#define FILTER %d\n"
                    "#define BRIGHT %d\n",
                    mode, v & 1, (v >> 1) & 1, (v >> 2) & 1, (v >> 3) & 1);
      pack.AddFixed(fixed::kQuadVs, std::string(head) + fixed::kCopyBodyX);
    }
  pack.AddFixed(fixed::kQuadVs, fixed::kPaletteFs);
  std::string presentFs = fixed::kPresentFs;
  const std::string flip = "rows.x + (1.0 - vUv.y) * rows.y";
  const std::size_t at = presentFs.find(flip);
  if (at != std::string::npos)
    presentFs.replace(at, flip.size(), "rows.x + vUv.y * rows.y");
  pack.AddFixed(fixed::kQuadVs, presentFs);
  pack.AddFixed(fixed::kPeekVs, fixed::kPeekFs);
  // the GX shaders, as GxVk::ProgramFor makes them (no MSAA, no PSone demake: the console's settings)
  for (const ShaderKey &key : keys) {
    ShaderKey k = CanonicalShaderKey(key);
    k.centroid = 0;
    pack.Add(VulkanGlsl(GxVertexShader(k), true, false), true);
    pack.Add(VulkanGlsl(GxFragmentShader(k), false), false);
  }
  if (!pack.WriteStore()) {
    std::fprintf(stderr, "shader_pack: cannot write %s/vk-spirv.bin\n", argv[2]);
    return 1;
  }
  std::printf("shader_pack: %zu keys, %u vertex and %u fragment shaders (%u refused), %s\n", keys.size(), pack.vertex,
              pack.fragment, pack.failed, re4vk::CompilerName());
  return pack.failed ? 1 : 0;
}
