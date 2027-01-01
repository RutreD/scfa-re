-- The lobby's sim speed (issue #779): it replaces FAF's CPU score in both lobby screens, ours
-- (/scfa/modules/lua/ui/room/roomview.lua) and FAF's classic one (the hook in /scfa/lua/ui/lobby/lobby.lua).
--
-- The engine measures this PC with the sim-speed probe, a short sim on a thread of its own (ScfaSimProbe_Start), and
-- keeps the result, the probe curve, in the preferences: SimProbeCurve, with CPUBenchmark holding the curve on the scale
-- of FAF's own CPU score. The lobby sends both in FAF's CPUBenchmark message (Curve and Result): FAF's own lobby draws
-- the score in its CPU bar, and both add it to an observer's name; nothing here is worked out from it. From every
-- player's curve and the recorded reference games closest to the one being set up, ScfaSimSpeed_Predict estimates what
-- the slot shows: the game's middle speed (half its beats run at it or below), the lowest speed it can drop to, game
-- time per real time, the p99 beat, the share of reference games in which the speed falls below +0, and when that
-- first happens and for how long in all.

local MapUtil = import('/lua/ui/maputil.lua')

local langMod
local function Lang()
    if langMod == nil then
        local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/lang.lua')
        langMod = ok and type(m) == 'table' and type(m.T) == 'function' and m or false
    end
    return langMod or nil
end
local function T(text, ...)
    local m = Lang()
    if m then return m.T(text, unpack(arg)) end
    return arg.n > 0 and string.format(text, unpack(arg)) or text
end
local function N(count, one, other, ...)
    local m = Lang()
    if m and type(m.N) == 'function' then return m.N(count, one, other, unpack(arg)) end
    return string.format(count == 1 and one or other, count, unpack(arg))
end

local curves = {} -- player name -> curve text
local startedOnce = false
local mapSizes = {} -- scenario file -> map width in game units

