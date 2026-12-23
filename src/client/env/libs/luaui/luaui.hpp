#pragma once

#include <lstate.h>
#include <lualib.h>

namespace Luaui
{
static int funcnameinc = 0;

void register_lib(lua_State* L);

// Called once per rendered frame from Present (render thread): publishes the
// frame counter and the mouse position for the Lua-side queries.
void note_frame(float mouseX, float mouseY);

// Called from the scheduler tick on the Lua thread: runs the ImGui.OnRender
// callback, which rebuilds the immediate-mode instructions for the next frame.
void run_on_render(lua_State* L);
} // namespace Luaui
