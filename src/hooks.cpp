#include "hooks.h"

#include <windows.h>

#include <MinHook.h>

#include <cstdint>

#include "game.h"
#include "log.h"
#include "state.h"

namespace {

using ChrFn = void (*)(void*);

ChrFn g_origDeathSetup = nullptr;
ChrFn g_origDropHandler = nullptr;

// ChrIns offsets (1.15.2.0).
constexpr uint64_t kChrHandle = 0x08;
constexpr uint64_t kChrNpcParamId = 0x68;
constexpr uint64_t kChrTeam = 0x74;
constexpr uint64_t kChrDeathFlags = 0x1A0A;

constexpr uint8_t kTeamEnemy = 6;
// ChrIns + 0x1A0A: bit 6 = "no souls for this death"; the game's drop handler (+0x899370) and
// souls payout (+0x8991B0) both ask the gate (+0x88CB50), which returns true when this bit is
// set, and skip the reward. Bit 0x04 is set by the drop handler after it has run.
constexpr uint8_t kFlagNoReward = 0x40;
constexpr uint8_t kFlagDropHandled = 0x04;

// The drop handler is also reachable through a drop-only path (+0x888400 -> jmp +0x899370) that
// does not call the death setup function. The death hook remembers which characters it has
// already evaluated so the drop hook does not evaluate (and possibly record) the same death
// twice.
constexpr uint64_t kTokenWindowMs = 1000;
constexpr int kTokenSlots = 8;

struct Token {
    void* chr;
    uint64_t tick;
};

thread_local Token g_tokens[kTokenSlots] = {};
thread_local int g_nextToken = 0;

bool SeenRecently(void* chr) {
    const uint64_t now = GetTickCount64();
    for (const Token& token : g_tokens) {
        if (token.chr == chr && now >= token.tick && now - token.tick <= kTokenWindowMs) {
            return true;
        }
    }
    return false;
}

void Remember(void* chr) {
    g_tokens[g_nextToken] = {chr, GetTickCount64()};
    g_nextToken = (g_nextToken + 1) % kTokenSlots;
}

const char* LookupName(game::EntityLookup lookup) {
    switch (lookup) {
        case game::EntityLookup::FoundWithoutEntity:
            return "in block, no entity mapping";
        case game::EntityLookup::InDynamicSet:
            return "dynamic creator set";
        case game::EntityLookup::NotFound:
            return "not found in character sets";
        case game::EntityLookup::FoundWithEntity:
        default:
            return "with entity";
    }
}

// Sets the "no reward" bit using the current value of the flags byte.
void SuppressReward(uint64_t chr) {
    uint8_t flags = 0;
    if (!game::Read(chr + kChrDeathFlags, flags)) {
        return;
    }
    if ((flags & kFlagNoReward) != 0) {
        return;
    }
    if (!game::WriteU8(chr + kChrDeathFlags, static_cast<uint8_t>(flags | kFlagNoReward))) {
        LogError("death: failed to set the no-reward flag on chr=%p",
                 reinterpret_cast<void*>(chr));
    }
}

// Decides whether the dying character may still give its reward. Must be called before the drop
// handler / souls payout of the same death run:
//  - dynamic enemies (no entity id) never give anything;
//  - the first kill of a concrete (map_id, entity_id) for this character in this NG gives the
//    normal vanilla reward;
//  - any later kill of the same (map_id, entity_id) gives nothing.
void EvaluateKill(void* chrPointer, bool fromDropHook) {
    const uint64_t chr = reinterpret_cast<uint64_t>(chrPointer);
    if (chr == 0) {
        return;
    }

    uint8_t team = 0;
    if (!game::Read(chr + kChrTeam, team) || team != kTeamEnemy) {
        return;
    }

    uint8_t flags = 0;
    if (!game::Read(chr + kChrDeathFlags, flags)) {
        return;
    }
    // The game itself already marked this death as rewardless (e.g. an event-driven forced
    // death). Leave it alone and do not spend the character's first kill on it.
    if ((flags & kFlagNoReward) != 0) {
        return;
    }
    if (fromDropHook && (flags & kFlagDropHandled) != 0) {
        return;
    }

    uint32_t handle = 0;
    int32_t npcId = 0;
    game::Read(chr + kChrHandle, handle);
    game::Read(chr + kChrNpcParamId, npcId);

    game::CharSnapshot snap;
    if (!game::GetCharacterSnapshot(snap)) {
        LogWarn("death: chr=%p handle=%u npc=%d: character not identified; reward left as is",
                chrPointer, handle, npcId);
        return;
    }

    uint32_t mapId = 0;
    if (!game::GetMapId(mapId)) {
        LogWarn("death: chr=%p handle=%u npc=%d: map id unavailable; suppressing reward without recording",
                chrPointer, handle, npcId);
        SuppressReward(chr);
        return;
    }

    int32_t entityId = -1;
    const game::EntityLookup lookup = game::FindEntityId(chr, entityId);
    if (lookup != game::EntityLookup::FoundWithEntity) {
        LogInfo("death: dynamic enemy (%s): map=0x%08X handle=%u npc=%d chr=%p -> no drop, no souls",
                LookupName(lookup), mapId, handle, npcId, chrPointer);
        SuppressReward(chr);
        return;
    }

    const uint64_t key = (static_cast<uint64_t>(mapId) << 32) |
                         static_cast<uint64_t>(static_cast<uint32_t>(entityId));
    const KillDecision decision = g_state.EvaluateKill(snap, key);
    if (decision == KillDecision::AllowFirstKill) {
        LogInfo("death: first kill map=0x%08X entity=0x%08X handle=%u npc=%d slot=%d ng=%d%s -> reward allowed",
                mapId, static_cast<uint32_t>(entityId), handle, npcId, snap.slot, snap.ngCycle,
                fromDropHook ? " (drop-only path)" : "");
    } else {
        LogInfo("death: repeat kill map=0x%08X entity=0x%08X handle=%u npc=%d slot=%d ng=%d%s -> reward suppressed",
                mapId, static_cast<uint32_t>(entityId), handle, npcId, snap.slot, snap.ngCycle,
                fromDropHook ? " (drop-only path)" : "");
        SuppressReward(chr);
    }
}

void DetourDeathSetup(void* chr) {
    g_origDeathSetup(chr);
    EvaluateKill(chr, false);
    Remember(chr);
}

void DetourDropHandler(void* chr) {
    if (!SeenRecently(chr)) {
        EvaluateKill(chr, true);
    }
    g_origDropHandler(chr);
}

}  // namespace

