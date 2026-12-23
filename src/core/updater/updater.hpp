#pragma once

#include <string>

namespace Updater
{
void StartBackgroundCheck();
std::string GetStatusMessage();
bool IsUpdateAvailable();
bool IsUpdating();
std::string GetAvailableVersion();
void TriggerUpdate(bool applyIfFound = true);
} // namespace Updater
