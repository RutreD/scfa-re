-- Remastered UI look (Options > Interface): the screen at the end of a game as the design draws it (endscore.js):
-- the notched window over the dimmed world, Victory or Defeat with the match's line under it, the pages on a tab rail,
-- the replay's ID to copy and Exit. The Standard page is FAF's table (General, Units, Resources and their value
-- kinds), sortable by any column. FAF's score screen (/lua/ui/dialogs/score.lua) opens it; the numbers are FAF's
-- (hotstats.lua scoreData).

local Group = import('/lua/maui/group.lua').Group
local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
local OptionsPage = import('/scfa/modules/lua/ui/launcher/optionspage.lua')

local langMod
local function Lang()
    if langMod == nil then
        local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/lang.lua')
        langMod = ok and type(m) == 'table' and type(m.T) == 'function' and m or false
    end
    return langMod or nil
end
local LangUI = {
    T = function(text, ...)
        local m = Lang()
        if m then return m.T(text, unpack(arg)) end
        return arg.n > 0 and string.format(text, unpack(arg)) or text
    end,
    Mark = function(text) return text end,
    WidthChars = Glass.WidthChars,
}

local P = Vector.Parts
local N = P.N
local Argb = Glass.Argb

local kPages = { LangUI.Mark('Standard'), LangUI.Mark('Chart'), LangUI.Mark('Graph'), LangUI.Mark('Dual') }
local kPageIcon = { Standard = 1, Chart = 2, Graph = 3, Dual = 4 }
-- The graph's statistics: FAF's list and order (hotstats.lua info_dialog), its paths into the score data and the
-- rates' factor.
local kStats = {
    { LangUI.Mark('Total Units Built'), 'general', 'built', 'count' }, { LangUI.Mark('Units Still Alive'), 'general', 'currentunits' },
    { LangUI.Mark('Total Energy Produced'), 'resources', 'energyin', 'total' }, { LangUI.Mark('Total Mass Produced'), 'resources', 'massin', 'total' },
    { LangUI.Mark('Score'), 'general', 'score' }, { LangUI.Mark('Total Kills'), 'general', 'kills', 'count' },
    { LangUI.Mark('Total Losses'), 'general', 'lost', 'count' }, { LangUI.Mark('Energy Rate'), 'resources', 'energyin', 'rate', mul = 10 },
    { LangUI.Mark('Total Energy Spent'), 'resources', 'energyout', 'total' },
    { LangUI.Mark('Total Energy Wasted'), 'resources', 'energyout', 'excess' }, { LangUI.Mark('Mass Rate'), 'resources', 'massin', 'rate', mul = 10 },
    { LangUI.Mark('Total Mass Spent'), 'resources', 'massout', 'total' }, { LangUI.Mark('Total Mass Wasted'), 'resources', 'massout', 'excess' },
    { LangUI.Mark('Air Units Built'), 'units', 'air', 'built' }, { LangUI.Mark('Air Units Killed'), 'units', 'air', 'kills' },
    { LangUI.Mark('Air Units Lost'), 'units', 'air', 'lost' }, { LangUI.Mark('Land Units Built'), 'units', 'land', 'built' },
    { LangUI.Mark('Land Units Killed'), 'units', 'land', 'kills' }, { LangUI.Mark('Land Units Lost'), 'units', 'land', 'lost' },
    { LangUI.Mark('Naval Units Built'), 'units', 'naval', 'built' }, { LangUI.Mark('Naval Units Killed'), 'units', 'naval', 'kills' },
    { LangUI.Mark('Naval Units Lost'), 'units', 'naval', 'lost' }, { LangUI.Mark('Experimentals Built'), 'units', 'experimental', 'built' },
    { LangUI.Mark('Experimentals Killed'), 'units', 'experimental', 'kills' },
    { LangUI.Mark('Experimentals Lost'), 'units', 'experimental', 'lost' }, { LangUI.Mark('Structures Built'), 'units', 'structures', 'built' },
    { LangUI.Mark('Structures Killed'), 'units', 'structures', 'kills' }, { LangUI.Mark('Structures Lost'), 'units', 'structures', 'lost' },
    { LangUI.Mark('ACUs Killed'), 'units', 'cdr', 'kills' }, { LangUI.Mark('ACUs Lost'), 'units', 'cdr', 'lost' },
}
local kQuick = { { LangUI.Mark('Score'), 5 }, { LangUI.Mark('Mass in'), 4 }, { LangUI.Mark('Energy in'), 3 }, { LangUI.Mark('Total built'), 1 }, { LangUI.Mark('Total kills'), 6 } }
local kAcu = 'M18 4H30L35 8L37 17L43 23V33H36.5L35 26L32.5 21.5L31.5 27L35.5 37L36.5 44H27.5L26.5 33L24 26.5L21.5 33L20.5 ' ..
    '44H11.5L12.5 37L16.5 27L15.5 21.5L13 26L11.5 33H5V23L11 17L13 8Z'
