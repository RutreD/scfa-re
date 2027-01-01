-- The launcher's background battle: eight AI armies fight on Seton's Clutch behind the launcher's panels while a
-- cinematic camera moves between their bases and fights. It is a single-player sandbox game (game option
-- ScfaMenuBattle) in which the player has no army and watches.
--
-- No loading screen: the battle loads behind the launcher. The engine builds the UI three times on the way - the
-- front end, the load (the user Lua state again; the gamemain hook's provider calls OnLoadingDialog instead of FAF's
-- loading movie) and the game (the session's own Lua state; the gamemain hook calls OnGameUI) - and each build shows
-- the page the last one showed, with no motion, so the player sees one launcher throughout. While the player has a
-- dialog or screen open the launcher holds the end of the load (ScfaHoldLoadEnd, asked by the engine), so the
-- switch to the game's UI never closes what they are reading. Over the game, an opaque cover fades away from the
-- opening shot: the camera low over a start position as its commander warps in, rising and turning to show the base.
--
-- Whatever needs the front end (a lobby, a campaign, a replay, a FAF or server game) first ends the battle, also while
-- it loads: Leave keeps the action, the game ends (ExitGame), and the front end's launcher runs it (TakePending); no
-- other battle starts before that (Phase). A FAF match the engine starts asks EndForMatch. Off: Options > Battle
-- behind the launcher, /nomenubattle; on in a test only with /menubattle (the tests' /nomovie turns it off, as it
-- turns off the menu movie).
--
-- Silent by default: the battle's weapons, explosions and voices (the World and VO volumes) are turned down while it
-- runs and its battle and peace music (FAF's UserMusic) don't play; the launcher's own menu music and clicks stay.
-- Options > Battle sound plays them. The volumes the player set come back when the battle ends, whichever way.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Prefs = import('/lua/user/prefs.lua')

local kMap = '/maps/SCMP_009/SCMP_009_scenario.lua' -- Seton's Clutch: 20 km, two shores of four bases, a sea between
-- Four against four: the north-east's odd start spots against the south-west's even ones, every faction on each
-- side; FAF's cheating AIs with prebuilt bases, so the armies meet within minutes, and the tech AIs bring
-- experimentals.
local kArmies = {
    { army = 'ARMY_1', team = 2, ai = 'rushcheat', faction = 1 },
    { army = 'ARMY_2', team = 3, ai = 'rushcheat', faction = 2 },
    { army = 'ARMY_3', team = 2, ai = 'techcheat', faction = 2 },
    { army = 'ARMY_4', team = 3, ai = 'techcheat', faction = 3 },
    { army = 'ARMY_5', team = 2, ai = 'adaptivecheat', faction = 3 },
    { army = 'ARMY_6', team = 3, ai = 'adaptivecheat', faction = 4 },
    { army = 'ARMY_7', team = 2, ai = 'adaptivecheat', faction = 4 },
    { army = 'ARMY_8', team = 3, ai = 'adaptivecheat', faction = 1 },
}

-- Kept in the engine's front-end data, which outlives the UI's Lua modules (they load again with each UI build):
local kPendingKey = 'scfa_battle_pending' -- the front end's action after the battle: { method, args }
local kPageKey = 'scfa_battle_page'       -- the page the launcher showed, for the next build
local kStartsKey = 'scfa_battle_starts'   -- { started = n, failed = n }: a battle that never showed is not retried
local kVolumesKey = 'scfa_battle_volumes' -- { World = v, VO = v }: the player's volumes while the battle is silent
local kSilenced = { 'World', 'VO' }        -- the battle's own sounds; Interface (clicks) and Music (the menu's) stay
-- SupCom.xgs puts Units, Ambient, Weapons, Destroy and Rumble under World and every voice language under VO.
-- The options FAF's Options page keeps them in (0 to 100): what the player set, also during the battle.
local kOptionOf = { World = 'fx_volume', VO = 'vo_volume' }

local loading = false -- the user Lua state: a battle this state started is loading (or runs; the state then sleeps)
local building = false -- the launcher is being built over the load
local focus = false   -- the sim's newest busy place
local spawns = false  -- the armies' start positions, from the sim
local shots = 0

--- Whether the launcher should show a battle behind it.
function Wanted()
    if HasCommandLineArg('/nomenubattle') then
        return false
    end
    -- On a replay's own game files (FafOnline_PlayReplayOn) the game plays that replay and goes back: no battle.
    if rawget(_G, 'FafOnline_ReturnInit') and FafOnline_ReturnInit() then
        return false
    end
    if HasCommandLineArg('/menubattle') then
        return true
    end
    if HasCommandLineArg('/nomovie') then
        return false
    end
    local value = Prefs.GetOption('scfa_menu_battle')
    return value ~= false and value ~= 0 and value ~= 'off'
end

--- Whether the battle plays its sounds: Options > Battle sound, off unless turned on.
function SoundWanted()
    local value = Prefs.GetOption('scfa_menu_battle_sound')
    return value == true or value == 1 or value == 'on'
end

local function FrontEndData(key)
    local ok, value = pcall(GetFrontEndData, key)
    return ok and value or nil
end

-- A category's volume, or nil: with no sound (/nosound, or audio that failed to start) GetVolume gives no number.
local function Volume(category)
    local ok, value = pcall(GetVolume, category)
    return ok and type(value) == 'number' and value or nil
end

local silenced = false -- this battle's sounds are down (this Lua state)
local ending = false   -- the battle is being left: its sound watch stops
local musicKept = false -- FAF's music functions while the battle keeps them quiet

local kMusicCalls = { 'NotifyBattle', 'StartBattleMusic', 'StartPeaceMusic', 'PlayMusic' }

--- Puts back the volumes the battle turned down (front-end data, as every UI build has its own Lua state) and the
--- game's music. Safe to call any time; does nothing when nothing was turned down.
function RestoreSound()
    silenced = false
    if musicKept then
        local ok, music = pcall(import, '/lua/UserMusic.lua')
        if ok and music then
            for name, call in musicKept do
                music[name] = call
            end
        end
        musicKept = false
    end
    local saved = FrontEndData(kVolumesKey)
    if type(saved) ~= 'table' then
        return
    end
    for _, category in kSilenced do
        local option = Prefs.GetOption(kOptionOf[category])
        if type(option) == 'number' then
            SetVolume(category, option / 100)
        elseif type(saved[category]) == 'number' then
            SetVolume(category, saved[category])
        end
    end
    SetFrontEndData(kVolumesKey, false)
    LOG('MENU BATTLE: sound back as the player set it')
end

-- The battle's sounds down and FAF's music for a game (peace music at the start, battle music on fights) off.
local function Silence()
    local saved = FrontEndData(kVolumesKey)
    if type(saved) ~= 'table' then
        saved = {}
        for _, category in kSilenced do
            saved[category] = Volume(category)
        end
        SetFrontEndData(kVolumesKey, saved)
    end
    for _, category in kSilenced do
        SetVolume(category, 0)
    end
    local ok, music = pcall(import, '/lua/UserMusic.lua')
    if ok and type(music) == 'table' and not musicKept then
        musicKept = {}
        for _, name in kMusicCalls do
            if music[name] then
                musicKept[name] = music[name]
                music[name] = function() end
            end
        end
    end
    silenced = true
    LOG('MENU BATTLE: silent (Options > Battle sound plays it)')
end

-- Ten times a second while the battle runs: a volume the Options page set again goes down again (with no saved
-- option it is the one to put back), and Options > Battle sound turned on or off while the battle runs takes effect.
local function WatchSound()
    if silenced then
        local saved = FrontEndData(kVolumesKey)
        saved = type(saved) == 'table' and saved or {}
        local changed = false
        for _, category in kSilenced do
            local now = Volume(category)
            if now and now > 0 then
                saved[category] = now
                SetVolume(category, 0)
                changed = true
            end
        end
        if changed then
            SetFrontEndData(kVolumesKey, saved)
        end
    end
    local wanted = SoundWanted()
    if wanted and silenced then
        RestoreSound()
    elseif not wanted and not silenced then
        Silence()
    end
end

--- The battle's game UI: its sounds down and its music off, unless Options > Battle sound plays them; the option
--- and the Options page's volumes are followed while it runs.
function SilenceBattle()
    ending = false
    if not SoundWanted() then
        Silence()
    end
    ForkThread(function()
        while not ending and InBattle() do
            WaitSeconds(0.1)
            if ending or not InBattle() then
                break
            end
            WatchSound()
        end
    end)
end

-- The battle is being left: its watch stops, and its sound stays down while the session closes. The front end's
-- launcher (FrontEnd) or the next game's UI (the gamemain hook: OnOtherGameUI) puts the player's volumes back.
local function EndSound()
    ending = true
end

--- The gamemain hook, in a game's UI that is not the battle (a FAF match after EndForMatch, a replay): the player's
--- volumes back if a battle left them down.
function OnOtherGameUI()
    RestoreSound()
    if rawget(_G, 'ScfaAudio_KeepLauncherMusicOnExit') then
        ScfaAudio_KeepLauncherMusicOnExit(false)
    end
    if rawget(_G, 'ScfaAudio_SetLauncherMusic') then
        ScfaAudio_SetLauncherMusic(false)
    end
end

local function Starts()
    local value = FrontEndData(kStartsKey)
    return type(value) == 'table' and value or { started = 0, failed = 0, shown = false }
end

--- The front end's launcher, after a game that failed and before FrontEnd: whether that was the battle, which nobody
--- asked for (`loading` stays set while it runs, and whoever ends it clears that). Two that broke after they were shown
--- and the launcher stops starting it, as with one that never shows.
function Broke()
    if not loading then
        return false
    end
    local starts = Starts()
    if starts.shown then
        starts.broke = (starts.broke or 0) + 1
        SetFrontEndData(kStartsKey, starts)
        WARN('MENU BATTLE: its simulation broke (' .. starts.broke .. ' times)')
    end
    return true
end

--- Whether the game running now is the launcher's battle.
function InBattle()
    local active = rawget(_G, 'SessionIsActive')
    if not active or not active() then
        return false
    end
    local ok, info = pcall(SessionGetScenarioInfo)
    local options = ok and info and info.Options or {}
    return options.ScfaMenuBattle == true or options.ScfaMenuBattle == 'true'
end

--- Whether the battle is loading behind the launcher (the user Lua state, from Start until the front end is back).
function Loading()
    return loading
end

--- What the battle is doing: 'leaving' (one action is kept, from Leave until the front end's launcher takes it, also
--- while the menus are built again), 'running', 'loading' or 'idle'.
function Phase()
    if FrontEndData(kPendingKey) then
        return 'leaving'
    elseif InBattle() then
        return 'running'
    end
    return loading and 'loading' or 'idle'
end

--- Whether the menus can be built again now: nothing is kept for the next ones, and no battle loads.
function Settled()
    local phase = Phase()
    return phase == 'idle' or phase == 'running'
end

--- Whether the launcher is being built over the battle's load (launcher.lua's Build and CreateUI ask).
function BuildingOverLoad()
    return building
