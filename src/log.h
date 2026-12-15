#pragma once

#include <string>

// Opens the log file in append mode. An empty path disables file logging (messages still go
// to the debugger output).
void LogInit(const std::wstring& path);
void LogShutdown();

// printf-style logging. Thread-safe.
void LogWrite(const char* level, const char* fmt, ...);

template <typename... Args>
inline void LogInfo(const char* fmt, Args... args) {
    LogWrite("INFO", fmt, args...);
}

template <typename... Args>
inline void LogWarn(const char* fmt, Args... args) {
    LogWrite("WARN", fmt, args...);
}

template <typename... Args>
inline void LogError(const char* fmt, Args... args) {
    LogWrite("ERROR", fmt, args...);
}
