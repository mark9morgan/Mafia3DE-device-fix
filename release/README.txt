Mafia III Definitive Edition Device Enumeration Fix
===================================================

Experimental x64 dinput8.dll proxy for Mafia III: Definitive Edition.
The latest source builds, but this revision has not yet been validated in-game.

INSTALL
-------
Copy the x64 dinput8.dll beside mafia3definitiveedition.exe. Start the game
and check for dinput8-proxy.log in the same folder. Do not put the DLL in a
Windows system directory.

CONFIGURATION
-------------
Place dinput8-proxy.ini beside the DLL. Defaults:

  [proxy]
  WmiShortcut=1
  EnumCache=1
  FilterJunk=1
  LogDevices=0

FilterJunk=1 skips only DI8DEVTYPE_DEVICE (0x11) in game callbacks. The full
DirectInput list is kept in the cache. DIENUM_STOP is respected.
LogDevices=0 suppresses per-query WMI and per-device detail lines; aggregate
timings and delivered/filtered counts remain in the log.

UNINSTALL
---------
Remove dinput8.dll, dinput8-proxy.ini (if present), and dinput8-proxy.log from
the game folder.

LICENSE
-------
MIT. Copyright (c) 2026 M97Morgan. Based on pooka-v1/lego-games-freeze-fix;
the upstream notice is retained. See the repository LICENSE.
Unofficial and not affiliated with the LEGO Group, Hangar 13, 2K, or
Take-Two Interactive.
