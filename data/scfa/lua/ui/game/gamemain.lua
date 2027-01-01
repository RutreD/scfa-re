-- Engine hook (data/scfa, mounted by the engine at /scfa and registered
-- as a hook directory): appended to /lua/ui/game/gamemain.lua.
--
-- A replay gets the timeline bar. The engine's own modules lie under /scfa/modules, a
-- path no FAF file has, so they are never taken as hooks of FAF's files. FAF's Lua may
-- carry the timeline itself (issue #327, /lua/ui/game/replay_timeline.lua); its own
-- CreateUI then makes the bar, so this doesn't.

-- Issue #1186: at the start of a match FAF set the shortest frame from its Frametime option, or to 100 frames a second,
-- whatever the display could do. Frame rate limit alone decides now, before a match and in it.
function AdjustFrameRate()
end

-- Issue #477: in a replay, a pause the pause button didn't ask for (FAF's desync dialog calls
-- SessionRequestPause, so does the chat's /pause) stops only this viewer and never shows up as
-- Sync.PausedBy, the one way the button learns of a pause. The button then showed the other state
-- and each click did the opposite of what it showed. The engine calls OnUserPause for every pause
-- and resume asked on this machine, so in a replay the button follows it. A live game's button
-- follows the sim's pause as before.
local OldOnUserPause = OnUserPause
function OnUserPause(pause)
    OldOnUserPause(pause)
    if not SessionIsReplay() then
        return
    end
    local tabs = import('/lua/ui/game/tabs.lua')
    local controls = rawget(tabs, 'controls')
    if not controls or not controls.tabs or not rawget(tabs, 'OnPause') then
        return
    end
    for _, tab in controls.tabs do
        if tab.Data and tab.Data.pause then
            if tab:IsChecked() ~= (pause and true or false) then
                tabs.OnPause(pause and true or false)
            end
            return
        end
    end
end

if not DiskGetFileInfo('/lua/ui/game/replay_timeline.lua') then
    local OldCreateUI = CreateUI
    function CreateUI(isReplay)
        OldCreateUI(isReplay)
        if isReplay then
            import('/scfa/modules/lua/ui/game/replay_timeline.lua').Create()
        end
    end
end

-- ============================================================================
-- Transport Cargo Holograms Hook
-- ============================================================================

local Holograms = nil
local function GetHolograms()
    if not Holograms then
        local ok, mod = pcall(import, '/scfa/modules/lua/ui/game/transport_holograms.lua')
        if ok and type(mod) == 'table' then
            Holograms = mod
        end
    end
    return Holograms
end

local function OnHologramBeat()
    local holo = GetHolograms()
    if holo then
        local updateFn = rawget(holo, 'Update')
        if updateFn then
            pcall(updateFn)
        end
    end
end

-- Queue editing (ui_QueueReorder) uses Shift+Alt+right-click on an order and Alt at an order's drop.
-- With FAF's "hold Alt to force attack-move" option on, Alt belongs to that order, so queue editing
-- stays off for the game.
local function QueueReorderYieldsAlt()
    local ok, options = pcall(function()
        return import('/lua/user/prefs.lua').GetFieldFromCurrentProfile('options')
    end)
    if not ok or type(options) ~= 'table' then
        return
    end
    local kind = type(ConTextMatches)
    if kind ~= 'function' and kind ~= 'cfunction' then
        return
    end
    local found, matches = pcall(ConTextMatches, 'ui_QueueReorder')
    if not found or type(matches) ~= 'table' or table.getn(matches) == 0 then
        return
    end
    if options.alt_to_force_attack_move == 'On' then
        ConExecute('ui_QueueReorder 0')
        LOG('Queue editing is off: Alt forces attack-move in this profile')
    else
        -- The switch lasts for the process: a game after the Alt option went off follows the queue
        -- editing option again. A profile that never set the option keeps queue editing off.
        ConExecute('ui_QueueReorder ' .. ((options.queue_reorder == 1) and '1' or '0'))
    end
end

local oldCreateUI = CreateUI
function CreateUI(isReplay)
    if oldCreateUI then oldCreateUI(isReplay) end
    QueueReorderYieldsAlt()
    if AddBeatFunction then
        AddBeatFunction(OnHologramBeat)
    elseif rawget(_G, 'AddBeatFunction') then
        rawget(_G, 'AddBeatFunction')(OnHologramBeat)
    end
end

-- The parts of the interface that the player moved or resized get their places (Options > Interface > Arrange the
-- interface, /scfa/modules/lua/ui/hud/places.lua).
local arrangedCreateUI = CreateUI
function CreateUI(isReplay)
    arrangedCreateUI(isReplay)
    local ok, why = pcall(function()
        import('/scfa/modules/lua/ui/hud/places.lua').Start(GetFrame(0))
    end)
    if not ok then
        WARN('HUD PLACES: ' .. tostring(why))
    end
end

local oldOnSelectionChanged = OnSelectionChanged
function OnSelectionChanged(oldSelection, newSelection, added, removed)
    if newSelection and table.getn(newSelection) > 0 then
        local holo = GetHolograms()
        local regFn = holo and rawget(holo, 'RegisterTransport')
        if regFn then
            for _, u in ipairs(newSelection) do
                if u and u.IsInCategory and u:IsInCategory('TRANSPORTATION') then
                    pcall(regFn, u)
                end
            end
        end
    end
    if oldOnSelectionChanged then
        oldOnSelectionChanged(oldSelection, newSelection, added, removed)
    end
end

-- ============================================================================
-- The launcher's changelog preview (game option ScfaPreview): the overlay that names the two copies, lists what the
-- preview shows, restarts the fight and goes back to the launcher (Esc too).
-- ============================================================================

local previewCreateUI = CreateUI
function CreateUI(isReplay)
    previewCreateUI(isReplay)
    local options = SessionGetScenarioInfo().Options or {}
    if not isReplay and type(options.ScfaPreview) == 'table' then
        local ok, why = pcall(function()
            import('/scfa/modules/lua/ui/game/unitpreview.lua').Open(options.ScfaPreview)
        end)
        if not ok then
            WARN('UNIT PREVIEW: the overlay failed: ' .. tostring(why))
        end
    end
end

-- ============================================================================
-- The launcher's background battle (game option ScfaMenuBattle): no HUD, the launcher over the world
-- (/scfa/modules/lua/ui/launcher/battle.lua).
-- ============================================================================
local function MenuBattle()
    local options = SessionGetScenarioInfo().Options or {}
    return options.ScfaMenuBattle == true or options.ScfaMenuBattle == 'true'
end
--- The benchmark's own game (game option ScfaBenchmark, /scfa/modules/lua/ui/game/benchmark.lua): no HUD either.
local function Benchmark()
    local options = SessionGetScenarioInfo().Options or {}
    return options.ScfaBenchmark == true or options.ScfaBenchmark == 'true'
end
--- No chat in this game, whose player only watches computer players (issue #1483): FAF's feed shows itself outside the
--- HUD that is hidden, and would tell of each upgrade of a commander. No window or feed is made, whoever asks for it,
--- and no line is kept. The next game has a UI state of its own.
local function NoChat()
    local ok, why = pcall(function()
        local controller = import('/lua/ui/game/chat/ChatController.lua')
        controller.Init = function() end
        controller.AppendEntry = function() end
        import('/lua/ui/game/chat/ChatInterface.lua').EnsureInstance = function() end
    end)
    if not ok then
        WARN('MENU BATTLE: the chat stays: ' .. tostring(why))
    end
end
--- The battle's HUD hidden (HideGameUI toggles: only while it shows). FAF builds and expands the HUD as the game
--- starts running, and its opening animations show parts again after that, so the battle asks for a few seconds.
--- `again`: each group is hidden even when it is, as a window resize shows panels inside a hidden group (the orders).
function ScfaBattleHideHud(again)
    if not gameUIHidden then
        HideGameUI('on')
        return true
    end
    -- Hidden by the flag, yet an opening animation may have shown a cluster again. The score panel is made after the
    -- flag is set (CreateGameInterface hides the HUD before OnFirstUpdate makes it) with its tab shown, outside both
    -- clusters: the tab stood at the top right of the battle once the launcher faded away to watch it.
    local shown = false
    local score = import('/lua/ui/game/score.lua').controls or {}
    for _, group in { controlClusterGroup, statusClusterGroup, score.collapseArrow, score.bg } do
        if group and (again or not group:IsHidden()) then
            shown = shown or not group:IsHidden()
            group:Hide()
        end
    end
    return shown
end
-- FAF selects the commander once the HUD shows, and stops trying after tick 50. The commander can't be selected from
-- tick 30, when it warps in, until about tick 51: a start that took a moment longer left it unselected.
local fafStartupSequence = StartupSequence
function StartupSequence(avatars)
    fafStartupSequence(avatars)
    while GameTick() == 0 do -- others still load; a click meanwhile may have dropped it
        WaitSeconds(0.1)
    end
    while table.empty(GetSelectedUnits() or {}) and GameTick() < 100 do
        if not gameUIHidden then
            SelectUnits(avatars)
        end
        WaitSeconds(0.1)
    end
end
local battleOnFirstUpdate = OnFirstUpdate
function OnFirstUpdate()
    battleOnFirstUpdate()
    if not SessionIsReplay() and MenuBattle() then
        ScfaBattleHideHud()
        LOG('MENU BATTLE: the HUD is hidden')
    end
end
-- The updated look's loading screen (loadingglass.lua) in place of FAF's film, its picture and its notice while other
-- players still load; FAF's own when it can't be drawn.
local function LoadingScreen(made)
    local function Open(options)
        local ok, screen, why = pcall(function()
            if not import('/scfa/modules/lua/ui/game/glasswin.lua').Available() then
                return nil
            end
            local info = rawget(_G, 'ScfaUi_LoadingInfo')
            options.info = info and info() or nil
            return import('/scfa/modules/lua/ui/game/loadingglass.lua').Open(options)
        end)
        if not ok or (not screen and why) then
            WARN('LOADING: ' .. tostring(ok and why or screen))
            return nil
        end
        return screen
    end
    -- FAF's opening animations, in its order (gamemain.lua keeps them in a local function)
    local function OpeningAnimations()
        import('/lua/ui/game/tabs.lua').InitialAnimation()
        WaitSeconds(.15)
        if not SessionIsReplay() then
            import('/lua/ui/game/economy.lua').InitialAnimation()
        end
        import('/lua/ui/game/score.lua').InitialAnimation()
        WaitSeconds(.15)
        import('/lua/ui/game/multifunction.lua').InitialAnimation()
        if not SessionIsReplay() then
            import('/lua/ui/game/avatars.lua').InitialAnimation()
        end
        import('/lua/ui/game/controlgroups.lua').InitialAnimation()
        WaitSeconds(.15)
        HideGameUI('off')
    end

    local fafStart, fafStop = made.StartLoadingDialog, made.StopLoadingDialog
    local fafWait, fafReady = made.StartWaitingDialog, made.StopWaitingDialog
    local over = nil
    made.StartLoadingDialog = function(self)
        if not Open({}) then
            return fafStart(self)
        end
        GetCursor():Hide()
        supressExitDialog = true
        ConExecute('UI_RenderUnitBars true')
        ConExecute('UI_NisRenderIcons true')
        ConExecute('ren_SelectBoxes true')
        HideGameUI('off')
        if GetNumRootFrames() > 1 then
            local logo = Bitmap(GetFrame(1), UIUtil.UIFile('/marketing/splash.dds'))
            LayoutHelpers.FillParent(logo, GetFrame(1))
        end
    end
    made.StopLoadingDialog = function(self)
        over = Open({
            over = true,
            onOpening = function()
                if not import('/lua/ui/campaign/campaignmanager.lua').campaignMode then
                    ForkThread(OpeningAnimations)
                end
            end,
        })
        if not over then
            return fafStop(self)
        end
        GetCursor():Show()
        FlushEvents()
    end
    made.StartWaitingDialog = function(self)
        if over and not IsDestroyed(over.root) then
            over.Wait(true)
        else
            fafWait(self)
        end
    end
    made.StopWaitingDialog = function(self)
        if over and not IsDestroyed(over.root) then
            over.Wait(false)
        end
        fafReady(self) -- closes FAF's notice if it was used, and drops the clicks made meanwhile
    end
end

-- No loading screen for the battle: while it loads (the user Lua state, which started it) the provider builds the
-- launcher where FAF plays its loading movie; when the game's UI comes (the session's state) it skips FAF's "IN
-- TRANSIT" picture and the HUD's opening animations, which would show the HUD again.
local battleCreateWldUIProvider = CreateWldUIProvider
function CreateWldUIProvider()
    local Battle = import('/scfa/modules/lua/ui/launcher/battle.lua')
    import('/scfa/modules/lua/ui/uiscale.lua').BeginScreen(Battle.Loading() or Battle.InBattle())
    battleCreateWldUIProvider()
    local made = provider
    if not made then
        return
    end
    if Battle.Loading() then
        local fafStart = made.StartLoadingDialog
        made.StartLoadingDialog = function(self)
            supressExitDialog = true
            if not Battle.OnLoadingDialog() then
                fafStart(self) -- the launcher failed: FAF's loading screen after all
            end
        end
        made.UpdateLoadingDialog = function(self, elapsedTime)
        end
        return
    end
    local ok, battle = pcall(MenuBattle)
    if ok and battle then
        made.StopLoadingDialog = function(self)
            GetCursor():Show()
        end
    else
        import('/scfa/modules/lua/ui/windowedmenu.lua').RestoreForGame()
        LoadingScreen(made)
    end
end

local battleCreateUI = CreateUI
function CreateUI(isReplay)
    local menuBattle = not isReplay and MenuBattle()
    if not menuBattle then
        local ok, why = pcall(function() import('/scfa/modules/lua/ui/game/panelmotion.lua').Install() end)
        if not ok then
            WARN('PANEL MOTION: ' .. tostring(why))
        end
    end
    import('/scfa/modules/lua/ui/uiscale.lua').BeginScreen(menuBattle)
    -- the remastered look's "In replays" turns smooth interface text on in a replay only
    pcall(function() import('/scfa/modules/lua/ui/interfacetext.lua').Apply() end)
    if menuBattle or (not isReplay and Benchmark()) then
        NoChat() -- before FAF's makes the chat
    end
    battleCreateUI(isReplay)
    if menuBattle then
        local ok, why = pcall(function()
            import('/scfa/modules/lua/ui/launcher/battle.lua').OnGameUI()
        end)
        if not ok then
            WARN('MENU BATTLE: ' .. tostring(why))
        end
    else
        -- A game after the battle (a FAF match ends it from the launcher): the volumes it turned down come back.
        local ok, why = pcall(function()
            import('/scfa/modules/lua/ui/launcher/battle.lua').OnOtherGameUI()
        end)
        if not ok then
            WARN('MENU BATTLE: ' .. tostring(why))
        end
    end
end

-- ============================================================================
-- Multiplayer saves (issue #575): the vote panel watches the engine's save vote during a multiplayer game.
-- ============================================================================
local saveVoteCreateUI = CreateUI
function CreateUI(isReplay)
    saveVoteCreateUI(isReplay)
    if not isReplay then
        local ok, why = pcall(function()
            import('/scfa/modules/lua/ui/game/savevote.lua').Start()
        end)
        if not ok then
            WARN('SAVE VOTE: ' .. tostring(why))
        end
    end
end

-- ============================================================================
-- Touch screens (issue #480, docs/playing/TOUCH_CONTROLS.md): each game says whose its fingers are, the menus' for the
-- launcher's background battle, the game's otherwise. The touch scheme Griff follows the game's UI at the HUD's factor:
-- its module reports the selection for Griff's handle each frame and shows Griff's pieces in FAF's UI while a touch
-- screen plays with Griff (Griff_Wanted). A desktop has no touch layer (Touch_Screen), so Griff's module doesn't start
-- there: no frame updates, no command-mode behaviour, no wrapped order calls.
-- ============================================================================
local touchCreateUI = CreateUI
function CreateUI(isReplay)
    local menuBattle = not isReplay and MenuBattle()
    local touchScreen = rawget(_G, 'Touch_Screen') and Touch_Screen()
    if touchScreen and rawget(_G, 'Touch_SetFingers') then
        Touch_SetFingers(menuBattle or Benchmark())
    end
    touchCreateUI(isReplay)
    if menuBattle or not touchScreen or not rawget(_G, 'Griff_Box') or Benchmark() then
        return
    end
    local ok, why = pcall(function()
        Touch_SetHud(import('/lua/maui/layouthelpers.lua').GetPixelScaleFactor())
        import('/scfa/modules/lua/ui/griff/griff.lua').Start(GetGameParent())
    end)
    if not ok then
        WARN('Griff: ' .. tostring(why))
    end
end

-- ============================================================================
-- The sim speed (issue #779): a game, not a replay or the launcher's background battle, tells the engine its map size,
-- armies and AI, so that at its end the engine can compare it with reference games like it and refine this PC's curve
-- (/scfa/modules/lua/ui/lobby/simspeed.lua).
-- ============================================================================
local simSpeedCreateUI = CreateUI
function CreateUI(isReplay)
    simSpeedCreateUI(isReplay)
    if isReplay or MenuBattle() or Benchmark() then
        return
    end
    local ok, why = pcall(function() import('/scfa/modules/lua/ui/lobby/simspeed.lua').NoteGame() end)
    if not ok then
        WARN('sim speed: ' .. tostring(why))
    end
end

-- ============================================================================
-- The benchmark: its caption, camera and result over a game without a HUD.
-- ============================================================================
local benchmarkCreateUI = CreateUI
function CreateUI(isReplay)
    benchmarkCreateUI(isReplay)
    if not isReplay and Benchmark() then
        local ok, why = pcall(function() import('/scfa/modules/lua/ui/game/benchmark.lua').Open() end)
        if not ok then
            WARN('BENCHMARK: ' .. tostring(why))
        end
    end
end

-- ============================================================================
-- The performance panel is drawn by the engine (moho/render/PerformancePanel.cpp), which has no way to the interface's
-- font and the faction's colours: it is told them once, when the game's interface is there.
-- ============================================================================
local performanceCreateUI = CreateUI
function CreateUI(isReplay)
    performanceCreateUI(isReplay)
    local ok, why = pcall(function() import('/lua/debug/uidebug.lua').StylePerformancePanel() end)
    if not ok then
        WARN('performance panel: ' .. tostring(why))
    end
end

-- ============================================================================
-- UI mods that size the economy panel in plain pixels (Supreme Score Board) get those sizes scaled with UI Scale
-- (/scfa/modules/lua/ui/game/rawsizes.lua).
-- ============================================================================
local rawSizesCreateUI = CreateUI
function CreateUI(isReplay)
    rawSizesCreateUI(isReplay)
    local ok, why = pcall(function() import('/scfa/modules/lua/ui/game/rawsizes.lua').Install() end)
    if not ok then
        WARN('raw sizes: ' .. tostring(why))
    end
end

-- ============================================================================
-- A phone-sized window (theme.lua Low: under 600 layout units high) with the updated visuals: the score board and the
-- minimap's button panel start folded behind their edge tabs once the game has run 3 s (after FAF's opening
-- animations, which expand them as the game starts running), so the battle
-- keeps most of the screen; a tab brings each back. The score's own setting (scoreoverlay) is kept as it was, so a
-- larger window's next game opens as before. The original look is unchanged.
-- ============================================================================
local phoneOnFirstUpdate = OnFirstUpdate
function OnFirstUpdate()
    phoneOnFirstUpdate()
    if MenuBattle() or Benchmark() then
        return
    end
    local ok, low = pcall(function()
        return import('/scfa/modules/lua/ui/remaster/remaster.lua').Enabled() and
            import('/scfa/modules/lua/ui/launcher/theme.lua').Low()
    end)
    if not (ok and low) then
        return
    end
    ForkThread(function()
        -- FAF expands the HUD as the game starts running: fold after that, 3 s of game time in
        while GameTick() < 30 do
            WaitSeconds(0.5)
        end
        WaitSeconds(1)
        local folded, why = pcall(function()
            local Prefs = import('/lua/user/prefs.lua')
            local scoreShown = Prefs.GetFieldFromCurrentProfile('scoreoverlay')
            local score = import('/lua/ui/game/score.lua')
            if score.controls and score.controls.bg and not score.controls.bg:IsHidden() then
                score.ToggleScoreControl(false)
            end
            Prefs.SetToCurrentProfile('scoreoverlay', scoreShown)
            local mfd = import('/lua/ui/game/multifunction.lua')
            if mfd.controls and mfd.controls.bg and not mfd.controls.bg:IsHidden() then
                mfd.ToggleMFDPanel(false)
            end
        end)
        LOG(folded and 'PHONE HUD: score and minimap panel folded' or ('PHONE HUD: ' .. tostring(why)))
    end)
end

-- The updated look's panels slide back in when the interface returns (panelmotion.lua).
local motionHideGameUI = HideGameUI
function HideGameUI(state)
    if gameParent and gameUIHidden and not MenuBattle() and not Benchmark() then
        import('/scfa/modules/lua/ui/game/panelmotion.lua').Return(function() motionHideGameUI(state) end)
    else
        motionHideGameUI(state)
    end
end
