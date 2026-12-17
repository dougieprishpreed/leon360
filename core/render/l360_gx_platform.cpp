// leon360: what CubeEvil4's GX renderer takes from its Android app's GLES side (gx_gl.cpp), which the Xbox 360 build
// leaves out: the renderer's log, and the GLES core, which there is none of (GxRenderer then has no renderer, and the
// console host says so).
#include "gx_core.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>

extern "C" void re4_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

namespace re4gx {

namespace {
std::atomic<void (*)(const char*)> gLogCopy{nullptr};
}  // namespace

void SetLogCopy(void (*copy)(const char* line)) { gLogCopy = copy; }

void LogTo(const char* tag, const char* fmt, ...) {
  char text[2048];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(text, sizeof(text), fmt, ap);
  va_end(ap);
  re4_log("%s: %s", tag, text);
  if (auto copy = gLogCopy.load())
    copy(text);
}

std::unique_ptr<GxCore> MakeGlCore() { return nullptr; }

}  // namespace re4gx
