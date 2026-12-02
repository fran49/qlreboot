-- QLBot: the bots of the Quantum League local server.
--
-- Drives the host's own player (the listen server's local character) and, in 2v2, the two
-- AI players that qlhost.dll adds. main.lua runs M.tick() on the game thread and reloads
-- this file whenever it changes, so you can tune the bots while a match is running.
--
-- Your own changes: put them in user.lua next to this file (it's loaded after bot.lua and
-- gets this module as its argument). It survives updates of bot.lua. See
-- docs/BOT_SCRIPTING.md for the settings, the hooks and the helper functions.
local M = {}

-- Settings -------------------------------------------------------------------------
M.cfg = {
    debug          = false, -- verbose log (ue4ss\UE4SS.log): status every 3 s, why a bot didn't shoot, ...
    -- aiming
    turnSpeed      = 480,   -- max degrees per second a bot can turn
    aimEase        = 13,    -- aim easing (1/s): fast at first, slowing down near the target
    aimNoise       = 0.7,   -- random aim error, degrees (drifts smoothly)
    reaction       = 0.15,  -- seconds before the first shot at a newly seen target (it turns meanwhile)
    -- movement
    strafeSwitch   = 2.2,   -- average seconds between strafe direction changes
    moveInertia    = 5,     -- movement direction blending (1/s): no instant reversals
    jumpChance     = 0.04,  -- jumps per second, only while dodging in a fight
    pointChance    = 0.5,   -- share of loops a bot goes for the capture point (the rest: hunting)
    -- cover
    coverHealth    = 0.25,  -- go to cover below this share of health...
    coverChance    = 0.2,   -- ...and only sometimes: running away usually means dying
    coverCooldown  = 6,     -- ...at most this often (s)
    coverHold      = 2.5,   -- seconds behind cover (longer while reloading)
    -- match flow
    nextMatchDelay = 5,     -- seconds on the results screen before the next match starts
}
local cfg = M.cfg

-- Per weapon kind: preferred distance and max firing range (cm), how long an automatic
-- weapon holds the trigger before a short pause (0 = no pause), and special handling.
M.profile = {
    pistol  = { keep = 1300, range = 6500,  burst = 0 },
    rifle   = { keep = 2600, range = 12000, burst = 0, ads = true },     -- sniper: scope in, then shoot
    smg     = { keep = 1000, range = 4500,  burst = 1.4 },
    gl      = { keep = 1500, range = 4500,  burst = 0, feet = true },    -- grenades: at the feet, on an arc
    shotgun = { keep = 450,  range = 1500,  burst = 0, wideAim = 2.5 },  -- aims at the chest
    laser   = { keep = 2000, range = 9000,  burst = 0, track = true },   -- a beam: held on the target
}

-- Primary weapon choice: every loop spawns a new character, which picks one at random
-- with these weights (0 = never). The pistol is always the secondary weapon.
M.weaponWeights = { smg = 4, rifle = 1.5, laser = 1.5, shotgun = 1.2, gl = 1.2 }

