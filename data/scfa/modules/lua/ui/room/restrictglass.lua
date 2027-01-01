-- The lobby room's window of unit restrictions, as the design lays it out (restrict.js) and in the menus' style: ready
-- sets and FAF's presets by what they do on the left, what every faction can build side by side in the middle, the unit
-- or preset under the mouse on the right with what the choice means, and what is on along the bottom. The choices
-- themselves are restrict.lua's. A small window leaves the right side out: the game's own tooltips stand in for it.

local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Edit = import('/lua/maui/edit.lua').Edit
local Factions = import('/lua/factions.lua')
local Tooltip = import('/lua/ui/game/tooltip.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Analyzer = import('/lua/ui/lobby/unitsanalyzer.lua')
local Presets = import('/lua/ui/lobby/unitsrestrictions.lua')
local UnitsTooltip = import('/lua/ui/lobby/unitstooltip.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
local GlassWin = import('/scfa/modules/lua/ui/game/glasswin.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local MenuGlass = import('/scfa/modules/lua/ui/launcher/menuglass.lua')
local Restrict = import('/scfa/modules/lua/ui/room/restrict.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')

local P = Vector.Parts
local Argb = Glass.Argb
local T, Mark = Lang.T, Lang.Mark

local kRed, kPale = 'ff5a4a', 'ffffb0a6'
local kText = 'ffe6f0f2'
local kPitch = 49 -- of the tiles
local kDetail = 336 -- the right side's width
local kFactions = { 'UEF', 'CYBRAN', 'AEON', 'SERAPHIM' } -- and what mods add after them
local current = false

--- The window on screen, or false.
function Current()
    return current
end

--- Takes down a window that failed while it was filled, so FAF's own can stand in for it.
function Abandon()
    Analyzer.StopBlueprints()
    if current then
        current.Abandon()
        current = false
    end
end

--- The window's size in the design's pixels for `w` x `h` of them on screen; smaller than the smallest, the window is
--- made smaller as a whole (GlassWin.Open).
function SizeFor(w, h)
    return math.max(1180, math.min(1864, math.floor(w) - 40)), math.max(720, math.min(1040, math.floor(h) - 40))
end

local function Click()
    PlaySound(Sound({ Cue = 'UI_Tab_Click_01', Bank = 'Interface' }))
end

local function FactionName(name)
    local index = Factions.FactionIndexMap[string.lower(name)]
    return index and LOC(Factions.Factions[index].DisplayName) or name
end

local function Number(value)
    local text = tostring(math.floor(value + 0.5))
    while true do
        local out, n = string.gsub(text, '^(%-?%d+)(%d%d%d)', '%1 %2')
        text = out
        if n == 0 then return text end
    end
end

--- A unit's own name, or nil, and what it is.
local function NamesOf(unit)
    local bp = unit.bp
    if unit.upgrade then
        return nil, LOC(bp.Name) or unit.id
    end
    local nick = LOC(bp.General.UnitName)
    return nick ~= '' and nick or nil, LOC(bp.Description) or LOC(bp.Name) or unit.id
end

--- What a unit is told by: { label, text, colour or nil }.
function NumbersOf(unit, eco)
    local bp, list = unit.bp, {}
    local function Add(label, value, color, sign)
        if value and value > 0 then
            table.insert(list, { label, (sign or '') .. Number(value), color })
        end
    end
    Add(T('Mass'), eco.BuildCostMass, 'ff8fe06a')
    Add(T('Energy'), eco.BuildCostEnergy, 'ffffd24a')
    Add(T('Build time'), eco.BuildTime)
    if unit.upgrade then
        Add(T('Health'), bp.NewHealth, nil, '+')
        Add(T('Shield'), bp.ShieldMaxHealth)
        Add(T('Range'), bp.NewMaxRadius)
        return list
    end
    Add(T('Health'), bp.Defense.MaxHealth or bp.Defense.Health)
    Add(T('Shield'), bp.Defense.Shield.ShieldMaxHealth)
    Add(T('Speed'), bp.CategoriesHash.STRUCTURE and 0 or bp.Air.MaxAirspeed and bp.Air.MaxAirspeed > 0 and bp.Air.MaxAirspeed or
        bp.Physics.MaxSpeed)
    local range = 0
    for _, weapon in bp.Weapon or {} do
        if weapon.WeaponCategory and weapon.WeaponCategory ~= 'Death' and (weapon.MaxRadius or 0) > range then
            range = weapon.MaxRadius
        end
    end
    Add(T('Range'), range)
    Add(T('Vision'), bp.Intel.VisionRadius)
    return list
end

--- FAF's blueprints as restrict.lua takes them: the factions in order, their units in FAF's groups.
local function FactionsOf(blueprints)
    local by, order = {}, {}
    for _, bp in blueprints do
        if bp.Faction then
            by[bp.Faction] = by[bp.Faction] or {}
            table.insert(by[bp.Faction], bp)
        end
    end
    for _, name in kFactions do
        if by[name] then table.insert(order, name) end
    end
    local others = {}
    for name in by do
        if not table.find(kFactions, name) then table.insert(others, name) end
    end
    table.sort(others)
    for _, name in others do table.insert(order, name) end
    local list = {}
    for i, name in order do
        local units = Analyzer.GetUnitsGroups(by[name], { Name = name, Blueprints = by[name] }).Units
        for group, of in units do -- by blueprint key, which FAF's list has as numbers
            local keyed = {}
            for _, bp in of do keyed[bp.Key or bp.ID] = bp end
            units[group] = keyed
        end
        list[i] = { name = name, units = units }
    end
    return list
end

--- A picture `w` x `h` design pixels that any number of tiles show, drawn from `body` in its own pixels.
local function Shared(canvas, w, h, body)
    local px = Glass.Px()
    return Vector.Paint(canvas.skin, math.max(1, math.floor(w * px)), math.max(1, math.floor(h * px)), px, body)
end

--- A scrolling list of sections of tiles in the box x, y, w, h (glass.lua ScrollArea): each section has a heading and
--- `bands` columns side by side, each a run of tiles `size` large every `pitch`. Only the lines in view have controls;
--- one that scrolls out gives them to the next that comes in. `o` has
---   Dress(tile)            makes a new tile's parts on tile.area
---   Paint(tile, item)      shows `item` on it
---   Head(section)          title, count, action (a word at its right end, or nil)
---   OnTile(item, event), OnHead(section), OnHover(item or false, area)
local function Flow(win, list, x, y, w, h, bands, size, pitch, o)
    local canvas, px = win.canvas, win.px
    local flow = { lines = {} }
    local seen = {} -- the lines that have controls
    local tiles, heads = {}, {} -- the controls no line has
    local made = {}
    local bandWidth = (w - 14) / bands
    local perRow = math.max(1, math.floor((bandWidth - 6) / pitch))
    local viewH = h - 4
    local View
    local scroll = canvas.ScrollArea(list, x, y + 2, w, viewH, 3, {
        wheelStep = pitch * 2, consumeWheel = true, bar = { bx = x + w - 6, b0 = y + 8, bh = h - 16, minThumb = 28 },
        onScroll = function(pos) View(pos) end,
    })
    local inner = scroll.canvas
    local light = inner.Solid(made, x, y, size, size, 11, Argb(canvas.T.glow, 0.28))
    light:Hide()
    local lit = false -- the tile under it

    local function NewTile()
        local tile = { on = true }
        tile.area = inner.Area(made, x, y, size, size, 7, function(event)
            if event.Type == 'MouseEnter' then
                light.Left:Set(tile.area.Left)
                light.Top:Set(tile.area.Top)
                light:Show()
                lit = tile
                o.OnHover(tile.item, tile.area)
            elseif event.Type == 'MouseExit' then
                if lit == tile then
                    light:Hide()
                    lit = false
                end
                o.OnHover(false, tile.area)
            elseif event.Type == 'ButtonPress' or event.Type == 'ButtonDClick' then
                o.OnTile(tile.item, event)
                return true
            end
            return false
        end)
        o.Dress(tile)
        return tile
    end
    local function NewHead()
        local head = { on = true }
        head.bar = inner.Solid(made, x + 2, y, w - 16, 24, 4, Argb(canvas.T.glow, 0.07))
        head.title = inner.Text(made, x, y, '', 13.5, Argb(canvas.T.glow), true)
        head.count = inner.Text(made, x, y, '', 12.5, Argb(canvas.T.soft))
        head.action = inner.Text(made, x, y, '', 13, kPale, true)
        local drop = math.floor(4 * px)
        head.title.Left:Set(function() return head.bar.Left() + drop * 2 end)
        head.title.Top:Set(function() return head.bar.Top() + drop - 1 end)
        head.count.Left:Set(function() return head.title.Right() + drop * 2 end)
        head.count.Top:Set(function() return head.bar.Top() + drop end)
        head.action.Left:Set(function() return head.bar.Right() - drop * 2 - head.action.Width() end)
        head.action.Top:Set(function() return head.bar.Top() + drop - 1 end)
        head.area = inner.Area(made, x + 2, y, w - 16, 24, 20, function(event)
            if event.Type == 'MouseEnter' and head.acts then
                head.action:SetColor('ffffffff')
            elseif event.Type == 'MouseExit' and head.acts then
                head.action:SetColor(head.color)
            elseif event.Type == 'ButtonPress' and head.acts and event.MouseX > head.action.Left() - drop * 3 then
                o.OnHead(head.section)
                return true
            end
            return false
        end)
        head.parts = { head.bar, head.title, head.count, head.action, head.area }
        return head
    end
    local function PaintHead(head)
        local title, count, action, color = o.Head(head.section)
        head.title:SetText(title)
        head.count:SetText(count or '')
        head.action:SetText(action or '')
        head.acts, head.color = action and true or false, color or kPale
        head.action:SetColor(head.color)
    end

    local function Leave(line)
        for i = table.getn(line.tiles), 1, -1 do
            table.insert(tiles, line.tiles[i])
        end
        if line.head then
            table.insert(heads, line.head)
        end
        line.tiles, line.head = nil, nil
    end
    local function Enter(line)
        line.tiles = {}
        local ly = y + 2 + line.at
        if not line.row then
            local head = table.remove(heads) or NewHead()
            line.head, head.section = head, line.section
            inner.Pin(head.bar, x + 2, ly)
            inner.Pin(head.area, x + 2, ly)
            PaintHead(head)
            if not head.on then
                head.on = true
                for _, part in head.parts do part:Show() end
            end
            return
        end
        for b, band in line.section.bands do
            for c = 1, line.per do
                local item = band[(line.row - 1) * line.per + c]
                if item then
                    local tile = table.remove(tiles) or NewTile()
                    table.insert(line.tiles, tile)
                    tile.item = item
                    inner.Pin(tile.area, x + 8 + (b - 1) * bandWidth + (c - 1) * pitch, ly)
                    if not tile.on then
                        tile.on = true
                        tile.area:Show()
                    end
                    o.Paint(tile, item)
                end
            end
        end
    end
    -- Gives the lines in view their controls, `pos` scrolled down.
    View = function(pos)
        flow.pos = pos
        if not flow.made then
            return
        end
        local now, came = {}, {}
        for _, line in flow.lines do
            if line.at + line.h > pos and line.at < pos + viewH then
                table.insert(now, line)
                if not line.tiles then table.insert(came, line) end
            end
        end
        local gone = false
        for i = table.getn(seen), 1, -1 do
            local line = seen[i]
            if line.at + line.h <= pos or line.at >= pos + viewH or line.old then
                Leave(line)
                gone = true
            end
        end
        seen = now
        if came[1] then
            win.Later(function()
                for _, line in came do Enter(line) end
            end)
        end
        if gone then
            for _, tile in tiles do
                if tile.on then
                    tile.on = false
                    tile.area:Hide()
                    if lit == tile then
                        light:Hide()
                        lit = false
                    end
                end
            end
            for _, head in heads do
                if head.on then
                    head.on = false
                    for _, part in head.parts do part:Hide() end
                end
            end
        end
    end
    --- Shows what is in view as it stands now.
    function flow.Show()
        for _, line in seen do
            for _, tile in line.tiles do o.Paint(tile, tile.item) end
            if line.head then PaintHead(line.head) end
        end
    end
    --- Scrolls to the line `at` (the first is 0).
    function flow.ScrollTo(at)
        local line = flow.lines[math.max(1, math.min(table.getn(flow.lines), at + 1))]
        if line then scroll:ScrollTo(line.at - 5) end
    end
    --- Shows other sections, from the top unless `keep`.
    function flow.Set(sections, keep)
        for _, line in seen do line.old = true end
        flow.lines = {}
        local at = 5
        for _, section in sections do
            table.insert(flow.lines, { at = at, h = 24, section = section })
            at = at + 30
            local per = math.min(section.per or perRow, perRow)
            local rows = 0
            for _, band in section.bands do
                rows = math.max(rows, math.ceil(table.getn(band) / per))
            end
            for r = 1, rows do
                table.insert(flow.lines, { at = at, h = size, section = section, row = r, per = per })
                at = at + pitch
            end
            at = at + 6
        end
        flow.made = false -- the area tells its place while it is resized: the lines are laid out once
        win.Later(function() scroll:SetContentHeight(at, not keep) end)
        flow.made = true
        View(scroll:ScrollPos())
    end
    return flow
end

--- Opens it over `parent` with FAF's arguments: `initial` the keys that are on, OnOk(keys), OnCancel(), `isHost` whether
--- they can be changed. `OnFailed()` runs when it can't show the units once they are read, for FAF's own window.
function Open(parent, initial, OnOk, OnCancel, isHost, OnFailed)
    local frame = parent:GetRootFrame()
    local W, H = SizeFor(frame.Width() / Glass.Px(), frame.Height() / Glass.Px())
    local win, model
    win = GlassWin.Open(parent, W, H, '<LOC restricted_units_dlg_0000>Unit Manager', {
        name = 'glass unit restrictions', style = MenuGlass.Style(),
        onEnter = function() win.Ok() end,
        onCancel = function()
            Analyzer.StopBlueprints()
            OnCancel()
        end,
    })
    current = win
    local root, canvas, fixed = win.root, win.canvas, win.fixed
    local OnDestroy = root.OnDestroy
    root.OnDestroy = function(self)
        if current == win then
            current = false
        end
        if not win.closed then -- the room went away under it
            win.closed = true
            Analyzer.StopBlueprints()
        end
        UnitsTooltip.Destroy()
        Tooltip.DestroyMouseoverDisplay()
        OnDestroy(self)
    end
    win.Ok = function()
        if win.closed then
            return
        elseif not isHost or not model then
            win.Cancel()
            return
        end
        local keys = model.Result()
        win.Close(function() OnOk(keys) end)
    end

    local C = canvas.T
    local waiting = {}
    local bar, words
    win.Later(function()
        words = canvas.Text(waiting, W / 2, H / 2 - 18, T('Reading the units'), 17, kText, true, 'middle')
        canvas.Solid(waiting, W / 2 - 240, H / 2, 480, 4, 5, Argb(C.dim, 0.45))
        bar = canvas.Solid(waiting, W / 2 - 240, H / 2, 480, 4, 6, Argb(C.glow))
        bar.Width:Set(1)
    end)
    local full = math.floor(480 * win.px)

    local notifier = import('/lua/ui/lobby/tasknotifier.lua').Create()
    notifier:Reset()
    notifier.OnProgressCallback = function()
        if not win.closed then
            bar.Width:Set(math.max(1, math.floor(full * math.min(1, notifier.totalProgress or 0))))
        end
    end
    notifier.OnCompleteCallback = function()
        if win.closed or model then
            return
        end
        local started = CurrentTime()
        local ok, why = pcall(function()
            canvas.Clear(waiting)
            model = Restrict.Model(FactionsOf(Analyzer.GetBlueprintsList().All), Presets.GetPresetsData(), initial)
            win.model = model
            win.Later(function() Fill(win, model, isHost) end)
        end)
        if not ok then
            WARN('RESTRICTIONS: the updated window failed: ' .. tostring(why))
            win.Abandon()
            if OnFailed then OnFailed() end
            return
        end
        LOG(string.format('RESTRICTIONS: open, %d units, %d on, %.0f ms', table.getn(model.units),
            table.getn(model.Result()), (CurrentTime() - started) * 1000))
    end
    Analyzer.FetchBlueprints(import('/lua/mods.lua').GetGameMods(), false, notifier)
    return win
end

--- Fills the window once the units are read.
function Fill(win, model, isHost)
    local canvas, fixed, W, H = win.canvas, win.fixed, win.W, win.H
    local C = canvas.T
    local units, presets = model.units, model.presets
    local wide = W >= 1560 -- room for the right side
    local L, R, top, bot = 34, W - 36, 84, H - 92
    local leftW = W >= 1400 and 372 or 274
    local midX = L + leftW + 18
    local midW = (wide and R - kDetail - 16 or R) - midX
    local view = { faction = 0, tech = 0, banned = false, search = '', shown = false }
    win.view = view
    local count = table.getn(units)
    local Changed, Filter

    -- A word that can be on, as wide as it is; returns its width. It is drawn again with its list.
    local function Chip(list, x, y, label, on, red, onClick)
        local text = canvas.Text(list, x + 12, y + 19, label, 13.5, on and 'ffffffff' or Argb(C.text), true)
        local w = text.Width() / win.px + 24
        local color = red and kRed or C.glow
        canvas.Picture(list, x - 1, y - 1, w + 2, 30, 6, 'rchip', function()
            return '<path d="' .. canvas.Box(x, y, w, 28, 5) .. '" fill="#' .. (on and color or canvas.ground) .. '" fill-opacity="' ..
                (on and '.28' or '.6') .. '" stroke="#' .. (on and (red and 'ff8a7c' or C.core) or C.dim) ..
                '" stroke-opacity="' .. (on and '1' or '.55') .. '"/>'
        end)
        local light = canvas.Solid(list, x + 1, y + 1, w - 2, 26, 7, Argb(color, 0.16))
        light:Hide()
        if onClick then
            canvas.Area(list, x, y, w, 28, 20, function(event)
                if event.Type == 'MouseEnter' then
                    light:Show()
                elseif event.Type == 'MouseExit' then
                    light:Hide()
                elseif event.Type == 'ButtonPress' then
                    Click()
                    onClick()
                    return true
                end
            end)._scfaLabel = label
        end
        return w
    end
    local function Panel(x, y, w, h)
        canvas.Picture(fixed, x - 2, y - 2, w + 4, h + 4, 2, 'rpanel', function()
            return '<path d="' .. canvas.Box(x, y, w, h, 8) .. '" fill="#' .. canvas.ground .. '" fill-opacity=".62" stroke="#' .. C.dim ..
                '" stroke-opacity=".5"/>'
        end)
    end

    -- The pictures every tile shares.
    local size, big = 44, 60
    local function Frames(s)
        local function Face(rim, width, more)
            return Shared(canvas, s, s, '<path d="' .. canvas.Box(0.7, 0.7, s - 1.4, s - 1.4, 5) .. '" ' .. rim .. ' stroke-width="' ..
                width .. '"/>' .. (more or ''))
        end
        local function No(width)
            local c = s - 11
            return '<g transform="translate(' .. c .. ' ' .. c .. ')"><circle r="8" fill="#1a0604" fill-opacity=".9" stroke="#' ..
                kRed .. '" stroke-width="' .. width .. '"/><path d="M-3.4 -3.4L3.4 3.4M3.4 -3.4L-3.4 3.4" stroke="#ffb0a6" ' ..
                'stroke-width="2.2"/></g>'
        end
        local dark = 'fill="#080303" fill-opacity=".62" stroke="#' .. kRed .. '"'
        return {
            free = Face('fill="none" stroke="#' .. C.dim .. '" stroke-opacity=".55"', 1.1),
            [1] = Face(dark, 1.1, No(1.4)),
            [2] = Face(dark, 2, No(2.6)),
            mod = Shared(canvas, s, s, '<path d="M2 2h15v13H2z" fill="#aa00ff" fill-opacity=".85"/><path d="M5.5 12V5l4 4.5L13.5 5v7" ' ..
                'fill="none" stroke="#ffffff" stroke-width="1.7"/>'), -- a unit of a mod, as FAF marks it
        }
    end
    local frames = { [size] = Frames(size), [big] = Frames(big) }
    local s = 46
    local function PresetFace(style)
        return Shared(canvas, s, s, '<path d="' .. canvas.Box(0.9, 0.9, s - 1.8, s - 1.8, 6) .. '" ' .. style .. '/>')
    end
    local presetFace = {
        off = PresetFace('fill="#' .. canvas.ground .. '" fill-opacity=".6" stroke="#' .. C.dim .. '" stroke-opacity=".6"'),
        covered = PresetFace('fill="#' .. canvas.ground .. '" fill-opacity=".6" stroke="#' .. kRed .. '" stroke-opacity=".7" stroke-dasharray="4 3"'),
        on = PresetFace('fill="#' .. kRed .. '" fill-opacity=".34" stroke="#ff8a7c" stroke-width="1.8"'),
    }
    local grounds = {}
    for _, kind in { 'land', 'air', 'sea', 'amph' } do
        grounds[kind] = UIUtil.UIFile('/icons/units/' .. kind .. '_up.dds')
    end
    local function Inner(tile, by, d)
        local b = Bitmap(tile.area)
        b:DisableHitTest()
        local inset = math.floor(by * win.px)
        b.Left:Set(function() return tile.area.Left() + inset end)
        b.Top:Set(function() return tile.area.Top() + inset end)
        b.Right:Set(function() return tile.area.Right() - inset end)
        b.Bottom:Set(function() return tile.area.Bottom() - inset end)
        canvas.Depth(b, d)
        return b
    end
    local function Image(unit)
        unit.image = unit.image or Analyzer.GetImagePath(unit.bp, model.factions[unit.faction].name)
        return unit.image
    end
    local function Ground(unit)
        return not unit.upgrade and (grounds[unit.bp.General.Icon or 'land'] or grounds.land) or nil
    end

    -- ---- the left side: ready sets and the presets ----
    canvas.Text(fixed, L + 2, top + 12, T('Ready sets'), 15.5, 'fff4fbfc', 'title')
    local sets, setsBottom = {}, top + 92
    local function PaintSets()
        canvas.Clear(sets)
        local x, y = L, top + 22
        for i, def in Restrict.ReadySets do
            local set = def[2]
            local probe = canvas.Text(sets, 0, 0, T(def[1]), 13.5, '00000000', true)
            local w = probe.Width() / win.px + 24
            probe:Hide() -- only measured; its shadow would show
            if x + w > L + leftW and x > L then
                x, y = L, y + 34
            end
            Chip(sets, x, y, T(def[1]), model.IsSet(set), true, isHost and function()
                model.ToggleSet(set)
                Changed()
            end)
            x = x + w + 6
        end
        setsBottom = y + 28
    end
    PaintSets()
    local presetY = setsBottom + 12
    Panel(L - 4, presetY, leftW + 8, bot - presetY)

    -- ---- the right side ----
    local detail, OnHover = {}, nil
    local dx = R - kDetail
    local meansH = 170
    local detailH = bot - top - meansH - 12
    if wide then
        Panel(dx, top, kDetail, detailH)
        Panel(dx, bot - meansH, kDetail, meansH)
    end
    local function Wrapped(list, x, y, w, text, size2, color, most)
        local lines = import('/lua/maui/text.lua').WrapText(text, w * win.px, function(part)
            local probe = win.probe
            if not probe or probe.size ~= size2 then
                probe = canvas.Text(fixed, 0, 0, '', size2, '00000000')
                probe.size = size2
                probe:Hide()
                win.probe = probe
            end
            return probe:GetStringAdvance(part)
        end)
        local n = 0
        for i, line in lines do
            if most and i > most then break end
            canvas.Text(list, x, y + n * (size2 + 6), line, size2, color)
            n = n + 1
        end
        return y + n * (size2 + 6)
    end
    local function Head(list, x0, x1, y, label)
        local text = canvas.Text(list, x0, y, label, 14, Argb(C.glow), true)
        canvas.Solid(list, x0 + text.Width() / win.px + 12, y - 5, x1 - x0 - text.Width() / win.px - 12, 1, 5, Argb(C.dim, 0.6))
    end
    local function Picture(list, texture, x, y, w, d)
        local b = Bitmap(canvas.panel)
        b:SetTexture(texture)
        b:DisableHitTest()
        canvas.Pin(b, x, y, w, w)
        canvas.Depth(b, d)
        table.insert(list, b)
        return b
    end
    local function PresetIcon(preset)
        preset.image = preset.image or Analyzer.GetImagePath(preset.data, '')
        return preset.image
    end
    local function ShowPreset(key)
        local preset, on = presets[key], model.on[key]
        local x, r, y = dx + 18, dx + kDetail - 18, top
        Picture(detail, PresetIcon(preset), x, y + 18, 64, 6)
        local y1 = Wrapped(detail, x + 78, y + 40, r - x - 78, LOC(preset.name), 18, 'fff4fbfc', 2)
        canvas.Text(detail, x + 78, y1, on and T('Banned') or T('Preset'), 13.5, on and 'ffff8a7c' or Argb(C.glow), true)
        y1 = Wrapped(detail, x, y + 114, r - x, LOC(preset.tooltip) or '', 14.5, 'ffdfe8ea', 5) + 10
        local n = table.getn(preset.ban)
        Head(detail, x, r, y1, Lang.N(n, 'Bans %d unit', 'Bans %d units'))
        local rows = math.max(1, math.floor((top + detailH - y1 - 40) / 43))
        for j = 1, math.min(n, rows * 7) do
            Picture(detail, Image(units[preset.ban[j]]), x + math.mod(j - 1, 7) * 43, y1 + 14 + math.floor((j - 1) / 7) * 43, 39, 6)
        end
        if n > rows * 7 then
            canvas.Text(detail, x, y1 + 14 + rows * 43 + 14, T('and %d more', n - rows * 7), 13.5, Argb(C.soft))
        end
    end
    local kSlots = { LEFT = Mark('left arm'), RIGHT = Mark('right arm'), BACK = Mark('back') }
    local function ShowUnit(i)
        local unit = units[i]
        local faction = model.factions[unit.faction].name
        local state = model.Banned(i)
        local light = Vector.Palette(string.lower(faction)).glow
        local x, r, y = dx + 18, dx + kDetail - 18, top
        canvas.Picture(detail, x - 1, y + 17, 90, 90, 5, 'rbig', function()
            return '<path d="' .. canvas.Box(x, y + 18, 88, 88, 7) .. '" fill="#0b1316" stroke="#' .. (state and kRed or light) ..
                '" stroke-width="1.6"/>'
        end)
        local ground = Ground(unit)
        if ground then Picture(detail, ground, x + 4, y + 22, 80, 6) end
        Picture(detail, Image(unit), x + 4, y + 22, 80, 7)
        local nick, what = NamesOf(unit)
        local y1 = Wrapped(detail, x + 102, y + 36, r - x - 102, nick or what, 18, 'fff4fbfc', 2)
        local under = nick and what or unit.upgrade and (unit.group == 'ACU' and T('Commander upgrade') or T('Support commander upgrade'))
        if under then
            y1 = Wrapped(detail, x + 102, y1 - 3, r - x - 102, under, 13.5, Argb(C.soft), 2)
        end
        local rank = unit.upgrade and kSlots[unit.bp.Slot or ''] and T(kSlots[unit.bp.Slot]) or
            unit.tech == 4 and T('experimental') or unit.tech > 0 and T('tech %d', unit.tech)
        canvas.Text(detail, x + 102, y1 + 1, FactionName(faction) .. (rank and '  -  ' .. rank or ''), 13.5, 'ff' .. light, true)
        y1 = y + 142
        Head(detail, x, r, y1, T('Numbers'))
        local numbers = NumbersOf(unit, Analyzer.GetEconomyStats(unit.bp))
        for j, one in numbers do
            local cx, cy = x + math.mod(j - 1, 2) * 156, y1 + 27 + math.floor((j - 1) / 2) * 24
            canvas.Text(detail, cx, cy, one[1], 14, Argb(C.soft))
            canvas.Text(detail, cx + 142, cy, one[2], 14.5, one[3] or 'ffeef4f5', true, 'end')
        end
        y1 = y1 + 27 + math.ceil(table.getn(numbers) / 2) * 24 + 14
        Head(detail, x, r, y1, state and T('Banned') or T('Allowed'))
        y1 = y1 + 26
        if state == 2 then
            canvas.Text(detail, x, y1, isHost and T('By itself: click it to allow it again.') or T('By itself'), 14, kPale)
            y1 = y1 + 24
        elseif not state and isHost then
            canvas.Text(detail, x, y1, T('Click it to ban it.'), 14, Argb(C.soft))
            y1 = y1 + 24
        end
        local matches = model.Matches(i)
        local below = matches[1] and 118 or 10
        for _, key in model.By(i) do
            if y1 > top + detailH - below then break end
            Picture(detail, PresetIcon(presets[key]), x, y1 - 16, 22, 6)
            local name = canvas.Text(detail, x + 30, y1, '', 14, kPale)
            win.Fit(name, T('By the preset "%s"', LOC(presets[key].name)), r - x - 34)
            y1 = y1 + 26
        end
        if matches[1] and y1 < top + detailH - 112 then
            local my = top + detailH - 98
            Head(detail, x, r, my, T('Its match in other factions'))
            for j, at in matches do
                if j > 3 then break end
                local cx = x + (j - 1) * 48
                Picture(detail, Image(units[at]), cx, my + 14, 42, 6)
                Picture(detail, frames[size][model.Banned(at) or 'free'], cx - 1, my + 13, 44, 7)
            end
            if isHost then
                Wrapped(detail, x + 156, my + 32, r - x - 156, T('Shift + click changes it for everyone'), 13, Argb(C.soft), 2)
            end
        end
    end
    local function PaintDetail()
        if not wide then return end
        win.Later(function()
            canvas.Clear(detail)
            local shown = view.shown
            if not shown then
                Wrapped(detail, dx + 18, top + 34, kDetail - 36, T('Point at a unit or a preset to see what it is and what it bans.'),
                    15, Argb(C.soft))
            elseif type(shown) == 'string' then
                ShowPreset(shown)
            else
                ShowUnit(shown)
            end
        end)
    end
    OnHover = function(item, area)
        if item then
            PlaySound(Sound({ Cue = 'UI_MFD_Rollover', Bank = 'Interface' }))
        end
        if wide then
            if item and item ~= view.shown then
                view.shown = item
                PaintDetail()
            end
        elseif type(item) == 'string' then
            Tooltip.CreateMouseoverDisplay(area, { text = LOC(presets[item].name), body = LOC(presets[item].tooltip) }, nil, true)
        elseif item then
            UnitsTooltip.Create(area, units[item].bp)
        else
            UnitsTooltip.Destroy()
            Tooltip.DestroyMouseoverDisplay()
        end
    end

    -- ---- the presets' list ----
    local presetList = Flow(win, fixed, L - 2, presetY + 2, leftW + 4, bot - presetY - 4, 1, s, kPitch, {
        Dress = function(tile)
            tile.icon = Inner(tile, 5, 8)
        end,
        Paint = function(tile, key)
            local on = model.on[key]
            local covered = not on and model.Covered(key)
            tile.area:SetTexture(presetFace[on and 'on' or covered and 'covered' or 'off'])
            if tile.key ~= key then
                tile.key = key
                tile.area._scfaLabel = key
                tile.icon:SetTexture(PresetIcon(presets[key]))
            end
            tile.icon:SetAlpha(covered and 0.45 or 1)
        end,
        Head = function(section)
            local on = 0
            for _, key in section.bands[1] do
                if model.on[key] then on = on + 1 end
            end
            return section.title, on > 0 and T('%d on', on) or ''
        end,
        OnHover = OnHover,
        OnTile = function(key)
            if isHost then
                Click()
                model.TogglePreset(key)
                Changed()
            end
        end,
    })
    do
        local sections = {}
        for _, def in model.PresetSections() do
            table.insert(sections, { title = T(def[1]), bands = { def[2] }, per = def[3] })
        end
        presetList.Set(sections)
    end

    -- ---- the middle: search and filters, the factions, their units ----
    local filters, headers, unitList = {}, {}, nil
    canvas.Picture(fixed, midX - 1, top - 1, 232, 32, 5, 'rsearch', function()
        return '<path d="' .. canvas.Box(midX, top, 230, 30, 5) .. '" fill="#' .. canvas.ground .. '" fill-opacity=".85" stroke="#' .. C.glow ..
            '" stroke-opacity=".7"/><g transform="translate(' .. P.N(midX + 10) .. ' ' .. P.N(top + 7) .. ')" fill="none" stroke="#' ..
            C.soft .. '" stroke-width="1.8"><circle cx="7" cy="7" r="5"/><path d="M11 11l4.5 4.5"/></g>'
    end)
    local hint = canvas.Text(fixed, midX + 36, top + 20.5, T('Type a name to search'), 14, Argb(C.dim))
    local edit = Edit(win.panel)
    win.edit = edit
    canvas.Pin(edit, midX + 36, top + 6, 184, 19)
    canvas.Depth(edit, 14)
    edit:SetFont(UIUtil.bodyFont, 14.5 * 0.8)
    edit:SetForegroundColor('ffffffff')
    edit:SetBackgroundColor('00000000')
    edit:SetHighlightForegroundColor('ff05090b')
    edit:SetHighlightBackgroundColor(Argb(C.glow))
    edit:SetCaretColor(Argb(C.core))
    edit:ShowBackground(false)
    edit:SetDropShadow(false)
    edit:SetMaxChars(24)
    edit.OnTextChanged = function(self, text)
        view.search = text
        hint:SetHidden(text ~= '')
        Filter()
    end
    edit.OnEnterPressed = function() return true end
    edit.OnEscPressed = function(self)
        if self:GetText() ~= '' then
            self:SetText('')
        else
            win.Cancel()
        end
        return true
    end

    local function PaintFilters()
        canvas.Clear(filters)
        local x = midX + 242
        for tech = 0, 4 do
            local to = tech
            x = x + Chip(filters, x, top + 1, tech == 0 and T('Any tech') or 'T' .. tech, view.tech == tech, false, function()
                view.tech = to
                PaintFilters()
                Filter()
            end) + 5
        end
        if midW >= 1000 then
            x = x + 10
            for f = 0, table.getn(model.factions) do
                local to = f
                x = x + Chip(filters, x, top + 1, f == 0 and T('All factions') or FactionName(model.factions[f].name), view.faction == f,
                    false, function()
                        view.faction = to
                        PaintFilters()
                        win.MakeUnits()
                    end) + 5
            end
        end
        local label = T('Only banned')
        local probe = canvas.Text(filters, 0, 0, label, 13.5, '00000000', true)
        local w = probe.Width() / win.px + 24
        probe:Hide() -- only measured; its shadow would show
        if midX + midW - w > x then
            Chip(filters, midX + midW - w, top + 1, label, view.banned, true, function()
                view.banned = not view.banned
                PaintFilters()
                Filter()
            end)
        end
    end

    local hy = top + 42
    Panel(midX - 4, hy, midW + 8, bot - hy)
    local seen -- the sections that are listed
    local function Seen(i)
        local unit = units[i]
        if view.tech > 0 and unit.tech ~= view.tech or view.banned and not model.Banned(i) then
            return false
        end
        if view.search == '' then return true end
        if not unit.words then
            local nick, what = NamesOf(unit)
            unit.words = string.lower((nick or '') .. ' ' .. (what or '') .. ' ' .. unit.id)
        end
        return string.find(unit.words, string.lower(view.search), 1, true) and true or false
    end
    local nothing = canvas.Text(fixed, midX + midW / 2, hy + 230, T('Nothing matches'), 17, Argb(C.soft), false, 'middle')
    local unitParts, columns = {}, {}
    local function Sections()
        local place = {}
        for c, f in columns do place[f] = c end
        local by, sections = {}, {}
        for _, def in Restrict.Groups do
            local section = { title = T(def[2]), bands = {}, all = {} }
            for c in columns do section.bands[c] = {} end
            by[def[1]] = section
            table.insert(sections, section)
        end
        for i, unit in units do
            if place[unit.faction] and Seen(i) then
                local section = by[unit.group]
                table.insert(section.bands[place[unit.faction]], i)
                if not unit.commander then table.insert(section.all, i) end
            end
        end
        local list = {}
        for _, section in sections do
            for _, band in section.bands do
                if band[1] then
                    table.insert(list, section)
                    break
                end
            end
        end
        return list
    end
    Filter = function(keep)
        seen = Sections()
        nothing:SetHidden(seen[1] and true or false)
        unitList.Set(seen, keep)
    end
    local function PaintHeaders()
        canvas.Clear(headers)
        local cw = (midW - 14) / table.getn(columns)
        for c, f in columns do
            local faction = model.factions[f]
            local key = faction.name
            local light = Vector.Palette(string.lower(key)).glow
            local x = midX + 2 + (c - 1) * cw
            local all, banned = 0, 0
            for i, unit in units do
                if unit.faction == f and not unit.commander then
                    all = all + 1
                    if model.Banned(i) then banned = banned + 1 end
                end
            end
            local on = model.on[key]
            canvas.Solid(headers, x + 2, hy + 3, cw - 6, 42, 4, on and Argb(kRed, 0.22) or Argb(light, 0.08))
            local index = Factions.FactionIndexMap[string.lower(key)]
            if index then
                canvas.Sign(headers, index - 1, on and 'ffff8a7c' or 'ff' .. light, x + 10, hy + 12, 24, 5)
            end
            win.Fit(canvas.Text(headers, x + 42, hy + 22, '', 16, 'fff4fbfc', 'title'), FactionName(key), cw - 54)
            win.Fit(canvas.Text(headers, x + 42, hy + 39, '', 12.5, banned > 0 and kPale or Argb(C.soft)),
                banned > 0 and T('%d of %d banned', banned, all) or Lang.N(all, '%d unit', '%d units'), cw - 50)
            if isHost and presets[key] then
                local glow = canvas.Solid(headers, x + 2, hy + 3, cw - 6, 42, 5, Argb(light, 0.14))
                glow:Hide()
                canvas.Area(headers, x + 2, hy + 3, cw - 6, 42, 20, function(event)
                    if event.Type == 'MouseEnter' then
                        glow:Show()
                        OnHover(key, glow)
                    elseif event.Type == 'MouseExit' then
                        glow:Hide()
                        OnHover(false, glow)
                    elseif event.Type == 'ButtonPress' then
                        Click()
                        model.TogglePreset(key)
                        Changed()
                        return true
                    end
                end)._scfaLabel = key
            end
        end
    end
    function win.MakeUnits()
        win.Later(function()
            canvas.Clear(unitParts)
            columns = {}
            if view.faction > 0 then
                columns[1] = view.faction
            else
                for f in model.factions do columns[f] = f end
            end
            local z = view.faction > 0 and big or size
            unitList = Flow(win, unitParts, midX - 2, hy + 48, midW + 4, bot - hy - 50, table.getn(columns), z, z + 5, {
                Dress = function(tile)
                    tile.icon = Inner(tile, 2, 8)
                    tile.face = Inner(tile, 0, 9)
                end,
                Paint = function(tile, i)
                    local unit, state = units[i], model.Banned(i) or 'free'
                    if tile.unit ~= i then
                        tile.unit = i
                        tile.area._scfaLabel = unit.key
                        local ground = Ground(unit)
                        if ground then
                            tile.area:SetTexture(ground)
                        else
                            tile.area:SetSolidColor('ff0b1316')
                        end
                        tile.icon:SetTexture(Image(unit))
                        if unit.bp.Mod and not tile.mod then
                            tile.mod = Inner(tile, 0, 10)
                            tile.mod:SetTexture(frames[z].mod)
                        end
                        if tile.mod then
                            tile.mod:SetAlpha(unit.bp.Mod and 1 or 0)
                        end
                    end
                    if tile.state ~= state then
                        tile.state = state
                        tile.face:SetTexture(frames[z][state])
                    end
                end,
                Head = function(section)
                    local n = table.getn(section.all)
                    if not isHost or n == 0 then
                        return section.title, n > 0 and tostring(n) or ''
                    end
                    for _, i in section.all do
                        if not model.Banned(i) then
                            return section.title, tostring(n), T('Ban all'), 'ffff8a7c'
                        end
                    end
                    return section.title, tostring(n), T('Allow all'), Argb(C.glow)
                end,
                OnHover = OnHover,
                OnHead = function(section)
                    Click()
                    model.ToggleUnits(section.all)
                    Changed()
                end,
                OnTile = function(i, event)
                    if isHost then
                        Click()
                        model.ToggleUnit(i, event.Modifiers.Shift and model.Matches(i) or nil)
                        Changed()
                    end
                end,
            })
            PaintHeaders()
            Filter()
        end)
    end

    -- ---- the bottom: what is on ----
    local chosen, means = {}, {}
    local narrow = W < 1500
    local bw = narrow and 150 or 196
    local by = H - 76
    local buttons = isHost and 3 or 1
    local function PaintChosen()
        canvas.Clear(chosen)
        local list, banned = model.Chosen(), 0
        local all = 0
        for i, unit in units do
            local is = model.Banned(i)
            if is or not unit.commander then all = all + 1 end
            if is then banned = banned + 1 end
        end
        local n, sets2 = table.getn(list), 0
        for _, one in list do
            if one[2] then sets2 = sets2 + 1 end
        end
        local notes = model.Notes()
        canvas.Text(chosen, L, by + 14, n > 0 and T('%d of %d banned', banned, all) or T('Nothing is banned'), 16,
            n > 0 and kPale or Argb(C.soft), true)
        local under = canvas.Text(chosen, L, by + 36, '', 13.5, Argb(C.soft))
        if n > 0 then
            under:SetText(T('presets: %d, single units: %d', sets2, n - sets2))
        elseif isHost then
            under:SetText(T('Click a preset or a unit'))
        end
        local x = L + math.max(190, under.Width() / win.px + 18)
        local x1 = R - buttons * (bw + 12) - 10
        if not isHost then
            local said = canvas.Text(chosen, x1, by + 28, T('Only the host changes these'), 14, Argb(C.soft), false, 'end')
            x1 = x1 - said.Width() / win.px - 16
        end
        if not wide and notes[1] then -- there is no right side to say it
            local note = notes[1]
            win.Fit(canvas.Text(chosen, L, by - 6, '', 13.5, 'ffffd24a'), T(note[1], note[2] and
                FactionName(model.factions[note[2]].name)), R - L)
        end
        local left = n
        for _, one in list do
            local key = one[1]
            local name
            if one[2] then
                name = LOC(one[2].name)
            else
                local nick, what = NamesOf(units[one[3]])
                name = nick or what
            end
            local probe = canvas.Text(chosen, 0, 0, name, 13.5, '00000000', true)
            local w = probe.Width() / win.px + 24
            probe:Hide() -- only measured; its shadow would show
            if x + w > x1 - 46 then break end
            Chip(chosen, x, by + 7, name, true, true, isHost and function()
                model.Allow(key)
                Changed()
            end)
            x = x + w + 6
            left = left - 1
        end
        if left > 0 then
            canvas.Text(chosen, x + 4, by + 26, '+' .. left, 14, kPale, true)
        end
    end
    local function PaintMeans()
        if not wide then return end
        canvas.Clear(means)
        local notes = model.Notes()
        local x, y = dx + 18, bot - meansH
        canvas.Text(means, x, y + 27, notes[1] and T('Worth a look') or T('No conflicts'), 15.5, notes[1] and 'ffffd24a' or 'ff8fe06a',
            'title')
        local y1 = y + 52
        if not notes[1] then
            Wrapped(means, x, y1, kDetail - 36, T('Every weapon that is allowed still has its defence, and every faction can play.'), 14,
                kText)
        end
        for i, note in notes do
            local text = T(note[1], note[2] and FactionName(model.factions[note[2]].name))
            if y1 > bot - 26 then
                canvas.Text(means, dx + kDetail - 18, y + 27, '+' .. table.getn(notes) - i + 1, 14, 'ffffd24a', true, 'end')
                break
            end
            canvas.Solid(means, x, y1 - 7, 5, 5, 6, 'ffffd24a')
            y1 = Wrapped(means, x + 14, y1, kDetail - 50, text, 14, kText, 2) + 4
        end
    end

    Changed = function()
        win.Later(function()
            PaintSets()
            PaintHeaders()
            PaintChosen()
            PaintMeans()
        end)
        presetList.Show()
        if view.banned then
            Filter(true)
        else
            unitList.Show()
        end
        PaintDetail()
    end
    win.Changed = Changed

    local x = R - bw
    if isHost then
        canvas.Button(fixed, x, by, bw, 48, LOC('<LOC _Ok>Ok'), 18, function() win.Ok() end, { kind = 'primary' })
        canvas.Button(fixed, x - bw - 12, by, bw, 48, LOC('<LOC _Cancel>Cancel'), 18, function() win.Cancel() end)
        canvas.Button(fixed, x - (bw + 12) * 2, by, bw, 48, T('Allow all'), 18, function()
            model.Clear()
            Changed()
        end)
    else
        canvas.Button(fixed, x, by, bw, 48, LOC('<LOC _Close>Close'), 18, function() win.Cancel() end)
    end

    PaintFilters()
    win.MakeUnits()
    PaintChosen()
    PaintMeans()
    PaintDetail()
    win.presetList = presetList
    win.UnitList = function() return unitList end
    if not (rawget(_G, 'Touch_Screen') and Touch_Screen()) then -- its keyboard would cover the units
        edit:AcquireFocus()
    end
end
