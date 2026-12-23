#include "client/env/libs/luaui/luaui.hpp"

#include "client/env/env.hpp"
#include "client/env/libs/drawing/drawing.hpp"
#include "client/env/libs/drawing/helpers/drawfont.hpp"
#include "core/diagnostics/log.hpp"
#include "renderer/graphics.hpp"
#include "renderer/ui/ui.hpp"

#include <imgui.h>
#include <lapi.h>
#include <lobject.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace Luaui
{
namespace
{
using module::core::graphics::ui::ui_instruction_t;

struct WindowUD
{
    std::string name;
    bool alive = true;
};

constexpr const char* kWindowMeta = "ImGuiWindow";

// Callback refs owned by each window, so destroy can release them.
std::mutex g_refMutex;
std::unordered_map<std::string, std::vector<int>> g_windowRefs;
std::unordered_map<std::string, int> g_openWindows;

// Immediate-mode layer: Begin/End select a window, OnRender rebuilds it every
// frame, and note_frame publishes per-frame read-only values.
int g_onRenderRef = LUA_NOREF;
std::string g_currentWindow;
std::string g_lastWindow;

// Queries called outside the OnRender build read the window that was built
// last, so they keep returning the latest rendered state.
const char* window_key()
{
    return (g_currentWindow.empty() ? g_lastWindow : g_currentWindow).c_str();
}
// Scope stacks of the frame being built; End() closes leftovers so the
// renderer's ImGui stack can never be left unbalanced.
int g_childDepth = 0;
int g_styleDepth = 0;
int g_fontDepth = 0;
int g_itemWidthDepth = 0;
int g_menuBarDepth = 0;
int g_menuDepth = 0;
int g_tableDepth = 0;
int g_styleVarDepth = 0;
int g_textWrapDepth = 0;
int g_itemCount = 0;
int g_groupDepth = 0;
int g_tooltipDepth = 0;
int g_clipRectDepth = 0;
int g_allowFocusDepth = 0;
std::vector<bool> g_popupStack;
std::vector<bool> g_listBoxStack;
std::vector<bool> g_comboStack;
std::vector<bool> g_dragSourceDepth;
std::vector<bool> g_dragTargetDepth;
int g_itemFlagDepth = 0;
std::atomic<uint64_t> g_frameCount{0};
std::atomic<float> g_mouseX{0.f};
std::atomic<float> g_mouseY{0.f};

void clear_window(lua_State* L, const std::string& name, bool releaseRefs)
{
    {
        std::lock_guard<std::mutex> lock(module::core::graphics::ui::ui_queue_mutex);
        auto& q = module::core::graphics::ui::ui_queue;
        for (auto it = q.begin(); it != q.end();)
        {
            if (it->ui_title == name)
                it = q.erase(it);
            else
                ++it;
        }
    }
    if (!releaseRefs)
        return;
    std::lock_guard<std::mutex> lock(g_refMutex);
    auto it = g_windowRefs.find(name);
    if (it != g_windowRefs.end())
    {
        for (int ref : it->second)
            lua_unref(L, ref);
        g_windowRefs.erase(it);
    }
}

WindowUD* current_window()
{
    static thread_local WindowUD window;
    window.name = g_currentWindow.empty() ? "ImGui" : g_currentWindow;
    window.alive = true;
    return &window;
}

WindowUD* get_window(lua_State* L, int idx)
{
    void* ud = lua_touserdata(L, idx);
    if (!ud)
        return nullptr;
    if (!lua_getmetatable(L, idx))
        return nullptr;
    luaL_getmetatable(L, kWindowMeta);
    const bool ok = lua_rawequal(L, -1, -2) != 0;
    lua_pop(L, 2);
    return ok ? static_cast<WindowUD*>(ud) : nullptr;
}

void keep_ref(WindowUD* w, int ref)
{
    if (ref == LUA_NOREF || ref == LUA_REFNIL)
        return;
    std::lock_guard<std::mutex> lock(g_refMutex);
    g_windowRefs[w->name].push_back(ref);
}

int callback_ref(lua_State* L, int idx)
{
    if (lua_isnoneornil(L, idx) || !lua_isfunction(L, idx))
        return LUA_NOREF;
    lua_pushvalue(L, idx);
    const int ref = lua_ref(L, -1);
    lua_pop(L, 1);
    return ref;
}

// Appends one instruction; returns nothing (the queue owns it).
void enqueue(WindowUD* w, const ui_instruction_t& inst)
{
    // Count item-producing instructions in build order: IsItemHovered maps
    // the Nth item to the Nth hover entry the render thread records.
    switch (inst.type)
    {
    case ui_instruction_t::BUTTON:
    case ui_instruction_t::CHECKBOX:
    case ui_instruction_t::INPUT:
    case ui_instruction_t::SLIDER:
    case ui_instruction_t::LISTBOX:
    case ui_instruction_t::COMBO:
    case ui_instruction_t::COLOR_PICKER:
    case ui_instruction_t::SELECTABLE:
    case ui_instruction_t::RADIO:
    case ui_instruction_t::MENU_ITEM:
    case ui_instruction_t::TABITEM:
    case ui_instruction_t::IMAGE_BUTTON:
    case ui_instruction_t::TAB_ITEM_BUTTON:
        ++g_itemCount;
        break;
    default:
        break;
    }
    std::lock_guard<std::mutex> lock(module::core::graphics::ui::ui_queue_mutex);
    module::core::graphics::ui::ui_queue.push_back(inst);
}

ui_instruction_t base(WindowUD* w, ui_instruction_t::Type type)
{
    ui_instruction_t inst;
    inst.type = type;
    inst.ui_title = w->name;
    return inst;
}

const char* opt_str(lua_State* L, int idx, const char* def = "")
{
    if (lua_isnoneornil(L, idx))
        return def;
    return luaL_checkstring(L, idx);
}

bool read_vec2(lua_State* L, int idx, float& x, float& y);
bool read_color4(lua_State* L, int idx, float out[4]);

std::vector<std::string> read_items(lua_State* L, int idx)
{
    std::vector<std::string> items;
    if (!lua_istable(L, idx))
        luaL_typeerror(L, idx, ("table"));
    const int n = (int)lua_objlen(L, idx);
    if (n > 4096)
        luaL_argerror(L, idx, ("too many items"));
    for (int i = 1; i <= n; ++i)
    {
        lua_rawgeti(L, idx, i);
        const char* s = luaL_checkstring(L, -1);
        items.emplace_back(s);
        lua_pop(L, 1);
    }
    return items;
}

int window_destroy(lua_State* L)
{
    WindowUD* w = get_window(L, 1);
    if (!w)
        luaL_argerror(L, 1, ("ImGuiWindow expected"));
    if (!w->alive)
        return 0;
    {
        std::lock_guard<std::mutex> lock(module::core::graphics::ui::ui_queue_mutex);
        auto& q = module::core::graphics::ui::ui_queue;
        for (auto it = q.begin(); it != q.end();)
        {
            if (it->ui_title == w->name)
                it = q.erase(it);
            else
                ++it;
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_refMutex);
        auto it = g_windowRefs.find(w->name);
        if (it != g_windowRefs.end())
        {
            for (int ref : it->second)
                lua_unref(L, ref);
            g_windowRefs.erase(it);
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_refMutex);
        auto it = g_openWindows.find(w->name);
        if (it != g_openWindows.end())
        {
            if (--it->second <= 0)
                g_openWindows.erase(it);
        }
    }
    w->alive = false;
    return 0;
}

// Method body: self at 1, widget arguments at 2.., key name in upvalue 1.
// Returns the window so calls chain (w:Text("x"):Separator()).
int window_method(lua_State* L)
{
    WindowUD* w = get_window(L, 1);
    const char* key = lua_tostring(L, lua_upvalueindex(1));
    if (!w)
        luaL_argerror(L, 1, ("ImGuiWindow expected"));
    if (!key)
        return 0;
    if (!w->alive)
    {
        if (strcmp(key, ("destroy")) == 0 || strcmp(key, ("Destroy")) == 0)
        {
            lua_pushvalue(L, 1);
            window_destroy(L);
            return 0;
        }
        luaL_error(L, ("ImGuiWindow has been destroyed"));
        return 0;
    }

    if (strcmp(key, ("Text")) == 0)
    {
        ui_instruction_t inst = base(w, ui_instruction_t::TEXT);
        inst.text_content = opt_str(L, 2);
        enqueue(w, inst);
    }
    else if (strcmp(key, ("Button")) == 0)
    {
        ui_instruction_t inst = base(w, ui_instruction_t::BUTTON);
        inst.button_title = opt_str(L, 2);
        const int ref = callback_ref(L, 3);
        inst.button_callback = ref;
        enqueue(w, inst);
        keep_ref(w, ref);
    }
    else if (strcmp(key, ("Checkbox")) == 0)
    {
        ui_instruction_t inst = base(w, ui_instruction_t::CHECKBOX);
        inst.checkbox_title = opt_str(L, 2);
        inst.checkbox_value = lua_toboolean(L, 3) != 0;
        const int ref = callback_ref(L, lua_isfunction(L, 4) ? 4 : 3);
        inst.checkbox_callback = ref;
        enqueue(w, inst);
        keep_ref(w, ref);
    }
    else if (strcmp(key, ("InputText")) == 0)
    {
        ui_instruction_t inst = base(w, ui_instruction_t::INPUT);
        inst.input_title = opt_str(L, 2);
        if (!lua_isnoneornil(L, 3))
            inst.input_text = luaL_checkstring(L, 3);
        else
            inst.input_text = "";
        const int ref = callback_ref(L, lua_isfunction(L, 4) ? 4 : 3);
        inst.input_callback = ref;
        enqueue(w, inst);
        keep_ref(w, ref);
    }
    else if (strcmp(key, ("SliderFloat")) == 0 || strcmp(key, ("SliderInt")) == 0)
    {
        ui_instruction_t inst = base(w, ui_instruction_t::SLIDER);
        inst.slider_title = luaL_checkstring(L, 2);
        inst.slider_value = (float)luaL_checknumber(L, 3);
        inst.slider_min = (float)luaL_checknumber(L, 4);
        inst.slider_max = (float)luaL_checknumber(L, 5);
        inst.slider_int = strcmp(key, ("SliderInt")) == 0;
        const int ref = callback_ref(L, 6);
        inst.slider_callback = ref;
        enqueue(w, inst);
        keep_ref(w, ref);
    }
    else if (strcmp(key, ("Combo")) == 0)
    {
        ui_instruction_t inst = base(w, ui_instruction_t::COMBO);
        inst.combo_title = opt_str(L, 2);
        inst.items = read_items(L, 3);
        const int ref = callback_ref(L, 4);
        inst.combo_callback = ref;
        enqueue(w, inst);
        keep_ref(w, ref);
    }
    else if (strcmp(key, ("ListBox")) == 0)
    {
        ui_instruction_t inst = base(w, ui_instruction_t::LISTBOX);
        inst.listbox_title = opt_str(L, 2);
        inst.items = read_items(L, 3);
        const int ref = callback_ref(L, 4);
        inst.listbox_callback = ref;
        enqueue(w, inst);
        keep_ref(w, ref);
    }
    else if (strcmp(key, ("ColorPicker")) == 0)
    {
        ui_instruction_t inst = base(w, ui_instruction_t::COLOR_PICKER);
        inst.text_title = luaL_checkstring(L, 2);
        inst.color[0] = (float)luaL_optnumber(L, 3, 1.0);
        inst.color[1] = (float)luaL_optnumber(L, 4, 1.0);
        inst.color[2] = (float)luaL_optnumber(L, 5, 1.0);
        inst.color[3] = (float)luaL_optnumber(L, 6, 1.0);
        const int ref = callback_ref(L, lua_isfunction(L, 7) ? 7 : 3);
        inst.color_callback = ref;
        enqueue(w, inst);
        keep_ref(w, ref);
    }
    else if (strcmp(key, ("ProgressBar")) == 0)
    {
        ui_instruction_t inst = base(w, ui_instruction_t::PROGRESS_BAR);
        float v = (float)luaL_checknumber(L, 2);
        inst.progress_value = v < 0.f ? 0.f : (v > 1.f ? 1.f : v);
        enqueue(w, inst);
    }
    else if (strcmp(key, ("Separator")) == 0)
        enqueue(w, base(w, ui_instruction_t::SEPARATOR));
    else if (strcmp(key, ("SameLine")) == 0)
        enqueue(w, base(w, ui_instruction_t::SAME_LINE));
    else if (strcmp(key, ("Spacing")) == 0)
        enqueue(w, base(w, ui_instruction_t::SPACING));
    else if (strcmp(key, ("CollapsingHeader")) == 0)
    {
        ui_instruction_t begin = base(w, ui_instruction_t::TREE_NODE_BEGIN);
        begin.treename_title = opt_str(L, 2);
        enqueue(w, begin);
        if (lua_isfunction(L, 3))
        {
            lua_pushvalue(L, 3);
            lua_pushvalue(L, 1);
            if (lua_pcall(L, 1, 0, 0) != LUA_OK)
                lua_pop(L, 1);
        }
        enqueue(w, base(w, ui_instruction_t::TREE_NODE_END));
    }
    else if (strcmp(key, ("Tooltip")) == 0)
    {
        ui_instruction_t inst = base(w, ui_instruction_t::TOOLTIP);
        inst.tooltip_text = opt_str(L, 2);
        enqueue(w, inst);
    }
    else if (strcmp(key, ("Columns")) == 0)
    {
        ui_instruction_t inst = base(w, ui_instruction_t::COLUMNS);
        const int n = (int)luaL_optinteger(L, 2, 1);
        inst.columns_count = n < 1 ? 1 : (n > 8 ? 8 : n);
        enqueue(w, inst);
    }
    else if (strcmp(key, ("NextColumn")) == 0)
        enqueue(w, base(w, ui_instruction_t::NEXT_COLUMN));
    else if (strcmp(key, ("TabBar")) == 0)
    {
        ui_instruction_t inst = base(w, ui_instruction_t::TABBAR);
        inst.tabbar_title = opt_str(L, 2);
        enqueue(w, inst);
    }
    else if (strcmp(key, ("TabItem")) == 0)
    {
        ui_instruction_t inst = base(w, ui_instruction_t::TABITEM);
        inst.tabitem_title = opt_str(L, 2);
        inst.parent_tabbar = opt_str(L, 3);
        enqueue(w, inst);
    }
    else if (strcmp(key, ("clear")) == 0)
    {
        std::lock_guard<std::mutex> lock(module::core::graphics::ui::ui_queue_mutex);
        auto& q = module::core::graphics::ui::ui_queue;
        for (auto it = q.begin(); it != q.end();)
        {
            if (it->ui_title == w->name)
                it = q.erase(it);
            else
                ++it;
        }
    }
    else if (strcmp(key, ("destroy")) == 0 || strcmp(key, ("Destroy")) == 0)
    {
        lua_pushvalue(L, 1);
        window_destroy(L);
        return 0;
    }
    else
    {
        lua_pushnil(L);
        return 1;
    }

    // Widgets return the window for chaining.
    lua_pushvalue(L, 1);
    return 1;
}

// __index: properties resolve immediately, methods come back as callables.
int window_index(lua_State* L)
{
    WindowUD* w = get_window(L, 1);
    const char* key = luaL_checkstring(L, 2);
    if (!w || !key)
    {
        lua_pushnil(L);
        return 1;
    }
    if (strcmp(key, ("Name")) == 0)
    {
        lua_pushlstring(L, w->name.data(), w->name.size());
        return 1;
    }
    if (!w->alive)
    {
        if (strcmp(key, ("destroy")) == 0 || strcmp(key, ("Destroy")) == 0)
        {
            lua_pushstring(L, key);
            lua_pushcclosure(L, window_method, ("ImGuiWindow.method"), 1);
            return 1;
        }
        lua_pushnil(L);
        return 1;
    }
    lua_pushstring(L, key);
    lua_pushcclosure(L, window_method, ("ImGuiWindow.method"), 1);
    return 1;
}

int window_tostring(lua_State* L)
{
    WindowUD* w = get_window(L, 1);
    lua_pushfstring(L, "ImGuiWindow(%s)", w ? w->name.c_str() : "?");
    return 1;
}

int window_gc(lua_State* L)
{
    WindowUD* w = get_window(L, 1);
    if (w)
        w->~WindowUD();
    return 0;
}

void ensure_meta(lua_State* L)
{
    luaL_getmetatable(L, kWindowMeta);
    if (!lua_isnil(L, -1))
    {
        lua_pop(L, 1);
        return;
    }
    lua_pop(L, 1);
    luaL_newmetatable(L, kWindowMeta);
    lua_pushcfunction(L, window_index, ("__index"));
    lua_setfield(L, -2, ("__index"));
    lua_pushcfunction(L, window_tostring, ("__tostring"));
    lua_setfield(L, -2, ("__tostring"));
    lua_pushcfunction(L, window_gc, ("__gc"));
    lua_setfield(L, -2, ("__gc"));
    lua_pushstring(L, kWindowMeta);
    lua_setfield(L, -2, ("__type"));
    lua_pushstring(L, kWindowMeta);
    lua_setfield(L, -2, ("__name"));
    lua_pop(L, 1);
}

int imgui_create(lua_State* L)
{
    const char* name = (lua_isnoneornil(L, 1)) ? "REAL_IM_UI" : luaL_checkstring(L, 1);
    {
        std::lock_guard<std::mutex> lock(g_refMutex);
        if (g_openWindows.find(name) != g_openWindows.end())
            luaL_error(L, "imgui.create: window '%s' already exists", name);
        ++g_openWindows[name];
    }
    ensure_meta(L);
    WindowUD* w = new (lua_newuserdata(L, sizeof(WindowUD))) WindowUD{name, true};
    (void)w;
    luaL_getmetatable(L, kWindowMeta);
    lua_setmetatable(L, -2);
    return 1;
}

int imgui_setvsync(lua_State* L)
{
    if (lua_isnoneornil(L, 1))
        module::core::graphics::c_graphics::vsync_override = -1;
    else
        module::core::graphics::c_graphics::vsync_override = lua_toboolean(L, 1) ? 1 : 0;
    return 0;
}

// --- Immediate-mode API (ImGui.Begin/End + widgets) ---
// The Lua thread never touches ImGui: Begin selects a window, each call
// appends an instruction that the render thread replays, and OnRender reruns
// the callback every frame so the set stays fresh.
int imgui_begin(lua_State* L)
{
    const char* name = luaL_checkstring(L, 1);
    clear_window(L, name, true);
    g_currentWindow = name;
    g_lastWindow = name;
    // A new frame starts with an empty scope stack (End() auto-closes the
    // previous frame's leftovers).
    g_childDepth = g_styleDepth = g_fontDepth = 0;
    g_itemWidthDepth = g_menuBarDepth = g_menuDepth = g_tableDepth = 0;
    g_styleVarDepth = 0;
    g_textWrapDepth = 0;
    g_itemCount = 0;
    g_groupDepth = 0;
    g_tooltipDepth = 0;
    g_clipRectDepth = 0;
    g_allowFocusDepth = 0;
    g_popupStack.clear();
    g_listBoxStack.clear();
    g_comboStack.clear();
    g_dragSourceDepth.clear();
    g_dragTargetDepth.clear();
    g_itemFlagDepth = 0;
    return 0;
}

void push_scope_instruction(ui_instruction_t::Type type)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, type));
}

