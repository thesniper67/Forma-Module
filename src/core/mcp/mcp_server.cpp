#include "core/mcp/mcp_server.hpp"

#include "core/emulator/emu_threads.hpp"

#include <Windows.h>

#include <bcrypt.h>
#include <lstate.h>
#include <lualib.h>

#define CPPHTTPLIB_MBEDTLS_SUPPORT
#define CPPHTTPLIB_USE_NON_BLOCKING_GETADDRINFO
#include "core/diagnostics/health.hpp"
#include "core/diagnostics/log.hpp"
#include "core/diagnostics/secure_file.hpp"
#include "core/embed/embedded_scripts.hpp"
#include "core/features/feature_gates.hpp"
#include "core/instances/instance_manager.hpp"
#include "core/module_info.hpp"
#include "core/trust/build_identity.hpp"
#include "renderer/ui/ui.hpp"

#include <cpp-httplib/httplib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "bcrypt.lib")

namespace Mcp
{
namespace
{
using json = nlohmann::json;

constexpr uint16_t kFirstPort = 38210;
constexpr uint16_t kLastPort = 38229;
constexpr size_t kMaxResultChars = 200000;
constexpr size_t kMaxRequestsPerSecond = 120;
constexpr size_t kAuditCapacity = 256;

struct AuditEntry
{
    uint64_t timestampMs = 0;
    std::string method;
    std::string tool;
    std::string outcome;
    int httpStatus = 200;
    long long durationMs = 0;
};

std::atomic<bool> g_running{false};
std::atomic<bool> g_listenAlive{false};
std::atomic<uint16_t> g_port{0};
std::mutex g_stateMutex;
std::string g_token;
std::unique_ptr<httplib::Server> g_server;
std::thread g_listenThread;
std::atomic<long long> g_jobCounter{0};
std::mutex g_auditMutex;
std::deque<AuditEntry> g_audit;
std::mutex g_rateMutex;
std::deque<uint64_t> g_requestTimes;

// ---------------------------------------------------------------------------
// Token and info file. A fresh token is written to
// %LOCALAPPDATA%\Forma\mcp.token once per module process, with a DACL that
// only grants the current Windows user access. The token stays stable while
// this process runs so toggling the server off/on does not invalidate config.
// ---------------------------------------------------------------------------
std::filesystem::path DataFolder()
{
    wchar_t buffer[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
    if (len == 0 || len >= MAX_PATH)
        return {};
    return std::filesystem::path(std::wstring(buffer, len)) / L"Forma";
}

std::string RandomHex(size_t bytes)
{
    std::vector<unsigned char> raw(bytes);
    if (BCryptGenRandom(nullptr, raw.data(), static_cast<ULONG>(raw.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        return {};
    static const char* const hex = "0123456789abcdef";
    std::string out;
    out.reserve(bytes * 2);
    for (const unsigned char b : raw)
    {
        out += hex[b >> 4];
        out += hex[b & 0xF];
    }
    return out;
}

std::string CreateProcessToken()
{
    const std::string fresh = RandomHex(32);
    if (fresh.empty())
        return {};
    const auto folder = DataFolder();
    if (!folder.empty() && !SecureFile::WritePrivateFile(folder / L"mcp.token", fresh))
        LOG_WARN("Mcp", "Could not write mcp.token with current-user ACL");
    return fresh;
}

std::string ProcessToken()
{
    static std::once_flag once;
    static std::string token;
    std::call_once(once, [] { token = CreateProcessToken(); });
    return token;
}

bool ConstantTimeEquals(const std::string& a, const std::string& b)
{
    if (a.size() != b.size() || a.empty())
        return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]);
    return diff == 0;
}

uint64_t CurrentUnixMs()
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
            .count());
}

bool AllowRequest()
{
    const uint64_t now = GetTickCount64();
    std::lock_guard<std::mutex> lock(g_rateMutex);
    while (!g_requestTimes.empty() && now >= g_requestTimes.front() && now - g_requestTimes.front() >= 1000)
        g_requestTimes.pop_front();
    if (g_requestTimes.size() >= kMaxRequestsPerSecond)
        return false;
    g_requestTimes.push_back(now);
    return true;
}

void RecordAudit(const std::string& method, const std::string& tool, const std::string& outcome, int httpStatus,
                 long long durationMs)
{
    AuditEntry entry;
    entry.timestampMs = CurrentUnixMs();
    entry.method = method;
    entry.tool = tool;
    entry.outcome = outcome;
    entry.httpStatus = httpStatus;
    entry.durationMs = durationMs;
    {
        std::lock_guard<std::mutex> lock(g_auditMutex);
        g_audit.push_back(entry);
        while (g_audit.size() > kAuditCapacity)
            g_audit.pop_front();
    }

    char line[512]{};
    snprintf(line, sizeof(line), "%s tool=%s outcome=%s status=%d duration=%lldms", method.c_str(), tool.c_str(),
             outcome.c_str(), httpStatus, durationMs);
    if (outcome == "ok" || outcome == "notification")
        LOG_INFO("Mcp", "%s", line);
    else
        LOG_WARN("Mcp", "%s", line);
}

long long ElapsedMs(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
}

// ---------------------------------------------------------------------------
// Running Luau on the game thread. Every tool is a Luau function body that
// runs inside task.spawn (so it may yield, e.g. decompile) as a "job"; the
// HTTP worker thread starts the job and then polls it.
// ---------------------------------------------------------------------------
struct LuaCall
{
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    bool ok = false;
    std::string out;
};

// Runs `driver` (a chunk taking `args...`) on the game thread. Strings and
// integers are the only argument types needed.
struct LuaArg
{
    bool isInteger = false;
    long long integer = 0;
    std::string text;
    static LuaArg Int(long long v)
    {
        LuaArg a;
        a.isInteger = true;
        a.integer = v;
        return a;
    }
    static LuaArg Str(std::string v)
    {
        LuaArg a;
        a.text = std::move(v);
        return a;
    }
};

bool CallLua(const std::string& driver, const std::vector<LuaArg>& args, std::string& out, int timeoutMs)
{
    auto call = std::make_shared<LuaCall>();
    module::core::graphics::ui::c_ui::queue_callback(
        [call, driver, args](lua_State* L)
        {
            std::string result;
            bool ok = false;
            const int top = lua_gettop(L);
            lua_getglobal(L, "loadstring");
            if (!lua_isfunction(L, -1))
            {
                result = "loadstring is unavailable on this Lua state";
            }
            else
            {
                lua_pushlstring(L, driver.data(), driver.size());
                lua_pushstring(L, "=mcp");
                if (lua_pcall(L, 2, 2, 0) != LUA_OK)
                {
                    const char* e = lua_tostring(L, -1);
                    result = e ? e : "loadstring failed";
                }
                else if (!lua_isfunction(L, -2))
                {
                    const char* e = lua_tostring(L, -1);
                    result = std::string("driver compile error: ") + (e ? e : "unknown");
                }
                else
                {
                    lua_pop(L, 1); // error slot; the function is now on top
                    for (const auto& a : args)
                    {
                        if (a.isInteger)
                            lua_pushinteger(L, static_cast<int>(a.integer));
                        else
                            lua_pushlstring(L, a.text.data(), a.text.size());
                    }
                    if (lua_pcall(L, static_cast<int>(args.size()), 1, 0) != LUA_OK)
                    {
                        const char* e = lua_tostring(L, -1);
                        result = e ? e : "driver error";
                    }
                    else
                    {
                        size_t len = 0;
                        const char* s = lua_tolstring(L, -1, &len);
                        if (s)
                            result.assign(s, len);
                        ok = true;
                    }
                }
            }
            lua_settop(L, top);
            {
                std::lock_guard<std::mutex> lock(call->mutex);
                call->ok = ok;
                call->out = std::move(result);
                call->done = true;
            }
            call->cv.notify_all();
        });

    std::unique_lock<std::mutex> lock(call->mutex);
    if (!call->cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] { return call->done; }))
    {
        out = "The game thread did not respond (is a game loaded and the module injected?)";
        return false;
    }
    out = call->out;
    return call->ok;
}