namespace hooks {

bool Install() {
    const game::Symbols& sym = game::Sym();
    if (sym.deathSetup == nullptr || sym.dropHandler == nullptr) {
        LogError("hooks: game functions are not resolved");
        return false;
    }

    MH_STATUS status = MH_Initialize();
    if (status != MH_OK) {
        LogError("hooks: MH_Initialize failed (%s)", MH_StatusToString(status));
        return false;
    }

    auto cleanup = [&sym]() {
        MH_DisableHook(sym.deathSetup);
        MH_DisableHook(sym.dropHandler);
        MH_RemoveHook(sym.deathSetup);
        MH_RemoveHook(sym.dropHandler);
        MH_Uninitialize();
    };

    status = MH_CreateHook(sym.deathSetup, reinterpret_cast<LPVOID>(&DetourDeathSetup),
                           reinterpret_cast<LPVOID*>(&g_origDeathSetup));
    if (status != MH_OK) {
        LogError("hooks: MH_CreateHook(death setup %p) failed (%s)", sym.deathSetup,
                 MH_StatusToString(status));
        cleanup();
        return false;
    }

    status = MH_CreateHook(sym.dropHandler, reinterpret_cast<LPVOID>(&DetourDropHandler),
                           reinterpret_cast<LPVOID*>(&g_origDropHandler));
    if (status != MH_OK) {
        LogError("hooks: MH_CreateHook(drop handler %p) failed (%s)", sym.dropHandler,
                 MH_StatusToString(status));
        cleanup();
        return false;
    }

    status = MH_EnableHook(sym.deathSetup);
    if (status != MH_OK) {
        LogError("hooks: MH_EnableHook(death setup %p) failed (%s)", sym.deathSetup,
                 MH_StatusToString(status));
        cleanup();
        return false;
    }

    status = MH_EnableHook(sym.dropHandler);
    if (status != MH_OK) {
        LogError("hooks: MH_EnableHook(drop handler %p) failed (%s)", sym.dropHandler,
                 MH_StatusToString(status));
        cleanup();
        return false;
    }

    LogInfo("hooks: death setup %p -> %p (original %p)", sym.deathSetup,
            reinterpret_cast<void*>(&DetourDeathSetup), reinterpret_cast<void*>(g_origDeathSetup));
    LogInfo("hooks: drop handler %p -> %p (original %p)", sym.dropHandler,
            reinterpret_cast<void*>(&DetourDropHandler), reinterpret_cast<void*>(g_origDropHandler));
    return true;
}

}  // namespace hooks