int imgui_end(lua_State* L)
{
    (void)L;
    while (g_childDepth > 0)
    {
        push_scope_instruction(ui_instruction_t::END_CHILD);
        --g_childDepth;
    }
    while (g_styleDepth > 0)
    {
        push_scope_instruction(ui_instruction_t::POP_STYLE_COLOR);
        --g_styleDepth;
    }
    while (g_fontDepth > 0)
    {
        push_scope_instruction(ui_instruction_t::POP_FONT);
        --g_fontDepth;
    }
    while (g_tableDepth > 0)
    {
        push_scope_instruction(ui_instruction_t::END_TABLE);
        --g_tableDepth;
    }
    while (g_menuDepth > 0)
    {
        push_scope_instruction(ui_instruction_t::END_MENU);
        --g_menuDepth;
    }
    while (g_menuBarDepth > 0)
    {
        push_scope_instruction(ui_instruction_t::END_MENU_BAR);
        --g_menuBarDepth;
    }
    while (g_itemWidthDepth > 0)
    {
        push_scope_instruction(ui_instruction_t::POP_ITEM_WIDTH);
        --g_itemWidthDepth;
    }
    while (!g_popupStack.empty())
    {
        push_scope_instruction(ui_instruction_t::END_POPUP);
        g_popupStack.pop_back();
    }
    while (g_styleVarDepth > 0)
    {
        push_scope_instruction(ui_instruction_t::POP_STYLE_VAR);
        --g_styleVarDepth;
    }
    while (g_textWrapDepth > 0)
    {
        push_scope_instruction(ui_instruction_t::POP_TEXT_WRAP);
        --g_textWrapDepth;
    }
    while (!g_listBoxStack.empty())
    {
        push_scope_instruction(ui_instruction_t::END_LIST_BOX);
        g_listBoxStack.pop_back();
    }
    while (g_tooltipDepth > 0)
    {
        push_scope_instruction(ui_instruction_t::END_TOOLTIP);
        --g_tooltipDepth;
    }
    while (g_groupDepth > 0)
    {
        push_scope_instruction(ui_instruction_t::END_GROUP);
        --g_groupDepth;
    }
    while (!g_comboStack.empty())
    {
        push_scope_instruction(ui_instruction_t::END_COMBO);
        g_comboStack.pop_back();
    }
    while (g_itemFlagDepth > 0)
    {
        push_scope_instruction(ui_instruction_t::POP_ITEM_FLAG);
        --g_itemFlagDepth;
    }
    while (!g_dragTargetDepth.empty())
    {
        push_scope_instruction(ui_instruction_t::END_DRAG_TARGET);
        g_dragTargetDepth.pop_back();
    }
    while (!g_dragSourceDepth.empty())
    {
        push_scope_instruction(ui_instruction_t::END_DRAG_SOURCE);
        g_dragSourceDepth.pop_back();
    }
    while (g_allowFocusDepth > 0)
    {
        push_scope_instruction(ui_instruction_t::POP_ALLOW_KEYBOARD_FOCUS);
        --g_allowFocusDepth;
    }
    while (g_clipRectDepth > 0)
    {
        push_scope_instruction(ui_instruction_t::POP_CLIP_RECT);
        --g_clipRectDepth;
    }
    g_currentWindow.clear();
    return 0;
}

int imgui_pushcliprect(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::PUSH_CLIP_RECT);
    inst.window_pos[0] = (float)luaL_checknumber(L, 1);
    inst.window_pos[1] = (float)luaL_checknumber(L, 2);
    inst.window_size[0] = (float)luaL_checknumber(L, 3);
    inst.window_size[1] = (float)luaL_checknumber(L, 4);
    inst.window_flag = lua_toboolean(L, 5) != 0;
    enqueue(w, inst);
    ++g_clipRectDepth;
    return 0;
}

int imgui_popcliprect(lua_State* L)
{
    if (g_clipRectDepth <= 0)
        luaL_error(L, "PopClipRect without a matching PushClipRect");
    push_scope_instruction(ui_instruction_t::POP_CLIP_RECT);
    --g_clipRectDepth;
    return 0;
}

int imgui_setscrollherex(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_SCROLL_HERE_X);
    inst.float_value = (float)luaL_optnumber(L, 1, 0.5);
    enqueue(w, inst);
    return 0;
}

int imgui_pushallowfocus(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::PUSH_ALLOW_KEYBOARD_FOCUS);
    inst.window_flag = lua_toboolean(L, 1) != 0;
    enqueue(w, inst);
    ++g_allowFocusDepth;
    return 0;
}

int imgui_popallowfocus(lua_State* L)
{
    if (g_allowFocusDepth <= 0)
        luaL_error(L, "PopAllowKeyboardFocus without a matching PushAllowKeyboardFocus");
    push_scope_instruction(ui_instruction_t::POP_ALLOW_KEYBOARD_FOCUS);
    --g_allowFocusDepth;
    return 0;
}

int imgui_tablesetcolumnindex(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TABLE_SET_COLUMN_INDEX);
    inst.style_index = (int)luaL_checkinteger(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_tablesetupscrollfreeze(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TABLE_SETUP_SCROLL_FREEZE);
    inst.columns_count = (int)luaL_checkinteger(L, 1);
    inst.table_columns = (int)luaL_checkinteger(L, 2);
    enqueue(w, inst);
    return 0;
}

int imgui_tablegetcolumnflags(lua_State* L)
{
    const int column = (int)luaL_optinteger(L, 1, -1);
    lua_pushinteger(L, module::core::graphics::ui::lua_table_column_flags(window_key(), column));
    return 1;
}

int imgui_iswindowappearing(lua_State* L)
{
    lua_pushboolean(L, module::core::graphics::ui::lua_window_appearing(window_key()));
    return 1;
}

int imgui_iswindowcollapsed(lua_State* L)
{
    lua_pushboolean(L, module::core::graphics::ui::lua_window_collapsed(window_key()));
    return 1;
}

int imgui_getmousecursor(lua_State* L)
{
    lua_pushinteger(L, module::core::graphics::ui::lua_mouse_cursor());
    return 1;
}

int imgui_begingroup(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::BEGIN_GROUP));
    ++g_groupDepth;
    return 0;
}

int imgui_endgroup(lua_State* L)
{
    if (g_groupDepth <= 0)
        luaL_error(L, "EndGroup without a matching BeginGroup");
    push_scope_instruction(ui_instruction_t::END_GROUP);
    --g_groupDepth;
    return 0;
}

int imgui_beginlistbox(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::BEGIN_LIST_BOX);
    inst.menu_title = luaL_checkstring(L, 1);
    float sx = 0.f, sy = 0.f;
    if (read_vec2(L, 2, sx, sy))
    {
        inst.child_size[0] = sx;
        inst.child_size[1] = sy;
    }
    enqueue(w, inst);
    g_listBoxStack.push_back(true);
    return 0;
}

int imgui_endlistbox(lua_State* L)
{
    if (g_listBoxStack.empty())
        luaL_error(L, "EndListBox without a matching BeginListBox");
    push_scope_instruction(ui_instruction_t::END_LIST_BOX);
    g_listBoxStack.pop_back();
    return 0;
}

int imgui_begintooltip(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::BEGIN_TOOLTIP));
    ++g_tooltipDepth;
    return 0;
}

int imgui_endtooltip(lua_State* L)
{
    if (g_tooltipDepth <= 0)
        luaL_error(L, "EndTooltip without a matching BeginTooltip");
    push_scope_instruction(ui_instruction_t::END_TOOLTIP);
    --g_tooltipDepth;
    return 0;
}

int imgui_setnextwindowcontentsize(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_WINDOW_CONTENT_SIZE);
    inst.window_size[0] = (float)luaL_checknumber(L, 1);
    inst.window_size[1] = (float)luaL_checknumber(L, 2);
    enqueue(w, inst);
    return 0;
}

int imgui_setitemallowoverlap(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::SET_ITEM_ALLOW_OVERLAP));
    return 0;
}

int imgui_colorbutton(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::COLOR_BUTTON);
    inst.text_title = luaL_checkstring(L, 1);
    if (lua_istable(L, 2))
        read_color4(L, 2, inst.color);
    else
    {
        inst.color[0] = (float)luaL_optnumber(L, 2, 1.0);
        inst.color[1] = (float)luaL_optnumber(L, 3, 1.0);
        inst.color[2] = (float)luaL_optnumber(L, 4, 1.0);
        inst.color[3] = (float)luaL_optnumber(L, 5, 1.0);
    }
    const int ref = callback_ref(L, lua_istable(L, 2) ? 3 : 6);
    inst.button_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_setnextwindowbgalpha(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_WINDOW_BG_ALPHA);
    inst.float_value = (float)luaL_checknumber(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_pushtextwrappos(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::PUSH_TEXT_WRAP);
    inst.float_value = (float)luaL_optnumber(L, 1, 0.0);
    enqueue(w, inst);
    ++g_textWrapDepth;
    return 0;
}

int imgui_poptextwrappos(lua_State* L)
{
    if (g_textWrapDepth <= 0)
        luaL_error(L, "PopTextWrapPos without a matching PushTextWrapPos");
    push_scope_instruction(ui_instruction_t::POP_TEXT_WRAP);
    --g_textWrapDepth;
    return 0;
}

int imgui_setkeyboardfocushere(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::KEYBOARD_FOCUS));
    return 0;
}

int imgui_isitemhovered(lua_State* L)
{
    lua_pushboolean(L, module::core::graphics::ui::lua_item_hovered(window_key(), g_itemCount));
    return 1;
}

int imgui_isitemflag(lua_State* L, int which)
{
    lua_pushboolean(L, module::core::graphics::ui::lua_item_flag(window_key(), g_itemCount, which) != 0);
    return 1;
}

int imgui_isitemactive(lua_State* L)
{
    return imgui_isitemflag(L, 1);
}

int imgui_isitemclicked(lua_State* L)
{
    return imgui_isitemflag(L, 2);
}

int imgui_isitemedited(lua_State* L)
{
    return imgui_isitemflag(L, 3);
}

int imgui_isitemfocused(lua_State* L)
{
    return imgui_isitemflag(L, 4);
}

int imgui_isitemvisible(lua_State* L)
{
    return imgui_isitemflag(L, 5);
}

int imgui_isitemactivated(lua_State* L)
{
    return imgui_isitemflag(L, 6);
}

int imgui_isitemdeactivated(lua_State* L)
{
    return imgui_isitemflag(L, 7);
}

int imgui_isitemdeactivatedafteredit(lua_State* L)
{
    return imgui_isitemflag(L, 8);
}

int imgui_isitemtoggledopen(lua_State* L)
{
    return imgui_isitemflag(L, 9);
}

int imgui_getcursorposx(lua_State* L)
{
    float x = 0.f, y = 0.f;
    module::core::graphics::ui::lua_cursor_pos(x, y);
    lua_pushnumber(L, x);
    return 1;
}

int imgui_getcursorposy(lua_State* L)
{
    float x = 0.f, y = 0.f;
    module::core::graphics::ui::lua_cursor_pos(x, y);
    lua_pushnumber(L, y);
    return 1;
}

int imgui_setcursorscreenpos(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_CURSOR_SCREEN_POS);
    inst.window_pos[0] = (float)luaL_checknumber(L, 1);
    inst.window_pos[1] = (float)luaL_checknumber(L, 2);
    enqueue(w, inst);
    return 0;
}

