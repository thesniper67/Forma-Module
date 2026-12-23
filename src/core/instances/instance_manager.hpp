#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Cross-process instance registry and centralized execution dispatcher.
//
// Every injected module instance registers a loopback control listener under
// %LOCALAPPDATA%\Forma\instances. The registry is only a discovery table:
// execution still goes through the existing task_scheduler/Execution engine
// on the target instance. No shared Lua state or global active-instance
// variable is involved.
namespace Instances
{
struct InstanceInfo
{
    std::string id;
    uint32_t pid = 0;
    uint16_t port = 0;
    std::string token;
    uint64_t createdMs = 0;
    uint64_t processStart = 0;
    int ordinal = 0; // 1-based display index, stable ordering by createdMs/id
    bool isSelf = false;
    std::string username;
    uint64_t placeId = 0;
    std::string jobId;
};

enum class DispatchMode
{
    Current,  // this instance only
    Selected, // user-selected instance ids
    All       // every connected/eligible instance, including this one
};

enum class RunStatus
{
    Pending,
    Sending,
    Running,
    Success,
    Failed,
    Queued
};

struct RunLogEntry
{
    std::string timestamp;
    std::string message;
    bool error = false;
};

struct InstanceRunState
{
    std::string instanceId;
    int ordinal = 0;
    uint32_t pid = 0;
    bool isSelf = false;
    std::string username;
    RunStatus status = RunStatus::Pending;
    std::string message;
    std::vector<RunLogEntry> logs;
    uint64_t startedMs = 0;
    uint64_t finishedMs = 0;
};

struct DispatchBatch
{
    uint64_t batchId = 0;
    DispatchMode mode = DispatchMode::Current;
    uint32_t targetCount = 0;
    size_t payloadBytes = 0;
    uint64_t startedMs = 0;
    uint64_t finishedMs = 0;
    std::vector<InstanceRunState> instances;

    bool finished() const
    {
        return finishedMs != 0;
    }
};

const char* RunStatusLabel(RunStatus status);

// Idempotent startup: registers this process, starts the loopback control
// server and the registry watcher.
void Initialize();
bool IsInitialized();

InstanceInfo GetSelf();
std::vector<InstanceInfo> GetInstances();
size_t ConnectedCount();

// Publishes this instance's current Roblox username, PlaceId, and JobId into
// the shared registry so other instances' UIs can display and target it.
void UpdateSelfSession(const std::string& username, uint64_t placeId, const std::string& jobId);

// Captures `script` once and dispatches it according to `mode`. Returns the
// batch id, or 0 when the script is empty.
uint64_t DispatchScript(const std::string& script, DispatchMode mode);
uint64_t DispatchScriptToTargets(const std::string& script, const std::vector<std::string>& targetIds);

// Thread-safe snapshots for the renderer. Batches are returned oldest first.
std::vector<DispatchBatch> GetBatches();
bool GetLatestBatch(DispatchBatch& Out);
size_t BatchCount();
// Copies one batch by distance from the newest batch (0 = latest).
bool GetBatchFromLatest(size_t OffsetFromLatest, DispatchBatch& Out);
} // namespace Instances
