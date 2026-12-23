#pragma once

#include <cstdint>
#include <string>

namespace EmbeddedScripts
{
// Order must match SCRIPTS in tools/gen_build_watermark.py.
enum class Id : uint32_t
{
    None = 0,
    JobStart,
    JobPoll,
    Preamble,
    BodyExecute,
    BodyConsole,
    BodyChildren,
    BodyFind,
    BodyProps,
    BodyDecompile,
    BodyGameInfo,
    BodyPlayers,
    BodyCamera,
    BodyApiManifest,
    BodySetProperty,
    BodySetAttributes,
    PerfWrapper,
    MessageBox,
    DirectoryWatcher,
    EnvSignal,
    EnvWebsocket,
    EnvJson,
    EnvActorEvents,
    EnvTimeFilter,
    EnvOutput,
    EnvBanner,
    EnvInput,
    EnvLoadedModules,
    UiExplorer,
    UiProperties,
    UiToolHelpers,
    UiToolPick,
    ActorSignal,
    ActorIsParallel,
    BridgeResolvePath,
    BridgeExplorerProps,
    BridgeExplorerSetProp,
    BridgeExplorerDelete,
    Count,
};

// Returns the decrypted Lua source for one embedded blob. The keystream is
// derived from the build watermark parts, so a modified watermark yields
// garbage (or an empty string when the watermark invariant is broken).
const std::string& Get(Id id);
} // namespace EmbeddedScripts
