#pragma once

#include <lstate.h>
#include <lualib.h>

namespace Emu
{
static int funcnameinc = 0;

void register_lib(lua_State* L);
} // namespace Emu
