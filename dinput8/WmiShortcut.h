#pragma once

// Cache only the game's exact WQL DeviceID query. All other IWbemServices methods and queries use
// the original WMI implementation. The cached complete result refreshes on HID changes.
// Returns false if the game does not import CoCreateInstance by name (no hook is installed).
bool installWmiShortcut(bool watchDeviceChanges, bool logDevices);

// Refresh the cached result off the game thread after a device change.
void refreshXInputDeviceList();
