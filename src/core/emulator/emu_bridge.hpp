#pragma once

#include "core/emulator/emu_api.hpp"

namespace EmuBridge
{

// Called by the emulator through the forma_emu_attach export, on the emulator's
// loader thread, before the module environment exists. Stores the table only.
void Attach(const forma::emu_api::Api* api);

// Called through forma_emu_attach_v2 right after the v1 call when exported.
void AttachV2(const forma::emu_api::ApiV2* api);

// Null when the module was loaded by something other than our emulator.
const forma::emu_api::Api* Api();

// Null when the emulator only provided the v1 table.
const forma::emu_api::ApiV2* ApiV2();

// Registers the calling thread with the emulator so thread enumeration,
// OpenThread and context queries skip it. No-op without the emulator.
void HideCurrentThread();

} // namespace EmuBridge
