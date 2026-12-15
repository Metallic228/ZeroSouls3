#include "state.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "log.h"

StateStore g_state;

namespace {

constexpr uint64_t kPlaytimeSaveIntervalMs = 5000;
constexpr uint64_t kFailureRetryIntervalMs = 5000;
// A playtime rollback only means "new character" when the loaded playtime is back near zero.
// A crash or loading an older save rolls playtime back too, but to a still significant value;
// such a rollback must not wipe the character's kills.
constexpr uint64_t kPlaytimeRollbackMs = 3000;
constexpr uint32_t kNewCharacterPlaytimeCeilingMs = 60000;

std::string Trim(const std::string& text) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r' ||
                           text[begin] == '\n')) {
        ++begin;
    }
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r' ||
                           text[end - 1] == '\n')) {
        --end;
    }
    return text.substr(begin, end - begin);
}

int HexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string EncodeName(const std::wstring& name) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(name.size() * 4);
    for (wchar_t ch : name) {
        const uint16_t unit = static_cast<uint16_t>(ch);
        out.push_back(kHex[(unit >> 12) & 0xF]);
        out.push_back(kHex[(unit >> 8) & 0xF]);
        out.push_back(kHex[(unit >> 4) & 0xF]);
        out.push_back(kHex[unit & 0xF]);
    }
    return out;
}

bool DecodeName(const std::string& hex, std::wstring& out) {
    out.clear();
    if (hex.size() % 4 != 0) {
        return false;
    }
    for (size_t i = 0; i < hex.size(); i += 4) {
        uint16_t unit = 0;
        for (size_t k = 0; k < 4; ++k) {
            const int digit = HexDigit(hex[i + k]);
            if (digit < 0) {
                return false;
            }
            unit = static_cast<uint16_t>((unit << 4) | digit);
        }
        out.push_back(static_cast<wchar_t>(unit));
    }
    return true;
}

}  // namespace

bool StateStore::Init(const std::wstring& path, const std::wstring& tmpPath) {
    std::lock_guard<std::mutex> lock(mutex_);
    path_ = path;
    tmpPath_ = tmpPath;
    if (event_ == nullptr) {
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    if (path_.empty()) {
        LogError("state: no writable data folder; kills will not be saved between sessions");
        return false;
    }
    const bool loaded = LoadLocked();
    lastSaveTick_ = GetTickCount64();
    return loaded;
}

StateStore::Record& StateStore::SyncLocked(const game::CharSnapshot& snap) {
    Record& rec = slots_[static_cast<size_t>(snap.slot)];

    const char* reason = nullptr;
    if (!rec.exists) {
        reason = "new character";
    } else if (rec.name != snap.name) {
        reason = "character name changed";
    } else if (rec.ngCycle != snap.ngCycle) {
        reason = "NG cycle changed";
    } else if (static_cast<uint64_t>(snap.playtimeMs) + kPlaytimeRollbackMs < rec.playtimeMs &&
               snap.playtimeMs < kNewCharacterPlaytimeCeilingMs) {
        reason = "playtime back at the start";
    }

    if (reason != nullptr) {
        if (rec.exists) {
            LogInfo("state: resetting slot %d (%s): ng %d -> %d, playtime %u -> %u ms, name '%ls' -> '%ls'; %zu kill(s) cleared",
                    snap.slot, reason, rec.ngCycle, snap.ngCycle, rec.playtimeMs, snap.playtimeMs,
                    rec.name.c_str(), snap.name.c_str(), rec.kills.size());
        } else {
            LogInfo("state: new character in slot %d: ng %d, playtime %u ms, name '%ls'",
                    snap.slot, snap.ngCycle, snap.playtimeMs, snap.name.c_str());
        }
        rec = Record{};
        rec.exists = true;
        rec.name = snap.name;
        rec.ngCycle = snap.ngCycle;
        rec.playtimeMs = snap.playtimeMs;
        dirty_ = true;
        return rec;
    }

    if (snap.playtimeMs > rec.playtimeMs) {
        rec.playtimeMs = snap.playtimeMs;
        dirty_ = true;
    }
    return rec;
}

void StateStore::Sync(const game::CharSnapshot& snap) {
    if (snap.slot < 0 || snap.slot >= 100) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    Record& rec = SyncLocked(snap);
    (void)rec;
}

KillDecision StateStore::EvaluateKill(const game::CharSnapshot& snap, uint64_t key) {
    if (snap.slot < 0 || snap.slot >= 100) {
        return KillDecision::AllowFirstKill;
    }

    KillDecision decision;
    bool notify = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        Record& rec = SyncLocked(snap);
        if (rec.kills.find(key) != rec.kills.end()) {
            decision = KillDecision::SuppressRepeat;
        } else {
            rec.kills.insert(key);
            decision = KillDecision::AllowFirstKill;
            dirty_ = true;
            killsDirty_ = true;
            notify = true;
        }
    }
    if (notify) {
        NotifyLocked();
    }
    return decision;
}

