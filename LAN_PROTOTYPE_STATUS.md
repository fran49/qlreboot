# LAN prototype status

This source copy adds an experimental two-PC LAN/VPN flow:

* **Host a LAN match** runs the patched listen server in a visible window so the host can play there.
* **Join a LAN match** starts a client whose local fake backend advertises the host's IPv4 address.
* Both LAN roles request Unreal's Null online subsystem and IP net driver in their isolated profiles.
* The host launcher can preselect 1v1/2v2, map, and rounds. Join LAN now passes an Unreal `open <host>:7777`
  command at startup to try a direct travel without using the in-game Play button.

The C# launcher compiles. The native `qlhost.dll` changes are source-only so far: they keep the
host window visible and audible in host mode. Rebuild the DLL and launcher with `build.ps1` before
trying the LAN modes. This environment does not have the Visual Studio C++ build tools, so the
modified DLL has not been compiled here.

No two-PC game session has been run yet. The approach depends on Quantum League accepting a direct
client connection to the listen server and may still need changes for game/session validation. The
client still starts through the game's normal Easy Anti-Cheat launcher; this does not disable EAC,
and the Null setting alone does not prove that every Steam component is unused. The direct travel
command is an experiment: Unreal supports command-line exec commands, but this packaged game may
ignore it or still require its Steam-specific identity/session initialization. Check the client's
`TimeWatch.log` for an `IpNetDriver` attempt and the host's `qlhost.log` for the selected match.
Use a private LAN or VPN for initial tests. The host may need a Windows Firewall rule for UDP 7777.
