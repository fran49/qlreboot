# Scripting the bots

The bots are a Lua mod for [UE4SS](https://github.com/UE4SS-RE/RE-UE4SS) that runs inside the
local server process. Everything they do is plain Lua you can read and change:

```
ue4ss/Mods/QLBot/Scripts/
  main.lua           loader: calls bot.tick() every frame on the game thread, hot-reloads
  bot.lua            the bot logic (aiming, shooting, weapons, movement, cover, match flow)
  user.example.lua   a commented template for your own changes
  user.lua           YOUR changes (create it from the template; never overwritten by updates)
```

**Hot reload:** `main.lua` checks `bot.lua` and `user.lua` once a second. Save a file and the new
version is used from the next frame, also in the middle of a match. A syntax error is reported in
`ue4ss/UE4SS.log` and the previous version keeps running.

**Logs:** everything a script prints with `bot.util.log(...)` goes to `ue4ss/UE4SS.log` (lines
starting with `[QLBot]`). Set `bot.cfg.debug = true` for the bots' own detailed log: their status
every 3 s, why a bot didn't shoot, what blocks its view, the weapon chosen each loop.

## user.lua

`user.lua` is loaded right after `bot.lua` and gets the bot module as its argument:

```lua
local bot = ...
bot.cfg.aimNoise = 2.0               -- easier bots
bot.weaponWeights.shotgun = 0        -- no shotguns
bot.hooks.onMatchState = function(old, new) bot.util.log("state %s -> %s", tostring(old), new) end
```

Because the module is rebuilt from `bot.lua` on every reload, `user.lua` is applied again each
time, so keep all your changes there instead of editing `bot.lua` (which is replaced when you
update the launcher).

## Settings: `bot.cfg`

| key | default | meaning |
|---|---|---|
| `debug` | `false` | detailed log in `ue4ss/UE4SS.log` |
| `turnSpeed` | `480` | max turn rate, degrees per second |
| `aimEase` | `13` | aim easing (1/s): fast at first, slowing down near the target |
| `aimNoise` | `0.7` | random aim error in degrees (drifts smoothly) |
| `reaction` | `0.15` | seconds before the first shot at a newly seen target (the bot turns meanwhile) |
| `strafeSwitch` | `2.2` | average seconds between strafe direction changes |
| `moveInertia` | `5` | how fast the movement direction follows the wanted one (1/s) |
| `jumpChance` | `0.04` | jumps per second, only while dodging in a fight |
| `pointChance` | `0.5` | share of loops a bot goes for the capture point instead of hunting |
| `coverHealth` | `0.25` | below this share of health a bot may go to cover |
| `coverChance` | `0.2` | ...with this probability |
| `coverCooldown` | `6` | ...at most once per this many seconds |
| `coverHold` | `2.5` | seconds behind cover (+1.5 s while reloading) |
| `nextMatchDelay` | `5` | seconds on the results screen before the next match starts |

Difficulty presets you can paste into `user.lua`:

```lua
-- easy
bot.cfg.aimNoise, bot.cfg.reaction, bot.cfg.turnSpeed = 3.0, 0.5, 220
-- hard
bot.cfg.aimNoise, bot.cfg.reaction, bot.cfg.turnSpeed = 0.3, 0.08, 720
```

## Weapons: `bot.profile` and `bot.weaponWeights`

Weapon kinds: `pistol`, `rifle` (the sniper), `smg`, `gl` (grenade launcher), `shotgun`, `laser`.
Every loop spawns a new character, which picks a primary weapon at random using
`bot.weaponWeights` (`0` = never). The pistol is the secondary weapon: a bot switches to it when its
primary is empty (or a grenade launcher / sniper is reloading) with an enemy close.

`bot.profile[kind]`:

| field | meaning |
|---|---|
| `keep` | preferred distance to the target, cm |
| `range` | max distance to open fire, cm |
| `burst` | automatic weapons: seconds of fire before a short pause (`0` = keep firing) |
| `ads` | scope in before shooting (the sniper) |
| `feet` | aim at the feet and solve the ballistic arc (the grenade launcher) |
| `wideAim` | larger aim tolerance (the shotgun; it also aims at the chest) |
| `track` | hold the trigger and track the target without aim noise (the laser beam) |

Projectiles are led by the target's velocity using the weapon's `MuzzleSpeed` (m/s) and
`GravityScale`.

## Hooks: `bot.hooks`

All hooks are optional. Errors inside them are logged and don't stop the bots.

### `onBotTick(b) -> skip`
Called every frame for every bot, **before** the built-in logic. Return `true` to skip the built-in
logic for this frame (you then control the bot completely).

`b` fields:

| field | |
|---|---|
| `name` | `"host"` for the server's own player, the controller name for an AI player |
| `controller` | the bot's controller (`FluxPlayerController` or `FluxAIController`) |
| `pawn` | its character (`TimeWatchCharacter`), may be invalid between loops: check `bot.util.valid(b.pawn)` |
| `isAI` | `true` for the 2v2 AI players (they aim through a focal point, not a control rotation) |
| `state` | a table of your own for this bot, kept between frames |
| `dt` | seconds since the last frame |

### `chooseWeapon(b, kinds) -> kind`
A new character picks its primary weapon. `kinds` lists the available kinds. Return one of them, or
`nil` for the weighted random choice. `b` has `name`, `pawn`, `isAI`, `state`.

### `onMatchState(old, new)`
The match state changed. States (`EFluxCapacitorStates`): `0` WAITING_DATA, `1` CHAR_SELECTION,
`2` PRE_MATCH, `3` START, `4` FORWARD (a loop is running), `5` REVERSE, `6` CURLING (rewind before
overtime), `7` PREPARE_LOOP, `8` LASTLOOP_REVIEW, `9` GAME_ENDED, `10` RESTART, `11` AFTER_CURL.

## Helpers: `bot.util`

| function | |
|---|---|
| `log(fmt, ...)` | write a `[QLBot]` line to `ue4ss/UE4SS.log` |
| `valid(obj)` | the UObject exists and is valid |
| `lookAt(from, to)` | `yaw, pitch, distance` from one point to another (degrees, cm) |
| `angNorm(a)` | an angle normalized to -180..180 |
| `setAim(controller, isAI, eye, pitch, yaw)` | look in that direction right now |
| `turnTo(controller, isAI, eye, yaw, pitch, dt)` | turn toward it with the bots' easing and turn rate |
| `lineClear(ctx, a, b, ignore)` | nothing (level geometry) between points `a` and `b`; `ignore` = a list of actors |
| `scoreArea()` | location of the capture point, or `nil` |
| `enemies(pawn)` | the living enemy characters of that pawn (players and clones) |

Points and vectors are tables `{ X = .., Y = .., Z = .. }` in cm.

## The game objects

Through UE4SS you can call the game's own functions and read its properties (see the
[UE4SS Lua API](https://docs.ue4ss.com/lua-api.html)). The ones the bots use:

| object | what |
|---|---|
| character | `K2_GetActorLocation()`, `GetCameraLocation()` (eyes), `GetVelocity()`, `GetTeamId()`, `IsDead()`, `GetHealth()` (0..1), `GetCurrentWeapon()`, `SelectWeaponSlot(slot, true)`, `AddMovementInput(dir, 1.0, true)`, `Jump()`, `Reload()`; property `LocomotionFlags` (bit 2 = sprinting), `ExtraFlags` (bit 1 = scoped in) |
| weapon | `TriggerPressed()`, `TriggerReleased()`, `CanFire()`; properties `CurrentAmmo`, `ClipSize`, `IsReloading`, `WeaponType` (1 pistol, 2 rifle, 3 smg, 4 gl, 5 shotgun, 6 laser), `MuzzleSpeed`, `GravityScale`, `FiringModes` |
| player controller (`"host"`) | `GetControlRotation()`, `SetControlRotation({Pitch, Yaw, Roll})` |
| AI controller | `GetControlRotation()`, `K2_SetFocalPoint(point)` |
| game state | `FindFirstOf("TimeWatchGameState")`, property `CurrentState` |

Weapon slots: `pawn.InventoryComponent.EquipmentSlots[i].Equipment` (1-based in Lua; slot index for
`SelectWeaponSlot` is `i - 1`). Slot 0 is the pistol.

Movement goes through `AddMovementInput(direction, 1.0, true)` (the `true` forces it past the
input-ignore flags the host's own player has); call it every frame you want to move.

## Example: a long-range sniper and a status report

```lua
local bot = ...
local U = bot.util

-- the server's own bot always takes the sniper and fights from far away
bot.hooks.chooseWeapon = function(b, kinds)
    if b.name == "host" then return "rifle" end
end
bot.profile.rifle.keep = 4000      -- preferred distance (it backs off below 40% of this)
bot.profile.rifle.range = 15000

-- every 5 seconds, log each bot's health and distance to the nearest enemy
bot.hooks.onBotTick = function(b)
    if not U.valid(b.pawn) then return false end
    b.state.t = (b.state.t or 0) + b.dt
    if b.state.t < 5 then return false end
    b.state.t = 0
    local me, best = b.pawn:K2_GetActorLocation(), nil
    for _, e in ipairs(U.enemies(b.pawn)) do
        local _, _, d = U.lookAt(me, e:K2_GetActorLocation())
        if not best or d < best then best = d end
    end
    U.log("%s: health %.0f%%, nearest enemy %s cm", b.name, b.pawn:GetHealth() * 100,
          best and string.format("%.0f", best) or "-")
    return false   -- false: the built-in logic still drives the bot
end
```
