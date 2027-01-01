-- Remastered UI look (Options > Interface): the screen while a game loads, as the design draws it (windows.js loading()):
-- the map with who starts where, the players with their sides, a light that runs while the game works, and a hint. What
-- is loading comes from the engine (ScfaUi_LoadingInfo), so every way into a game has it. The gamemain hook opens it in
-- place of FAF's film; the game's own Lua state takes over at the end of the load and shows the same screen again
-- (`o.over`), which stays while other players still load and then fades into the battle.

local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Group = import('/lua/maui/group.lua').Group
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local LazyVar = import('/lua/lazyvar.lua')
local Prefs = import('/lua/user/prefs.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Anim = import('/scfa/modules/lua/ui/launcher/anim.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
local UiScale = import('/scfa/modules/lua/ui/uiscale.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')

local P = Vector.Parts
local kUnits = 0.8 -- the design's pixels are screen pixels at UI scale 1.25
local kWidth, kMap, kRow = 1000, 400, 32
-- A start place's mark: its height, the room kept round it and the smallest scale it is drawn at.
local kMarkHigh, kMarkGap, kMarkLeast = 22, 3, 0.6
local kGood = 'ff7ddc8a'
local kTipSeconds = 7
local kWaitSeconds = 1.5 -- with players still loading, the picture behind the window goes after this long
local kHoldSeconds = 0.6 -- the battle runs under the screen this long before it fades: its first frames are uneven
local current = false

--- The screen up now, or false.
function Current()
    return current
end

-- Whether the options keep the start places a secret until the players meet: random or balanced without "revealed".
local function SecretStarts(options)
    local spawn = options and options.TeamSpawn or 'fixed'
    return spawn ~= 'fixed' and not string.find(tostring(spawn), 'reveal', 1, true)
end

-- The name of the game's own mission on `map`: its map calls itself "X1CA_001", its operation file has the name.
local function MissionName(map)
    local _, _, folder, key = string.find(map or '', '^(.*/)([^/]+)%.scmap$')
    local file = key and folder .. key .. '_operation.lua'
    if not file or not DiskGetFileInfo(file) then
        return nil
    end
    local ok, operation = pcall(import, file)
    local name = ok and operation.operationData and operation.operationData.long_name
    -- "Operation: Dawn" is called Dawn, as on the Campaign page
    return name and (string.gsub(LOC(name), '^[^:]+:%s*', ''))
end

-- The number of each start place of the map by its army's name: its place in the map's list, which is the lobby's slot.
local function StartNumbers(scenario)
    local setup = scenario and scenario.Configurations and scenario.Configurations.standard
    for _, team in setup and setup.teams or {} do
        if team.name == 'FFA' then
            local numbers = {}
            for number, army in team.armies or {} do
                numbers[army] = number
            end
            return numbers
        end
    end
    return {}
end

--- What the screen shows of `info` (ScfaUi_LoadingInfo's table, or nil): { title, kind, scenario, rows }, a row being
--- { name, color, faction (1-based, nil: random), team, army, human, known, number } with `known` false for a start
--- place the players don't know yet, which then has no `number` (the lobby's slot) either. In two teams the first
--- team's rows come first; `columns` true then gives each its column.
function Model(info, colors)
    if not info then
        return { title = LOC('<LOC scfa_load_0001>Loading'), rows = {} }
    end
    local scenario = info.scenario
    local name = scenario and scenario.name and LOC(scenario.name) or LOC('<LOC scfa_load_0001>Loading')
    local model = { title = name, scenario = scenario, rows = {} }
    if info.replay then
        model.kind = LOC('<LOC scfa_load_0002>Replay')
    elseif info.saved then
        model.kind = LOC('<LOC scfa_load_0003>Saved game')
    elseif scenario and (scenario.type == 'campaign' or scenario.type == 'campaign_coop') then
        model.kind = LOC('<LOC scfa_load_0004>Mission')
        model.title = MissionName(scenario.map) or name
        return model -- its armies are the mission's own affair
    end
    local numbers = StartNumbers(scenario)
    local mine
    for index, army in info.armies or {} do
        if not army.Civilian then
            local row = { name = army.PlayerName or army.ArmyName or '', team = army.Team or 1, index = index,
                color = colors[army.PlayerColor or 0] or 'ffffffff', army = army.ArmyName, human = army.Human and true or false,
                faction = army.Faction, known = true, number = numbers[army.ArmyName or ''] }
            if not row.human and army.AIPersonality and row.name == '' then
                row.name = LOC('<LOC lobui_0432>AI')
            end
            table.insert(model.rows, row)
            if row.human and row.name == info.player then
                mine = row
            end
        end
    end
    local secret = not info.replay and SecretStarts(scenario and scenario.Options)
    local teams, count = {}, 0
    for _, row in model.rows do
        if secret then
            row.known = row == mine or (mine ~= nil and mine.team > 1 and row.team == mine.team)
            row.number = row.known and row.number or nil
        end
        if not teams[row.team] then
            count = count + 1
        end
        teams[row.team] = (teams[row.team] or 0) + 1
    end
    -- the list's order would tell the start places as well
    table.sort(model.rows, function(a, b)
        if a.team ~= b.team then
            return a.team < b.team
        elseif secret and a.name ~= b.name then
            return a.name < b.name
        end
        return a.index < b.index
    end)
    model.columns = count == 2 and not teams[1]
    return model
end

--- Where row `i` of the model stands: column 0 or 1 and its line from 0; and how many lines there are.
function Places(model)
    local places, lines = {}, 0
    local at = { 0, 0 }
    for i, row in model.rows do
        local column
        if model.columns then
            column = row.team == model.rows[1].team and 0 or 1
        else
            column = math.mod(i - 1, 2)
        end
        places[i] = { column, at[column + 1] }
        at[column + 1] = at[column + 1] + 1
        lines = math.max(lines, at[column + 1])
    end
    return places, lines
end

--- A start place as shares of the square map picture, which has a map that isn't square in its middle.
function OnMap(position, size)
    local w, h = size[1], size[2]
    local long = math.max(w, h)
    return (position[1] + (long - w) / 2) / long, (position[2] + (long - h) / 2) / long
end

--- White or black, whichever reads better on the player colour `color` ('ffrrggbb').
function Ink(color)
    local rgb = tonumber(string.sub(color, -6), 16) or 0
    local red, green, blue = math.floor(rgb / 65536), math.mod(math.floor(rgb / 256), 256), math.mod(rgb, 256)
    return red * 0.299 + green * 0.587 + blue * 0.114 > 125 and 'ff020507' or 'ffffffff'
end

-- How wide the mark of a row is at scale 1: its number, its faction's sign, or both.
local function MarkWidth(row)
    local number = row.number and 10 * string.len(tostring(row.number)) or 0
    return math.max(kMarkHigh, 8 + number + (row.faction and 17 or 0) + (number > 0 and row.faction and 3 or 0))
end

--- The marks on the map's picture, `size` wide: { row, x, y } with a mark's middle, all of it inside the picture; and
--- their scale, at which none covers another (on a map with many places close together it is under 1).
function Marks(model, starts, size)
    local marks = {}
    for _, row in model.rows do
        local position = row.known and row.army and starts[row.army]
        if position and position[1] then
            local u, v = OnMap(position, model.scenario.size)
            local w = MarkWidth(row)
            table.insert(marks, { row = row, w = w, x = math.max(w / 2, math.min(size - w / 2, u * size)),
                y = math.max(kMarkHigh / 2, math.min(size - kMarkHigh / 2, v * size)) })
        end
    end
    local scale = 1
    for i, a in marks do
        for k = i + 1, table.getn(marks) do
            local b = marks[k]
            scale = math.min(scale, math.max(math.abs(a.x - b.x) / ((a.w + b.w) / 2 + kMarkGap),
                math.abs(a.y - b.y) / (kMarkHigh + kMarkGap)))
        end
    end
    return marks, math.max(kMarkLeast, scale)
end

-- A row's mark with its top left at x, y: the start place's number and the faction's sign on the player's colour. The
-- map and the player's line show the same one.
local function Mark(canvas, list, row, x, y, scale)
    local w, ink = MarkWidth(row) * scale, Ink(row.color)
    canvas.Solid(list, x - 1.5, y - 1.5, w + 3, kMarkHigh * scale + 3, 6, 'ff020507')
    canvas.Solid(list, x, y, w, kMarkHigh * scale, 7, row.color)
    local sign = 17 * scale
    if row.number then
        local middle = row.faction and (w - sign - 3 * scale) / 2 or w / 2
        canvas.Text(list, x + middle, y + 16.5 * scale, tostring(row.number), 16 * scale, ink, true, 'middle', 9)
    end
    if row.faction then
        canvas.Sign(list, row.faction - 1, ink, row.number and x + w - sign - 3 * scale or x + (w - sign) / 2,
            y + 2.5 * scale, sign, 8)
    end
end

-- The map's picture with a mark at each start place, in the square x, y, size.
local function Map(canvas, list, model, x, y, size)
    local scenario = model.scenario
    if not scenario or not scenario.map then
        return false
    end
    local preview = import('/lua/ui/controls/mappreview.lua').MapPreview(canvas.panel)
    canvas.Pin(preview, x, y, size, size)
    canvas.Depth(preview, 4)
    preview:DisableHitTest()
    table.insert(list, preview)
    if not (scenario.preview and scenario.preview ~= '' and preview:SetTexture(scenario.preview)) and
        not preview:SetTextureFromMap(scenario.map) then
        preview:Hide()
        return false
    end
    canvas.Picture(list, x - 6, y - 6, size + 12, size + 12, 5, 'ldmap', function()
        return P.Tube(canvas.T, P.Box(x - 1, y - 1, size + 2, size + 2, 4), 1.2, 0.8)
    end)
    if not scenario.size or table.getn(model.rows) == 0 then
        return true
    end
    local ok, starts = pcall(import('/lua/ui/maputil.lua').GetStartPositions, scenario)
    if not ok or not starts then
        return true
    end
    local marks, scale = Marks(model, starts, size)
    for _, mark in marks do
        Mark(canvas, list, mark.row, x + mark.x - mark.w * scale / 2, y + mark.y - kMarkHigh * scale / 2, scale)
    end
    return true
end

--- Of the game's clients: { [name] = ready } for those whose state is known, and the names of those that still load.
--- A game played from a server's views isn't told whether the others have loaded (no `ready`).
function Ready(clients)
    local ready, missing = {}, {}
    for _, client in clients do
        if client['local'] or not client.connected then
            ready[client.name] = true
        elseif client.ready ~= nil then
            ready[client.name] = client.ready
            if not client.ready then
                table.insert(missing, client.name)
            end
        end
    end
    return ready, missing
end

local function Build(o, screen)
    local model = Model(o.info, import('/lua/gamecolors.lua').GameColors.PlayerColors)
    local places, lines = Places(model)
    local factions = import('/lua/factions.lua').Factions
    local names = 0 -- where the players' names start: after the widest mark
    for _, row in model.rows do
        row.faction = factions[row.faction or 0] and row.faction or nil
        names = math.max(names, MarkWidth(row) + 12)
    end
    local faction = factions[Prefs.GetFromCurrentProfile('LoadingFaction')] or factions[1]
    local skin = Frame.Faction(faction.DefaultSkin)
    local frame = GetFrame(0)

    local root = screen.root
    local bodyTop = 72
    local body = lines > 0 and kMap + 28 + lines * kRow or kMap + 8
    local H = bodyTop + body + 120
    local panel = Group(root, 'glass loading panel')
    LayoutHelpers.SetDimensions(panel, kWidth * kUnits, H * kUnits)
    LayoutHelpers.AtCenterIn(panel, frame)
    panel.Depth:Set(function() return root.Depth() + 5 end)
    screen.panel = panel
    Frame.Attach(panel, 'holo', skin, 0)
    local canvas = Glass.Canvas(panel, skin)
    local T, fixed = canvas.T, {}
    screen.canvas, screen.model = canvas, model

    local W, px = kWidth, Glass.Px()
    local title = canvas.Text(fixed, W / 2, 50, model.title, 28, 'fff4fbfc', 'title', 'middle')
    local half = title.Width() / px / 2 + 24
    canvas.Picture(fixed, 66, 32, W - 132, 18, 5, 'ldtitle', function()
        return P.HoloTitle(T, W / 2, 50 - 28 * 0.34, math.max(860, 2 * half + 130), half)
    end)
    if model.kind then
        canvas.Text(fixed, W / 2, 76, model.kind, 15, Glass.Argb(T.soft), true, 'middle')
        bodyTop = bodyTop + 14
    end

    local mapSize = model.kind and kMap - 14 or kMap
    if not Map(canvas, fixed, model, (W - mapSize) / 2, bodyTop, mapSize) then
        canvas.Sign(fixed, (Prefs.GetFromCurrentProfile('LoadingFaction') or 1) - 1, Glass.Argb(T.glow), W / 2 - 60,
            bodyTop + mapSize / 2 - 60, 120, 6)
    end

    local function Fit(control, text, wide)
        control:SetText(text)
        while control.Width() > wide * px and STR_Utf8Len(text) > 1 do
            text = STR_Utf8SubString(text, 1, STR_Utf8Len(text) - 1)
            control:SetText(text .. '..')
        end
    end

    local first = 72 + kMap + 36
    screen.states = {} -- by player name: the words at the end of the player's line
    for i, row in model.rows do
        local x, y = 50 + places[i][1] * 470, first + places[i][2] * kRow
        Mark(canvas, fixed, row, x, y - 14.5, 1)
        Fit(canvas.Text(fixed, x + names, y + 2, '', 16, 'ffeef4f5', true), row.name, 306 - names)
        local state = canvas.Text(fixed, x + 420, y + 2, '', 14.5, kGood, true, 'end')
        if row.human then
            screen.states[row.name] = state
        end
    end

    -- the light that runs along the line while the game works
    local by = H - 78
    local x0, long, piece = 50, W - 100, 180
    canvas.Solid(fixed, x0, by - 1.5, long, 3, 5, Glass.Argb(T.dim, 0.45))
    local light = canvas.Picture(fixed, x0, by - 10, piece, 20, 6, 'ldlight', function()
        return P.Tube(T, 'M' .. (x0 + 10) .. ' ' .. by .. 'H' .. (x0 + piece - 10), 4, 1)
    end)
    local along = LazyVar.Create(0)
    local left, travel = math.floor(x0 * px), math.floor((long - piece) * px)
    light.Left:Set(function() return panel.Left() + left + along() end)
    screen.words = canvas.Text(fixed, W / 2, H - 38, '', 15.5, Glass.Argb(T.soft), false, 'middle')

    --- The line under the light: what the player waits for, else a hint.
    function screen.Say(text)
        if text ~= screen.said then
            screen.said = text
            Fit(screen.words, text, W - 90)
        end
    end

    local still = Anim.ReduceMotion()
    local tips = Prefs.GetOption('loading_tips') and import('/lua/ui/help/loadingtips.lua').Tips
    local at = o.at or 0
    local nextTip, nextLook = 0, 0
    if still then
        along:Set(math.floor(travel / 2))
    end
    screen.Step = function(delta)
        at = at + math.min(delta, 0.1)
        if not still then
            along:Set(math.floor(travel * (0.5 - 0.5 * math.cos(at * 1.5))))
        end
        local now = GetSystemTimeSeconds()
        if not screen.waiting and now >= nextTip then
            nextTip = now + kTipSeconds
            screen.Say(tips and LOC(tips[Random(1, table.getn(tips))]) or '')
        end
        if screen.waiting and now >= nextLook then
            nextLook = now + 0.25
            screen.Look()
        end
    end

    --- Which players are ready, from the game's clients.
    function screen.Look()
        local ready, missing = Ready(GetSessionClients() or {})
        for name, state in screen.states do
            if ready[name] ~= nil then
                state:SetText(ready[name] and LOC('<LOC scfa_load_0005>Ready') or LOC('<LOC scfa_load_0006>Loading'))
                state:SetColor(ready[name] and kGood or Glass.Argb(T.soft))
            end
        end
        screen.Say(table.getn(missing) > 0 and
            LOCF('<LOC scfa_load_0007>Waiting for %s', table.concat(missing, ', ')) or
            LOC('<LOC gamemain_0001>Waiting For Other Players...'))
    end
    return panel
end

--- Shows the screen. `o.info` is what loads; `o.over` in the game's own Lua state: the screen stays until the world
--- plays, then fades. `o.onOpening()` is called once, as soon as the battle shows. Returns it, or nil and why (nothing
--- stays on screen then).
function Open(o)
    if current then
        current.Close()
    end
    local frame = GetFrame(0)
    local screen = { waiting = false }
    local root = Bitmap(frame)
    screen.root = root
    LayoutHelpers.FillParent(root, frame)
    if o.over then
        root.Depth:Set(200) -- FAF's own depth for this screen: the battle's panels are built under it
        if o.info and o.info.replay then
            root.Depth:Set(9700) -- over the replay's bar (replay_timeline.lua) too, which is there already
        end
    end
    root:SetSolidColor('ff020507')
    root.HandleEvent = function() return true end -- the battle under it takes no clicks yet

    function screen.Close()
        if current == screen then
            current = false
        end
        if not IsDestroyed(root) then
            root:Destroy()
        end
    end

    local ok, why = pcall(function()
        local factions = import('/lua/factions.lua').Factions
        local faction = factions[Prefs.GetFromCurrentProfile('LoadingFaction')] or factions[1]
        local picture = Bitmap(root, UIUtil.UIFile(faction.loadingTexture or '/UEF_load.dds'))
        LayoutHelpers.FillParent(picture, root)
        picture.Depth:Set(function() return root.Depth() + 1 end)
        picture:DisableHitTest()
        screen.picture = picture
        local dim = Bitmap(root)
        dim:SetSolidColor('9e020507')
        LayoutHelpers.FillParent(dim, root)
        dim.Depth:Set(function() return root.Depth() + 2 end)
        dim:DisableHitTest()
        screen.dim = dim
        UiScale.Fitted(kWidth * kUnits + 24, 800 * kUnits + 24, function() return Build(o, screen) end)
    end)
    if not ok then
        screen.Close()
        return nil, why
    end
    current = screen

    --- Other players still load: says who, with each one's state.
    function screen.Wait(on)
        screen.waiting = on
        if on then
            screen.Look()
        end
    end

    local opened = false
    local function Opening()
        if not opened then
            opened = true
            if o.onOpening then
                o.onOpening()
            end
        end
    end
    -- Others still load: the window stays, and the battle's own buttons behind it (the menu, to leave) can be used.
    local function Uncover()
        root:SetSolidColor('00000000')
        root.HandleEvent = function() return false end
        root:DisableHitTest()
        screen.picture:Hide()
        screen.dim:Hide()
        Opening()
    end
    local playing, waited = 0, 0
    local leaving = false
    root:SetNeedsFrameUpdate(true)
    root.OnFrame = function(self, delta)
        screen.Step(delta)
        if not o.over or leaving then
            return
        end
        local step = math.min(delta, 0.1)
        if screen.waiting then
            waited = waited + step
            if waited >= kWaitSeconds and not opened then
                Uncover()
            end
        elseif WorldIsPlaying() then
            playing = playing + step
            if playing >= kHoldSeconds then
                leaving = true
                root.HandleEvent = function() return false end
                Anim.DialogOut(root, function()
                    screen.Close()
                    Opening()
                end)
            end
        end
    end
    LOG('LOADING: ' .. (o.over and 'over the battle' or 'open') .. ' (updated visuals)')
    return screen
end
