#pragma once

#include <lstate.h>

#include <cstdint>
#include <utility>
#include <vector>

namespace Actor
{
// Actor instance field offsets
constexpr uintptr_t ParallelFlag = 0x545;
constexpr uintptr_t Parent = 0x68;

static int funcnameinc = 0;

// run source inside the target Actor's VM state (ActorVMState),
// not the shared ScriptContext / exploit state
int run_on_actor(lua_State* L);
int isparallel(lua_State* L);
int getactors(lua_State* L);
int get_current_actor(lua_State* L);
int getactorthreads(lua_State* L);
int getactorfromthread(lua_State* L);
int runonthread(lua_State* L);
int create_comm_channel(lua_State* L);
int get_comm_channel(lua_State* L);
bool GetActorPtrByState(lua_State* state, uintptr_t& outActorPtr);
bool PushActorInstance(lua_State* L, uintptr_t actorPtr);
void RegisterActorState(uintptr_t actorPtr, lua_State* state);
void CollectActorStates(std::vector<std::pair<uintptr_t, lua_State*>>& out);
bool PushActorExecEnv(lua_State* actorState, lua_State* targetThread);

void register_lib(lua_State* L);
void ResetLibraryState();
} // namespace Actor
