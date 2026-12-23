#include "client/env/libs/drawing/helpers/drawfont.hpp"

#include "client/env/libs/drawing/drawing.hpp"

#include <windows.h>

#include <imgui/backends/imgui_impl_dx11.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <shared_mutex>
#include <vector>

namespace Drawing
{
std::shared_mutex g_fontMutex;

namespace
{
const char* kDrawFontMeta = "ShitaroDrawFont";

// Register() permanently grows the shared atlas, so every added font costs
// texture memory until the process ends. These caps keep one Lua script from
// exhausting it: 16 fonts, 96 px, 8192 requested code points, and a 4096^2
// pixel budget for the whole atlas (D3D11 allows 16384 per side; the budget is
// deliberately conservative because the packer can be very tall).
constexpr int kMaxRegisteredFonts = 16;
constexpr std::size_t kMaxGlyphCodepoints = 8192;
constexpr float kMaxPixelSize = 96.0f;
constexpr float kMaxAtlasSide = 4096.0f;

int g_registeredFonts = 0; // guarded by g_fontMutex

// ImFontConfig keeps the GlyphRanges pointer and Build() dereferences it again
// on every rebuild, so the range arrays must outlive Register(). Bounded by
// kMaxRegisteredFonts; inner vector buffers stay stable when the outer vector
// grows.
std::vector<std::vector<ImWchar>> g_glyphRangeStorage;

void EnsureDrawFontMetatable(lua_State* L);

// stb_truetype receives no length and trusts the sfnt table offsets, so first
// reject anything that is not even a font container.
bool LooksLikeFont(const void* data, std::size_t len)
{
    if (!data || len < 12)
        return false;
    const unsigned char* p = static_cast<const unsigned char*>(data);
    const unsigned int tag = ((unsigned int)p[0] << 24) | ((unsigned int)p[1] << 16) | ((unsigned int)p[2] << 8) | p[3];
    // TrueType, OpenType/CFF, 'true', font collection, 'typ1'.
    return tag == 0x00010000u || tag == 0x4F54544Fu || tag == 0x74727565u || tag == 0x74746366u || tag == 0x74797031u;
}

// Deliberately free of objects with destructors: MSVC refuses __try in a
// function that needs unwinding (C2712). A corrupt TTF can make stb_truetype
// read out of bounds, so the probe must fail closed instead of killing the
// client.
bool TryBuildProbe(ImFontAtlas& probe, void* data, std::size_t len, float pixelSize, const ImWchar* ranges)
{
    bool valid = false;
    __try
    {
        ImFontConfig cfg; // trivially destructible
        ImFont* font = probe.AddFontFromMemoryTTF(data, (int)len, pixelSize, &cfg, ranges);
        valid = font && probe.Build() && font->Glyphs.Size > 0 && probe.TexWidth > 0 && probe.TexHeight > 0 &&
                (float)probe.TexHeight <= kMaxAtlasSide;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        valid = false;
    }
    return valid;
}

int L_DF_Gc(lua_State* L)
{
    DrawFontUdata* ud = ToDrawFont(L, 1);
    if (ud)
    {
        // The atlas owns the ImFont; only the Lua handle dies here.
        ud->alive = false;
        ud->font = nullptr;
    }
    return 0;
}

int L_DF_ToString(lua_State* L)
{
    DrawFontUdata* ud = ToDrawFont(L, 1);
    lua_pushstring(L, (ud && ud->alive) ? "DrawFont" : "DrawFont<destroyed>");
    return 1;
}

int L_DF_GetTextBounds(lua_State* L)
{
    DrawFontUdata* ud = ToDrawFont(L, 1);
    if (!ud || !ud->alive || !ud->font)
        luaL_error(L, ("GetTextBounds: invalid DrawFont"));

    float size = (float)luaL_checknumber(L, 2);
    size_t textLen = 0;
    const char* text = luaL_checklstring(L, 3, &textLen);
    if (!std::isfinite(size) || size < 1.0f)
        size = 1.0f;
    if (size > 1024.0f)
        size = 1024.0f;

    ImVec2 bounds(0.0f, 0.0f);
    {
        // Shared: blocks only while another thread rebuilds the atlas, never
        // while a frame is being rendered.
        std::shared_lock<std::shared_mutex> lock(g_fontMutex);
        if (ud->alive && ud->font && ud->font->IsLoaded())
            bounds = ud->font->CalcTextSizeA(size, FLT_MAX, 0.0f, text, text + textLen);
    }

    // Calls back into Lua (Vector2.new); done after the lock is released so a
    // hooked constructor cannot deadlock against the atlas lock.
    PushVector2(L, bounds.x, bounds.y);
    return 1;
}

int L_DF_Index(lua_State* L)
{
    const char* key = luaL_checkstring(L, 2);
    DrawFontUdata* ud = ToDrawFont(L, 1);
    if (!ud || !ud->alive)
        luaL_error(L, ("attempt to index a destroyed DrawFont"));
    if (!strcmp(key, ("GetTextBounds")))
    {
        lua_pushcfunction(L, L_DF_GetTextBounds, ("GetTextBounds"));
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

// Reads `Glyphs` ({{number}}) into a zero-terminated ImWchar range list.
// A two-element group is read as a (first, last) range - the shape every font
// API uses - while longer groups are read as individual code points whose
// adjacent values are coalesced into ranges. Code points above the BMP are
// dropped: this build uses a 16-bit ImWchar (imconfig.h does not define
// IMGUI_USE_WCHAR32).
bool ParseGlyphRanges(lua_State* L, int tableIdx, std::vector<ImWchar>& out)
{
    tableIdx = lua_absindex(L, tableIdx);
    std::vector<unsigned int> points;
    std::vector<unsigned int> group;

    const int groups = (int)lua_objlen(L, tableIdx);
    if (groups > 4096)
        return false;
    for (int g = 1; g <= groups; ++g)
    {
        lua_rawgeti(L, tableIdx, g);
        if (!lua_istable(L, -1))
        {
            lua_pop(L, 1);
            return false;
        }
        const int count = (int)lua_objlen(L, -1);
        if (count > (int)kMaxGlyphCodepoints)
        {
            lua_pop(L, 1);
            return false;
        }
        group.clear();
        for (int i = 1; i <= count; ++i)
        {
            lua_rawgeti(L, -1, i);
            if (!lua_isnumber(L, -1))
            {
                lua_pop(L, 2);
                return false;
            }
            const double cp = lua_tonumber(L, -1);
            lua_pop(L, 1);
            if (!(cp >= 1.0) || cp > 65535.0)
                continue;
            group.push_back((unsigned int)cp);
            if (points.size() + group.size() > kMaxGlyphCodepoints)
            {
                lua_pop(L, 1);
                return false;
            }
        }
        lua_pop(L, 1);

        if (group.size() == 2 && group[0] < group[1])
        {
            out.push_back((ImWchar)group[0]);
            out.push_back((ImWchar)group[1]);
        }
        else
        {
            points.insert(points.end(), group.begin(), group.end());
        }
    }

    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    for (std::size_t i = 0; i < points.size();)
    {
        const ImWchar first = (ImWchar)points[i];
        ImWchar last = first;
        while (i + 1 < points.size() && points[i + 1] == (unsigned int)last + 1)
        {
            ++i;
            last = (ImWchar)points[i];
        }
        ++i;
        out.push_back(first);
        out.push_back(last);
    }
    if (!out.empty())
    {
        out.push_back(0);
        out.push_back(0);
    }
    return true;
}

ImFont* RegisterFontBytesImpl(const char* data, size_t dataLen, float pixelSize)
{
    if (!data || dataLen == 0 || !LooksLikeFont(data, dataLen))
        return nullptr;
    if (!std::isfinite(pixelSize) || pixelSize <= 0.0f)
        pixelSize = 24.0f;
    if (pixelSize > kMaxPixelSize)
        pixelSize = kMaxPixelSize;

    float probeSurface = 0.0f;
    {
        ImFontAtlas probe;
        void* probeData = IM_ALLOC(dataLen);
        if (!probeData)
            return nullptr;
        memcpy(probeData, data, dataLen);
        const bool valid = TryBuildProbe(probe, probeData, dataLen, pixelSize, nullptr);
        if (!valid)
            return nullptr;
        probeSurface = (float)probe.TexWidth * (float)probe.TexHeight;
    }

    ImFont* font = nullptr;
    {
        std::unique_lock<std::shared_mutex> lock(g_fontMutex);
        if (!ImGuiReady())
            return nullptr;
        ImGuiIO& io = ImGui::GetIO();
        if (g_registeredFonts >= kMaxRegisteredFonts)
            return nullptr;
        const float atlasSurface = (float)io.Fonts->TexWidth * (float)io.Fonts->TexHeight;
        if (atlasSurface + probeSurface > kMaxAtlasSide * kMaxAtlasSide)
            return nullptr;

        void* fontData = IM_ALLOC(dataLen);
        if (!fontData)
            return nullptr;
        memcpy(fontData, data, dataLen);
        ImFontConfig cfg;
        font = io.Fonts->AddFontFromMemoryTTF(fontData, (int)dataLen, pixelSize, &cfg);
        if (!font)
        {
            IM_FREE(fontData);
            return nullptr;
        }
        if (!io.Fonts->Build())
            return nullptr;
        ++g_registeredFonts;
        if (io.BackendRendererUserData)
            ImGui_ImplDX11_InvalidateDeviceObjects();
    }
    return font;
}

int L_DF_Register(lua_State* L)
{
    size_t dataLen = 0;
    const char* data = luaL_checklstring(L, 1, &dataLen);
    luaL_checktype(L, 2, LUA_TTABLE);

    lua_getfield(L, 2, ("PixelSize"));
    if (!lua_isnumber(L, -1))
    {
        lua_pop(L, 1);
        luaL_argerror(L, 2, ("PixelSize (number) expected"));
    }
    const double pixelSizeArg = lua_tonumber(L, -1);
    lua_pop(L, 1);
    if (!std::isfinite(pixelSizeArg) || pixelSizeArg <= 0.0)
        luaL_argerror(L, 2, ("PixelSize must be a positive finite number"));
    float pixelSize = (float)pixelSizeArg;
    if (pixelSize > kMaxPixelSize)
        pixelSize = kMaxPixelSize;

    std::vector<ImWchar> ranges;
    lua_getfield(L, 2, ("Glyphs"));
    if (!lua_isnil(L, -1))
    {
        if (!lua_istable(L, -1))
        {
            lua_pop(L, 1);
            luaL_argerror(L, 2, ("Glyphs ({{number}}) expected"));
        }
        if (!ParseGlyphRanges(L, -1, ranges))
        {
            lua_pop(L, 1);
            luaL_argerror(L, 2, ("Glyphs must be nested arrays of code points"));
        }
    }
    lua_pop(L, 1);

    if (dataLen == 0 || !LooksLikeFont(data, dataLen))
    {
        lua_pushnil(L);
        return 1;
    }

    // Validate the TTF in a throwaway atlas first. Build() on the live atlas
    // clears its texture data before packing, so a broken font there would
    // wipe every existing font, not just the new one.
    float probeSurface = 0.0f;
    {
        ImFontAtlas probe;
        void* probeData = IM_ALLOC(dataLen);
        if (!probeData)
        {
            lua_pushnil(L);
            return 1;
        }
        memcpy(probeData, data, dataLen);
        const bool valid =
            TryBuildProbe(probe, probeData, dataLen, pixelSize, ranges.empty() ? nullptr : ranges.data());
        if (!valid)
        {
            lua_pushnil(L);
            return 1;
        }
        probeSurface = (float)probe.TexWidth * (float)probe.TexHeight;
    }

    ImFont* font = nullptr;
    {
        std::unique_lock<std::shared_mutex> lock(g_fontMutex);
        if (!ImGuiReady())
        {
            lua_pushnil(L);
            return 1;
        }
        ImGuiIO& io = ImGui::GetIO();
        if (g_registeredFonts >= kMaxRegisteredFonts)
        {
            lua_pushnil(L);
            return 1;
        }
        const float atlasSurface = (float)io.Fonts->TexWidth * (float)io.Fonts->TexHeight;
        if (atlasSurface + probeSurface > kMaxAtlasSide * kMaxAtlasSide)
        {
            lua_pushnil(L);
            return 1;
        }

        void* fontData = IM_ALLOC(dataLen);
        if (!fontData)
        {
            lua_pushnil(L);
            return 1;
        }
        memcpy(fontData, data, dataLen);
        ImFontConfig cfg;
        const ImWchar* glyphRanges = nullptr;
        if (!ranges.empty())
        {
            // Bounded even across failed Builds: entries are never removed
            // because the atlas config may still reference them.
            if (g_glyphRangeStorage.size() >= (std::size_t)kMaxRegisteredFonts)
            {
                IM_FREE(fontData);
                lua_pushnil(L);
                return 1;
            }
            g_glyphRangeStorage.push_back(std::move(ranges));
            glyphRanges = g_glyphRangeStorage.back().data();
        }
        font = io.Fonts->AddFontFromMemoryTTF(fontData, (int)dataLen, pixelSize, &cfg, glyphRanges);
        if (!font)
        {
            IM_FREE(fontData);
            lua_pushnil(L);
            return 1;
        }
        if (!io.Fonts->Build())
        {
            // The font is already part of the atlas and cannot be removed; it
            // stays inert. Never hand out a handle to it.
            lua_pushnil(L);
            return 1;
        }
        ++g_registeredFonts;

        // Drop the cached font texture; the backend rebuilds it from the new
        // atlas in ImGui_ImplDX11_NewFrame (see imgui_impl_dx11.cpp:604).
        if (io.BackendRendererUserData)
            ImGui_ImplDX11_InvalidateDeviceObjects();
    }

    EnsureDrawFontMetatable(L);
    DrawFontUdata* ud = static_cast<DrawFontUdata*>(lua_newuserdata(L, sizeof(DrawFontUdata)));
    ud->font = font;
    ud->pixelSize = pixelSize;
    ud->alive = true;
    luaL_getmetatable(L, kDrawFontMeta);
    lua_setmetatable(L, -2);
    return 1;
}

void EnsureDrawFontMetatable(lua_State* L)
{
    luaL_getmetatable(L, kDrawFontMeta);
    if (!lua_isnil(L, -1))
    {
        lua_pop(L, 1);
        return;
    }
    lua_pop(L, 1);

    luaL_newmetatable(L, kDrawFontMeta);

    lua_pushcfunction(L, L_DF_Index, ("__index"));
    lua_setfield(L, -2, ("__index"));

    lua_pushcfunction(L, L_DF_Gc, ("__gc"));
    lua_setfield(L, -2, ("__gc"));

    lua_pushcfunction(L, L_DF_ToString, ("__tostring"));
    lua_setfield(L, -2, ("__tostring"));

    lua_pushstring(L, ("DrawFont"));
    lua_setfield(L, -2, ("__type"));

    lua_pushstring(L, ("The metatable is locked"));
    lua_setfield(L, -2, ("__metatable"));

    lua_pop(L, 1);
}
} // namespace

bool IsDrawFont(lua_State* L, int idx)
{
    if (!lua_isuserdata(L, idx))
        return false;
    if (!lua_getmetatable(L, idx))
        return false;
    luaL_getmetatable(L, kDrawFontMeta);
    const int equal = lua_rawequal(L, -1, -2);
    lua_pop(L, 2);
    return equal != 0;
}

DrawFontUdata* ToDrawFont(lua_State* L, int idx)
{
    if (!IsDrawFont(L, idx))
        return nullptr;
    return static_cast<DrawFontUdata*>(lua_touserdata(L, idx));
}

void PushDrawFont(lua_State* L, ImFont* font, float pixelSize)
{
    EnsureDrawFontMetatable(L);
    DrawFontUdata* ud = static_cast<DrawFontUdata*>(lua_newuserdata(L, sizeof(DrawFontUdata)));
    ud->font = font;
    ud->pixelSize = pixelSize;
    ud->alive = font != nullptr;
    luaL_getmetatable(L, kDrawFontMeta);
    lua_setmetatable(L, -2);
}

void RegisterDrawFontGlobal(lua_State* L)
{
    EnsureDrawFontMetatable(L);
    lua_newtable(L);
    lua_pushcfunction(L, L_DF_Register, ("Register"));
    lua_setfield(L, -2, ("Register"));
    lua_setglobal(L, ("DrawFont"));
}
ImFont* RegisterFontBytes(const char* data, size_t len, float pixelSize)
{
    return RegisterFontBytesImpl(data, len, pixelSize);
}

} // namespace Drawing
