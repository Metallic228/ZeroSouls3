#include "game.h"

#include "log.h"
#include "paths.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace game {
namespace {

// 1.15.2.0 layout.
constexpr uint64_t kRvaDeathSetup = 0x8936E0;
constexpr uint64_t kRvaDropHandler = 0x899370;
constexpr uint64_t kRvaSoulsPayout = 0x8991B0;
constexpr uint64_t kRvaNoRewardGate = 0x88CB50;
constexpr uint64_t kRvaWorldChrManStatic = 0x477FDB8;
constexpr uint64_t kRvaFieldAreaStatic = 0x475ABD0;
constexpr uint64_t kRvaGameDataManStatic = 0x47572B8;
constexpr uint64_t kRvaGameManStatic = 0x475AC00;

constexpr const char* kPatDeathSetup =
    "40 57 48 81 ec 60 01 00 00 48 c7 44 24 38 fe ff ff ff 48 89 9c 24 78 01 00 00 48 8b 05";
constexpr const char* kPatDropHandler =
    "48 89 5c 24 08 57 48 83 ec 20 48 8b d9 48 8b 89 90 1f 00 00 48 8b 89 c8 00 00 00 e8";
constexpr const char* kPatSoulsPayout =
    "48 89 5c 24 18 48 89 6c 24 20 57 48 83 ec 50 48 8b 01 33 db 48 8b f9 89 5c 24 30 "
    "ff 90 78 01 00 00 48 8b e8 48 39 58 08";
constexpr const char* kPatNoRewardGate = "48 83 ec 28 f6 81 0a 1a 00 00 40 75";
constexpr const char* kPatWorldChrMan = "4c 8b 3d ?? ?? ?? ?? 33 ff";
constexpr const char* kPatFieldArea = "48 8b 05 ?? ?? ?? ?? 48 3b c7";
constexpr const char* kPatGameDataMan = "48 8b 15 ?? ?? ?? ?? 32 c0";
constexpr const char* kPatGameMan = "48 8b 05 ?? ?? ?? ?? 89 48 28 c3";

// ChrIns / world layout (1.15.2.0).
constexpr uint64_t kChrHandle = 0x08;

constexpr uint64_t kWorldMainPlayer = 0x80;
constexpr uint64_t kWorldDynamicSet = 0x68;      // {u32 capacity, entries ptr at +0x70}
constexpr uint64_t kWorldBlocks = 0x8E0;
constexpr uint64_t kBlockStride = 0x138;
constexpr int kBlockCount = 32;
constexpr uint64_t kSetEntryStride = 0x38;
constexpr uint64_t kBlockCapacity = 0x80;
constexpr uint64_t kBlockEntries = 0x88;
constexpr uint64_t kBlockMappingCount = 0xA8;
constexpr uint64_t kBlockMappings = 0xB0;  // 8-byte records: {i32 entity_id, u32 handle}

constexpr uint64_t kPlayerGameData = 0x1FA0;
constexpr uint64_t kPgdName = 0x88;  // PlayerInfo.character_name: UTF-16[17]
constexpr size_t kNameChars = 17;

constexpr uint64_t kGameDataManNgCycle = 0x78;
constexpr uint64_t kGameDataManPlaytime = 0xA4;
constexpr uint64_t kGameManSaveSlot = 0xA60;

constexpr uint64_t kFieldTable = 0x10;
constexpr uint64_t kFieldIndex = 0x20;
constexpr uint64_t kTableCount = 0x18;
constexpr uint64_t kTableEntries = 0x20;
constexpr uint64_t kEntryStride = 0x70;
constexpr uint64_t kEntryMapId = 0x08;

constexpr uint32_t kMaxBlockCapacity = 100000;
constexpr uint32_t kMaxDynamicCapacity = 10000;
constexpr int32_t kMaxMappings = 100000;

Symbols g_sym;

struct SectionRange {
    uint64_t begin;
    uint64_t end;
};
std::vector<SectionRange> g_scanRanges;

struct PatByte {
    uint8_t value;
    bool wildcard;
};

int HexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::vector<PatByte> ParsePattern(const char* text) {
    std::vector<PatByte> out;
    const char* p = text;
    while (*p != '\0') {
        if (*p == ' ') {
            ++p;
            continue;
        }
        if (p[0] == '?' && p[1] == '?') {
            out.push_back({0, true});
            p += 2;
            continue;
        }
        const int hi = HexDigit(p[0]);
        const int lo = HexDigit(p[1]);
        if (hi < 0 || lo < 0) {
            return {};
        }
        out.push_back({static_cast<uint8_t>((hi << 4) | lo), false});
        p += 2;
    }
    return out;
}

// Finds the single match of a pattern in the readable, non-discardable sections of the game
// image. Returns 0 when there is no match or more than one.
uint64_t FindPatternUnique(const char* name, const char* patternText) {
    const std::vector<PatByte> pattern = ParsePattern(patternText);
    if (pattern.empty()) {
        LogError("pattern %s: could not be parsed", name);
        return 0;
    }

    size_t anchor = 0;
    while (anchor < pattern.size() && pattern[anchor].wildcard) {
        ++anchor;
    }
    if (anchor == pattern.size()) {
        LogError("pattern %s: has no fixed bytes", name);
        return 0;
    }

    uint64_t found = 0;
    int matches = 0;
    for (const SectionRange& range : g_scanRanges) {
        const uint8_t* base = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(range.begin));
        const size_t len = static_cast<size_t>(range.end - range.begin);
        if (len < pattern.size()) {
            continue;
        }
        size_t pos = 0;
        while (pos + pattern.size() <= len) {
            const void* hit = std::memchr(base + pos + anchor, pattern[anchor].value,
                                          len - pos - pattern.size() + 1);
            if (hit == nullptr) {
                break;
            }
            const size_t candidate =
                static_cast<size_t>(static_cast<const uint8_t*>(hit) - base) - anchor;
            bool ok = true;
            for (size_t k = 0; k < pattern.size(); ++k) {
                if (!pattern[k].wildcard && base[candidate + k] != pattern[k].value) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                found = range.begin + candidate;
                if (++matches > 1) {
                    break;
                }
            }
            pos = candidate + 1;
        }
        if (matches > 1) {
            break;
        }
    }

