# LAN prototype status

This source copy adds an experimental two-PC LAN/VPN flow:

* **Host a LAN match** runs the patched listen server in a visible window so the host can play there.
* **Join a LAN match** starts a normal client whose local fake backend advertises the host's IPv4 address.

The C# launcher compiles. The native `qlhost.dll` changes are source-only so far: they keep the
host window visible and audible in host mode. Rebuild the DLL and launcher with `build.ps1` before
trying the LAN modes. This environment does not have the Visual Studio C++ build tools, so the
modified DLL has not been compiled here.

No two-PC game session has been run yet. The approach depends on Quantum League accepting a direct
client connection to the listen server and may still need changes for Steam/session validation.
Use a private LAN or VPN for initial tests. The host may need a Windows Firewall rule for UDP 7777.