local kPageIcons = {
    '<path d="M3 5h18v14H3zM3 10h18M3 14.5h18M9 5v14"/>',
    '<path d="M4 20V11h3.5v9M10.25 20V5h3.5v15M16.5 20v-6H20v6M2 20.5h20"/>',
    '<path d="M3 20h18M4 17l5-6 4 3 7-9"/>',
    '<path d="M3 4h18v7H3zM5 9l3-3 3 2 4-3M3 13h18v7H3zM6 20v-3M10 20v-5M14 20v-2M18 20v-4"/>',
}
-- FAF's table: its three sets of columns and their value kinds (score.lua tabs), in the design's words.
local kTables = {
    { title = LangUI.Mark('General'), key = 'general', columns = { { LangUI.Mark('Score'), 'score' }, { LangUI.Mark('Kills'), 'kills' }, { LangUI.Mark('Built'), 'built' },
        { LangUI.Mark('Losses'), 'lost' }, { LangUI.Mark('Mass'), 'mass' }, { LangUI.Mark('Energy'), 'energy' } },
        types = { { LangUI.Mark('Count'), 'count' }, { LangUI.Mark('Mass Value'), 'mass' }, { LangUI.Mark('Energy Value'), 'energy' } } },
    { title = LangUI.Mark('Units'), key = 'units', columns = { { LangUI.Mark('ACU'), 'cdr' }, { LangUI.Mark('Land'), 'land' }, { LangUI.Mark('Naval'), 'naval' },
        { LangUI.Mark('Air'), 'air' }, { LangUI.Mark('Structures'), 'structures' }, { LangUI.Mark('Experimental'), 'experimental' } },
        types = { { LangUI.Mark('Kills'), 'kills' }, { LangUI.Mark('Built'), 'built' }, { LangUI.Mark('Losses'), 'lost' } } },
    { title = LangUI.Mark('Resources'), key = 'resources', columns = { { LangUI.Mark('Mass Collected'), 'massin' }, { LangUI.Mark('Mass Spent'), 'massout' },
        { LangUI.Mark('Mass Wasted'), 'massover' }, { LangUI.Mark('Energy Collected'), 'energyin' }, { LangUI.Mark('Energy Spent'), 'energyout' },
        { LangUI.Mark('Energy Wasted'), 'energyover' } },
        types = { { LangUI.Mark('Total'), 'total' }, { LangUI.Mark('Rate'), 'rate' } } },
}
local kTeams = { 'ff8ed3de', 'ffff7a6c', 'ff7fe08a', 'ffeebf3a', 'ffc84aff', 'ffff9d2e', 'ff4a6cff', 'ffe8e8e8' }

local current = false

local function Short(v)
    v = v or 0
    if v >= 1e6 then
        return string.format(v >= 1e7 and '%.0fM' or '%.1fM', v / 1e6)
    elseif v >= 1e4 then
        return string.format('%dk', math.floor(v / 1e3 + 0.5))
    elseif v >= 1e3 then
        return string.format('%.1fk', v / 1e3)
    end
    return tostring(math.floor(v + 0.5))
end

-- FAF's derived values (score.lua UpdateDisplay): mass and energy on the General page, and what was wasted.
local function Fill(data)
    local r = data.resources
    data.general.mass = r.massin.total
    data.general.energy = r.energyin.total
    r.massover = { total = r.massout.excess, rate = math.max(0, r.massin.rate - r.massout.rate +
        (r.massin.reclaimRate or 0) + r.storage.storedMass - r.storage.maxMass) }
    r.energyover = { total = r.energyout.excess, rate = math.max(0, r.energyin.rate - r.energyout.rate +
        (r.energyin.reclaimRate or 0) + r.storage.storedEnergy - r.storage.maxEnergy) }
end

--- What stands beside a player: their result in the match, and whether they lost it. Without a result (a match that
--- was stopped, an old recording) whoever is out of the game has lost, and the others won if anybody did.
function StatusOf(result, out, victory)
    if result == 'victory' then
        return LangUI.T('Victory'), false
    elseif result == 'draw' then
        return LangUI.T('Draw'), false
    elseif result == 'defeat' or out then
        return LangUI.T('Defeated'), true
    end
    return victory ~= nil and LangUI.T('Victory') or '', false
end

