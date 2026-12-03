# LAN prototype status

This source copy adds an experimental two-PC LAN/VPN flow:

* **Host a LAN match** runs the patched listen server in a visible window so the host can play there.
* **Join a LAN match** starts a client whose local fake backend advertises the host's IPv4 address.
  The launcher can query for rooms on the same LAN over UDP 27999; selecting a result fills the
  host address and the existing direct `open <host>:7777` attempt is used. Manual IPv4 entry remains
  available. This is LAN discovery only, not an Internet matchmaking service.
* Both LAN roles request Unreal's Null online subsystem and IP net driver in their isolated profiles.
* The host launcher can preselect 1v1/2v2, map, and rounds. Join LAN waits for the menu, loads the
  enabled UE4SS console mods after the normal EAC launch, then sends `open <host>:7777` through the
  Unreal console without using the in-game Play button. EAC may reject the in-process mod or close
  the game; the launcher does not disable EAC.
* Host LAN 2v2 has an opt-in full-human mode: it waits until four players are in the lobby and disables
  AI fill for that match. Ordinary 2v2 retains the two-human-plus-two-AI behavior.

Rebuild the launcher and native `qlhost.dll` with `build.ps1` before trying the LAN modes. The native
DLL changes are source-only in this package; they have not been compiled or exercised in a game.

No two-PC game session has been run yet. The room list only discovers hosts on the same broadcast
network; Windows Firewall may need to allow the launcher on private networks (UDP 27999). The actual
game connection still depends on Quantum League accepting direct travel to the listen server and may
need changes for game/session validation. A successful `open` launch does not guarantee the player
has joined; inspect logs for a network connection or travel result. The
client still starts through the game's normal Easy Anti-Cheat launcher; this does not disable EAC,
and the Null setting alone does not prove that every Steam component is unused. In the supplied
client log, `-ExecCmds="open 192.168.1.9:7777"` appeared in the command line but the game only browsed
to its main menu; there was no `IpNetDriver` or travel attempt. The log also reported a
`NetDriverDefinitions` import warning. The launcher now clears/replaces driver definitions for both
Engine and GameEngine with IP drivers, then attempts the `open` command through the UE4SS-enabled
console. This remains experimental and the game may still require Steam-specific identity/session
initialization. Check `%LOCALAPPDATA%\\QLLocalSteamlessTest\\TimeWatch.log` for travel and the host's
`qlhost.log` for the selected match.
Use a private LAN or VPN for initial tests. The host may need a Windows Firewall rule for UDP 7777.