int imgui_openpopuponitemclick(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::OPEN_POPUP_ON_ITEM_CLICK);
    if (lua_isstring(L, 1))
        inst.menu_title = lua_tostring(L, 1);
    inst.table_flags = (int)luaL_optinteger(L, 2, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_settabitemclosed(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_TAB_ITEM_CLOSED);
    inst.menu_title = luaL_checkstring(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_isanyitem(lua_State* L, int which)
{
    lua_pushboolean(L, module::core::graphics::ui::lua_any_item(which));
    return 1;
}

int imgui_isanyitemhovered(lua_State* L)
{
    return imgui_isanyitem(L, 0);
}

int imgui_isanyitemactive(lua_State* L)
{
    return imgui_isanyitem(L, 1);
}

int imgui_isanyitemfocused(lua_State* L)
{
    return imgui_isanyitem(L, 2);
}

int imgui_getframemetrics(lua_State* L, int which)
{
    float h = 0.f, hs = 0.f, tls = 0.f;
    module::core::graphics::ui::lua_frame_metrics(h, hs, tls);
    lua_pushnumber(L, which == 0 ? h : (which == 1 ? hs : tls));
    return 1;
}

int imgui_getframeheight(lua_State* L)
{
    return imgui_getframemetrics(L, 0);
}

int imgui_getframeheightwithspacing(lua_State* L)
{
    return imgui_getframemetrics(L, 1);
}

int imgui_gettextlineheightwithspacing(lua_State* L)
{
    return imgui_getframemetrics(L, 2);
}

int imgui_getcontentregionmax(lua_State* L)
{
    float cmx = 0.f, cmy = 0.f, csx = 0.f, csy = 0.f, smx = 0.f, smy = 0.f;
    module::core::graphics::ui::lua_window_metrics(cmx, cmy, csx, csy, smx, smy);
    lua_pushnumber(L, cmx);
    lua_pushnumber(L, cmy);
    return 2;
}

int imgui_getcursorstartpos(lua_State* L)
{
    float cmx = 0.f, cmy = 0.f, csx = 0.f, csy = 0.f, smx = 0.f, smy = 0.f;
    module::core::graphics::ui::lua_window_metrics(cmx, cmy, csx, csy, smx, smy);
    lua_pushnumber(L, csx);
    lua_pushnumber(L, csy);
    return 2;
}

int imgui_getscrollmaxx(lua_State* L)
{
    float cmx = 0.f, cmy = 0.f, csx = 0.f, csy = 0.f, smx = 0.f, smy = 0.f;
    module::core::graphics::ui::lua_window_metrics(cmx, cmy, csx, csy, smx, smy);
    lua_pushnumber(L, smx);
    return 1;
}

int imgui_getscrollmaxy(lua_State* L)
{
    float cmx = 0.f, cmy = 0.f, csx = 0.f, csy = 0.f, smx = 0.f, smy = 0.f;
    module::core::graphics::ui::lua_window_metrics(cmx, cmy, csx, csy, smx, smy);
    lua_pushnumber(L, smy);
    return 1;
}

int imgui_openpopup(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::OPEN_POPUP);
    inst.menu_title = luaL_checkstring(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_beginpopup(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::BEGIN_POPUP);
    inst.menu_title = luaL_checkstring(L, 1);
    enqueue(w, inst);
    g_popupStack.push_back(true);
    // Like the docs' bool return, but from the previous frame: the Lua thread
    // cannot ask the render thread synchronously.
    lua_pushboolean(L, module::core::graphics::ui::lua_popup_open(inst.menu_title.c_str()));
    return 1;
}

int imgui_endpopup(lua_State* L)
{
    if (g_popupStack.empty())
        luaL_error(L, "EndPopup without a matching BeginPopup");
    push_scope_instruction(ui_instruction_t::END_POPUP);
    g_popupStack.pop_back();
    return 0;
}

int imgui_closecurrentpopup(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::CLOSE_CURRENT_POPUP));
    return 0;
}

int imgui_ispopupopen(lua_State* L)
{
    const char* name = luaL_checkstring(L, 1);
    lua_pushboolean(L, module::core::graphics::ui::lua_popup_open(name));
    return 1;
}

int imgui_pushstylevar(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::PUSH_STYLE_VAR);
    inst.style_var_index = (int)luaL_checkinteger(L, 1);
    float vx = 0.f, vy = 0.f;
    if (read_vec2(L, 2, vx, vy))
    {
        inst.style_var_is_vec = true;
        inst.style_var_vec[0] = vx;
        inst.style_var_vec[1] = vy;
    }
    else
    {
        inst.style_var_value = (float)luaL_checknumber(L, 2);
    }
    enqueue(w, inst);
    ++g_styleVarDepth;
    return 0;
}

int imgui_popstylevar(lua_State* L)
{
    const int n = (int)luaL_optinteger(L, 1, 1);
    if (n < 1 || n > g_styleVarDepth)
        luaL_error(L, "PopStyleVar without a matching PushStyleVar");
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::POP_STYLE_VAR);
    inst.pop_count = n;
    enqueue(w, inst);
    g_styleVarDepth -= n;
    return 0;
}

int imgui_setnextwindowcollapsed(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_WINDOW_COLLAPSED);
    inst.window_flag = lua_toboolean(L, 1) != 0;
    enqueue(w, inst);
    return 0;
}

int imgui_setnextwindowfocus(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::SET_WINDOW_FOCUS));
    return 0;
}

int imgui_pushitemwidth(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::PUSH_ITEM_WIDTH);
    inst.item_width = (float)luaL_checknumber(L, 1);
    enqueue(w, inst);
    ++g_itemWidthDepth;
    return 0;
}

int imgui_popitemwidth(lua_State* L)
{
    if (g_itemWidthDepth <= 0)
        luaL_error(L, "PopItemWidth without a matching PushItemWidth");
    push_scope_instruction(ui_instruction_t::POP_ITEM_WIDTH);
    --g_itemWidthDepth;
    return 0;
}

int imgui_setnextitemwidth(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_NEXT_ITEM_WIDTH);
    inst.item_width = (float)luaL_checknumber(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_beginmenubar(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::BEGIN_MENU_BAR));
    ++g_menuBarDepth;
    return 0;
}

int imgui_endmenubar(lua_State* L)
{
    if (g_menuBarDepth <= 0)
        luaL_error(L, "EndMenuBar without a matching BeginMenuBar");
    push_scope_instruction(ui_instruction_t::END_MENU_BAR);
    --g_menuBarDepth;
    return 0;
}

int imgui_beginmenu(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::BEGIN_MENU);
    inst.menu_title = luaL_checkstring(L, 1);
    enqueue(w, inst);
    ++g_menuDepth;
    return 0;
}

int imgui_endmenu(lua_State* L)
{
    if (g_menuDepth <= 0)
        luaL_error(L, "EndMenu without a matching BeginMenu");
    push_scope_instruction(ui_instruction_t::END_MENU);
    --g_menuDepth;
    return 0;
}

int imgui_menuitem(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::MENU_ITEM);
    inst.menu_title = luaL_checkstring(L, 1);
    const int ref = callback_ref(L, 2);
    inst.button_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_begintable(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::BEGIN_TABLE);
    inst.table_id = luaL_checkstring(L, 1);
    const int cols = (int)luaL_checkinteger(L, 2);
    inst.table_columns = cols < 1 ? 1 : (cols > 32 ? 32 : cols);
    inst.table_flags = (int)luaL_optinteger(L, 3, 0);
    enqueue(w, inst);
    ++g_tableDepth;
    return 0;
}

int imgui_endtable(lua_State* L)
{
    if (g_tableDepth <= 0)
        luaL_error(L, "EndTable without a matching BeginTable");
    push_scope_instruction(ui_instruction_t::END_TABLE);
    --g_tableDepth;
    return 0;
}

int imgui_tablenextcolumn(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::TABLE_NEXT_COLUMN));
    return 0;
}

int imgui_tablesetupcolumn(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TABLE_SETUP_COLUMN);
    inst.column_name = luaL_checkstring(L, 1);
    inst.table_flags = (int)luaL_optinteger(L, 2, 0);
    inst.float_value = (float)luaL_optnumber(L, 3, 0.0);
    enqueue(w, inst);
    return 0;
}

int imgui_tableheadersrow(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::TABLE_HEADERS_ROW));
    return 0;
}

int imgui_pushfont(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::PUSH_FONT);
    if (lua_isnumber(L, 1))
        inst.font_index = (int)lua_tointeger(L, 1);
    else if (lua_isuserdata(L, 1))
    {
        Drawing::DrawFontUdata* font = Drawing::IsDrawFont(L, 1) ? Drawing::ToDrawFont(L, 1) : nullptr;
        if (!font || !font->alive || !font->font)
            luaL_argerror(L, 1, "expected a DrawFont, a font name, or a font index");
        inst.font_ptr = font->font;
    }
    else if (lua_isstring(L, 1))
    {
        inst.font_name = lua_tostring(L, 1);
    }
    else
        luaL_argerror(L, 1, "expected a DrawFont or a font index");
    enqueue(w, inst);
    ++g_fontDepth;
    return 0;
}

int imgui_popfont(lua_State* L)
{
    if (g_fontDepth <= 0)
        luaL_error(L, "PopFont without a matching PushFont");
    push_scope_instruction(ui_instruction_t::POP_FONT);
    --g_fontDepth;
    return 0;
}

int imgui_pushstylecolor(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::PUSH_STYLE_COLOR);
    inst.style_index = (int)luaL_checkinteger(L, 1);
    if (lua_istable(L, 2))
    {
        read_color4(L, 2, inst.style_color);
        if (lua_isnumber(L, 3))
            inst.style_color[3] = (float)lua_tonumber(L, 3);
    }
    else if (lua_isnumber(L, 2))
    {
        inst.style_color[0] = (float)lua_tonumber(L, 2);
        inst.style_color[1] = (float)luaL_optnumber(L, 3, 1.0);
        inst.style_color[2] = (float)luaL_optnumber(L, 4, 1.0);
        inst.style_color[3] = (float)luaL_optnumber(L, 5, 1.0);
    }
    else
        luaL_typeerror(L, 2, "Color3 table or number (r, g, b[, a])");
    enqueue(w, inst);
    ++g_styleDepth;
    return 0;
}

int imgui_popstylecolor(lua_State* L)
{
    const int n = (int)luaL_optinteger(L, 1, 1);
    if (n < 1 || n > g_styleDepth)
        luaL_error(L, "PopStyleColor without a matching PushStyleColor");
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::POP_STYLE_COLOR);
    inst.pop_count = n;
    enqueue(w, inst);
    g_styleDepth -= n;
    return 0;
}

int imgui_beginchild(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::BEGIN_CHILD);
    inst.child_id = luaL_checkstring(L, 1);
    // size: Vector2-like table or (w, h) numbers; then optional border and flags.
    int arg = 2;
    if (!read_vec2(L, arg, inst.child_size[0], inst.child_size[1]))
    {
        if (lua_isnumber(L, arg))
            inst.child_size[0] = (float)lua_tonumber(L, arg);
        if (lua_isnumber(L, arg + 1))
            inst.child_size[1] = (float)lua_tonumber(L, arg + 1);
        if (lua_isnumber(L, arg))
            ++arg;
        if (lua_isnumber(L, arg))
            ++arg;
    }
    else
    {
        ++arg;
    }
    if (lua_isboolean(L, arg))
    {
        inst.child_border = lua_toboolean(L, arg) != 0;
        ++arg;
    }
    if (lua_isnumber(L, arg))
        inst.child_flags = (int)lua_tointeger(L, arg);
    enqueue(w, inst);
    ++g_childDepth;
    return 0;
}

int imgui_endchild(lua_State* L)
{
    if (g_childDepth <= 0)
        luaL_error(L, "EndChild without a matching BeginChild");
    push_scope_instruction(ui_instruction_t::END_CHILD);
    --g_childDepth;
    return 0;
}

int imgui_setnextwindowsize(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_WINDOW_SIZE);
    inst.window_size[0] = (float)luaL_checknumber(L, 1);
    inst.window_size[1] = (float)luaL_checknumber(L, 2);
    inst.window_cond = (int)luaL_optinteger(L, 3, 0);
    enqueue(w, inst);
    return 0;
}

int imgui_setnextwindowpos(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_WINDOW_POS);
    inst.window_pos[0] = (float)luaL_checknumber(L, 1);
    inst.window_pos[1] = (float)luaL_checknumber(L, 2);
    inst.window_pivot[0] = (float)luaL_optnumber(L, 3, 0.0);
    inst.window_pivot[1] = (float)luaL_optnumber(L, 4, 0.0);
    inst.window_cond = (int)luaL_optinteger(L, 5, 0);
    enqueue(w, inst);
    return 0;
}

int imgui_onrender(lua_State* L)
{
    if (lua_isnoneornil(L, 1))
    {
        if (g_onRenderRef != LUA_NOREF)
            lua_unref(L, g_onRenderRef);
        g_onRenderRef = LUA_NOREF;
        return 0;
    }
    luaL_checktype(L, 1, LUA_TFUNCTION);
    if (g_onRenderRef != LUA_NOREF)
        lua_unref(L, g_onRenderRef);
    lua_pushvalue(L, 1);
    g_onRenderRef = lua_ref(L, -1);
    lua_pop(L, 1);
    return 0;
}

int imgui_text(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TEXT);
    inst.text_content = luaL_checkstring(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_button(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::BUTTON);
    inst.button_title = luaL_checkstring(L, 1);
    const int ref = callback_ref(L, 2);
    inst.button_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_checkbox(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::CHECKBOX);
    inst.checkbox_title = luaL_checkstring(L, 1);
    const int ref = callback_ref(L, 2);
    inst.checkbox_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_slider(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SLIDER);
    inst.slider_title = luaL_checkstring(L, 1);
    inst.slider_min = (float)luaL_optnumber(L, 2, 0.0);
    inst.slider_max = (float)luaL_optnumber(L, 3, 1.0);
    const int ref = callback_ref(L, 4);
    inst.slider_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_inputtext(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::INPUT);
    inst.input_title = luaL_checkstring(L, 1);
    const int ref = callback_ref(L, 2);
    inst.input_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_progressbar(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::PROGRESS_BAR);
    float v = (float)luaL_checknumber(L, 1);
    inst.progress_value = v < 0.f ? 0.f : (v > 1.f ? 1.f : v);
    enqueue(w, inst);
    return 0;
}

int imgui_separator(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::SEPARATOR));
    return 0;
}

int imgui_sameline(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::SAME_LINE));
    return 0;
}

int imgui_spacing(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::SPACING));
    return 0;
}

int imgui_begintabbar(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TABBAR);
    inst.tabbar_title = luaL_checkstring(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_begintabitem(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TABITEM);
    inst.tabitem_title = luaL_checkstring(L, 1);
    if (!lua_isnoneornil(L, 2))
        inst.parent_tabbar = luaL_checkstring(L, 2);
    enqueue(w, inst);
    return 0;
}

int imgui_endtabbar(lua_State* L)
{
    (void)L;
    return 0;
}

int imgui_endtabitem(lua_State* L)
{
    (void)L;
    return 0;
}

int imgui_combo(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::COMBO);
    inst.combo_title = luaL_checkstring(L, 1);
    inst.items = read_items(L, 2);
    const int ref = callback_ref(L, 3);
    inst.combo_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_listbox(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::LISTBOX);
    inst.listbox_title = luaL_checkstring(L, 1);
    inst.items = read_items(L, 2);
    const int ref = callback_ref(L, 3);
    inst.listbox_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_colorpicker4(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::COLOR_PICKER);
    inst.text_title = luaL_checkstring(L, 1);
    if (lua_isnumber(L, 2))
    {
        inst.color[0] = (float)lua_tonumber(L, 2);
        inst.color[1] = (float)luaL_optnumber(L, 3, 1.0);
        inst.color[2] = (float)luaL_optnumber(L, 4, 1.0);
        inst.color[3] = (float)luaL_optnumber(L, 5, 1.0);
    }
    const int ref = callback_ref(L, lua_isnumber(L, 2) ? 6 : 2);
    inst.color_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_collapsingheader(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TREE_NODE);
    inst.treename_title = luaL_checkstring(L, 1);
    const int ref = callback_ref(L, 2);
    inst.treenode_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_treenode(lua_State* L)
{
    return imgui_collapsingheader(L);
}

int imgui_treepop(lua_State* L)
{
    // The renderer pops the tree inside render_instruction when it expands.
    (void)L;
    return 0;
}

int imgui_tooltip(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TOOLTIP);
    inst.tooltip_text = luaL_checkstring(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_columns(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::COLUMNS);
    const int n = (int)luaL_optinteger(L, 1, 1);
    inst.columns_count = n < 1 ? 1 : (n > 8 ? 8 : n);
    enqueue(w, inst);
    return 0;
}

int imgui_nextcolumn(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::NEXT_COLUMN));
    return 0;
}

int imgui_textlike(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TEXT);
    inst.text_content = luaL_checkstring(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_textcolored(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TEXT_COLORED);
    if (lua_istable(L, 1))
    {
        read_color4(L, 1, inst.color);
        inst.text_content = luaL_checkstring(L, 2);
    }
    else
    {
        inst.color[0] = (float)luaL_checknumber(L, 1);
        inst.color[1] = (float)luaL_checknumber(L, 2);
        inst.color[2] = (float)luaL_checknumber(L, 3);
        inst.color[3] = lua_isnumber(L, 4) ? (float)lua_tonumber(L, 4) : 1.f;
        inst.text_content = luaL_checkstring(L, lua_isnumber(L, 4) ? 5 : 4);
    }
    enqueue(w, inst);
    return 0;
}

int imgui_textwrapped(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TEXT_WRAPPED);
    inst.text_content = luaL_checkstring(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_textdisabled(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TEXT_DISABLED);
    inst.text_content = luaL_checkstring(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_bullet(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::BULLET));
    return 0;
}

