-- The filters of the Custom games list: what each one lets through, which of them hide something now, the box they open
-- in, and the row that names the ones in use. Kept in the player's profile.

local Group = import('/lua/maui/group.lua').Group
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Prefs = import('/lua/user/prefs.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local T = Lang.T
local N = Lang.N
local Mark = Lang.Mark
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local GameCards = import('/scfa/modules/lua/ui/launcher/gamecards.lua')
local C = Theme.Colors
local Scale = Theme.Scale

local kPref = 'scfa_launcher_'

-- How a game runs, as the toolbar's three chips say it.
Kinds = { { 'all', Mark('All') }, { 'p2p', Mark('P2P'), 'p2p' }, { 'server', Mark('Client-server'), 'server' } }

-- The rating a game asks for: a choice lets a game through when its own range and this one meet.
local kRatings = { { 'any' }, { 'low', nil, 1000 }, { 'mid', 1000, 1500 }, { 'high', 1500, nil } }

--- Its label on the chip.
local function RatingLabel(entry)
    local from, to = entry[2], entry[3]
    if from and to then
        return from .. ' - ' .. to
    elseif from then
        return from .. '+'
    end
    return to and T('Under %d', to) or T('Any')
end

-- The choices of the three groups of which several can be on. FAF doesn't say how a lobby's teams are set up, so the
-- first counts seats.
local kSeats = { '2', '4', '6', '8', '10' }
local kSizes = { '5', '10', '20', '40', '80' }
Sets = { 'seats', 'sizes', 'mods' }

--- What a choice of one of the groups is called.
function SetLabel(group, key)
    if group == 'seats' then
        if key == 'coop' then
            return T('Co-op')
        end
        return key == '10' and '10+' or key
    elseif group == 'sizes' then
        return T('%d km', tonumber(key))
    end
    return key == 'other' and T('Other') or GameCards.ModShort(key)
end

--- The choices of `group`, in order.
function SetKeys(group)
    local keys = {}
    if group == 'mods' then
        for _, mod in GameCards.FeaturedMods do
            table.insert(keys, mod.id)
        end
        table.insert(keys, 'other')
        return keys
    end
    for _, key in group == 'seats' and kSeats or kSizes do
        table.insert(keys, key)
    end
    if group == 'seats' then
        table.insert(keys, 'coop')
    end
    return keys
end

-- The ticks: the key, its label in the box, what the row of filters in use calls it, and whether it only changes how the
-- list looks. A tick with no such name hides nothing (it shows more), so that row leaves it out.
Ticks = {
    { 'fits', Mark('Only games my rating fits'), Mark('My rating fits') },
    { 'hidePrivate', Mark('Hide private'), Mark('Hide private') },
    { 'hideFull', Mark('Hide full'), Mark('Hide full') },
    { 'hideModded', Mark('Hide sim mods'), Mark('Hide sim mods') },
    { 'onlyFriends', Mark('Only with friends'), Mark('Only with friends') },
    { 'hideFoes', Mark('Hide games with foes'), Mark('Hide games with foes') },
    { 'showStarted', Mark('Show started') },
    { 'showMapIcons', Mark('Show map icons'), nil, true },
    { 'highlightFriends', Mark('Highlight friends'), nil, true },
}

--- The filters as the profile keeps them. :Set(key, value) changes one, :Toggle(group, key) one choice of a group; both
--- keep it and call onChange(displayOnly).
function State(onChange)
    local filters = { kind = Prefs.GetFromCurrentProfile(kPref .. 'kind') or 'all',
        rating = Prefs.GetFromCurrentProfile(kPref .. 'rating') or 'any' }
    for _, tick in Ticks do
        filters[tick[1]] = Prefs.GetFromCurrentProfile(kPref .. tick[1]) and true or false
    end
    -- The list's small maps are on until the player turns them off.
    filters.showMapIcons = Prefs.GetFromCurrentProfile(kPref .. 'showMapIcons') ~= false
    for _, group in Sets do
        local kept = Prefs.GetFromCurrentProfile(kPref .. group)
        filters[group] = {}
        for _, key in SetKeys(group) do
            if type(kept) == 'table' and kept[key] then
                filters[group][key] = true
            end
        end
    end
    filters.Set = function(self, key, value)
        self[key] = value
        Prefs.SetToCurrentProfile(kPref .. key, value)
        onChange(key == 'showMapIcons' or key == 'highlightFriends')
    end
    filters.Toggle = function(self, group, key)
        self[group][key] = not self[group][key] and true or nil
        Prefs.SetToCurrentProfile(kPref .. group, self[group])
        onChange(false)
    end
    return filters
end

local MyRating, Fits, MapKm = GameCards.MyRating, GameCards.Fits, GameCards.MapKm

local function SeatsKey(game)
    if game.featuredMod == 'coop' then
        return 'coop'
    end
    for _, key in kSeats do
        if (game.maxPlayers or 0) <= tonumber(key) then
            return key
        end
    end
    return '10'
end

-- The choice a map's width falls under; few maps are of another size than the choices.
local function SizeKey(km)
    for i, key in kSizes do
        local above = kSizes[i + 1]
        if not above or km * km < tonumber(key) * tonumber(above) then
            return key
        end
    end
end

local function ModKey(game)
    local id = (game.featuredMod or '') ~= '' and game.featuredMod or 'faf' -- our servers run FAF's own files
    for _, mod in GameCards.FeaturedMods do
        if mod.id == id then
            return id
        end
    end
    return 'other'
end

local function Has(game, relation)
    for _, team in game.teams or {} do
        for _, player in team.players do
            if player[relation] then
                return true
            end
        end
    end
    return false
end

--- Whether `filters` let a game through.
function Passes(game, filters, me)
    if filters.kind ~= 'all' and (game.source == 'server') ~= (filters.kind == 'server') then
        return false
    end
    if not filters.showStarted and game.state ~= 'open' and not game.seated then
        return false
    end
    if filters.hidePrivate and (game.password or game.visibility == 'friends') then
        return false
    end
    if filters.hideFull and (game.maxPlayers or 0) > 0 and GameCards.Seats(game) >= game.maxPlayers and not game.seated then
        return false
    end
    if filters.hideModded and (game.simMods or 0) > 0 then
        return false
    end
    if (filters.onlyFriends and not Has(game, 'friend')) or (filters.hideFoes and Has(game, 'foe')) then
        return false
    end
    if filters.fits and not Fits(game, me) then
        return false
    end
    for _, entry in kRatings do
        if entry[1] == filters.rating and ((entry[2] and game.ratingMax and game.ratingMax < entry[2]) or
            (entry[3] and game.ratingMin and game.ratingMin > entry[3])) then
            return false
        end
    end
    if next(filters.seats) and not filters.seats[SeatsKey(game)] then
        return false
    end
    if next(filters.sizes) then
        local km = MapKm(game.map)
        if not km or not filters.sizes[SizeKey(km)] then
            return false
        end
    end
    return not next(filters.mods) or filters.mods[ModKey(game)] == true
end

--- The filters that hide something now, each { label, Remove }: the row under the toolbar has a chip for each, and the
--- Filters button counts them. The chips for how a game runs show their own choice.
function Active(filters)
    local active = {}
    for _, entry in kRatings do
        if entry[1] == filters.rating and entry[1] ~= 'any' then
            table.insert(active, { T('Rating %s', RatingLabel(entry)), function() filters:Set('rating', 'any') end })
        end
    end
    for _, loopGroup in Sets do
        local group = loopGroup -- Lua 5.0 keeps one loop variable for every pass
        for _, loopKey in SetKeys(group) do
            local key = loopKey
            if filters[group][key] then
                local label = SetLabel(group, key)
                if group == 'seats' and key ~= 'coop' then
                    label = T('%s seats', label)
                end
                table.insert(active, { label, function() filters:Toggle(group, key) end })
            end
        end
    end
    for _, tick in Ticks do
        local key = tick[1]
        if tick[3] and filters[key] then
            table.insert(active, { T(tick[3]), function() filters:Set(key, false) end })
        end
    end
    return active
end

--- Turns off every filter that hides something; how the list looks stays.
function Clear(filters)
    for _, entry in Active(filters) do
        entry[2]()
    end
    if filters.kind ~= 'all' then
        filters:Set('kind', 'all')
    end
end

--- The filters as one list to tick, for a low window, which has no height for the box, and for a finger, whose rows
--- are higher there.
function OpenList(anchor, filters)
    local items = {}
    if table.getn(Active(filters)) > 0 or filters.kind ~= 'all' then
        table.insert(items, { T('Clear all'), color = C.accent, Pick = function() Clear(filters) end })
    end
    for _, kind in Kinds do
        local key = kind[1]
        table.insert(items, { T(kind[2]), ticked = filters.kind == key, Pick = function() filters:Set('kind', key) end })
    end
    for _, tick in Ticks do
        local key = tick[1]
        table.insert(items, { T(tick[2]), ticked = filters[key] == true, Pick = function() filters:Set(key, not filters[key]) end })
    end
    for _, entry in kRatings do
        local key = entry[1]
        table.insert(items, { T('Rating %s', RatingLabel(entry)), ticked = filters.rating == key,
            Pick = function() filters:Set('rating', key) end })
    end
    for _, loopGroup in Sets do
        local group = loopGroup
        for _, loopKey in SetKeys(group) do
            local key = loopKey
            local label = SetLabel(group, key)
            if group == 'seats' and key ~= 'coop' then
                label = T('%s seats', label)
            end
            table.insert(items, { label, ticked = filters[group][key] == true,
                Pick = function() filters:Toggle(group, key) end })
        end
    end
    return Widgets.Dropdown(anchor, items, function(item) item.Pick() end, { width = 230 })
end

-- The box under the Filters button, `kWidth` units wide, and its height in units.
local function Box(anchor, filters, me, count, kWidth)
    local kPad = 20
    local popover = Widgets.Popover(anchor, kWidth, 100)
    local panel = popover.box
    local y = 18
    local paints = {}
    local function Place(control, left)
        LayoutHelpers.AtLeftTopIn(control, panel, left or kPad, y)
        return control
    end
    local title = Place(Theme.Title(panel, T('Filters'), 16))
    local matching = Theme.Text(panel, '', 13, C.muted)
    LayoutHelpers.AtRightTopIn(matching, panel, kPad, y + 3)
    y = y + 34

    -- A group of chips in as many rows as its labels need; `more` is what the group adds under them.
    local function Chips(caption, entries)
        Place(Theme.Caption(panel, caption, C.accent))
        y = y + 20
        local x = kPad
        for _, loopEntry in entries do
            local entry = loopEntry
            local chip = Theme.Choice(panel, entry.label, 60, entry.Pick)
            local width = math.max(44, math.ceil(LayoutHelpers.InvScaleNumber(chip.text.Width())) + 24)
            LayoutHelpers.SetWidth(chip, width)
            if x + width > kWidth - kPad and x > kPad then
                x = kPad
                y = y + 38
            end
            Place(chip, x)
            x = x + width + 6
            table.insert(paints, function()
                chip.selected = entry.On()
                chip:Paint(false)
            end)
        end
        y = y + 46
    end

    local ratings = {}
    for _, entry in kRatings do
        local key = entry[1]
        table.insert(ratings, { label = RatingLabel(entry), On = function() return filters.rating == key end,
            Pick = function() filters:Set('rating', key) end })
    end
    Chips(T('Rating range'), ratings)
    -- What the choice covers on a line from 0 to 2500, with the player's own rating marked.
    y = y - 4
    local kMost = 2500
    local track = Theme.Rect(panel, Theme.WithAlpha(C.text, 0.12))
    track:DisableHitTest()
    LayoutHelpers.SetDimensions(track, kWidth - 2 * kPad, 6)
    Place(track)
    local function At(rating)
        return track.Left() + math.floor(track.Width() * math.max(0, math.min(rating, kMost)) / kMost)
    end
    local lit = Theme.Rect(panel, C.accent)
    lit:DisableHitTest()
    lit.Top:Set(track.Top)
    lit.Height:Set(track.Height)
    lit.Depth:Set(function() return track.Depth() + 1 end)
    table.insert(paints, function()
        for _, entry in kRatings do
            if entry[1] == filters.rating then
                local from, to = entry[2] or 0, entry[3] or kMost
                lit.Left:Set(function() return At(from) end)
                lit.Width:Set(function() return At(to) - At(from) end)
            end
        end
    end)
    local own = MyRating({}, me)
    if own then
        local mark = Theme.Rect(panel, C.text)
        mark:DisableHitTest()
        LayoutHelpers.SetDimensions(mark, 2, 16)
        mark.Left:Set(function() return At(own) end)
        mark.Top:Set(function() return track.Top() - Scale(5) end)
        mark.Depth:Set(function() return track.Depth() + 2 end)
        local label = Theme.Text(panel, T('You') .. ' ' .. math.floor(own), 11, C.text, true)
        label.Left:Set(function()
            return math.max(track.Left(), math.min(At(own) - label.Width() / 2, track.Right() - label.Width()))
        end)
        label.Top:Set(function() return track.Bottom() + Scale(8) end)
    end
    y = y + (own and 38 or 20)
    local captions = { seats = T('Seats'), sizes = T('Map size'), mods = T('Featured mod') }
    for _, loopGroup in Sets do
        local group = loopGroup
        local entries = {}
        for _, loopKey in SetKeys(group) do
            local key = loopKey
            table.insert(entries, { label = SetLabel(group, key), On = function() return filters[group][key] == true end,
                Pick = function() filters:Toggle(group, key) end })
        end
        Chips(captions[group], entries)
        if group == 'sizes' then -- FAF's lobby names a game's map, not its size
            y = y - 10
            Place(Theme.Text(panel, T("With a size chosen, games on maps you don't have are hidden."), 11, C.subtle))
            y = y + 24
        end
    end

    -- The ticks, two to a row; one whose label has no room for a second beside it has the row.
    y = y - 8
    local half = math.floor((kWidth - 2 * kPad) / 2)
    local beside = false -- a tick stands in the row's left half
    for _, tick in Ticks do
        local key = tick[1]
        local label = T(tick[2])
        local box = Theme.Checkbox(panel, label, function(self) filters:Set(key, self.on) end)
        local wide = LayoutHelpers.InvScaleNumber(box.Width()) > half - 8
        if beside and wide then
            y = y + 30
            beside = false
        end
        Place(box, beside and kPad + half or kPad)
        if beside or wide then
            y = y + 30
        end
        beside = not beside and not wide
        table.insert(paints, function() box:SetOn(filters[key]) end)
    end
    y = y + (beside and 42 or 12)

    local clear = Place(Theme.Button(panel, T('Clear all'), function() Clear(filters) end, 'secondary', { caps = false }))
    local done = Theme.Button(panel, T('Done'), function() popover:Close() end, 'primary', { width = 110 })
    LayoutHelpers.AtRightTopIn(done, panel, kPad, y)
    LayoutHelpers.SetHeight(panel, y + 34 + 16)

    popover.Paint = function(self)
        for _, paint in paints do
            paint()
        end
        local games = count()
        Theme.SetText(matching, N(games, '%d game matches', '%d games match'))
        clear:SetEnabled(table.getn(Active(filters)) > 0 or filters.kind ~= 'all')
    end
    popover:Paint()
    return popover, y + 34 + 16
end

--- Opens the filters under their button: a box, wider where long labels or a short window would make it too high, and
--- the list to tick where none fits. `count()` says how many games match, for its corner. Returns the box (:Close(),
--- .onClose), nil for the list.
function Open(anchor, filters, me, count)
    local wide, high = Widgets.FrameUnits()
    for _, width in { 500, 640, 780 } do
        if width <= wide - 24 then
            local popover, height = Box(anchor, filters, me, count, width)
            if height <= high - 12 then
                return popover
            end
            popover:Close()
        end
    end
    OpenList(anchor, filters)
    return nil
end

--- The row under the toolbar: "Showing:" with a chip for each filter in use, which a click removes, and Clear all; at
--- its right how many of the games show. :Set(active, shown, total, narrowed). Chips with no room are counted at the
--- end.
function Row(parent, onClear)
    local row = Group(parent)
    row:DisableHitTest()
    local tall = Theme.Touch() and Theme.RowHeight() or 26
    LayoutHelpers.SetHeight(row, tall + 2)
    local lead = Theme.Text(row, '', 13, C.muted)
    LayoutHelpers.AtLeftIn(lead, row, 0)
    LayoutHelpers.AtVerticalCenterIn(lead, row)
    local count = Theme.Text(row, '', 13, C.muted, true)
    LayoutHelpers.AtRightIn(count, row, 0)
    LayoutHelpers.AtVerticalCenterIn(count, row)
    local more = Theme.Text(row, '', 13, C.muted)
    LayoutHelpers.AtVerticalCenterIn(more, row)
    local clear = Theme.Button(row, T('Clear all'), onClear, 'ghost', { height = tall, caps = false })
    LayoutHelpers.AtVerticalCenterIn(clear, row)
    row.chips = {}
    row.count, row.clear, row.lead, row.more = count, clear, lead, more

    local function Chip(i)
        local chip = row.chips[i]
        if not chip then
            chip = Theme.Panel(row, C.field, C.line, 'chip')
            LayoutHelpers.SetHeight(chip, tall)
            LayoutHelpers.AtVerticalCenterIn(chip, row)
            chip.label = Theme.Text(chip, '', 12, C.text, true)
            LayoutHelpers.AtLeftIn(chip.label, chip, 10)
            LayoutHelpers.AtVerticalCenterIn(chip.label, chip)
            local cross = Theme.Icon(chip, 'close', 12, C.muted, 2.4)
            cross.Left:Set(function() return chip.label.Right() + Scale(6) end)
            LayoutHelpers.AtVerticalCenterIn(cross, chip)
            chip.Width:Set(function() return chip.label.Width() + cross.Width() + Scale(24) end)
            local this = chip
            Theme.HitArea(chip, function(self, event)
                if event.Type == 'MouseEnter' then
                    this:SetColors(C.field, C.accent)
                elseif event.Type == 'MouseExit' then
                    this:SetColors(C.field, C.line)
                elseif event.Type == 'ButtonPress' and event.Modifiers.Left and this.Remove then
                    Theme.ClickSound()
                    this.Remove()
                    return true
                end
                return false
            end)
            row.chips[i] = chip
        end
        return chip
    end

    -- narrowed: the search or the choice of how a game runs hides games too, which the row doesn't name.
    row.Set = function(self, active, shown, total, narrowed)
        local listed = table.getn(active)
        Theme.SetText(lead, listed > 0 and T('Showing:') or '')
        Theme.SetText(count, T('%d of %d games', shown, total))
        Theme.SetVisible(clear, listed > 0)
        local x = lead.Width() + Scale(10)
        local room = row.Right() - row.Left() - count.Width() - clear.Width() - Scale(60)
        local fit = 0
        for i, entry in active do
            local chip = Chip(i)
            Theme.SetText(chip.label, entry[1])
            chip.Remove = entry[2]
            local at = x
            if fit == i - 1 and at + chip.Width() <= room then
                fit = i
                chip.Left:Set(function() return row.Left() + at end)
                x = at + chip.Width() + Scale(6)
            end
            Theme.SetVisible(chip, fit == i)
        end
        for i = listed + 1, table.getn(self.chips) do
            Theme.SetVisible(self.chips[i], false)
        end
        local left = listed - fit
        Theme.SetText(more, left > 0 and '+' .. left or '')
        local after = x
        more.Left:Set(function() return row.Left() + after end)
        clear.Left:Set(function() return row.Left() + after + (left > 0 and more.Width() + Scale(6) or 0) end)
    end
    return row
end
