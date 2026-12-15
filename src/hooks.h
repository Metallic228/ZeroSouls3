#pragma once

namespace hooks {

// Installs the death-setup and drop-handler hooks through MinHook. Returns true only when both
// hooks are created and enabled.
bool Install();

}  // namespace hooks