// Embedded Lua drivers live in src/core/embed/scripts and are decrypted at
// runtime from the per-build watermark-keyed blob table.

using NativeFn = bool (*)(const json&, std::string&);

std::string ModeToString(Instances::DispatchMode mode)
{
    switch (mode)
    {
    case Instances::DispatchMode::Current:
        return "current";
    case Instances::DispatchMode::Selected:
        return "selected";
    case Instances::DispatchMode::All:
        return "all";
    }
    return "unknown";
}

json HealthSnapshotJson()
{
    const Health::Snapshot snapshot = Health::Get();
    const uint64_t now = GetTickCount64();
    json components = json::array();
    for (const auto& component : snapshot.components)
    {
        const uint64_t age =
            (component.lastBeatMs != 0 && now >= component.lastBeatMs) ? now - component.lastBeatMs : 0;
        components.push_back({{"name", component.name},
                              {"ok", component.ok},
                              {"heartbeat", component.heartbeat},
                              {"stale_after_ms", component.staleAfterMs},
                              {"last_beat_age_ms", age},
                              {"detail", component.detail}});
    }
    return {{"state", Health::StateToString(snapshot.state)},
            {"phase", snapshot.phase},
            {"detail", snapshot.detail},
            {"last_reset_reason", snapshot.lastResetReason},
            {"client_version", snapshot.clientVersion},
            {"generation", snapshot.generation},
            {"ready_at_ms", snapshot.readyAtMs},
            {"last_reset_at_ms", snapshot.lastResetAtMs},
            {"components", components},
            {"module",
             {{"name", ModuleInfo::ExecutorName},
              {"version", ModuleInfo::Version},
              {"version_full", BuildIdentity::VersionWithBuild()},
              {"build", BuildIdentity::BuildId()},
              {"commit", BuildIdentity::Commit()},
              {"brand", BuildIdentity::BrandId()},
              {"trust", BuildIdentity::StatusName(BuildIdentity::Status())},
              {"intact", BuildIdentity::IsIntact()},
              {"trusted", BuildIdentity::IsTrusted()},
              {"protocol_salt", BuildIdentity::ProtocolSalt()}}},
            {"pid", GetCurrentProcessId()}};
}

bool NativeGetHealth(const json&, std::string& text)
{
    text = HealthSnapshotJson().dump(2);
    return true;
}

