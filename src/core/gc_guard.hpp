#pragma once

#include <cstddef>
#include <cstdint>

// Bounded GC deferral for the object walks. Pinning GCthreshold at SIZE_MAX
// freezes the collector for the whole walk (and, for getgc, for a grace
// window after it) which is both a lag source and a detection tell. Raising
// the threshold by a fixed headroom keeps the collector alive while still
// preventing a sweep from freeing blocks mid-walk.
namespace gc_guard
{
constexpr size_t kHeadroomBytes = 64ull * 1024ull * 1024ull;

template <typename GlobalState> inline size_t raise(GlobalState* g)
{
    const size_t old = g->GCthreshold;
    if (old <= SIZE_MAX - kHeadroomBytes)
        g->GCthreshold = old + kHeadroomBytes;
    return old;
}

template <typename GlobalState> inline void restore(GlobalState* g, size_t old)
{
    if (g && g->GCthreshold > old)
        g->GCthreshold = old;
}
} // namespace gc_guard
