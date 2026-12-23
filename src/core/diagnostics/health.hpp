#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Lightweight runtime health state machine shared by the module threads.
// It records the current lifecycle state, the last reset reason, the client
// version that passed the guard and per-component liveness. A single watchdog
// thread checks heartbeat staleness and logs transitions; it never restarts
// threads on its own, it only makes stalls visible.
namespace Health
{
enum class State : int
{
    Starting = 0,
    Initializing,
    Ready,
    Resetting,
    Degraded,
    Failed,
    Unsupported,
};

const char* StateToString(State state);

struct ComponentStatus
{
    std::string name;
    bool ok = false;
    bool heartbeat = false;
    uint64_t staleAfterMs = 0;
    uint64_t lastBeatMs = 0;
    std::string detail;
};

struct Snapshot
{
    State state = State::Starting;
    std::string phase;
    std::string detail;
    std::string lastResetReason;
    std::string clientVersion;
    uint64_t generation = 0;
    uint64_t readyAtMs = 0;
    uint64_t lastResetAtMs = 0;
    std::vector<ComponentStatus> components;
};

// Starts the watchdog thread once. Safe to call before any component exists.
void Initialize();

void SetState(State state, const std::string& detail = {});
void SetPhase(const char* phase);
void MarkReady(const std::string& clientVersion);
void MarkUnsupported(const std::string& actualVersion);
void RecordReset(const std::string& reason, const std::string& detail = {});

void RegisterComponent(const std::string& name, bool heartbeatEnabled, uint64_t staleAfterMs);
void SetComponent(const std::string& name, bool ok, const std::string& detail = {});
void Heartbeat(const std::string& name);

Snapshot Get();
} // namespace Health
