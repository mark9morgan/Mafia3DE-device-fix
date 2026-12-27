#pragma once

#include <windows.h>
#include <objbase.h>  // COM basics (LPUNKNOWN...): WIN32_LEAN_AND_MEAN keeps them out of windows.h

#include <string>
#include <vector>

using CoCreateInstanceFn = HRESULT(WINAPI*)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID*);

// Executes the exact DeviceID query against real WMI and keeps IDs marked IG_, which the game uses
// to identify XInput devices. Slow: call it from a worker thread, never from the game thread.
// "coCreateInstance" is the one the game would have used (the original from its import table), so
// whatever sits inside it (Steam, for example) answers us as it would answer the game.
// The calling thread must have COM initialized (CoInitializeEx).
// Returns false, and logs why, if WMI could not be asked or stopped halfway.
bool readXInputIdsFromWmi(CoCreateInstanceFn coCreateInstance, std::vector<std::wstring>& ids);
