#pragma once

namespace FeatureGates
{

// Marker files live under %APPDATA%\Forma. Disabled libraries are skipped when
// an environment is created; changing a marker takes effect on next inject /
// teleport, not by unloading an already-running script's library.
bool OthEnabled();
// Off by default; follows %APPDATA%\Forma\raknet.on.
bool RaknetEnabled();
// Off by default; follows %APPDATA%\Forma\net.on. Packet hooks are only
// installed while this library is explicitly enabled.
bool NetEnabled();

// Runtime gates polled from a cached marker check (at most twice a second):
// Logs() follows %APPDATA%\Forma\logs.on, AutoUpdateEnabled() follows
// auto-update.on, AutoExecEnabled() is on by default unless autoexec.off is
// present, while InternalUI() is on by default unless
// %APPDATA%\Forma\internal-ui.off is present. FpsOverlayEnabled() follows
// %APPDATA%\Forma\fps-overlay.on and is off by default.
bool Logs();
bool InternalUI();
bool AutoUpdateEnabled();
bool AutoExecEnabled();
// Off by default; follows %APPDATA%\\Forma\\mcp.on.
bool McpEnabled();
bool FpsOverlayEnabled();

void SetOthEnabled(bool enabled);
void SetRaknetEnabled(bool enabled);
void SetNetEnabled(bool enabled);
void SetLogsEnabled(bool enabled);
void SetInternalUIEnabled(bool enabled);
void SetAutoUpdateEnabled(bool enabled);
void SetAutoExecEnabled(bool enabled);
void SetMcpEnabled(bool enabled);
void SetFpsOverlayEnabled(bool enabled);
} // namespace FeatureGates
