#pragma once

#include <lstate.h>

namespace Script
{
// disassemble(func [, options | "raw"]) -> formatted bytecode string
// (the legacy "raw" mode returns the decoded instruction array).
int disassemble(lua_State* L);
} // namespace Script
