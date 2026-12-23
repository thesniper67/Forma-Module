#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace AutoExec
{
struct ScriptEntry
{
    std::string name;
    std::string fullPath;
    uint64_t placeId = 0; // 0 = global autoexec
    bool enabled = true;
};

// Points Shared::autoexecute_folder at the folder beside the workspace folder
// and creates it on disk if needed. Safe to call more than once.
void Initialize();

// Queues every .txt/.lua/.luau file in the global autoexec folder (and, when
// placeId != 0, autoexec/<placeId>/) for execution, in filename order.
std::size_t RunForCurrentGame(uint64_t placeId = 0);

// Lists global and (if currentPlaceId != 0) per-game autoexec scripts,
// including disabled (*.disabled) entries for the in-UI AutoExec manager.
std::vector<ScriptEntry> ListScripts(uint64_t currentPlaceId = 0);

// Toggles a script by adding/removing the ".disabled" suffix.
bool SetScriptEnabled(const std::string& fullPath, bool enabled);

// Saves a script into global autoexec (placeId == 0) or autoexec/<placeId>/.
bool SaveScript(const std::string& name, const std::string& content, uint64_t placeId = 0);

// Reads a script file's UTF-8 contents (stripping BOM if present).
bool ReadScript(const std::string& fullPath, std::string& outSource);
} // namespace AutoExec
