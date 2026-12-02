# How it works

Quantum League (internal name *TimeWatch*, Unreal Engine 4.24) needs two online services that are
gone: a backend (accounts, inventory, matchmaking) and dedicated game servers. This project
replaces both on your PC, without touching the game client you play with.

```
 QLLocal.exe ─┬─ backend (HTTP, 127.0.0.1:8080) <──── your game client (Launch_Game.exe -BackendURL=...)
              │                                         │  matchmaking says: server = 127.0.0.1:7777
              └─ starts the server ─────────────────────┘
                 TimeWatchHost-Win64-Shipping.exe  (a patched copy of the game exe, listen server)
                   + qlhost.dll   server-side fixes (C)
                   + UE4SS.dll    Lua runtime -> the QLBot mod (bots)
```

## 1. Backend (launcher/Backend.cs)

The game talks to its backend over plain HTTP POST + JSON at the URL given by `-BackendURL=`, so
no certificates or hosts-file tricks are needed. The launcher answers the endpoints the client uses:
`login-steam`, `player-profile`, `player-inventory` (everything unlocked, built from
`data/catalog.json` — SKUs taken from the game's pak), `registry-set` (tutorial progress, kept in
`player_save.json`; without it the client sends you back to the tutorial),
`player-onboardingrewards`, `matchmaking-start/-poll` (always "found": `127.0.0.1:7777`),
`gamesession-*`, news and leaderboards (empty). `matchmaking-start` also writes the chosen queue
("Single" = 1v1, "Party2v2" = 2v2) to `ql_queue.txt` for the server.

Notes: enums in the JSON are numbers; an empty character list crashes the character select; the
GameLift session ARN must have the real shape (the client reads its 4th `:`-field unchecked).

## 2. The server process

The server is a second instance of the game running as a *listen server* on
`/Game/MainMenu/ServerLobby`, with its own profile (`-UserDir=%LOCALAPPDATA%\TimeWatchHost\`) so it
never touches your settings. It uses Steam too (a different query port) — the client and the server
run under the same Steam account.

It is a **copy** of the game exe (`TimeWatchHost-Win64-Shipping.exe`) with 4 small patches made by
the launcher (`launcher/Game.cs`, all in `AServerLobbyGameMode`): the lobby must not start a match
with an empty descriptor on `BeginPlay`; the "enough players joined" check (compiled out of client
builds) becomes `ConnectionCount >= 2`, and then calls `StartQuickMatch`. The original exe is never
modified — your client keeps running under EasyAntiCheat. The server runs without EAC.

## 3. qlhost.dll (qlhost/qlhost.c)

Injected into the server right after it starts (`LoadLibrary` via `CreateRemoteThread`). It patches
code in memory; every patch first checks the original bytes and is skipped (and logged to
`%LOCALAPPDATA%\TimeWatchHost\qlhost.log`) if they don't match.

* **Match start**: delays the lobby's start of a match by 3 s (starting in the same frame the
  player joins made the client crash), reads `match.ini` and `ql_queue.txt`, picks the level
  (random without repeating the last one, or by name) and starts it through the game's "expo"
  settings path, overriding the level's points / loop length / clone count. The level's own
  defaults are restored 2 s after the arena loaded (the arena reads them after the travel).
  `PlayerCountPerTeam` of the level is forced to 1 during the travel (Museum Day ships with 2, which
  put both humans in one team).
* **2v2 with bots**: the game's own AI players (`FluxAIController`) fill the 2 free slots:
  the AI count is set to 2, team / slot ids are assigned so each team gets one, the game state's
  `PlayerCountPerTeam` becomes 2, the game mode's ready-controller count and the per-state
  "confirmed" counters (WAITING_DATA, CHAR_SELECTION, CURLING) are completed for the AI, which can't
  confirm anything themselves.
* **Characters**: the client and the server share one Steam id, so the game applied every
  customization to both players; the validation is made per player, also allowed on a listen server
  (normally dedicated-only), and the server builds each player's customization from that player's
  own pick (not from the server's local preferences). The bots get random distinct characters each
  match — only from the 6 that have passive-ability data (no Hel / Axel, the 2v2 HUD crashes on them).
* **End of match**: the request for the match result (needs the real server backend) is skipped —
  it crashed the server. The missions telemetry map is disabled: it kept freed player states across
  seamless travels and crashed the 4th match in a row.
* **Comfort**: silences message boxes (EAC's "failed to initialize"), hides and mutes the server
  window, ends the server when the client is gone.

## 4. The bots (mod/QLBot, UE4SS)

[UE4SS](https://github.com/UE4SS-RE/RE-UE4SS) is injected into the server only (not as the usual
`dwmapi.dll` proxy, which would also load into the EAC-protected client). `main.lua` runs
`bot.tick()` on the game thread every frame and hot-reloads `bot.lua` / `user.lua`.

The bots control the server's own player and, in 2v2, the two AI players: line of sight with
`LineTraceSingle`, target selection, eased aiming with leading (ballistic arc for grenades),
per-weapon fire rhythm (`FiringModes`, `FireRate`, cooking, the sniper's scope via the `ExtraFlags`
Focusing bit), weapon choice per loop through `SelectWeaponSlot`, sprint through the
`LocomotionFlags` Sprinting bit, routes to the capture point or hunting via a random waypoint,
whisker-trace obstacle avoidance, cover from traces. After a match ends they `servertravel` everyone
back to the lobby (seamless, so the client follows) and `qlhost.dll` starts the next match.
See [BOT_SCRIPTING.md](BOT_SCRIPTING.md).

## Known limitations

* The client and the server must run under the same Windows user and Steam account.
* Pick your character in the main menu; a pick on the in-match character select screen isn't
  applied.
* Rarely the server dies during its first seconds (heap corruption, cause unknown); the launcher
  restarts it automatically (up to 3 times).
* The patch offsets are for the final Steam build of the game. If it ever changes, the launcher
  refuses to create the server exe ("unexpected game version") instead of breaking it.
