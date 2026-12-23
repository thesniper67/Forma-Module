#include "client/env/libs/script/helpers/core_anchors.hpp"

#include "core/globals.hpp"
#include "core/roblox/offsets/update.hpp"

#include <Windows.h>

#include <lualib.h>

namespace Script
{
void CaptureCoreAnchors(lua_State* L, CoreAnchors& anchors)
{
    static uint64_t cachedGen = UINT64_MAX;
    static CoreAnchors cached{};
    const uint64_t gen = Shared::StateGeneration.load(std::memory_order_relaxed);
    if (cachedGen == gen && (cached.GuiRef != LUA_NOREF || cached.PackagesRef != LUA_NOREF))
    {
        anchors = cached;
        return;
    }

    cached = {};
    const int top = lua_gettop(L);
    auto capture = [&](const char* name, int& slot, uintptr_t& ptrSlot)
    {
        lua_settop(L, top);
        lua_getglobal(L, ("game"));
        lua_getfield(L, -1, ("GetService"));
        lua_pushvalue(L, -2);
        lua_pushstring(L, name);
        if (lua_pcall(L, 2, 1, 0) == LUA_OK && lua_isuserdata(L, -1))
        {
            if (lua_objlen(L, -1) >= sizeof(uintptr_t))
                ptrSlot = *reinterpret_cast<const uintptr_t*>(lua_touserdata(L, -1));
            slot = lua_ref(L, -1);
        }
        lua_settop(L, top);
    };
    capture(("CoreGui"), cached.GuiRef, cached.GuiPtr);
    capture(("CorePackages"), cached.PackagesRef, cached.PackagesPtr);
    cachedGen = gen;
    anchors = cached;
}

void AppendCoreScripts(lua_State* L, int resultIndex, int& count)
{
    resultIndex = lua_absindex(L, resultIndex);
    const int top = lua_gettop(L);
    auto add = [&](const char* serviceName)
    {
        lua_settop(L, top);
        lua_getglobal(L, ("game"));
        lua_getfield(L, -1, ("GetService"));
        lua_pushvalue(L, -2);
        lua_pushstring(L, serviceName);
        if (lua_pcall(L, 2, 1, 0) != LUA_OK || !lua_isuserdata(L, -1))
            return;
        const int service = lua_gettop(L);
        lua_getfield(L, service, ("FindFirstChildWhichIsA"));
        if (!lua_isfunction(L, -1))
            return;
        lua_pushvalue(L, service);
        lua_pushstring(L, ("ModuleScript"));
        lua_pushboolean(L, 1);
        if (lua_pcall(L, 3, 1, 0) == LUA_OK && lua_isuserdata(L, -1))
            lua_rawseti(L, resultIndex, ++count);
    };
    add(("CoreGui"));
    add(("CorePackages"));
    lua_settop(L, top);
}

bool ScriptUnderCorePtr(uintptr_t instAddr, const CoreAnchors& anchors) noexcept
{
    if (!instAddr || (!anchors.GuiPtr && !anchors.PackagesPtr))
        return false;

    __try
    {
        uintptr_t cur = instAddr;
        for (int depth = 0; depth < 64 && cur >= 0x10000 && cur <= 0x7FFFFFFFFFFFULL; ++depth)
        {
            if (cur == anchors.GuiPtr || cur == anchors.PackagesPtr)
                return true;
            cur = *reinterpret_cast<const uintptr_t*>(cur + Offsets::Instance::Parent);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    return false;
}

bool ScriptUnderCore(lua_State* L, int idx, const CoreAnchors& anchors)
{
    if (anchors.GuiRef == LUA_NOREF && anchors.PackagesRef == LUA_NOREF)
        return false;

    if ((anchors.GuiPtr || anchors.PackagesPtr) && lua_isuserdata(L, idx) && lua_objlen(L, idx) >= sizeof(uintptr_t))
    {
        const uintptr_t instAddr = *reinterpret_cast<const uintptr_t*>(lua_touserdata(L, idx));
        if (instAddr)
            return ScriptUnderCorePtr(instAddr, anchors);
    }

    idx = lua_absindex(L, idx);
    const int top = lua_gettop(L);
    if (anchors.GuiRef != LUA_NOREF)
        lua_getref(L, anchors.GuiRef);
    else
        lua_pushnil(L);
    const int gui = lua_gettop(L);

    if (anchors.PackagesRef != LUA_NOREF)
        lua_getref(L, anchors.PackagesRef);
    else
        lua_pushnil(L);
    const int packages = lua_gettop(L);

    lua_pushvalue(L, idx);
    int cur = lua_gettop(L);
    for (int depth = 0; depth < 64 && lua_isuserdata(L, cur); ++depth)
    {
        const bool core = (anchors.GuiRef != LUA_NOREF && lua_equal(L, cur, gui) != 0) ||
                          (anchors.PackagesRef != LUA_NOREF && lua_equal(L, cur, packages) != 0);
        if (core)
        {
            lua_settop(L, top);
            return true;
        }
        lua_getfield(L, cur, ("Parent"));
        lua_remove(L, cur);
        cur = lua_gettop(L);
    }
    lua_settop(L, top);
    return false;
}
} // namespace Script