-- Hooks for user.lua (all optional; errors in them are logged, not fatal):
--   onBotTick(bot)          every tick for every bot, before the built-in logic; return true
--                           to skip the built-in logic for this tick (full manual control)
--   chooseWeapon(bot, kinds) a new character picks its primary weapon: return one of
--                           `kinds` ("smg", "rifle", ...) or nil for the weighted random pick
--   onMatchState(old, new)  the match state changed (EFluxCapacitorStates: 0 WAITING_DATA,
--                           1 CHAR_SELECTION, 2 PRE_MATCH, 3 START, 4 FORWARD, 5 REVERSE,
--                           6 CURLING, 7 PREPARE_LOOP, 8 LASTLOOP_REVIEW, 9 GAME_ENDED, 10 RESTART)
-- `bot` = { name, controller, pawn, isAI, state (this bot's own table, keep your data in it), dt }
M.hooks = {}

local function log(fmt, ...) print(string.format("[QLBot] " .. fmt .. "\n", ...)) end
local function dlog(...) if cfg.debug then log(...) end end

-- per-bot state, keyed by controller name
local states = {}
local function newState()
    return { t = 0, firing = false, burstT = 0, strafe = 1, strafeT = 0, target = nil, targetT = 0, logT = 0,
             noiseY = 0, noiseP = 0, noiseT = 0 }
end
local st -- state of the bot being updated

local function valid(o) return o ~= nil and o:IsValid() end

local function localPC()
    for _, pc in ipairs(FindAllOf("FluxPlayerController") or {}) do
        if valid(pc) and pc:IsLocalController() then return pc end
    end
end

local function angNorm(a) a = a % 360; if a > 180 then a = a - 360 end; return a end

-- yaw, pitch (degrees) and distance from one point to another
local function lookAt(from, to)
    local dx, dy, dz = to.X - from.X, to.Y - from.Y, to.Z - from.Z
    local yaw = math.deg(math.atan(dy, dx))
    local pitch = math.deg(math.atan(dz, math.sqrt(dx * dx + dy * dy)))
    return yaw, pitch, math.sqrt(dx * dx + dy * dy + dz * dz)
end

-- Fire through the weapon itself (the character-level OnStartFire was ignored).
local function setFire(me, on)
    if on == st.firing then return end
    st.firing = on
    local w = me:GetCurrentWeapon()
    if valid(w) then
        if on then w:TriggerPressed() else w:TriggerReleased() end
    end
end

-- Aim: a player controller keeps the rotation we set; an AI controller rewrites its
-- control rotation every tick (from its focus or the pawn), so steer it via the focus.
local function setAim(pc, isAI, eye, pitch, yaw)
    if isAI then
        local p, y = math.rad(pitch), math.rad(yaw)
        local d = 2000
        pc:K2_SetFocalPoint({ X = eye.X + math.cos(p) * math.cos(y) * d, Y = eye.Y + math.cos(p) * math.sin(y) * d,
                              Z = eye.Z + math.sin(p) * d })
    else
        pc:SetControlRotation({ Pitch = pitch, Yaw = yaw, Roll = 0 })
    end
end

local charClass
local function botControllers()
    local list = {}
    local pc = localPC()
    if pc then list[#list + 1] = { pc = pc, isAI = false } end
    for _, ai in ipairs(FindAllOf("FluxAIController") or {}) do
        if valid(ai) then list[#list + 1] = { pc = ai, isAI = true } end
    end
    return list
end

local driveBot
local makePlan

local function callHook(name, ...)
    local h = M.hooks[name]
    if not h then return nil end
    local ok, r = pcall(h, ...)
    if not ok then
        M.hookErrors = (M.hookErrors or 0) + 1
        if M.hookErrors < 20 or M.hookErrors % 500 == 0 then log("user hook %s: %s", name, tostring(r)) end
        return nil
    end
    return r
end

-- 2v2 fallback: if a match state that the AI players can't confirm is still stuck after
-- this long, force the next one (qlhost.dll normally confirms them for the AI).
local stuckLimits = { [0] = { 30, 1 }, [2] = { 120, 3 } }  -- state -> { seconds, next state }
local stuckState, stuckT2 = nil, 0
local function unstickAI(dt)
    local gs = FindFirstOf("TimeWatchGameState")
    if not valid(gs) or not valid(FindFirstOf("FluxAIController")) and gs.CurrentState ~= 0 then stuckState = nil; return end
    local state = gs.CurrentState
    if state ~= stuckState then stuckState, stuckT2 = state, 0 end
    local lim = stuckLimits[state]
    if not lim then return end
    stuckT2 = stuckT2 + dt
    if stuckT2 > lim[1] then
        stuckT2 = -20
        log("stuck in match state %d -> forcing %d", state, lim[2])
        gs:AuthoritySetFluxState(lim[2])
    end
end

-- After the match ends (state 9 = GAME_ENDED) take everyone back to the lobby with a
-- seamless server travel; qlhost.dll then starts the next match (another random map).
local endedT = 0
local function nextMatch(dt)
    local gs = FindFirstOf("TimeWatchGameState")
    if not valid(gs) or gs.CurrentState ~= 9 then endedT = 0; return end
    endedT = endedT + dt
    if endedT < cfg.nextMatchDelay then return end
    endedT = -60
    local remote = false
    for _, pc in ipairs(FindAllOf("FluxPlayerController") or {}) do
        if valid(pc) and not pc:IsLocalController() then remote = true end
    end
    if not remote then return end
    local pc = localPC()
    log("match over -> servertravel to the lobby for the next match")
    -- seamless, so the client travels along instead of being dropped to its menu
    local gm = FindFirstOf("GameModeBase")
    if valid(gm) then pcall(function() gm.bUseSeamlessTravel = true end) end
    local ksl = StaticFindObject("/Script/Engine.Default__KismetSystemLibrary")
    ksl:ExecuteConsoleCommand(pc, "servertravel /Game/MainMenu/ServerLobby", pc)
end

local lastMatchState
local function watchMatchState()
    local gs = FindFirstOf("TimeWatchGameState")
    local state = valid(gs) and gs.CurrentState or nil
    if state ~= lastMatchState then
        local old = lastMatchState
        lastMatchState = state
        if state then callHook("onMatchState", old, state) end
    end
end

function M.tick(dt)
    pcall(watchMatchState)
    local okn, errn = pcall(nextMatch, dt)
    if not okn then log("nextMatch: %s", tostring(errn)) end
    local okz, errz = pcall(unstickAI, dt)
    if not okz then log("unstickAI: %s", tostring(errz)) end
    charClass = charClass or StaticFindObject("/Script/TimeWatch.TimeWatchCharacter")
    for _, b in ipairs(botControllers()) do
        local key = b.pc:GetFName():ToString()
        st = states[key]
        if not st then st = newState(); st.name = b.isAI and key or "host"; states[key] = st end
        st.t = st.t + dt
        st.dt = dt
        local skip = false
        if M.hooks.onBotTick then
            st.user = st.user or {}
            skip = callHook("onBotTick", { name = st.name, controller = b.pc, pawn = b.pc.Pawn, isAI = b.isAI,
                                           state = st.user, dt = dt }) == true
        end
        if not skip then
            local ok, err = pcall(driveBot, b.pc, b.isAI, dt)
            if not ok then
                st.errors = (st.errors or 0) + 1
                if st.errors < 10 or st.errors % 500 == 0 then log("%s: %s", st.name, tostring(err)) end
            end
        end
    end
end

-- Combat ---------------------------------------------------------------------------
local WEAPON_KIND = { [1] = "pistol", [2] = "rifle", [3] = "smg", [4] = "gl", [5] = "shotgun", [6] = "laser" }
local PROFILE = M.profile

local ksl
local NO_COLOR = { R = 0, G = 0, B = 0, A = 0 }
-- true when nothing (visibility channel) is between a and b
local function lineClear(ctx, a, b, ignore, why)
    ksl = ksl or StaticFindObject("/Script/Engine.Default__KismetSystemLibrary")
    local hit = {}
    local ok, blocked = pcall(function()
        return ksl:LineTraceSingle(ctx, a, b, 0, false, ignore, 0, hit, true, NO_COLOR, NO_COLOR, 0)
    end)
    if ok and blocked and why and (st.blockLogs or 0) < 6 then   -- diagnostics: what blocks the view
        st.blockLogs = (st.blockLogs or 0) + 1
        pcall(function()
            local act = hit.Actor:Get()
            dlog("%s: %s blocked by %s at %.0f cm", st.name, why, valid(act) and act:GetFName():ToString() or "?",
                hit.Distance or -1)
        end)
    end
    return ok and not blocked
end

local function dist3(a, b)
    local dx, dy, dz = a.X - b.X, a.Y - b.Y, a.Z - b.Z
    return math.sqrt(dx * dx + dy * dy + dz * dz)
end

-- Nearest enemy, preferring ones in sight (and the live player over clones a little).
-- Sight is re-checked every 0.25 s; returns target, visible.
local function pickTarget(me, myTeam, eye)
    st.losT = (st.losT or 0) - (st.dt or 0)
    local cands = {}
    for _, ch in ipairs(FindAllOf("TimeWatchCharacter") or {}) do
        if valid(ch) and ch ~= me then
            local ok, enemy = pcall(function()
                return ch:GetTeamId() ~= myTeam and not ch:IsDead() and not ch:IsRespawning() and not ch.bHidden
            end)
            if ok and enemy then
                local d = dist3(ch:K2_GetActorLocation(), eye)
                local okp, isPlayer = pcall(function() return ch:IsPlayer() end)
                if okp and isPlayer then d = d * 0.6 end
                cands[#cands + 1] = { ch = ch, d = d }
            end
        end
    end
    if #cands == 0 then return nil, false end
    table.sort(cands, function(a, b) return a.d < b.d end)
    if st.losT <= 0 or not st.losCache then
        st.losT = 0.15
        st.losCache = {}
        for i = 1, math.min(6, #cands) do
            local ch = cands[i].ch
            -- characters never block the view (at a loop start all of a player's clones stand
            -- in the same spot, so the trace started inside one); only the level does
            local ign = {}
            for _, c in ipairs(cands) do
                ign[#ign + 1] = c.ch
                pcall(function() local w = c.ch:GetCurrentWeapon(); if valid(w) then ign[#ign + 1] = w end end)
            end
            ign[#ign + 1] = me
            pcall(function() local w = me:GetCurrentWeapon(); if valid(w) then ign[#ign + 1] = w end end)
            for _, c in ipairs(FindAllOf("TimeWatchCharacter") or {}) do
                if valid(c) and c:GetTeamId() == myTeam then ign[#ign + 1] = c end
            end
            st.losCache[ch:GetAddress()] = lineClear(me, eye, ch:GetCameraLocation(), ign, "sight")
        end
    end
    -- keep the current target while it's in sight, unless another one is much closer
    local first
    for _, c in ipairs(cands) do
        if st.losCache[c.ch:GetAddress()] then first = first or c end
    end
    if first and st.target and st.target ~= first.ch then
        for _, c in ipairs(cands) do
            if c.ch == st.target and st.losCache[c.ch:GetAddress()] and first.d > c.d * 0.5 then return c.ch, true end
        end
    end
    if first then return first.ch, true end
    return cands[1].ch, false
end

-- Weapon slots: EquipmentSlots[i].Equipment, selected with SelectWeaponSlot(i - 1).
local function weaponSlots(me)
    local list = {}
    pcall(function()
        local slots = me.InventoryComponent.EquipmentSlots
        for i = 1, #slots do
            local eq = slots[i].Equipment
            if valid(eq) then
                local okT, wt = pcall(function() return eq.WeaponType end)
                list[#list + 1] = { slot = i - 1, w = eq, kind = okT and WEAPON_KIND[wt] or "?" }
            end
        end
    end)
    return list
end

local function weaponKind(w)
    local ok, wt = pcall(function() return w.WeaponType end)
    return ok and WEAPON_KIND[wt] or "pistol"
end

local function selectSlot(me, slot, why)
    local ok, err = pcall(function() me:SelectWeaponSlot(slot, true) end)
    dlog("%s: weapon slot %d (%s)%s", st.name, slot, why, ok and "" or (" failed: " .. tostring(err)))
end

-- A new character (every loop spawns a new one): pick a random primary weapon.
local function chooseWeapon(me)
    local slots = weaponSlots(me)
    if not st.slotsLogged then
        st.slotsLogged = true
        local parts = {}
        for _, s in ipairs(slots) do parts[#parts + 1] = string.format("%d=%s(%s)", s.slot, s.kind, s.w:GetFName():ToString()) end
        local okS, sec = pcall(function() return me.SecondaryWeaponSlotIndex end)
        dlog("%s: weapon slots %s; secondary=%s", st.name, table.concat(parts, " "), tostring(okS and sec))
    end
    -- weighted: the SMG is the all-rounder; the others less often and not twice in a row
    local WEIGHT = M.weaponWeights
    -- user hook: pick the weapon yourself
    if M.hooks.chooseWeapon then
        local kinds = {}
        for _, s in ipairs(slots) do if s.kind ~= "?" then kinds[#kinds + 1] = s.kind end end
        local want = callHook("chooseWeapon", { name = st.name, pawn = me, isAI = st.name ~= "host", state = st.user or {} }, kinds)
        for _, s in ipairs(slots) do
            if want and s.kind == want then
                st.lastKind, st.primarySlot = s.kind, s.slot
                for _, p in ipairs(slots) do if p.kind == "pistol" then st.pistolSlot = p.slot end end
                selectSlot(me, s.slot, "primary " .. s.kind .. " (user)")
                return
            end
        end
    end
    local prim, total = {}, 0
    for _, s in ipairs(slots) do
        local wgt = WEIGHT[s.kind]
        if wgt and wgt > 0 and (s.kind ~= st.lastKind or s.kind == "smg") then
            prim[#prim + 1] = { s = s, w = wgt }; total = total + wgt
        end
    end
    if #prim == 0 then return end
    local r, s = math.random() * total, prim[#prim].s
    for _, e in ipairs(prim) do
        r = r - e.w
        if r <= 0 then s = e.s; break end
    end
    st.lastKind, st.primarySlot, st.pistolSlot = s.kind, s.slot, nil
    for _, p in ipairs(slots) do if p.kind == "pistol" then st.pistolSlot = p.slot end end
    selectSlot(me, s.slot, "primary " .. s.kind)
end

-- Fire mode of the current weapon: automatic?, seconds between shots.
local modeLogged = {}
local function fireMode(w, kind)
    local auto, interval, cookMin, cookMax = false, 0.35, nil, nil
    pcall(function()
        local m = w.FiringModes[w.CurrentFiringMode + 1]
        auto = m.AutoFire
        if m.bCanCookProjectiles then cookMin, cookMax = m.MinCookTime, m.MaxCookTime end
    end)
    pcall(function()
        local r = w.FireRate
        if r > 30 then interval = 60 / r elseif r > 0 then interval = 1 / r end   -- shots per second
    end)
    if kind and not modeLogged[kind] then
        modeLogged[kind] = true
        pcall(function()
            local m = w.FiringModes[w.CurrentFiringMode + 1]
            dlog("weapon %s: auto=%s burst=%d cook=%s %.2f..%.2f FireRate=%.2f ADSAnimTime=%.2f chamber=%.2f",
                kind, tostring(m.AutoFire), m.BurstCount, tostring(m.bCanCookProjectiles), m.MinCookTime,
                m.MaxCookTime, w.FireRate, w.ADSAnimTime or -1, w.ChamberTimeDuration or -1)
        end)
    end
    return auto, interval, cookMin, cookMax
end

-- Trigger: semi-automatic weapons fire once per press, so tap at the weapon's rate (plus a
-- human-like jitter); automatic ones are held, with a short pause after a burst.
local function trigger(me, w, kind, want)
    local now = st.t
    -- a semi-automatic weapon stays locked until the trigger is released; a release sent
    -- while it was reloading gets lost -> release again
    if not st.firing then
        pcall(function() if w.IsLockedBySemiMode then w:TriggerReleased() end end)
    end
    if not want then setFire(me, false); return end
    local auto, interval, cookMin, cookMax = fireMode(w, kind)
    local burst = PROFILE[kind] and PROFILE[kind].burst or 0
    -- a press long enough to fire; weapons that "cook" a shot fire when released after it
    local press = 0.1
    if cookMin then press = math.max(cookMin + 0.05, math.min(cookMax or cookMin, cookMin + 0.3)) end
    if auto then
        if st.firing then
            if burst > 0 and now - st.fireStart > burst * (0.7 + math.random() * 0.6) then
                setFire(me, false); st.nextShot = now + 0.12 + math.random() * 0.2
            end
        elseif now >= (st.nextShot or 0) then
            setFire(me, true); st.fireStart = now
            st.shots = (st.shots or 0) + 1
        end
    else
        if st.firing then
            if now - st.fireStart > press then setFire(me, false) end  -- a short press, not a single frame
        elseif now >= (st.nextShot or 0) and w:CanFire() then
            setFire(me, true); st.fireStart = now
            st.shots = (st.shots or 0) + 1
            st.nextShot = now + math.max(interval, 0.12) + 0.03 + math.random() * 0.15
        end
    end
end

-- A spot near me that the enemy can't see (trace from it to the enemy's eyes is blocked)
-- and that I can reach in a straight line.
local function findCover(me, eye, enemyEye)
    local best, bestD
    for _, r in ipairs({ 350, 650, 950 }) do
        for k = 0, 11 do
            local a = k * math.pi / 6
            local p = { X = eye.X + math.cos(a) * r, Y = eye.Y + math.sin(a) * r, Z = eye.Z }
            if lineClear(me, eye, p, { me }) and not lineClear(me, p, enemyEye, { me }) then
                local d = r + dist3(p, enemyEye) * -0.05   -- near me, a bit away from the enemy
                if not bestD or d < bestD then best, bestD = p, d end
            end
        end
        if best then return best end
    end
    return nil
end

local function setSprint(me, on)
    pcall(function()
        local f = me.LocomotionFlags
        local nf = on and (f | 2) or (f & ~2)
        if nf ~= f then me.LocomotionFlags = nf end
    end)
    st.sprinting = on
end

local function scoreArea()
    local a = FindFirstOf("ScoreAreaVolume")
    if valid(a) then return a:K2_GetActorLocation() end
end

-- Every new character gets a plan: take the point (most of the time) or hunt, and a
-- waypoint off to one side of the straight line, so the routes differ loop to loop.
makePlan = function(me)
    local here = me:K2_GetActorLocation()
    local goal = scoreArea()
    st.plan = (goal and math.random() < cfg.pointChance) and "point" or "hunt"
    st.via = nil
    local to = goal
    if not to then
        local en = FindAllOf("TimeWatchCharacter") or {}
        if #en > 0 then pcall(function() to = en[math.random(#en)]:K2_GetActorLocation() end) end
    end
    if to then
        local dx, dy = to.X - here.X, to.Y - here.Y
        local len = math.max(math.sqrt(dx * dx + dy * dy), 1)
        local side = (math.random() < 0.5 and -1 or 1) * (300 + math.random() * 1100)
        local along = 0.3 + math.random() * 0.4
        st.via = { X = here.X + dx * along - dy / len * side, Y = here.Y + dy * along + dx / len * side, Z = here.Z }
    end
    st.stuckT, st.lastPos = 0, here
    dlog("%s: plan %s, via %s", st.name, st.plan, st.via and string.format("(%.0f,%.0f)", st.via.X, st.via.Y) or "-")
end

local function flatDist(a, b) local dx, dy = a.X - b.X, a.Y - b.Y; return math.sqrt(dx * dx + dy * dy) end

-- Where to walk when there's nothing to shoot: the waypoint first, then the point (or
-- the target when hunting).
local function travelGoal(me, tl)
    local here = me:K2_GetActorLocation()
    if st.via and flatDist(here, st.via) < 250 then st.via = nil end
    if st.via then return st.via end
    if st.plan == "point" then
        local g = scoreArea()
        if g then return g end
    end
    return tl
end

-- Stuck against a wall (moving but not getting anywhere): sidestep via a new waypoint.
local function checkStuck(me, dt)
    local here = me:K2_GetActorLocation()
    st.stuckCheckT = (st.stuckCheckT or 0) + dt
    if st.stuckCheckT < 0.5 then return end
    if st.lastPos and flatDist(here, st.lastPos) < 60 then st.stuckT = (st.stuckT or 0) + st.stuckCheckT else st.stuckT = 0 end
    st.stuckCheckT, st.lastPos = 0, here
    if st.stuckT > 1.0 then
        st.stuckT = 0
        local a = math.random() * 2 * math.pi
        st.via = { X = here.X + math.cos(a) * 500, Y = here.Y + math.sin(a) * 500, Z = here.Z }
        pcall(function() me:Jump() end)
    end
end

-- Obstacle avoidance ("whiskers"): short traces at waist height in a fan around the
-- wanted direction; take the free direction closest to it. Re-checked every 0.2 s.
local FAN = { 0, 25, -25, 50, -50, 80, -80, 115, -115 }
local function freeAhead(me, from, ang, len)
    local p = { X = from.X + math.cos(ang) * len, Y = from.Y + math.sin(ang) * len, Z = from.Z }
    return lineClear(me, from, p, { me })
end
local function steer(me, dx, dy)
    local len = math.sqrt(dx * dx + dy * dy)
    if len < 1 then return 0, 0 end
    local want = math.atan(dy, dx)
    st.steerT = (st.steerT or 0) - (st.dt or 0)
    if st.steerT > 0 and st.steerWant and math.abs(angNorm(math.deg(want - st.steerWant))) < 20 then
        return math.cos(st.steerAng), math.sin(st.steerAng)
    end
    st.steerT, st.steerWant = 0.25, want
    local loc = me:K2_GetActorLocation()          -- capsule centre: about waist height
    -- keep the side we already chose while it's free (no left/right dithering)
    local prev = st.steerOff
    if prev and prev ~= 0 and freeAhead(me, loc, want + math.rad(prev), 220) then
        if freeAhead(me, loc, want, 220) then st.steerOff = 0 end
    else
        st.steerOff = nil
        for _, d in ipairs(FAN) do
            if freeAhead(me, loc, want + math.rad(d), 220) then st.steerOff = d; break end
        end
    end
    st.steerAng = want + math.rad(st.steerOff or 0)
    return math.cos(st.steerAng), math.sin(st.steerAng)
end

-- All movement goes through here: the direction follows the wanted one with some inertia.
local function smoothMove(me, x, y)
    local a = math.min(1, cfg.moveInertia * (st.dt or 0.02))
    st.mx = (st.mx or x) + (x - (st.mx or x)) * a
    st.my = (st.my or y) + (y - (st.my or y)) * a
    local len = math.sqrt(st.mx * st.mx + st.my * st.my)
    if len < 0.05 then return end
    local k = math.min(1, len) / len
    me:AddMovementInput({ X = st.mx * k, Y = st.my * k, Z = 0 }, 1.0, true)
end

local function moveToward(me, from, to, scale)
    local x, y = steer(me, to.X - from.X, to.Y - from.Y)
    if x == 0 and y == 0 then return end
    smoothMove(me, x * scale, y * scale)
end

-- Turn the view toward (yaw, pitch) with easing: quick for big turns, slowing down near
-- the end; never faster than cfg.turnSpeed. Returns the remaining error (deg).
local function turnTo(pc, isAI, eye, yaw, pitch, dt, ease)
    local cur = pc:GetControlRotation()
    local cy, cp = cur.Yaw, angNorm(cur.Pitch)
    local dy, dp = angNorm(yaw - cy), pitch - cp
    local k = math.min(1, (ease or cfg.aimEase) * dt)
    local maxStep = cfg.turnSpeed * dt
    local sy = math.max(-maxStep, math.min(maxStep, dy * k + (dy > 0 and 0.3 or -0.3) * dt * 10))
    local sp = math.max(-maxStep, math.min(maxStep, dp * k))
    if math.abs(sy) > math.abs(dy) then sy = dy end
    setAim(pc, isAI, eye, cp + sp, cy + sy)
    return dy, dp
end

-- Where to aim with this weapon: lead the target by the projectile's flight time and, for
-- weapons with gravity (grenade launcher), solve the launch angle for the arc.
-- MuzzleSpeed (m/s) and GravityScale come from the weapon (AFirearm).
local ballisticLogged = {}
local function ballisticAim(w, kind, eye, target, aimPos)
    local v, gs = 0, 0
    pcall(function() v = w.MuzzleSpeed or 0 end)
    pcall(function() gs = w.GravityScale or 0 end)
    if not ballisticLogged[kind] then
        ballisticLogged[kind] = true
        dlog("weapon %s: MuzzleSpeed=%.0f GravityScale=%.2f", kind, v, gs)
    end
    local vel = { X = 0, Y = 0, Z = 0 }
    pcall(function() vel = target:GetVelocity() end)
    local g = 980 * gs
    v = v * 100                                             -- MuzzleSpeed is in m/s
    if kind == "laser" then v = 0 end                       -- a beam: instant, no lead
    local p = { X = aimPos.X, Y = aimPos.Y, Z = aimPos.Z }
    local yaw, pitch
    for _ = 1, 3 do
        local dx, dy, dz = p.X - eye.X, p.Y - eye.Y, p.Z - eye.Z
        local x = math.max(math.sqrt(dx * dx + dy * dy), 1)
        yaw = math.deg(math.atan(dy, dx))
        local th
        if v > 100 and g > 1 then
            local v2 = v * v
            local disc = v2 * v2 - g * (g * x * x + 2 * dz * v2)
            th = disc >= 0 and math.atan(v2 - math.sqrt(disc), g * x) or math.rad(45)   -- low arc; out of reach: 45
        else
            th = math.atan(dz, x)
        end
        pitch = math.deg(th)
        if v <= 100 then break end                          -- instant (beam): no lead
        local t = x / math.max(v * math.cos(th), 1)
        t = math.min(t, 1.5)
        -- lead horizontally; vertical lead only for flat shots (a jump lands again)
        p = { X = aimPos.X + vel.X * t, Y = aimPos.Y + vel.Y * t, Z = aimPos.Z + (g > 1 and 0 or vel.Z * t * 0.5) }
    end
    return yaw, pitch
end

driveBot = function(pc, isAI, dt)
    local me = pc.Pawn
    if not valid(me) or not me:IsA(charClass) then return end
    if me:IsDead() then setFire(me, false); return end
    st.dt = dt

    -- The host window must never act on the real mouse/keyboard (if it grabs focus
    -- it would fight the bot and steal your input). The bot drives the character
    -- with forced movement input and SetControlRotation, which ignore these flags.
    if st.ignoredPawn ~= me then
        if isAI then
            pcall(function() pc.bSetControlRotationFromPawnOrientation = false end)
            dlog("%s now drives %s", st.name, me:GetFName():ToString())
        else
            pc:SetIgnoreLookInput(true)
            pc:SetIgnoreMoveInput(true)
        end
        st.ignoredPawn = me
        st.mode, st.coverPt, st.onPistol, st.weaponT = "fight", nil, false, st.t
        st.aiming = false
        st.losCache = nil
        chooseWeapon(me)
        makePlan(me)
    end
    -- the selection can be refused while the character is still spawning: retry once
    if st.weaponT and st.t - st.weaponT > 1.5 then
        st.weaponT = nil
        local w = me:GetCurrentWeapon()
        if st.primarySlot and valid(w) and weaponKind(w) == "pistol" then selectSlot(me, st.primarySlot, "retry") end
    end

    local myTeam = me:GetTeamId()
    local eye = me:GetCameraLocation()
    local target, visible = pickTarget(me, myTeam, eye)
    if target ~= st.target then
        local quick = st.target and st.t - (st.seenT or -100) < 0.6
        st.target = target
        st.targetT = st.t - (quick and cfg.reaction * 0.7 or 0)
    end
    if visible then st.seenT = st.t end
    local recentlySeen = target and st.t - (st.seenT or -100) < 0.6

    local w = me:GetCurrentWeapon()
    local kind = valid(w) and weaponKind(w) or "pistol"
    local prof = PROFILE[kind] or PROFILE.pistol
    local hp, maxHp = 1, 1
    pcall(function() hp, maxHp = me:GetHealth(), me:GetMaxHealth() end)
    -- GetHealth() is already a 0..1 share here (GetMaxHealth() is in points)
    local hpShare = (hp and hp <= 1.001) and hp or ((maxHp and maxHp > 0) and hp / maxHp or 1)
    if st.lastHp and hpShare < st.lastHp - 0.01 then st.hurtT = st.t end   -- just took damage
    st.lastHp = hpShare
    if not st.hpLogged then st.hpLogged = true; dlog("%s: GetHealth=%s GetMaxHealth=%s", st.name, tostring(hp), tostring(maxHp)) end

    st.logT = st.logT + dt
    st.ticks = (st.ticks or 0) + 1
    if st.logT > 3 then
        local v = me:GetVelocity()
        local auto, interval = false, 0
        if valid(w) then auto, interval = fireMode(w) end
        dlog("%s team=%d mode=%s weapon=%s auto=%s int=%.2f hp=%.0f%% speed=%.0f sprint=%s/%s target=%s%s",
            st.name, myTeam, st.mode, kind, tostring(auto), interval or 0, hpShare * 100,
            math.sqrt(v.X * v.X + v.Y * v.Y), tostring(st.sprinting),
            tostring(select(2, pcall(function() return me:IsSprinting() end))),
            target and target:GetFName():ToString() or "none", visible and " (visible)" or "")
        st.logT, st.ticks = 0, 0
    end

    if not target then setFire(me, false); setSprint(me, false); return end

    local tl = target:GetCameraLocation()
    local tdist = dist3(eye, tl)

    -- Weapon: an empty primary with the enemy close -> pistol; back to the primary later.
    if valid(w) then
        local okA, ammo = pcall(function() return w.CurrentAmmo end)
        local empty = okA and ammo == 0
        local reloading = select(2, pcall(function() return w.IsReloading end)) == true
        local slowGun = kind == "gl" or kind == "rifle"
        if slowGun and (empty or reloading) and not st.onPistol and st.pistolSlot and visible and tdist < 900
                and st.t - (st.swapT or 0) > 0.8 then
            st.onPistol, st.swapT = true, st.t
            setFire(me, false)
            selectSlot(me, st.pistolSlot, kind .. " reloading, enemy close")
        elseif empty and not reloading then
            if not st.onPistol and st.pistolSlot and visible and tdist < prof.range and st.t - (st.swapT or 0) > 2 then
                st.onPistol, st.swapT = true, st.t
                setFire(me, false)
                selectSlot(me, st.pistolSlot, "primary empty")
            else
                setFire(me, false)
                pcall(function() me:Reload() end)
            end
        elseif st.onPistol and st.primarySlot and (not visible or empty or tdist > 1500) and st.t - (st.swapT or 0) > 3 then
            st.onPistol, st.swapT = false, st.t
            selectSlot(me, st.primarySlot, "back to primary")
        end
        st.reloading = reloading
    end

    -- Cover: hurt (or reloading in sight of the enemy) -> to a spot out of its sight.
    if st.mode == "fight" and visible and (hpShare < cfg.coverHealth or (st.reloading and hpShare < 0.7))
            and st.t - (st.coverT or -100) > cfg.coverCooldown then
        st.coverT = st.t
        local p = math.random() < cfg.coverChance and findCover(me, eye, tl)
        if p then
            st.mode, st.coverPt, st.coverSince = "cover", p, st.t
            dlog("%s: to cover (hp %.0f%%%s), %.0f cm away", st.name, hpShare * 100, st.reloading and ", reloading" or "", dist3(eye, p))
        end
    end
    if st.mode == "cover" and visible and not st.reloading and valid(w) and tdist < prof.range
            and select(2, pcall(function() return w:CanFire() end)) == true then
        st.mode, st.coverPt, st.arrivedT = "fight", nil, nil      -- enemy in sight, gun ready: fight back
    end
    if st.mode == "cover" then
        local there = dist3(eye, st.coverPt) < 120
        local hold = cfg.coverHold + (st.reloading and 1.5 or 0)
        if (there and st.t - (st.arrivedT or st.t) > hold) or st.t - st.coverSince > hold + 4 then
            st.mode, st.coverPt, st.arrivedT = "fight", nil, nil
        else
            setFire(me, false)
            if there then
                st.arrivedT = st.arrivedT or st.t
                setSprint(me, false)
                pcall(function() me:Reload() end)
                local yaw, pitch = lookAt(eye, tl)
                turnTo(pc, isAI, eye, yaw, pitch, dt, 5)  -- watch the corner the enemy will come from
            else
                st.arrivedT = nil
                local yaw = lookAt(eye, st.coverPt)
                turnTo(pc, isAI, eye, yaw, 0, dt, 7)      -- sprinting needs the view along the move
                setSprint(me, true)
                moveToward(me, eye, st.coverPt, 1)
            end
            return
        end
    end

    -- Aim ----------------------------------------------------------------------
    local aimAt = { X = tl.X, Y = tl.Y, Z = tl.Z + (kind == "shotgun" and -35 or -4) }   -- head; shotgun: chest
    if prof.track then                                      -- beam: a little ahead for the turning lag
        local okV, tv = pcall(function() return target:GetVelocity() end)
        if okV and tv then aimAt = { X = aimAt.X + tv.X * 0.06, Y = aimAt.Y + tv.Y * 0.06, Z = aimAt.Z } end
    end
    if prof.feet then                                       -- grenades: at the feet (splash)
        local base = target:K2_GetActorLocation()
        aimAt = { X = base.X, Y = base.Y, Z = base.Z - 60 }
    end
    local wantYaw, wantPitch, dist = lookAt(eye, aimAt)
    if valid(w) then wantYaw, wantPitch = ballisticAim(w, kind, eye, target, aimAt) end
    local far = (not visible) or dist > prof.range       -- out of sight / range: close in
    -- aim error drifts smoothly (a hand, not a jump every 0.4 s)
    st.noiseT = st.noiseT - dt
    if st.noiseT <= 0 then
        st.noiseT = 0.5 + math.random() * 0.5
        st.noiseY = (math.random() * 2 - 1) * cfg.aimNoise
        st.noiseP = (math.random() * 2 - 1) * cfg.aimNoise * 0.6
    end
    local nk = math.min(1, 3 * dt)
    st.nY = (st.nY or 0) + (st.noiseY - (st.nY or 0)) * nk
    st.nP = (st.nP or 0) + (st.noiseP - (st.nP or 0)) * nk
    wantYaw, wantPitch = wantYaw + st.nY, wantPitch + st.nP

    local reacting = (st.t - st.targetT) < cfg.reaction
    local maxStep = cfg.turnSpeed * dt
    -- turn even while still "reacting": only the trigger waits
    if prof.track then wantYaw, wantPitch = wantYaw - st.nY, wantPitch - st.nP end
    local dYaw, dPitch = turnTo(pc, isAI, eye, wantYaw, wantPitch, dt, prof.track and cfg.aimEase * 3 or nil)

    -- Shoot ----------------------------------------------------------------------
    -- aim tolerance: about a body width at this distance
    local tol = math.max(3.5, math.deg(math.atan(90, math.max(dist, 1)))) * (prof.wideAim or 1)
    local aimErr = math.sqrt(dYaw * dYaw + dPitch * dPitch)
    -- scoped weapons: aim down the sights first, shoot once the scope is up
    local wantAds = prof.ads and (visible or recentlySeen) and dist < prof.range and st.mode == "fight"
    if wantAds and not st.aiming then
        st.aiming, st.adsT = true, st.t
        pcall(function() me:OnStartAim() end)
        if st.sprinting then setSprint(me, false) end
    elseif not wantAds and st.aiming then
        st.aiming = false
        pcall(function() me:OnStopAim() end)
    end
    -- OnStartAim() alone doesn't scope in a bot: set the Focusing bit (ExtraFlags 1) directly
    pcall(function()
        local f = me.ExtraFlags
        local nf = st.aiming and (f | 1) or (f & ~1)
        if nf ~= f then me.ExtraFlags = nf end
    end)
    local adsTime = 0.3
    pcall(function() adsTime = w.ADSAnimTime or 0.3 end)
    local adsReady = not prof.ads or (st.aiming and st.t - (st.adsT or st.t) > math.max(0.35, adsTime + 0.1))
    -- once an automatic weapon is firing, keep the trigger down while the aim stays near
    -- (a beam is dragged onto the target rather than started and stopped)
    local keepTol = (st.firing and (prof.track or prof.burst > 0)) and tol * (prof.track and 3 or 2) or tol
    local canShoot = (visible or recentlySeen) and not reacting and dist < prof.range and aimErr < keepTol and adsReady
    if (visible or recentlySeen) and dist < prof.range and st.sprinting then setSprint(me, false) end  -- stop to shoot
    if valid(w) then trigger(me, w, kind, canShoot) end
    -- diagnostics: target in sight but no shooting -> why (once a second)
    st.whyT = (st.whyT or 0) - dt
    if cfg.debug and visible and not canShoot and st.whyT <= 0 then
        st.whyT = 1
        dlog("%s: no shot at %s: dist=%.0f/%.0f aimErr=%.1f tol=%.1f reacting=%s sprint=%s canFire=%s shots=%d",
            st.name, target:GetFName():ToString(), dist, prof.range, aimErr, tol, tostring(reacting),
            tostring(st.sprinting), tostring(valid(w) and select(2, pcall(function() return w:CanFire() end))),
            st.shots or 0)
        pcall(function()
            dlog("    ammo=%s/%s reloading=%s chambered=%s chamberT=%.2f fireT=%.2f firing=%s semiLock=%s extra=%s aiming=%s",
                tostring(w.CurrentAmmo), tostring(w.ClipSize), tostring(w.IsReloading), tostring(w.bChambered),
                w.CurrentChamberTimer or -1, w.CurrentFireTimer or -1, tostring(w.IsFiring), tostring(w.IsLockedBySemiMode),
                tostring(me.ExtraFlags), tostring(st.aiming))
        end)
    end

    -- Move -----------------------------------------------------------------------
    checkStuck(me, dt)
    local onPoint = false
    if st.plan == "point" and not st.via then
        local g = scoreArea()
        onPoint = g and flatDist(me:K2_GetActorLocation(), g) < 350
        -- holding the point: fight from there instead of chasing
        if g and not onPoint and visible and flatDist(me:K2_GetActorLocation(), g) > 900 then far = true end
    end
    if far and not (onPoint and visible) then
        -- travel (waypoint -> point / target): look where we run so sprinting works
        local goal = travelGoal(me, tl)
        local hurt = st.t - (st.hurtT or -100) < 1.5
        if hurt then
            setSprint(me, false)                     -- under fire: turn to the enemy, don't run off
        elseif not visible then
            local gy = lookAt(eye, goal)
            if not st.glanceUntil and st.t >= (st.glanceNext or 0) then
                local toEnemy = angNorm(lookAt(eye, tl) - gy)
                local off
                if math.abs(toEnemy) <= 110 and math.random() < 0.6 then
                    off = math.max(-90, math.min(90, toEnemy))          -- where the enemy should be
                else
                    off = (math.random() < 0.5 and -1 or 1) * (35 + math.random() * 55)
                end
                st.glanceOff, st.glanceUntil = off, st.t + 0.5 + math.random() * 0.6
            end
            local yawWant = gy
            if st.glanceUntil then
                if st.t < st.glanceUntil then yawWant = gy + st.glanceOff
                else st.glanceUntil, st.glanceNext = nil, st.t + 1.0 + math.random() * 1.6 end
            end
            local pitchWant = st.glanceUntil and -3 or 0
            turnTo(pc, isAI, eye, yawWant, pitchWant, dt, st.glanceUntil and 8 or 6)
            -- sprint only while looking along the path (the run goes on while glancing)
            local dMove = angNorm(gy - pc:GetControlRotation().Yaw)
            setSprint(me, math.abs(dMove) < 25)
        else
            setSprint(me, false)
        end
        moveToward(me, eye, goal, 1)
    else
        setSprint(me, false)
        -- distance: advance / hold / back off, with hysteresis (no forward-back dithering)
        local rm = st.rangeMode or "hold"
        if rm == "advance" and dist < prof.keep * 1.05 then rm = "hold"
        elseif rm == "retreat" and dist > prof.keep * 0.8 then rm = "hold"
        elseif rm == "hold" then
            if dist > prof.keep * 1.25 then rm = "advance" elseif dist < prof.keep * 0.4 then rm = "retreat" end
        end
        st.rangeMode = rm
        -- holding: still pressing forward a little while healthy
        local fwd = rm == "advance" and 1 or (rm == "retreat" and -0.7 or (hpShare > 0.5 and 0.35 or 0))
        -- strafe: a direction held for a while (1.2..3.5 s), sometimes standing still
        if st.t >= (st.strafeUntil or 0) then
            local r = math.random()
            st.strafe = r < 0.15 and 0 or (r < 0.575 and -1 or 1)
            st.strafeUntil = st.t + cfg.strafeSwitch * (0.55 + math.random() * 1.0)
        end
        local yawR = math.rad(pc:GetControlRotation().Yaw)
        local fx, fy = math.cos(yawR), math.sin(yawR)
        local rx, ry = -fy, fx
        st.wallT = (st.wallT or 0) - dt
        if st.wallT <= 0 then
            st.wallT = 0.3
            local loc = me:K2_GetActorLocation()
            if st.strafe ~= 0 and not freeAhead(me, loc, math.atan(ry * st.strafe, rx * st.strafe), 170) then
                -- a wall on this side: the other side if it's free, else stand; keep it a while
                local other = -st.strafe
                st.strafe = freeAhead(me, loc, math.atan(ry * other, rx * other), 170) and other or 0
                st.strafeUntil = st.t + 1.2 + math.random()
            end
            st.fwdBlocked = fwd ~= 0 and not freeAhead(me, loc, math.atan(fy * fwd, fx * fwd), 170)
        end
        if st.fwdBlocked then fwd = 0 end
        local sv = st.strafe * 0.8
        -- Movement relative to the bot's view yaw, forced past input-ignore flags.
        smoothMove(me, fx * fwd + rx * sv, fy * fwd + ry * sv)
    end
    if visible and st.mode == "fight" and dist < 2000 and math.random() < cfg.jumpChance * dt then me:Jump() end
end

function M.shutdown()
    for _, b in ipairs(botControllers()) do
        local me = b.pc.Pawn
        if valid(me) then pcall(function() local w = me:GetCurrentWeapon(); if valid(w) then w:TriggerReleased() end end) end
    end
end

-- Helpers for user.lua (see docs/BOT_SCRIPTING.md)
M.util = {
    log = log, valid = valid, lookAt = lookAt, angNorm = angNorm,
    setAim = setAim,                 -- (controller, isAI, eyePos, pitch, yaw): look there now
    turnTo = function(pc, isAI, eye, yaw, pitch, dt) return turnTo(pc, isAI, eye, yaw, pitch, dt) end,  -- eased turn
    lineClear = function(ctx, a, b, ignore) return lineClear(ctx, a, b, ignore) end,  -- nothing in between?
    scoreArea = function() return scoreArea() end,  -- capture point location (or nil)
    enemies = function(pawn)                -- living enemy characters (players and clones)
        local list, team = {}, pawn:GetTeamId()
        for _, ch in ipairs(FindAllOf("TimeWatchCharacter") or {}) do
            local ok, e = pcall(function() return valid(ch) and ch ~= pawn and ch:GetTeamId() ~= team and not ch:IsDead() end)
            if ok and e then list[#list + 1] = ch end
        end
        return list
    end,
}

log("bot logic loaded")
return M
