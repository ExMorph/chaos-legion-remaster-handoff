#include "nvk_log.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace nvk {

namespace {
FILE* g_log = nullptr;
bool g_trace = false;
}

void LogInit() {
  const char* path = std::getenv("NATIVE_VK_LOG");
  if (path && *path) g_log = std::fopen(path, "w");
  if (!g_log) g_log = std::fopen("native-vk.log", "w");
  const char* trace = std::getenv("NVK_TRACE_GAME");
  g_trace = trace && *trace && std::strcmp(trace, "0") != 0;
}

bool TraceEnabled() { return g_trace; }

void Log(const char* fmt, ...) {
  if (!g_log) return;
  va_list args;
  va_start(args, fmt);
  std::vfprintf(g_log, fmt, args);
  va_end(args);
  std::fputc('\n', g_log);
  std::fflush(g_log);
}

}  // namespace nvk
