#pragma once

namespace nvk {

void LogInit();
void Log(const char* fmt, ...);
bool TraceEnabled();

}  // namespace nvk
