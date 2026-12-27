# Mafia III Definitive Edition Device Enumeration Fix

[Українська](README_UA.md)

An experimental x64 `dinput8.dll` proxy for Mafia III: Definitive Edition on Windows. It targets periodic stalls caused by repeated controller/device enumeration. The current source builds successfully; the latest changes have not yet been validated in-game.

Created by M97Morgan. This project adapts code from [pooka-v1/lego-games-freeze-fix](https://github.com/pooka-v1/lego-games-freeze-fix) under its MIT license. Both project and upstream copyright notices are retained in [LICENSE](LICENSE). The MIT License permits use, modification, and use as a base for other projects, subject to its notice and warranty terms.

## What it changes

- Forwards DirectInput exports to the system `dinput8.dll` and keeps the game's DirectInput interface working.
- Caches DirectInput `EnumDevices` lists after a complete enumeration. A background worker refreshes lists after HID device changes. Set `EnumCache=0` to disable this cache.
- By default, does not pass entries with base type `DI8DEVTYPE_DEVICE` (`0x11`) to the game's enumeration callback. It keeps the full list in the cache. Keyboard, mouse, controller, joystick, wheel, and other device types are passed through. Set `FilterJunk=0` to disable this filter. `DIENUM_STOP` from the game is respected.
- Intercepts only the exact WMI query `WQL: SELECT DeviceID FROM Win32_PNPEntity`. It returns IDs containing `IG_`, which Mafia III uses for its XInput device check. Other WMI calls and other queries go to the original WMI implementation. Set `WmiShortcut=0` to disable this cache.
- Reads device data in background workers. If the initial WMI cache is not ready, the first query uses a SetupAPI result. If HID notifications cannot be registered, background refresh falls back to a 30-second interval.
- Logs each `EnumDevices` call and callback batch with high-resolution wall and callback times. Batch lines break callback time into WMI `ExecQuery`, `Next`, `Get`, WMI log-write, and remaining callback time. Background cache refreshes also report DirectInput and WMI durations.

## Configuration

Place `dinput8-proxy.ini` beside the proxy DLL. The checked-in file shows the defaults:

| Key | Default | Effect |
| --- | ---: | --- |
| `WmiShortcut` | `1` | Cache the exact WMI DeviceID query. |
| `EnumCache` | `1` | Cache DirectInput `EnumDevices` lists and refresh them in the background. |
| `FilterJunk` | `1` | Skip only base device type `DI8DEVTYPE_DEVICE` in game callbacks. |
| `LogDevices` | `0` | Suppress individual WMI query and per-device detail lines. Aggregate timing and delivery counts remain enabled. Set to `1` for verbose detail. |

Missing keys use the defaults above. To turn off a cache or filter, set only that key to `0`.

## Requirements

- Windows 10 or Windows 11, x64.
- Visual Studio 2026 Community or Build Tools with **Desktop development with C++** and **MSVC v145 x64/x86**.
- Windows SDK 10.0.26100 or later.

## Build

Open `dinput8.slnx`, select **Release | x64**, and build. The output is:

```text
bin\x64\Release\dinput8.dll
```

The Release configuration uses the static C++ runtime (`/MT`).

## Install and remove

1. Find the folder containing `mafia3definitiveedition.exe`.
2. Copy the x64 `dinput8.dll` beside that executable.
3. Launch the game and check for `dinput8-proxy.log` in the same folder.

The proxy is an additional file; it does not patch or replace the game's executable. Do not place it in a Windows system directory.

To remove it, delete the proxy `dinput8.dll`, `dinput8-proxy.ini` if present, and `dinput8-proxy.log` from the game folder.

## Reading the log

Example lines:

```text
EnumDevices #42 type=0x04 source=cache devices=24 delivered=23 filtered=1 controllers=23 wall=96120 us callback=95000 us other=1120 us
EnumDevices batch #42: callbacks=23 filtered=1 callback=95000 us other-callback=... us WMI ExecQuery=23/... us Next=46/... us (46 rows) Get=46/... us log=0 us
```

`wall` is the full `EnumDevices` call. `callback` is the time spent in the game's callback. The batch line splits callback time into measured WMI calls, WMI log writes, and `other-callback`. `devices` is the list size; `delivered` and `filtered` count entries seen before the callback ended.

If a frame stall overlaps an `EnumDevices` line, compare `wall`, `callback`, and the batch breakdown. If the stall has no slow `EnumDevices` entry, this log cannot identify code running elsewhere; an ETW trace is needed for that.

## License

MIT. Copyright © 2026 M97Morgan; upstream notice for pooka-v1 is retained. See [LICENSE](LICENSE) for the terms.
