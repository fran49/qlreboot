# Quantum League — local server with bots

Play **Quantum League** again after the official servers were shut down: a one-click launcher
runs a local server with bots on your PC and starts the game. 1v1 and 2v2 casual matches, all
maps, all characters unlocked, your own character, a new match on another map after every match.

> This is a fan project, not affiliated with or endorsed by the game's developers or publisher.
> You need your own copy of the game on Steam (it is listed as **TimeWatch**, app 651150).
> No game files are included here.

## Features

* **One exe, nothing to install**: `QLLocal.exe` contains the game backend and starts the server
  and the game. Runs on the .NET Framework that comes with Windows 10/11.
* **1v1 and 2v2 against bots** (2v2: you + a bot vs two bots), chosen with the game's own Play
  menu. A random map every match or a fixed one, 1–5 rounds to win.
* **Bots that actually play**: all six weapons (sniper scoping, a held laser beam, grenades on a
  ballistic arc, leading moving targets), sprinting, routes to the capture point or hunting,
  obstacle avoidance, cover, overtime after a draw.
* **Scriptable bots**: the bots are a Lua script; change settings or add your own logic in
  `user.lua` and it reloads instantly, even during a match — see
  [docs/BOT_SCRIPTING.md](docs/BOT_SCRIPTING.md).
* Your game client is never modified and keeps running under EasyAntiCheat; all patches apply
  to a separate copy of the game that acts as the server.
* English and Russian launcher UI.

## Play

1. Install Quantum League (TimeWatch) in Steam and start it once from Steam.
2. Download the latest `QuantumLeagueLocal-*.zip` from
   [Releases](../../releases) and unpack it into any writable folder (not Program Files).
3. Run `QLLocal.exe`, choose a map and the rounds, press **Play**.
4. In the game: **Play** → a casual **1v1** or **2v2** match.

Closing the game stops the server. Troubleshooting is in the `README.txt` of the release.

## Experimental LAN play

The source build also has two experimental roles for a first two-player LAN test:

* **Host a LAN match** starts the patched listen-server as a visible, playable game window.
  The host plays in that window; it does not start a second client on the same Steam account.
* **Join a LAN match** starts the normal game client with a local fake backend that advertises
  the host's private IPv4 address. Enter the host PC's LAN/VPN IPv4 address.

Both PCs need the same game build. Start the host first, then join from a second PC on the same
LAN or virtual LAN. Join LAN uses the chosen local display name and Null/IP profile, and does not
auto-start Steam. The normal EAC launcher still runs and may start or require Steam; this is an
experimental attempt, not a verified Steam-free client. Allow the host process through Windows Firewall
for UDP game traffic (default port 7777). This is a prototype path: it has not yet been validated
with two real PCs, and authentication/session behavior may require further work. It is intended
for LAN/VPN testing, not public Internet matchmaking.

## Experimental no-Steam diagnostic

The launcher has a **Probe without Steam (experimental)** mode. Close Steam first. It starts the
client through the normal game/EAC launcher, uses a separate profile at
`%LOCALAPPDATA%\QLLocalSteamlessTest`, and asks Unreal for the Null online subsystem and IP
net driver. It does not edit the installed game files or imitate Steam ownership/authentication.
The game or EAC can still start or require Steam; if that happens, the launcher logs it. This mode
is only a feasibility probe and does not host a playable match.

The **Player name** field sets the display name returned by the local fake backend. It does not
replace the Steam account identity used by any remaining Steam subsystem.

## Customize the bots

```
ue4ss/Mods/QLBot/Scripts/
  bot.lua            the bot logic
  user.example.lua   copy it to user.lua and edit
```

```lua
-- user.lua
local bot = ...
bot.cfg.aimNoise = 2.5                 -- easier bots
bot.weaponWeights.rifle = 0            -- no snipers
bot.hooks.chooseWeapon = function(b, kinds)
    if b.isAI then return "laser" end  -- the 2v2 AI players always take the laser
end
```

Settings, hooks (`onBotTick`, `chooseWeapon`, `onMatchState`), helper functions and the game
objects you can use: [docs/BOT_SCRIPTING.md](docs/BOT_SCRIPTING.md).

## How it works

A fake backend (inside the launcher) answers the game's account and matchmaking requests and
sends it to `127.0.0.1:7777`, where a second, patched copy of the game runs as a listen server.
`qlhost.dll` fixes what a client build can't do as a server (match start, 2v2 with AI players,
characters, map rotation, crashes) and UE4SS runs the Lua bots in it.
Details: [docs/HOW_IT_WORKS.md](docs/HOW_IT_WORKS.md).

## Build from source

| part | language | builds with |
|---|---|---|
| `launcher/` | C# 5 (.NET Framework 4.x, WinForms) | `csc.exe` that ships with Windows |
| `qlhost/` | C | Visual Studio Build Tools (C++ workload) |
| `mod/QLBot/` | Lua 5.4 (UE4SS) | — |

1. Unpack UE4SS v3.0.1 into `third_party/ue4ss` ([third_party/README.md](third_party/README.md)).
2. `powershell -ExecutionPolicy Bypass -File build.ps1 -Version 1.0.0`
3. The release is in `release/QuantumLeagueLocal/` and `release/QuantumLeagueLocal-1.0.0.zip`.

For bot development you don't need to build anything: edit the Lua files in an unpacked release.

## Repository layout

```
launcher/   QLLocal.exe: UI, backend, finding the game, server exe, starting server + client
qlhost/     qlhost.dll: in-memory fixes for the server process
mod/QLBot/  the bots (UE4SS Lua mod)
data/       catalog.json (store items), match.ini, UE4SS settings, release README.txt
docs/       BOT_SCRIPTING.md, HOW_IT_WORKS.md
build.ps1   builds everything into release/
```

## License

MIT for the code in this repository (see [LICENSE](LICENSE)). UE4SS is MIT-licensed by its
authors. Quantum League and all of its content belong to their respective owners.