int imgui_bullettext(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::BULLET_TEXT);
    inst.text_content = luaL_checkstring(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_newline(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::SPACING));
    return 0;
}

// --- Texture handles for ImGui.Image -----------------------------------
// The bytes are decoded and uploaded on the render thread through the same
// WIC path Drawing.Image uses (Drawing::g_UploadImageFn), so the Lua thread
// never touches the D3D11 device.
struct TextureUD
{
    std::string bytes;
    void* srv = nullptr;
    int width = 0;
    int height = 0;
    bool alive = true;
};

constexpr const char* kTextureMeta = "Texture";

TextureUD* get_texture(lua_State* L, int idx)
{
    void* ud = lua_touserdata(L, idx);
    if (!ud || !lua_getmetatable(L, idx))
        return nullptr;
    luaL_getmetatable(L, kTextureMeta);
    const bool ok = lua_rawequal(L, -1, -2) != 0;
    lua_pop(L, 2);
    return ok ? static_cast<TextureUD*>(ud) : nullptr;
}

void release_texture(TextureUD* tex)
{
    if (tex && tex->srv && Drawing::g_ReleaseImageFn)
    {
        Drawing::g_ReleaseImageFn(tex->srv);
        tex->srv = nullptr;
    }
}

int texture_gc(lua_State* L)
{
    TextureUD* tex = get_texture(L, 1);
    if (tex)
    {
        release_texture(tex);
        tex->~TextureUD();
    }
    return 0;
}

int texture_index(lua_State* L)
{
    TextureUD* tex = get_texture(L, 1);
    const char* key = luaL_checkstring(L, 2);
    if (!tex || !key)
    {
        lua_pushnil(L);
        return 1;
    }
    if (strcmp(key, ("Width")) == 0)
        lua_pushinteger(L, tex->width);
    else if (strcmp(key, ("Height")) == 0)
        lua_pushinteger(L, tex->height);
    else if (strcmp(key, ("Destroy")) == 0)
    {
        release_texture(tex);
        tex->alive = false;
        lua_pushboolean(L, true);
    }
    else
        lua_pushnil(L);
    return 1;
}

int texture_tostring(lua_State* L)
{
    TextureUD* tex = get_texture(L, 1);
    lua_pushfstring(L, "Texture(%dx%d)", tex ? tex->width : 0, tex ? tex->height : 0);
    return 1;
}

void ensure_texture_meta(lua_State* L)
{
    luaL_getmetatable(L, kTextureMeta);
    if (!lua_isnil(L, -1))
    {
        lua_pop(L, 1);
        return;
    }
    lua_pop(L, 1);
    luaL_newmetatable(L, kTextureMeta);
    lua_pushcfunction(L, texture_index, ("Texture.__index"));
    lua_setfield(L, -2, ("__index"));
    lua_pushcfunction(L, texture_gc, ("Texture.__gc"));
    lua_setfield(L, -2, ("__gc"));
    lua_pushcfunction(L, texture_tostring, ("Texture.__tostring"));
    lua_setfield(L, -2, ("__tostring"));
    lua_pushstring(L, kTextureMeta);
    lua_setfield(L, -2, ("__type"));
    lua_pop(L, 1);
}

int texture_new(lua_State* L)
{
    if (lua_type(L, 1) != LUA_TSTRING)
        luaL_typeerror(L, 1, ("string"));
    size_t len = 0;
    const char* bytes = luaL_checklstring(L, 1, &len);
    if (len == 0 || len > 64ull * 1024 * 1024)
        luaL_argerror(L, 1, "image data must be between 1 byte and 64 MB");
    ensure_texture_meta(L);
    TextureUD* tex = new (lua_newuserdata(L, sizeof(TextureUD))) TextureUD{};
    tex->bytes.assign(bytes, len);
    tex->alive = true;
    luaL_getmetatable(L, kTextureMeta);
    lua_setmetatable(L, -2);
    return 1;
}

// Called by the renderer while replaying an IMAGE instruction.
void* resolve_texture(lua_State* L, int ref)
{
    if (!L || ref == LUA_NOREF || ref == LUA_REFNIL)
        return nullptr;
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    TextureUD* tex = get_texture(L, -1);
    void* srv = nullptr;
    if (tex && tex->alive)
    {
        if (!tex->srv && !tex->bytes.empty() && Drawing::g_UploadImageFn)
        {
            int w = 0, h = 0;
            tex->srv = Drawing::g_UploadImageFn(tex->bytes.data(), tex->bytes.size(), &w, &h);
            tex->width = w;
            tex->height = h;
        }
        srv = tex->srv;
    }
    lua_pop(L, 1);
    return srv;
}

bool read_vec2(lua_State* L, int idx, float& x, float& y)
{
    if (!lua_istable(L, idx))
        return false;
    idx = lua_absindex(L, idx);
    lua_getfield(L, idx, ("X"));
    const bool hasX = lua_isnumber(L, -1);
    x = (float)lua_tonumber(L, -1);
    lua_pop(L, 1);
    lua_getfield(L, idx, ("Y"));
    const bool hasY = lua_isnumber(L, -1);
    y = (float)lua_tonumber(L, -1);
    lua_pop(L, 1);
    return hasX && hasY;
}

bool read_color4(lua_State* L, int idx, float out[4])
{
    out[0] = out[1] = out[2] = 1.f;
    out[3] = 1.f;
    if (lua_isnoneornil(L, idx))
        return false;
    if (!lua_istable(L, idx))
        return false;
    idx = lua_absindex(L, idx);
    const char* fields[3] = {("R"), ("G"), ("B")};
    for (int i = 0; i < 3; ++i)
    {
        lua_getfield(L, idx, fields[i]);
        out[i] = lua_isnumber(L, -1) ? (float)lua_tonumber(L, -1) : 1.f;
        lua_pop(L, 1);
    }
    return true;
}

int imgui_image_impl(lua_State* L, bool button)
{
    if (lua_isuserdata(L, 1) && !get_texture(L, 1))
        luaL_argerror(L, 1, "expected a Texture handle");
    if (!lua_isuserdata(L, 1))
        luaL_typeerror(L, 1, ("Texture"));

    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, button ? ui_instruction_t::IMAGE_BUTTON : ui_instruction_t::IMAGE);
    if (!read_vec2(L, 2, inst.image_size[0], inst.image_size[1]))
    {
        inst.image_size[0] = (float)luaL_checknumber(L, 2);
        inst.image_size[1] = (float)luaL_checknumber(L, 3);
    }
    int arg = 4;
    if (button)
    {
        const int ref = callback_ref(L, 3);
        inst.button_callback = ref;
        keep_ref(w, ref);
    }
    if (read_vec2(L, arg, inst.uv0[0], inst.uv0[1]))
        ++arg;
    if (read_vec2(L, arg, inst.uv1[0], inst.uv1[1]))
        ++arg;
    read_color4(L, arg, inst.tint);
    read_color4(L, arg + 1, inst.border);

    lua_pushvalue(L, 1);
    inst.texture_ref = lua_ref(L, -1);
    lua_pop(L, 1);
    keep_ref(w, inst.texture_ref);
    enqueue(w, inst);
    return 0;
}

int imgui_image(lua_State* L)
{
    return imgui_image_impl(L, false);
}

int imgui_imagebutton(lua_State* L)
{
    return imgui_image_impl(L, true);
}

// PushID/PopID scope labels: the renderer derives an item's ImGui ID from its
// label text, so a scoped prefix gives the same uniqueness as ImGui's ID stack.
std::vector<std::string> g_idStack;

std::string scopedLabel(const char* label)
{
    if (g_idStack.empty())
        return label ? label : "";
    std::string out;
    for (const auto& part : g_idStack)
    {
        out += part;
        out += '/';
    }
    out += label ? label : "";
    return out;
}

int imgui_pushid(lua_State* L)
{
    if (lua_isnumber(L, 1))
        g_idStack.emplace_back(std::to_string((long long)lua_tointeger(L, 1)));
    else if (lua_isstring(L, 1))
        g_idStack.emplace_back(lua_tostring(L, 1));
    else if (lua_islightuserdata(L, 1))
        g_idStack.emplace_back(std::to_string(reinterpret_cast<uintptr_t>(lua_touserdata(L, 1))));
    else if (lua_isuserdata(L, 1))
        g_idStack.emplace_back(std::to_string(reinterpret_cast<uintptr_t>(lua_touserdata(L, 1))));
    else
        luaL_typeerror(L, 1, ("string, number, or userdata"));
    return 0;
}

int imgui_popid(lua_State* L)
{
    if (g_idStack.empty())
        luaL_error(L, "PopID without a matching PushID");
    g_idStack.pop_back();
    return 0;
}

int imgui_selectable(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SELECTABLE);
    inst.selectable_title = scopedLabel(luaL_checkstring(L, 1));
    inst.selectable_selected = lua_toboolean(L, 2) != 0;
    int ref = LUA_NOREF;
    if (lua_isnumber(L, 3))
    {
        inst.selectable_flags = (int)lua_tointeger(L, 3);
        ref = callback_ref(L, 4);
    }
    else
    {
        ref = callback_ref(L, 3);
    }
    inst.selectable_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_radiobutton(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::RADIO);
    inst.radio_title = scopedLabel(luaL_checkstring(L, 1));
    inst.radio_selected = lua_toboolean(L, 2) != 0;
    const int ref = callback_ref(L, 3);
    inst.radio_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_plot(lua_State* L, bool histogram)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, histogram ? ui_instruction_t::PLOT_HISTOGRAM : ui_instruction_t::PLOT_LINES);
    inst.plot_title = scopedLabel(luaL_checkstring(L, 1));
    inst.plot_min = (float)luaL_optnumber(L, 3, 0.0);
    inst.plot_max = (float)luaL_optnumber(L, 4, 0.0);
    if (lua_istable(L, 2))
    {
        const int n = (int)lua_objlen(L, 2);
        if (n > 4096)
            luaL_argerror(L, 2, ("too many plot values"));
        for (int i = 1; i <= n; ++i)
        {
            lua_rawgeti(L, 2, i);
            inst.plot_values.push_back((float)luaL_checknumber(L, -1));
            lua_pop(L, 1);
        }
    }
    else
        luaL_typeerror(L, 2, ("table"));
    enqueue(w, inst);
    return 0;
}

int imgui_plotlines(lua_State* L)
{
    return imgui_plot(L, false);
}

int imgui_plothistogram(lua_State* L)
{
    return imgui_plot(L, true);
}

int imgui_iskeydown(lua_State* L)
{
    lua_pushboolean(L, module::core::graphics::ui::lua_key_down((int)luaL_checkinteger(L, 1)));
    return 1;
}

int imgui_iskeypressed(lua_State* L)
{
    const int key = (int)luaL_checkinteger(L, 1);
    const bool repeat = lua_toboolean(L, 2) != 0;
    lua_pushboolean(L, repeat ? module::core::graphics::ui::lua_key_repeated(key)
                              : module::core::graphics::ui::lua_key_pressed(key));
    return 1;
}

int imgui_setitemtooltip(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_ITEM_TOOLTIP);
    inst.tooltip_text = luaL_checkstring(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_tablesetbgcolor(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TABLE_SET_BG_COLOR);
    inst.table_flags = (int)luaL_checkinteger(L, 1);
    if (lua_istable(L, 2))
        read_color4(L, 2, inst.color);
    else
    {
        inst.color[0] = (float)luaL_checknumber(L, 2);
        inst.color[1] = (float)luaL_checknumber(L, 3);
        inst.color[2] = (float)luaL_checknumber(L, 4);
        inst.color[3] = lua_isnumber(L, 5) ? (float)lua_tonumber(L, 5) : 1.f;
    }
    inst.columns_count = (int)luaL_optinteger(L, 3, -1);
    enqueue(w, inst);
    return 0;
}

int imgui_tablesetcolumnenabled(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TABLE_SET_COLUMN_ENABLED);
    inst.columns_count = (int)luaL_checkinteger(L, 1);
    inst.window_flag = lua_toboolean(L, 2) != 0;
    enqueue(w, inst);
    return 0;
}

int imgui_tableheader(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TABLE_HEADER);
    inst.menu_title = luaL_checkstring(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_tablenextrow(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TABLE_NEXT_ROW_FLAGS);
    inst.table_flags = (int)luaL_optinteger(L, 1, 0);
    inst.float_value = (float)luaL_optnumber(L, 2, 0.0);
    enqueue(w, inst);
    return 0;
}

int imgui_iskeyreleased(lua_State* L)
{
    lua_pushboolean(L, module::core::graphics::ui::lua_key_released((int)luaL_checkinteger(L, 1)));
    return 1;
}

int imgui_getcursorpos(lua_State* L)
{
    float x = 0.f, y = 0.f;
    module::core::graphics::ui::lua_cursor_pos(x, y);
    lua_pushnumber(L, x);
    lua_pushnumber(L, y);
    return 2;
}

int imgui_getcursorscreenpos(lua_State* L)
{
    float x = 0.f, y = 0.f;
    module::core::graphics::ui::lua_cursor_screen_pos(x, y);
    lua_pushnumber(L, x);
    lua_pushnumber(L, y);
    return 2;
}

int imgui_getcontentregionavail(lua_State* L)
{
    float x = 0.f, y = 0.f;
    module::core::graphics::ui::lua_content_avail(x, y);
    lua_pushnumber(L, x);
    lua_pushnumber(L, y);
    return 2;
}

int imgui_drag(lua_State* L, bool integer)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, integer ? ui_instruction_t::DRAG_INT : ui_instruction_t::DRAG_FLOAT);
    inst.slider_title = luaL_checkstring(L, 1);
    inst.slider_min = (float)luaL_optnumber(L, 2, 0.0);
    inst.slider_max = (float)luaL_optnumber(L, 3, 100.0);
    const int ref = callback_ref(L, 4);
    inst.slider_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_dragfloat(lua_State* L)
{
    return imgui_drag(L, false);
}

int imgui_dragint(lua_State* L)
{
    return imgui_drag(L, true);
}

int imgui_inputnum(lua_State* L, bool integer)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, integer ? ui_instruction_t::INPUT_INT : ui_instruction_t::INPUT_FLOAT);
    inst.input_title = luaL_checkstring(L, 1);
    const int ref = callback_ref(L, 2);
    inst.input_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_inputfloat(lua_State* L)
{
    return imgui_inputnum(L, false);
}

int imgui_inputint(lua_State* L)
{
    return imgui_inputnum(L, true);
}

int imgui_beginpopupmodal(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::BEGIN_POPUP_MODAL);
    inst.menu_title = luaL_checkstring(L, 1);
    inst.window_flag = lua_isnoneornil(L, 2) ? true : (lua_toboolean(L, 2) != 0);
    enqueue(w, inst);
    g_popupStack.push_back(true);
    lua_pushboolean(L, module::core::graphics::ui::lua_popup_open(inst.menu_title.c_str()));
    return 1;
}

int imgui_beginmainmenubar(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::BEGIN_MAIN_MENU_BAR));
    ++g_menuBarDepth;
    return 0;
}

int imgui_endmainmenubar(lua_State* L)
{
    if (g_menuBarDepth <= 0)
        luaL_error(L, "EndMainMenuBar without a matching BeginMainMenuBar");
    push_scope_instruction(ui_instruction_t::END_MAIN_MENU_BAR);
    --g_menuBarDepth;
    return 0;
}

int imgui_beginitemtooltip(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TOOLTIP);
    inst.tooltip_text = luaL_optstring(L, 1, "");
    enqueue(w, inst);
    return 0;
}

int imgui_begincombo(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::BEGIN_COMBO);
    inst.menu_title = luaL_checkstring(L, 1);
    if (lua_isstring(L, 2))
        inst.text_title = lua_tostring(L, 2);
    enqueue(w, inst);
    g_comboStack.push_back(true);
    lua_pushboolean(L, module::core::graphics::ui::lua_popup_open((std::string("combo:") + inst.menu_title).c_str()));
    return 1;
}

int imgui_endcombo(lua_State* L)
{
    if (g_comboStack.empty())
        luaL_error(L, "EndCombo without a matching BeginCombo");
    push_scope_instruction(ui_instruction_t::END_COMBO);
    g_comboStack.pop_back();
    return 0;
}

