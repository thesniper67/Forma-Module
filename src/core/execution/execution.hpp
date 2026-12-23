#pragma once

#include "core/execution/execution_types.hpp"

#include <Luau/BytecodeBuilder.h>
#include <Luau/BytecodeUtils.h>
#include <Luau/Compiler.h>
#include <ldo.h>
#include <lstate.h>
#include <lualib.h>

#include <string>

namespace Execution
{
bool TryGetCachedBytecode(const std::string& Source, std::string& OutBytecode);
std::string CompileScript(std::string Source, int optimizationLevel = 1);
std::string CompileScriptTracked(std::string Source, int optimizationLevel, CompileInfo& outInfo);
void ExecuteBytecode(lua_State* L, const std::string& Bytecode, const CompileInfo& compile = {});
Result ExecuteBytecodeDetailed(lua_State* L, const std::string& Bytecode, const CompileInfo& compile = {});
void ExecuteScript(lua_State* L, std::string Script);
void RecordYield(lua_State* L);
void ResetPerfState();
int LuaGetPerf(lua_State* L);
int LuaGetPerfHistory(lua_State* L);
} // namespace Execution
