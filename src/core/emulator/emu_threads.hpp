#pragma once

#include "core/emulator/emu_bridge.hpp"

#include <thread>
#include <utility>

namespace EmuThreads
{
// std::thread replacement that registers the new thread with the emulator
// before the body runs, so thread enumeration and OpenThread skip it.
template <typename Fn, typename... Args> std::thread Spawn(Fn&& fn, Args&&... args)
{
    return std::thread(
        [f = std::forward<Fn>(fn), ... a = std::forward<Args>(args)]() mutable
        {
            EmuBridge::HideCurrentThread();
            f(a...);
        });
}
} // namespace EmuThreads