int imgui_pushitemflag(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::PUSH_ITEM_FLAG);
    inst.style_index = (int)luaL_checkinteger(L, 1);
    inst.window_flag = lua_toboolean(L, 2) != 0;
    enqueue(w, inst);
    ++g_itemFlagDepth;
    return 0;
}

int imgui_popitemflag(lua_State* L)
{
    if (g_itemFlagDepth <= 0)
        luaL_error(L, "PopItemFlag without a matching PushItemFlag");
    push_scope_instruction(ui_instruction_t::POP_ITEM_FLAG);
    --g_itemFlagDepth;
    return 0;
}

int imgui_setmousecursor(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_MOUSE_CURSOR);
    inst.style_index = (int)luaL_optinteger(L, 1, -1);
    enqueue(w, inst);
    return 0;
}

int imgui_getcoloru32(lua_State* L)
{
    float c[4] = {1.f, 1.f, 1.f, 1.f};
    if (lua_istable(L, 1))
        read_color4(L, 1, c);
    else
    {
        c[0] = (float)luaL_checknumber(L, 1);
        c[1] = (float)luaL_checknumber(L, 2);
        c[2] = (float)luaL_checknumber(L, 3);
        c[3] = lua_isnumber(L, 4) ? (float)lua_tonumber(L, 4) : 1.f;
    }
    const float mul = (float)luaL_optnumber(L, lua_istable(L, 1) ? 2 : 5, 1.0);
    auto ch = [](float v) -> unsigned
    {
        if (v <= 0.f)
            return 0u;
        if (v >= 1.f)
            return 255u;
        return (unsigned)(v * 255.f + 0.5f);
    };
    const unsigned r = ch(c[0]);
    const unsigned g = ch(c[1]);
    const unsigned b = ch(c[2]);
    const unsigned a = ch(c[3] * mul);
    // ImU32 is unsigned 32-bit and Luau's lua_Integer is 32-bit: push a
    // number so the top bit is not sign-extended.
    lua_pushnumber(L, (lua_Number)(uint32_t)((a << 24) | (b << 16) | (g << 8) | r));
    return 1;
}

int imgui_setnextwindowsizeconstraints(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_WINDOW_SIZE_CONSTRAINTS);
    inst.window_pos[0] = (float)luaL_checknumber(L, 1);
    inst.window_pos[1] = (float)luaL_checknumber(L, 2);
    inst.window_size[0] = (float)luaL_checknumber(L, 3);
    inst.window_size[1] = (float)luaL_checknumber(L, 4);
    enqueue(w, inst);
    return 0;
}

int imgui_tabitembutton(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TAB_ITEM_BUTTON);
    inst.menu_title = luaL_checkstring(L, 1);
    inst.table_flags = (int)luaL_optinteger(L, 2, 0);
    const int ref = callback_ref(L, 3);
    inst.button_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

float g_dragOrigin[5][2] = {};
bool g_dragSet[5] = {};

int imgui_getmousedragdelta(lua_State* L)
{
    int button = (int)luaL_optinteger(L, 1, 0);
    if (button < 0 || button > 4)
        button = 0;
    const float mx = g_mouseX.load(std::memory_order_relaxed);
    const float my = g_mouseY.load(std::memory_order_relaxed);
    if (!g_dragSet[button])
    {
        g_dragOrigin[button][0] = mx;
        g_dragOrigin[button][1] = my;
        g_dragSet[button] = true;
    }
    lua_pushnumber(L, mx - g_dragOrigin[button][0]);
    lua_pushnumber(L, my - g_dragOrigin[button][1]);
    return 2;
}

int imgui_resetmousedragdelta(lua_State* L)
{
    const int button = (int)luaL_optinteger(L, 1, 0);
    if (button >= 0 && button <= 4)
        g_dragSet[button] = false;
    return 0;
}

int imgui_begindragdropsource(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::BEGIN_DRAG_SOURCE);
    inst.table_flags = (int)luaL_optinteger(L, 1, 0);
    enqueue(w, inst);
    g_dragSourceDepth.push_back(true);
    lua_pushboolean(L, module::core::graphics::ui::lua_drag_source_open(w->name.c_str()));
    return 1;
}

int imgui_enddragdropsource(lua_State* L)
{
    if (g_dragSourceDepth.empty())
        luaL_error(L, "EndDragDropSource without a matching BeginDragDropSource");
    push_scope_instruction(ui_instruction_t::END_DRAG_SOURCE);
    g_dragSourceDepth.pop_back();
    return 0;
}

int imgui_setdragdroppayload(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_DRAG_PAYLOAD);
    inst.menu_title = luaL_checkstring(L, 1);
    if (lua_isstring(L, 2))
    {
        size_t len = 0;
        const char* data = lua_tolstring(L, 2, &len);
        inst.text_content.assign(data, len);
    }
    enqueue(w, inst);
    return 0;
}

int imgui_begindragdroptarget(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::BEGIN_DRAG_TARGET));
    g_dragTargetDepth.push_back(true);
    lua_pushboolean(L, module::core::graphics::ui::lua_drag_target_open(w->name.c_str()));
    return 1;
}

int imgui_enddragdroptarget(lua_State* L)
{
    if (g_dragTargetDepth.empty())
        luaL_error(L, "EndDragDropTarget without a matching BeginDragDropTarget");
    push_scope_instruction(ui_instruction_t::END_DRAG_TARGET);
    g_dragTargetDepth.pop_back();
    return 0;
}

int imgui_acceptdragdroppayload(lua_State* L)
{
    WindowUD* w = current_window();
    const char* type = luaL_checkstring(L, 1);
    ui_instruction_t inst = base(w, ui_instruction_t::ACCEPT_DRAG_PAYLOAD);
    inst.menu_title = type;
    inst.table_flags = (int)luaL_optinteger(L, 2, 0);
    enqueue(w, inst);
    char payload[512] = {};
    if (module::core::graphics::ui::lua_accept_payload(type, payload, sizeof(payload)))
    {
        lua_newtable(L);
        lua_pushstring(L, payload);
        lua_setfield(L, -2, ("Data"));
        lua_pushstring(L, type);
        lua_setfield(L, -2, ("Type"));
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

int imgui_getstylecolorname(lua_State* L)
{
    const int index = (int)luaL_checkinteger(L, 1);
    if (index < 0 || index >= 60)
    {
        lua_pushnil(L);
        return 1;
    }
    // GetStyleColorName only reads a static name table (no ImGui context).
    const char* name = ImGui::GetStyleColorName(index);
    if (name)
        lua_pushstring(L, name);
    else
        lua_pushnil(L);
    return 1;
}

int imgui_dockspace(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::DOCK_SPACE);
    inst.menu_title = luaL_checkstring(L, 1);
    float sx = 0.f, sy = 0.f;
    if (read_vec2(L, 2, sx, sy))
    {
        inst.window_size[0] = sx;
        inst.window_size[1] = sy;
    }
    else
    {
        inst.window_size[0] = (float)luaL_optnumber(L, 2, 0.0);
        inst.window_size[1] = (float)luaL_optnumber(L, 3, 0.0);
    }
    // Ternary, not Lua's `and/or`: in C++ `(a && 3) || 4` yields a bool.
    const int flagsArg = lua_istable(L, 2) ? 3 : 4;
    inst.table_flags = (int)luaL_optinteger(L, flagsArg, 0);
    enqueue(w, inst);
    return 0;
}

void read_color_arg(lua_State* L, int idx, float out[4])
{
    if (lua_istable(L, idx))
    {
        read_color4(L, idx, out);
        return;
    }
    out[0] = (float)luaL_checknumber(L, idx);
    out[1] = (float)luaL_checknumber(L, idx + 1);
    out[2] = (float)luaL_checknumber(L, idx + 2);
    out[3] = lua_isnumber(L, idx + 3) ? (float)lua_tonumber(L, idx + 3) : 1.f;
}

int imgui_aligntext(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::ALIGN_TEXT));
    return 0;
}

int imgui_sliderangle(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SLIDER_ANGLE);
    inst.slider_title = luaL_checkstring(L, 1);
    inst.slider_min = (float)luaL_optnumber(L, 2, -360.0);
    inst.slider_max = (float)luaL_optnumber(L, 3, 360.0);
    const int ref = callback_ref(L, 4);
    inst.slider_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_calctextsize(lua_State* L)
{
    WindowUD* w = current_window();
    const char* text = luaL_checkstring(L, 1);
    ui_instruction_t inst = base(w, ui_instruction_t::CALC_TEXT_SIZE);
    inst.text_content = text;
    enqueue(w, inst);
    float x = 0.f, y = 0.f;
    module::core::graphics::ui::lua_text_size(text, x, y);
    lua_pushnumber(L, x);
    lua_pushnumber(L, y);
    return 2;
}

int imgui_color3(lua_State* L, ui_instruction_t::Type type)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, type);
    inst.text_title = luaL_checkstring(L, 1);
    if (lua_istable(L, 2))
    {
        float c[4] = {1.f, 1.f, 1.f, 1.f};
        read_color4(L, 2, c);
        inst.color[0] = c[0];
        inst.color[1] = c[1];
        inst.color[2] = c[2];
        inst.color[3] = 1.f;
    }
    else
    {
        inst.color[0] = (float)luaL_checknumber(L, 2);
        inst.color[1] = (float)luaL_checknumber(L, 3);
        inst.color[2] = (float)luaL_checknumber(L, 4);
        inst.color[3] = 1.f;
    }
    inst.color_callback = callback_ref(L, lua_istable(L, 2) ? 3 : 5);
    enqueue(w, inst);
    keep_ref(w, inst.color_callback);
    return 0;
}

int imgui_coloredit3(lua_State* L)
{
    return imgui_color3(L, ui_instruction_t::COLOR_EDIT3);
}

int imgui_colorpicker3(lua_State* L)
{
    return imgui_color3(L, ui_instruction_t::COLOR_PICKER3);
}

int imgui_treenodeex(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TREE_NODE_EX);
    inst.treename_title = luaL_checkstring(L, 1);
    inst.table_flags = (int)luaL_optinteger(L, 2, 0);
    const int ref = callback_ref(L, 3);
    inst.treenode_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_drawprim(lua_State* L, ui_instruction_t::Type type)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, type);
    int colorArg = 0;
    if (type == ui_instruction_t::DRAW_TEXT)
    {
        inst.window_pos[0] = (float)luaL_checknumber(L, 1);
        inst.window_pos[1] = (float)luaL_checknumber(L, 2);
        inst.text_content = luaL_checkstring(L, 3);
        colorArg = 4;
    }
    else if (type == ui_instruction_t::DRAW_CIRCLE || type == ui_instruction_t::DRAW_CIRCLE_FILLED)
    {
        inst.window_pos[0] = (float)luaL_checknumber(L, 1);
        inst.window_pos[1] = (float)luaL_checknumber(L, 2);
        inst.float_value = (float)luaL_checknumber(L, 3);
        colorArg = 4;
    }
    else
    {
        inst.window_pos[0] = (float)luaL_checknumber(L, 1);
        inst.window_pos[1] = (float)luaL_checknumber(L, 2);
        inst.image_size[0] = (float)luaL_checknumber(L, 3);
        inst.image_size[1] = (float)luaL_checknumber(L, 4);
        colorArg = 5;
    }
    read_color_arg(L, colorArg, inst.color);
    enqueue(w, inst);
    return 0;
}

int imgui_drawline(lua_State* L)
{
    return imgui_drawprim(L, ui_instruction_t::DRAW_LINE);
}

int imgui_drawrect(lua_State* L)
{
    return imgui_drawprim(L, ui_instruction_t::DRAW_RECT);
}

int imgui_drawrectfilled(lua_State* L)
{
    return imgui_drawprim(L, ui_instruction_t::DRAW_RECT_FILLED);
}

int imgui_drawcircle(lua_State* L)
{
    return imgui_drawprim(L, ui_instruction_t::DRAW_CIRCLE);
}

int imgui_drawcirclefilled(lua_State* L)
{
    return imgui_drawprim(L, ui_instruction_t::DRAW_CIRCLE_FILLED);
}

int imgui_drawtext(lua_State* L)
{
    return imgui_drawprim(L, ui_instruction_t::DRAW_TEXT);
}

int imgui_setnextwindowscroll(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_NEXT_WINDOW_SCROLL);
    inst.window_pos[0] = (float)luaL_checknumber(L, 1);
    inst.window_pos[1] = (float)luaL_checknumber(L, 2);
    enqueue(w, inst);
    return 0;
}

int imgui_begintooltipex(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::BEGIN_TOOLTIP_EX);
    inst.table_flags = (int)luaL_optinteger(L, 1, 0);
    inst.style_index = (int)luaL_optinteger(L, 2, 0);
    enqueue(w, inst);
    ++g_tooltipDepth;
    return 0;
}

int imgui_buttonex(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::BUTTON_EX);
    inst.button_title = luaL_checkstring(L, 1);
    int arg = 2;
    float sx = 0.f, sy = 0.f;
    if (read_vec2(L, arg, sx, sy))
    {
        inst.image_size[0] = sx;
        inst.image_size[1] = sy;
        ++arg;
    }
    else if (lua_isnumber(L, arg) && lua_isnumber(L, arg + 1))
    {
        inst.image_size[0] = (float)lua_tonumber(L, arg);
        inst.image_size[1] = (float)lua_tonumber(L, arg + 1);
        arg += 2;
    }
    if (lua_isnumber(L, arg))
    {
        inst.table_flags = (int)lua_tointeger(L, arg);
        ++arg;
    }
    const int ref = callback_ref(L, arg);
    inst.button_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_arrowbuttonex(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::ARROW_BUTTON_EX);
    inst.menu_title = luaL_checkstring(L, 1);
    inst.style_index = (int)luaL_optinteger(L, 2, 0);
    float sx = 0.f, sy = 0.f;
    if (read_vec2(L, 3, sx, sy))
    {
        inst.image_size[0] = sx;
        inst.image_size[1] = sy;
        inst.table_flags = (int)luaL_optinteger(L, 4, 0);
    }
    else
    {
        inst.image_size[0] = (float)luaL_optnumber(L, 3, 0.0);
        inst.image_size[1] = (float)luaL_optnumber(L, 4, 0.0);
        inst.table_flags = (int)luaL_optinteger(L, 5, 0);
    }
    enqueue(w, inst);
    return 0;
}

int imgui_inputtextmultiline(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::INPUT_MULTILINE);
    inst.input_title = luaL_checkstring(L, 1);
    const int ref = callback_ref(L, 2);
    inst.input_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_inputtextwithhint(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::INPUT_WITH_HINT);
    inst.input_title = luaL_checkstring(L, 1);
    inst.text_title = luaL_checkstring(L, 2);
    const int ref = callback_ref(L, 3);
    inst.input_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_getstylecolorvec4(lua_State* L)
{
    const int index = (int)luaL_checkinteger(L, 1);
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::GET_STYLE_COLOR);
    inst.style_index = index;
    enqueue(w, inst);
    float r = 0.f, g = 0.f, b = 0.f, a = 0.f;
    if (module::core::graphics::ui::lua_style_color(index, r, g, b, a))
    {
        lua_pushnumber(L, r);
        lua_pushnumber(L, g);
        lua_pushnumber(L, b);
        lua_pushnumber(L, a);
        return 4;
    }
    lua_pushnil(L);
    return 1;
}

int imgui_getid(lua_State* L)
{
    const char* id = luaL_checkstring(L, 1);
    if (g_currentWindow.empty() && g_lastWindow.empty())
        luaL_error(L, "GetID must be called inside a window scope");
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::GET_ID);
    inst.menu_title = id;
    enqueue(w, inst);
    lua_pushinteger(L, (lua_Integer)module::core::graphics::ui::lua_get_id(id));
    return 1;
}

int imgui_textex(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::TEXT_EX);
    inst.text_title = luaL_checkstring(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_beginpopupcontext(lua_State* L, int variant)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::BEGIN_POPUP_CONTEXT);
    inst.style_index = variant;
    if (lua_isstring(L, 1))
        inst.menu_title = lua_tostring(L, 1);
    inst.table_flags = (int)luaL_optinteger(L, 2, 1);
    enqueue(w, inst);
    g_popupStack.push_back(true);
    lua_pushboolean(L, module::core::graphics::ui::lua_popup_open(inst.menu_title.c_str()));
    return 1;
}