--- Whether this engine has the probe (an older build or the shipped game doesn't).
function Available()
    return rawget(_G, 'ScfaSimProbe_State') ~= nil and rawget(_G, 'ScfaSimSpeed_Predict') ~= nil
end

--- ScfaSimProbe_State(), or nil.
function State()
    return Available() and ScfaSimProbe_State() or nil
end

--- This PC's curve text, when it has a usable one.
function LocalCurve()
    local state = State()
    return state and state.curve or nil
end

--- The probe's progress while it runs: "step k of n", or nil.
function Progress()
    local state = State()
    if not state or not state.running then
        return nil
    end
    if state.step < 0 then
        return 'loading'
    end
    return string.format('step %d of %d', state.step + 1, state.steps)
end

-- A match waits for this player after a crash: its time runs, and the way back needs the PC's cores.
local function MatchWaits()
    local match = rawget(_G, 'FafOnline_RunningMatch') and FafOnline_RunningMatch()
    return match and match.stage ~= 'ended' and match.stage ~= 'refused' or false
end

--- Starts the probe when this PC has no fresh curve (none, another build, CPU or number of worker threads, or 30 days
--- old), or always with `force`. Once a session, unless a game's start or the lobby's map load stopped it. True when
--- it started.
function MaybeStart(force)
    local state = State()
    if not state or state.running then
        return false
    end
    if not force and (not state.stale or (startedOnce and state.outcome ~= 'stopped') or MatchWaits()) then
        return false
    end
    if ScfaSimProbe_Start() then
        startedOnce = true
        LOG('scfa-re: sim-speed probe started' .. (force and ' (asked for)' or ' (no fresh curve)'))
        return true
    end
    return false
end

--- Waits for a running probe; true when it ended with a new curve. `onTick(progress)` is called each half second.
function Wait(onTick)
    local state = State()
    if not state then
        return false
    end
    local before = state.finished
    while state.running do
        if onTick then
            onTick(Progress())
        end
        WaitSeconds(0.5)
        state = State()
    end
    return state.finished > before and state.outcome == 'done'
end

--- This PC's value for FAF's CPU bar: its curve on the scale of FAF's CPU score, or nil without a usable curve.
function LocalValue()
    local state = State()
    return state and state.cpuScore or nil
end

--- Keeps a player's curve text; longer than the engine accepts (4,096 characters), it is dropped. True when it changed.
function SetCurve(name, text)
    if name and type(text) == 'string' and text ~= '' and string.len(text) <= 4096 and curves[name] ~= text then
        curves[name] = text
        return true
    end
    return false
end

function Curve(name)
    return name and curves[name] or nil
end

function Curves()
    return curves
end

--- Forgets every other player's curve (a new lobby).
function Reset()
    curves = {}
end

local function MapSize(scenarioFile)
    if not scenarioFile or scenarioFile == '' then
        return nil
    end
    if mapSizes[scenarioFile] == nil then
        local ok, scenario = pcall(MapUtil.LoadScenario, scenarioFile)
        mapSizes[scenarioFile] = ok and scenario and scenario.size and scenario.size[1] or false
    end
    return mapSizes[scenarioFile] or nil
end

--- The speed the game starts at: +4 for "fast", +0 otherwise (LaunchInfoBuilder.cpp).
local function RequestedSpeed(options)
    return options and options.GameSpeed == 'fast' and 4 or 0
end

--- The prediction for the lobby's game: { references, games, game, bySlot = { [slot] = prediction } }, or nil. A prediction
--- is { known, speed, throughput, p99, share, from, to, beyond, estimates }: `from` and `to` are the minutes the first
--- slowdown starts between in most of the games that slow down (the 10th and 90th percentile), and `estimates` is true
--- while `throughput` and `p99` are only near the truth. The answer's `finishing` is true while the exact ones are
--- still to come. `known` is false for a player without a curve, and
--- the game's has `missing`, the players it leaves out. While the engine works it out on its own thread, the answer is
--- { pending = true, bySlot = {} }: ask again once Busy() is false. `refused` is true when the system gave no thread
--- for what is still to come: ask again a little later.
function Predict(gameInfo, maxSlots)
    if not Available() or not gameInfo or not gameInfo.PlayerOptions then
        return nil
    end
    local slots, texts = {}, {}
    local armies, ai = 0, false
    for slot = 1, maxSlots or 16 do
        local player = gameInfo.PlayerOptions[slot]
        if player then
            armies = armies + 1
            if player.Human then
                table.insert(slots, slot)
                table.insert(texts, Curve(player.PlayerName) or false)
            else
                ai = true
            end
        end
    end
    if armies == 0 then
        return nil
    end
    local options = gameInfo.GameOptions or {}
    local result = ScfaSimSpeed_Predict({
        count = table.getn(slots),
        curves = texts,
        players = armies,
        ai = ai,
        mapSize = MapSize(options.ScenarioFile) or 512,
        requested = RequestedSpeed(options),
        lag = 500,
    })
    if not result then
        return nil
    end
    result.bySlot = {}
    if result.pending then
        return result
    end
    for i, slot in slots do
        result.bySlot[slot] = result.players[i]
        result.players[i].estimates = result.estimates
    end
    result.game.estimates = result.estimates
    return result
end

--- Whether an answer is still to come; `finishing` also asks for the exact figures of one that has `finishing`.
function Busy(finishing)
    if rawget(_G, 'ScfaSimSpeed_Busy') == nil then
        return false
    end
    local first, exact = ScfaSimSpeed_Busy()
    return first or finishing and exact or false
end

--- How many of the reference games hold +0 the whole game, how many there are, and how many drop below it.
function Held(p, references)
    local count = references or 0
    local slowed = math.floor(p.share * count + 0.5)
    return count - slowed, count, slowed
end

--- The share of reference games that stay at +0 or above, 0 to 1: how full the slot's bar is.
function HeldShare(p)
    if not p or not p.known then
        return 0
    end
    return math.max(0, math.min(1, 1 - p.share))
end

--- A prediction's look: 'good' when every reference game holds its speed (or all but under half a one in ten, which
--- Held rounds away), 'warn' when at least two thirds do, 'bad'
--- below that or when the game runs below +0 most of the time.
function Severity(p)
    if not p or not p.known then
        return 'muted'
    elseif p.speed < 0 then
        return 'bad'
    elseif p.share < 0.05 then
        return 'good'
    elseif p.share < 1 / 3 then
        return 'warn'
    end
    return 'bad'
end

local function Signed(speed)
    return speed >= 0 and ('+' .. speed) or tostring(speed)
end

--- The slot's short text: the game's middle speed, or the range it can drop through, "-1..+0"; "..." while this PC
--- measures or the prediction is being worked out, "?" without a measurement.
function Short(p, measuring)
    if measuring then
        return '...'
    elseif not p or not p.known then
        return '?'
    elseif p.lowest and p.lowest < p.speed then
        return Signed(p.lowest) .. '..' .. Signed(p.speed)
    end
    return Signed(p.speed)
end

--- The tooltip's first line.
function Headline(p, measuring)
    if measuring or not p or not p.known then
        return T('Sim speed: %s', Short(p, measuring))
    elseif p.lowest and p.lowest < p.speed then
        return T('Sim speed estimate: %s, it can slow down', Short(p, measuring))
    elseif p.lowest and p.lowest > p.speed then
        return T('Sim speed estimate: %s', Signed(p.speed))
    end
    return T('Sim speed estimate: %s for the whole game', Signed(p.speed))
end

--- When in a game a slowdown starts, from its share of the game's length.
local function Phase(at)
    if at < 1 / 3 then
        return T('early in the game')
    elseif at < 2 / 3 then
        return T('in the middle of the game')
    end
    return T('late in the game')
end

