-- user.lua: your own changes to the bots.
--
-- Copy this file to user.lua (same folder) and edit it. It is loaded right after bot.lua,
-- gets the bot module as its argument, and is reloaded whenever you save it - also in the
-- middle of a match. Updates of the launcher never overwrite user.lua.
-- Errors are written to ue4ss\UE4SS.log ("user.lua error: ...").
-- Full reference: docs/BOT_SCRIPTING.md
local bot = ...

-- 1. Settings ---------------------------------------------------------------------
-- Every value of bot.cfg, bot.profile and bot.weaponWeights can be changed here.

-- bot.cfg.debug = true            -- verbose log: why a bot didn't shoot, its target, weapon state
-- bot.cfg.aimNoise = 2.0          -- easier bots: more aim error (degrees)
-- bot.cfg.reaction = 0.4          -- easier bots: slower first shot (seconds)
-- bot.cfg.turnSpeed = 300         -- easier bots: slower turning (degrees per second)
-- bot.cfg.coverChance = 0.5       -- more careful bots
-- bot.cfg.pointChance = 0.8       -- bots go for the capture point more often

-- bot.weaponWeights.shotgun = 0   -- never pick the shotgun
-- bot.weaponWeights.rifle = 5     -- snipers everywhere

-- bot.profile.smg.keep = 600      -- SMG bots fight from closer
-- bot.profile.laser.range = 12000 -- laser bots open fire from farther away

-- 2. Hooks -------------------------------------------------------------------------

-- Pick the primary weapon yourself (return nil to keep the weighted random choice).
-- bot.hooks.chooseWeapon = function(b, kinds)
--     if b.isAI then return "laser" end   -- the AI players always take the laser
--     return nil
-- end

-- Be told about match state changes (see the list in bot.lua).
-- bot.hooks.onMatchState = function(old, new)
--     bot.util.log("match state %s -> %s", tostring(old), tostring(new))
-- end

-- Run your own logic every tick, before the built-in one. Return true to take over the
-- bot completely for this tick. b.state is a table of your own for this bot.
-- Example: a bot that only stands still and turns toward the capture point.
-- bot.hooks.onBotTick = function(b)
--     if b.name ~= "host" or not bot.util.valid(b.pawn) then return false end
--     local goal = bot.util.scoreArea()
--     if not goal then return false end
--     local eye = b.pawn:GetCameraLocation()
--     local yaw, pitch = bot.util.lookAt(eye, goal)
--     bot.util.turnTo(b.controller, b.isAI, eye, yaw, 0, b.dt)
--     return true
-- end
