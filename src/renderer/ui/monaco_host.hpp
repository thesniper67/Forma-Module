#pragma once

#include <Windows.h>

#include <string>

namespace module::core::graphics::ui::monaco
{
// Host for a real Monaco editor: a WebView2 instance owned by a dedicated
// thread and presented by DWM as a layered window positioned over the panel's
// editor rectangle. Nothing is captured or uploaded per frame, so the editor
// repaints at the compositor's rate like a native control. Every entry point
// is safe to call from the render thread; the ImGui TextEditor stays the
// text buffer while Ready() is false.

// Starts the host thread on first use. Never blocks.
void EnsureStarted();

// True once Monaco loaded and reported itself.
bool Ready();

// Editor rectangle in game-window client pixels. `active` false hides the
// window and stops input forwarding (panel hidden or another tab open).
void SetEditorRect(bool active, int x, int y, int w, int h);

// Forwards a window message from the game window to the WebView. Called from
// the wndproc hook; ignored unless the editor rectangle is active.
void OnWindowMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

// Re-applies the editor rectangle immediately. The wndproc hook calls this on
// WM_MOVE / WM_WINDOWPOSCHANGED / WM_SIZE so OS window drags and fullscreen
// transitions reposition the host right away instead of a tick later.
void NotifyGameWindowChanged(HWND game);

// True when the screen point lies inside the active editor rectangle. The
// wndproc hook returns MA_NOACTIVATE for clicks there so the game window does
// not pull foreground from the WebView host (which would blur Monaco and hide
// the suggest widget before the forwarded click lands).
bool ContainsScreenPoint(POINT screen);

// Newest editor text from Monaco. Returns true when it changed since the last
// call.
bool PollText(std::string& out);

// Replaces the Monaco buffer. Ignored when identical to the last pushed text.
void PushText(const std::string& text);

void GetCursor(int& line, int& col);

void Shutdown();
} // namespace module::core::graphics::ui::monaco
