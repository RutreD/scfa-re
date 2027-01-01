-- The benchmark (issue #1355), which Options > Video or /benchmark starts as a sandbox game of its own (game option
-- ScfaBenchmark, launcher.lua's StartBenchmark): two battles of a fixed size (/scfa/modules/lua/sim/benchmark.lua), a
-- camera that takes the same way over each in the same time, and a window with what the frames came to. The engine
-- counts the frames and lifts the frame rate limit and vertical sync meanwhile (moho/render/Benchmark.h); all other
-- options are the player's, as they are what is being measured.

local Group = import('/lua/maui/group.lua').Group
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Prefs = import('/lua/user/prefs.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local C = Theme.Colors
local Scale = Theme.Scale
local T = Lang.T

local kSettleSeconds = 5 -- before a scene counts: its shaders and textures load, and its units meet
local kLastKey = 'scfa_benchmark_last' -- the profile's last result: { fps1, fps2, setup }
local kTries = 3         -- a scene whose window was hidden meanwhile is measured again
local kFullTicks = 9.5   -- game ticks a second; below this the game itself ran slow (it makes 10)

-- The camera's way over each scene: { heading, pitch, zoom, seconds }, from the first to the last.
local kWay = {
    { 0.4, 1.0, 110, 0 },
    { 1.1, 0.7, 60, 7 },  -- down and around the fight
    { 1.9, 0.5, 38, 6 },  -- low among the units
    { 2.6, 1.1, 170, 7 }, -- up, with the shores in sight
}

local layer = false -- the caption while it runs, then the result's window
local cover = false -- over the view while it runs: takes every key, wheel turn and touch, so that nothing moves the camera
local scene = false -- the sim's newest scene
local run = 0       -- counts the runs: a thread of an older one ends

--- The sim's answer (UserSync): the scene that stands now.
function OnScene(what)
    scene = what
end

local function Back()
    run = run + 1
    ScfaBenchmark_Stop()
    if HasCommandLineArg('/benchmark') then
        LOG('BENCHMARK: the game closes')
        ExitApplication()
        return
    end
    LOG('BENCHMARK: back to the launcher')
    ExitGame()
end

--- Whether the player's input reaches the view. While it doesn't, Esc is all that does something.
local function SetInput(on)
    if cover then
        cover:Destroy()
        cover = false
    end
    if not on then
        local root = GetFrame(0)
        cover = Group(root)
        LayoutHelpers.FillParent(cover, root)
        cover.Depth:Set(function() return root.Depth() + 400 end)
        import('/lua/ui/uiutil.lua').MakeInputModal(cover, nil, Back)
    end
end

local function Clear()
    if layer then
        layer:Destroy()
        layer = false
    end
end

--- Puts `text` on a small panel at the top while the benchmark runs.
local function Caption(text)
    Clear()
    local root = GetFrame(0)
    layer = Theme.Panel(root, C.panel, C.line, 'pop')
    layer.Depth:Set(function() return root.Depth() + 500 end)
    local title = Theme.Text(layer, text, 14, C.text, true)
    local hint = Theme.Text(layer, Theme.Touch() and T('Back stops it.') or T('Esc stops it.'), 11, C.muted)
    layer.Width:Set(function() return math.max(title.Width(), hint.Width()) + Scale(36) end)
    layer.Height:Set(function() return title.Height() + hint.Height() + Scale(24) end)
    layer.Top:Set(function() return root.Top() + Scale(20) end)
    LayoutHelpers.AtHorizontalCenterIn(layer, root)
    title.Top:Set(function() return layer.Top() + Scale(10) end)
    LayoutHelpers.AtHorizontalCenterIn(title, layer)
    hint.Top:Set(function() return title.Bottom() + Scale(4) end)
    LayoutHelpers.AtHorizontalCenterIn(hint, layer)
end

local function LimitText(limit)
    if limit == 'card' then
        return T('graphics card')
    elseif limit == 'processor' then
        return T('processor')
    elseif limit == 'display' then
        return T('display')
    end
    return T('not known')
end

--- The part of the setup a result belongs to: renderer, window and the share the world is drawn at.
local function Setup(result)
    local root = GetFrame(0)
    return string.format('%s, %d x %d, %d %%', result.renderer or '?', root.Width(), root.Height(),
        math.floor((result.worldShare or 1) * 100 + 0.5))
end

--- The result's window: `results`, one for each scene.
local function ShowResults(results)
    Clear()
    local root = GetFrame(0)
    layer = Theme.Panel(root, C.panel, C.line, 'pop')
    layer.Depth:Set(function() return root.Depth() + 500 end)
    LayoutHelpers.SetWidth(layer, 560)
    -- not in the middle: the height is what the rows come to, and they stand below the top
    layer.Top:Set(function() return math.floor(root.Top() + root.Height() * 0.15) end)
    LayoutHelpers.AtHorizontalCenterIn(layer, root)

    local left, first, second = 24, 290, 420
    local title = Theme.Text(layer, T('Benchmark'), 20, C.text, true)
    LayoutHelpers.AtLeftTopIn(title, layer, left, 18)
    local card = Theme.Cell(layer, 12, C.muted)
    card.Left:Set(title.Left)
    card.Right:Set(function() return layer.Right() - Scale(left) end)
    card.Top:Set(function() return title.Bottom() + Scale(4) end)
    local setup = Setup(results[1])
    Theme.SetText(card, (results[1].card or '?') .. '  -  ' .. setup)

    local above = card
    local function Row(name, values, color, gap)
        local over = above
        local label = Theme.Text(layer, name, 13, C.muted)
        label.Left:Set(title.Left)
        label.Top:Set(function() return over.Bottom() + Scale(gap or 10) end)
        for i, text in values do
            local x = i == 1 and first or second
            local value = Theme.Text(layer, text, 13, color or C.text, true)
            value.Left:Set(function() return layer.Left() + Scale(x) end)
            value.Top:Set(label.Top)
        end
        above = label
    end
    local function Each(show)
        return { show(results[1]), show(results[2]) }
    end
    Row('', { T('Usual battle'), T('Large battle') }, C.accent, 18)
    Row(T('Units'), Each(function(r) return tostring(r.units) end))
    Row(T('Frames per second'), Each(function(r) return string.format('%.1f', r.fps) end), C.gold)
    Row(T('99 of 100 frames reach'), Each(function(r) return string.format('%.1f', r.lowFps) end))
    Row(T('Longest frame'), Each(function(r) return T('%.0f ms', r.longestMs) end))
    Row(T('Held back by'), Each(function(r) return LimitText(r.limit) end))
    local slow = results[1].ticks < kFullTicks or results[2].ticks < kFullTicks
    if slow then
        Row(T('Game speed'), Each(function(r) return string.format('%d %%', math.floor(r.ticks * 10 + 0.5)) end), C.bad)
    end
    local last = Prefs.GetFromCurrentProfile(kLastKey)
    if type(last) == 'table' and tonumber(last.fps1) and tonumber(last.fps2) then
        Row(T('Frames per second last time'), { string.format('%.1f', last.fps1), string.format('%.1f', last.fps2) },
            C.muted, 18)
        if last.setup ~= setup then
            local note = Theme.Cell(layer, 11, C.subtle)
            local over = above
            note.Left:Set(title.Left)
            note.Right:Set(card.Right)
            note.Top:Set(function() return over.Bottom() + Scale(4) end)
            Theme.SetText(note, T('Last time with: %s', tostring(last.setup)))
            above = note
        end
    end
    Prefs.SetToCurrentProfile(kLastKey, { fps1 = results[1].fps, fps2 = results[2].fps, setup = setup })

    local back = Theme.Button(layer, T('Back to launcher'), Back, 'primary', { icon = 'arrowLeft', width = 260 })
    local again = Theme.Button(layer, T('Run again'), function() Start() end, 'secondary',
        { icon = 'refresh', width = 160 })
    local over = above
    back.Right:Set(card.Right)
    back.Top:Set(function() return over.Bottom() + Scale(22) end)
    again.Right:Set(function() return back.Left() - Scale(10) end)
    again.Top:Set(back.Top)
    layer.Height:Set(function() return back.Bottom() - layer.Top() + Scale(20) end)
end

--- Waits by the clock, as the camera moves by it. FAF's WaitSeconds waits for as many frames as the time had before,
--- which is longer once the frames get slower.
local function WaitClock(seconds)
    local till = GetSystemTimeSeconds() + seconds
    while GetSystemTimeSeconds() < till do
        WaitFrames(1)
    end
end

--- Scene `index`: set up, left to settle, then counted while the camera goes its way. Nil when the sim made none.
local function Measure(index)
    scene = false
    SimCallback({ Func = 'ScfaBenchmark', Args = { scene = index } })
    local waited = 0
    while not (scene and scene.scene == index) do
        WaitSeconds(0.1)
        waited = waited + 0.1
        if waited > 20 then
            return nil
        end
    end
    local camera = GetCamera('WorldCamera')
    local place = Vector(scene.x, scene.y, scene.z)
    local function Go(point)
        camera:MoveTo(place, { point[1], point[2], 0 }, point[3], point[4])
    end
    Go(kWay[1])
    WaitClock(kSettleSeconds)
    local tick, clock = GameTick(), GetSystemTimeSeconds()
    ScfaBenchmark_Measure(true)
    for i, point in kWay do
        if i > 1 then
            Go(point)
            WaitClock(point[4])
        end
    end
    local result = ScfaBenchmark_Measure(false)
    if not result or result.frames == 0 then
        return nil
    end
    if result.hidden then
        LOG('BENCHMARK: scene ' .. index .. ' does not count: the window was hidden meanwhile')
        return result
    end
    result.units = scene.units
    result.ticks = (GameTick() - tick) / math.max(0.1, GetSystemTimeSeconds() - clock)
    LOG(string.format('BENCHMARK: scene %d: %d units, %.1f FPS, 1 %% low %.1f FPS, longest frame %.1f ms, ' ..
        '%d frames in %.1f s, waited for the card %.0f %%, held back by the %s, %.1f ticks a second, %s, %s', index,
        result.units, result.fps, result.lowFps, result.longestMs, result.frames, result.seconds,
        result.cardWait * 100, result.limit, result.ticks, tostring(result.card), Setup(result)))
    return result
end

--- One run of both scenes, then the result; with /benchmark on the command line the game closes after it.
function Start()
    run = run + 1
    local mine = run
    ForkThread(function()
        local results = {}
        if not ScfaBenchmark_Start() then
            WARN('BENCHMARK: no renderer to measure')
        end
        SetInput(false)
        for index = 1, 2 do
            Caption(T('Benchmark: battle %d of 2', index))
            local result
            for _ = 1, kTries do
                result = Measure(index)
                if mine ~= run then
                    return
                end
                if not (result and result.hidden) then
                    break
                end
            end
            if not result or result.hidden then
                WARN('BENCHMARK: scene ' .. index .. ' gave no result')
                Back()
                return
            end
            table.insert(results, result)
        end
        ScfaBenchmark_Stop()
        SetInput(true)
        SimCallback({ Func = 'ScfaBenchmark', Args = { scene = 0 } })
        ShowResults(results)
        LOG('BENCHMARK: done')
        if HasCommandLineArg('/benchmark') then
            WaitSeconds(3)
            ExitApplication()
        end
    end)
end

--- The benchmark's game shows its interface (gamemain.lua): without the game's own, and the first run begins.
function Open()
    Theme.UseGameSkin()
    import('/lua/ui/uimain.lua').SetEscapeHandler(Back)
    ForkThread(function()
        local HideHud = import('/lua/ui/game/gamemain.lua').ScfaBattleHideHud
        local camera = GetCamera('WorldCamera')
        camera:UseSystemClock()
        camera:EnableEaseInOut()
        local view = import('/lua/ui/game/worldview.lua').viewLeft
        if view then
            view:LockInput()
        end
        while GameTick() < 20 do
            WaitSeconds(0.1)
        end
        HideHud()
        Start()
        -- the game's opening animations and a resized window show parts of it again
        while true do
            WaitSeconds(0.5)
            HideHud()
        end
    end)
end