int imgui_beginpopupcontextitem(lua_State* L)
{
    return imgui_beginpopupcontext(L, 0);
}

int imgui_beginpopupcontextwindow(lua_State* L)
{
    return imgui_beginpopupcontext(L, 1);
}

int imgui_beginpopupcontextvoid(lua_State* L)
{
    return imgui_beginpopupcontext(L, 2);
}

int imgui_stylecolors(lua_State* L)
{
    int which = 0;
    if (lua_isnumber(L, 1))
        which = (int)lua_tointeger(L, 1);
    else
        which = lua_toboolean(L, 1) ? 0 : 2;
    if (which < 0 || which > 2)
        which = 0;
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::STYLE_COLORS);
    inst.style_index = which;
    enqueue(w, inst);
    return 0;
}

int imgui_stylecolorsdark(lua_State* L)
{
    lua_pushinteger(L, 0);
    lua_replace(L, 1);
    return imgui_stylecolors(L);
}

int imgui_stylecolorsclassic(lua_State* L)
{
    lua_pushinteger(L, 1);
    lua_replace(L, 1);
    return imgui_stylecolors(L);
}

int imgui_stylecolorslight(lua_State* L)
{
    lua_pushinteger(L, 2);
    lua_replace(L, 1);
    return imgui_stylecolors(L);
}

int imgui_tablegetcolumncount(lua_State* L)
{
    lua_pushinteger(L, module::core::graphics::ui::lua_table_column_count(window_key()));
    return 1;
}

int imgui_tablegetcolumnindex(lua_State* L)
{
    lua_pushinteger(L, module::core::graphics::ui::lua_table_column_index(window_key()));
    return 1;
}

int imgui_tablegetrowindex(lua_State* L)
{
    lua_pushinteger(L, module::core::graphics::ui::lua_table_row_index(window_key()));
    return 1;
}

int imgui_tablegetcolumnname(lua_State* L)
{
    const int column = (int)luaL_optinteger(L, 1, 0);
    char name[256] = {};
    const int len = module::core::graphics::ui::lua_table_column_name(window_key(), column, name, sizeof(name));
    if (len <= 0)
        lua_pushnil(L);
    else
        lua_pushlstring(L, name, (size_t)len);
    return 1;
}

int imgui_indent(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::INDENT));
    return 0;
}

int imgui_unindent(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::UNINDENT));
    return 0;
}

int imgui_setnextitemopen(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_NEXT_ITEM_OPEN);
    inst.window_flag = lua_toboolean(L, 1) != 0;
    enqueue(w, inst);
    return 0;
}

int imgui_setscrollherey(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_SCROLL_HERE_Y);
    inst.float_value = (float)luaL_optnumber(L, 1, 0.5);
    enqueue(w, inst);
    return 0;
}

int imgui_setitemdefaultfocus(lua_State* L)
{
    WindowUD* w = current_window();
    enqueue(w, base(w, ui_instruction_t::SET_ITEM_DEFAULT_FOCUS));
    return 0;
}

int imgui_setcursorpos(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_CURSOR_POS);
    inst.window_pos[0] = (float)luaL_checknumber(L, 1);
    inst.window_pos[1] = (float)luaL_checknumber(L, 2);
    enqueue(w, inst);
    return 0;
}

int imgui_setcursorposx(lua_State* L)
{
    lua_pushnumber(L, luaL_checknumber(L, 1));
    lua_pushnumber(L, 0);
    return imgui_setcursorpos(L);
}

int imgui_setcursorposy(lua_State* L)
{
    lua_pushnumber(L, 0);
    lua_pushnumber(L, luaL_checknumber(L, 1));
    return imgui_setcursorpos(L);
}

int imgui_setscrollx(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_SCROLL_X);
    inst.float_value = (float)luaL_checknumber(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_setscrolly(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SET_SCROLL_Y);
    inst.float_value = (float)luaL_checknumber(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_getwindowpos(lua_State* L)
{
    float x = 0.f, y = 0.f;
    module::core::graphics::ui::lua_window_pos(x, y);
    lua_pushnumber(L, x);
    lua_pushnumber(L, y);
    return 2;
}

int imgui_getwindowsize(lua_State* L)
{
    float w = 0.f, h = 0.f;
    module::core::graphics::ui::lua_window_size(w, h);
    lua_pushnumber(L, w);
    lua_pushnumber(L, h);
    return 2;
}

int imgui_getscrollx(lua_State* L)
{
    float x = 0.f, y = 0.f;
    module::core::graphics::ui::lua_scroll_pos(x, y);
    lua_pushnumber(L, x);
    return 1;
}

int imgui_getscrolly(lua_State* L)
{
    float x = 0.f, y = 0.f;
    module::core::graphics::ui::lua_scroll_pos(x, y);
    lua_pushnumber(L, y);
    return 1;
}

int imgui_getfontsize(lua_State* L)
{
    lua_pushnumber(L, module::core::graphics::ui::lua_font_size());
    return 1;
}

int imgui_gettextlineheight(lua_State* L)
{
    lua_pushnumber(L, module::core::graphics::ui::lua_text_line_height());
    return 1;
}

int imgui_iswindowfocused(lua_State* L)
{
    lua_pushboolean(L, module::core::graphics::ui::lua_window_focused(window_key()));
    return 1;
}

int imgui_iswindowhovered(lua_State* L)
{
    lua_pushboolean(L, module::core::graphics::ui::lua_window_hovered(window_key()));
    return 1;
}

int imgui_getitemrect(lua_State* L, int which)
{
    float minX = 0.f, minY = 0.f, maxX = 0.f, maxY = 0.f;
    module::core::graphics::ui::lua_item_rect(window_key(), g_itemCount, minX, minY, maxX, maxY);
    if (which == 0)
    {
        lua_pushnumber(L, minX);
        lua_pushnumber(L, minY);
        return 2;
    }
    if (which == 1)
    {
        lua_pushnumber(L, maxX);
        lua_pushnumber(L, maxY);
        return 2;
    }
    lua_pushnumber(L, maxX - minX);
    lua_pushnumber(L, maxY - minY);
    return 2;
}

int imgui_getitemrectmin(lua_State* L)
{
    return imgui_getitemrect(L, 0);
}

int imgui_getitemrectmax(lua_State* L)
{
    return imgui_getitemrect(L, 1);
}

int imgui_getitemrectsize(lua_State* L)
{
    return imgui_getitemrect(L, 2);
}

int imgui_smallbutton(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SMALL_BUTTON);
    inst.button_title = luaL_checkstring(L, 1);
    const int ref = callback_ref(L, 2);
    inst.button_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_arrowbutton(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::ARROW_BUTTON);
    inst.menu_title = luaL_checkstring(L, 1);
    const int dir = (int)luaL_optinteger(L, 2, 0);
    inst.style_index = dir < 0 ? 0 : (dir > 3 ? 3 : dir);
    enqueue(w, inst);
    return 0;
}

int imgui_invisiblebutton(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::INVISIBLE_BUTTON);
    inst.child_id = luaL_checkstring(L, 1);
    float sx = 0.f, sy = 0.f;
    if (!read_vec2(L, 2, sx, sy))
    {
        sx = (float)luaL_checknumber(L, 2);
        sy = (float)luaL_checknumber(L, 3);
    }
    inst.image_size[0] = sx;
    inst.image_size[1] = sy;
    const int ref = callback_ref(L, (lua_isnumber(L, 3) ? 4 : 3));
    inst.button_callback = ref;
    enqueue(w, inst);
    keep_ref(w, ref);
    return 0;
}

int imgui_separatortext(lua_State* L)
{
    WindowUD* w = current_window();
    ui_instruction_t inst = base(w, ui_instruction_t::SEPARATOR_TEXT);
    inst.text_title = luaL_checkstring(L, 1);
    enqueue(w, inst);
    return 0;
}

int imgui_mousequery(lua_State* L, int kind)
{
    const int button = (int)luaL_optinteger(L, 1, 0);
    lua_pushboolean(L, module::core::graphics::ui::lua_mouse_state(kind, button));
    return 1;
}

int imgui_ismousedown(lua_State* L)
{
    return imgui_mousequery(L, 0);
}

int imgui_ismouseclicked(lua_State* L)
{
    return imgui_mousequery(L, 1);
}

int imgui_ismousereleased(lua_State* L)
{
    return imgui_mousequery(L, 2);
}

int imgui_ismousedoubleclicked(lua_State* L)
{
    return imgui_mousequery(L, 3);
}

int imgui_ismousedragging(lua_State* L)
{
    return imgui_mousequery(L, 4);
}

std::string clipboard_text_utf8()
{
    std::string out;
    if (!OpenClipboard(nullptr))
        return out;
    HANDLE data = GetClipboardData(CF_UNICODETEXT);
    if (data)
    {
        const wchar_t* src = static_cast<const wchar_t*>(GlobalLock(data));
        if (src)
        {
            const int len = (int)wcslen(src);
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, src, len, nullptr, 0, nullptr, nullptr);
            if (bytes > 0)
            {
                out.resize(bytes);
                WideCharToMultiByte(CP_UTF8, 0, src, len, out.data(), bytes, nullptr, nullptr);
            }
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return out;
}

int imgui_getclipboardtext(lua_State* L)
{
    const std::string text = clipboard_text_utf8();
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}

int imgui_setclipboardtext(lua_State* L)
{
    size_t len = 0;
    const char* text = luaL_checklstring(L, 1, &len);
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, text, (int)len, nullptr, 0);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)(wlen + 1) * sizeof(wchar_t));
    bool ok = false;
    if (mem)
    {
        wchar_t* dst = static_cast<wchar_t*>(GlobalLock(mem));
        if (dst)
        {
            MultiByteToWideChar(CP_UTF8, 0, text, (int)len, dst, wlen);
            dst[wlen] = L'\0';
            GlobalUnlock(mem);
            if (OpenClipboard(nullptr))
            {
                EmptyClipboard();
                ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
                CloseClipboard();
            }
        }
        if (!ok)
            GlobalFree(mem);
    }
    lua_pushboolean(L, ok);
    return 1;
}

int imgui_getframecount(lua_State* L)
{
    lua_pushinteger(L, (lua_Integer)g_frameCount.load(std::memory_order_relaxed));
    return 1;
}

int imgui_getmousepos(lua_State* L)
{
    lua_pushnumber(L, g_mouseX.load(std::memory_order_relaxed));
    lua_pushnumber(L, g_mouseY.load(std::memory_order_relaxed));
    return 2;
}
} // namespace

