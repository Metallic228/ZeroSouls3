#pragma once

#include <string>

namespace paths {

// Resolves the folder for state and logs (%APPDATA%\ZeroSouls, with a fallback next to the
// game executable when that is not writable) and creates it. Safe to call more than once.
void Init();

// May be empty if no writable folder could be created.
const std::wstring& DataDir();
const std::wstring& StatePath();     // <DataDir>\state.ini
const std::wstring& StateTmpPath();  // <DataDir>\state.ini.tmp
const std::wstring& LogPath();       // <DataDir>\ZeroSouls.log
const std::wstring& ExePath();       // full path of the game executable

}  // namespace paths
