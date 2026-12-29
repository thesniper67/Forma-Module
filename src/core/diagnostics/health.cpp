#include "core/emulator/emu_threads.hpp"
#include "core/diagnostics/health.hpp"

#include "core/diagnostics/log.hpp"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace Health
{
namespace
{
struct Manager
{
    std::mutex mutex;
    Snapshot snapshot;
    std::vector<ComponentStatus> componentOrder;
};

Manager& Mgr()
{
    static Manager* manager = new Manager();
    return *manager;
}

uint64_t NowMs()
{
    return GetTickCount64();
}

ComponentStatus* FindComponentLocked(Manager& manager, const std::string& name)
{
    for (auto& component : manager.snapshot.components)
    {
        if (component.name == name)
            return &component;
    }
    return nullptr;
}

void WatchdogLoop()
{
    std::vector<std::string> staleThisRound;
    for (;;)
    {
        Sleep(2000);

        staleThisRound.clear();
        std::vector<std::string> recovered;
        std::vector<std::string> newlyStale;

        Manager& manager = Mgr();
        {
            std::lock_guard<std::mutex> lock(manager.mutex);
            const uint64_t now = NowMs();
            for (auto& component : manager.snapshot.components)
            {
                if (!component.heartbeat || component.staleAfterMs == 0)
                    continue;
                if (component.lastBeatMs == 0)
                    continue;

                const bool stale = now > component.lastBeatMs && (now - component.lastBeatMs) > component.staleAfterMs;
                if (stale)
                {
                    if (component.ok)
                    {
                        component.ok = false;
                        char detail[128]{};
                        snprintf(detail, sizeof(detail), "no heartbeat for %llu ms",
                                 static_cast<unsigned long long>(now - component.lastBeatMs));
                        component.detail = detail;
                        newlyStale.push_back(component.name);
                    }
                }
                else if (!component.ok)
                {
                    component.ok = true;
                    component.detail.clear();
                    recovered.push_back(component.name);
                }
            }

            if (!newlyStale.empty() && manager.snapshot.state == State::Ready)
                manager.snapshot.state = State::Degraded;
        }

        for (const auto& name : newlyStale)
            LOG_ERROR("Health", "Component '%s' heartbeat stalled", name.c_str());
        for (const auto& name : recovered)
            LOG_INFO("Health", "Component '%s' heartbeat recovered", name.c_str());

        if (!newlyStale.empty() || !recovered.empty())
        {
            std::lock_guard<std::mutex> lock(manager.mutex);
            bool anyStale = false;
            for (const auto& component : manager.snapshot.components)
            {
                if (component.heartbeat && component.staleAfterMs != 0 && !component.ok)
                {
                    anyStale = true;
                    break;
                }
            }
            if (!anyStale && manager.snapshot.state == State::Degraded)
                manager.snapshot.state = State::Ready;
        }
    }
}
} // namespace

const char* StateToString(State state)
{
    switch (state)
    {
    case State::Starting:
        return "Starting";
    case State::Initializing:
        return "Initializing";
    case State::Ready:
        return "Ready";
    case State::Resetting:
        return "Resetting";
    case State::Degraded:
        return "Degraded";
    case State::Failed:
        return "Failed";
    case State::Unsupported:
        return "Unsupported";
    }
    return "Unknown";
}

void Initialize()
{
    static std::atomic<bool> started{false};
    if (started.exchange(true, std::memory_order_acq_rel))
        return;

    Manager& manager = Mgr();
    {
        std::lock_guard<std::mutex> lock(manager.mutex);
        manager.snapshot.state = State::Starting;
        manager.snapshot.phase = "startup";
    }

    EmuThreads::Spawn(WatchdogLoop).detach();
}

void SetState(State state, const std::string& detail)
{
    Manager& manager = Mgr();
    bool changed = false;
    State previous = state;
    {
        std::lock_guard<std::mutex> lock(manager.mutex);
        previous = manager.snapshot.state;
        if (manager.snapshot.state != state || manager.snapshot.detail != detail)
        {
            manager.snapshot.state = state;
            manager.snapshot.detail = detail;
            changed = true;
        }
    }
    if (changed)
        LOG_INFO("Health", "State %s -> %s%s%s", StateToString(previous), StateToString(state),
                 detail.empty() ? "" : ": ", detail.c_str());
}

void SetPhase(const char* phase)
{
    if (!phase)
        return;
    Manager& manager = Mgr();
    std::lock_guard<std::mutex> lock(manager.mutex);
    manager.snapshot.phase = phase;
}

void MarkReady(const std::string& clientVersion)
{
    Manager& manager = Mgr();
    {
        std::lock_guard<std::mutex> lock(manager.mutex);
        if (!clientVersion.empty())
            manager.snapshot.clientVersion = clientVersion;
        manager.snapshot.state = State::Ready;
        manager.snapshot.detail.clear();
        manager.snapshot.readyAtMs = NowMs();
    }
}

void MarkUnsupported(const std::string& actualVersion)
{
    Manager& manager = Mgr();
    {
        std::lock_guard<std::mutex> lock(manager.mutex);
        manager.snapshot.state = State::Unsupported;
        manager.snapshot.clientVersion = actualVersion;
        manager.snapshot.detail = "client version does not match module offsets";
        manager.snapshot.phase = "version guard";
    }
    LOG_ERROR("Health", "Client version '%s' is not supported", actualVersion.c_str());
}

void RecordReset(const std::string& reason, const std::string& detail)
{
    Manager& manager = Mgr();
    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(manager.mutex);
        manager.snapshot.state = State::Resetting;
        manager.snapshot.lastResetReason = reason;
        manager.snapshot.lastResetAtMs = NowMs();
        manager.snapshot.generation += 1;
        manager.snapshot.detail = detail;
        manager.snapshot.phase = "reset";
        generation = manager.snapshot.generation;
    }
    LOG_INFO("Health", "Reset #%llu: %s%s%s", static_cast<unsigned long long>(generation), reason.c_str(),
             detail.empty() ? "" : " ", detail.c_str());
}