void register_lib(lua_State* L)
{
    ensure_meta(L);
    ensure_texture_meta(L);
    module::core::graphics::ui::resolve_texture_ref = &resolve_texture;

    lua_newtable(L);
    lua_pushcfunction(L, texture_new, ("Texture.new"));
    lua_setfield(L, -2, ("new"));
    lua_setglobal(L, ("Texture"));

    lua_newtable(L);
    lua_pushcfunction(L, imgui_create, ("imgui.create"));
    lua_setfield(L, -2, ("create"));
    lua_pushcfunction(L, imgui_setvsync, ("imgui.setvsync"));
    lua_setfield(L, -2, ("setvsync"));
    lua_pushcfunction(L, imgui_onrender, ("ImGui.OnRender"));
    lua_setfield(L, -2, ("OnRender"));
    lua_pushcfunction(L, imgui_begin, ("ImGui.Begin"));
    lua_setfield(L, -2, ("Begin"));
    lua_pushcfunction(L, imgui_end, ("ImGui.End"));
    lua_setfield(L, -2, ("End"));
    lua_pushcfunction(L, imgui_text, ("ImGui.Text"));
    lua_setfield(L, -2, ("Text"));
    lua_pushcfunction(L, imgui_button, ("ImGui.Button"));
    lua_setfield(L, -2, ("Button"));
    lua_pushcfunction(L, imgui_checkbox, ("ImGui.Checkbox"));
    lua_setfield(L, -2, ("Checkbox"));
    lua_pushcfunction(L, imgui_slider, ("ImGui.SliderFloat"));
    lua_setfield(L, -2, ("SliderFloat"));
    lua_pushcfunction(L, imgui_slider, ("ImGui.SliderInt"));
    lua_setfield(L, -2, ("SliderInt"));
    lua_pushcfunction(L, imgui_inputtext, ("ImGui.InputText"));
    lua_setfield(L, -2, ("InputText"));
    lua_pushcfunction(L, imgui_progressbar, ("ImGui.ProgressBar"));
    lua_setfield(L, -2, ("ProgressBar"));
    lua_pushcfunction(L, imgui_separator, ("ImGui.Separator"));
    lua_setfield(L, -2, ("Separator"));
    lua_pushcfunction(L, imgui_sameline, ("ImGui.SameLine"));
    lua_setfield(L, -2, ("SameLine"));
    lua_pushcfunction(L, imgui_spacing, ("ImGui.Spacing"));
    lua_setfield(L, -2, ("Spacing"));
    lua_pushcfunction(L, imgui_begintabbar, ("ImGui.BeginTabBar"));
    lua_setfield(L, -2, ("BeginTabBar"));
    lua_pushcfunction(L, imgui_begintabitem, ("ImGui.BeginTabItem"));
    lua_setfield(L, -2, ("BeginTabItem"));
    lua_pushcfunction(L, imgui_endtabbar, ("ImGui.EndTabBar"));
    lua_setfield(L, -2, ("EndTabBar"));
    lua_pushcfunction(L, imgui_endtabitem, ("ImGui.EndTabItem"));
    lua_setfield(L, -2, ("EndTabItem"));
    lua_pushcfunction(L, imgui_combo, ("ImGui.Combo"));
    lua_setfield(L, -2, ("Combo"));
    lua_pushcfunction(L, imgui_listbox, ("ImGui.ListBox"));
    lua_setfield(L, -2, ("ListBox"));
    lua_pushcfunction(L, imgui_colorpicker4, ("ImGui.ColorPicker4"));
    lua_setfield(L, -2, ("ColorPicker4"));
    lua_pushcfunction(L, imgui_colorpicker4, ("ImGui.ColorEdit4"));
    lua_setfield(L, -2, ("ColorEdit4"));
    lua_pushcfunction(L, imgui_collapsingheader, ("ImGui.CollapsingHeader"));
    lua_setfield(L, -2, ("CollapsingHeader"));
    lua_pushcfunction(L, imgui_treenode, ("ImGui.TreeNode"));
    lua_setfield(L, -2, ("TreeNode"));
    lua_pushcfunction(L, imgui_treepop, ("ImGui.TreePop"));
    lua_setfield(L, -2, ("TreePop"));
    lua_pushcfunction(L, imgui_tooltip, ("ImGui.Tooltip"));
    lua_setfield(L, -2, ("Tooltip"));
    lua_pushcfunction(L, imgui_tooltip, ("ImGui.SetTooltip"));
    lua_setfield(L, -2, ("SetTooltip"));
    lua_pushcfunction(L, imgui_columns, ("ImGui.Columns"));
    lua_setfield(L, -2, ("Columns"));
    lua_pushcfunction(L, imgui_nextcolumn, ("ImGui.NextColumn"));
    lua_setfield(L, -2, ("NextColumn"));
    lua_pushcfunction(L, imgui_textcolored, ("ImGui.TextColored"));
    lua_setfield(L, -2, ("TextColored"));
    lua_pushcfunction(L, imgui_textwrapped, ("ImGui.TextWrapped"));
    lua_setfield(L, -2, ("TextWrapped"));
    lua_pushcfunction(L, imgui_textdisabled, ("ImGui.TextDisabled"));
    lua_setfield(L, -2, ("TextDisabled"));
    lua_pushcfunction(L, imgui_bullettext, ("ImGui.BulletText"));
    lua_setfield(L, -2, ("BulletText"));
    lua_pushcfunction(L, imgui_bullet, ("ImGui.Bullet"));
    lua_setfield(L, -2, ("Bullet"));
    lua_pushcfunction(L, imgui_newline, ("ImGui.NewLine"));
    lua_setfield(L, -2, ("NewLine"));
    lua_pushcfunction(L, imgui_newline, ("ImGui.Dummy"));
    lua_setfield(L, -2, ("Dummy"));
    lua_pushcfunction(L, imgui_pushid, ("ImGui.PushID"));
    lua_setfield(L, -2, ("PushID"));
    lua_pushcfunction(L, imgui_popid, ("ImGui.PopID"));
    lua_setfield(L, -2, ("PopID"));
    lua_pushcfunction(L, imgui_selectable, ("ImGui.Selectable"));
    lua_setfield(L, -2, ("Selectable"));
    lua_pushcfunction(L, imgui_radiobutton, ("ImGui.RadioButton"));
    lua_setfield(L, -2, ("RadioButton"));
    lua_pushcfunction(L, imgui_plotlines, ("ImGui.PlotLines"));
    lua_setfield(L, -2, ("PlotLines"));
    lua_pushcfunction(L, imgui_plothistogram, ("ImGui.PlotHistogram"));
    lua_setfield(L, -2, ("PlotHistogram"));
    lua_pushcfunction(L, imgui_setnextwindowscroll, ("ImGui.SetNextWindowScroll"));
    lua_setfield(L, -2, ("SetNextWindowScroll"));
    lua_pushcfunction(L, imgui_begintooltipex, ("ImGui.BeginTooltipEx"));
    lua_setfield(L, -2, ("BeginTooltipEx"));
    lua_pushcfunction(L, imgui_buttonex, ("ImGui.ButtonEx"));
    lua_setfield(L, -2, ("ButtonEx"));
    lua_pushcfunction(L, imgui_arrowbuttonex, ("ImGui.ArrowButtonEx"));
    lua_setfield(L, -2, ("ArrowButtonEx"));
    lua_pushcfunction(L, imgui_coloredit3, ("ImGui.ColorEdit3"));
    lua_setfield(L, -2, ("ColorEdit3"));
    lua_pushcfunction(L, imgui_colorpicker3, ("ImGui.ColorPicker3"));
    lua_setfield(L, -2, ("ColorPicker3"));
    lua_pushcfunction(L, imgui_treenodeex, ("ImGui.TreeNodeEx"));
    lua_setfield(L, -2, ("TreeNodeEx"));
    lua_pushcfunction(L, imgui_aligntext, ("ImGui.AlignTextToFramePadding"));
    lua_setfield(L, -2, ("AlignTextToFramePadding"));
    lua_pushcfunction(L, imgui_sliderangle, ("ImGui.SliderAngle"));
    lua_setfield(L, -2, ("SliderAngle"));
    lua_pushcfunction(L, imgui_calctextsize, ("ImGui.CalcTextSize"));
    lua_setfield(L, -2, ("CalcTextSize"));
    lua_pushcfunction(L, imgui_drawline, ("ImGui.DrawLine"));
    lua_setfield(L, -2, ("DrawLine"));
    lua_pushcfunction(L, imgui_drawrect, ("ImGui.DrawRect"));
    lua_setfield(L, -2, ("DrawRect"));
    lua_pushcfunction(L, imgui_drawrectfilled, ("ImGui.DrawRectFilled"));
    lua_setfield(L, -2, ("DrawRectFilled"));
    lua_pushcfunction(L, imgui_drawcircle, ("ImGui.DrawCircle"));
    lua_setfield(L, -2, ("DrawCircle"));
    lua_pushcfunction(L, imgui_drawcirclefilled, ("ImGui.DrawCircleFilled"));
    lua_setfield(L, -2, ("DrawCircleFilled"));
    lua_pushcfunction(L, imgui_drawtext, ("ImGui.DrawText"));
    lua_setfield(L, -2, ("DrawText"));
    lua_pushcfunction(L, imgui_getstylecolorname, ("ImGui.GetStyleColorName"));
    lua_setfield(L, -2, ("GetStyleColorName"));
    lua_pushcfunction(L, imgui_dockspace, ("ImGui.DockSpace"));
    lua_setfield(L, -2, ("DockSpace"));
    lua_pushcfunction(L, imgui_begindragdropsource, ("ImGui.BeginDragDropSource"));
    lua_setfield(L, -2, ("BeginDragDropSource"));
    lua_pushcfunction(L, imgui_enddragdropsource, ("ImGui.EndDragDropSource"));
    lua_setfield(L, -2, ("EndDragDropSource"));
    lua_pushcfunction(L, imgui_setdragdroppayload, ("ImGui.SetDragDropPayload"));
    lua_setfield(L, -2, ("SetDragDropPayload"));
    lua_pushcfunction(L, imgui_begindragdroptarget, ("ImGui.BeginDragDropTarget"));
    lua_setfield(L, -2, ("BeginDragDropTarget"));
    lua_pushcfunction(L, imgui_enddragdroptarget, ("ImGui.EndDragDropTarget"));
    lua_setfield(L, -2, ("EndDragDropTarget"));
    lua_pushcfunction(L, imgui_acceptdragdroppayload, ("ImGui.AcceptDragDropPayload"));
    lua_setfield(L, -2, ("AcceptDragDropPayload"));
    lua_pushcfunction(L, imgui_inputtextmultiline, ("ImGui.InputTextMultiline"));
    lua_setfield(L, -2, ("InputTextMultiline"));
    lua_pushcfunction(L, imgui_inputtextwithhint, ("ImGui.InputTextWithHint"));
    lua_setfield(L, -2, ("InputTextWithHint"));
    lua_pushcfunction(L, imgui_getstylecolorvec4, ("ImGui.GetStyleColorVec4"));
    lua_setfield(L, -2, ("GetStyleColorVec4"));
    lua_pushcfunction(L, imgui_isitemactivated, ("ImGui.IsItemActivated"));
    lua_setfield(L, -2, ("IsItemActivated"));
    lua_pushcfunction(L, imgui_isitemdeactivated, ("ImGui.IsItemDeactivated"));
    lua_setfield(L, -2, ("IsItemDeactivated"));
    lua_pushcfunction(L, imgui_isitemdeactivatedafteredit, ("ImGui.IsItemDeactivatedAfterEdit"));
    lua_setfield(L, -2, ("IsItemDeactivatedAfterEdit"));
    lua_pushcfunction(L, imgui_isitemtoggledopen, ("ImGui.IsItemToggledOpen"));
    lua_setfield(L, -2, ("IsItemToggledOpen"));
    lua_pushcfunction(L, imgui_getcursorposx, ("ImGui.GetCursorPosX"));
    lua_setfield(L, -2, ("GetCursorPosX"));
    lua_pushcfunction(L, imgui_getcursorposy, ("ImGui.GetCursorPosY"));
    lua_setfield(L, -2, ("GetCursorPosY"));
    lua_pushcfunction(L, imgui_setcursorscreenpos, ("ImGui.SetCursorScreenPos"));
    lua_setfield(L, -2, ("SetCursorScreenPos"));
    lua_pushcfunction(L, imgui_openpopuponitemclick, ("ImGui.OpenPopupOnItemClick"));
    lua_setfield(L, -2, ("OpenPopupOnItemClick"));
    lua_pushcfunction(L, imgui_settabitemclosed, ("ImGui.SetTabItemClosed"));
    lua_setfield(L, -2, ("SetTabItemClosed"));
    lua_pushcfunction(L, imgui_setitemtooltip, ("ImGui.SetItemTooltip"));
    lua_setfield(L, -2, ("SetItemTooltip"));
    lua_pushcfunction(L, imgui_tablesetbgcolor, ("ImGui.TableSetBgColor"));
    lua_setfield(L, -2, ("TableSetBgColor"));
    lua_pushcfunction(L, imgui_tablesetcolumnenabled, ("ImGui.TableSetColumnEnabled"));
    lua_setfield(L, -2, ("TableSetColumnEnabled"));
    lua_pushcfunction(L, imgui_tableheader, ("ImGui.TableHeader"));
    lua_setfield(L, -2, ("TableHeader"));
    lua_pushcfunction(L, imgui_getcoloru32, ("ImGui.GetColorU32"));
    lua_setfield(L, -2, ("GetColorU32"));
    lua_pushcfunction(L, imgui_setnextwindowsizeconstraints, ("ImGui.SetNextWindowSizeConstraints"));
    lua_setfield(L, -2, ("SetNextWindowSizeConstraints"));
    lua_pushcfunction(L, imgui_tabitembutton, ("ImGui.TabItemButton"));
    lua_setfield(L, -2, ("TabItemButton"));
    lua_pushcfunction(L, imgui_getmousedragdelta, ("ImGui.GetMouseDragDelta"));
    lua_setfield(L, -2, ("GetMouseDragDelta"));
    lua_pushcfunction(L, imgui_resetmousedragdelta, ("ImGui.ResetMouseDragDelta"));
    lua_setfield(L, -2, ("ResetMouseDragDelta"));
    lua_pushcfunction(L, imgui_pushcliprect, ("ImGui.PushClipRect"));
    lua_setfield(L, -2, ("PushClipRect"));
    lua_pushcfunction(L, imgui_popcliprect, ("ImGui.PopClipRect"));
    lua_setfield(L, -2, ("PopClipRect"));
    lua_pushcfunction(L, imgui_setscrollherex, ("ImGui.SetScrollHereX"));
    lua_setfield(L, -2, ("SetScrollHereX"));
    lua_pushcfunction(L, imgui_pushallowfocus, ("ImGui.PushAllowKeyboardFocus"));
    lua_setfield(L, -2, ("PushAllowKeyboardFocus"));
    lua_pushcfunction(L, imgui_popallowfocus, ("ImGui.PopAllowKeyboardFocus"));
    lua_setfield(L, -2, ("PopAllowKeyboardFocus"));
    lua_pushcfunction(L, imgui_tablesetcolumnindex, ("ImGui.TableSetColumnIndex"));
    lua_setfield(L, -2, ("TableSetColumnIndex"));
    lua_pushcfunction(L, imgui_tablesetupscrollfreeze, ("ImGui.TableSetupScrollFreeze"));
    lua_setfield(L, -2, ("TableSetupScrollFreeze"));
    lua_pushcfunction(L, imgui_tablegetcolumnflags, ("ImGui.TableGetColumnFlags"));
    lua_setfield(L, -2, ("TableGetColumnFlags"));
    lua_pushcfunction(L, imgui_iswindowappearing, ("ImGui.IsWindowAppearing"));
    lua_setfield(L, -2, ("IsWindowAppearing"));
    lua_pushcfunction(L, imgui_iswindowcollapsed, ("ImGui.IsWindowCollapsed"));
    lua_setfield(L, -2, ("IsWindowCollapsed"));
    lua_pushcfunction(L, imgui_getmousecursor, ("ImGui.GetMouseCursor"));
    lua_setfield(L, -2, ("GetMouseCursor"));
    lua_pushcfunction(L, imgui_begincombo, ("ImGui.BeginCombo"));
    lua_setfield(L, -2, ("BeginCombo"));
    lua_pushcfunction(L, imgui_endcombo, ("ImGui.EndCombo"));
    lua_setfield(L, -2, ("EndCombo"));
    lua_pushcfunction(L, imgui_pushitemflag, ("ImGui.PushItemFlag"));
    lua_setfield(L, -2, ("PushItemFlag"));
    lua_pushcfunction(L, imgui_popitemflag, ("ImGui.PopItemFlag"));
    lua_setfield(L, -2, ("PopItemFlag"));
    lua_pushcfunction(L, imgui_setmousecursor, ("ImGui.SetMouseCursor"));
    lua_setfield(L, -2, ("SetMouseCursor"));
    lua_pushcfunction(L, imgui_isitemactive, ("ImGui.IsItemActive"));
    lua_setfield(L, -2, ("IsItemActive"));
    lua_pushcfunction(L, imgui_isitemclicked, ("ImGui.IsItemClicked"));
    lua_setfield(L, -2, ("IsItemClicked"));
    lua_pushcfunction(L, imgui_isitemedited, ("ImGui.IsItemEdited"));
    lua_setfield(L, -2, ("IsItemEdited"));
    lua_pushcfunction(L, imgui_isitemfocused, ("ImGui.IsItemFocused"));
    lua_setfield(L, -2, ("IsItemFocused"));
    lua_pushcfunction(L, imgui_isitemvisible, ("ImGui.IsItemVisible"));
    lua_setfield(L, -2, ("IsItemVisible"));
    lua_pushcfunction(L, imgui_isanyitemhovered, ("ImGui.IsAnyItemHovered"));
    lua_setfield(L, -2, ("IsAnyItemHovered"));
    lua_pushcfunction(L, imgui_isanyitemactive, ("ImGui.IsAnyItemActive"));
    lua_setfield(L, -2, ("IsAnyItemActive"));
    lua_pushcfunction(L, imgui_isanyitemfocused, ("ImGui.IsAnyItemFocused"));
    lua_setfield(L, -2, ("IsAnyItemFocused"));
    lua_pushcfunction(L, imgui_getframeheight, ("ImGui.GetFrameHeight"));
    lua_setfield(L, -2, ("GetFrameHeight"));
    lua_pushcfunction(L, imgui_getframeheightwithspacing, ("ImGui.GetFrameHeightWithSpacing"));
    lua_setfield(L, -2, ("GetFrameHeightWithSpacing"));
    lua_pushcfunction(L, imgui_gettextlineheightwithspacing, ("ImGui.GetTextLineHeightWithSpacing"));
    lua_setfield(L, -2, ("GetTextLineHeightWithSpacing"));
    lua_pushcfunction(L, imgui_getcontentregionmax, ("ImGui.GetContentRegionMax"));
    lua_setfield(L, -2, ("GetContentRegionMax"));
    lua_pushcfunction(L, imgui_getcursorstartpos, ("ImGui.GetCursorStartPos"));
    lua_setfield(L, -2, ("GetCursorStartPos"));
    lua_pushcfunction(L, imgui_getscrollmaxx, ("ImGui.GetScrollMaxX"));
    lua_setfield(L, -2, ("GetScrollMaxX"));
    lua_pushcfunction(L, imgui_getscrollmaxy, ("ImGui.GetScrollMaxY"));
    lua_setfield(L, -2, ("GetScrollMaxY"));
    lua_pushcfunction(L, imgui_getid, ("ImGui.GetID"));
    lua_setfield(L, -2, ("GetID"));
    lua_pushcfunction(L, imgui_textex, ("ImGui.TextEx"));
    lua_setfield(L, -2, ("TextEx"));
    lua_pushcfunction(L, imgui_beginpopupcontextitem, ("ImGui.BeginPopupContextItem"));
    lua_setfield(L, -2, ("BeginPopupContextItem"));
    lua_pushcfunction(L, imgui_beginpopupcontextwindow, ("ImGui.BeginPopupContextWindow"));
    lua_setfield(L, -2, ("BeginPopupContextWindow"));
    lua_pushcfunction(L, imgui_beginpopupcontextvoid, ("ImGui.BeginPopupContextVoid"));
    lua_setfield(L, -2, ("BeginPopupContextVoid"));
    lua_pushcfunction(L, imgui_begingroup, ("ImGui.BeginGroup"));
    lua_setfield(L, -2, ("BeginGroup"));
    lua_pushcfunction(L, imgui_endgroup, ("ImGui.EndGroup"));
    lua_setfield(L, -2, ("EndGroup"));
    lua_pushcfunction(L, imgui_beginlistbox, ("ImGui.BeginListBox"));
    lua_setfield(L, -2, ("BeginListBox"));
    lua_pushcfunction(L, imgui_endlistbox, ("ImGui.EndListBox"));
    lua_setfield(L, -2, ("EndListBox"));
    lua_pushcfunction(L, imgui_begintooltip, ("ImGui.BeginTooltip"));
    lua_setfield(L, -2, ("BeginTooltip"));
    lua_pushcfunction(L, imgui_endtooltip, ("ImGui.EndTooltip"));
    lua_setfield(L, -2, ("EndTooltip"));
    lua_pushcfunction(L, imgui_setnextwindowcontentsize, ("ImGui.SetNextWindowContentSize"));
    lua_setfield(L, -2, ("SetNextWindowContentSize"));
    lua_pushcfunction(L, imgui_setitemallowoverlap, ("ImGui.SetItemAllowOverlap"));
    lua_setfield(L, -2, ("SetItemAllowOverlap"));
    lua_pushcfunction(L, imgui_colorbutton, ("ImGui.ColorButton"));
    lua_setfield(L, -2, ("ColorButton"));
    lua_pushcfunction(L, imgui_smallbutton, ("ImGui.SmallButton"));
    lua_setfield(L, -2, ("SmallButton"));
    lua_pushcfunction(L, imgui_arrowbutton, ("ImGui.ArrowButton"));
    lua_setfield(L, -2, ("ArrowButton"));
    lua_pushcfunction(L, imgui_invisiblebutton, ("ImGui.InvisibleButton"));
    lua_setfield(L, -2, ("InvisibleButton"));
    lua_pushcfunction(L, imgui_separatortext, ("ImGui.SeparatorText"));
    lua_setfield(L, -2, ("SeparatorText"));
    lua_pushcfunction(L, imgui_ismousedown, ("ImGui.IsMouseDown"));
    lua_setfield(L, -2, ("IsMouseDown"));
    lua_pushcfunction(L, imgui_ismouseclicked, ("ImGui.IsMouseClicked"));
    lua_setfield(L, -2, ("IsMouseClicked"));
    lua_pushcfunction(L, imgui_ismousereleased, ("ImGui.IsMouseReleased"));
    lua_setfield(L, -2, ("IsMouseReleased"));
    lua_pushcfunction(L, imgui_ismousedoubleclicked, ("ImGui.IsMouseDoubleClicked"));
    lua_setfield(L, -2, ("IsMouseDoubleClicked"));
    lua_pushcfunction(L, imgui_ismousedragging, ("ImGui.IsMouseDragging"));
    lua_setfield(L, -2, ("IsMouseDragging"));
    lua_pushcfunction(L, imgui_getclipboardtext, ("ImGui.GetClipboardText"));
    lua_setfield(L, -2, ("GetClipboardText"));
    lua_pushcfunction(L, imgui_setclipboardtext, ("ImGui.SetClipboardText"));
    lua_setfield(L, -2, ("SetClipboardText"));
    lua_pushcfunction(L, imgui_image, ("ImGui.Image"));
    lua_setfield(L, -2, ("Image"));
    lua_pushcfunction(L, imgui_imagebutton, ("ImGui.ImageButton"));
    lua_setfield(L, -2, ("ImageButton"));
    lua_pushcfunction(L, imgui_setcursorpos, ("ImGui.SetCursorPos"));
    lua_setfield(L, -2, ("SetCursorPos"));
    lua_pushcfunction(L, imgui_setcursorposx, ("ImGui.SetCursorPosX"));
    lua_setfield(L, -2, ("SetCursorPosX"));
    lua_pushcfunction(L, imgui_setcursorposy, ("ImGui.SetCursorPosY"));
    lua_setfield(L, -2, ("SetCursorPosY"));
    lua_pushcfunction(L, imgui_setscrollx, ("ImGui.SetScrollX"));
    lua_setfield(L, -2, ("SetScrollX"));
    lua_pushcfunction(L, imgui_setscrolly, ("ImGui.SetScrollY"));
    lua_setfield(L, -2, ("SetScrollY"));
    lua_pushcfunction(L, imgui_getwindowpos, ("ImGui.GetWindowPos"));
    lua_setfield(L, -2, ("GetWindowPos"));
    lua_pushcfunction(L, imgui_getwindowsize, ("ImGui.GetWindowSize"));
    lua_setfield(L, -2, ("GetWindowSize"));
    lua_pushcfunction(L, imgui_getscrollx, ("ImGui.GetScrollX"));
    lua_setfield(L, -2, ("GetScrollX"));
    lua_pushcfunction(L, imgui_getscrolly, ("ImGui.GetScrollY"));
    lua_setfield(L, -2, ("GetScrollY"));
    lua_pushcfunction(L, imgui_indent, ("ImGui.Indent"));
    lua_setfield(L, -2, ("Indent"));
    lua_pushcfunction(L, imgui_unindent, ("ImGui.Unindent"));
    lua_setfield(L, -2, ("Unindent"));
    lua_pushcfunction(L, imgui_setnextitemopen, ("ImGui.SetNextItemOpen"));
    lua_setfield(L, -2, ("SetNextItemOpen"));
    lua_pushcfunction(L, imgui_setscrollherey, ("ImGui.SetScrollHereY"));
    lua_setfield(L, -2, ("SetScrollHereY"));
    lua_pushcfunction(L, imgui_setitemdefaultfocus, ("ImGui.SetItemDefaultFocus"));
    lua_setfield(L, -2, ("SetItemDefaultFocus"));
    lua_pushcfunction(L, imgui_getfontsize, ("ImGui.GetFontSize"));
    lua_setfield(L, -2, ("GetFontSize"));
    lua_pushcfunction(L, imgui_gettextlineheight, ("ImGui.GetTextLineHeight"));
    lua_setfield(L, -2, ("GetTextLineHeight"));
    lua_pushcfunction(L, imgui_iswindowfocused, ("ImGui.IsWindowFocused"));
    lua_setfield(L, -2, ("IsWindowFocused"));
    lua_pushcfunction(L, imgui_iswindowhovered, ("ImGui.IsWindowHovered"));
    lua_setfield(L, -2, ("IsWindowHovered"));
    lua_pushcfunction(L, imgui_getitemrectmin, ("ImGui.GetItemRectMin"));
    lua_setfield(L, -2, ("GetItemRectMin"));
    lua_pushcfunction(L, imgui_getitemrectmax, ("ImGui.GetItemRectMax"));
    lua_setfield(L, -2, ("GetItemRectMax"));
    lua_pushcfunction(L, imgui_getitemrectsize, ("ImGui.GetItemRectSize"));
    lua_setfield(L, -2, ("GetItemRectSize"));
    lua_pushcfunction(L, imgui_tablegetcolumncount, ("ImGui.TableGetColumnCount"));
    lua_setfield(L, -2, ("TableGetColumnCount"));
    lua_pushcfunction(L, imgui_tablegetcolumnindex, ("ImGui.TableGetColumnIndex"));
    lua_setfield(L, -2, ("TableGetColumnIndex"));
    lua_pushcfunction(L, imgui_tablegetrowindex, ("ImGui.TableGetRowIndex"));
    lua_setfield(L, -2, ("TableGetRowIndex"));
    lua_pushcfunction(L, imgui_tablegetcolumnname, ("ImGui.TableGetColumnName"));
    lua_setfield(L, -2, ("TableGetColumnName"));
    lua_pushcfunction(L, imgui_stylecolorsdark, ("ImGui.StyleColorsDark"));
    lua_setfield(L, -2, ("StyleColorsDark"));
    lua_pushcfunction(L, imgui_stylecolorsclassic, ("ImGui.StyleColorsClassic"));
    lua_setfield(L, -2, ("StyleColorsClassic"));
    lua_pushcfunction(L, imgui_stylecolorslight, ("ImGui.StyleColorsLight"));
    lua_setfield(L, -2, ("StyleColorsLight"));
    lua_pushcfunction(L, imgui_dragfloat, ("ImGui.DragFloat"));
    lua_setfield(L, -2, ("DragFloat"));
    lua_pushcfunction(L, imgui_dragint, ("ImGui.DragInt"));
    lua_setfield(L, -2, ("DragInt"));
    lua_pushcfunction(L, imgui_inputfloat, ("ImGui.InputFloat"));
    lua_setfield(L, -2, ("InputFloat"));
    lua_pushcfunction(L, imgui_inputint, ("ImGui.InputInt"));
    lua_setfield(L, -2, ("InputInt"));
    lua_pushcfunction(L, imgui_beginpopupmodal, ("ImGui.BeginPopupModal"));
    lua_setfield(L, -2, ("BeginPopupModal"));
    lua_pushcfunction(L, imgui_beginmainmenubar, ("ImGui.BeginMainMenuBar"));
    lua_setfield(L, -2, ("BeginMainMenuBar"));
    lua_pushcfunction(L, imgui_endmainmenubar, ("ImGui.EndMainMenuBar"));
    lua_setfield(L, -2, ("EndMainMenuBar"));
    lua_pushcfunction(L, imgui_beginitemtooltip, ("ImGui.BeginItemTooltip"));
    lua_setfield(L, -2, ("BeginItemTooltip"));
    lua_pushcfunction(L, imgui_endtooltip, ("ImGui.EndTooltip"));
    lua_setfield(L, -2, ("EndTooltip"));
    lua_pushcfunction(L, imgui_setnextwindowbgalpha, ("ImGui.SetNextWindowBgAlpha"));
    lua_setfield(L, -2, ("SetNextWindowBgAlpha"));
    lua_pushcfunction(L, imgui_pushtextwrappos, ("ImGui.PushTextWrapPos"));
    lua_setfield(L, -2, ("PushTextWrapPos"));
    lua_pushcfunction(L, imgui_poptextwrappos, ("ImGui.PopTextWrapPos"));
    lua_setfield(L, -2, ("PopTextWrapPos"));
    lua_pushcfunction(L, imgui_setkeyboardfocushere, ("ImGui.SetKeyboardFocusHere"));
    lua_setfield(L, -2, ("SetKeyboardFocusHere"));
    lua_pushcfunction(L, imgui_isitemhovered, ("ImGui.IsItemHovered"));
    lua_setfield(L, -2, ("IsItemHovered"));
    lua_pushcfunction(L, imgui_openpopup, ("ImGui.OpenPopup"));
    lua_setfield(L, -2, ("OpenPopup"));
    lua_pushcfunction(L, imgui_beginpopup, ("ImGui.BeginPopup"));
    lua_setfield(L, -2, ("BeginPopup"));
    lua_pushcfunction(L, imgui_endpopup, ("ImGui.EndPopup"));
    lua_setfield(L, -2, ("EndPopup"));
    lua_pushcfunction(L, imgui_closecurrentpopup, ("ImGui.CloseCurrentPopup"));
    lua_setfield(L, -2, ("CloseCurrentPopup"));
    lua_pushcfunction(L, imgui_ispopupopen, ("ImGui.IsPopupOpen"));
    lua_setfield(L, -2, ("IsPopupOpen"));
    lua_pushcfunction(L, imgui_pushstylevar, ("ImGui.PushStyleVar"));
    lua_setfield(L, -2, ("PushStyleVar"));
    lua_pushcfunction(L, imgui_popstylevar, ("ImGui.PopStyleVar"));
    lua_setfield(L, -2, ("PopStyleVar"));
    lua_pushcfunction(L, imgui_setnextwindowcollapsed, ("ImGui.SetNextWindowCollapsed"));
    lua_setfield(L, -2, ("SetNextWindowCollapsed"));
    lua_pushcfunction(L, imgui_setnextwindowfocus, ("ImGui.SetNextWindowFocus"));
    lua_setfield(L, -2, ("SetNextWindowFocus"));
    lua_pushcfunction(L, imgui_pushitemwidth, ("ImGui.PushItemWidth"));
    lua_setfield(L, -2, ("PushItemWidth"));
    lua_pushcfunction(L, imgui_popitemwidth, ("ImGui.PopItemWidth"));
    lua_setfield(L, -2, ("PopItemWidth"));
    lua_pushcfunction(L, imgui_setnextitemwidth, ("ImGui.SetNextItemWidth"));
    lua_setfield(L, -2, ("SetNextItemWidth"));
    lua_pushcfunction(L, imgui_beginmenubar, ("ImGui.BeginMenuBar"));
    lua_setfield(L, -2, ("BeginMenuBar"));
    lua_pushcfunction(L, imgui_endmenubar, ("ImGui.EndMenuBar"));
    lua_setfield(L, -2, ("EndMenuBar"));
    lua_pushcfunction(L, imgui_beginmenu, ("ImGui.BeginMenu"));
    lua_setfield(L, -2, ("BeginMenu"));
    lua_pushcfunction(L, imgui_endmenu, ("ImGui.EndMenu"));
    lua_setfield(L, -2, ("EndMenu"));
    lua_pushcfunction(L, imgui_menuitem, ("ImGui.MenuItem"));
    lua_setfield(L, -2, ("MenuItem"));
    lua_pushcfunction(L, imgui_begintable, ("ImGui.BeginTable"));
    lua_setfield(L, -2, ("BeginTable"));
    lua_pushcfunction(L, imgui_endtable, ("ImGui.EndTable"));
    lua_setfield(L, -2, ("EndTable"));
    lua_pushcfunction(L, imgui_tablenextrow, ("ImGui.TableNextRow"));
    lua_setfield(L, -2, ("TableNextRow"));
    lua_pushcfunction(L, imgui_tablenextcolumn, ("ImGui.TableNextColumn"));
    lua_setfield(L, -2, ("TableNextColumn"));
    lua_pushcfunction(L, imgui_tablesetupcolumn, ("ImGui.TableSetupColumn"));
    lua_setfield(L, -2, ("TableSetupColumn"));
    lua_pushcfunction(L, imgui_tableheadersrow, ("ImGui.TableHeadersRow"));
    lua_setfield(L, -2, ("TableHeadersRow"));
    lua_pushcfunction(L, imgui_pushfont, ("ImGui.PushFont"));
    lua_setfield(L, -2, ("PushFont"));
    lua_pushcfunction(L, imgui_popfont, ("ImGui.PopFont"));
    lua_setfield(L, -2, ("PopFont"));
    lua_pushcfunction(L, imgui_pushstylecolor, ("ImGui.PushStyleColor"));
    lua_setfield(L, -2, ("PushStyleColor"));
    lua_pushcfunction(L, imgui_popstylecolor, ("ImGui.PopStyleColor"));
    lua_setfield(L, -2, ("PopStyleColor"));
    lua_pushcfunction(L, imgui_beginchild, ("ImGui.BeginChild"));
    lua_setfield(L, -2, ("BeginChild"));
    lua_pushcfunction(L, imgui_endchild, ("ImGui.EndChild"));
    lua_setfield(L, -2, ("EndChild"));
    lua_pushcfunction(L, imgui_setnextwindowsize, ("ImGui.SetNextWindowSize"));
    lua_setfield(L, -2, ("SetNextWindowSize"));
    lua_pushcfunction(L, imgui_setnextwindowpos, ("ImGui.SetNextWindowPos"));
    lua_setfield(L, -2, ("SetNextWindowPos"));
    lua_pushcfunction(L, imgui_iskeydown, ("ImGui.IsKeyDown"));
    lua_setfield(L, -2, ("IsKeyDown"));
    lua_pushcfunction(L, imgui_iskeypressed, ("ImGui.IsKeyPressed"));
    lua_setfield(L, -2, ("IsKeyPressed"));
    lua_pushcfunction(L, imgui_iskeyreleased, ("ImGui.IsKeyReleased"));
    lua_setfield(L, -2, ("IsKeyReleased"));
    lua_pushcfunction(L, imgui_getcursorpos, ("ImGui.GetCursorPos"));
    lua_setfield(L, -2, ("GetCursorPos"));
    lua_pushcfunction(L, imgui_getcursorscreenpos, ("ImGui.GetCursorScreenPos"));
    lua_setfield(L, -2, ("GetCursorScreenPos"));
    lua_pushcfunction(L, imgui_getcontentregionavail, ("ImGui.GetContentRegionAvail"));
    lua_setfield(L, -2, ("GetContentRegionAvail"));
    lua_pushcfunction(L, imgui_getframecount, ("ImGui.GetFrameCount"));
    lua_setfield(L, -2, ("GetFrameCount"));
    lua_pushcfunction(L, imgui_getmousepos, ("ImGui.GetMousePos"));
    lua_setfield(L, -2, ("GetMousePos"));

    lua_pushvalue(L, -1);
    lua_setglobal(L, ("imgui"));
    lua_setglobal(L, ("ImGui"));
}

void note_frame(float mouseX, float mouseY)
{
    g_frameCount.fetch_add(1, std::memory_order_relaxed);
    g_mouseX.store(mouseX, std::memory_order_relaxed);
    g_mouseY.store(mouseY, std::memory_order_relaxed);
}

void run_on_render(lua_State* L)
{
    if (!L || g_onRenderRef == LUA_NOREF)
        return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_onRenderRef);
    if (!lua_isfunction(L, -1))
    {
        lua_pop(L, 1);
        return;
    }
    if (lua_pcall(L, 0, 0, 0) != LUA_OK)
    {
        const char* err = lua_tostring(L, -1);
        if (err)
            LOGF("ImGui", "OnRender error: %s", err);
        lua_pop(L, 1);
    }
    // Drop an open Begin so a callback that errors cannot leak the window
    // selection into the next frame.
    g_currentWindow.clear();
}
} // namespace Luaui
