-- QLBot loader: runs bot.lua's tick() on the game thread and hot-reloads bot.lua (and
-- user.lua, your own changes, loaded right after it) whenever one of them changes, so the
-- bots can be tuned while a match is running.
local function log(fmt, ...) print(string.format("[QLBot] " .. fmt .. "\n", ...)) end

local dir = debug.getinfo(1, "S").source:match("^@(.*[\\/])") or ""
local botPath, userPath = dir .. "bot.lua", dir .. "user.lua"

local function readFile(path)
    local f = io.open(path, "rb")
    if not f then return nil end
    local src = f:read("*a"); f:close()
    return src
end

local bot, botSrc, userSrc = nil, nil, nil
local function reload()
    local src, usrc = readFile(botPath), readFile(userPath)
    if not src or (src == botSrc and usrc == userSrc) then return end
    botSrc, userSrc = src, usrc
    local chunk, err = load(src, "@bot.lua")
    if not chunk then log("bot.lua syntax error: %s", err); return end
    local ok, mod = pcall(chunk)
    if not ok then log("bot.lua load error: %s", mod); return end
    -- user.lua gets the fresh bot module and may change its settings, hooks, functions
    if usrc then
        local uchunk, uerr = load(usrc, "@user.lua")
        if not uchunk then log("user.lua syntax error: %s", uerr)
        else
            local uok, uerr2 = pcall(uchunk, mod)
            if uok then log("user.lua loaded") else log("user.lua error: %s", tostring(uerr2)) end
        end
    end
    if bot and bot.shutdown then pcall(bot.shutdown) end
    bot = mod
    log("bot.lua (re)loaded")
end

reload()
LoopAsync(1000, function() reload(); return false end)

-- Real time from the engine (os.clock() is CPU time, not wall time).
local GS = StaticFindObject("/Script/Engine.Default__GameplayStatics")
local function realTime()
    local pc = FindFirstOf("PlayerController")
    if pc and pc:IsValid() then return GS:GetRealTimeSeconds(pc) end
end

-- Diagnostics + safety: log pause state / game time every 3 s, and unpause the host
-- world if something paused it (a paused host freezes the match-state timers).
local diagT = 0
local function diag(dt)
    diagT = diagT + dt
    if diagT < 3 then return end
    diagT = 0
    local pc = FindFirstOf("PlayerController")
    if not (pc and pc:IsValid()) then return end
    local paused = GS:IsGamePaused(pc)
    if bot and bot.cfg and bot.cfg.debug then log("diag paused=%s gameTime=%.1f realTime=%.1f gm=%s", tostring(paused), GS:GetTimeSeconds(pc),
        GS:GetRealTimeSeconds(pc), (FindFirstOf("GameModeBase") or pc):GetClass():GetFName():ToString()) end
    if paused then
        log("host world was paused -> unpausing")
        GS:SetGamePaused(pc, false)
    end
end

-- Back to the lobby when the remote player is gone (left or match over): otherwise
-- the next "Play" would drop the client straight into a running arena match, which
-- crashes it in character select. The lobby is reloaded as a listen server.
local aloneT = 0
local function returnToLobbyIfAlone(dt)
    local gm = FindFirstOf("GameModeBase")
    if not (gm and gm:IsValid()) then return end
    local gmName = gm:GetClass():GetFName():ToString()
    if gmName:find("ServerLobby") then aloneT = 0; return end
    local remote, localPc = 0, nil
    for _, pc in ipairs(FindAllOf("PlayerController") or {}) do
        if pc:IsValid() then
            if pc:IsLocalController() then localPc = pc else remote = remote + 1 end
        end
    end
    if remote > 0 or not localPc then aloneT = 0; return end
    aloneT = aloneT + dt
    if aloneT > 5 then
        aloneT = -30 -- don't retrigger while the level loads
        log("no remote players in %s -> back to lobby", gmName)
        GS:OpenLevel(localPc, FName("/Game/MainMenu/ServerLobby"), true, "listen")
    end
end

-- Stuck-match guard: normally WAITING_DATA (1) -> CHAR_SELECTION (2) happens by a 16 s
-- server deadline; sometimes the host never leaves WAITING_DATA (client shows a
-- timeout icon). After 25 s force the next state from the authority side.
local WAITING_DATA, CHAR_SELECTION = 1, 2
local stuckT, lastState = 0, nil
local function unstickMatch(dt)
    local gs = FindFirstOf("TimeWatchGameState")
    if not (gs and gs:IsValid()) then stuckT = 0; return end
    local state = gs.CurrentState
    if state ~= lastState then
        log("flux state %s -> %s", tostring(lastState), tostring(state))
        lastState, stuckT = state, 0
    end
    if state ~= WAITING_DATA then stuckT = 0; return end
    stuckT = stuckT + dt
    if stuckT > 25 then
        stuckT = -10
        log("stuck in WAITING_DATA -> forcing CHAR_SELECTION")
        gs:AuthoritySetFluxState(CHAR_SELECTION)
    end
end

local pending, pendingSince, last = false, 0, nil
local watchdog = 0
LoopAsync(15, function()
    if pending then
        -- the game thread hasn't run our callback yet; report if that lasts
        watchdog = watchdog + 1
        if watchdog % 400 == 0 then log("watchdog: game-thread callback pending for ~%d s", watchdog * 15 // 1000) end
        return false
    end
    if not bot then return false end
    watchdog = 0
    pending = true
    ExecuteInGameThread(function()
        local now = realTime() or 0
        local dt = last and math.max(0, math.min(now - last, 0.2)) or 0.016
        last = now
        local okd, errd = pcall(diag, dt)
        if not okd then log("diag error: %s", tostring(errd)) end
        local okl, errl = pcall(returnToLobbyIfAlone, dt)
        if not okl then log("lobby-return error: %s", tostring(errl)) end
        local oku, erru = pcall(unstickMatch, dt)
        if not oku then log("unstick error: %s", tostring(erru)) end
        local ok, err = pcall(bot.tick, dt)
        if not ok then
            bot.errors = (bot.errors or 0) + 1
            if bot.errors < 20 or bot.errors % 500 == 0 then log("tick error: %s", tostring(err)) end
        end
        pending = false
    end)
    return false
end)

log("loader started, watching %s and %s", botPath, userPath)
