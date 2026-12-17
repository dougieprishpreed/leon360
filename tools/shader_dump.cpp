// leon360: writes the Vulkan GLSL of the GX shaders the renderer would make for a list of shader keys (CubeEvil4's
// asset gx-programs.keys, or a list a run saved), one file per different shader, so tools/shader_check.py can run
// them through glslang and xost (the Xbox 360's shader compiler) on the PC. Built on the host against the prepared
// tree with LEON360_FLOAT_TEV, as the console build makes them (tools/shader_check.py builds it).
//
//   shader_dump KEYLIST OUTDIR
//
// It also writes the fixed programs every picture uses (the EFB copy, the palette read, the display, the depth peek)
// as VulkanFixedProgram makes them.
#include "gx_fixed_shaders.h"
#include "gx_gl_shader.h"
#include "gx_vk_shader.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

using namespace re4gx;

namespace {

struct Head {
  char magic[4];
  std::uint32_t keyBytes, count;
};

std::uint64_t Hash(const std::string &s) {
  std::uint64_t h = 1469598103934665603ull;
  for (unsigned char c : s)
    h = (h ^ c) * 1099511628211ull;
  return h;
}

bool Write(const std::string &dir, const std::string &text, const char *ext, std::set<std::uint64_t> *seen) {
  const std::uint64_t h = Hash(text);
  if (!seen->insert(h).second)
    return false;
  char name[64];
  std::snprintf(name, sizeof(name), "/%016llx.%s", static_cast<unsigned long long>(h), ext);
  FILE *f = std::fopen((dir + name).c_str(), "wb");
  if (!f)
    return false;
  std::fwrite(text.data(), 1, text.size(), f);
  std::fclose(f);
  return true;
}

} // namespace

int main(int argc, char **argv) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: shader_dump KEYLIST OUTDIR\n");
    return 2;
  }
  FILE *f = std::fopen(argv[1], "rb");
  if (!f) {
    std::fprintf(stderr, "shader_dump: cannot open %s\n", argv[1]);
    return 1;
  }
  Head head{};
  if (std::fread(&head, sizeof(head), 1, f) != 1 || std::memcmp(head.magic, "RE4L", 4) != 0 ||
      head.keyBytes != sizeof(ShaderKey)) {
    std::fprintf(stderr, "shader_dump: %s is not a key list of this ShaderKey (%u bytes a key, here %zu)\n", argv[1],
                 head.keyBytes, sizeof(ShaderKey));
    return 1;
  }
  std::vector<ShaderKey> keys(head.count);
  const std::size_t got = std::fread(keys.data(), sizeof(ShaderKey), keys.size(), f);
  std::fclose(f);
  keys.resize(got);
  std::set<std::uint64_t> seen;
  unsigned vs = 0, fs = 0;
  const struct {
    const char *vs, *fs;
  } fixedPrograms[] = {{fixed::kQuadVs, fixed::kCopyFs},
                       {fixed::kQuadVs, fixed::kPaletteFs},
                       {fixed::kQuadVs, fixed::kPresentFs},
                       {fixed::kPeekVs, fixed::kPeekFs}};
  for (const auto &p : fixedPrograms) {
    std::string v, g;
    VulkanFixedProgram(p.vs, p.fs, &v, &g);
    vs += Write(argv[2], v, "vert", &seen);
    fs += Write(argv[2], g, "frag", &seen);
  }
  for (const ShaderKey &key : keys) {
    ShaderKey k = CanonicalShaderKey(key);
    k.centroid = 0;  // the console runs without MSAA and without the PSone demake
    vs += Write(argv[2], VulkanGlsl(GxVertexShader(k), true, false), "vert", &seen);
    fs += Write(argv[2], VulkanGlsl(GxFragmentShader(k), false), "frag", &seen);
  }
  std::printf("shader_dump: %zu keys, %u vertex and %u fragment shaders\n", keys.size(), vs, fs);
  return 0;
}
