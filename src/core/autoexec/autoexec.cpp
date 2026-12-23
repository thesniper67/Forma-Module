#include "core/autoexec/autoexec.hpp"

#include "core/diagnostics/log.hpp"
#include "core/features/feature_gates.hpp"
#include "core/globals.hpp"
#include "core/module_info.hpp"
#include "core/scheduler/scheduler.hpp"
#include "renderer/ui/ui.hpp"

#include <algorithm>
#include <cctype>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

namespace
{
bool IsScriptExtension(const std::string& extLower)
{
    return extLower == ".txt" || extLower == ".lua" || extLower == ".luau";
}

bool IsScriptFile(const std::filesystem::path& Path)
{
    std::string Extension = Path.extension().string();
    std::transform(Extension.begin(), Extension.end(), Extension.begin(),
                   [](unsigned char C) { return static_cast<char>(std::tolower(C)); });
    return IsScriptExtension(Extension);
}

bool IsDisabledScriptFile(const std::filesystem::path& Path)
{
    std::string Extension = Path.extension().string();
    std::transform(Extension.begin(), Extension.end(), Extension.begin(),
                   [](unsigned char C) { return static_cast<char>(std::tolower(C)); });
    if (Extension != ".disabled")
        return false;
    return IsScriptFile(Path.stem());
}

std::filesystem::path Utf8ToPath(const std::string& utf8)
{
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

void CollectScriptsInDir(const std::filesystem::path& dir, std::vector<std::filesystem::path>& out)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec) || ec)
        return;

    std::vector<std::filesystem::path> local;
    for (std::filesystem::directory_iterator It(dir, std::filesystem::directory_options::skip_permission_denied, ec),
         End;
         !ec && It != End; It.increment(ec))
    {
        std::error_code entryError;
        if (!It->is_regular_file(entryError) || entryError)
            continue;
        if (IsScriptFile(It->path()))
            local.push_back(It->path());
    }
    std::sort(local.begin(), local.end(), [](const std::filesystem::path& A, const std::filesystem::path& B)
              { return A.filename().native() < B.filename().native(); });
    out.insert(out.end(), local.begin(), local.end());
}

bool ReadScriptFile(const std::filesystem::path& Path, std::string& OutSource)
{
    std::ifstream File(Path, std::ios::binary);
    if (!File)
        return false;

    OutSource.assign(std::istreambuf_iterator<char>(File), std::istreambuf_iterator<char>());
    if (File.bad())
        return false;

    // Notepad and other Windows editors may save UTF-8 with a BOM; the Luau
    // lexer would treat it as part of the first token.
    if (OutSource.size() >= 3 && static_cast<unsigned char>(OutSource[0]) == 0xEF &&
        static_cast<unsigned char>(OutSource[1]) == 0xBB && static_cast<unsigned char>(OutSource[2]) == 0xBF)
        OutSource.erase(0, 3);

    return !OutSource.empty();
}

std::string PathToUtf8(const std::filesystem::path& Path)
{
    const std::u8string Utf8 = Path.u8string();
    return std::string(reinterpret_cast<const char*>(Utf8.data()), Utf8.size());
}

std::string FileNameForLog(const std::filesystem::path& Path)
{
    return PathToUtf8(Path.filename());
}
} // namespace

void AutoExec::Initialize()
{
    if (Shared::workspace_folder.empty())
        return;

    // The autoexec folder lives next to the workspace folder, e.g.
    // %APPDATA%\Forma\autoexec beside %APPDATA%\Forma\workspace.
    Shared::autoexecute_folder = Shared::workspace_folder.parent_path() / ModuleInfo::AutoExecSubdir;

    std::error_code Ec;
    std::filesystem::create_directories(Shared::autoexecute_folder, Ec);
    if (Ec)
    {
        LOG_ERROR("AutoExec", "Failed to create %s: %s", PathToUtf8(Shared::autoexecute_folder).c_str(),
                  Ec.message().c_str());
        return;
    }

    LOGF("AutoExec", "Watching %s for .txt/.lua/.luau scripts", PathToUtf8(Shared::autoexecute_folder).c_str());
}

