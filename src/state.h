#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_set>

#include "game.h"

enum class KillDecision {
    AllowFirstKill,  // this (map, entity) has not been killed by this character in this NG yet
    SuppressRepeat,  // already killed: no drop and no souls
};

// Persistent per-character kill registry. One record per save slot; a record is reset when the
// character in that slot changes (name), the NG cycle changes, or playtime drops back to the
// start (a newly created character reusing the slot).
class StateStore {
public:
    bool Init(const std::wstring& path, const std::wstring& tmpPath);

    // Called periodically by the watcher thread: creates the record for the character, resets it
    // on a character/NG change and tracks playtime.
    void Sync(const game::CharSnapshot& snap);

    // Syncs with the character and records (or checks) a kill key = (map_id << 32) | entity_id.
    KillDecision EvaluateKill(const game::CharSnapshot& snap, uint64_t key);

    // Writes the state file if something changed. Without `force`, playtime-only changes are
    // written at most every 5 seconds; new kills and resets are written immediately.
    bool SaveIfDirty(bool force);

    // Waits until a kill/reset notification arrives or the timeout elapses.
    void WaitForChange(uint32_t timeoutMs);

private:
    struct Record {
        bool exists = false;
        std::wstring name;
        int ngCycle = 0;
        uint32_t playtimeMs = 0;
        std::unordered_set<uint64_t> kills;
    };

    Record& SyncLocked(const game::CharSnapshot& snap);
    bool LoadLocked();
    bool SaveLocked();
    std::string SerializeLocked() const;
    void NotifyLocked();

    mutable std::mutex mutex_;
    std::array<Record, 100> slots_;
    std::wstring path_;
    std::wstring tmpPath_;
    void* event_ = nullptr;
    bool dirty_ = false;
    bool killsDirty_ = false;
    bool saveErrorLogged_ = false;
    uint64_t lastSaveTick_ = 0;
};

extern StateStore g_state;
