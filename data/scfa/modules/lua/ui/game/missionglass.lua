-- Remastered UI look (Options > Interface): FAF's objective window (/lua/ui/game/objectivedetail.lua) and its
-- transmission log as one window with tabs, as the design draws them (windows.js objWin()): a mission's objectives with
-- what each asks for and how far it is, what was said with the voice to play again, and the map with the game's options.
-- What an objective is and where it is stay FAF's (/lua/ui/game/objectives2.lua).

local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local UIUtil = import('/lua/ui/uiutil.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
local GlassWin = import('/scfa/modules/lua/ui/game/glasswin.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')

local P = Vector.Parts
local Argb = Glass.Argb

local kWidth, kHeight = 1200, 760
local kLeft, kTop, kBox, kBoxHeight = 38, 84, 152, 514
local kGood, kBad, kOpen = 'ff8fe06a', 'ffff8a7c', 'ffffd24a'
local kPale = 'ffe6f0f2'

--- An objective's kinds in the order shown: the colour of their light, their titles, and an objective's own.
Kinds = {
    primary = { color = 'ffd24a', title = '<LOC SCORE_0037>Primary Objectives', one = '<LOC scfa_obj_0001>Primary objective' },
    secondary = { color = '7fd8ff', title = '<LOC SCORE_0040>Secondary Objectives', one = '<LOC scfa_obj_0002>Secondary objective' },
    bonus = { color = 'c79bff', title = '<LOC SCORE_0041>Bonus Objectives', one = '<LOC scfa_obj_0003>Bonus objective' },
}
local kOrder = { 'primary', 'secondary', 'bonus' }

local current = false

--- The window on screen (tests), or false.
function Current()
    return current
end

--- Takes down a window that failed while it was built, so the original one can stand in for it.
function Abandon()
    if current then
        current.Abandon()
        current = false
    end
end

local function Clock(seconds)
    seconds = math.max(0, math.floor(tonumber(seconds) or 0))
    local minutes = math.floor(seconds / 60)
    if minutes >= 60 then
        return string.format('%d:%02d:%02d', math.floor(minutes / 60), math.mod(minutes, 60), math.mod(seconds, 60))
    end
    return string.format('%02d:%02d', minutes, math.mod(seconds, 60))
end

--- The time a timed objective has left, as text, or nil.
local function TimeLeft(data)
    local targets = data.targets
    if targets and targets.Type == 'Timer' and (tonumber(targets.Time) or 0) > 0 then
        return Clock(targets.Time)
    end
end

--- How an objective stands: its words, their colour, and the done share (0 to 1) when its progress names one, as
--- "(7/12)" or "86%" do.
function StatusOf(data)
    if data.complete == 'complete' then
        return LOC('<LOC objui_0003>Complete'), kGood, 1
    elseif data.complete == 'failed' then
        return LOC('<LOC objui_0004>Failed'), kBad
    end
    local text = data.progress and LOC(data.progress) or ''
    if text == '' or data.hidden then
        return TimeLeft(data) or LOC('<LOC objui_0005>Incomplete'), kOpen
    end
    local _, _, done, all = string.find(text, '(%d+)%s*/%s*(%d+)')
    if done and tonumber(all) > 0 then
        return text, kOpen, math.min(1, tonumber(done) / tonumber(all))
    end
    local _, _, percent = string.find(text, '(%d+)%s*%%')
    return text, kOpen, percent and math.min(1, tonumber(percent) / 100) or nil
end

--- `objectives` (FAF's table by tag) as the list shows them: { title, color, items } for each kind still open, then the
--- completed and the failed ones, the newest first. An open bonus objective keeps its secret, as FAF's does.
function Sections(objectives)
    local open, done, failed = { primary = {}, secondary = {}, bonus = {} }, {}, {}
    for tag, data in objectives do
        local item = { tag = tag, data = data, kind = Kinds[data.type] and data.type or 'primary' }
        if data.type == 'bonus' and data.complete ~= 'complete' then
            item.secret = true
        end
        if data.complete == 'complete' then
            table.insert(done, item)
        elseif data.complete == 'failed' then
            table.insert(failed, item)
        else
            table.insert(open[item.kind], item)
        end
    end
    local sections = {}
    local function Add(title, color, items)
        if table.getn(items) > 0 then
            table.sort(items, function(a, b)
                local x = tonumber(a.data.EndTime or a.data.StartTime) or 0
                local y = tonumber(b.data.EndTime or b.data.StartTime) or 0
                if x == y then
                    return tostring(a.tag) < tostring(b.tag)
                end
                return x > y
            end)
            table.insert(sections, { title = title, color = color, items = items })
        end
    end
    for _, kind in kOrder do
        Add(Kinds[kind].title, Kinds[kind].color, open[kind])
    end
    Add('<LOC objui_0003>Complete', '8fe06a', done)
    Add('<LOC objui_0004>Failed', 'ff8a7c', failed)
    return sections
end

local function Texture(path)
    return path and DiskGetFileInfo(path) and path
end

--- The picture of what `data` asks for, as FAF's icons choose it: its own, the clock of a timed one, its first target's
--- unit or area, else its action. The clock, the area's mark and the question mark are drawn (signs.lua), `pixels`
--- square.
function ImageOf(data, pixels)
    local Signs = import('/scfa/modules/lua/ui/remaster/signs.lua')
    local own = Texture(data.targetImage)
    if own then
        return own
    end
    local targets = data.targets or {}
    if targets.Type == 'Timer' then
        return Signs.Symbol('clock', 'eef4f5', pixels) or UIUtil.UIFile('/game/unit-over/icon-clock_large_bmp.dds')
    end
    local action = data.actionImage and (Texture('/textures/ui/common' .. data.actionImage) or Texture(data.actionImage))
    for _, target in targets do
        if type(target) == 'table' then
            local icon = target.BlueprintId and Texture(UIUtil.UIFile('/icons/units/' .. target.BlueprintId .. '_icon.dds'))
            if icon then
                return icon
            elseif target.Type == 'Area' then
                return action or Signs.Symbol('area', 'ffe14a', pixels) or
                    UIUtil.UIFile('/game/target-area/target-area_bmp.dds')
            end
        end
    end
    return action or Signs.Symbol('unknown', 'cfe0e4', pixels) or
        UIUtil.UIFile('/dialogs/objective-unit/help-lg-graphics_bmp.dds')
end

--- An objective's sign at x, y, `size` square in the canvas list `list`: a cut plate in its kind's light with what it is
--- about, and a mark when it is done or failed.
function Sign(canvas, list, item, x, y, size, d)
    local kind, state = Kinds[item.kind].color, item.data.complete
    local over = state == 'complete' or state == 'failed'
    canvas.Picture(list, x - 1, y - 1, size + 2, size + 2, d, 'objplate' .. item.kind .. tostring(over), function()
        return '<path d="' .. P.Box(x, y, size, size, size * 0.15) .. '" fill="#0b1316" stroke="#' .. kind ..
            '" stroke-width="1.6" stroke-opacity="' .. (over and '.5' or '1') .. '"/>'
    end)
    local inset = size * 0.09
    local picture = Bitmap(canvas.panel)
    picture:DisableHitTest()
    picture:SetTexture(ImageOf(item.secret and {} or item.data, math.floor((size - 2 * inset) * Glass.Px())))
    picture:SetAlpha(over and 0.5 or 1)
    canvas.Pin(picture, x + inset, y + inset, size - 2 * inset, size - 2 * inset)
    canvas.Depth(picture, d + 1)
    table.insert(list, picture)
    if over then
        local good = state == 'complete'
        local cx, cy = x + size - 7, y + size - 7
        canvas.Picture(list, cx - 10, cy - 10, 20, 20, d + 2, 'objmark' .. tostring(good), function()
            return '<circle cx="' .. P.N(cx) .. '" cy="' .. P.N(cy) .. '" r="8.6" fill="#05090b" stroke="#' ..
                (good and '8fe06a' or 'ff8a7c') .. '" stroke-width="1.6"/><path d="' ..
                (good and 'M' .. P.N(cx - 4.5) .. ' ' .. P.N(cy) .. 'l3.5 3.5l6 -7' or
                'M' .. P.N(cx - 3.5) .. ' ' .. P.N(cy - 3.5) .. 'l7 7m0 -7l-7 7') .. '" fill="none" stroke="#' ..
                (good and '8fe06a' or 'ff8a7c') .. '" stroke-width="2.2"/>'
        end)
    end
end

--- Whether a click can show where `item` is: FAF's sign of it is on the screen and it has a place.
local function CanShow(item)
    local shown = import('/lua/ui/game/objectives2.lua').controls.objItems[item.tag]
    if not shown or IsDestroyed(shown) or item.secret then
        return false
    end
    for _, target in item.data.targets or {} do
        if type(target) == 'table' and (target.Type == 'Position' or target.Type == 'Area') then
            return shown
        end
    end
    local places = shown.data and shown.data.unitPositions
    return places and not table.empty(places) and shown
end

--- A game option's name, value and help from FAF's lobby options, in the lobby's order; one the lobby doesn't list is
--- left out, as in FAF's window. A value is a table with its texts or, for a number, fits the option's `value_text`.
function OptionRows(options)
    local rows = {}
    if options.RestrictedCategories and not table.empty(options.RestrictedCategories) then
        local presets = {}
        pcall(function() presets = import('/lua/ui/lobby/unitsrestrictions.lua').GetPresetsData() end)
        local names = {}
        for _, key in options.RestrictedCategories do
            local preset, bp = presets[key], rawget(_G, '__blueprints') and __blueprints[string.lower(key)]
            table.insert(names, LOC(preset and preset.name or bp and bp.Description or key))
        end
        table.insert(rows, { label = LOC('<LOC scfa_obj_0004>Unit restrictions'), value = tostring(table.getn(names)),
            help = table.concat(names, ', ') })
    end
    local all = import('/lua/ui/lobby/lobbyoptions.lua')
    for _, group in { all.teamOptions, all.globalOpts } do
        for _, option in group do
            local chosen = options[option.key]
            if chosen ~= nil then
                local value, help
                for _, one in option.values or {} do
                    if type(one) == 'table' then
                        if one.key == chosen then
                            value, help = LOC(one.text), LOC(one.help)
                        end
                    elseif tostring(one) == tostring(chosen) then
                        value = option.value_text and LOCF(option.value_text, one) or tostring(one)
                        help = option.value_help and LOCF(option.value_help, one)
                    end
                end
                if value then
                    table.insert(rows, { label = LOC(option.label), value = value, help = help or LOC(option.help) or '' })
                end
            end
        end
    end
    return rows
end

--- Opens it on `o.tab` ('objectives', 'log' or 'map'), with the objective `o.tag` chosen; `o.campaign` shows the
--- mission's tabs also while they are empty. Returns the window (glasswin.lua) with `Pick(tag)` and `Show(tab)`.
function Open(o)
    local Objectives = import('/lua/ui/game/objectives2.lua')
    local Log = import('/lua/ui/game/transmissionlog.lua')
    local mission = o.campaign or not table.empty(Objectives.GetCurrentObjectiveTable()) or
        table.getn(Log.ScfaEntries or {}) > 0
    local win = GlassWin.Open(GetFrame(0), kWidth, kHeight,
        mission and '<LOC scfa_obj_0005>Mission Log' or '<LOC sel_map_0000>Map Info', {
            name = 'glass mission log',
            onEnter = function() current.Cancel() end,
        })
    current = win
    local canvas, T, root = win.canvas, win.canvas.T, win.root
    local parts, detail, voice = {}, {}, false
    local tabs = mission and { 'objectives', 'log', 'map' } or { 'map' }
    local x0, x1 = kLeft, kWidth - kLeft
    local top = mission and kBox or kTop
    local boxH = kBoxHeight + kBox - top
    win.tag = o.tag
    win.clocks = {} -- the texts an objective's time stands in: { item, wide }

    local OnDestroy = root.OnDestroy
    root.OnDestroy = function(self)
        if current == win then
            current = false
        end
        if voice then
            StopSound(voice, true)
            voice = false
        end
        OnDestroy(self)
    end

    local function Box(list, x, y, w, h)
        canvas.Picture(list, x - 2, y - 2, w + 4, h + 4, 2, 'mbox', function()
            return '<path d="' .. P.Box(x, y, w, h, 8) .. '" fill="#04080a" fill-opacity=".62" stroke="#' .. T.dim ..
                '" stroke-opacity=".4"/>'
        end)
    end

    -- A list's row that can be chosen: its three faces, and what a click does.
    local function Row(canvas, list, x, y, w, h, chosen, label, onClick)
        local looks = {}
        for i, look in { { '04080a', '.32', T.dim, '.28' }, { T.glow, '.1', T.dim, '.7' }, { T.glow, '.2', T.core, '.95' } } do
            local fill, alpha, stroke, line = look[1], look[2], look[3], look[4]
            looks[i] = canvas.Picture(list, x - 1, y - 1, w + 2, h + 2, 4, 'mrow' .. i, function()
                return '<path d="' .. P.Box(x, y, w, h, 5) .. '" fill="#' .. fill .. '" fill-opacity="' .. alpha ..
                    '" stroke="#' .. stroke .. '" stroke-opacity="' .. line .. '"/>'
            end)
        end
        local function Look(at)
            for i, look in looks do look:SetHidden(i ~= at) end
        end
        Look(chosen and 3 or 1)
        local area = canvas.Area(list, x, y, w, h, 20, function(event)
            if event.Type == 'MouseEnter' then
                Look(chosen and 3 or 2)
            elseif event.Type == 'MouseExit' then
                Look(chosen and 3 or 1)
            elseif event.Type == 'ButtonPress' then
                onClick()
                return true
            end
        end)
        area._scfaLabel = label
    end

    -- ---- the objectives ----
    local list
    local listW = 508
    local function PaintDetail(item)
        canvas.Clear(detail)
        if not item then
            return
        end
        local data, kind = item.data, Kinds[item.kind]
        local x, y = x0 + listW + 32, top + 22
        local w = x1 - 24 - x
        Sign(canvas, detail, item, x, y, 128, 5)
        canvas.Text(detail, x + 150, y + 24, LOC(kind.one), 14, 'ff' .. kind.color, true)
        local title = LOC(item.secret and '<LOC SCORE_0042>Not Discovered' or data.title) or ''
        win.Words(detail, x + 150, y + 58, w - 150, title, 22, 'fff4fbfc', 28, 3, 'title')
        local words = LOC(item.secret and "<LOC SCORE_0048>This objective will be revealed only after it's completion" or
            data.description) or ''
        local probe = canvas.Text(detail, 0, 0, '', 16.5, kPale)
        probe:Hide()
        local long = table.getn(win.Wrap(words, w, probe)) > 6
        win.Words(detail, x, y + 172, w, words, long and 14.5 or 16.5, kPale, long and 20 or 25, long and 9 or 6)

        local status, color, share = StatusOf(data)
        if item.secret then
            status, color, share = LOC('<LOC objui_0005>Incomplete'), kOpen, nil
        end
        local by = top + boxH - 158
        local head = canvas.Text(detail, x, by, LOC('<LOC scfa_obj_0006>Progress'), 14, Argb(T.glow), true)
        local from = x + head.Width() / win.px + 14
        canvas.Picture(detail, from - 1, by - 6, x + w - from + 2, 3, 5, 'mhead', function()
            return P.Hair(T, from, by - 4.5, x + w, by - 4.5, 0.55)
        end)
        local said = canvas.Text(detail, x, by + 34, '', 20, color, true)
        win.Fit(said, status, w - 190)
        win.clocks[said] = { item = item, wide = w - 190 }
        canvas.Text(detail, x + w, by + 34, LOC(data.complete == 'complete' and '<LOC objlog_string_0001>Completed at' or
            data.complete == 'failed' and '<LOC scfa_obj_0007>Failed at' or '<LOC objlog_string_0000>Assigned at') .. ' ' ..
            Clock(data.EndTime or data.StartTime), 14, Argb(T.soft), false, 'end')
        if share and data.complete ~= 'complete' then
            canvas.Solid(detail, x, by + 54, w, 3, 5, Argb(T.dim, 0.5))
            if share > 0 then
                canvas.Solid(detail, x, by + 52, w * share, 7, 6, Argb(T.glow, 0.3))
                canvas.Solid(detail, x, by + 54, w * share, 3, 7, Argb(T.core))
            end
        end
        local shown = CanShow(item)
        if shown then
            canvas.Button(detail, x - 2, top + boxH - 66, 230, 44, LOC('<LOC scfa_obj_0008>Show on Map'), 16, function()
                -- the sign in the battle does it: a click on it moves the camera from place to place
                win.Close(function()
                    if not IsDestroyed(shown) then
                        shown:HandleEvent({ Type = 'ButtonPress', Modifiers = { Left = true } })
                    end
                end)
            end, { inset = 6 })
        end
    end
    local function PaintObjective(canvas, shown, item, y)
        if item.head then
            local text = canvas.Text(shown, x0 + 10, y + 21, LOC(item.head), 14, 'ff' .. item.color, true)
            local from = x0 + 10 + text.Width() / win.px + 14
            canvas.Solid(shown, from, y + 16, math.max(1, x0 + listW - 34 - from), 1, 5, 'ff' .. item.color):SetAlpha(0.4)
            return
        end
        local objective, w = item.objective, listW - 24
        local data = objective.data
        Row(canvas, shown, x0 + 4, y, w, 58, objective.tag == win.tag, 'objective ' .. tostring(objective.tag), function()
            win.Pick(objective.tag)
        end)
        Sign(canvas, shown, objective, x0 + 12, y + 8, 42, 6)
        local over = data.complete ~= 'incomplete'
        local status, color = StatusOf(data)
        local said = canvas.Text(shown, x0 + w - 8, y + 45, '', 13.5, color, true, 'end')
        win.Fit(said, over and '' or objective.secret and '' or status, 170)
        if not over then
            win.clocks[said] = { item = objective, wide = 170 }
        end
        local title = canvas.Text(shown, x0 + 68, y + 25, '', 16, over and Argb(T.soft) or 'ffffffff', true)
        win.Fit(title, LOC(objective.secret and '<LOC SCORE_0042>Not Discovered' or data.title) or '', w - 82)
        canvas.Text(shown, x0 + 68, y + 45, LOC(data.complete == 'complete' and '<LOC objlog_string_0001>Completed at' or
            data.complete == 'failed' and '<LOC scfa_obj_0007>Failed at' or '<LOC objlog_string_0000>Assigned at') .. ' ' ..
            Clock(data.EndTime or data.StartTime), 13, Argb(T.soft))
    end
    local function FillObjectives(keep)
        local items, chosen, first = {}, nil, nil
        for _, section in Sections(Objectives.GetCurrentObjectiveTable()) do
            table.insert(items, { h = 34, head = section.title, color = section.color })
            for _, objective in section.items do
                local item = { h = 64, objective = objective }
                first = first or item
                if objective.tag == win.tag then
                    chosen = item
                end
                table.insert(items, item)
            end
        end
        chosen = chosen or first
        win.tag = chosen and chosen.objective.tag
        win.clocks = {}
        list.Set(items, keep)
        if chosen and not keep then
            list.Bring(chosen)
        end
        PaintDetail(chosen and chosen.objective)
        win.none:SetHidden(chosen ~= nil)
    end

    -- ---- what was said ----
    local function Say(entry)
        if voice then
            StopSound(voice, true)
            voice = false
        end
        -- one that comes in now goes first
        if not import('/lua/ui/game/missiontext.lua').IsHeadPlaying() then
            voice = PlayVoice(Sound { Bank = entry.bank, Cue = entry.cue }, true)
        end
    end
    local function PaintSaid(canvas, shown, item, y)
        local entry = item.entry
        local index = entry.faction and import('/lua/factions.lua').FactionIndexMap[string.lower(entry.faction)]
        local data = index and import('/lua/factions.lua').Factions[index]
        local light = data and Vector.Palette(Frame.Faction(string.lower(data.Key))).glow or T.glow
        if not item.first then
            canvas.Solid(shown, x0 + 10, y - 1, x1 - x0 - 40, 1, 4, Argb(T.dim, 0.35))
        end
        canvas.Text(shown, x0 + 14, y + 27, entry.time, 14, Argb(T.soft))
        canvas.Picture(shown, x0 + 108, y + 4, 44, 44, 5, 'msaid' .. light, function()
            return '<circle cx="' .. P.N(x0 + 130) .. '" cy="' .. P.N(y + 26) .. '" r="21" fill="#04080a" stroke="#' .. light .. '"/>'
        end)
        if index then
            canvas.Sign(shown, index - 1, 'ff' .. light, x0 + 117, y + 13, 26, 6)
        end
        canvas.Text(shown, x0 + 170, y + 21, entry.name or '', 16, 'ff' .. light, true)
        for i, line in item.lines do
            canvas.Text(shown, x0 + 170, y + 22 + i * 22, line, 16, kPale)
        end
        if entry.cue then
            local looks = {}
            local cx, cy = x1 - 48, y + 26
            for i, color in { T.arrow, 'ffffff' } do
                local stroke = color
                looks[i] = canvas.Picture(shown, cx - 17, cy - 17, 34, 34, 6, 'mplay' .. i, function()
                    return '<circle cx="' .. P.N(cx) .. '" cy="' .. P.N(cy) .. '" r="15" fill="none" stroke="#' .. stroke ..
                        '" stroke-width="1.6"/><path d="M' .. P.N(cx - 5) .. ' ' .. P.N(cy - 8) .. 'l13 8l-13 8z" fill="#' ..
                        stroke .. '"/>'
                end)
            end
            local Light = Glass.Lights(looks[1], looks[2])
            canvas.Area(shown, cx - 20, cy - 20, 40, 40, 20, function(event)
                if event.Type == 'MouseEnter' then
                    Light(true)
                elseif event.Type == 'MouseExit' then
                    Light(false)
                elseif event.Type == 'ButtonPress' then
                    Say(entry)
                    return true
                end
            end)._scfaLabel = 'say again'
        end
    end
    local function FillLog(keep)
        local items = {}
        local probe = canvas.Text(parts, 0, 0, '', 16, kPale)
        probe:Hide()
        for i, entry in Log.ScfaEntries or {} do
            local lines = win.Wrap(entry.words, x1 - x0 - 250, probe)
            table.insert(items, { h = 40 + 22 * math.max(1, table.getn(lines)), entry = entry, lines = lines, first = i == 1 })
        end
        list.Set(items, keep)
        win.none:SetHidden(table.getn(items) > 0)
    end

    -- ---- the map and the game's options ----
    local function PaintMap()
        local info = SessionGetScenarioInfo()
        local w = 540
        Box(parts, x0, top, w, boxH)
        local picture = import('/lua/ui/controls/mappreview.lua').MapPreview(win.panel)
        picture:DisableHitTest()
        canvas.Pin(picture, x0 + 20, top + 20, 220, 220)
        canvas.Depth(picture, 5)
        table.insert(parts, picture)
        if not (info.preview and info.preview ~= '' and picture:SetTexture(info.preview)) then
            picture:SetTextureFromMap(info.map)
        end
        canvas.Picture(parts, x0 + 14, top + 14, 232, 232, 6, 'mmap', function()
            return '<path d="' .. P.Box(x0 + 17, top + 17, 226, 226, 6) .. '" fill="none" stroke="#' .. T.glow ..
                '" stroke-width="1.6" stroke-opacity=".8"/>'
        end)
        local y = win.Words(parts, x0 + 264, top + 46, w - 284, LOC(info.name) or '', 22, 'fff4fbfc', 28, 4, 'title')
        if info.size then
            canvas.Text(parts, x0 + 264, y + 6, string.format('%d x %d km', math.floor(info.size[1] / 51.2 + 0.5),
                math.floor(info.size[2] / 51.2 + 0.5)), 15.5, Argb(T.soft))
        end
        win.Words(parts, x0 + 20, top + 278, w - 40, LOC(info.description) or '', 15, kPale, 21,
            math.floor((boxH - 290) / 21))
        local ox = x0 + w + 16
        local ow = x1 - ox
        list = win.List(parts, ox, top, ow, boxH, function(canvas, shown, item, at)
            if not item.first then
                canvas.Solid(shown, ox + 14, at - 1, ow - 44, 1, 4, Argb(T.dim, 0.35))
            end
            local value = canvas.Text(shown, ox + ow - 26, at + 22, '', 15.5, 'ffffffff', true, 'end')
            win.Fit(value, item.row.value, 230)
            local label = canvas.Text(shown, ox + 16, at + 22, '', 15.5, Argb(T.glow), true)
            win.Fit(label, item.row.label, ow - 60 - value.Width() / win.px)
            local help = canvas.Text(shown, ox + 16, at + 41, '', 13, Argb(T.soft))
            win.Fit(help, item.row.help, ow - 46)
        end)
        local items = {}
        for i, row in OptionRows(info.Options or {}) do
            table.insert(items, { h = 53, row = row, first = i == 1 })
        end
        list.Set(items)
        win.none:SetHidden(true)
    end

    -- What the open tab shows, as text: it is filled again when this changes.
    local function State()
        if win.tab == 'log' then
            return tostring(table.getn(Log.ScfaEntries or {}))
        elseif win.tab == 'map' then
            return ''
        end
        local state = {}
        for tag, data in Objectives.GetCurrentObjectiveTable() do
            table.insert(state, tostring(tag) .. tostring(data.complete) .. tostring(data.progress))
        end
        table.sort(state)
        return table.concat(state, '|')
    end
    -- An objective's time runs down in the texts that show it: nothing is built again under the mouse.
    local function Tick()
        for text, clock in win.clocks do
            local left = not clock.item.secret and not IsDestroyed(text) and TimeLeft(clock.item.data)
            if left and clock.item.data.complete == 'incomplete' then
                win.Fit(text, StatusOf(clock.item.data), clock.wide)
            end
        end
    end
    local state
    local kNone = { objectives = '<LOC scfa_obj_0009>No objectives', log = '<LOC scfa_obj_0010>Nothing was said yet', map = '' }

    function win.Show(tab)
        win.Later(function()
            canvas.Clear(detail)
            canvas.Clear(parts)
            win.tab = tab
            if mission then
                local open = 1
                for i, name in tabs do
                    if name == tab then open = i end
                end
                canvas.Tabs(parts, x0, x1 - x0, kTop, 230, { LOC('<LOC tooltipui0058>Objectives'),
                    LOC('<LOC scfa_obj_0011>Transmissions'), LOC('<LOC sel_map_0000>Map Info') }, nil, open, function(index)
                    win.Show(tabs[index])
                end)
            end
            win.none = canvas.Text(parts, kWidth / 2, top + boxH / 2, LOC(kNone[tab]), 17, Argb(T.soft), false, 'middle')
            state = State()
            if tab == 'objectives' then
                list = win.List(parts, x0, top, listW, boxH, PaintObjective)
                Box(parts, x0 + listW + 10, top, x1 - x0 - listW - 10, boxH)
                FillObjectives()
            elseif tab == 'log' then
                list = win.List(parts, x0, top, x1 - x0, boxH, PaintSaid)
                FillLog()
            else
                PaintMap()
            end
            win.list = list
        end)
    end
    --- Chooses the objective `tag`.
    function win.Pick(tag)
        win.tag = tag
        win.Later(function() FillObjectives(true) end)
    end

    win.Later(function()
        canvas.Button(win.fixed, kWidth / 2 - 110, kHeight - 70, 220, 46, LOC('<LOC _Close>Close'), 18, function() win.Cancel() end,
            { inset = 6 })
    end)
    win.Show(mission and o.tab or 'map')
    ForkThread(function()
        while not win.closed and not IsDestroyed(root) do
            WaitSeconds(0.5)
            if win.closed or IsDestroyed(root) then
                return
            end
            local now = State()
            if now ~= state then
                state = now
                win.Later(function()
                    if win.tab == 'objectives' then
                        FillObjectives(true)
                    elseif win.tab == 'log' then
                        FillLog(true)
                    end
                end)
            elseif win.tab == 'objectives' then
                Tick()
            end
        end
    end)
    LOG('MISSION LOG: open (updated visuals) on ' .. win.tab)
    return win
end

--- Opens it, or closes the open one, as FAF's keys and buttons do. False when it can't be drawn: FAF's own window is
--- used then.
function Toggle(o)
    if current then
        local other = o.campaign and not o.tag and o.tab ~= current.tab
        if other then
            current.Show(o.tab)
        elseif o.tag then
            current.Show('objectives')
            current.Pick(o.tag)
        else
            current.Cancel()
        end
        return true
    end
    if not GlassWin.Available() then
        return false
    end
    local ok, why = pcall(Open, o)
    if not ok then
        WARN('MISSION LOG: the updated window failed: ' .. tostring(why))
        pcall(Abandon)
    end
    return ok
end
