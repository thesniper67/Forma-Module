#pragma once

#include "core/execution/execution_types.hpp"

#include <Windows.h>

#include <lapi.h>
#include <lstate.h>

#include <string>

namespace task_scheduler
{
void TeleportHandler();

uintptr_t GetDataModel();
uintptr_t GetScriptContext(uintptr_t DataModel);
uintptr_t GetJobByTypeName(const std::string& TypeName, uintptr_t DataModel = 0);

void RequestExecution(std::string Script);
void RequestExecutionSync(std::string Script);
// Tracked variant of RequestExecution: the callback is invoked once the game
// thread has loaded/scheduled the bytecode (or immediately if compilation
// fails / the game state resets). It may run on any thread.
void RequestExecutionTracked(std::string Script, Execution::ResultCallback Callback);
void SetProtoCapabilities(Proto* Proto, uintptr_t* Capabilities);
void SetThreadCapabilities(lua_State* L, int Level, uintptr_t Capabilities);
void SetIdentity(lua_State* Thread, int Identity, bool IsInstance);

lua_State* GetLuaState(uintptr_t ScriptContext, uintptr_t Identity, uintptr_t Script);
const char* CurrentStepPhase();
} // namespace task_scheduler
