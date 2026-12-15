#pragma once

#include <cstdint>
#include <string>

namespace game {

struct CharSnapshot {
    int slot = -1;             // save slot 0..99 (GameMan + 0xA60)
    std::wstring name;         // character name (PlayerGameData + 0x88, UTF-16[17])
    int ngCycle = -1;          // 0 = NG, 1 = NG+, ... (GameDataMan + 0x78)
    uint32_t playtimeMs = 0;   // GameDataMan + 0xA4
};

enum class EntityLookup {
    FoundWithEntity,     // in a world character block and mapped to an entity id
    FoundWithoutEntity,  // in a world character block but not mapped (spawned without an entity id)
    InDynamicSet,        // in the developer-creator set (WorldChrMan + 0x68)
    NotFound,            // not found in any character set (untracked / already removed)
};

struct Symbols {
    uint64_t imageBase = 0;
    uint64_t imageSize = 0;

    // Functions (runtime addresses), resolved through byte patterns.
    void* deathSetup = nullptr;    // 1.15.2.0 +0x8936E0
    void* dropHandler = nullptr;   // 1.15.2.0 +0x899370
    void* soulsPayout = nullptr;   // 1.15.2.0 +0x8991B0 (verified, not hooked)
    void* noRewardGate = nullptr;  // 1.15.2.0 +0x88CB50 (verified, not hooked)

    // Addresses of the static pointer variables (value = instance address).
    uint64_t worldChrManStatic = 0;  // 1.15.2.0 +0x477FDB8
    uint64_t fieldAreaStatic = 0;    // 1.15.2.0 +0x475ABD0
    uint64_t gameDataManStatic = 0;  // 1.15.2.0 +0x47572B8
    uint64_t gameManStatic = 0;      // 1.15.2.0 +0x475AC00
};

// Reads the file version of the running executable. Returns true only for 1.15.2.0 / 1.15.2.1.
bool CheckVersion(std::wstring& outVersion);

// Locates all functions and statics by byte patterns. Returns true only if every pattern matched
// exactly once and every static pointer landed inside the game image.
bool ResolveSymbols();
const Symbols& Sym();

// Fault-tolerant memory access.
bool ReadBytes(uint64_t addr, void* out, size_t size);
template <typename T>
bool Read(uint64_t addr, T& out) {
    return ReadBytes(addr, &out, sizeof(T));
}
bool WriteU8(uint64_t addr, uint8_t value);

// Game state helpers (all tolerate missing objects by returning false / null).
uint64_t WorldChrMan();
bool GetMapId(uint32_t& mapIdOut);
bool GetCharacterSnapshot(CharSnapshot& out);
EntityLookup FindEntityId(uint64_t chr, int32_t& entityIdOut);

}  // namespace game
