#include "paths.h"

#include <windows.h>

namespace paths {
namespace {

std::wstring g_dataDir;
std::wstring g_statePath;
std::wstring g_stateTmpPath;
std::wstring g_logPath;
std::wstring g_exePath;

std::wstring GetEnv(const wchar_t* name) {
    const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0) {
        return {};
    }
    std::wstring value(needed, L'\0');
    const DWORD written = GetEnvironmentVariableW(name, value.data(), needed);
    value.resize(written);
    return value;
}

std::wstring DirectoryOf(const std::wstring& path) {
    const size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? std::wstring() : path.substr(0, pos);
}

std::wstring Join(const std::wstring& dir, const wchar_t* name) {
    if (dir.empty()) {
        return {};
    }
    std::wstring out = dir;
    if (out.back() != L'\\' && out.back() != L'/') {
        out += L'\\';
    }
    out += name;
    return out;
}

bool EnsureDirectory(const std::wstring& dir) {
    if (dir.empty()) {
        return false;
    }
    if (CreateDirectoryW(dir.c_str(), nullptr)) {
        return true;
    }
    if (GetLastError() != ERROR_ALREADY_EXISTS) {
        return false;
    }
    const DWORD attr = GetFileAttributesW(dir.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::wstring GetExePath() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (n == 0) {
            return {};
        }
        if (n < buffer.size() - 1) {
            buffer.resize(n);
            return buffer;
        }
        buffer.resize(buffer.size() * 2);
    }
}

}  // namespace

void Init() {
    if (!g_dataDir.empty() || !g_exePath.empty()) {
        return;
    }

    g_exePath = GetExePath();

    std::wstring appdata = GetEnv(L"APPDATA");
    std::wstring candidates[2];
    int count = 0;
    if (!appdata.empty()) {
        candidates[count++] = Join(appdata, L"ZeroSouls");
    }
    const std::wstring exeDir = DirectoryOf(g_exePath);
    if (!exeDir.empty()) {
        candidates[count++] = Join(exeDir, L"ZeroSouls");
    }

    for (int i = 0; i < count; ++i) {
        if (EnsureDirectory(candidates[i])) {
            g_dataDir = candidates[i];
            break;
        }
    }

    if (!g_dataDir.empty()) {
        g_statePath = Join(g_dataDir, L"state.ini");
        g_stateTmpPath = Join(g_dataDir, L"state.ini.tmp");
        g_logPath = Join(g_dataDir, L"ZeroSouls.log");
    }
}

const std::wstring& DataDir() { return g_dataDir; }
const std::wstring& StatePath() { return g_statePath; }
const std::wstring& StateTmpPath() { return g_stateTmpPath; }
const std::wstring& LogPath() { return g_logPath; }
const std::wstring& ExePath() { return g_exePath; }

}  // namespace paths
