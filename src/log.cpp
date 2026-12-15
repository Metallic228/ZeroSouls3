#include "log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace {

std::mutex g_mutex;
HANDLE g_file = INVALID_HANDLE_VALUE;
constexpr uint64_t kRotateBytes = 2ull * 1024ull * 1024ull;

}  // namespace

void LogInit(const std::wstring& path) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file != INVALID_HANDLE_VALUE) {
        CloseHandle(g_file);
        g_file = INVALID_HANDLE_VALUE;
    }
    if (path.empty()) {
        return;
    }

    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) != 0) {
        const uint64_t size = (static_cast<uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        if (size > kRotateBytes) {
            const std::wstring oldPath = path + L".old";
            MoveFileExW(path.c_str(), oldPath.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }

    g_file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_file == INVALID_HANDLE_VALUE) {
        return;
    }
    SetFilePointer(g_file, 0, nullptr, FILE_END);
}

void LogShutdown() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file != INVALID_HANDLE_VALUE) {
        CloseHandle(g_file);
        g_file = INVALID_HANDLE_VALUE;
    }
}

void LogWrite(const char* level, const char* fmt, ...) {
    char message[2048];
    va_list args;
    va_start(args, fmt);
    const int msgLen = vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);
    if (msgLen < 0) {
        message[0] = '\0';
    } else if (msgLen >= static_cast<int>(sizeof(message))) {
        message[sizeof(message) - 1] = '\0';
    }

    SYSTEMTIME now{};
    GetLocalTime(&now);
    char line[2304];
    int len = snprintf(line, sizeof(line), "%04u-%02u-%02u %02u:%02u:%02u.%03u [%s] %s\r\n",
                       static_cast<unsigned>(now.wYear), static_cast<unsigned>(now.wMonth),
                       static_cast<unsigned>(now.wDay), static_cast<unsigned>(now.wHour),
                       static_cast<unsigned>(now.wMinute), static_cast<unsigned>(now.wSecond),
                       static_cast<unsigned>(now.wMilliseconds), level, message);
    if (len < 0) {
        return;
    }
    if (len >= static_cast<int>(sizeof(line))) {
        len = static_cast<int>(sizeof(line) - 1);
        line[len] = '\0';
    }

    OutputDebugStringA(line);

    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(g_file, line, static_cast<DWORD>(len), &written, nullptr);
    }
}
