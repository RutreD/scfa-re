-- The launcher's Changelog page: FAF's patch notes (/lua/ui/lobby/changelog/generated/, the same notes FAF's own
-- changelog shows), the versions in a list, the chosen one's notes as a document (headings, bullets, paragraphs and a
-- card per unit with its changed values), a button per section, and the version's unit cards in a list beside it.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local T = Lang.T
local Mark = Lang.Mark
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local C = Theme.Colors
local Scale = Theme.Scale

local UIUtil = import('/lua/ui/uiutil.lua')

-- Units by name, for the units a note mentions: FAF's strings name each unit as "<id>_name" (url0303_name =
-- "Loyalist"), in English and in the player's language. Read once, when a note first needs it.
local unitIndex = nil
local function UnitIndex()
    if unitIndex then
        return unitIndex
    end
    unitIndex = { byName = {}, names = {}, kinds = {} }
    local strings = {}
    local ok, why = pcall(doscript, '/loc/us/strings_db.lua', strings)
    if not ok then
        WARN('LAUNCHER: changelog: unit names unread: ' .. tostring(why))
    end
    local function Add(name, id)
        -- Names of four letters and more: shorter ones are words of the notes as often as units.
        if type(name) == 'string' and string.len(name) >= 4 and not unitIndex.byName[name] then
            unitIndex.byName[name] = id
            table.insert(unitIndex.names, name)
        end
    end
    local kindSeen = {}
    for key, value in strings do
        local _, _, id = string.find(key, '^(%a%a%a%d%d%d%d)_name$')
        if id then
            Add(value, id)
            Add(LOC('<LOC ' .. key .. '>' .. value), id)
        end
        -- Kinds of two words and more ("Submarine Hunter"): a name inside one is not that unit ("Hunter").
        if string.find(key, '^%a%a%a%d%d%d%d_desc$') and type(value) == 'string' and string.find(value, '%S%s+%S') and
            not kindSeen[value] then
            kindSeen[value] = true
            table.insert(unitIndex.kinds, value)
        end
    end
    -- Longer names first: "Submarine Hunter" before "Hunter".
    table.sort(unitIndex.names, function(a, b) return string.len(a) > string.len(b) end)
    return unitIndex
end

--- The build bar's icon of unit `id`, or nil when the game has none.
local function UnitIcon(id)
    local path = UIUtil.UIFile('/icons/units/' .. string.lower(id) .. '_icon.dds')
    if path and DiskGetFileInfo(path) then
        return path
    end
    return nil
end