bool StateStore::SaveIfDirty(bool force) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!dirty_) {
        return false;
    }
    const uint64_t now = GetTickCount64();
    if (!force) {
        if (saveErrorLogged_ && now - lastSaveTick_ < kFailureRetryIntervalMs) {
            return false;
        }
        if (!killsDirty_ && now - lastSaveTick_ < kPlaytimeSaveIntervalMs) {
            return false;
        }
    }
    if (path_.empty() || tmpPath_.empty()) {
        dirty_ = false;
        killsDirty_ = false;
        return false;
    }
    if (!SaveLocked()) {
        saveErrorLogged_ = true;
        lastSaveTick_ = now;
        return false;
    }
    dirty_ = false;
    killsDirty_ = false;
    saveErrorLogged_ = false;
    lastSaveTick_ = now;
    return true;
}

void StateStore::WaitForChange(uint32_t timeoutMs) {
    HANDLE event = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        event = reinterpret_cast<HANDLE>(event_);
    }
    if (event != nullptr) {
        WaitForSingleObject(event, timeoutMs);
    } else {
        Sleep(timeoutMs);
    }
}

void StateStore::NotifyLocked() {
    const HANDLE event = reinterpret_cast<HANDLE>(event_);
    if (event != nullptr) {
        SetEvent(event);
    }
}

std::string StateStore::SerializeLocked() const {
    std::string out;
    out += "; ZeroSouls state v1 (per-character kill registry)\r\n";
    out += "; kill=MAP:ENTITY in hex: map_id is the FieldArea map id, entity is the enemy entity id\r\n";
    char buffer[128];
    for (int slot = 0; slot < 100; ++slot) {
        const Record& rec = slots_[static_cast<size_t>(slot)];
        if (!rec.exists) {
            continue;
        }
        snprintf(buffer, sizeof(buffer), "\r\n[slot%d]\r\n", slot);
        out += buffer;
        out += "name=";
        out += EncodeName(rec.name);
        out += "\r\n";

        snprintf(buffer, sizeof(buffer), "ng=%d\r\n", rec.ngCycle);
        out += buffer;
        snprintf(buffer, sizeof(buffer), "playtime=%u\r\n", rec.playtimeMs);
        out += buffer;

        if (!rec.kills.empty()) {
            std::vector<uint64_t> keys(rec.kills.begin(), rec.kills.end());
            std::sort(keys.begin(), keys.end());
            for (uint64_t key : keys) {
                snprintf(buffer, sizeof(buffer), "kill=%08X:%08X\r\n",
                         static_cast<uint32_t>(key >> 32),
                         static_cast<uint32_t>(key & 0xFFFFFFFFu));
                out += buffer;
            }
        }
    }
    return out;
}