bool NativeGetMcpAudit(const json& args, std::string& text)
{
    int limit = 50;
    if (args.contains("limit") && args["limit"].is_number_integer())
        limit = (std::max)(1, (std::min)(args["limit"].get<int>(), 256));

    std::deque<AuditEntry> copy;
    {
        std::lock_guard<std::mutex> lock(g_auditMutex);
        const size_t start = g_audit.size() > static_cast<size_t>(limit) ? g_audit.size() - limit : 0;
        for (size_t i = start; i < g_audit.size(); ++i)
            copy.push_back(g_audit[i]);
    }

    json entries = json::array();
    for (const auto& entry : copy)
    {
        entries.push_back({{"time_ms", entry.timestampMs},
                           {"method", entry.method},
                           {"tool", entry.tool},
                           {"outcome", entry.outcome},
                           {"status", entry.httpStatus},
                           {"duration_ms", entry.durationMs}});
    }
    text = json({{"count", copy.size()}, {"capacity", kAuditCapacity}, {"entries", entries}}).dump(2);
    return true;
}

json InstanceInfoJson(const Instances::InstanceInfo& info)
{
    return {{"id", info.id},
            {"pid", info.pid},
            {"port", info.port},
            {"ordinal", info.ordinal},
            {"is_self", info.isSelf},
            {"username", info.username},
            {"place_id", info.placeId},
            {"job_id", info.jobId},
            {"created_ms", info.createdMs}};
}

bool NativeListInstances(const json&, std::string& text)
{
    const Instances::InstanceInfo self = Instances::GetSelf();
    const auto instances = Instances::GetInstances();
    json list = json::array();
    for (const auto& info : instances)
        list.push_back(InstanceInfoJson(info));
    text = json({{"self", InstanceInfoJson(self)}, {"connected", instances.size()}, {"instances", list}}).dump(2);
    return true;
}

json BatchJson(const Instances::DispatchBatch& batch)
{
    json runs = json::array();
    for (const auto& run : batch.instances)
    {
        json logs = json::array();
        const size_t start = run.logs.size() > 50 ? run.logs.size() - 50 : 0;
        for (size_t i = start; i < run.logs.size(); ++i)
        {
            const auto& entry = run.logs[i];
            logs.push_back({{"timestamp", entry.timestamp}, {"message", entry.message}, {"error", entry.error}});
        }
        runs.push_back({{"instance_id", run.instanceId},
                        {"ordinal", run.ordinal},
                        {"pid", run.pid},
                        {"is_self", run.isSelf},
                        {"username", run.username},
                        {"status", Instances::RunStatusLabel(run.status)},
                        {"message", run.message},
                        {"logs", logs},
                        {"logs_truncated", start > 0},
                        {"started_ms", run.startedMs},
                        {"finished_ms", run.finishedMs}});
    }
    return {{"batch_id", batch.batchId},         {"mode", ModeToString(batch.mode)},
            {"target_count", batch.targetCount}, {"payload_bytes", batch.payloadBytes},
            {"started_ms", batch.startedMs},     {"finished_ms", batch.finishedMs},
            {"finished", batch.finished()},      {"instances", runs}};
}

bool FindBatch(uint64_t batchId, Instances::DispatchBatch& out)
{
    const auto batches = Instances::GetBatches();
    for (auto it = batches.rbegin(); it != batches.rend(); ++it)
    {
        if (it->batchId == batchId)
        {
            out = *it;
            return true;
        }
    }
    return false;
}

