#pragma once

#include <imgui.h>
#include <lstate.h>
#include <lualib.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace LuaStateProxy
{
struct ProxyData
{
    lua_State* state = nullptr;
    int id = 0;
    bool isActorState = false;
    uintptr_t actorPtr = 0;
};

extern std::atomic<int> g_NextId;
extern const char* kProxyMeta;

int L_ProxyNew(lua_State* L);
int L_ProxyExecute(lua_State* L);
int L_ProxyGetActors(lua_State* L);
int L_Proxy_Index(lua_State* L);

int L_GetLuaState(lua_State* L);
int L_GetGameState(lua_State* L);
int L_GetActorStates(lua_State* L);

void PushProxyForState(lua_State* L, lua_State* target, bool isActor, uintptr_t actorPtr = 0);

void register_lib(lua_State* L);
void ResetLibraryState();
} // namespace LuaStateProxy