    if (matches == 1) {
        LogInfo("pattern %s: found at %p (RVA +0x%llX)", name, reinterpret_cast<void*>(found),
                static_cast<unsigned long long>(found - g_sym.imageBase));
        return found;
    }
    if (matches == 0) {
        LogError("pattern %s: not found in the game image", name);
    } else {
        LogError("pattern %s: matched more than once; refusing to guess", name);
    }
    return 0;
}

bool SafeCopy(uint64_t addr, void* out, size_t size) {
    if (addr == 0 || addr < 0x10000) {
        return false;
    }
    __try {
        const volatile uint8_t* src = reinterpret_cast<const volatile uint8_t*>(static_cast<uintptr_t>(addr));
        uint8_t* dst = static_cast<uint8_t*>(out);
        for (size_t i = 0; i < size; ++i) {
            dst[i] = src[i];
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeWriteU8(uint64_t addr, uint8_t value) {
    if (addr < 0x10000) {
        return false;
    }
    __try {
        *reinterpret_cast<volatile uint8_t*>(static_cast<uintptr_t>(addr)) = value;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uint64_t ResolveStatic(const char* name, const char* patternText, uint64_t expectedRva, bool& ok) {
    const uint64_t at = FindPatternUnique(name, patternText);
    if (at == 0) {
        ok = false;
        return 0;
    }
    int32_t disp = 0;
    if (!ReadBytes(at + 3, &disp, sizeof(disp))) {
        LogError("%s: could not read the RIP-relative displacement", name);
        ok = false;
        return 0;
    }
    const uint64_t target = at + 7 + static_cast<int64_t>(disp);
    if (target < g_sym.imageBase + 0x1000 || target + sizeof(uint64_t) > g_sym.imageBase + g_sym.imageSize) {
        LogError("%s: displacement points outside the game image (%p)", name,
                 reinterpret_cast<void*>(target));
        ok = false;
        return 0;
    }
    const uint64_t rva = target - g_sym.imageBase;
    if (rva != expectedRva) {
        LogWarn("%s: static is at RVA +0x%llX (expected +0x%llX for 1.15.2.0)",
                name, static_cast<unsigned long long>(rva), static_cast<unsigned long long>(expectedRva));
    }
    return target;
}

void LogFunction(const char* name, uint64_t addr, uint64_t expectedRva) {
    if (addr == 0) {
        return;
    }
    const uint64_t rva = addr - g_sym.imageBase;
    if (rva != expectedRva) {
        LogWarn("%s: at RVA +0x%llX (expected +0x%llX for 1.15.2.0)",
                name, static_cast<unsigned long long>(rva), static_cast<unsigned long long>(expectedRva));
    }
}

}  // namespace

bool CheckVersion(std::wstring& outVersion) {
    outVersion.clear();
    const std::wstring exe = paths::ExePath();
    if (exe.empty()) {
        return false;
    }
    DWORD dummy = 0;
    const DWORD size = GetFileVersionInfoSizeW(exe.c_str(), &dummy);
    if (size == 0) {
        return false;
    }
    std::vector<uint8_t> buffer(size);
    if (!GetFileVersionInfoW(exe.c_str(), 0, size, buffer.data())) {
        return false;
    }
    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT fixedLen = 0;
    if (!VerQueryValueW(buffer.data(), L"\\", reinterpret_cast<void**>(&fixed), &fixedLen) ||
        fixed == nullptr || fixedLen < sizeof(VS_FIXEDFILEINFO)) {
        return false;
    }
    const unsigned major = HIWORD(fixed->dwFileVersionMS);
    const unsigned minor = LOWORD(fixed->dwFileVersionMS);
    const unsigned build = HIWORD(fixed->dwFileVersionLS);
    const unsigned revision = LOWORD(fixed->dwFileVersionLS);
    wchar_t text[64];
    swprintf_s(text, L"%u.%u.%u.%u", major, minor, build, revision);
    outVersion = text;
    return major == 1 && minor == 15 && build == 2 && (revision == 0 || revision == 1);
}

bool ResolveSymbols() {
    g_scanRanges.clear();
    g_sym = Symbols{};

    const HMODULE module = GetModuleHandleW(nullptr);
    if (module == nullptr) {
        LogError("could not get the game module handle");
        return false;
    }
    g_sym.imageBase = reinterpret_cast<uint64_t>(module);

    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_sym.imageBase);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        LogError("unexpected DOS header of the game module");
        return false;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(g_sym.imageBase + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        LogError("unexpected PE header of the game module");
        return false;
    }
    g_sym.imageSize = nt->OptionalHeader.SizeOfImage;

    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        if ((section->Characteristics & IMAGE_SCN_MEM_READ) == 0) {
            continue;
        }
        if ((section->Characteristics & IMAGE_SCN_MEM_DISCARDABLE) != 0) {
            continue;
        }
        const uint64_t rawSize = std::max<uint64_t>(section->Misc.VirtualSize, section->SizeOfRawData);
        if (rawSize == 0) {
            continue;
        }
        const uint64_t begin = g_sym.imageBase + section->VirtualAddress;
        const uint64_t end = std::min<uint64_t>(begin + rawSize, g_sym.imageBase + g_sym.imageSize);
        if (end > begin) {
            g_scanRanges.push_back({begin, end});
        }
    }
    LogInfo("game image at %p, size 0x%llX, %zu readable section(s) to scan",
            reinterpret_cast<void*>(g_sym.imageBase),
            static_cast<unsigned long long>(g_sym.imageSize), g_scanRanges.size());

    bool ok = true;

    const uint64_t deathSetup = FindPatternUnique("death setup (+0x8936E0)", kPatDeathSetup);
    const uint64_t dropHandler = FindPatternUnique("drop handler (+0x899370)", kPatDropHandler);
    const uint64_t soulsPayout = FindPatternUnique("souls payout (+0x8991B0)", kPatSoulsPayout);
    const uint64_t noRewardGate = FindPatternUnique("no-reward gate (+0x88CB50)", kPatNoRewardGate);
    if (deathSetup == 0 || dropHandler == 0 || soulsPayout == 0 || noRewardGate == 0) {
        ok = false;
    } else {
        LogFunction("death setup", deathSetup, kRvaDeathSetup);
        LogFunction("drop handler", dropHandler, kRvaDropHandler);
        LogFunction("souls payout", soulsPayout, kRvaSoulsPayout);
        LogFunction("no-reward gate", noRewardGate, kRvaNoRewardGate);
        if (dropHandler - deathSetup != kRvaDropHandler - kRvaDeathSetup ||
            soulsPayout - deathSetup != kRvaSoulsPayout - kRvaDeathSetup) {
            LogWarn("death/reward functions are not at the relative offsets expected for 1.15.2.0");
        }
        g_sym.deathSetup = reinterpret_cast<void*>(deathSetup);
        g_sym.dropHandler = reinterpret_cast<void*>(dropHandler);
        g_sym.soulsPayout = reinterpret_cast<void*>(soulsPayout);
        g_sym.noRewardGate = reinterpret_cast<void*>(noRewardGate);
    }

    g_sym.worldChrManStatic = ResolveStatic("WorldChrMan", kPatWorldChrMan, kRvaWorldChrManStatic, ok);
    g_sym.fieldAreaStatic = ResolveStatic("FieldArea", kPatFieldArea, kRvaFieldAreaStatic, ok);
    g_sym.gameDataManStatic = ResolveStatic("GameDataMan", kPatGameDataMan, kRvaGameDataManStatic, ok);
    g_sym.gameManStatic = ResolveStatic("GameMan", kPatGameMan, kRvaGameManStatic, ok);

    if (!ok) {
        LogError("not every game symbol could be resolved");
        return false;
    }
    LogInfo("statics: WorldChrMan=%p FieldArea=%p GameDataMan=%p GameMan=%p",
            reinterpret_cast<void*>(g_sym.worldChrManStatic),
            reinterpret_cast<void*>(g_sym.fieldAreaStatic),
            reinterpret_cast<void*>(g_sym.gameDataManStatic),
            reinterpret_cast<void*>(g_sym.gameManStatic));
    return true;
}

const Symbols& Sym() { return g_sym; }

bool ReadBytes(uint64_t addr, void* out, size_t size) {
    return SafeCopy(addr, out, size);
}

bool WriteU8(uint64_t addr, uint8_t value) {
    return SafeWriteU8(addr, value);
}

uint64_t WorldChrMan() {
    uint64_t world = 0;
    if (g_sym.worldChrManStatic == 0 || !Read(g_sym.worldChrManStatic, world)) {
        return 0;
    }
    return world;
}

bool GetMapId(uint32_t& mapIdOut) {
    uint64_t field = 0;
    if (g_sym.fieldAreaStatic == 0 || !Read(g_sym.fieldAreaStatic, field) || field == 0) {
        return false;
    }
    uint64_t table = 0;
    if (!Read(field + kFieldTable, table) || table == 0) {
        return false;
    }
    int32_t index = -1;
    int32_t count = 0;
    if (!Read(field + kFieldIndex, index) || !Read(table + kTableCount, count)) {
        return false;
    }
    if (index < 0 || count <= 0 || index >= count || count > kMaxMappings) {
        return false;
    }
    uint64_t entries = 0;
    if (!Read(table + kTableEntries, entries) || entries == 0) {
        return false;
    }
    uint32_t mapId = 0;
    if (!Read(entries + static_cast<uint64_t>(index) * kEntryStride + kEntryMapId, mapId)) {
        return false;
    }
    mapIdOut = mapId;
    return true;
}

bool GetCharacterSnapshot(CharSnapshot& out) {
    uint64_t world = WorldChrMan();
    if (world == 0) {
        return false;
    }
    uint64_t player = 0;
    if (!Read(world + kWorldMainPlayer, player) || player == 0) {
        return false;
    }
    uint64_t pgd = 0;
    if (!Read(player + kPlayerGameData, pgd) || pgd == 0) {
        return false;
    }
    uint64_t gdm = 0;
    if (g_sym.gameDataManStatic == 0 || !Read(g_sym.gameDataManStatic, gdm) || gdm == 0) {
        return false;
    }
    uint64_t gm = 0;
    if (g_sym.gameManStatic == 0 || !Read(g_sym.gameManStatic, gm) || gm == 0) {
        return false;
    }

    int32_t slot = -1;
    if (!Read(gm + kGameManSaveSlot, slot) || slot < 0 || slot >= 100) {
        return false;
    }
    int32_t ngCycle = 0;
    if (!Read(gdm + kGameDataManNgCycle, ngCycle)) {
        return false;
    }
    uint32_t playtime = 0;
    if (!Read(gdm + kGameDataManPlaytime, playtime)) {
        return false;
    }
    uint16_t nameBuffer[kNameChars] = {};
    if (!ReadBytes(pgd + kPgdName, nameBuffer, sizeof(nameBuffer))) {
        return false;
    }

    out.slot = slot;
    out.ngCycle = ngCycle;
    out.playtimeMs = playtime;
    out.name.clear();
    for (size_t i = 0; i < kNameChars && nameBuffer[i] != 0; ++i) {
        out.name.push_back(static_cast<wchar_t>(nameBuffer[i]));
    }
    return true;
}

EntityLookup FindEntityId(uint64_t chr, int32_t& entityIdOut) {
    const uint64_t world = WorldChrMan();
    if (world == 0) {
        return EntityLookup::NotFound;
    }
    uint32_t handle = 0;
    if (!Read(chr + kChrHandle, handle)) {
        return EntityLookup::NotFound;
    }

    bool inBlocks = false;
    for (int b = 0; b < kBlockCount; ++b) {
        const uint64_t block = world + kWorldBlocks + static_cast<uint64_t>(b) * kBlockStride;

        // Kindle skips block slots that have no mapping table (they are empty).
        uint64_t mappings = 0;
        if (!Read(block + kBlockMappings, mappings) || mappings == 0) {
            continue;
        }
        uint32_t capacity = 0;
        uint64_t entries = 0;
        if (!Read(block + kBlockCapacity, capacity) || !Read(block + kBlockEntries, entries) ||
            entries == 0) {
            continue;
        }
        if (capacity > kMaxBlockCapacity) {
            capacity = kMaxBlockCapacity;
        }

        bool here = false;
        for (uint32_t i = 0; i < capacity; ++i) {
            uint64_t candidate = 0;
            if (!Read(entries + static_cast<uint64_t>(i) * kSetEntryStride, candidate)) {
                break;
            }
            if (candidate == chr) {
                here = true;
                break;
            }
        }
        if (!here) {
            continue;
        }

        inBlocks = true;
        int32_t mappingCount = 0;
        if (Read(block + kBlockMappingCount, mappingCount) && mappingCount > 0) {
            if (mappingCount > kMaxMappings) {
                mappingCount = kMaxMappings;
            }
            for (int32_t i = 0; i < mappingCount; ++i) {
                uint64_t mapping = 0;
                if (!Read(mappings + static_cast<uint64_t>(i) * 8, mapping)) {
                    break;
                }
                const uint32_t selector = static_cast<uint32_t>(mapping >> 32);
                if (selector == handle) {
                    entityIdOut = static_cast<int32_t>(static_cast<uint32_t>(mapping & 0xFFFFFFFFu));
                    return EntityLookup::FoundWithEntity;
                }
            }
        }
        break;
    }

    // Characters made by the developer creator live in a set of their own, laid out like a
    // block's character set: {u32 capacity, entries ptr at +8}, entries 0x38 bytes.
    uint32_t dynamicCapacity = 0;
    uint64_t dynamicEntries = 0;
    if (Read(world + kWorldDynamicSet, dynamicCapacity) &&
        Read(world + kWorldDynamicSet + 8, dynamicEntries) && dynamicEntries != 0) {
        if (dynamicCapacity > kMaxDynamicCapacity) {
            dynamicCapacity = kMaxDynamicCapacity;
        }
        for (uint32_t i = 0; i < dynamicCapacity; ++i) {
            uint64_t candidate = 0;
            if (!Read(dynamicEntries + static_cast<uint64_t>(i) * kSetEntryStride, candidate)) {
                break;
            }
            if (candidate == chr) {
                return EntityLookup::InDynamicSet;
            }
        }
    }

    return inBlocks ? EntityLookup::FoundWithoutEntity : EntityLookup::NotFound;
}

}  // namespace game
