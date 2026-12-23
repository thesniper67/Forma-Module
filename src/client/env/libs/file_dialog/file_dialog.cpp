#include "client/env/libs/file_dialog/file_dialog.hpp"

#include "client/env/env.hpp"
#include "client/env/yielding/yielding.hpp"
#include "core/globals.hpp"
#include "utils/utils.hpp"

#include <commdlg.h>
#include <objbase.h>
#include <shlobj.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace FileDialog
{

struct FileItemData
{
    std::string path;
};

static FileItemData* get_item(lua_State* L, int idx)
{
    void* ud = lua_touserdata(L, idx);
    if (!ud)
        return nullptr;
    if (!lua_getmetatable(L, idx))
        return nullptr;
    luaL_getmetatable(L, ("MadiumFileDialogItem"));
    const bool ok = lua_rawequal(L, -1, -2) != 0;
    lua_pop(L, 2);
    return ok ? static_cast<FileItemData*>(ud) : nullptr;
}

static int item_gc(lua_State* L)
{
    FileItemData* d = get_item(L, 1);
    if (d)
        d->~FileItemData();
    return 0;
}

static int item_read(lua_State* L)
{
    FileItemData* d = get_item(L, 1);
    if (!d)
        return 0;
    std::ifstream in(std::filesystem::path(d->path), std::ios::binary);
    if (!in)
        luaL_error(L, ("MadiumFileDialogItem.Read: cannot read file"));
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    lua_pushlstring(L, data.data(), data.size());
    return 1;
}

static int item_write(lua_State* L, bool append)
{
    FileItemData* d = get_item(L, 1);
    if (!d)
        return 0;
    size_t len = 0;
    const char* s = luaL_checklstring(L, 2, &len);
    std::ofstream out(std::filesystem::path(d->path), std::ios::binary | (append ? std::ios::app : std::ios::trunc));
    if (!out)
        luaL_error(L, ("MadiumFileDialogItem.Write: cannot open file"));
    out.write(s, (std::streamsize)len);
    if (!out)
        luaL_error(L, ("MadiumFileDialogItem.Write: write failed"));
    return 0;
}

static int item_write_entry(lua_State* L)
{
    return item_write(L, false);
}

static int item_append(lua_State* L)
{
    return item_write(L, true);
}

static int item_delete(lua_State* L)
{
    FileItemData* d = get_item(L, 1);
    if (!d)
        return 0;
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(d->path), ec);
    if (ec)
        luaL_error(L, ("MadiumFileDialogItem.Delete: delete failed"));
    return 0;
}

static int item_getname(lua_State* L)
{
    FileItemData* d = get_item(L, 1);
    if (!d)
        return 0;
    lua_pushstring(L, std::filesystem::path(d->path).filename().string().c_str());
    return 1;
}

static int item_isfile(lua_State* L)
{
    FileItemData* d = get_item(L, 1);
    std::error_code ec;
    lua_pushboolean(L, d && std::filesystem::is_regular_file(std::filesystem::path(d->path), ec));
    return 1;
}

static int item_isfolder(lua_State* L)
{
    FileItemData* d = get_item(L, 1);
    std::error_code ec;
    lua_pushboolean(L, d && std::filesystem::is_directory(std::filesystem::path(d->path), ec));
    return 1;
}

static int item_list(lua_State* L);

static int item_makefolder(lua_State* L);

static int item_index(lua_State* L)
{
    const char* key = luaL_checkstring(L, 2);
    if (strcmp(key, ("Read")) == 0)
        lua_pushcfunction(L, item_read, ("MadiumFileDialogItem.Read"));
    else if (strcmp(key, ("Write")) == 0)
        lua_pushcfunction(L, item_write_entry, ("MadiumFileDialogItem.Write"));
    else if (strcmp(key, ("Append")) == 0)
        lua_pushcfunction(L, item_append, ("MadiumFileDialogItem.Append"));
    else if (strcmp(key, ("Delete")) == 0)
        lua_pushcfunction(L, item_delete, ("MadiumFileDialogItem.Delete"));
    else if (strcmp(key, ("GetName")) == 0)
        lua_pushcfunction(L, item_getname, ("MadiumFileDialogItem.GetName"));
    else if (strcmp(key, ("IsFile")) == 0)
        lua_pushcfunction(L, item_isfile, ("MadiumFileDialogItem.IsFile"));
    else if (strcmp(key, ("IsFolder")) == 0)
        lua_pushcfunction(L, item_isfolder, ("MadiumFileDialogItem.IsFolder"));
    else if (strcmp(key, ("List")) == 0)
        lua_pushcfunction(L, item_list, ("MadiumFileDialogItem.List"));
    else if (strcmp(key, ("MakeFolder")) == 0)
        lua_pushcfunction(L, item_makefolder, ("MadiumFileDialogItem.MakeFolder"));
    else
        lua_pushnil(L);
    return 1;
}