end

--- The front end's launcher is up: no battle loads any more; a battle that ended before it ever showed counts as
--- failed (two such and the launcher stops starting it for this run of the game).
function FrontEnd()
    RestoreSound()
    Backdrop(false)
    if loading then
        loading = false
        ConExecute('UI_RenderUnitBars true')
        ConExecute('ren_SelectBoxes true')
        ConExecute('UI_NisRenderIcons true')
        local starts = Starts()
        if not starts.shown then
            starts.failed = starts.failed + 1
            WARN('MENU BATTLE: the battle ended before it showed (' .. starts.failed .. ' times)')
        end
        starts.shown = false
        SetFrontEndData(kStartsKey, starts)
    end
end

--- Backdrop mode (the engine's ren_Backdrop): while the launcher covers the battle it is drawn at fewer frames and a
--- smaller render scale (ren_BackdropFps, ren_BackdropScale), as it kept the graphics card as busy as a real game.
--- Off while the player watches it, and at the end; the engine also turns it off at every session's start and ignores
--- it with no session running.
function Backdrop(on)
    ConExecute('ren_Backdrop ' .. (on and '1' or '0'))
end

--- Whether a FAF match is underway: a launcher shown just before a handed-over game's launch asks a moment later, when
--- that game's lobby may already be up, and the battle's session would end it. (A failed match is over, as for the
--- engine.)
function MatchUnderway()
    local status = rawget(_G, 'FafOnline_Status') and FafOnline_Status() or {}
    local match = status.match or 'idle'
    return match ~= 'idle' and match ~= 'failed'
end

--- Whether the launcher on the front end is one with a battle: wanted, not failed twice already, no FAF match.
function Expected()
    local starts = Starts()
    return not MatchUnderway() and Wanted() and starts.failed < 2 and (starts.broke or 0) < 2
end

--- Whether a battle may start now. Asked when its start is planned and once more when it is due, as the player may have
--- chosen something in between: no game runs or loads, and no action is kept.
function MayStart()
    local active, loads = rawget(_G, 'SessionIsActive'), rawget(_G, 'WorldIsLoading')
    if active and active() or loads and loads() then
        return false
    end
    return Phase() == 'idle' and Expected()
end

--- Starts the battle (from the front end's launcher). False when it can't.
function Start()
    local scenario = import('/lua/ui/maputil.lua').LoadScenario(kMap)
    if not scenario then
        WARN('MENU BATTLE: the map ' .. kMap .. ' is missing')
        return false
    end
    scenario.Options = {
        FogOfWar = 'none', NoRushOption = 'Off', PrebuiltUnits = 'On', Difficulty = 2, DoNotShareUnitCap = true,
        CheatMult = '2.0', BuildMult = '2.0',
        Timeouts = -1, GameSpeed = 'normal', UnitCap = '500', Victory = 'sandbox', CheatsEnabled = 'true',
        CivilianAlliance = 'enemy', TeamShareOverflow = 'enabled', Share = 'ShareUntilDeath',
        ScfaMenuBattle = true,
    }
    local GetDefaultPlayerOptions = import('/lua/ui/lobby/lobbycomm.lua').GetDefaultPlayerOptions
    -- AI names as FAF's lobby gives them at launch, "<name> (AI: <kind>)" (lobby.lua's AssignAINames): UI mods read
    -- the part in brackets, and Supreme Score Board 2's score board stops the game interface on a name without it
    -- (issue #517).
    local aiNames = import('/lua/ui/lobby/ainames.lua').ainames
    local factions = import('/lua/factions.lua').Factions
    local namesUsed = {}
    local teamInfo = {}
    for index, entry in kArmies do
        local ai = GetDefaultPlayerOptions('AI: ' .. entry.ai)
        local key = factions[entry.faction] and factions[entry.faction].Key
        local names = key and aiNames[key]
        if names and names[1] then
            namesUsed[key] = (namesUsed[key] or 0) + 1
            ai.PlayerName = names[math.mod(namesUsed[key] - 1, table.getn(names)) + 1] .. ' (' .. ai.PlayerName .. ')'
        end
        ai.Human = false
        ai.AIPersonality = entry.ai
        ai.ArmyName = entry.army
        ai.Faction = entry.faction
        ai.Team = entry.team
        ai.StartSpot = index
        ai.PlayerColor = index
        ai.ArmyColor = index
        table.insert(teamInfo, ai)
    end
    -- The player has no army: they watch (the session's focus army is none).
    local playerName = Prefs.GetFromCurrentProfile('Name') or 'Player'
    focus = false
    spawns = false
    shots = 0
    loading = true
    local starts = Starts()
    starts.started = starts.started + 1
    starts.shown = false
    SetFrontEndData(kStartsKey, starts)
    LOG('MENU BATTLE: starting on ' .. kMap)
    if not SoundWanted() then
        Silence()
    end
    local keep = rawget(_G, 'ScfaAudio_KeepLauncherMusicOnExit')
    if keep then
        keep(true)
    end
    local ok, err = pcall(LaunchSinglePlayerSession, { playerName = playerName, createReplay = false, scenarioInfo = scenario,
        teamInfo = teamInfo, scenarioMods = import('/lua/mods.lua').GetCampaignMods(scenario) })
    if not ok then
        if keep then
            keep(false)
        end
        error(err)
    end
    return true
end

--- Remembers the page the launcher shows, for the launcher built next (over the load, over the game).
function KeepPage(page)
    if Wanted() then
        SetFrontEndData(kPageKey, page)
    end
end

--- The page the launcher showed before this build, or nil.
function KeptPage()
    local page = FrontEndData(kPageKey)
    return type(page) == 'string' and page or nil
end

--- In the battle, or while it loads: keeps launcher:<method>(unpack(args)) for the front end's launcher and ends the
--- battle (true then); otherwise false, and the caller goes on. While it ends already, the newer action is kept.
function Leave(method, args)
    -- The player's last choice counts: a game that waits for a check of the game files is not started after it. A
    -- window over the page (OpenScreen) is no such choice.
    local launcher = import('/scfa/modules/lua/ui/launcher/launcher.lua').Current()
    if method ~= 'ShowPage' and launcher and launcher.updates then
        launcher.updates:DropWaiting()
    end
    local phase = Phase()
    if phase == 'idle' then
        return false
    end
    SetFrontEndData(kPendingKey, { method = method, args = args or {} })
    if phase == 'leaving' then
        LOG('MENU BATTLE: ' .. tostring(method) .. ' takes the place of what it ends for')
        return true
    end
    LOG('MENU BATTLE: ending it for ' .. tostring(method) .. (loading and not InBattle() and ' (still loading)' or ''))
    loading = false -- asked for: not a battle that failed to show
    EndSound()
    Backdrop(false)
    if rawget(_G, 'ScfaAudio_KeepLauncherMusicOnExit') then
        ScfaAudio_KeepLauncherMusicOnExit(true)
    end
    ExitGame()
    return true
end

--- The kept action, once: { method, args }, or nil. `launcher` is the one that carries it out; an action that it doesn't
--- have is dropped.
function TakePending(launcher)
    local action = FrontEndData(kPendingKey)
    if not action then
        return nil
    end
    SetFrontEndData(kPendingKey, false)
    if type(action) ~= 'table' or type(action.args) ~= 'table' or type(launcher[action.method or '']) ~= 'function' then
        WARN('MENU BATTLE: dropped what it ended for: ' .. tostring(type(action) == 'table' and action.method or action))
        return nil
    end
    return action
end

--- The engine: a FAF match is about to start; the battle goes first, also while it loads (never a player's game).
function EndForMatch()
    SetFrontEndData(kPendingKey, false)
    if InBattle() or loading then
        LOG('MENU BATTLE: ending it for a FAF match')
        loading = false
        EndSound()
        Backdrop(false)
        if rawget(_G, 'ScfaAudio_KeepLauncherMusicOnExit') then
            ScfaAudio_KeepLauncherMusicOnExit(false)
        end
        if rawget(_G, 'ScfaAudio_SetLauncherMusic') then
            ScfaAudio_SetLauncherMusic(false)
        end
        ExitGame()
    end
end

--- The engine, every frame while the battle's load is done but the game's UI not built yet: true holds it there
--- while the player has a dialog or screen of the launcher open (the engine stops asking after 90 s).
local holdLogged = false
local heldAt = false
--- When the load first waited for the launcher (GetSystemTimeSeconds), or false (tests).
function HeldAt()
    return heldAt
end
local function HoldLoadEnd()
    if not loading then
        return false
    end
    local launcher = import('/scfa/modules/lua/ui/launcher/launcher.lua').Current()
    local busy = launcher and launcher.Busy and launcher:Busy() or false
    if busy and not heldAt then
        heldAt = GetSystemTimeSeconds()
    end
    if busy ~= holdLogged then
        holdLogged = busy
        LOG('MENU BATTLE: ' .. (busy and 'the load waits while the launcher has a dialog open' or 'the load goes on'))
    end
    return busy
end
rawset(_G, 'ScfaHoldLoadEnd', HoldLoadEnd)
-- The engine asks: Cmd+Q ends the game while this battle loads, but not while a match does.
rawset(_G, 'ScfaMenuBattleLoads', Loading)

--- The gamemain hook, in place of FAF's loading screen while the battle loads: the launcher, as it was.
function OnLoadingDialog()
    building = true
    local Launcher = import('/scfa/modules/lua/ui/launcher/launcher.lua')
    local ok, why = pcall(Launcher.CreateUI, nil)
    building = false
    if not ok then
        WARN('MENU BATTLE: the launcher failed over the load: ' .. tostring(why))
        return false
    end
    LOG('MENU BATTLE: the battle loads behind the launcher')
    return true
end

--- The sim's busiest place (UserSync).
function OnFocus(spot)
    focus = spot
end

--- The armies' start positions (UserSync): { {x, z, army}, ... }.
function OnSpawns(list)
    spawns = list
end

--- How many camera shots this battle had (tests).
function Cuts()
    return shots
end


-- ---------------------------------------------------------------------------------------------------------------
-- The camera. Every shot is a framing at a place - heading, pitch (0 level, 1.57 straight down; the game's own camera
-- goes from 0.7 close up to straight down far out) and zoom - that
-- drifts slowly to a second framing over the shot, so the picture is never still: an orbit around a fight, a low pass
-- beside it, a wide view over it. A shot near the last one glides there; one across the map dips to black and cuts.

local kShots = {
    orbit = { pitch = 0.8, zoom = 75, endPitch = 0.72, endZoom = 58, turn = 0.7 },
    low = { pitch = 0.45, zoom = 42, endPitch = 0.52, endZoom = 34, turn = 0.35 },
    wide = { pitch = 1.1, zoom = 160, endPitch = 1.0, endZoom = 135, turn = 0.25 },
}
local kOrder = { 'orbit', 'low', 'orbit', 'wide' }
local kShotSeconds = 9
local kGlideSeconds = 3
local kNear = 260 -- a shot nearer than this to the last glides; farther dips to black and cuts

local dip = false   -- the black layer between the world and the launcher's pages
local cover = false -- the opaque cover that fades away from the opening shot
local heading = 0.6
local last = false
local captured = false -- the unit the Units page asked to see (below): the camera is on it, the shots wait

local function Camera()
    return GetCamera('WorldCamera')
end

--- The camera and the layers over the world, as text (tests).
function Describe()
    local camera = GetCamera('WorldCamera')
    local at = camera and camera:GetFocusPosition()
    return string.format('dip alpha %s, cover %s, camera zoom %s at %s',
        dip and string.format('%.2f', dip:GetAlpha()) or 'none', cover and 'up' or 'gone',
        camera and string.format('%.0f', camera:GetZoom()) or '?',
        at and string.format('%.0f, %.0f, %.0f', at[1], at[2], at[3]) or '?')
end

-- The camera's target is a point on the ground: its height comes from the sim (the UI has no terrain query), as a
-- target under the ground puts a low camera inside the hills.
local function Frame(x, y, z, h, pitch, zoom, seconds)
    local camera = Camera()
    if not camera or captured then
        return
    end
    camera:MoveTo(Vector(x, y or 0, z), { h, pitch, 0 }, zoom, seconds)
end

local function Dip(apply)
    local Anim = import('/scfa/modules/lua/ui/launcher/anim.lua')
    if not dip or captured then
        apply()
        return
    end
    Anim.Run(dip, 0.35, function(t)
        dip:SetAlpha(t)
    end, function()
        apply()
        Anim.Run(dip, 0.6, function(t)
            dip:SetAlpha(1 - t)
        end, nil, { always = true })
    end, { always = true })
end

--- One shot of `kind` at x, z: there (gliding or cutting), then drifting for the shot's length.
local function Shot(kind, x, y, z, why)
    local shape = kShots[kind] or kShots.orbit
    shots = shots + 1
    local near = last and math.sqrt((last.x - x) * (last.x - x) + (last.z - z) * (last.z - z)) < kNear
    LOG(string.format('MENU BATTLE: shot %d, %s at %.0f, %.0f (%s, %s)', shots, kind, x, z, why,
        near and 'glide' or 'cut'))
    local start = heading
    heading = heading + shape.turn
    local drift = kShotSeconds
    if near then
        Frame(x, y, z, start, shape.pitch, shape.zoom, kGlideSeconds)
        WaitSeconds(kGlideSeconds)
        drift = kShotSeconds - kGlideSeconds
    else
        Dip(function() Frame(x, y, z, start, shape.pitch, shape.zoom, 0) end)
        WaitSeconds(0.4)
    end
    Frame(x, y, z, heading, shape.endPitch, shape.endZoom, drift)
    last = { x = x, z = z }
    WaitSeconds(drift)
end

--- The opening: low over a start position as its commander warps in, then rising and turning over the base.
local function Opening(spawn)
    shots = shots + 1
    LOG(string.format('MENU BATTLE: shot %d, the opening at %s (%.0f, %.0f)', shots, tostring(spawn.army), spawn.x,
        spawn.z))
    Frame(spawn.x, spawn.y, spawn.z, heading, 0.42, 30, 0)
    if cover then
        local shown = cover
        cover = false
        import('/scfa/modules/lua/ui/launcher/anim.lua').Run(shown, 2.2, function(t)
            shown:SetAlpha(1 - t)
        end, function()
            shown:Destroy()
        end, { delay = 0.3, always = true, ease = import('/scfa/modules/lua/ui/launcher/anim.lua').Ease.inOut })
    end
    WaitSeconds(3) -- the low view as the cover goes and the commander warps in, then up
    heading = heading + 1.1
    Frame(spawn.x, spawn.y, spawn.z, heading, 0.8, 95, 11)
    last = { x = spawn.x, z = spawn.z }
    WaitSeconds(11)
end

local function Director()
    local camera = Camera()
    if camera then
        camera:UseSystemClock()
        camera:EnableEaseInOut()
    end
    -- The start positions come with the sim's first seconds; the cover stays until the opening shot is placed.
    local waited = 0
    while not spawns and waited < 10 and InBattle() do
        WaitSeconds(0.1)
        waited = waited + 0.1
    end
    if spawns and spawns[1] then
        Opening(spawns[1])
        -- The other shore's first base, before the fights.
        local other = spawns[2]
        if other and InBattle() then
            Shot('low', other.x, other.y, other.z, 'a base across the sea')
        end
    elseif cover then
        cover:Destroy()
        cover = false
    end
    local index = 0
    while InBattle() do
        if focus then
            index = index + 1
            local kind = kOrder[math.mod(index - 1, table.getn(kOrder)) + 1]
            Shot(kind, focus.x, focus.y, focus.z, string.format('%d units%s', focus.units or 0,
                focus.fight and ', a fight' or ''))
        else
            WaitSeconds(1)
        end
    end
end

-- ---------------------------------------------------------------------------------------------------------------
-- A unit the Units page asked to see in 3D: the sim answers with a live one of that kind (one in a fight first) or
-- brings one in (menubattle.lua), and the camera holds on it every frame, circling it slowly; the player turns and
-- tilts it by dragging and zooms with the wheel. The director's shots wait meanwhile, and the next one cuts.

local kTurnPerSecond = 0.18
local kAskAgainSeconds = 1.5
local kFollowSeconds = 0.1 -- each frame's move towards the unit: the camera trails it by about this

local function Ask()
    captured.asked = GetSystemTimeSeconds()
    captured.id = nil
    captured.how = nil
    captured.none = nil
    SimCallback({ Func = 'ScfaBattleShowcase', Args = { bp = captured.bp } })
end

--- Holds the camera on a unit of blueprint `bp` (named `name` on screen); false outside the battle.
function Capture(bp, name)
    if not InBattle() or not bp then
        return false
    end
    local blueprint = __blueprints[string.lower(bp)] or {}
    local size = math.max(blueprint.SizeX or 1, blueprint.SizeY or 1, blueprint.SizeZ or 1)
    -- Close enough for the unit to fill a good part of the screen (from the unit: FollowFrame adds an aircraft's
    -- height), an aircraft a little further, as it moves fast and turns hard.
    local air = blueprint.Physics and blueprint.Physics.MotionType == 'RULEUMT_Air'
    local zoom = math.max(air and 22 or 10, math.min(200, size * 4 + 6))
    captured = { bp = string.lower(bp), name = name or bp, heading = heading, pitch = air and 0.6 or 0.42,
        zoom = zoom, wanted = zoom, found = 0 }
    local camera = Camera()
    if camera then
        camera:DisableEaseInOut()
    end
    Ask()
    LOG('MENU BATTLE: showing ' .. captured.bp .. ' (zoom ' .. math.floor(zoom) .. ')')
    return true
end

local lastNear = {} -- the units the sim last listed around the camera (PickAt)

--- A unit's name as the Units page shows it.
local function UnitName(unit)
    local bp = unit:GetBlueprint() or {}
    local general = bp.General or {}
    local name = general.UnitName and LOC(general.UnitName) or ''
    if name == '' then
        name = bp.Description and LOC(bp.Description) or (bp.BlueprintId or '')
    end
    return name
end

--- The units around the camera came (PickAt asked); the click is matched in the next frame (FollowFrame), where the
--- world view projects as it draws, not here in the sync.
local function OnNear(ids)
    lastNear = ids or {}
    if captured and captured.pick and not captured.pick.ids then
        captured.pick.ids = lastNear
    end
end

--- In a frame: the unit drawn nearest the click, within 60 px, is followed.
local function MatchPick()
    local pick = captured.pick
    captured.pick = nil
    local view = import('/lua/ui/game/worldview.lua').viewLeft
    if not view then
        return
    end
    local best, bestDistance, nearest = nil, 60 * 60, nil
    for _, id in pick.ids do
        local unit = GetUnitById(id)
        if unit and not unit:IsDead() and id ~= captured.id then
            local point = view:Project(unit:GetPosition())
            local dx, dy = point[1] + view.Left() - pick.x, point[2] + view.Top() - pick.y
            local distance = dx * dx + dy * dy
            nearest = math.min(nearest or distance, distance)
            if distance < bestDistance then
                best, bestDistance = unit, distance
            end
        end
    end
    LOG(string.format('MENU BATTLE: a click at %d, %d: %d units around, %s', pick.x, pick.y, table.getn(pick.ids),
        best and ('unit ' .. tostring(best:GetEntityId()) .. ' drawn ' .. math.floor(math.sqrt(bestDistance)) ..
        ' px from it') or ('none within 60 px (nearest ' .. tostring(nearest and math.floor(math.sqrt(nearest))) ..
        ' px)')))
    if best then
        Follow(best, UnitName(best))
    end
end

--- A click at screen point x, y in the 3D view: asks the sim for the units around the camera (the UI has no army to
--- list them from), then follows the one drawn there (OnNear). False outside the 3D view.
local function AskNear()
    captured.nearAsked = GetSystemTimeSeconds()
    local r = math.max(40, captured.zoom * 2)
    SimCallback({ Func = 'ScfaBattleShowcase', Args = { near = { captured.at[1], captured.at[3], r } } })
end

function PickAt(x, y)
    if not captured or not captured.at then
        return false
    end
    -- Matched now against the units listed around the camera (asked for every half second while the view shows, so
    -- the click is compared with where they are drawn this frame); with no list yet, once one comes.
    if table.getn(lastNear) > 0 then
        captured.pick = { x = x, y = y, ids = lastNear }
        MatchPick()
    else
        captured.pick = { x = x, y = y }
        AskNear()
    end
    return true
end

--- The units the sim last listed around the camera (tests).
function LastNear()
    return lastNear
end

--- The sim's answer (UserSync): the unit to hold on, or why there is none; or the units around the camera.
function OnShowcase(answer)
    if type(answer) == 'table' and answer.near then
        OnNear(answer.near)
        return
    end
    if not captured or type(answer) ~= 'table' or answer.bp ~= captured.bp then
        return
    end
    captured.id = answer.id
    captured.how = answer.how
    captured.none = answer.none
    if answer.id then
        captured.found = captured.found + 1
    end
    LOG('MENU BATTLE: showcase ' .. tostring(answer.bp) .. ': ' .. tostring(answer.id and (answer.how .. ' unit ' ..
        answer.id) or ('none, ' .. tostring(answer.none))))
end

--- Lets the camera go back to the fights.
function Release()
    if captured then
        heading = captured.heading
        captured = false
        last = false -- the next shot cuts to its place
        local camera = Camera()
        if camera then
            camera:EnableEaseInOut()
        end
        SelectUnits(nil)
        ConExecute('ren_SelectBoxes false')
        lastNear = {} -- the next view lists the units around its own place
        -- A unit brought in for the view goes with it.
        if InBattle() then
            SimCallback({ Func = 'ScfaBattleShowcase', Args = { release = true } })
        end
        LOG('MENU BATTLE: showcase over')
    end
end

--- Follows `unit` (a unit the player clicked in the 3D view) instead, named `name`.
function Follow(unit, name)
    if not captured or not unit or unit:IsDead() then
        return false
    end
    local blueprint = unit:GetBlueprint() or {}
    captured.id = unit:GetEntityId()
    captured.bp = string.lower(blueprint.BlueprintId or captured.bp)
    captured.name = name or captured.bp
    captured.how = 'picked'
    captured.none = nil
    captured.track = nil -- selected and followed from the next frame
    LOG('MENU BATTLE: following a unit the player picked: ' .. captured.bp .. ' ' .. tostring(captured.id))
    return true
end

--- The unit shown: { bp, name, id, how ("live", "brought", "picked"), none (why there is none), found, drawn (where
--- the game draws it this frame) }, or false.
function Captured()
    return captured
end

--- Turns (dx) and tilts (dy) the camera around the unit, in screen pixels dragged.
function Turn(dx, dy)
    if captured then
        captured.heading = captured.heading - dx * 0.008
        captured.pitch = math.max(0.12, math.min(1.45, captured.pitch + dy * 0.006))
        captured.turned = GetSystemTimeSeconds()
    end
end

--- Zooms in (steps > 0) or out.
function Zoom(steps)
    if captured then
        local factor = steps > 0 and 0.85 or 1 / 0.85
        captured.wanted = math.max(8, math.min(400, captured.wanted * factor))
    end
end

--- Every frame while a unit is shown (the launcher's watch layer calls it): the camera on the unit. A unit that died
--- is replaced by another one of its kind.
function FollowFrame(delta)
    if not captured then
        return
    end
    local camera = Camera()
    if not camera then
        return
    end
    if captured.pick and captured.pick.ids then
        MatchPick()
    end
    if captured.at and (not captured.nearAsked or GetSystemTimeSeconds() - captured.nearAsked > 0.5) then
        AskNear()
    end
    local unit = captured.id and GetUnitById(captured.id)
    if not unit or unit:IsDead() then
        -- It died: another one soon (of the kind followed). None in the battle: asked again now and then. No answer
        -- yet: asked again late.
        local wait = (captured.id and kAskAgainSeconds) or (captured.none and 10) or 5
        if GetSystemTimeSeconds() - captured.asked > wait then
            Ask()
        end
        return
    end
    -- Circles slowly unless the player turned it in the last 3 s.
    if not captured.turned or GetSystemTimeSeconds() - captured.turned > 3 then
        captured.heading = captured.heading + delta * kTurnPerSecond
    end
    captured.zoom = captured.zoom + (captured.wanted - captured.zoom) * math.min(1, delta * 6)
    -- The unit's position moves on only with the sim's ticks (ten a second), and the camera following those steps
    -- jumped. The game draws a unit between its last two ticks' positions; the camera aims where it is drawn.
    local now = GetSystemTimeSeconds()
    local raw = unit:GetPosition()
    local track = captured.track
    if not track or track.id ~= captured.id then
        track = { id = captured.id, prev = raw, cur = raw, at = now, step = 0.1 }
        captured.track = track
        -- Shown as the game shows a chosen unit: its selection box.
        SelectUnits({ unit })
        ConExecute('ren_SelectBoxes true')
    elseif raw[1] ~= track.cur[1] or raw[2] ~= track.cur[2] or raw[3] ~= track.cur[3] then
        track.step = math.max(0.05, math.min(0.3, now - track.at))
        track.prev, track.cur, track.at = track.cur, raw, now
    end
    local t = math.min(1, (now - track.at) / track.step)
    local drawn = Vector(track.prev[1] + (track.cur[1] - track.prev[1]) * t,
        track.prev[2] + (track.cur[2] - track.prev[2]) * t, track.prev[3] + (track.cur[3] - track.prev[3]) * t)
    captured.drawn = drawn
    -- Each frame's move closes on its aim over kFollowSeconds, so the camera trails a moving unit by its speed times
    -- that (an aircraft: two units, much of the view from close by); aimed that much ahead, it is on the unit.
    local lead = kFollowSeconds / track.step
    local position = Vector(drawn[1] + (track.cur[1] - track.prev[1]) * lead,
        drawn[2] + (track.cur[2] - track.prev[2]) * lead, drawn[3] + (track.cur[3] - track.prev[3]) * lead)
    -- The camera aims at the ground, so a unit above it (an aircraft) sat above the middle of the view, small and far.
    -- Aimed instead where the line from the eye through the unit meets the ground (h / tan(pitch) further along the
    -- heading; the view's direction is sin(heading) x, cos(heading) z), and backed off by the length of that line below
    -- the unit (h / sin(pitch)), the unit is in the middle at the chosen distance.
    local zoom = captured.zoom
    local focus = camera:GetFocusPosition()
    local ground = focus and focus[2] or position[2]
    local height = position[2] - ground
    if height > 1.5 then
        local pitch = math.max(0.15, captured.pitch)
        local reach = height / math.tan(pitch)
        position = Vector(position[1] + math.sin(captured.heading) * reach, ground,
            position[3] + math.cos(captured.heading) * reach)
        zoom = zoom + height / math.sin(pitch)
    end
    -- A short timed move each frame, not SnapTo: outside a timed move the camera takes its pitch from the zoom and
    -- keeps the view where the last move left it. Without easing (Capture) it closes in at an even pace.
    camera:MoveTo(position, { captured.heading, captured.pitch, 0 }, zoom, kFollowSeconds)
    captured.at = position
end

-- The player doesn't move the battle's camera: the cursor at a window edge and the arrow keys panned it away from the
-- shots behind the launcher. FAF gives every world view these camera commands when it makes one, so this runs again
-- while the battle lasts. The director's moves (MoveTo) don't go through them.
local function NoPlayerCamera()
    local WorldView = import('/lua/ui/game/worldview.lua')
    for _, view in { WorldView.viewLeft, WorldView.viewRight } do
        if view then
            view:GetsGlobalCameraCommands(false)
        end
    end
end

-- The game's HUD stays hidden (its opening animations show parts again in the first seconds), and the camera the
-- player's.
local function HideHud()
    local GameMain = import('/lua/ui/game/gamemain.lua')
    local hideHud = rawget(GameMain, 'ScfaBattleHideHud')
    local tick = 0
    while InBattle() do
        WaitSeconds(1)
        tick = tick + 1
        if not InBattle() then
            return
        end
        NoPlayerCamera()
        if tick <= 20 and hideHud and hideHud() then
            LOG('MENU BATTLE: the HUD showed again; hidden')
        end
    end
end

-- Builds the launcher over the battle's game, with the black layer the camera's cuts dip through; `withCover` also
-- puts up the opaque cover the opening shot fades away. Errors go to the caller.
local function PlaceLauncher(withCover)
    -- Added in our engine implementation (issue #729): a language chosen while the battle loaded, which this state
    -- read before, applies before the launcher looks up its text.
    local caught, why = pcall(function() import('/scfa/modules/lua/ui/language.lua').CatchUp() end)
    if not caught then
        WARN('MENU BATTLE: ' .. tostring(why))
    end
    local Launcher = import('/scfa/modules/lua/ui/launcher/launcher.lua')
    Launcher.CreateUI(nil)
    -- Over the game's own controls (some draw above a plain screen group), under in-game dialogs (5000).
    local launcher = Launcher.Current()
    if launcher and launcher.root then
        local frame = GetFrame(0)
        local root = launcher.root
        root.Depth:Set(function() return frame.Depth() + 1000 end)
        local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
        -- Between the world and the pages (the dim is at the root's own depth, the pages 10 above it).
        dip = Theme.Fill(root, 'ff000000')
        dip.Depth:Set(function() return root.Depth() + 4 end)
        dip:SetAlpha(0)
        if withCover then
            cover = Theme.Fill(root, Theme.Colors.page)
            cover.Depth:Set(function() return root.Depth() + 5 end)
        end
    end
    return launcher
end

--- The battle's HUD hidden again after a window resize or a launcher rebuild, either of which can show parts of it
--- (its order buttons came through the launcher's see-through pages).
function KeepHudHidden()
    if not InBattle() then
        return
    end
    local hideHud = rawget(import('/lua/ui/game/gamemain.lua'), 'ScfaBattleHideHud')
    if hideHud then
        local ok, why = pcall(hideHud, true)
        if not ok then
            WARN('MENU BATTLE: the HUD could not be hidden again: ' .. tostring(why))
        end
    end
end

local rebuildWaiting = false

--- The UI scale or the language changed over the battle (uiscale.lua): the launcher is built again at the new scale
--- or in the new language, as the front end is then, since its sizes, pictures and text were made when it was built.
--- It waits while a screen or dialog of the launcher is open, which a rebuild would close; the short first wait makes
--- a dragged window edge one rebuild. False outside the battle.
function RebuildLauncher()
    if not InBattle() then
        return false
    end
    if rebuildWaiting then
        return true
    end
    rebuildWaiting = true
    ForkThread(function()
        WaitSeconds(0.25)
        local Launcher = import('/scfa/modules/lua/ui/launcher/launcher.lua')
        local old = Launcher.Current()
        while InBattle() and old and old.Busy and old:Busy() do
            WaitSeconds(0.5)
            old = Launcher.Current()
        end
        rebuildWaiting = false
        if not InBattle() or not old then
            return
        end
        local watching, unit = old.watching, old.watchingUnit
        LOG('MENU BATTLE: the UI scale or the language changed; building the launcher again')
        local ok, why = pcall(PlaceLauncher, cover and true or false)
        if not ok then
            WARN('MENU BATTLE: the launcher failed over the battle: ' .. tostring(why))
            ExitGame()
            return
        end
        KeepHudHidden()
        local launcher = Launcher.Current()
        if watching and launcher and launcher.WatchBattle then
            launcher:WatchBattle(true, unit)
        end
    end)
    return true
end

--- In the battle's game UI (the gamemain hook): the HUD goes, the launcher comes over the world as it was, the
--- camera starts.
function OnGameUI()
    local ok, why = pcall(PlaceLauncher, true)
    if not ok then
        WARN('MENU BATTLE: the launcher failed over the battle: ' .. tostring(why))
        ExitGame()
        return
    end
    local launcher = why
    local starts = Starts()
    starts.shown = true
    starts.failed = 0
    SetFrontEndData(kStartsKey, starts)
    -- A picture, not a game: no health bars, selection boxes or strategic icons (FAF's loading screen turns them on
    -- for every game, and the front end does when the battle is over).
    ConExecute('UI_RenderUnitBars false')
    ConExecute('ren_SelectBoxes false')
    ConExecute('UI_NisRenderIcons false')
    NoPlayerCamera()
    -- Sound only: an error here must not cost the battle its camera or the HUD hiding.
    local silentOk, silentWhy = pcall(SilenceBattle)
    if not silentOk then
        WARN('MENU BATTLE: its sound could not be turned down: ' .. tostring(silentWhy))
    end
    ForkThread(Director)
    ForkThread(HideHud)
    -- The launcher covers it now: fewer frames, a smaller render scale (Watch the battle draws it in full).
    local watching = launcher and launcher.watching
    Backdrop(not watching)
    LOG('MENU BATTLE: the launcher is over the battle')
end