--- The units `text` names (whole words, the unit's own capitals), and `markedId`'s first: {id, name, icon} each,
--- at most eight, each once.
local function UnitsIn(text, markedId)
    local found = {}
    local seen = {}
    local function Add(id, name)
        id = string.lower(id)
        if seen[id] or table.getn(found) >= 8 then
            return
        end
        local icon = UnitIcon(id)
        if icon then
            seen[id] = true
            table.insert(found, { id = id, name = name, icon = icon })
        end
    end
    if markedId then
        -- The unit's own name from FAF's strings; the mark's text (up to a colon) for a unit they don't name (FAF's
        -- marks are sometimes a section's title, "Interrupt Pathfinding for Engineers").
        local name = LOC('<LOC ' .. string.lower(markedId) .. '_name>' .. markedId)
        if name == markedId then
            name = LOC('<LOC ' .. string.lower(markedId) .. '_desc>' .. markedId) -- "Engineer" for one with no name
        end
        if name == markedId then
            name = string.gsub(text, ':.*$', '')
        end
        Add(markedId, name)
    end
    local index = UnitIndex()
    local taken = {}
    local function WholeWords(name, Take)
        local from = 1
        while true do
            local at, to = string.find(text, name, from, true)
            if not at then
                break
            end
            local before = at > 1 and string.sub(text, at - 1, at - 1) or ' '
            local after = string.sub(text, to + 1, to + 1)
            if not string.find(before, '%w') and not string.find(after, '%w') then
                Take(at, to)
            end
            from = to + 1
        end
    end
    for _, kind in index.kinds do
        WholeWords(kind, function(at, to)
            for i = at, to do
                taken[i] = true
            end
        end)
    end
    for _, name in index.names do
        local from = 1
        while true do
            local at, to = string.find(text, name, from, true)
            if not at then
                break
            end
            local before = at > 1 and string.sub(text, at - 1, at - 1) or ' '
            local after = string.sub(text, to + 1, to + 1)
            local inside = false
            for i = at, to do
                if taken[i] then
                    inside = true
                end
            end
            if not inside and not string.find(before, '%w') and not string.find(after, '%w') then
                for i = at, to do
                    taken[i] = true -- "Hunter" inside "Submarine Hunter" is the longer name's
                end
                Add(index.byName[name], name)
            end
            from = to + 1
        end
    end
    return found
end

--- A unit's faction from its id's second letter (uel0101: UEF), with the colour its card's edge takes.
local kFactions = {
    e = { 'UEF', C.accent }, a = { 'Aeon', C.good }, r = { 'Cybran', C.bad }, s = { 'Seraphim', C.gold },
}

local Notes = import('/scfa/modules/lua/ui/launcher/patchnotes.lua')

--- A note's text without its Markdown marks: bold, italics, code and links keep only their words.
local function Plain(text)
    text = string.gsub(text or '', '%*%*(.-)%*%*', '%1')
    text = string.gsub(text, '__(.-)__', '%1')
    text = string.gsub(text, '`', '')
    text = string.gsub(text, '%[([^%]]*)%]%([^)]*%)', '%1')
    return text
end

--- The first figure of a value ("1,200 seconds": 1200), for the preview and the change's share; nil for "4/2.5".
local function FigureOf(text)
    if not text or string.find(text, '%d%s*[/x]%s*%d') then
        return nil
    end
    local _, _, figure = string.find(text, '^([-+]?%d[%d,]*%.?%d*)')
    return figure and tonumber((string.gsub(figure, ',', ''))) or nil
end

--- A changed value as the document's stat row shows it.
local function StatRow(stat)
    local row = { label = Plain(stat.label), oldText = stat.old, newText = stat.new, dir = stat.dir, pct = stat.pct,
        only = stat.only, group = stat.group, polarity = Notes.Polarity(stat.label, stat.group),
        old = FigureOf(stat.old), new = FigureOf(stat.new) }
    local note = stat.note and Plain(stat.note) or nil
    if stat.sub then
        note = '(' .. stat.sub.label .. ' ' .. stat.sub.old .. ' > ' .. stat.sub.new .. ')' .. (note and (' ' .. note) or '')
    end
    row.note = note
    return row
end

--- A unit's name in the player's language, from FAF's strings; nil when they don't name it.
local function GameName(id, key)
    local text = LOC('<LOC ' .. id .. key .. '>')
    if text == '' or string.find(text, '^<LOC') or string.lower(text) == id .. key then
        return nil
    end
    return text
end

--- A card of the notes as the document's unit head: icon, name, kind line, faction colour, its rows.
local function CardHead(card)
    local h = card.h
    local id = h.ids[1]
    local faction = id and kFactions[string.sub(id, 2, 2)] or nil
    for _, other in h.ids do
        if kFactions[string.sub(other, 2, 2)] ~= faction then
            faction = nil -- units of several factions: the interface's own colour
        end
    end
    local single = table.getn(h.ids) == 1
    local name = (single and GameName(id, '_name')) or (h.name ~= '' and h.name) or (h.lead ~= '' and h.lead) or
        (single and GameName(id, '_desc')) or h.title
    local kind = {}
    if faction then
        table.insert(kind, faction[1])
    end
    if h.tech ~= '' then
        table.insert(kind, h.tech)
    end
    local desc = single and GameName(id, '_desc') or (h.kind ~= '' and h.kind) or nil
    if desc and desc ~= name then
        table.insert(kind, desc)
    end
    if table.getn(h.ids) > 0 then
        local ids = {}
        for _, other in h.ids do
            table.insert(ids, string.upper(other))
        end
        table.insert(kind, table.concat(ids, ', '))
    end
    if h.part ~= '' then
        table.insert(kind, Plain(h.part))
    end
    local head = { style = 'unitHead', id = id, name = Plain(name), icon = id and UnitIcon(id) or nil,
        color = faction and faction[2] or C.accent, kind = table.concat(kind, '  -  '), indent = card.lv * 18,
        stats = {}, card = true }
    local notes = {}
    local shownGroup = nil
    for _, item in card.body do
        if item.k == 'stat' then
            if item.group ~= '' and item.group ~= shownGroup then
                table.insert(head.stats, { label = Plain(item.group), isGroup = true })
            end
            shownGroup = item.group
            table.insert(head.stats, StatRow(item))
        elseif item.k ~= 'group' then -- a group line shows with the first change under it
            table.insert(notes, { style = item.rel > 0 and 'bullet2' or 'bullet', text = Plain(item.t),
                indent = card.lv * 18 })
        end
    end
    local Showable = import('/scfa/modules/lua/sim/unitpreview.lua').Showable
    head.preview = false
    if single then
        for _, stat in head.stats do
            head.preview = head.preview or (not stat.isGroup and Showable(stat.label))
        end
    end
    head.count = 0
    for _, stat in head.stats do
        if not stat.isGroup and not stat.only then
            head.count = head.count + 1
        end
    end
    return head, notes
end

--- A patch's notes as TextView blocks: headings, paragraphs and bullets, a unit card for each unit whose changes the
--- notes list, unit lists in code blocks as icons, and under a line naming units outside a card, their icons.
local function Blocks(patch)
    if not patch.description and patch.path then
        local loaded, file = pcall(import, patch.path) -- read when shown
        patch.description = loaded and file and file.Changelog and file.Changelog.Description or
            { T("These notes can't be read.") }
    end
    local ok, parsed = pcall(Notes.Parse, patch.description or {})
    if not ok then
        WARN('LAUNCHER: changelog: the notes of ' .. tostring(patch.version) .. ' unread: ' .. tostring(parsed))
        parsed = {}
    end
    local blocks = {}
    local section = nil
    local carded = {}
    for _, b in parsed do
        if b.k == 'card' then
            for _, id in b.h.ids do
                carded[id] = true
            end
        end
    end
    local shown = {}
    local function Add(block)
        table.insert(blocks, block)
        return block
    end
    -- The units a heading, bullet or paragraph names, as icons under it (each once in its section).
    local function WithUnits(block)
        local okUnits, units = pcall(UnitsIn, block.text or '', block.unitId)
        if not okUnits then
            WARN('LAUNCHER: changelog: units of a note: ' .. tostring(units))
            return
        end
        local fresh = {}
        for _, unit in units do
            if not shown[unit.id] and not carded[unit.id] then
                shown[unit.id] = true
                table.insert(fresh, unit)
            end
        end
        if table.getn(fresh) > 0 then
            Add({ style = 'units', units = fresh,
                indent = (block.style == 'bullet' and 18) or (block.style == 'bullet2' and 36) or 0 })
        end
    end
    for _, b in parsed do
        if b.k == 'h1' or b.k == 'h2' or b.k == 'h3' then
            shown = {}
            local block = Add({ style = b.k, text = Plain(b.t) })
            if b.k ~= 'h3' then
                section = block
                block.section = true
            else
                WithUnits(block)
            end
        elseif b.k == 'p' then
            WithUnits(Add({ style = 'text', text = Plain(b.t) }))
        elseif b.k == 'li' then
            WithUnits(Add({ style = b.lv > 0 and 'bullet2' or 'bullet', text = Plain(b.t) }))
        elseif b.k == 'hr' then
            Add({ style = 'gap', text = '' })
        elseif b.k == 'code' then
            -- "Jester: T1 Light Gunship (XRA0105)" on every line: a list of units, drawn as their icons.
            local units = {}
            local allUnits = table.getn(b.lines) > 0
            for _, line in b.lines do
                local unit = string.find(line, '%S') and Notes.UnitLine(line)
                if unit then
                    local icon = UnitIcon(unit.id)
                    if icon then
                        table.insert(units, { id = unit.id, name = unit.name, icon = icon })
                    end
                elseif string.find(line, '%S') then
                    allUnits = false
                end
            end
            if allUnits and table.getn(units) > 0 then
                Add({ style = 'units', units = units, indent = 18 })
            else
                for _, line in b.lines do
                    Add({ style = 'text', text = line })
                end
            end
        elseif b.k == 'table' then
            for _, row in b.rows do
                Add({ style = 'text', text = Plain(table.concat(row, '   |   ')) })
            end
        elseif b.k == 'chips' then
            local row = StatRow(b.stats[1])
            row.style = 'stat'
            row.indent = 22
            Add(row)
        elseif b.k == 'card' then
            local head, notes = CardHead(b)
            head.section = section
            Add(head)
            if b.h.about then
                Add({ style = 'text', text = Plain(b.h.about), indent = b.lv * 18 })
            end
            for _, id in b.h.ids do
                shown[id] = true
            end
            for _, note in notes do
                Add(note)
            end
        end
    end
    return blocks
end

function Build(launcher, page)
    local view = {}
    launcher.changelogView = view
    -- FAF's notes: one file per version listed in its overview (FAF's game from 2024); older games kept them all
    -- in changelogData.lua. Each patch here: version, name, date, description (lines).
    view.patches = {}
    local newest = 0
    local hasOverview = DiskGetFileInfo('/lua/ui/lobby/changelog/generated/overview.lua')
    local ok, overview = false, nil
    if hasOverview then
        ok, overview = pcall(import, '/lua/ui/lobby/changelog/generated/overview.lua')
    end
    if ok and overview and overview.Overview then
        for _, entry in overview.Overview.Changelogs or {} do
            local patch = { version = entry.Version, name = entry.Name, date = entry.Date, path = entry.Path }
            table.insert(view.patches, patch)
            newest = math.max(newest, tonumber(entry.Version) or 0)
        end
    elseif DiskGetFileInfo('/lua/ui/lobby/changelogdata.lua') then
        local loaded, data = pcall(import, '/lua/ui/lobby/changelogdata.lua')
        for _, patch in (loaded and data and data.gamePatches) or {} do
            table.insert(view.patches, { version = patch.version, name = tostring(patch.version) .. ' - ' ..
                tostring(patch.name), description = patch.description })
            newest = math.max(newest, tonumber(patch.version) or 0)
        end
    end
    view.newest = newest

    local top = function() return page.Top() + Scale(8) end
    if not Theme.Low() then
        local title = Theme.Title(page, T('Changelog'), 24)
        LayoutHelpers.AtLeftTopIn(title, page, 0, 6)
        local subtitle = Theme.Text(page, T("What changed in each version of FAF's game"), 13, C.muted)
        subtitle.Left:Set(function() return title.Right() + Scale(24) end)
        subtitle.Bottom:Set(function() return title.Bottom() - Scale(2) end)
        local divider = Theme.Rect(page, C.line)
        divider.Left:Set(page.Left)
        divider.Right:Set(page.Right)
        divider.Top:Set(function() return page.Top() + Scale(40) end)
        divider.Height:Set(1)
        divider.Width:Set(function() return divider.Right() - divider.Left() end)
        divider:DisableHitTest()
        top = function() return divider.Bottom() + Scale(16) end
    end

    -- The versions on the left, the notes on the right.
    local listArea = Group(page)
    listArea.Left:Set(page.Left)
    listArea.Width:Set(Scale(260))
    listArea.Top:Set(top)
    listArea.Bottom:Set(page.Bottom)
    listArea.Height:Set(function() return listArea.Bottom() - listArea.Top() end)
    local items = {}
    for index, patch in view.patches do
        table.insert(items, { key = tostring(patch.version), patch = patch, index = index })
    end
    view.items = items
    view.list = Widgets.VirtualList(listArea, {
        { Mark('Version'), 0.62, function(item) return item.patch.name or tostring(item.patch.version) end,
            sort = function(item) return tonumber(item.patch.version) or item.patch.name end },
        { Mark('Date'), 0.38, function(item) return item.patch.date or '' end, C.subtle },
    }, function(item)
        view:Show(item)
    end, { sort = 'changelog' })
    LayoutHelpers.FillParent(view.list, listArea)
    -- The version's unit cards on the right (each unit and how many values changed; a click shows its card), with the
    -- switch between colouring changes up / down and better / worse.
    local unitsArea = Group(page)
    unitsArea.Right:Set(page.Right)
    unitsArea.Width:Set(Theme.Low() and 0 or Scale(250))
    unitsArea.Left:Set(function() return unitsArea.Right() - unitsArea.Width() end)
    unitsArea.Top:Set(top)
    unitsArea.Bottom:Set(page.Bottom)
    unitsArea.Height:Set(function() return unitsArea.Bottom() - unitsArea.Top() end)
    local unitsCaption = Theme.Caption(page, T('Unit changes'))
    unitsCaption.Left:Set(unitsArea.Left)
    unitsCaption.Top:Set(unitsArea.Top)
    view.colourButton = Theme.Button(page, T('Colours: up / down'), function()
        view.document.colourMode = view.document.colourMode == 'better' and 'updown' or 'better'
        view.colourButton:SetLabel(view.document.colourMode == 'better' and T('Colours: better / worse') or
            T('Colours: up / down'))
        view.document:Paint()
    end, 'secondary', { height = 28, size = 12 })
    view.colourButton.Left:Set(unitsArea.Left)
    view.colourButton.Right:Set(unitsArea.Right)
    view.colourButton.Width:Set(function() return view.colourButton.Right() - view.colourButton.Left() end)
    view.colourButton.Top:Set(function() return unitsCaption.Bottom() + Scale(8) end)
    local cardsArea = Group(page)
    cardsArea.Left:Set(unitsArea.Left)
    cardsArea.Right:Set(unitsArea.Right)
    cardsArea.Top:Set(function() return view.colourButton.Bottom() + Scale(10) end)
    cardsArea.Bottom:Set(page.Bottom)
    cardsArea.Width:Set(function() return cardsArea.Right() - cardsArea.Left() end)
    cardsArea.Height:Set(function() return cardsArea.Bottom() - cardsArea.Top() end)
    view.cards = Widgets.VirtualList(cardsArea, {
        { Mark('Unit'), 0.78, function(item) return item.head.name or '' end },
        { Mark('Values'), 0.22, function(item) return tostring(item.head.count or 0) end, C.subtle },
    }, function(item)
        view.cards.selectedKey = item.key
        view.cards:Paint()
        view.document:ShowBlock(item.head)
    end, { sort = false })
    LayoutHelpers.FillParent(view.cards, cardsArea)
    if Theme.Low() then
        for _, control in { unitsCaption, view.colourButton, cardsArea } do
            Theme.SetVisible(control, false)
        end
    end

    local panel = Theme.Panel(page, C.panel, C.line)
    Theme.Brackets(panel, C.accent)
    panel.Left:Set(function() return listArea.Right() + Scale(20) end)
    panel.Right:Set(function() return unitsArea.Left() - Scale(Theme.Low() and 0 or 20) end)
    panel.Top:Set(listArea.Top)
    panel.Bottom:Set(page.Bottom)
    -- A button per section of the notes ("Balance", "Bug fixes"), that scrolls to it.
    view.sectionButtons = {}
    view.document = Widgets.TextView(panel)
    view.document.colourMode = 'updown'
    view.document.Left:Set(function() return panel.Left() + Scale(24) end)
    view.document.Right:Set(function() return panel.Right() - Scale(16) end)
    view.document.Top:Set(function() return panel.Top() + Scale(view.hasSections and 58 or 20) end)
    view.document.Bottom:Set(function() return panel.Bottom() - Scale(16) end)
    view.document.Width:Set(function() return view.document.Right() - view.document.Left() end)
    view.document.Height:Set(function() return view.document.Bottom() - view.document.Top() end)
    -- A unit card's "Preview in game": the unit and its changed values in a sandbox skirmish (Launcher:PreviewUnit).
    view.document.onAction = function(action, head)
        if action == 'preview' and head then
            launcher:PreviewUnit(head, view.shown and view.shown.patch and view.shown.patch.version)
        end
    end

    --- The section buttons for `blocks`: as many as fit in the panel's width, in the notes' order.
    function view:Sections(blocks)
        for _, button in self.sectionButtons do
            button:Destroy()
        end
        self.sectionButtons = {}
        local previous = nil
        for _, block in blocks do
            if block.section and block.style == 'h2' then
                local target = block -- a loop's own variable is nil once it ends, when a click asks for it
                local label = block.text
                if string.len(label) > 22 then
                    label = string.sub(label, 1, 20) .. '...'
                end
                local button = Theme.Button(panel, label, function() view.document:ShowBlock(target) end, 'ghost',
                    { height = 28, size = 12 })
                local after = previous
                button.Left:Set(function()
                    return after and (after.Right() + Scale(6)) or (panel.Left() + Scale(18))
                end)
                button.Top:Set(function() return panel.Top() + Scale(14) end)
                table.insert(self.sectionButtons, button)
                previous = button
            end
        end
        self.hasSections = table.getn(self.sectionButtons) > 0
        -- Buttons past the panel's right edge are left out.
        for _, button in self.sectionButtons do
            Theme.SetVisible(button, button.Right() <= panel.Right() - Scale(12))
        end
        self.document.Top:Set(function() return panel.Top() + Scale(self.hasSections and 52 or 20) end)
    end

    function view:Show(item)
        self.shown = item
        self.list.selectedKey = item and item.key or false
        local blocks = item and Blocks(item.patch) or { { style = 'text', text = T('No notes in this build.') } }
        self:Sections(blocks)
        self.document:SetBlocks(blocks)
        local cards = {}
        for index, block in blocks do
            if block.style == 'unitHead' and block.card then
                table.insert(cards, { key = tostring(index), head = block })
            end
        end
        self.cards.selectedKey = false
        self.cards:SetItems(cards)
        self.list:Paint()
    end

    function view:Refresh()
        if not self.started then
            self.started = true
            self.list:SetItems(self.items)
            self:Show(self.items[1])
            -- Read: FAF's own changelog (its lobby opens it once per new version) doesn't open by itself for it.
            if self.newest > 0 then
                import('/lua/user/prefs.lua').SetToCurrentProfile('LobbyChangelog', self.newest)
            end
        end
    end

    return view
end
