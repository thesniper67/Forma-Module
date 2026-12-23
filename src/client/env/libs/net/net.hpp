#pragma once

#include <lstate.h>
#include <lualib.h>

#include <cstdint>

namespace Net
{
void register_lib(lua_State* L);
void ResetLibraryState(lua_State* L = nullptr);

bool ShouldQueue(bool isSend);
void DispatchQueued(lua_State* L, bool isSend, const uint8_t* data, uint32_t size, int priority, int reliability,
                    int channel);
} // namespace Net