void RegisterComponent(const std::string& name, bool heartbeatEnabled, uint64_t staleAfterMs)
{
    Manager& manager = Mgr();
    std::lock_guard<std::mutex> lock(manager.mutex);
    if (FindComponentLocked(manager, name))
        return;
    ComponentStatus component;
    component.name = name;
    component.heartbeat = heartbeatEnabled;
    component.staleAfterMs = staleAfterMs;
    manager.snapshot.components.push_back(std::move(component));
}

void SetComponent(const std::string& name, bool ok, const std::string& detail)
{
    Manager& manager = Mgr();
    bool changed = false;
    bool wasOk = ok;
    {
        std::lock_guard<std::mutex> lock(manager.mutex);
        ComponentStatus* component = FindComponentLocked(manager, name);
        if (!component)
        {
            ComponentStatus fresh;
            fresh.name = name;
            manager.snapshot.components.push_back(std::move(fresh));
            component = &manager.snapshot.components.back();
        }
        wasOk = component->ok;
        if (component->ok != ok || component->detail != detail)
        {
            component->ok = ok;
            component->detail = detail;
            if (ok)
                component->lastBeatMs = NowMs();
            changed = true;
        }
    }
    if (changed && wasOk != ok)
    {
        if (ok)
            LOG_INFO("Health", "Component '%s' ok%s%s", name.c_str(), detail.empty() ? "" : ": ", detail.c_str());
        else
            LOG_WARN("Health", "Component '%s' failed%s%s", name.c_str(), detail.empty() ? "" : ": ", detail.c_str());
    }
}

void Heartbeat(const std::string& name)
{
    Manager& manager = Mgr();
    std::lock_guard<std::mutex> lock(manager.mutex);
    ComponentStatus* component = FindComponentLocked(manager, name);
    if (!component)
    {
        ComponentStatus fresh;
        fresh.name = name;
        fresh.heartbeat = true;
        fresh.staleAfterMs = 15000;
        manager.snapshot.components.push_back(std::move(fresh));
        component = &manager.snapshot.components.back();
    }
    component->lastBeatMs = NowMs();
    if (!component->ok && component->heartbeat)
    {
        component->ok = true;
        component->detail.clear();
    }
}

Snapshot Get()
{
    Manager& manager = Mgr();
    std::lock_guard<std::mutex> lock(manager.mutex);
    return manager.snapshot;
}
} // namespace Health