--- The tooltip's lines for a player's (or the game's) prediction. `measuring` is true while this PC measures, and
--- 'predicting' while the engine works out the prediction. `games` is how many recorded games the shares come from,
--- which can be more than the `references` they are out of.
function Describe(p, references, measuring, games)
    if measuring == 'predicting' then
        return T('Working out the sim speed for this game.')
    elseif measuring then
        local s = State()
        local prog = (not s or not s.running) and T('starting')
            or (s.step < 0 and T('loading') or T('step %d of %d', s.step + 1, s.steps))
        return T('Measuring this PC\'s sim speed (%s). The lobby stays usable.', prog)
    elseif not p or not p.known then
        return T('No sim-speed measurement from this player yet. Players on an older build or the FAF client send none.')
    end
    local held, count, slowed = Held(p, references)
    games = games or count
    local lines = {}
    if slowed == 0 then
        if p.lowest and p.lowest < p.speed then
            table.insert(lines, T('Estimate: %s, at times down to %s.', Signed(p.speed), Signed(p.lowest)))
        else
            table.insert(lines, T('Estimate: %s for the whole game.', Signed(p.speed)))
        end
        table.insert(lines, T('Chance of dropping below +0: under 1 in %d, from the %d recorded test games closest to this one run at this speed.', count, games))
    else
        local when = Phase(p.slowAt or 1)
        if p.from >= 0 then
            when = when .. (p.to - p.from >= 1 and
                T(' (first slowdown in minute %d to %d)', math.floor(p.from), math.ceil(p.to)) or
                T(' (first slowdown around minute %d)', math.floor(p.from + 0.5)))
        end
        local below = math.floor(100 * (p.below or 0) + 0.5)
        if p.lowest and p.lowest < p.speed then
            table.insert(lines, T('Estimate: %s, dropping as low as %s; below +0 for about %d%% of the game, starting %s.',
                Signed(p.speed), Signed(p.lowest), below, when))
        else
            -- A game that swings around its middle speed holds nothing lower for 10 seconds.
            table.insert(lines, T('Estimate: %s; below +0 for about %d%% of the game, starting %s.',
                Signed(p.speed), below, when))
        end
        table.insert(lines, T('Chance of dropping below +0: %d in %d, from the %d recorded test games closest to this one run at this speed.',
            slowed, count, games))
    end
    -- With ui_SimSpeedCompact these two are only near the truth at first; the lobby asks again for the exact ones.
    if not p.estimates then
        table.insert(lines, T('About %.2f game minutes per real minute; the slowest 1 in 100 sim ticks takes about %d ms (100 ms at +0).',
            p.throughput, math.floor(p.p99 + 0.5)))
    end
    if p.beyond then
        table.insert(lines, T('Some of those games have more units than the measurement reached: less certain.'))
    end
    if p.missing and p.missing > 0 then
        table.insert(lines, N(p.missing,
            'Leaves out %d player without a measurement, who may be slower.',
            'Leaves out %d players without a measurement, who may be slower.'))
    end
    return table.concat(lines, '\n')
end

--- The whole tip over a slot: the player's estimate, the game's when other players change it, and what the estimate
--- rests on. `all` is Predict's answer, `extra` a last paragraph or nil.
function Tip(entry, all, measuring, extra)
    local text = Describe(entry, all and all.references, measuring, all and all.games)
    local known = 0
    for _, p in (all and all.bySlot or {}) do
        if p.known then
            known = known + 1
        end
    end
    local game = all and all.game
    if game and game.known and not measuring and (known > 1 or (game.missing or 0) > 0) then
        text = text .. '\n\n' .. T('The whole game runs at its slowest player\'s speed:') .. '\n' ..
            Describe(game, all.references, false, all.games)
    end
    if entry and entry.known and not measuring then
        text = text .. '\n\n' .. T('An estimate from a model, not a measurement of this game: the lobby runs each PC\'s measured sim speed through recorded test games of similar map size and player count. It can be off by a speed step or more: in two games played on a test PC, sim ticks took %d to %d%% longer than estimated. After each longer game (about 8 minutes with 100 or more units), the lobby corrects this PC\'s estimate.', 26, 33)
    end
    if extra then
        text = text .. '\n\n' .. extra
    end
    return text
end

--- At a game's start (gamemain.lua): what the engine needs to compare the game, once it ends, with reference games like
--- it, so played games refine this PC's curve. Not for replays or the launcher's background battle.
function NoteGame()
    if rawget(_G, 'ScfaSimSpeed_NoteGame') == nil then
        return
    end
    local info = SessionGetScenarioInfo()
    local armies = GetArmiesTable().armiesTable or {}
    local count, ai = 0, false
    for _, army in armies do
        if not army.civilian then
            count = count + 1
            if not army.human then
                ai = true
            end
        end
    end
    local simMods = 0
    for _, mod in rawget(_G, '__active_mods') or {} do
        if not mod.ui_only then
            simMods = simMods + 1
        end
    end
    ScfaSimSpeed_NoteGame({
        players = count,
        ai = ai,
        mapSize = info and info.size and info.size[1] or 0,
        map = info and info.map,
        simMods = simMods,
    })
end
