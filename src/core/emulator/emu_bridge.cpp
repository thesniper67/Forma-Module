#include "core/emulator/emu_bridge.hpp"

#include "core/diagnostics/log.hpp"

#include <windows.h>

#include <atomic>

namespace EmuBridge
{
namespace
{
// Written once on the emulator's loader thread, read from the script thread.
std::atomic<const forma::emu_api::Api*> g_api{nullptr};
std::atomic<const forma::emu_api::ApiV2*> g_api_v2{nullptr};
} // namespace

void Attach(const forma::emu_api::Api* api)
{
    if (!api)
        return;
    if (api->version != forma::emu_api::VERSION)
    {
        LOGF("EmuBridge", "attach rejected: abi %u != %u", api->version, forma::emu_api::VERSION);
        return;
    }
    if (!api->flags || api->flag_count == 0 || !api->flag_get || !api->flag_set)
    {
        LOGF("EmuBridge", "attach rejected: incomplete table");
        return;
    }
    g_api.store(api, std::memory_order_release);
    LOGF("EmuBridge", "attached: build=%s flags=%u", api->build ? api->build : "?", api->flag_count);
}

void AttachV2(const forma::emu_api::ApiV2* api)
{
    if (!api)
        return;
    if (api->base.version != forma::emu_api::VERSION_V2)
    {
        LOGF("EmuBridge", "v2 attach rejected: abi %u != %u", api->base.version, forma::emu_api::VERSION_V2);
        return;
    }
    g_api_v2.store(api, std::memory_order_release);
    const uint32_t mask = api->discovered_mask ? api->discovered_mask() : 0;
    LOGF("EmuBridge", "attached v2: mask=0x%08X selftest=%s", mask, api->selftest ? "yes" : "no");
}

const forma::emu_api::Api* Api()
{
    return g_api.load(std::memory_order_acquire);
}

const forma::emu_api::ApiV2* ApiV2()
{
    return g_api_v2.load(std::memory_order_acquire);
}

void HideCurrentThread()
{
    auto* api = g_api_v2.load(std::memory_order_acquire);
    if (api && api->hide_thread)
        api->hide_thread(GetCurrentThreadId());
}

} // namespace EmuBridge
