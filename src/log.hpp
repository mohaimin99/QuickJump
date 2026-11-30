#pragma once

#include <string>

// Minimal opt-in diagnostics log (quickjump.log). Disabled logging costs one branch per call.
void LogConfigure(const std::wstring& path, bool enabled);
bool LogEnabled();
const std::wstring& LogPath();
void Log(const wchar_t* fmt, ...);