bool StateStore::LoadLocked() {
    for (Record& rec : slots_) {
        rec = Record{};
    }
    if (path_.empty()) {
        return false;
    }

    HANDLE file = CreateFileW(path_.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            LogInfo("state: no existing state file at %ls; starting empty", path_.c_str());
            return true;
        }
        LogError("state: cannot open %ls for reading (error %lu)", path_.c_str(), error);
        return false;
    }

    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(file, &fileSize) || fileSize.QuadPart < 0 ||
        fileSize.QuadPart > (64ll << 20)) {
        CloseHandle(file);
        LogError("state: unexpected state file size; ignoring %ls", path_.c_str());
        return false;
    }

    std::string data(static_cast<size_t>(fileSize.QuadPart), '\0');
    size_t total = 0;
    while (total < data.size()) {
        DWORD got = 0;
        const DWORD want =
            static_cast<DWORD>(std::min<size_t>(data.size() - total, static_cast<size_t>(1u << 20)));
        if (!ReadFile(file, data.data() + total, want, &got, nullptr) || got == 0) {
            break;
        }
        total += got;
    }
    CloseHandle(file);
    data.resize(total);

    // Tolerate a UTF-8 BOM (e.g. if the file was edited with Notepad).
    if (data.size() >= 3 && static_cast<unsigned char>(data[0]) == 0xEF &&
        static_cast<unsigned char>(data[1]) == 0xBB && static_cast<unsigned char>(data[2]) == 0xBF) {
        data.erase(0, 3);
    }

    Record* current = nullptr;
    size_t badLines = 0;
    size_t totalKills = 0;
    size_t characters = 0;
    size_t pos = 0;
    while (pos <= data.size()) {
        const size_t newline = data.find('\n', pos);
        std::string line =
            data.substr(pos, newline == std::string::npos ? std::string::npos : newline - pos);
        pos = (newline == std::string::npos) ? data.size() + 1 : newline + 1;

        line = Trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') {
            continue;
        }
        if (line.front() == '[') {
            current = nullptr;
            if (line.back() != ']') {
                ++badLines;
                continue;
            }
            const std::string section = Trim(line.substr(1, line.size() - 2));
            if (section.rfind("slot", 0) != 0) {
                ++badLines;
                continue;
            }
            const std::string number = section.substr(4);
            char* end = nullptr;
            const long slot = strtol(number.c_str(), &end, 10);
            if (number.empty() || end == nullptr || *end != '\0' || slot < 0 || slot >= 100) {
                ++badLines;
                continue;
            }
            current = &slots_[static_cast<size_t>(slot)];
            *current = Record{};
            current->exists = true;
            ++characters;
            continue;
        }
        if (current == nullptr) {
            ++badLines;
            continue;
        }
        const size_t equals = line.find('=');
        if (equals == std::string::npos) {
            ++badLines;
            continue;
        }
        const std::string key = Trim(line.substr(0, equals));
        const std::string value = Trim(line.substr(equals + 1));
        if (key == "name") {
            std::wstring name;
            if (DecodeName(value, name)) {
                current->name = std::move(name);
            } else {
                ++badLines;
            }
        } else if (key == "ng") {
            char* end = nullptr;
            const long ng = strtol(value.c_str(), &end, 10);
            if (!value.empty() && end != nullptr && *end == '\0') {
                current->ngCycle = static_cast<int>(ng);
            } else {
                ++badLines;
            }
        } else if (key == "playtime") {
            char* end = nullptr;
            const unsigned long playtime = strtoul(value.c_str(), &end, 10);
            if (!value.empty() && end != nullptr && *end == '\0') {
                current->playtimeMs = static_cast<uint32_t>(playtime);
            } else {
                ++badLines;
            }
        } else if (key == "kill") {
            unsigned mapId = 0;
            unsigned entityId = 0;
            if (sscanf_s(value.c_str(), "%x:%x", &mapId, &entityId) == 2) {
                const uint64_t killKey = (static_cast<uint64_t>(mapId) << 32) | entityId;
                if (current->kills.insert(killKey).second) {
                    ++totalKills;
                }
            } else {
                ++badLines;
            }
        } else {
            ++badLines;
        }
    }

    if (badLines > 0) {
        LogWarn("state: loaded %zu kill(s) for %zu character(s) from %ls; %zu unrecognized line(s) ignored",
                totalKills, characters, path_.c_str(), badLines);
    } else {
        LogInfo("state: loaded %zu kill(s) for %zu character(s) from %ls", totalKills, characters,
                path_.c_str());
    }
    return true;
}

bool StateStore::SaveLocked() {
    const std::string data = SerializeLocked();
    HANDLE file = CreateFileW(tmpPath_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        LogError("state: cannot create %ls (error %lu)", tmpPath_.c_str(), GetLastError());
        return false;
    }

    bool ok = true;
    DWORD error = 0;
    size_t offset = 0;
    while (offset < data.size()) {
        DWORD written = 0;
        const DWORD chunk =
            static_cast<DWORD>(std::min<size_t>(data.size() - offset, static_cast<size_t>(1u << 20)));
        if (!WriteFile(file, data.data() + offset, chunk, &written, nullptr) || written == 0) {
            error = GetLastError();
            ok = false;
            break;
        }
        offset += written;
    }
    if (ok && !FlushFileBuffers(file)) {
        error = GetLastError();
        ok = false;
    }
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(tmpPath_.c_str());
        LogError("state: failed to write %ls (error %lu)", tmpPath_.c_str(), error);
        return false;
    }
    if (!MoveFileExW(tmpPath_.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = GetLastError();
        DeleteFileW(tmpPath_.c_str());
        LogError("state: failed to replace %ls (error %lu)", path_.c_str(), error);
        return false;
    }
    return true;
}
