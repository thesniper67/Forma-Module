#include "emu.hpp"

#include "client/env/env.hpp"
#include "core/diagnostics/log.hpp"
#include "core/emulator/emu_bridge.hpp"

#include <cstdint>
#include <cstring>

namespace Emu
{
using Api = forma::emu_api::Api;
using FlagInfo = forma::emu_api::FlagInfo;

namespace
{
constexpr size_t K_NAME_MAX = 48;
constexpr size_t K_STATUS_MAX = 4096;

// The ABI takes a null-terminated name and the flag table is matched exactly, so
// a name that does not fit the buffer is a typo, not a lookup.
bool name_arg(lua_State* L, int idx, char (&out)[K_NAME_MAX])
{
    size_t len = 0;
    const char* name = luaL_checklstring(L, idx, &len);
    if (len == 0 || len >= K_NAME_MAX)
        return false;
    std::memcpy(out, name, len);
    out[len] = '\0';
    return true;
}

const char* effect_name(forma::emu_api::Effect effect)
{
    return effect == forma::emu_api::Effect::NextAttach ? "next_attach" : "live";
}

// Static for the life of the process: the emulator owns the array.
const FlagInfo* find_flag(const Api* api, const char* name)
{
    for (uint32_t i = 0; i < api->flag_count; i++)
    {
        if (api->flags[i].name && std::strcmp(api->flags[i].name, name) == 0)
            return &api->flags[i];
    }
    return nullptr;
}

void push_effect(lua_State* L, forma::emu_api::Effect effect)
{
    lua_pushstring(L, effect_name(effect));
}

int l_available(lua_State* L)
{
    lua_pushboolean(L, EmuBridge::Api() != nullptr);
    return 1;
}

int l_get(lua_State* L)
{
    char name[K_NAME_MAX]{};
    if (!name_arg(L, 1, name))
    {
        luaL_error(L, "emu.get: flag name must be 1..%u bytes", static_cast<unsigned>(K_NAME_MAX - 1));
        return 0;
    }

    const Api* api = EmuBridge::Api();
    if (!api)
    {
        lua_pushnil(L);
        return 1;
    }

    const int value = api->flag_get(name);
    if (value < 0)
    {
        lua_pushnil(L);
        return 1;
    }
    lua_pushboolean(L, value != 0);
    return 1;
}

int l_set(lua_State* L)
{
    char name[K_NAME_MAX]{};
    if (!name_arg(L, 1, name))
    {
        luaL_error(L, "emu.set: flag name must be 1..%u bytes", static_cast<unsigned>(K_NAME_MAX - 1));
        return 0;
    }
    luaL_checktype(L, 2, LUA_TBOOLEAN);
    const bool value = lua_toboolean(L, 2) != 0;

    const Api* api = EmuBridge::Api();
    if (!api)
    {
        luaL_error(L, "emu.set: no emulator attached");
        return 0;
    }
    const FlagInfo* flag = find_flag(api, name);
    if (!flag)
    {
        luaL_error(L, "emu.set: unknown flag '%s'", name);
        return 0;
    }

    const int result = api->flag_set(name, value ? 1 : 0);
    if (result == forma::emu_api::FLAG_UNKNOWN)
    {
        luaL_error(L, "emu.set: emulator no longer knows '%s'", name);
        return 0;
    }
    if (result == forma::emu_api::FLAG_REJECTED)
    {
        luaL_error(L, "emu.set: '%s' rejected", name);
        return 0;
    }

    lua_pushboolean(L, true);
    push_effect(L, flag->effect);
    return 2;
}

int l_toggle(lua_State* L)
{
    char name[K_NAME_MAX]{};
    if (!name_arg(L, 1, name))
    {
        luaL_error(L, "emu.toggle: flag name must be 1..%u bytes", static_cast<unsigned>(K_NAME_MAX - 1));
        return 0;
    }

    const Api* api = EmuBridge::Api();
    if (!api)
    {
        luaL_error(L, "emu.toggle: no emulator attached");
        return 0;
    }
    const FlagInfo* flag = find_flag(api, name);
    if (!flag)
    {
        luaL_error(L, "emu.toggle: unknown flag '%s'", name);
        return 0;
    }

    const int current = api->flag_get(name);
    if (current < 0)
    {
        luaL_error(L, "emu.toggle: '%s' unreadable", name);
        return 0;
    }
    const bool next = current == 0;

    const int result = api->flag_set(name, next ? 1 : 0);
    if (result < 0)
    {
        luaL_error(L, "emu.toggle: '%s' rejected", name);
        return 0;
    }

    lua_pushboolean(L, next);
    push_effect(L, flag->effect);
    return 2;
}

int l_list(lua_State* L)
{
    lua_newtable(L);

    const Api* api = EmuBridge::Api();
    if (!api)
        return 1;

    for (uint32_t i = 0; i < api->flag_count; i++)
    {
        const FlagInfo& flag = api->flags[i];
        if (!flag.name)
            continue;

        lua_newtable(L);
        lua_pushboolean(L, api->flag_get(flag.name) > 0);
        lua_setfield(L, -2, "value");
        push_effect(L, flag.effect);
        lua_setfield(L, -2, "effect");
        lua_pushstring(L, flag.note ? flag.note : "");
        lua_setfield(L, -2, "note");
        lua_setfield(L, -2, flag.name);
    }
    return 1;
}

int l_seed(lua_State* L)
{
    const Api* api = EmuBridge::Api();
    if (!api)
    {
        luaL_error(L, "emu.seed: no emulator attached");
        return 0;
    }

    if (lua_gettop(L) == 0 || lua_isnil(L, 1))
    {
        if (!api->seed)
        {
            luaL_error(L, "emu.seed: emulator has no seed getter");
            return 0;
        }
        lua_pushnumber(L, static_cast<double>(api->seed()));
        return 1;
    }

    size_t len = 0;
    const char* profile = luaL_checklstring(L, 1, &len);
    if (len == 0 || len > 255)
    {
        luaL_error(L, "emu.seed: profile must be 1..255 bytes");
        return 0;
    }
    if (!api->seed_set)
    {
        luaL_error(L, "emu.seed: emulator has no seed setter");
        return 0;
    }
    if (api->seed_set(profile) != 1)
    {
        luaL_error(L, "emu.seed: profile rejected");
        return 0;
    }

    lua_pushboolean(L, true);
    lua_pushstring(L, "next_attach");
    return 2;
}

int l_console(lua_State* L)
{
    const Api* api = EmuBridge::Api();
    if (!api || !api->console)
    {
        luaL_error(L, "emu.console: no emulator attached");
        return 0;
    }

    int request = -1;
    if (lua_gettop(L) >= 1 && !lua_isnil(L, 1))
    {
        luaL_checktype(L, 1, LUA_TBOOLEAN);
        request = lua_toboolean(L, 1) != 0 ? 1 : 0;
    }

    const int state = api->console(request);
    if (state == -2)
    {
        luaL_error(L, "emu.console: console driver unavailable");
        return 0;
    }
    lua_pushboolean(L, state == 1);
    return 1;
}

int l_status(lua_State* L)
{
    const Api* api = EmuBridge::Api();
    if (!api || !api->status)
    {
        lua_pushstring(L, "");
        return 1;
    }
    char buf[K_STATUS_MAX]{};
    const int n = api->status(buf, static_cast<uint32_t>(sizeof(buf)));
    buf[sizeof(buf) - 1] = '\0';
    lua_pushstring(L, n > 0 ? buf : "");
    return 1;
}

int l_module(lua_State* L)
{
    const Api* api = EmuBridge::Api();
    lua_pushstring(L, (api && api->module_status) ? api->module_status() : "not_attached");
    return 1;
}

int l_version(lua_State* L)
{
    const Api* api = EmuBridge::Api();
    lua_pushnumber(L, static_cast<double>(api ? api->version : 0));
    return 1;
}

int l_build(lua_State* L)
{
    const Api* api = EmuBridge::Api();
    lua_pushstring(L, (api && api->build) ? api->build : "");
    return 1;
}

int l_emulator_info(lua_State* L)
{
    const Api* api = EmuBridge::Api();
    const forma::emu_api::ApiV2* api2 = EmuBridge::ApiV2();
    lua_newtable(L);
    lua_pushboolean(L, api != nullptr);
    lua_setfield(L, -2, "attached");
    lua_pushstring(L, (api && api->build) ? api->build : "");
    lua_setfield(L, -2, "build");
    lua_pushnumber(L, static_cast<double>(api ? api->version : 0));
    lua_setfield(L, -2, "version");
    lua_pushnumber(L, static_cast<double>(api ? api->flag_count : 0));
    lua_setfield(L, -2, "flag_count");
    lua_pushnumber(L, static_cast<double>(api && api->seed ? api->seed() : 0));
    lua_setfield(L, -2, "seed");
    lua_pushstring(L, (api && api->module_status) ? api->module_status() : "not_attached");
    lua_setfield(L, -2, "module_status");
    lua_pushboolean(L, api2 != nullptr);
    lua_setfield(L, -2, "v2");
    if (api2)
    {
        lua_pushnumber(L, static_cast<double>(api2->discovered_mask ? api2->discovered_mask() : 0));
        lua_setfield(L, -2, "discovered_mask");
        lua_pushstring(L, api2->module_trust_state ? api2->module_trust_state() : "");
        lua_setfield(L, -2, "module_trust");
        if (api2->selftest)
        {
            char buf[1024]{};
            const int fails = api2->selftest(buf, static_cast<uint32_t>(sizeof(buf)));
            buf[sizeof(buf) - 1] = '\0';
            lua_pushstring(L, buf);
            lua_setfield(L, -2, "selftest");
            lua_pushnumber(L, static_cast<double>(fails));
            lua_setfield(L, -2, "selftest_fails");
        }
    }
    return 1;
}

int l_selftest(lua_State* L)
{
    const forma::emu_api::ApiV2* api2 = EmuBridge::ApiV2();
    if (!api2 || !api2->selftest)
    {
        lua_pushnil(L);
        lua_pushstring(L, "emulator v2 selftest unavailable");
        return 2;
    }
    char buf[1024]{};
    const int fails = api2->selftest(buf, static_cast<uint32_t>(sizeof(buf)));
    buf[sizeof(buf) - 1] = '\0';
    lua_pushstring(L, buf);
    lua_pushnumber(L, static_cast<double>(fails));
    return 2;
}
} // namespace

void register_lib(lua_State* L)
{
    if (!L)
        return;

    lua_newtable(L);
    Environment->make_table_function(L, ("available"), l_available, funcnameinc++);
    Environment->make_table_function(L, ("get"), l_get, funcnameinc++);
    Environment->make_table_function(L, ("set"), l_set, funcnameinc++);
    Environment->make_table_function(L, ("toggle"), l_toggle, funcnameinc++);
    Environment->make_table_function(L, ("list"), l_list, funcnameinc++);
    Environment->make_table_function(L, ("seed"), l_seed, funcnameinc++);
    Environment->make_table_function(L, ("console"), l_console, funcnameinc++);
    Environment->make_table_function(L, ("status"), l_status, funcnameinc++);
    Environment->make_table_function(L, ("module"), l_module, funcnameinc++);
    Environment->make_table_function(L, ("version"), l_version, funcnameinc++);
    Environment->make_table_function(L, ("build"), l_build, funcnameinc++);
    Environment->make_table_function(L, ("getemulatorinfo"), l_emulator_info, funcnameinc++);
    Environment->make_table_function(L, ("selftest"), l_selftest, funcnameinc++);
    lua_setglobal(L, ("emu"));

    LOGF("Emu", "register_lib: attached=%d", EmuBridge::Api() ? 1 : 0);
}
} // namespace Emu