static int item_tostring(lua_State* L)
{
    FileItemData* d = get_item(L, 1);
    if (!d)
        return 0;
    lua_pushstring(L, d->path.c_str());
    return 1;
}

static void ensure_item_meta(lua_State* L)
{
    luaL_getmetatable(L, ("MadiumFileDialogItem"));
    if (!lua_isnil(L, -1))
    {
        lua_pop(L, 1);
        return;
    }
    lua_pop(L, 1);
    luaL_newmetatable(L, ("MadiumFileDialogItem"));
    lua_pushcfunction(L, item_index, ("__index"));
    lua_setfield(L, -2, ("__index"));
    lua_pushcfunction(L, item_gc, ("__gc"));
    lua_setfield(L, -2, ("__gc"));
    lua_pushcfunction(L, item_tostring, ("__tostring"));
    lua_setfield(L, -2, ("__tostring"));
    lua_pushstring(L, ("MadiumFileDialogItem"));
    lua_setfield(L, -2, ("__type"));
    lua_pop(L, 1);
}

static void push_item(lua_State* L, const std::string& path)
{
    ensure_item_meta(L);
    FileItemData* d = new (lua_newuserdata(L, sizeof(FileItemData))) FileItemData{path};
    (void)d;
    luaL_getmetatable(L, ("MadiumFileDialogItem"));
    lua_setmetatable(L, -2);
}

static int item_list(lua_State* L)
{
    FileItemData* d = get_item(L, 1);
    if (!d)
        return 0;
    const bool recursive = lua_toboolean(L, 2) != 0;
    std::error_code ec;
    if (!std::filesystem::is_directory(std::filesystem::path(d->path), ec))
        luaL_error(L, ("MadiumFileDialogItem.List: item is not a folder"));
    std::vector<std::string> paths;
    if (recursive)
    {
        for (const auto& e : std::filesystem::recursive_directory_iterator(std::filesystem::path(d->path), ec))
        {
            paths.push_back(e.path().string());
            if (paths.size() > 100000)
                luaL_error(L, ("MadiumFileDialogItem.List: too many entries"));
        }
    }
    else
    {
        for (const auto& e : std::filesystem::directory_iterator(std::filesystem::path(d->path), ec))
        {
            paths.push_back(e.path().string());
            if (paths.size() > 100000)
                luaL_error(L, ("MadiumFileDialogItem.List: too many entries"));
        }
    }
    if (ec)
        luaL_error(L, ("MadiumFileDialogItem.List: cannot list folder"));
    std::sort(paths.begin(), paths.end());
    lua_newtable(L);
    int idx = 0;
    for (const auto& p : paths)
    {
        push_item(L, p);
        lua_rawseti(L, -2, ++idx);
    }
    return 1;
}

static int item_makefolder(lua_State* L)
{
    FileItemData* d = get_item(L, 1);
    if (!d)
        return 0;
    const char* name = luaL_checkstring(L, 2);
    std::filesystem::path target = std::filesystem::path(d->path) / name;
    std::error_code ec;
    std::filesystem::create_directories(target, ec);
    if (ec)
        luaL_error(L, ("MadiumFileDialogItem.MakeFolder: cannot create folder"));
    push_item(L, target.string());
    return 1;
}

struct DialogOptions
{
    bool madium = false;
    std::string title;
    std::string filter;
    std::string initialDir;
    std::string suggestedName;
    std::string defExt;
};

static std::string opt_string_field(lua_State* L, int idx, const char* field)
{
    lua_getfield(L, idx, field);
    if (lua_isnil(L, -1))
    {
        lua_pop(L, 1);
        return "";
    }
    if (lua_type(L, -1) != LUA_TSTRING)
    {
        lua_pop(L, 1);
        luaL_argerror(L, idx, field);
    }
    std::string v = lua_tostring(L, -1);
    lua_pop(L, 1);
    return v;
}