std::size_t AutoExec::RunForCurrentGame(uint64_t placeId)
{
    if (Shared::autoexecute_folder.empty() || !FeatureGates::AutoExecEnabled())
        return 0;

    try
    {
        std::error_code Ec;
        if (!std::filesystem::is_directory(Shared::autoexecute_folder, Ec))
        {
            std::filesystem::create_directories(Shared::autoexecute_folder, Ec);
            return 0;
        }

        std::vector<std::filesystem::path> Scripts;
        CollectScriptsInDir(Shared::autoexecute_folder, Scripts);
        if (placeId != 0)
            CollectScriptsInDir(Shared::autoexecute_folder / std::to_string(placeId), Scripts);

        std::size_t Queued = 0;
        for (const std::filesystem::path& ScriptPath : Scripts)
        {
            std::string Source;
            if (!ReadScriptFile(ScriptPath, Source))
            {
                LOG_WARN("AutoExec", "Skipping unreadable or empty script: %s", FileNameForLog(ScriptPath).c_str());
                continue;
            }

            task_scheduler::RequestExecutionSync(std::move(Source));
            ++Queued;
            LOGF("AutoExec", "Queued %s", FileNameForLog(ScriptPath).c_str());
        }

        if (Queued > 0)
        {
            LOGF("AutoExec", "Queued %zu auto-exec script(s) for this game (placeId=%llu)", Queued,
                 static_cast<unsigned long long>(placeId));
            module::core::graphics::ui::c_ui::queue_toast(
                "AutoExec", std::to_string(Queued) + (Queued == 1 ? " script queued" : " scripts queued"));
        }

        return Queued;
    }
    catch (const std::exception& Exception)
    {
        LOG_ERROR("AutoExec", "Auto-exec failed: %s", Exception.what());
        return 0;
    }
}

std::vector<AutoExec::ScriptEntry> AutoExec::ListScripts(uint64_t currentPlaceId)
{
    std::vector<ScriptEntry> result;
    if (Shared::autoexecute_folder.empty())
        return result;

    auto scanDir = [&](const std::filesystem::path& dir, uint64_t pid)
    {
        std::error_code ec;
        if (!std::filesystem::is_directory(dir, ec) || ec)
            return;

        std::vector<ScriptEntry> local;
        for (std::filesystem::directory_iterator
                 It(dir, std::filesystem::directory_options::skip_permission_denied, ec),
             End;
             !ec && It != End; It.increment(ec))
        {
            std::error_code entryErr;
            if (!It->is_regular_file(entryErr) || entryErr)
                continue;
            const auto& p = It->path();
            if (IsScriptFile(p))
            {
                local.push_back({FileNameForLog(p), PathToUtf8(p), pid, true});
            }
            else if (IsDisabledScriptFile(p))
            {
                local.push_back({FileNameForLog(p.stem()), PathToUtf8(p), pid, false});
            }
        }
        std::sort(local.begin(), local.end(),
                  [](const ScriptEntry& a, const ScriptEntry& b) { return a.name < b.name; });
        result.insert(result.end(), local.begin(), local.end());
    };

    scanDir(Shared::autoexecute_folder, 0);
    if (currentPlaceId != 0)
        scanDir(Shared::autoexecute_folder / std::to_string(currentPlaceId), currentPlaceId);
    return result;
}

bool AutoExec::SetScriptEnabled(const std::string& fullPath, bool enabled)
{
    if (fullPath.empty())
        return false;
    std::filesystem::path src = Utf8ToPath(fullPath);
    std::error_code ec;
    if (!std::filesystem::exists(src, ec) || ec)
        return false;

    std::filesystem::path dst = src;
    if (enabled)
    {
        if (!IsDisabledScriptFile(src))
            return true;
        dst = src.parent_path() / src.stem();
    }
    else
    {
        if (IsDisabledScriptFile(src))
            return true;
        dst = src;
        dst += ".disabled";
    }

    std::filesystem::rename(src, dst, ec);
    return !ec;
}

bool AutoExec::SaveScript(const std::string& name, const std::string& content, uint64_t placeId)
{
    if (Shared::autoexecute_folder.empty() || name.empty())
        return false;

    std::string safeName;
    safeName.reserve(name.size());
    for (char c : name)
    {
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            safeName.push_back('_');
        else
            safeName.push_back(c);
    }
    if (safeName.empty())
        safeName = "script.lua";

    std::filesystem::path targetDir =
        (placeId != 0) ? (Shared::autoexecute_folder / std::to_string(placeId)) : Shared::autoexecute_folder;
    std::error_code ec;
    std::filesystem::create_directories(targetDir, ec);
    if (ec)
        return false;

    std::filesystem::path filePath = targetDir / Utf8ToPath(safeName);
    if (!IsScriptFile(filePath))
        filePath += ".lua";

    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    return out.good();
}

bool AutoExec::ReadScript(const std::string& fullPath, std::string& outSource)
{
    if (fullPath.empty())
        return false;
    return ReadScriptFile(Utf8ToPath(fullPath), outSource);
}