-- The players to show (FAF's: not civilian, shown in the score), with their score data.
local function Players(scoreData, victory)
    local list = {}
    local ResultOf = import('/lua/ui/game/gameresult.lua').ScfaResultOf
    for index, army in GetArmiesTable().armiesTable do
        if not army.civilian and army.showScore and scoreData.current[index] then
            local data = scoreData.current[index]
            pcall(Fill, data)
            local status, lost = StatusOf(ResultOf(index), army.outOfGame, victory)
            table.insert(list, { index = index, name = data.name or army.nickname, faction = army.faction,
                color = army.color, team = army.team, status = status, lost = lost, data = data })
        end
    end
    return list
end

local function MatchLine()
    local parts = {}
    local scenario = SessionGetScenarioInfo() or {}
    if scenario.name then
        table.insert(parts, LOC(scenario.name))
    end
    if scenario.size then
        table.insert(parts, math.floor(scenario.size[1] / 51.2 + 0.5) .. 'x' .. math.floor(scenario.size[2] / 51.2 + 0.5))
    end
    local share = scenario.Options and scenario.Options.Share
    if share == 'ShareUntilDeath' then
        table.insert(parts, LangUI.T('Share Until Death'))
    elseif share == 'FullShare' then
        table.insert(parts, LangUI.T('Full Share'))
    end
    local clock = tostring(GetGameTime())
    if string.sub(clock, 1, 3) == '00:' then
        clock = string.sub(clock, 4) -- 40:56 rather than 00:40:56
    end
    table.insert(parts, LangUI.T('Game time %s', clock))
    return table.concat(parts, '  \194\183  ')
end

--- The screen on show (tests), or false.
function Current()
    return current
end

function Close()
    if current then
        import('/scfa/modules/lua/ui/launcher/anim.lua').Leave(current.root)
        current = false
    end
end

--- Opens the screen: `victory` true, false or nil (FAF's title: Victory, Defeat, Score); `onExit` for Exit.
function Open(victory, scoreData, onExit)
    Close()
    GetCursor():Show()
    local frame = GetFrame(0)
    local root = Group(frame, 'end of game layer')
    LayoutHelpers.FillParent(root, frame)
    root.Depth:Set(frame:GetTopmostDepth() + 1) -- once: a function would count this layer itself
    root:DisableHitTest()
    local units = Widgets.FrameUnits and { Widgets.FrameUnits() } or { 1536, 864 }
    local width = math.min(1832 * 0.8, units[1] - 16)
    local cover = Widgets.Modal(root, width, math.min(1020 * 0.8, units[2] - 16),
        { bare = true, dim = 'b8000000' })
    cover.Close = function() end -- the game is over: only Exit leaves
    local panel = cover.panel
    local skin = Frame.Faction(UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef')
    -- the brackets at its sides need some 22 units: a window nearly as wide as the screen goes without
    Frame.Attach(panel, units[1] - width >= 44 and 'holo' or 'holo_full', skin, 0)
    local canvas = Glass.Canvas(panel, skin)
    local T = canvas.T
    local px = Glass.Px()
    local W, H = panel.Width() / px, panel.Height() / px
    canvas.Open(W, H)
    local screen = { root = root, panel = panel, page = 1, table = 1, type = 1, sort = 1, down = true, fixed = {},
        body = {}, stat = 5, dd = false, hov = nil, chart = 1 }
    current = screen
    local players = Players(scoreData, victory)

    -- Title, the match's line, the tabs.
    local title = victory == true and LangUI.T('Victory') or victory == false and LangUI.T('Defeat') or LangUI.T('Score')
    canvas.Text(screen.fixed, W / 2, 52, title, 34, 'fff4fbfc', 'title', 'middle')
    canvas.Picture(screen.fixed, W / 2 - 554, 52 - 11.56 - 9, 1108, 18, 7, 'etitle', function()
        return P.HoloTitle(T, W / 2, 52 - 34 * 0.34, 1100, LangUI.WidthChars(title) * 34 * 0.3 + 30)
    end)
    canvas.Text(screen.fixed, W / 2, 84, MatchLine(), 15, Argb(T.soft), false, 'middle')

    local Paint
    local function Tabs()
        local icons, labels = {}, {}
        for i, page in kPages do
            icons[i] = kPageIcons[kPageIcon[page]]
            labels[i] = LangUI.T(page)
        end
        canvas.Tabs(screen.body, 22, W - 44, 98, math.min(250, (W - 44) / 4), labels, icons, screen.page,
            function(i)
                screen.page = i
                ForkThread(Paint)
            end)
    end

    -- The Standard page: the table's set and value kind on chips, a sortable header, a row a player.
    local function Standard(X, Y, Wd)
        local set = kTables[screen.table]
        local list = screen.body
        for i, t in kTables do
            local index = i
            canvas.Chip(list, X + (i - 1) * 150, Y, 140, LangUI.T(t.title), screen.table == i, function()
                screen.table, screen.type, screen.sort, screen.down = index, 1, 1, true
                ForkThread(Paint)
            end)
        end
        local types = set.types
        for i, t in types do
            local index = i
            canvas.Chip(list, X + Wd - (table.getn(types) - i + 1) * 150, Y, 140, LangUI.T(t[1]), screen.type == i, function()
                screen.type = index
                ForkThread(Paint)
            end)
        end
        local typeKey = types[screen.type][2]
        local function Value(player, c)
            local group = player.data[set.key] or {}
            local v = group[set.columns[c][2]]
            if type(v) == 'table' then
                v = v[typeKey]
            end
            return type(v) == 'number' and v or 0
        end
        local order = {}
        for i, player in players do
            order[i] = player
        end
        table.sort(order, function(a, b)
            local va, vb = Value(a, screen.sort), Value(b, screen.sort)
            if va == vb then
                return a.index < b.index
            end
            if screen.down then
                return va > vb
            end
            return va < vb
        end)
        local ty = Y + 52
        local cw = (Wd - 420) / 6
        local count = table.getn(order)
        local rowsH = count * 50
        local maxBodyH = math.max(100, (H - 88) - (ty + 60))
        local bodyH = math.min(rowsH, maxBodyH)
        canvas.Picture(list, X - 1, ty - 1, Wd + 2, 62 + bodyH, 2, 'etable', function()
            return '<path d="' .. P.Box(X, ty, Wd, 60 + bodyH, 8) .. '" fill="#04080a" fill-opacity=".5"/>'
        end)
        canvas.Text(list, X + 24, ty + 37, LangUI.T('Player'), 15, Argb(T.soft), true)
        for c, column in set.columns do
            local index = c
            local cx = X + 420 + cw * (c - 0.5)
            local on = screen.sort == c
            local lit = canvas.Picture(list, cx - cw / 2 + 4, ty + 8, cw - 8, 44, 4, 'ehead', function()
                return '<path d="' .. P.Box(cx - cw / 2 + 4, ty + 8, cw - 8, 44, 5) .. '" fill="#' .. T.glow .. '" opacity=".2"/>'
            end)
            local Light = Glass.Lights(nil, lit)
            canvas.Fit(canvas.Text(list, cx, ty + 36, LangUI.T(column[1]), 15, on and 'ffffffff' or Argb(T.soft), true, 'middle'),
                cw - 16)
            if on then
                canvas.Picture(list, cx - 7, ty + 42, 14, 10, 6, 'esort' .. (screen.down and 'd' or 'u'), function()
                    return '<path d="M' .. N(cx - 5) .. ' ' .. N(ty + (screen.down and 44 or 49)) .. 'l5 ' ..
                        (screen.down and 5 or -5) .. 'l5 ' .. (screen.down and -5 or 5) .. '" fill="none" stroke="#' ..
                        T.core .. '" stroke-width="2"/>'
                end)
            end
            canvas.Area(list, cx - cw / 2 + 4, ty + 8, cw - 8, 44, 20, function(event)
                if event.Type == 'MouseEnter' then
                    Light(true)
                elseif event.Type == 'MouseExit' then
                    Light(false)
                elseif event.Type == 'ButtonPress' and event.Modifiers.Left then
                    if screen.sort == index then
                        screen.down = not screen.down
                    else
                        screen.sort, screen.down = index, true
                    end
                    ForkThread(Paint)
                    return true
                end
            end)
        end
        local me = GetFocusArmy()
        local rowScroll = canvas.ScrollArea(list, X, ty + 60, Wd, bodyH, 4, {
            wheelStep = 115,
            consumeWheel = true,
            bar = { bx = X + Wd - 10, b0 = ty + 68, bh = bodyH - 16, minThumb = 36 },
        })
        local rc = rowScroll.canvas
        for i, player in order do
            local y = ty + 60 + (i - 1) * 50
            if i > 1 then
                rc.Solid(list, X + 16, y, Wd - 32, 1, 3, Argb(T.dim, 0.3))
            end
            rc.Solid(list, X + 8, y + 6, 3, 38, 4, kTeams[player.team or 1] or kTeams[1])
            rc.Sign(list, player.faction, player.color, X + 24, y + 13, 24, 7)
            local mine = player.index == me
            rc.Text(list, X + 60, y + 31, tostring(player.name), 17, mine and 'ffff9d2e' or player.lost and 'ff8d9a9d' or
                'ffeef4f5', mine)
            rc.Text(list, X + 400, y + 31, player.status, 12.5, player.lost and 'ffff7a6c' or 'ff7fe08a', true, 'end')
            for c = 1, 6 do
                rc.Text(list, X + 420 + cw * (c - 0.5), y + 31, Short(Value(player, c)), 17,
                    screen.sort == c and 'ffffffff' or Argb(T.text), true, 'middle')
            end
        end
        rowScroll:SetContentHeight(rowsH, true)
    end

    -- A statistic's value for player `index` in sample `i` of the history; past its end, the final values.
    local history = scoreData.history or {}
    local samples = table.getsize(history)
    local interval = scoreData.interval or 30
    local endTime = math.max(GetGameTimeSeconds and GetGameTimeSeconds() or 0, (samples - 1) * interval, 1)
    local function Read(point, index, stat)
        local data = point and point[index]
        local v = data and data[stat[2]]
        if v ~= nil and stat[3] then
            v = type(v) == 'table' and v[stat[3]] or nil
        end
        if v ~= nil and stat[4] then
            v = type(v) == 'table' and v[stat[4]] or nil
        end
        return (type(v) == 'number' and v or 0) * (stat.mul or 1)
    end
    -- Times and values of one statistic for each player: every sample, then the end.
    local series = {}
    local function Series(s)
        if series[s] then
            return series[s]
        end
        local stat = kStats[s]
        local out = { times = {} }
        for i = 1, samples do
            out.times[i] = (i - 1) * interval
        end
        table.insert(out.times, endTime)
        for _, player in players do
            local values = {}
            for i = 1, samples do
                values[i] = Read(history[i], player.index, stat)
            end
            table.insert(values, Read(scoreData.current, player.index, stat))
            out[player.index] = values
        end
        series[s] = out
        return out
    end
    -- Where commanders died (ACUs lost going up) and who killed them (ACUs killed going up at the same time).
    local function Commanders()
        local deaths, kills = {}, {}
        local lost, killed = Series(30), Series(29)
        for _, player in players do
            local l, k = lost[player.index], killed[player.index]
            for i = 2, table.getn(l) do
                if l[i] > l[i - 1] then
                    table.insert(deaths, { index = player.index, i = i })
                end
                if k[i] > k[i - 1] then
                    table.insert(kills, { index = player.index, i = i })
                end
            end
        end
        return deaths, kills
    end
    local function Clock(seconds)
        seconds = math.max(0, math.floor(seconds))
        return string.format('%02d:%02d', math.floor(seconds / 60), math.mod(seconds, 60))
    end
    local byIndex = {}
    for _, player in players do
        byIndex[player.index] = player
    end
    local function Sign(list, player, x, y, size, d)
        canvas.Sign(list, player.faction, player.color, x, y, size, d)
    end
    -- A text moved to another baseline (the readout follows the mouse).
    local function Place(text, x, y, size, align)
        local px = Glass.Px()
        local ox, oy = math.floor(x * px), math.floor((y - size * 1.14) * px)
        text.Top:Set(function() return panel.Top() + oy end)
        if align == 'end' then
            text.Left:Set(function() return panel.Left() + ox - text.Width() end)
        else
            text.Left:Set(function() return panel.Left() + ox end)
        end
    end

    -- The Graph page (esGraph): one line a player on FAF's square-root scale, commander deaths and kills on the lines,
    -- names at the line ends (a click picks one out), the statistic's list, quick chips and a readout under the mouse.
    local function Graph(X, Y, Wd, Hd, small)
        local list = screen.body
        local s = screen.stat
        local data = Series(s)
        local gx, gw = X + 82, Wd - 82 - 190
        local gy, gh = Y + (small and 56 or 58), Hd - (small and 100 or 172)
        local mx = 0
        for _, player in players do
            for _, v in data[player.index] do
                mx = math.max(mx, v)
            end
        end
        mx = mx > 0 and mx * 1.05 or 1
        local function PX(t) return gx + gw * t / endTime end
        local function PY(v) return gy + gh - gh * math.sqrt(math.max(0, v) / mx) end
        if not small then
            canvas.Text(list, X + 8, Y + 26, LangUI.T(kStats[s][1]), 26, 'ffffffff', 'title')
        end
        -- Which statistic: a dropdown on the right.
        local ddx = X + Wd - 330
        canvas.Picture(list, ddx - 1, Y + 3, 332, 34, 6, 'edd' .. (screen.dd and 'on' or ''), function()
            local chev = screen.dd and 'M5 12l5-5 5 5' or 'M5 8l5 5 5-5'
            return '<path d="' .. P.Box(ddx, Y + 4, 330, 32, 5) .. '" fill="#04080a" fill-opacity=".7" stroke="#' ..
                (screen.dd and T.core or T.dim) .. '"/><g transform="translate(' .. N(ddx + 300) .. ' ' .. N(Y + 11) ..
                ') scale(.9)"><path d="' .. chev .. '" fill="none" stroke="#' .. T.arrow .. '" stroke-width="2.2"/></g>'
        end)
        canvas.Text(list, ddx + 14, Y + 25.5, LangUI.T(kStats[s][1]), 15, 'ffffffff', true)
        canvas.Area(list, ddx, Y + 4, 330, 32, 20, function(event)
            if event.Type == 'ButtonPress' and event.Modifiers.Left then
                screen.dd = not screen.dd
                ForkThread(screen.Repaint)
                return true
            end
        end)
        -- Grid, time marks, lines, commander marks and the leaders to the names, in one picture.
        local deaths, kills = Commanders()
        local count = table.getn(data.times)
        local minutes = endTime / 60
        local step = 1
        for _, m in { 1, 2, 5, 10, 15, 20, 30, 60 } do
            step = m
            if minutes / m <= 9 then
                break
            end
        end
        local ends = {}
        for _, player in players do
            table.insert(ends, { player = player, y = PY(data[player.index][count]) })
        end
        table.sort(ends, function(a, b) return a.y < b.y end)
        for i = 2, table.getn(ends) do
            ends[i].y = math.max(ends[i].y, ends[i - 1].y + 19)
        end
        local over = table.getn(ends) > 0 and ends[table.getn(ends)].y - (gy + gh) or 0
        if over > 0 then
            for _, e in ends do
                e.y = e.y - over
            end
        end
        canvas.Picture(list, gx - 12, gy - 14, gw + 24 + 12, gh + 30, 3, 'egraph' .. s .. '|' .. tostring(screen.hov), function()
            local o = '<path d="' .. P.Box(gx - 10, gy - 12, gw + 20, gh + 24, 6) .. '" fill="#04080a" fill-opacity=".5"/>'
            for j = 0, 4 do
                local y = gy + gh - gh * j / 4
                o = o .. '<path d="M' .. N(gx) .. ' ' .. N(y) .. 'H' .. N(gx + gw) .. '" stroke="#' .. T.dim .. '" opacity="' ..
                    (j > 0 and '.3' or '.7') .. '"/>'
            end
            for m = 0, minutes, step do
                local x = PX(m * 60)
                o = o .. '<path d="M' .. N(x) .. ' ' .. N(gy) .. 'V' .. N(gy + gh) .. '" stroke="#' .. T.dim .. '" opacity=".16"/>'
            end
            local order = {}
            for _, player in players do
                if player.index ~= screen.hov then table.insert(order, player) end
            end
            if screen.hov and byIndex[screen.hov] then table.insert(order, byIndex[screen.hov]) end
            for _, player in order do
                local d = ''
                for i = 1, count do
                    d = d .. (i > 1 and 'L' or 'M') .. N(PX(data.times[i])) .. ' ' .. N(PY(data[player.index][i]))
                end
                local hot = screen.hov == player.index
                local dim = screen.hov and not hot
                o = o .. '<path d="' .. d .. '" fill="none" stroke="#' .. string.sub(player.color or 'ffffffff', 3) ..
                    '" stroke-width="' .. (hot and '3.4' or '2.2') .. '" stroke-linejoin="round" opacity="' ..
                    (dim and '.25' or '1') .. '"/>'
            end
            for _, d in deaths do
                local x, y = PX(data.times[d.i]), PY(data[d.index][d.i])
                o = o .. '<g transform="translate(' .. N(x) .. ' ' .. N(y) .. ')"><circle r="6.5" fill="#05090b" ' ..
                    'stroke="#ff4a3c" stroke-width="1.4"/><path d="M-3 -3L3 3M3 -3L-3 3" stroke="#ff4a3c" stroke-width="1.8"/></g>'
            end
            for _, k in kills do
                local x, y = PX(data.times[k.i]), PY(data[k.index][k.i])
                local c = string.sub(byIndex[k.index].color or 'ffffffff', 3)
                o = o .. '<g transform="translate(' .. N(x) .. ' ' .. N(y - 15) .. ')"><path d="M-9 -9H9V5L0 11L-9 5Z" ' ..
                    'fill="#05090b" stroke="#' .. c .. '" stroke-width="1.3"/><g transform="translate(-7 -8) scale(.2917)">' ..
                    '<path d="' .. kAcu .. '" fill="#f2f7f8"/></g></g>'
            end
            for _, e in ends do
                local y0 = PY(data[e.player.index][count])
                o = o .. '<path d="M' .. N(gx + gw + 2) .. ' ' .. N(y0) .. 'L' .. N(gx + gw + 10) .. ' ' .. N(e.y) ..
                    '" stroke="#' .. string.sub(e.player.color or 'ffffffff', 3) .. '" stroke-dasharray="1.5 2.5" opacity=".55"/>'
            end
            return o
        end)
        for j = 0, 4 do
            local y = gy + gh - gh * j / 4
            canvas.Text(list, gx - 14, y + 5, Short(mx * (j / 4) * (j / 4)), 13, Argb(T.soft), false, 'end')
        end
        for m = 0, minutes, step do
            canvas.Text(list, PX(m * 60), gy + gh + 22, Clock(m * 60), 12.5, Argb(T.soft), false, 'middle')
        end
        -- The names at the line ends; a click picks a line out.
        for _, e in ends do
            local player = e.player
            local index = player.index
            Sign(list, player, gx + gw + 14, e.y - 8, 15, 8)
            local name = string.gsub(tostring(player.name), ' %[.*', '')
            canvas.Text(list, gx + gw + 34, e.y + 5, name, 13.5, player.lost and 'ff8d9a9d' or 'ffeef4f5', screen.hov == index)
            canvas.Area(list, gx + gw + 6, e.y - 10, 182, 19, 20, function(event)
                if event.Type == 'ButtonPress' and event.Modifiers.Left then
                    screen.hov = screen.hov ~= index and index or nil
                    ForkThread(screen.Repaint)
                    return true
                end
            end)
        end
        if not small then
            for i, quick in kQuick do
                local stat = quick[2]
                canvas.Chip(list, X + 8 + (i - 1) * 150, Y + Hd - 34, 140, LangUI.T(quick[1]), s == stat, function()
                    screen.stat, screen.dd = stat, false
                    ForkThread(screen.Repaint)
                end)
            end
        end
        -- The readout: the time under the mouse and everyone's value then, best first.
        local readout = {}
        local line = canvas.Solid(list, gx, gy - 8, 1, gh + 16, 11, '8cffffff')
        table.insert(readout, line)
        local rows = table.getn(players)
        local boxW, boxH = 230, rows * 20 + 40
        local box = canvas.Picture(list, 0, 0, boxW + 2, boxH + 2, 12, 'ebox' .. rows, function()
            return '<path d="' .. P.Box(1, 1, boxW, boxH, 7) .. '" fill="#05090b" fill-opacity=".93" stroke="#' .. T.glow ..
                '" stroke-opacity=".7"/>'
        end)
        table.insert(readout, box)
        local timeText = canvas.Text(list, 0, 0, '', 15, Argb(T.core), true, nil, 13)
        local statText = canvas.Text(list, 0, 0, LangUI.T(kStats[s][1]), 11.5, Argb(T.soft), false, nil, 13)
        table.insert(readout, timeText)
        table.insert(readout, statText)
        local marks = {}
        for i, player in players do
            local m = {}
            m.dot = canvas.Picture(list, 0, 0, 10, 10, 12, 'edot', function()
                return '<circle cx="5" cy="5" r="4" fill="#' .. string.sub(player.color or 'ffffffff', 3) .. '" stroke="#05090b"/>'
            end)
            m.chip = canvas.Solid(list, 0, 0, 10, 10, 13, player.color or 'ffffffff')
            m.name = canvas.Text(list, 0, 0, '', 13, 'ffeef4f5', true, nil, 13)
            m.value = canvas.Text(list, 0, 0, '', 13, 'ffffffff', true, nil, 13)
            marks[i] = m
            for _, c in { m.dot, m.chip, m.name, m.value } do
                table.insert(readout, c)
            end
        end
        local function Hide()
            for _, c in readout do c:Hide() end
        end
        Hide()
        local function Show(mouseX)
            local px = Glass.Px()
            local x = (mouseX - panel.Left()) / px
            local t = math.max(0, math.min(endTime, (x - gx) / gw * endTime))
            local cx = PX(t)
            -- each player's value at t, between the two samples around it
            local at = 1
            while at < count and data.times[at + 1] < t do
                at = at + 1
            end
            local t0, t1 = data.times[at], data.times[math.min(count, at + 1)]
            local k = t1 > t0 and (t - t0) / (t1 - t0) or 0
            local ranked = {}
            for _, player in players do
                local a, b = data[player.index][at], data[player.index][math.min(count, at + 1)]
                table.insert(ranked, { player = player, v = a + (b - a) * k })
            end
            table.sort(ranked, function(p, q) return p.v > q.v end)
            canvas.Pin(line, cx, gy - 8, 1, gh + 16)
            local bx = cx + 16 + boxW > gx + gw and cx - 16 - boxW or cx + 16
            canvas.Pin(box, bx - 1, gy + 7, boxW + 2, boxH + 2)
            timeText:SetText(Clock(t))
            Place(timeText, bx + 12, gy + 30, 15)
            Place(statText, bx + boxW - 12, gy + 30, 11.5, 'end')
            for i, r in ranked do
                local m = marks[i]
                m.dot:SetTexture(Vector.Paint(skin, math.floor(10 * px), math.floor(10 * px), px, '<circle cx="5" cy="5" ' ..
                    'r="4" fill="#' .. string.sub(r.player.color or 'ffffffff', 3) .. '" stroke="#05090b"/>') or '')
                canvas.Pin(m.dot, cx - 5, PY(r.v) - 5, 10, 10)
                m.chip:SetSolidColor(r.player.color or 'ffffffff')
                canvas.Pin(m.chip, bx + 12, gy + 42 + (i - 1) * 20, 10, 10)
                -- the name cut to the room left of the value
                m.name:SetText(OptionsPage.FitLine(m.name, (string.gsub(tostring(r.player.name), ' %[.*', '')),
                    math.floor(150 * px)))
                Place(m.name, bx + 28, gy + 51.5 + (i - 1) * 20, 13)
                m.value:SetText(Short(r.v))
                Place(m.value, bx + boxW - 12, gy + 51.5 + (i - 1) * 20, 13, 'end')
            end
            for _, c in readout do c:Show() end
        end
        canvas.Area(list, gx, gy - 12, gw, gh + 24, 15, function(event)
            if event.Type == 'MouseMotion' or event.Type == 'MouseEnter' then
                Show(event.MouseX)
            elseif event.Type == 'MouseExit' then
                Hide()
            end
        end)
        screen.ShowReadout = Show
        -- The statistic's list, over everything on the page.
        if screen.dd then
            local lx, ly = ddx, Y + 40
            local ddTotal = table.getn(kStats) * 26 + 4
            local ddH = math.min(table.getn(kStats) * 26 + 12, math.max(156, (H - 88) - ly))
            canvas.Picture(list, lx - 1, ly - 1, 332, ddH + 2, 30, 'eddlist', function()
                return '<path d="' .. P.Box(lx, ly, 330, ddH, 6) .. '" fill="#05090b" fill-opacity=".97" stroke="#' .. T.glow ..
                    '" stroke-opacity=".7"/>'
            end)
            local ddScroll = canvas.ScrollArea(list, lx + 2, ly + 4, 326, ddH - 8, 31, {
                wheelStep = 64,
                consumeWheel = true,
                bar = { bx = lx + 320, b0 = ly + 10, bh = ddH - 20, minThumb = 32, depth = 35 },
            })
            local dc = ddScroll.canvas
            local rowW = ddTotal > ddH - 8 and 310 or 322
            for i, stat in kStats do
                local index = i
                local ry = ly + 6 + (i - 1) * 26
                local hov = dc.Solid(list, lx + 4, ry, rowW, 26, 31, Argb(T.glow, 0.1))
                hov:Hide()
                if i == s then
                    dc.Solid(list, lx + 4, ry, 3, 26, 32, Argb(T.core))
                end
                dc.Text(list, lx + 16, ry + 18, LangUI.T(stat[1]), 14, i == s and 'ffffffff' or Argb(T.text), i == s, nil, 33)
                dc.Area(list, lx + 4, ry, rowW, 26, 34, function(event)
                    if event.Type == 'MouseEnter' then
                        hov:Show()
                    elseif event.Type == 'MouseExit' then
                        hov:Hide()
                    elseif event.Type == 'ButtonPress' and event.Modifiers.Left then
                        screen.stat, screen.dd = index, false
                        ForkThread(screen.Repaint)
                        return true
                    end
                end)
            end
            ddScroll:SetContentHeight(ddTotal, true)
            ddScroll:EnsureVisible((s - 1) * 26, 26)
        end
    end

    -- The Chart page's groups (esChart): FAF's bar charts. Overview draws four groups in a panel a player; the other
    -- chips one group for everyone. Each part: label, colour, statistic.
    local kCharts = {
        { LangUI.Mark('Overview') },
        { LangUI.Mark('Mass'), { { LangUI.Mark('Mass collected'), '7fd23a', 4 }, { LangUI.Mark('Mass wasted'), '3e6a17', 13 } } },
        { LangUI.Mark('Energy'), { { LangUI.Mark('Energy collected'), 'ffb02e', 3 }, { LangUI.Mark('Energy wasted'), '9a6418', 10 } } },
        { LangUI.Mark('Built Stats'), { { LangUI.Mark('Air'), '39b0be', 14 }, { LangUI.Mark('Land'), 'a9783a', 17 }, { LangUI.Mark('Naval'), '4a5ee0', 20 },
            { LangUI.Mark('Experimental'), 'b04aa8', 23 }, { LangUI.Mark('Structures'), '7d8a8e', 26 } } },
        { LangUI.Mark('Kill Stats'), { { LangUI.Mark('Air'), '39b0be', 15 }, { LangUI.Mark('Land'), 'a9783a', 18 }, { LangUI.Mark('Naval'), '4a5ee0', 21 },
            { LangUI.Mark('Experimental'), 'b04aa8', 24 }, { LangUI.Mark('Structures'), '7d8a8e', 27 } } },
    }
    local function Final(s, index)
        local values = Series(s)[index]
        return values[table.getn(values)] or 0
    end
    local function Total(group, index)
        local sum = 0
        for _, part in kCharts[group][2] do
            sum = sum + Final(part[3], index)
        end
        return sum
    end
    local function Most(group)
        local most = 0
        for _, player in players do
            most = math.max(most, Total(group, player.index))
        end
        return most
    end
    local function Arc(r, a0, a1)
        local function At(a)
            return N(24 + r * math.cos(a * math.pi / 180)) .. ' ' .. N(24 + r * math.sin(a * math.pi / 180))
        end
        return 'M' .. At(a0) .. 'A' .. r .. ' ' .. r .. ' 0 ' .. (a1 - a0 > 180 and 1 or 0) .. ' 1 ' .. At(a1)
    end
    -- The four groups' signs (48 x 48): mass, energy, built (a wrench), killed (a sight).
    local kGroupIcons = {
        function() return '<g fill="#9be52e"><path d="M5.5 26A18.5 18.5 0 0 1 42.5 26H34A10 10 0 0 0 14 26Z"/>' ..
            '<circle cx="24" cy="24.5" r="5.4"/><path d="M12 33.5H19.6L24 37.6L28.4 33.5H36L24 45Z"/></g>' end,
        function() return '<g fill="none" stroke="#ffa51f" stroke-width="4.4"><path d="' .. Arc(18.5, -38, 128) ..
            '"/><path d="' .. Arc(18.5, 142, 308) .. '"/></g><path d="M29 9L14 25.5H22.5L18 39L34 21.5H25Z" ' ..
            'fill="#ffa51f"/>' end,
        function() return '<path d="M10 40L27 23M24 8a9 9 0 0 0 12 12l4 4-6 6-4-4a9 9 0 0 0-12-12z" fill="none" ' ..
            'stroke="#d9e3e6" stroke-width="4"/>' end,
        function() return '<g fill="none" stroke="#d9e3e6" stroke-width="4"><circle cx="24" cy="24" r="13"/>' ..
            '<path d="M24 4V16M24 32V44M4 24H16M32 24H44"/></g>' end,
    }

    -- One player's Overview panel (esPanel): their mass, energy, units built and units killed, each on the scale of
    -- the best player's.
    local function Panel(X, Y, Wd, Hd, player, small)
        local list = screen.body
        local c = string.sub(player.color or 'ffffffff', 3)
        local base = Y + Hd - (small and 22 or 34)
        local hh = Hd - (small and 62 or 92)
        local bw = math.min(46, (Wd - 40) / 4 * 0.62)
        local step = (Wd - 24) / 4
        local tops = {}
        canvas.Picture(list, X - 1, Y - 1, Wd + 2, Hd + 2, 3, 'epanel' .. player.index .. '|' .. Wd .. 'x' .. Hd, function()
            local d = P.Box(X, Y, Wd, Hd, 7)
            local o = '<path d="' .. d .. '" fill="#04080a" fill-opacity=".55"/><path d="' .. d .. '" fill="#' .. c ..
                '" opacity=".07"/><path d="' .. P.Box(X, Y, Wd, 4, { 7, 7, 0, 0 }) .. '" fill="#' .. c .. '" opacity=".85"/>'
            for j = 0, 2 do
                o = o .. '<path d="M' .. N(X + 10) .. ' ' .. N(base - hh * j / 2) .. 'H' .. N(X + Wd - 10) .. '" stroke="#' ..
                    T.dim .. '" opacity="' .. (j > 0 and '.18' or '.5') .. '"/>'
            end
            for g = 2, 5 do
                local i = g - 1
                local most = Most(g) * 1.12
                local cx = X + 12 + step * (i - 0.5)
                local y = base
                for _, part in kCharts[g][2] do
                    local h = most > 0 and hh * Final(part[3], player.index) / most or 0
                    if h > 0 then
                        o = o .. '<rect x="' .. N(cx - bw / 2) .. '" y="' .. N(y - h) .. '" width="' .. N(bw) .. '" height="' ..
                            N(math.max(0, h - 0.8)) .. '" fill="#' .. part[2] .. '"/>'
                    end
                    y = y - h
                end
                tops[i] = y
                o = o .. '<g transform="translate(' .. N(cx - 8) .. ' ' .. N(base + 5) .. ') scale(.3333)">' ..
                    kGroupIcons[i]() .. '</g>'
            end
            return o
        end)
        Sign(list, player, X + 12, Y + 13, 17, 8)
        canvas.Text(list, X + 36, Y + 27, tostring(player.name), 14.5, player.lost and 'ff8d9a9d' or 'ffeef4f5', true)
        canvas.Text(list, X + Wd - 12, Y + 27, player.status, 12, player.lost and Argb(T.soft) or 'ff7fe08a', true, 'end')
        for g = 2, 5 do
            local i = g - 1
            local cx = X + 12 + step * (i - 0.5)
            canvas.Text(list, cx, (tops[i] or base) - 7, Short(Total(g, player.index)), 12, 'ffffffff', true, 'middle')
        end
    end

    -- One group for everyone (esBars): stacked bars, a legend, each player's total, sign and slot.
    local function Bars(X, Y, Wd, Hd, group)
        local list = screen.body
        local parts = kCharts[group][2]
        local count = math.max(1, table.getn(players))
        local most = Most(group) * 1.08
        local step = (Wd - 40) / count
        local bw = math.min(54, step * 0.58)
        local base = Y + Hd - 44
        local hh = Hd - 110
        local tops = {}
        canvas.Picture(list, X - 1, Y - 1, Wd + 2, Hd + 2, 3, 'ebars' .. group .. '|' .. Wd .. 'x' .. Hd, function()
            local o = '<path d="' .. P.Box(X, Y, Wd, Hd, 8) .. '" fill="#04080a" fill-opacity=".5"/>'
            for i, part in parts do
                o = o .. '<rect x="' .. N(X + Wd - 16 - (table.getn(parts) - i + 1) * 128) .. '" y="' .. N(Y + 16) ..
                    '" width="10" height="10" fill="#' .. part[2] .. '"/>'
            end
            for j = 0, 4 do
                o = o .. '<path d="M' .. N(X + 14) .. ' ' .. N(base - hh * j / 4) .. 'H' .. N(X + Wd - 14) .. '" stroke="#' ..
                    T.dim .. '" opacity="' .. (j > 0 and '.22' or '.6') .. '"/>'
            end
            for p, player in players do
                local cx = X + 20 + step * (p - 0.5)
                local y = base
                for _, part in parts do
                    local h = most > 0 and hh * Final(part[3], player.index) / most or 0
                    if h > 0 then
                        o = o .. '<rect x="' .. N(cx - bw / 2) .. '" y="' .. N(y - h) .. '" width="' .. N(bw) .. '" height="' ..
                            N(math.max(0, h - 1)) .. '" fill="#' .. part[2] .. '"/>'
                    end
                    y = y - h
                end
                tops[p] = y
                o = o .. '<rect x="' .. N(cx - bw / 2) .. '" y="' .. N(y - 3) .. '" width="' .. N(bw) .. '" height="3" fill="#' ..
                    string.sub(player.color or 'ffffffff', 3) .. '"/>'
            end
            return o
        end)
        canvas.Text(list, X + 16, Y + 28, LangUI.T(kCharts[group][1]), 18, 'ffffffff', 'title')
        for i, part in parts do
            canvas.Text(list, X + Wd - 16 - (table.getn(parts) - i + 1) * 128 + 16, Y + 26, LangUI.T(part[1]), 12, Argb(T.text))
        end
        for p, player in players do
            local cx = X + 20 + step * (p - 0.5)
            canvas.Text(list, cx, tops[p] - 10, Short(Total(group, player.index)), 12.5, 'ffffffff', true, 'middle')
            Sign(list, player, cx - 8, base + 8, 16, 8)
            canvas.Text(list, cx, base + 38, 'P' .. player.index, 12, player.lost and 'ff8d9a9d' or Argb(T.text), true,
                'middle')
        end
    end

    -- The Chart page: Overview's panels or one group's bars, and the chips to switch.
    local function Chart(X, Y, Wd, Hd, small)
        if screen.chart == 1 then
            local count = table.getn(players)
            local rows = math.max(2, math.ceil(count / 4))
            local w = (Wd - 3 * 16) / 4
            local h = (Hd - (small and 10 or 56) - (rows - 2) * 10) / rows
            for i, player in players do
                Panel(X + math.mod(i - 1, 4) * (w + 16), Y + math.floor((i - 1) / 4) * (h + 10), w, h, player, small)
            end
        else
            Bars(X, Y, Wd, Hd - 50, screen.chart)
        end
        if not small then
            for i, chart in kCharts do
                local index = i
                canvas.Chip(screen.body, X + (i - 1) * 150, Y + Hd - 34, 140, LangUI.T(chart[1]), screen.chart == i, function()
                    screen.chart = index
                    ForkThread(screen.Repaint)
                end)
            end
        end
    end

    Paint = function()
        if current ~= screen then
            return
        end
        canvas.Clear(screen.body)
        Tabs()
        local cX, cY, cW = 40, 170, W - 80
        if kPages[screen.page] == 'Standard' then
            Standard(cX, cY, cW)
        elseif kPages[screen.page] == 'Chart' then
            Chart(cX, cY, cW, H - 270)
        elseif kPages[screen.page] == 'Graph' then
            Graph(cX, cY, cW, H - 270)
        elseif kPages[screen.page] == 'Dual' then
            local half = (H - 270) / 2 - 8
            Graph(cX, cY, cW, half, true)
            Chart(cX, cY + half + 16, cW, half, true)
        end
    end

    -- The replay's ID, a click copies it; Exit.
    local id = UIUtil.GetReplayId and UIUtil.GetReplayId() or nil
    local ix, iy = 40, H - 72
    canvas.Picture(screen.fixed, ix - 1, iy - 1, 252, 32, 6, 'eid', function()
        return '<path d="' .. P.Box(ix, iy, 250, 30, 5) .. '" fill="#04080a" fill-opacity=".6" stroke="#' .. T.dim .. '"/>' ..
            '<g fill="none" stroke="#' .. T.core .. '" stroke-width="1.3"><rect x="' .. N(ix + 165.5) .. '" y="' ..
            N(iy + 8.5) .. '" width="8" height="10" rx="1"/><path d="M' .. N(ix + 168.5) .. ' ' .. N(iy + 8.5) .. 'V' ..
            N(iy + 6.5) .. 'H' .. N(ix + 176.5) .. 'V' .. N(iy + 16.5) .. 'H' .. N(ix + 173.5) .. '"/></g>'
    end)
    canvas.Fit(canvas.Text(screen.fixed, ix + 12, iy + 20, LangUI.T('Replay ID'), 13, Argb(T.soft)), 64)
    canvas.Fit(canvas.Text(screen.fixed, ix + 80, iy + 20, id and tostring(id) or LangUI.T('not saved'), 14, 'ffeef4f5',
        true), 80)
    local copyText = canvas.Fit(canvas.Text(screen.fixed, ix + 184, iy + 20, LangUI.T('Copy'), 12.5, Argb(T.core), true), 60)
    canvas.Area(screen.fixed, ix, iy, 250, 30, 20, function(event)
        if event.Type == 'ButtonPress' and event.Modifiers.Left and id then
            if rawget(_G, 'CopyToClipboard') then
                CopyToClipboard(tostring(id))
            end
            copyText:SetText(LangUI.T('Copied'))
            canvas.Fit(copyText, 60)
            return true
        end
    end)
    canvas.Button(screen.fixed, W - 300, H - 84, 250, 52, LangUI.T('Exit'), 20, function()
        if onExit then
            onExit()
        end
    end)
    screen.Repaint = Paint
    Paint()
    LOG('END SCREEN: open (updated visuals), ' .. table.getn(players) .. ' players')
    return screen
end