static void parse_file_dialog_options(lua_State* L, int idx, DialogOptions& opt)
{
    opt.madium = true;
    opt.title = opt_string_field(L, idx, ("title"));
    opt.initialDir = opt_string_field(L, idx, ("defaultPath"));
    opt.suggestedName = opt_string_field(L, idx, ("suggestedName"));
    opt.defExt = opt_string_field(L, idx, ("defaultExtension"));
    lua_getfield(L, idx, ("extensionFilter"));
    if (lua_isnil(L, -1))
    {
        lua_pop(L, 1);
        return;
    }
    if (!lua_istable(L, -1))
    {
        lua_pop(L, 1);
        luaL_argerror(L, idx, ("extensionFilter must be a table"));
    }
    std::string patterns;
    const int n = (int)lua_objlen(L, -1);
    for (int i = 1; i <= n; ++i)
    {
        lua_rawgeti(L, -1, i);
        if (lua_type(L, -1) != LUA_TSTRING)
        {
            lua_pop(L, 2);
            luaL_argerror(L, idx, ("extensionFilter entries must be strings"));
        }
        const char* e = lua_tostring(L, -1);
        if (!patterns.empty())
            patterns += ";";
        if (strchr(e, '*'))
            patterns += e;
        else
            patterns += "*." + std::string(e);
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    const char* label = patterns == "*.*" ? "All Files" : "Custom Files";
    opt.filter = label;
    opt.filter += '\0';
    opt.filter += patterns;
    opt.filter += '\0';
    opt.filter += "All Files";
    opt.filter += '\0';
    opt.filter += "*.*";
    opt.filter += '\0';
    opt.filter += '\0';
}

int openfiledialog(lua_State* L)
{
    DialogOptions opt;
    std::string filter = lua_isstring(L, 1) ? lua_tostring(L, 1) : std::string("All Files\0*.*\0", 17);
    std::string title = lua_isstring(L, 2) ? lua_tostring(L, 2) : "Open File";
    if (lua_istable(L, 1))
    {
        parse_file_dialog_options(L, 1, opt);
        if (!opt.title.empty())
            title = opt.title;
        if (!opt.filter.empty())
            filter = opt.filter;
    }

    auto work = [filter, title, opt]() -> std::function<int(lua_State*)>
    {
        char filename[MAX_PATH] = {};
        if (!opt.suggestedName.empty())
            strncpy_s(filename, opt.suggestedName.c_str(), MAX_PATH - 1);
        OPENFILENAMEA ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = NULL;
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = filename;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrTitle = title.c_str();
        ofn.lpstrInitialDir = opt.initialDir.empty() ? NULL : opt.initialDir.c_str();
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

        std::string result;
        bool ok = GetOpenFileNameA(&ofn) != FALSE;
        if (ok)
            result = filename;

        return [ok, result, madium = opt.madium](lua_State* L) -> int
        {
            if (!ok)
                lua_pushnil(L);
            else if (madium)
                push_item(L, result);
            else
                lua_pushstring(L, result.c_str());
            return 1;
        };
    };

    if (lua_isyieldable(L))
        return Yielding::YieldExecution(L, work);

    auto resume = work();
    return resume(L);
}

int openfilesdialog(lua_State* L)
{
    std::string filter = lua_isstring(L, 1) ? lua_tostring(L, 1) : std::string("All Files\0*.*\0", 17);
    std::string title = lua_isstring(L, 2) ? lua_tostring(L, 2) : "Open Files";
    DialogOptions opt;
    if (lua_istable(L, 1))
    {
        parse_file_dialog_options(L, 1, opt);
        if (!opt.title.empty())
            title = opt.title;
        if (!opt.filter.empty())
            filter = opt.filter;
    }

    auto work = [filter, title, opt]() -> std::function<int(lua_State*)>
    {
        std::vector<char> filenames(32768, 0);
        OPENFILENAMEA ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = NULL;
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = filenames.data();
        ofn.nMaxFile = (DWORD)filenames.size();
        ofn.lpstrTitle = title.c_str();
        ofn.lpstrInitialDir = opt.initialDir.empty() ? NULL : opt.initialDir.c_str();
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_ALLOWMULTISELECT | OFN_EXPLORER;

        std::vector<std::string> results;
        const bool picked = GetOpenFileNameA(&ofn) != FALSE;
        if (picked)
        {
            char* dir = filenames.data();
            char* file = filenames.data() + strlen(filenames.data()) + 1;
            if (*file == '\0')
            {
                results.push_back(dir);
            }
            else
            {
                while (*file)
                {
                    char fullpath[MAX_PATH];
                    snprintf(fullpath, MAX_PATH, "%s\\%s", dir, file);
                    results.push_back(fullpath);
                    file += strlen(file) + 1;
                }
            }
        }

        return [results, picked, madium = opt.madium](lua_State* L) -> int
        {
            if (madium && !picked)
            {
                lua_pushnil(L);
                return 1;
            }
            lua_newtable(L);
            int idx = 1;
            for (auto& s : results)
            {
                if (madium)
                    push_item(L, s);
                else
                    lua_pushstring(L, s.c_str());
                lua_rawseti(L, -2, idx++);
            }
            return 1;
        };
    };

    if (lua_isyieldable(L))
        return Yielding::YieldExecution(L, work);

    auto resume = work();
    return resume(L);
}

int openfolderdialog(lua_State* L)
{
    std::string title = lua_isstring(L, 1) ? lua_tostring(L, 1) : "Select Folder";
    DialogOptions opt;
    if (lua_istable(L, 1))
    {
        parse_file_dialog_options(L, 1, opt);
        if (!opt.title.empty())
            title = opt.title;
    }

    auto work = [title, madium = opt.madium]() -> std::function<int(lua_State*)>
    {
        char path[MAX_PATH] = {};
        BROWSEINFOA bi = {};
        bi.lpszTitle = title.c_str();
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;

        LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
        std::string result;
        bool ok = false;
        if (pidl)
        {
            if (SHGetPathFromIDListA(pidl, path))
            {
                result = path;
                ok = true;
            }
            CoTaskMemFree(pidl);
        }
        return [ok, result, madium](lua_State* L) -> int
        {
            if (!ok)
                lua_pushnil(L);
            else if (madium)
                push_item(L, result);
            else
                lua_pushstring(L, result.c_str());
            return 1;
        };
    };

    if (lua_isyieldable(L))
        return Yielding::YieldExecution(L, work);

    auto resume = work();
    return resume(L);
}

int savefiledialog(lua_State* L)
{
    DialogOptions opt;
    std::string filter = lua_isstring(L, 1) ? lua_tostring(L, 1) : std::string("All Files\0*.*\0", 17);
    std::string title = lua_isstring(L, 2) ? lua_tostring(L, 2) : "Save File";
    std::string content;
    bool hasContent = false;
    if (lua_istable(L, 2))
    {
        parse_file_dialog_options(L, 2, opt);
        if (lua_isstring(L, 1))
        {
            size_t len = 0;
            const char* s = lua_tolstring(L, 1, &len);
            content.assign(s, len);
            hasContent = true;
        }
        if (!opt.title.empty())
            title = opt.title;
        if (!opt.filter.empty())
            filter = opt.filter;
    }
    else if (lua_istable(L, 1))
    {
        parse_file_dialog_options(L, 1, opt);
        if (!opt.title.empty())
            title = opt.title;
        if (!opt.filter.empty())
            filter = opt.filter;
    }

    auto work = [filter, title, opt, content, hasContent]() -> std::function<int(lua_State*)>
    {
        char filename[MAX_PATH] = {};
        if (!opt.suggestedName.empty())
            strncpy_s(filename, opt.suggestedName.c_str(), MAX_PATH - 1);
        OPENFILENAMEA ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = NULL;
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = filename;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrTitle = title.c_str();
        ofn.lpstrInitialDir = opt.initialDir.empty() ? NULL : opt.initialDir.c_str();
        ofn.lpstrDefExt = opt.defExt.empty() ? NULL : opt.defExt.c_str();
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;

        std::string result;
        bool ok = GetSaveFileNameA(&ofn) != FALSE;
        if (ok)
            result = filename;

        return [ok, result, madium = opt.madium, content, hasContent](lua_State* L) -> int
        {
            if (!ok)
            {
                lua_pushnil(L);
                return 1;
            }
            if (madium)
            {
                if (hasContent)
                {
                    std::ofstream out(std::filesystem::path(result), std::ios::binary | std::ios::trunc);
                    if (!out)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    out.write(content.data(), (std::streamsize)content.size());
                    if (!out)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }
                push_item(L, result);
            }
            else
                lua_pushstring(L, result.c_str());
            return 1;
        };
    };

    if (lua_isyieldable(L))
        return Yielding::YieldExecution(L, work);

    auto resume = work();
    return resume(L);
}

void register_lib(lua_State* L)
{
    ensure_item_meta(L);
    Environment->make_global(L, ("openfiledialog"), openfiledialog, FileDialog::funcnameinc++);
    Environment->make_global(L, ("openfilesdialog"), openfilesdialog, FileDialog::funcnameinc++);
    Environment->make_global(L, ("openfolderdialog"), openfolderdialog, FileDialog::funcnameinc++);
    Environment->make_global(L, ("savefiledialog"), savefiledialog, FileDialog::funcnameinc++);
}
} // namespace FileDialog