bool NativeExecuteOnInstances(const json& args, std::string& text)
{
    if (!args.contains("code") || !args["code"].is_string() || args["code"].get<std::string>().empty())
    {
        text = "code is required";
        return false;
    }
    const std::string code = args["code"].get<std::string>();
    std::string mode = args.value("mode", std::string("current"));
    std::transform(mode.begin(), mode.end(), mode.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    uint64_t batchId = 0;
    if (mode == "selected")
    {
        std::vector<std::string> ids;
        if (args.contains("instance_ids") && args["instance_ids"].is_array())
        {
            for (const auto& entry : args["instance_ids"])
                if (entry.is_string())
                    ids.push_back(entry.get<std::string>());
        }
        if (ids.empty())
        {
            text = "instance_ids is required when mode is 'selected'";
            return false;
        }
        batchId = Instances::DispatchScriptToTargets(code, ids);
    }
    else if (mode == "all")
    {
        batchId = Instances::DispatchScript(code, Instances::DispatchMode::All);
    }
    else if (mode == "current")
    {
        batchId = Instances::DispatchScript(code, Instances::DispatchMode::Current);
    }
    else
    {
        text = "mode must be current, all or selected";
        return false;
    }

    if (batchId == 0)
    {
        text = "dispatch failed: no target instances";
        return false;
    }

    int waitMs = 2000;
    if (args.contains("wait_ms") && args["wait_ms"].is_number_integer())
        waitMs = std::clamp(args["wait_ms"].get<int>(), 100, 60000);

    Instances::DispatchBatch batch;
    bool found = false;
    bool timedOut = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(waitMs);
    for (;;)
    {
        if (FindBatch(batchId, batch))
        {
            found = true;
            if (batch.finished())
                break;
        }
        if (std::chrono::steady_clock::now() >= deadline)
        {
            timedOut = !batch.finished();
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (!found)
    {
        text = "dispatch batch " + std::to_string(batchId) + " was not found";
        return false;
    }

    json out = BatchJson(batch);
    out["timed_out"] = timedOut;
    text = out.dump(2);
    return true;
}

bool NativeGetDispatchStatus(const json& args, std::string& text)
{
    if (args.contains("batch_id") && (args["batch_id"].is_number_integer() || args["batch_id"].is_number_unsigned()))
    {
        Instances::DispatchBatch batch;
        if (!FindBatch(args["batch_id"].get<uint64_t>(), batch))
        {
            text = "batch not found";
            return false;
        }
        text = BatchJson(batch).dump(2);
        return true;
    }

    int limit = 5;
    if (args.contains("limit") && args["limit"].is_number_integer())
        limit = std::clamp(args["limit"].get<int>(), 1, 50);
    const auto batches = Instances::GetBatches();
    json list = json::array();
    const int total = static_cast<int>(batches.size());
    const int start = total > limit ? total - limit : 0;
    for (int i = start; i < total; ++i)
        list.push_back(BatchJson(batches[static_cast<size_t>(i)]));
    text = json({{"count", list.size()}, {"batches", list}}).dump(2);
    return true;
}

struct ToolDef
{
    const char* name;
    const char* description;
    const char* schema; // JSON schema text
    EmbeddedScripts::Id body;
    bool readOnly;
    int defaultWaitMs;
    NativeFn native = nullptr;
};

const ToolDef kTools[] =
    {
        {"execute_luau",
         "Run Luau code in the current Roblox game with the executor environment. print/warn output of this code is "
         "captured and returned together with the returned values. The call returns when the code finishes or "
         "wait_ms elapses; code still running after that continues in the game but its later output is not captured "
         "(use get_console for global output).",
         R"J({"type":"object","properties":{"code":{"type":"string","description":"Luau source to run"},"wait_ms":{"type":"integer","description":"Max time to wait for completion, 100-60000, default 5000"}},"required":["code"]})J",
         EmbeddedScripts::Id::BodyExecute, false, 5000},
        {"get_console",
         "Read the game's console output (LogService: print, warn, error from all scripts). Capture starts at the "
         "first "
         "MCP call after joining a game and is backfilled from the log history. Use since=latest_seq from a previous "
         "call to read only new lines.",
         R"J({"type":"object","properties":{"since":{"type":"integer","description":"Only entries with seq greater than this"},"limit":{"type":"integer","description":"Max entries, 1-500, default 100 (newest kept)"},"contains":{"type":"string","description":"Case-insensitive substring filter"}}})J",
         EmbeddedScripts::Id::BodyConsole, true, 15000},
        {"explorer_get_children",
         "List the DataModel tree under an instance. path is a dotted string like \"Workspace.Map\" or an array of "
         "names (use the array when a name contains a dot). Omit path for the DataModel root.",
         R"J({"type":"object","properties":{"path":{"description":"Dotted string or array of names","anyOf":[{"type":"string"},{"type":"array","items":{"type":"string"}}]},"depth":{"type":"integer","description":"1-6, default 1"},"max_children":{"type":"integer","description":"Per node, 1-500, default 100"}}})J",
         EmbeddedScripts::Id::BodyChildren, true, 15000},
        {"explorer_find",
         "Search descendants by name substring and/or class (IsA). Returns full names and path arrays usable as path "
         "in the other explorer tools.",
         R"J({"type":"object","properties":{"query":{"type":"string","description":"Case-insensitive name substring"},"class_name":{"type":"string","description":"Class or base class, e.g. RemoteEvent, BasePart"},"root":{"description":"Search root, same format as path","anyOf":[{"type":"string"},{"type":"array","items":{"type":"string"}}]},"limit":{"type":"integer","description":"1-200, default 50"}}})J",
         EmbeddedScripts::Id::BodyFind, true, 30000},
        {"explorer_get_properties",
         "Read named properties of one instance (plus its attributes and tags). Pass the property names you want; "
         "default is Name, ClassName, Parent.",
         R"J({"type":"object","properties":{"path":{"description":"Dotted string or array of names","anyOf":[{"type":"string"},{"type":"array","items":{"type":"string"}}]},"properties":{"type":"array","items":{"type":"string"}}},"required":["path"]})J",
         EmbeddedScripts::Id::BodyProps, true, 15000},
        {"decompile_script", "Decompile a LocalScript, ModuleScript or Script by path using the module's decompiler.",
         R"J({"type":"object","properties":{"path":{"description":"Dotted string or array of names","anyOf":[{"type":"string"},{"type":"array","items":{"type":"string"}}]},"max_chars":{"type":"integer","description":"Truncate source, default 200000"}},"required":["path"]})J",
         EmbeddedScripts::Id::BodyDecompile, true, 60000},
        {"get_game_info", "PlaceId, GameId, JobId and the local player of the current game.",
         R"J({"type":"object","properties":{}})J", EmbeddedScripts::Id::BodyGameInfo, true, 15000},
        {"get_players",
         "List every player in the current game with display name, UserId, team, health and world position as seen "
         "by the local client.",
         R"J({"type":"object","properties":{}})J", EmbeddedScripts::Id::BodyPlayers, true, 15000},
        {"get_camera",
         "Read the current camera: world position, look vector, field of view, viewport size, camera type and subject.",
         R"J({"type":"object","properties":{}})J", EmbeddedScripts::Id::BodyCamera, true, 15000},
        {"get_api_manifest",
         "List the executor Lua API available to scripts in this process: global functions and library tables with "
         "their "
         "function members. Use filter to search by substring. Does not require a loaded game beyond module init.",
         R"J({"type":"object","properties":{"filter":{"type":"string","description":"Case-insensitive substring filter on API or table name"},"include_tables":{"type":"boolean","description":"Include library tables and their members, default true"},"include_members":{"type":"boolean","description":"Include table function member names, default true"}}})J",
         EmbeddedScripts::Id::BodyApiManifest, true, 15000},
        {"set_property",
         "Set one whitelisted writable property on an instance. Sensitive properties (Parent, Archivable, Disabled, "
         "RunContext, Source, HttpEnabled, Team, etc.) require confirm=true. Roblox value types can be passed as "
         "{__type='Vector3', x=..,y=..,z=..}, {__type='CFrame', position={x,y,z}, orientation={x,y,z}} (degrees), "
         "{__type='Color3', rgb={r,g,b}} or {__type='Enum', enum='EasingStyle', item='Quad'}.",
         R"J({"type":"object","properties":{"path":{"description":"Dotted string or array of names","anyOf":[{"type":"string"},{"type":"array","items":{"type":"string"}}]},"name":{"type":"string","description":"Property name to write"},"value":{"description":"New value (primitive or typed descriptor table)"},"confirm":{"type":"boolean","description":"Required for sensitive properties"}},"required":["path","name","value"]})J",
         EmbeddedScripts::Id::BodySetProperty, false, 15000},
        {"set_attributes",
         "Set one or more attributes on an instance. Up to 32 attributes per call. Replacing an existing attribute or "
         "using risky names (admin, owner, permission, role, script, internal) requires confirm=true.",
         R"J({"type":"object","properties":{"path":{"description":"Dotted string or array of names","anyOf":[{"type":"string"},{"type":"array","items":{"type":"string"}}]},"attributes":{"type":"object","description":"Map of attribute name to value"},"confirm":{"type":"boolean","description":"Required when replacing existing attributes or using risky names"}},"required":["path","attributes"]})J",
         EmbeddedScripts::Id::BodySetAttributes, false, 15000},
        {"get_health",
         "Read the module health state machine: lifecycle state (Starting/Initializing/Ready/Resetting/Degraded/Failed/"
         "Unsupported), current phase, client version, reset generation/reason and per-component heartbeat status. "
         "Works "
         "even before a game is loaded.",
         R"J({"type":"object","properties":{}})J", EmbeddedScripts::Id::None, true, 0, &NativeGetHealth},
        {"list_instances",
         "List Forma-injected Roblox instances known from the shared instance registry, including this instance "
         "(is_self), "
         "pids, loopback control ports, usernames and place/job ids.",
         R"J({"type":"object","properties":{}})J", EmbeddedScripts::Id::None, true, 0, &NativeListInstances},
        {"get_dispatch_status",
         "Read recent cross-instance script dispatch batches (or one batch by batch_id) with per-instance status, "
         "messages and run logs.",
         R"J({"type":"object","properties":{"batch_id":{"type":"integer","description":"Specific batch to read"},"limit":{"type":"integer","description":"Number of newest batches, 1-50, default 5"}}})J",
         EmbeddedScripts::Id::None, true, 0, &NativeGetDispatchStatus},
        {"get_mcp_audit",
         "Read the in-memory MCP audit ring buffer: recent HTTP/RPC requests with method, tool name, outcome, HTTP "
         "status and duration. Does not expose tokens or arguments.",
         R"J({"type":"object","properties":{"limit":{"type":"integer","description":"Number of newest entries, 1-256, default 50"}}})J",
         EmbeddedScripts::Id::None, true, 0, &NativeGetMcpAudit},
        {"execute_on_instances",
         "Dispatch a Luau script through the instance manager to the current instance, all connected instances, or "
         "selected instance ids. Returns the dispatch batch with per-instance status after waiting up to wait_ms.",
         R"J({"type":"object","properties":{"code":{"type":"string","description":"Luau source to run"},"mode":{"type":"string","enum":["current","all","selected"],"description":"Execution target, default current"},"instance_ids":{"type":"array","items":{"type":"string"},"description":"Target ids for mode=selected (from list_instances)"},"wait_ms":{"type":"integer","description":"Max wait for batch completion, 100-60000, default 2000"}},"required":["code"]})J",
         EmbeddedScripts::Id::None, false, 0, &NativeExecuteOnInstances},
};

// Lowercase product name used as the MCP server name ("forma", ...).
std::string ServerName()
{
    std::string name = ModuleInfo::ExecutorName;
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return name;
}

const ToolDef* FindTool(const std::string& name)
{
    for (const auto& t : kTools)
        if (name == t.name)
            return &t;
    return nullptr;
}

// Returns true and fills `text` on success; false with an error message on failure.
bool RunTool(const ToolDef& tool, const json& arguments, std::string& text)
{
    json argsObj = arguments.is_object() ? arguments : json::object();
    if (tool.native)
        return tool.native(argsObj, text);

    const long long id = ++g_jobCounter;

    int waitMs = tool.defaultWaitMs;
    if (std::string(tool.name) == "execute_luau" && argsObj.contains("wait_ms") &&
        argsObj["wait_ms"].is_number_integer())
        waitMs = std::clamp(argsObj["wait_ms"].get<int>(), 100, 60000);

    std::string out;
    if (!CallLua(EmbeddedScripts::Get(EmbeddedScripts::Id::JobStart),
                 {LuaArg::Int(id), LuaArg::Str(EmbeddedScripts::Get(EmbeddedScripts::Id::Preamble)),
                  LuaArg::Str(EmbeddedScripts::Get(tool.body)), LuaArg::Str(argsObj.dump())},
                 out, 10000))
    {
        text = out;
        return false;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(waitMs);
    json state;
    bool finished = false;
    while (true)
    {
        const bool last = std::chrono::steady_clock::now() >= deadline;
        std::string pollOut;
        if (!CallLua(EmbeddedScripts::Get(EmbeddedScripts::Id::JobPoll), {LuaArg::Int(id), LuaArg::Int(last ? 1 : 0)},
                     pollOut, 10000))
        {
            text = pollOut;
            return false;
        }
        state = json::parse(pollOut, nullptr, false);
        if (state.is_discarded() || !state.is_object())
        {
            text = "Malformed poll response";
            return false;
        }
        if (state.value("missing", false))
        {
            text = "Job vanished (the game state was reset, e.g. by a teleport)";
            return false;
        }
        if (state.value("done", false))
        {
            finished = true;
            break;
        }
        if (last)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    json result;
    if (finished)
    {
        if (!state.value("ok", false))
        {
            text = state.value("err", std::string("tool failed"));
            return false;
        }
        result = json::parse(state.value("result", std::string("null")), nullptr, false);
        if (result.is_discarded())
            result = json::object();
        // Tool-level errors come back as {error = "..."}; surface them as errors.
        if (result.is_object() && result.contains("error") && result["error"].is_string() &&
            std::string(tool.name) != "execute_luau")
        {
            text = result["error"].get<std::string>();
            return false;
        }
    }
    else
    {
        result = json::object();
        result["ok"] = false;
        result["timed_out"] = true;
        result["note"] = "Still running after wait_ms; later output is not captured here. Use get_console.";
        if (state.contains("partial"))
            result["output"] = state["partial"];
    }

    text = result.dump(-1, ' ', false, json::error_handler_t::replace);
    if (text.size() > kMaxResultChars)
    {
        size_t cut = kMaxResultChars;
        while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
            --cut; // do not split a UTF-8 sequence
        text.resize(cut);
        text += "\n[truncated by MCP server]";
    }
    return true;
}

// ---------------------------------------------------------------------------
// JSON-RPC / MCP
// ---------------------------------------------------------------------------
json RpcError(const json& id, int code, const std::string& message)
{
    return {{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", message}}}};
}

json RpcResult(const json& id, json result)
{
    return {{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
}

json ToolsList()
{
    json tools = json::array();
    for (const auto& t : kTools)
    {
        tools.push_back({{"name", t.name},
                         {"description", t.description},
                         {"inputSchema", json::parse(t.schema)},
                         {"annotations", {{"readOnlyHint", t.readOnly}, {"openWorldHint", false}}}});
    }
    return tools;
}

// Returns a response, or null json for a notification (no reply body).
json HandleMessage(const json& msg)
{
    if (!msg.is_object() || msg.value("jsonrpc", "") != "2.0" || !msg.contains("method") || !msg["method"].is_string())
        return RpcError(msg.is_object() && msg.contains("id") ? msg["id"] : json(nullptr), -32600, "Invalid Request");

    const std::string method = msg["method"].get<std::string>();
    const bool hasId = msg.contains("id");
    if (!hasId)
        return nullptr; // notification, e.g. notifications/initialized
    const json id = msg["id"];
    const json params = msg.contains("params") ? msg["params"] : json::object();

    if (method == "initialize")
    {
        static const char* const supported[] = {"2025-06-18", "2025-03-26", "2024-11-05"};
        std::string version = supported[0];
        if (params.is_object() && params.contains("protocolVersion") && params["protocolVersion"].is_string())
        {
            const std::string requested = params["protocolVersion"].get<std::string>();
            for (const char* s : supported)
                if (requested == s)
                    version = requested;
        }
        return RpcResult(
            id, {{"protocolVersion", version},
                 {"capabilities", {{"tools", {{"listChanged", false}}}}},
                 {"serverInfo",
                  {{"name", ServerName()},
                   {"version", ModuleInfo::Version},
                   {"build", BuildIdentity::BuildId()},
                   {"brand", BuildIdentity::BrandId()},
                   {"protocol_salt", BuildIdentity::ProtocolSalt()},
                   {"trust", BuildIdentity::StatusName(BuildIdentity::Status())}}},
                 {"instructions",
                  "Tools run inside the live Roblox client this module is injected into. Game tools need a loaded "
                  "game; get_health, list_instances and get_dispatch_status work without one."}});
    }
    if (method == "ping")
        return RpcResult(id, json::object());
    if (method == "tools/list")
        return RpcResult(id, {{"tools", ToolsList()}});
    if (method == "tools/call")
    {
        if (!params.is_object() || !params.contains("name") || !params["name"].is_string())
            return RpcError(id, -32602, "Missing tool name");
        const ToolDef* tool = FindTool(params["name"].get<std::string>());
        if (!tool)
            return RpcError(id, -32602, "Unknown tool: " + params["name"].get<std::string>());
        std::string text;
        const bool ok = RunTool(*tool, params.contains("arguments") ? params["arguments"] : json::object(), text);
        return RpcResult(id, {{"content", json::array({{{"type", "text"}, {"text", text}}})}, {"isError", !ok}});
    }
    return RpcError(id, -32601, "Method not found: " + method);
}

bool IsLoopbackHost(std::string value)
{
    // Strip scheme (Origin header) and port.
    const auto scheme = value.find("://");
    if (scheme != std::string::npos)
        value = value.substr(scheme + 3);
    if (!value.empty() && value.front() == '[')
    {
        const auto close = value.find(']');
        value = close == std::string::npos ? value : value.substr(0, close + 1);
    }
    else
    {
        const auto colon = value.find(':');
        if (colon != std::string::npos)
            value = value.substr(0, colon);
    }
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value == "127.0.0.1" || value == "localhost" || value == "[::1]";
}

void AuditMessage(const json& msg, const json& reply, std::chrono::steady_clock::time_point started)
{
    std::string method = "invalid";
    std::string tool = "-";
    if (msg.is_object())
    {
        if (msg.contains("method") && msg["method"].is_string())
            method = msg["method"].get<std::string>();
        if (method == "tools/call" && msg.contains("params") && msg["params"].is_object() &&
            msg["params"].contains("name") && msg["params"]["name"].is_string())
            tool = msg["params"]["name"].get<std::string>();
    }

    std::string outcome = "notification";
    int status = 202;
    if (!reply.is_null())
    {
        status = 200;
        if (reply.contains("error"))
            outcome = "rpc_error";
        else if (reply.contains("result") && reply["result"].is_object() && reply["result"].value("isError", false))
            outcome = "tool_error";
        else
            outcome = "ok";
    }
    RecordAudit(method, tool, outcome, status, ElapsedMs(started));
}

void HandlePost(const httplib::Request& req, httplib::Response& res)
{
    const auto started = std::chrono::steady_clock::now();
    std::string token;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        token = g_token;
    }

    if (!IsLoopbackHost(req.get_header_value("Host")) ||
        (req.has_header("Origin") && !IsLoopbackHost(req.get_header_value("Origin"))))
    {
        res.status = 403;
        res.set_content("{\"error\":\"forbidden host\"}", "application/json");
        RecordAudit("http", "-", "forbidden_host", 403, ElapsedMs(started));
        return;
    }

    const std::string auth = req.get_header_value("Authorization");
    static const std::string prefix = "Bearer ";
    if (auth.size() <= prefix.size() || auth.compare(0, prefix.size(), prefix) != 0 ||
        !ConstantTimeEquals(auth.substr(prefix.size()), token))
    {
        res.status = 401;
        res.set_header("WWW-Authenticate", "Bearer");
        res.set_content("{\"error\":\"unauthorized\"}", "application/json");
        RecordAudit("http", "-", "unauthorized", 401, ElapsedMs(started));
        return;
    }

    if (!AllowRequest())
    {
        res.status = 429;
        res.set_header("Retry-After", "1");
        res.set_content("{\"error\":\"rate limit exceeded\"}", "application/json");
        RecordAudit("http", "-", "rate_limited", 429, ElapsedMs(started));
        return;
    }

    json body = json::parse(req.body, nullptr, false);
    if (body.is_discarded())
    {
        res.status = 400;
        res.set_content(RpcError(nullptr, -32700, "Parse error").dump(), "application/json");
        RecordAudit("http", "-", "parse_error", 400, ElapsedMs(started));
        return;
    }

    if (body.is_array())
    {
        json replies = json::array();
        for (const auto& m : body)
        {
            const auto msgStarted = std::chrono::steady_clock::now();
            json r = HandleMessage(m);
            AuditMessage(m, r, msgStarted);
            if (!r.is_null())
                replies.push_back(std::move(r));
        }
        if (replies.empty())
        {
            res.status = 202;
            return;
        }
        res.set_content(replies.dump(-1, ' ', false, json::error_handler_t::replace), "application/json");
        return;
    }

    const auto msgStarted = std::chrono::steady_clock::now();
    json reply = HandleMessage(body);
    AuditMessage(body, reply, msgStarted);
    if (reply.is_null())
    {
        res.status = 202;
        return;
    }
    res.set_content(reply.dump(-1, ' ', false, json::error_handler_t::replace), "application/json");
}

void WriteInfoFile(uint16_t port)
{
    const auto folder = DataFolder();
    if (folder.empty())
        return;
    json info = {{"url", "http://127.0.0.1:" + std::to_string(port) + "/mcp"},
                 {"port", port},
                 {"pid", GetCurrentProcessId()},
                 {"build", BuildIdentity::BuildId()},
                 {"protocol_salt", BuildIdentity::ProtocolSalt()}};
    SecureFile::WritePrivateFile(folder / L"mcp.json", info.dump(2));
}

void DeleteInfoFile()
{
    const auto folder = DataFolder();
    if (folder.empty())
        return;
    std::error_code ec;
    std::filesystem::remove(folder / L"mcp.json", ec);
}

void StartServer()
{
    if (!BuildIdentity::IsTrusted() || !BuildIdentity::Anchors::Protocol())
    {
        LOG_ERROR("Mcp", "Build integrity check failed; MCP server disabled");
        g_running.store(false);
        g_listenAlive.store(false);
        Health::SetComponent("MCP", false, "disabled: build integrity check failed");
        return;
    }

    const std::string token = ProcessToken();
    if (token.empty())
    {
        LOGF("Mcp", "Could not create an auth token; MCP server not started");
        return;
    }

    auto server = std::make_unique<httplib::Server>();
    server->new_task_queue = [] { return new httplib::ThreadPool(4); };
    server->set_payload_max_length(8 * 1024 * 1024);
    server->set_read_timeout(10, 0);
    server->set_write_timeout(10, 0);
    server->Post("/mcp", HandlePost);
    auto notAllowed = [](const httplib::Request&, httplib::Response& res)
    {
        res.status = 405;
        res.set_header("Allow", "POST");
    };
    server->Get("/mcp", notAllowed);
    server->Delete("/mcp", notAllowed);

    uint16_t bound = 0;
    for (uint16_t port = kFirstPort; port <= kLastPort; ++port)
    {
        if (server->bind_to_port("127.0.0.1", port))
        {
            bound = port;
            break;
        }
    }
    if (bound == 0)
    {
        LOGF("Mcp", "No free port in %u-%u; MCP server not started", kFirstPort, kLastPort);
        return;
    }

    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        g_token = token;
        g_server = std::move(server);
    }
    g_port.store(bound);
    g_running.store(true);
    g_listenAlive.store(true);
    WriteInfoFile(bound);
    Health::SetComponent("MCP", true, "listening on 127.0.0.1");

    httplib::Server* raw = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        raw = g_server.get();
    }
    g_listenThread = EmuThreads::Spawn(
        [raw]()
        {
            raw->listen_after_bind();
            g_listenAlive.store(false);
            LOGF("Mcp", "MCP listen loop returned");
        });
    LOGF("Mcp", "MCP server listening on 127.0.0.1:%u", bound);
    EventLog::Emit("MCP start", "port=" + std::to_string(bound));
}

void StopServer()
{
    httplib::Server* raw = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        raw = g_server.get();
    }
    if (raw)
        raw->stop();
    if (g_listenThread.joinable())
        g_listenThread.join();
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        g_server.reset();
    }
    const uint16_t stoppedPort = g_port.load();
    g_listenAlive.store(false);
    g_running.store(false);
    g_port.store(0);
    DeleteInfoFile();
    LOGF("Mcp", "MCP server stopped");
    if (stoppedPort != 0)
        EventLog::Emit("MCP stop", "port=" + std::to_string(stoppedPort));
}

void WatcherLoop()
{
    uint64_t lastStartAttemptMs = 0;
    while (true)
    {
        Health::Heartbeat("MCP");
        const bool want = FeatureGates::McpEnabled();
        const uint64_t now = GetTickCount64();
        if (want && (!g_running.load() || !g_listenAlive.load()))
        {
            if (g_running.load() && !g_listenAlive.load())
            {
                LOG_WARN("Mcp", "Listen loop died; restarting MCP server");
                StopServer();
            }
            if (now - lastStartAttemptMs >= 5000 || now < lastStartAttemptMs)
            {
                lastStartAttemptMs = now;
                StartServer();
            }
        }
        else if (!want && g_running.load())
        {
            StopServer();
        }
        else if (!want)
        {
            Health::SetComponent("MCP", true, "disabled");
        }
        Sleep(500);
    }
}
} // namespace

void Initialize()
{
    static std::atomic<bool> started{false};
    if (started.exchange(true))
        return;
    EmuThreads::Spawn(WatcherLoop).detach();
}

bool IsRunning()
{
    return g_running.load();
}

uint16_t Port()
{
    return g_port.load();
}

std::string Url()
{
    const uint16_t port = g_port.load();
    return port ? "http://127.0.0.1:" + std::to_string(port) + "/mcp" : std::string();
}

std::string ClientCommand()
{
    const uint16_t port = g_port.load();
    if (!port)
        return {};
    std::string token;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        token = g_token;
    }
    return "claude mcp add --transport http " + ServerName() + " " + Url() + " --header \"Authorization: Bearer " +
           token + "\"";
}

bool RunToolDirect(const std::string& name, const std::string& argumentsJson, std::string& text)
{
    const ToolDef* tool = FindTool(name);
    if (!tool)
    {
        text = "Unknown tool: " + name;
        return false;
    }
    json args = json::parse(argumentsJson, nullptr, false);
    if (args.is_discarded())
        args = json::object();
    return RunTool(*tool, args, text);
}
} // namespace Mcp
