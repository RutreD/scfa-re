-- The launcher's Replays page: replays on this computer (the game's own, FAF's client's, the launcher's downloads)
-- and FAF's replay vault and live games. A list, a search, the selected replay's details with its players by
-- team, and Watch (a vault replay downloads first). The engine reads the files and talks to FAF
-- (moho/app/LauncherLibrary.cpp: FafLibrary_*); searches and downloads run on its threads and are asked after on each
-- refresh.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local T = Lang.T
EngineSays = Lang.EngineSays
local N = Lang.N
local Mark = Lang.Mark
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local Servers = import('/scfa/modules/lua/ui/launcher/servers.lua')
local Prefs = import('/lua/user/prefs.lua')
local C = Theme.Colors
local Scale = Theme.Scale

local kPageSize = 30
-- Who won, the rating changes and the game's length stay hidden until asked for (Options, and the page's own switch),
-- so a replay can be watched or streamed without knowing the end. The length shows as this.
local kHidePref = 'scfa_replay_hide_results'
local kHiddenLength = '--:--'

-- The vault's pickers (FAF's Java and Rust clients' filters): key, button title, width, choices {key, label}; the
-- first choice is the default. The mods' list is FAF's own once it arrives (view:LoadFeaturedMods).
local kDefaultDays = 365 -- as FAF's Java client: a search without a period reads every game there is, slowly
local kPeriods = {
    { kDefaultDays, Mark('Last year') }, { 7, Mark('Last week') }, { 30, Mark('Last month') },
    { 91, Mark('Last 3 months') }, { 182, Mark('Last 6 months') }, { 0, Mark('Any time') } }
local kPickerRowBreak = 5 -- the first five pickers on one row, the rest with Ranked maps and Clear on the next
local kPickers = {
    { key = 'mod', title = Mark('Mod'), width = 170, choices = {
        { '', Mark('Any') }, { 'faf', 'FAF' }, { 'ladder1v1', Mark('Ladder 1v1') }, { 'coop', Mark('Co-op') },
        { 'nomads', 'Nomads' }, { 'fafbeta', 'FAF Beta' }, { 'fafdevelop', 'FAF Develop' } } },
    { key = 'leaderboard', title = Mark('Leaderboard'), width = 230, choices = {
        { '', Mark('Any') }, { 'global', Mark('Global') }, { 'ladder_1v1', '1v1' }, { 'tmm_2v2', '2v2' },
        { 'tmm_4v4_share_until_death', '4v4' }, { 'tmm_4v4_full_share', Mark('4v4 full share') } } },
    { key = 'faction', title = Mark('Faction'), width = 150, choices = {
        { '', Mark('Any') }, { 'UEF', 'UEF' }, { 'AEON', 'Aeon' }, { 'CYBRAN', 'Cybran' }, { 'SERAPHIM', 'Seraphim' },
        { 'NOMAD', 'Nomads' } } },
    { key = 'victory', title = Mark('Victory'), width = 190, choices = {
        { '', Mark('Any') }, { 'DEMORALIZATION', Mark('Assassination') }, { 'DOMINATION', Mark('Supremacy') },
        { 'ERADICATION', Mark('Annihilation') }, { 'SANDBOX', Mark('Sandbox') } } },
    { key = 'slots', title = Mark('Map'), width = 170, choices = {
        { '', Mark('Any size') }, { '2-2', Mark('2 players') }, { '3-4', Mark('3 to 4') }, { '5-8', Mark('5 to 8') },
        { '9-12', Mark('9 to 12') }, { '13-', Mark('13 or more') } } },
    { key = 'review', title = Mark('Reviews'), width = 160, choices = {
        { 0, Mark('Any') }, { 2, Mark('2+ stars') }, { 3, Mark('3+ stars') }, { 4, Mark('4+ stars') },
        { 4.5, Mark('4.5+ stars') } } },
    { key = 'days', title = Mark('Period'), width = 190, choices = kPeriods },
    { key = 'sort', title = Mark('Order'), width = 200, choices = {
        { '-startTime', Mark('Newest') }, { 'startTime', Mark('Oldest') }, { '-replayTicks', Mark('Longest') },
        { 'replayTicks', Mark('Shortest') }, { '-reviewsSummary.averageScore', Mark('Best reviewed') },
        { 'name', Mark('Title') } } },
}

local function Available()
    return rawget(_G, 'FafLibrary_LocalReplays') ~= nil
end

--- The public address used by FAF's replay download service. Keep the ID as text. A link is for everybody, so it has
--- the usual address also when this game reaches the server at another one.
function VaultReplayLink(item, server)
    if not item.available or type(item.id) ~= 'string' or not string.find(item.id, '^[1-9]%d*$') then
        return nil
    end
    local host = Servers.IsTest(server) and 'https://replay.faforever.xyz/' or 'https://replay.faforever.com/'
    return host .. item.id
end

local function LocalTime(when)
    if not when or when == 0 or when == '' or not rawget(_G, 'FafLibrary_LocalTime') then
        return ''
    end
    return FafLibrary_LocalTime(when)
end

local function Length(seconds)
    seconds = math.floor(seconds or 0)
    if seconds <= 0 then
        return ''
    end
    local hours = math.floor(seconds / 3600)
    local minutes = math.floor(math.mod(seconds, 3600) / 60)
    if hours > 0 then
        return string.format('%d:%02d:%02d', hours, minutes, math.mod(seconds, 60))
    end
    return string.format('%d:%02d', minutes, math.mod(seconds, 60))
end

local function Contains(text, filter)
    return text and string.find(string.lower(text), filter, 1, true) ~= nil
end

local kSourceNames = { game = Mark('This game'), faf = Mark('FAF client'), downloads = Mark('Downloaded') }

--- Players grouped by team, in team order: {team, won, avg, players = {name, rating, rated, change, changed, won}}.
--- Team 1 (or none) is "no team": everyone for themselves.
local function Teams(players)
    local byTeam, order = {}, {}
    for _, player in players or {} do
        local key = player.team or 0
        if not byTeam[key] then
            byTeam[key] = { team = key, won = false, players = {}, total = 0, rated = 0 }
            table.insert(order, key)
        end
        local team = byTeam[key]
        local won = player.result == 'VICTORY'
        team.won = team.won or won
        table.insert(team.players, { name = player.name or '', rating = player.rating or 0, rated = player.rated,
            change = (player.ratingAfter or 0) - (player.rating or 0), changed = player.changed, won = won })
        if player.rated then
            team.total = team.total + player.rating
            team.rated = team.rated + 1
        end
    end
    table.sort(order)
    local teams = {}
    for _, key in order do
        local team = byTeam[key]
        team.avg = team.rated > 0 and math.floor(team.total / team.rated + 0.5) or nil
        table.insert(teams, team)
    end
    return teams
end

--- Keep a compact name/team pair per player. A library can have tens of thousands of player records,
--- but only the rows on screen need player tables. The binding returns a new header on every read.
local function ReadHeader(item)
    local info = FafLibrary_ReplayInfo(item.path)
    if not info then return false end
    local roster = {}
    for _, player in info.players or {} do
        table.insert(roster, player.name or '')
        table.insert(roster, player.team or 0)
    end
    info.players = nil
    info.roster = roster
    info.fileTime, info.fileSize = item.time, item.size
    return info
end

--- Expand a replay's roster for the team formatter or the selected replay's details.
local function HeadPlayers(info)
    local players = {}
    for index = 1, table.getn(info.roster), 2 do
        table.insert(players, { name = info.roster[index], team = info.roster[index + 1] })
    end
    return players
end

--- One line for a list: "a, b (won) vs c, d"; without "(won)" while results are hidden.
local function TeamsText(teams, hidden)
    local parts = {}
    for _, team in teams do
        local names = {}
        for _, player in team.players do
            table.insert(names, player.name)
        end
        table.insert(parts, table.concat(names, ', ') .. ((team.won and not hidden) and (' ' .. T('(won)')) or ''))
    end
    return table.concat(parts, '  ' .. T('vs') .. '  ')
end

local function CleanMapName(name, folder)
    local text = name and name ~= '' and name or folder or ''
    local _, _, ver, tail = string.find(folder or text, 'neroxis_map_generator_([%d%.]+)_([%w]+)')
    if ver then
        return 'Neroxis ' .. ver .. ' (' .. string.sub(tail, 1, 6) .. ')'
    end
    return (string.gsub(text, '^[Nn]eroxis [Mm]ap [Gg]enerator%s*', 'Neroxis '))
end

local function AverageRating(players)
    local total, count = 0, 0
    for _, player in players or {} do
        if player.rated then
            total = total + player.rating
            count = count + 1
        end
    end
    return count > 0 and math.floor(total / count + 0.5) or nil
end

local function Elapsed(seconds)
    if not seconds then return '-' end
    return seconds < 1 and '0:00' or Length(seconds)
end

--- Running games from the signed-in lobby feed. The host's time in the lobby is not game time.
function LiveItems(games, filter)
    local items = {}
    filter = string.lower(filter or '')
    for _, game in games do
        local uid = game.uid
        if game.state == 'playing' and game.visibility == 'public' and not game.password and
            type(uid) == 'string' and string.find(uid, '^[1-9]%d*$') then
            local players = {}
            for _, team in game.teams or {} do
                local number = tonumber(team.team)
                if number and number >= 0 then
                    for _, player in team.players or {} do
                        table.insert(players, { name = player.login, team = number,
                            rating = player.rating, rated = player.rating ~= nil })
                    end
                end
            end
            local names = TeamsText(Teams(players))
            if filter == '' or Contains(game.title, filter) or Contains(game.map, filter) or
                Contains(game.host, filter) or Contains(names, filter) or Contains(Widgets.MapTitle(game.map), filter) then
                table.insert(items, { key = uid, title = game.title, host = game.host, map = game.map,
                    players = players, teamsText = names, featuredMod = game.featuredMod, mods = game.mods,
                    elapsed = game.playingSeconds, delay = math.ceil(game.liveDelay or 0) })
            end
        end
    end
    table.sort(items, function(a, b)
        if a.elapsed == b.elapsed then return a.key < b.key end
        return (a.elapsed or -1) > (b.elapsed or -1)
    end)
    return items
end

--- The page. Returns its view; view:Refresh() runs while the page shows.
function Build(launcher, page)
    local view = { tab = 'local', infos = {}, vaultItems = {}, vaultPage = 1, vaultPages = 0, vaultTotal = 0,
        status = '', statusColor = C.subtle }
    launcher.replaysView = view
    view.peeked = {} -- replays whose results were shown one by one, by path or game id, for this visit

    view.tabs = Widgets.Tabs(page, { { 'local', T('On this computer') }, { 'vault', T('FAF vault') },
        { 'live', T('Live replays') } }, function(key)
        view:SetTab(key)
    end)
    local top = Widgets.Heading(page, T('Replays'), view.tabs)
    local low = Theme.Low()

    -- The toolbar: the search (local: title, map, player or file; vault: the map), the vault's player field (a whole
    -- name, or part of one with Exact name off), rated games only and the filters, then Search (vault) or Rescan
    -- (local). In a low window, where it stands over the list alone, the two checkboxes are among the filters.
    view.search = Theme.TextField(page, 300, T('Search title, map or player'), 'search', 60)
    LayoutHelpers.AtLeftIn(view.search, page, 0)
    view.search.Top:Set(top)
    view.search:OnChange(function()
        if view.tab ~= 'vault' then
            local list = view.tab == 'live' and view.liveList or view.localList
            list:ResetScroll()
            view:Refresh()
        end
    end)
    view.player = Theme.TextField(page, low and 130 or 220, T('Player'), 'user', 40)
    view.player.Left:Set(function() return view.search.Right() + Scale(low and 8 or 12) end)
    view.player.Top:Set(view.search.Top)
    -- The vault's other filters, under the toolbar while Filters is open: FAF's Java client's and the Rust client's
    -- (each one a clause FAF's API answers). Text fields search on Enter; a pick searches at once. In a low window
    -- they take the place of the list and the details.
    view.filterArea = Group(page)
    view.filterArea.Left:Set(page.Left)
    view.filterArea.Right:Set(page.Right)
    view.filterArea.Top:Set(function() return view.search.Bottom() + Scale(10) end)
    if low then
        view.filterArea.Height:Set(function() return page.Bottom() - view.filterArea.Top() end)
    else
        view.filterArea.Height:Set(Scale(122)) -- three rows: the fields, then the pickers in two
    end
    view.filterArea.Width:Set(function() return view.filterArea.Right() - view.filterArea.Left() end)
    view.exact = Theme.Checkbox(low and view.filterArea or page, T('Exact name'), function()
        view:FiltersChanged()
    end)
    view.rated = Theme.Checkbox(low and view.filterArea or page, T('Rated only'), function()
        view:FiltersChanged()
    end)
    if not low then
        view.exact.Left:Set(function() return view.player.Right() + Scale(14) end)
        view.exact.Top:Set(view.search.Top)
        view.rated.Left:Set(function() return view.exact.Right() + Scale(18) end)
        view.rated.Top:Set(view.search.Top)
    end
    view.filterButton = Theme.Button(page, T('Filters'), function()
        view.showFilters = not view.showFilters
        view:Refresh()
    end, 'ghost', { icon = 'chevronDown', width = low and 100 or 130, caps = false })
    local beforeFilters = low and view.player or view.rated
    view.filterButton.Left:Set(function() return beforeFilters.Right() + Scale(low and 8 or 18) end)
    view.filterButton.Top:Set(view.search.Top)
    local function Search()
        if low and view.showFilters then
            view.showFilters = false -- they make room for what is found
            view:Refresh()
        end
        view:SearchVault(1)
    end
    view.searchButton = Theme.Button(page, low and '' or T('Search'), Search, 'secondary',
        { icon = 'search', width = low and 34 or 120 })
    view.searchButton.Left:Set(function() return view.filterButton.Right() + Scale(low and 8 or 12) end)
    view.searchButton.Top:Set(view.search.Top)
    view.rescan = Theme.Button(page, T('Rescan'), function()
        view:ScanLocal()
        view:Refresh()
    end, 'ghost', { icon = 'refresh', width = 120 })
    view.rescan.Left:Set(function() return view.search.Right() + Scale(12) end)
    view.rescan.Top:Set(view.search.Top)
    -- Results hidden or shown, for every replay at once; at the toolbar's right (a low window: the icon alone).
    view.resultsButton = Theme.Button(page, low and '' or T('Results hidden'), function()
        view:SetHiding(not view:Hiding())
    end, 'ghost', { icon = 'eyeOff', caps = false, width = low and 34 or nil })
    view.resultsButton.Right:Set(page.Right)
    view.resultsButton.Top:Set(view.search.Top)
    view.resultsButton.onHover = function(over)
        if not launcher.topTip then
            return
        end
        if over then
            launcher.topTip:Say(view:Hiding() and
                T('Who won, the rating changes and the game length are hidden, so you can watch without spoilers. Click to show them.') or
                T('Click to hide who won, the rating changes and the game length.'), C.text, view.resultsButton)
        else
            launcher.topTip:Quiet()
        end
    end

    view.fields = {}
    local fieldRow = {
        { 'title', T('Game title'), 180 }, { 'host', T('Host'), 140 }, { 'mapAuthor', T('Map author'), 140 },
        { 'id', T('Game id'), 110 }, { 'minRating', T('Rating from'), 106 }, { 'maxRating', T('to'), 70 },
        { 'minMinutes', T('Minutes from'), 116 }, { 'maxMinutes', T('to'), 70 },
    }
    local previous = nil
    local flow = {} -- a low window's: all of them, in as many rows as they need
    for _, entry in fieldRow do
        local field = Theme.TextField(view.filterArea, entry[3], entry[2], nil, entry[1] == 'id' and 12 or 40)
        local after = previous
        if after then
            field.Left:Set(function() return after.Right() + Scale(10) end)
        else
            field.Left:Set(view.filterArea.Left)
        end
        field.Top:Set(view.filterArea.Top)
        view.fields[entry[1]] = field
        previous = field
        table.insert(flow, field)
    end
    view.rankedMap = Theme.Checkbox(view.filterArea, T('Ranked maps'), function()
        view:FiltersChanged()
    end)
    for _, box in { view.exact, view.rated, view.rankedMap } do
        table.insert(flow, box)
    end
    -- Ranked maps and Clear end the pickers' second row (placed after the pickers below).
    view.clearFilters = Theme.Button(view.filterArea, T('Clear'), function()
        view:ClearFilters()
        view:FiltersChanged()
    end, 'ghost', { icon = 'close', width = 100, caps = false })
    local enterFields = { view.search, view.player }
    for _, entry in fieldRow do
        table.insert(enterFields, view.fields[entry[1]])
    end
    view.fieldRow = fieldRow
    for _, field in enterFields do
        local this = field
        this.edit.OnEnterPressed = function()
            if view.tab == 'vault' then
                view:SearchVault(1)
            end
            return true
        end
    end
    -- The pickers: each a button that opens its list; the button says what is picked. Two rows (kPickerRowBreak).
    view.pickers = {}
    previous = nil
    for index, entry in kPickers do
        local picker = entry
        local button
        button = Theme.Button(view.filterArea, T(picker.title), function()
            local items = {}
            for _, choice in view:Choices(picker) do
                table.insert(items, { T(choice[2]), key = choice[1],
                    color = choice[1] == view.filters[picker.key] and C.accent or C.text })
            end
            Widgets.Dropdown(button, items, function(item)
                view.filters[picker.key] = item.key
                view:FiltersChanged()
            end, { width = math.max(picker.width, 170), maxRows = 14 })
        end, 'secondary', { width = picker.width, icon = 'chevronDown', size = 12, caps = false })
        local after = previous
        local row = index > kPickerRowBreak and 88 or 44
        if after and index ~= kPickerRowBreak + 1 then
            button.Left:Set(function() return after.Right() + Scale(10) end)
        else
            button.Left:Set(view.filterArea.Left)
        end
        button.Top:Set(function() return view.filterArea.Top() + Scale(row) end)
        view.pickers[picker.key] = button
        previous = button
        table.insert(flow, button)
    end
    if low then
        Widgets.Flow(view.filterArea, flow, 10, 42)
        view.clearFilters.Left:Set(view.filterArea.Left)
        view.clearFilters.Bottom:Set(view.filterArea.Bottom)
        view.showFound = Theme.Button(view.filterArea, T('Show the games'), Search, 'primary', { icon = 'search', width = 190 })
        view.showFound.Right:Set(view.filterArea.Right)
        view.showFound.Bottom:Set(view.filterArea.Bottom)
    else
        local lastPicker = previous
        view.rankedMap.Left:Set(function() return lastPicker.Right() + Scale(18) end)
        view.rankedMap.Top:Set(lastPicker.Top)
        view.clearFilters.Left:Set(function() return view.rankedMap.Right() + Scale(18) end)
        view.clearFilters.Top:Set(lastPicker.Top)
    end

    -- The list on the left, the details on the right.
    local listArea, details = Widgets.ListAndDetails(page, top, view.search, low and 360 or 400,
        { under = 16, between = 20, foot = low and 36 or 34, backing = true })
    view.details = details
    -- Under the toolbar, or under the filters while they show (set again when that changes).
    function view:PlaceList()
        local under = (self.tab == 'vault' and self.showFilters) and self.filterArea or self.search
        if not low and self.listUnder ~= under then
            self.listUnder = under
            details.Top:Set(function() return under.Bottom() + Scale(16) end)
            listArea.Top:Set(details.Top)
        end
    end
    --- What the search looks for, said in it; a low window has room for little beside the vault's player field.
    function view:PlaceSearch()
        if low then
            local vault = self.tab == 'vault'
            self.search:SetHint(vault and T('Map') or T('Title, map or player'))
            LayoutHelpers.SetWidth(self.search, vault and 150 or 230)
        end
    end
    view:PlaceSearch()

    local function Pick(item, double)
        if view.tab == 'live' and view.selected ~= item then
            view:CancelLive()
        end
        view.selected = item
        view:ShowDetails()
        if double then
            view:Watch()
        end
    end
    local function CopyLink(url)
        if not url then return end
        local copied = CopyToClipboard(url)
        view.copyMessage = copied and T('Replay link copied.') or T('Could not copy the replay link.')
        view.copyColor = copied and C.good or C.bad
        view.copyUntil = GetSystemTimeSeconds() + 2
        Theme.SetText(view.footer, view.copyMessage)
        Theme.SetColor(view.footer, view.copyColor)
    end
    local function ReplayMenu(item, row, event)
        -- Scrolling or a new search can reuse the row while the menu is open.
        local url = item.link
        if not url then return end
        Widgets.Dropdown(row, {
            { T('Copy replay link'), icon = Theme.IconTexture('copy', 20, C.text) },
        }, function() CopyLink(url) end, { width = 190, mouseX = event.MouseX, mouseY = event.MouseY })
    end
    -- In a low window the lists are narrower: the rest is in the details.
    local localColumns = {
        { Mark('Title'), low and 0.40 or 0.24, function(item) return view:Title(item) end,
            mapThumbnail = function(item)
                local info = view:Info(item)
                return info and info.map or nil
            end,
            sort = function(item) return view:Known(item) and view:Title(item) or item.file end },
        { Mark('Map'), low and 0.32 or 0.19, function(item) return view:MapText(item) end, C.muted,
            sort = function(item) return view:Known(item) and view:MapText(item) or '' end },
        { Mark('Teams'), 0.36, function(item) return view:TeamsText(item) end, C.muted, sort = false },
        { Mark('Date'), low and 0.28 or 0.21, function(item)
            if not item.when then item.when = LocalTime(item.time) end
            return item.when
        end, C.subtle },
    }
    local vaultColumns = {
        { Mark('Title'), low and 0.34 or 0.17, function(item) return item.title end, mapThumbnail = function(item) return item.map end },
        { Mark('Rating'), low and 0.18 or 0.09, function(item)
            -- FAF's verdict on the game: rated (VALID) or why not, as the kit's badge.
            if not item.validity or item.validity == '' then
                return nil
            end
            return item.validity == 'VALID' and { T('Rated'), C.good } or { T('Unrated'), C.bad }
        end, kind = 'badge' },
        { Mark('Map'), low and 0.26 or 0.13, function(item) return CleanMapName(item.mapName, item.map) end, C.muted },
        { Mark('Teams'), 0.29, function(item) return TeamsText(Teams(item.players), view:Hidden(item)) end, C.muted },
        { Mark('Avg'), 0.08, function(item)
            local avg = AverageRating(item.players)
            return (avg and avg > 0) and tostring(avg) or '—'
        end, C.gold },
        { Mark('Length'), 0.09, function(item)
            return view:Hidden(item) and kHiddenLength or Length(item.seconds)
        end, C.muted },
        -- The day only: the details show the time.
        { Mark('Date'), low and 0.22 or 0.15, function(item) return string.sub(item.when or '', 1, 10) end, C.subtle },
    }
    if low then
        table.remove(localColumns, 3)
        for _ = 1, 3 do
            table.remove(vaultColumns, 4)
        end
    end
    view.localList = Widgets.VirtualList(listArea, localColumns, Pick, { sort = 'replays' })
    LayoutHelpers.FillParent(view.localList, listArea)
    view.vaultList = Widgets.VirtualList(listArea, vaultColumns, Pick,
        { sort = false, onContext = ReplayMenu }) -- read page by page: a page sorted by itself would read as the whole vault
    LayoutHelpers.FillParent(view.vaultList, listArea)
    view.liveList = Widgets.VirtualList(listArea, {
        { Mark('Title'), 0.26, function(item) return item.title end, mapThumbnail = function(item) return item.map end },
        { Mark('Map'), 0.20, function(item) return Widgets.MapTitle(item.map) end, C.muted },
        { Mark('Teams'), 0.31, function(item) return item.teamsText end, C.muted, sort = false },
        { Mark('Elapsed'), 0.11, function(item) return Elapsed(item.elapsed) end, C.subtle,
            sort = function(item) return item.elapsed or -1 end },
        { Mark('Replay'), 0.12, function(item)
            if item.delay > 0 then return { Length(item.delay), C.gold } end
            return { T('Live'), C.good }
        end, kind = 'badge', sort = false },
    }, Pick, { sort = 'liveReplays' })
    LayoutHelpers.FillParent(view.liveList, listArea)
    view.empty = Theme.Text(listArea, '', 14, C.subtle)
    LayoutHelpers.AtCenterIn(view.empty, listArea)
    view.loader = Theme.Loader(listArea)
    LayoutHelpers.AtHorizontalCenterIn(view.loader, listArea)
    view.loader.Bottom:Set(function() return view.empty.Top() - Scale(14) end)

    -- Under the list: what is going on, and the vault's pages.
    view.footer = Theme.Cell(page, 12, C.subtle)
    view.footer.Left:Set(page.Left)
    view.footer.Right:Set(function() return listArea.Right() - Scale(low and 172 or 240) end)
    view.footer.Bottom:Set(function() return page.Bottom() - Scale(6) end)
    view.next = Theme.Button(page, '', function()
        view:SearchVault(view.vaultPage + 1)
    end, 'ghost', { icon = 'arrowRight', width = 34, height = low and 32 or 26 })
    view.next.Right:Set(listArea.Right)
    view.next.Bottom:Set(page.Bottom)
    view.pageText = Theme.Text(page, '', 12, C.muted)
    view.pageText.Right:Set(function() return view.next.Left() - Scale(8) end)
    LayoutHelpers.AtVerticalCenterIn(view.pageText, view.next)
    view.previous = Theme.Button(page, '', function()
        view:SearchVault(view.vaultPage - 1)
    end, 'ghost', { icon = 'arrowLeft', width = 34, height = low and 32 or 26 })
    view.previous.Right:Set(function() return view.pageText.Left() - Scale(8) end)
    view.previous.Bottom:Set(page.Bottom)

    -- The details: map, title, what kind of game, the players by team, Watch and Download.
    local edge = low and 14 or 18
    local frame = Theme.Panel(details, C.field, C.line)
    LayoutHelpers.AtLeftTopIn(frame, details, edge, edge)
    frame.Width:Set(Scale(low and 70 or 120))
    frame.Height:Set(Scale(low and 70 or 120))
    Widgets.MapPicture(frame)
    view.mapFrame = frame
    local textLeft = function() return frame.Right() + Scale(low and 12 or 14) end
    local textRight = function() return details.Right() - Scale(edge) end
    view.detailTitle = Theme.Paragraph(details, low and 14 or 15, C.text)
    view.detailTitle.Left:Set(textLeft)
    view.detailTitle.Right:Set(textRight)
    view.detailTitle.Top:Set(frame.Top)
    view.detailLines = Theme.Paragraph(details, 12, C.muted)
    view.detailLines.Left:Set(textLeft)
    view.detailLines.Right:Set(textRight)
    view.detailLines.Top:Set(function() return view.detailTitle.Bottom() + Scale(low and 2 or 6) end)
    if low then
        view.detailTitle.maxLines = 1
        view.detailLines.maxLines = 4
    end
    local function HeaderBottom()
        return math.max(frame.Bottom(), view.detailLines.Bottom())
    end
    local linkRow = Group(details)
    linkRow.Left:Set(frame.Left)
    linkRow.Right:Set(textRight)
    linkRow.Width:Set(function() return linkRow.Right() - linkRow.Left() end)
    linkRow.Top:Set(function() return HeaderBottom() + Scale(10) end)
    linkRow.Height:Set(Scale(30))
    local copy = Theme.Button(linkRow, T('Copy'), function() CopyLink(view.link) end,
        'secondary', { icon = 'copy', width = 80, height = 30 })
    copy.Right:Set(linkRow.Right)
    copy.Top:Set(linkRow.Top)
    local open = Theme.Button(linkRow, '', function()
        if view.link then OpenURL(view.link) end
    end, 'ghost', { height = 30 })
    open.Left:Set(linkRow.Left)
    open.Right:Set(function() return copy.Left() - Scale(6) end)
    open.Width:Set(function() return open.Right() - open.Left() end)
    open.Top:Set(linkRow.Top)
    local address = Theme.Cell(open, 12, C.accent)
    address.Left:Set(open.Left)
    address.Right:Set(open.Right)
    LayoutHelpers.AtVerticalCenterIn(address, open)
    local linkTip
    open.onHover = function(over)
        if over and view.link and address:GetStringAdvance(view.link) > address.Width() then
            linkTip = linkTip or Theme.Tip(details, 340)
            linkTip:Say(view.link, C.text, open)
        elseif linkTip then
            linkTip:Quiet()
        end
    end

    -- The teams: a heading per team (winner, average rating), then each player with the rating before the game and
    -- what the game changed it by. Only draw whole rows between the link and the fixed actions.
    local teamArea = Group(details)
    teamArea.Left:Set(function() return details.Left() + Scale(edge) end)
    teamArea.Right:Set(textRight)
    local function UnderHeader() return HeaderBottom() + Scale(low and 8 or 18) end
    local function UnderLink() return linkRow.Bottom() + Scale(12) end
    local function TeamTop() return view.link and UnderLink() or UnderHeader() end
    Theme.SizeFromEdges(teamArea)
    teamArea.top, teamArea.fit, teamArea.total = 1, 0, 0
    function teamArea:Scrolled()
        return self.top, self.fit, self.fit > 0 and self.total or 0
    end
    function teamArea:ScrollTo(first)
        self.top = first
        view:ShowTeams(self.teams, self.note, self.hidden)
    end
    Theme.WheelArea(teamArea, function(up) teamArea:ScrollTo(teamArea.top + (up and -3 or 3)) end)
    teamArea.mark = Widgets.ScrollMark(teamArea, teamArea)
    view.teamRows = {}
    local function TeamRow(index)
        local row = view.teamRows[index]
        if row then
            return row
        end
        row = {}
        local place = Group(teamArea) -- where the row's pieces hang: the area's width, or a column of it (PlaceRow)
        place:DisableHitTest()
        place.Left:Set(teamArea.Left)
        place.Right:Set(teamArea.Right)
        place.Top:Set(function() return teamArea.Top() + Scale((index - 1) * 22) end)
        place.Width:Set(function() return place.Right() - place.Left() end)
        place.Height:Set(Scale(22))
        row.place = place
        local top = place.Top
        local size = low and 12 or 13
        row.name = Theme.Cell(teamArea, size, C.text)
        row.name.Left:Set(function() return place.Left() + Scale(row.indent or 0) end)
        row.name.Right:Set(function() return place.Right() - Scale(low and 0 or 120) end)
        row.name.Top:Set(top)
        -- A player: flag, clan and name; the name opens the player's profile.
        row.player = Widgets.PlayerTag(teamArea, size, function(login)
            launcher:ShowProfile(login)
        end)
        row.player.Left:Set(function() return place.Left() + Scale(low and 0 or 12) end)
        row.player.Top:Set(function() return top() - Scale(3) end)
        row.tag = Theme.Text(teamArea, '', 11, C.gold, true)
        row.tag.Left:Set(function() return place.Left() + Scale(row.tagLeft or 70) end)
        row.tag.Top:Set(function() return top() + Scale(2) end)
        row.value = Theme.Text(teamArea, '', size, C.gold)
        row.value.Right:Set(function() return place.Right() - Scale(low and 30 or 48) end)
        row.value.Top:Set(top)
        -- the player's picture shows only while the name stays clear of the number after it
        row.player.roomRight = function() return row.value.Left() - Scale(8) end
        row.change = Theme.Text(teamArea, '', 12, C.good)
        row.change.Right:Set(place.Right)
        row.change.Top:Set(function() return top() + Scale(1) end)
        if low then
            Theme.Clip(row.player.name)
            row.player.name.Right:Set(function() return place.Right() - Scale(62) end)
        end
        view.teamRows[index] = row
        return row
    end
    --- Where a low window has the rows: in two columns, `rows` to each, and the note under both (column nil); closer
    --- when they would run into the buttons.
    local function PlaceRow(row, column, line, rows)
        local at = (column or 0) .. ':' .. line .. ':' .. rows
        if row.at == at then
            return
        end
        row.at = at
        local function Wide()
            return math.floor((teamArea.Width() - Scale(14)) / 2)
        end
        row.place.Left:Set(function() return column == 2 and teamArea.Right() - Wide() or teamArea.Left() end)
        row.place.Right:Set(function() return column == 1 and teamArea.Left() + Wide() or teamArea.Right() end)
        row.place.Top:Set(function()
            local room = view.watch.Top() - Scale(8) - teamArea.Top()
            return teamArea.Top() + line * math.min(Scale(18), math.floor(room / rows))
        end)
    end
    function view:ShowTeams(teams, note, hidden)
        local key = self.selected and self.selected.key
        if teamArea.key ~= key then teamArea.top = 1 end
        teamArea.key, teamArea.teams, teamArea.note, teamArea.hidden = key, teams, note, hidden
        local total = math.max(0, table.getn(teams) * 2 - 1) + (note and 1 or 0)
        for _, team in teams do total = total + table.getn(team.players) end
        teamArea.total = math.max(1, total)
        teamArea.fit = math.max(0, math.floor(teamArea.Height() / Scale(22)))
        teamArea.top = math.max(1, math.min(teamArea.top, teamArea.total - teamArea.fit + 1))
        local index, shown = 0, 0
        local ffa = table.getn(teams) == 1
        -- A low window's two columns: a team in each, or the lines of more or fewer teams in halves.
        local column, line, half, rows = 1, 0, 0, 1
        if low then
            local pair = table.getn(teams) == 2
            for _, team in teams do
                local lines = 1 + table.getn(team.players)
                half = pair and math.max(half, lines) or half + lines / 2
            end
            half = math.ceil(half)
            rows = math.max(1, half + (note and 1 or 0))
        end
        local function Line(name, nameColor, tag, value, valueColor, change, changeColor, indent, player)
            index = index + 1
            if not low and (index < teamArea.top or index >= teamArea.top + teamArea.fit) then return end
            shown = shown + 1
            local row = TeamRow(shown)
            if low then
                PlaceRow(row, column, line, rows)
                row.value.Right:Set(function() return row.place.Right() - Scale(player and 30 or 0) end)
                line = line + 1
                if column == 1 and line >= half then
                    column, line = 2, 0
                end
            end
            row.indent = indent
            row.name.Left:Set(function() return row.place.Left() + Scale(indent or 0) end)
            Theme.SetText(row.name, player and '' or name)
            Theme.SetColor(row.name, nameColor)
            Theme.SetVisible(row.player, player ~= nil)
            if player then
                -- A low window's columns have no room for the flag, the picture and the clan.
                row.player:Set({ login = player.name, color = nameColor, country = low and '' or nil,
                    clan = low and '' or nil, avatar = low and false or nil })
            end
            Theme.SetText(row.tag, tag or '')
            local advance = name ~= '' and row.name:GetStringAdvance(name) or 0
            row.tag.Left:Set(function() return row.name.Left() + math.min(row.name.Width(), advance) + Scale(10) end)
            if player then
                row.tag.Left:Set(function() return row.player.Right() + Scale(10) end)
            end
            Theme.SetText(row.value, value or '')
            Theme.SetColor(row.value, valueColor or C.gold)
            Theme.SetText(row.change, change or '')
            Theme.SetColor(row.change, changeColor or C.good)
        end
        for i, team in teams do
            local heading = Theme.Upper((ffa or team.team <= 1) and T('No team') or T('Team %d', team.team - 1))
            if i == 2 and table.getn(teams) == 2 then
                column, line = 2, 0
            end
            Line(heading, C.accent, (team.won and not hidden) and Theme.Upper(T('Winner')) or nil,
                team.avg and T('avg %s', team.avg) or nil,
                C.subtle)
            for _, player in team.players do
                local change, color = nil, nil
                if player.changed and not hidden then
                    change = (player.change >= 0 and '+' or '') .. player.change
                    color = player.change >= 0 and C.good or C.bad
                end
                local winner = (ffa and player.won and not hidden) and Theme.Upper(T('Winner')) or nil
                Line(player.name, C.text, not low and winner or nil,
                    low and winner or player.rated and tostring(player.rating) or nil, C.gold, change, color, 12, player)
            end
            if i < table.getn(teams) and not low then
                Line('', C.text)
            end
        end
        if note then
            column, line = nil, half
            Line(note, C.subtle)
        end
        if index == 0 then
            Line(T('No players listed.'), C.subtle)
        end
        for i = shown + 1, table.getn(self.teamRows) do
            local row = self.teamRows[i]
            Theme.SetVisible(row.player, false)
            Theme.SetText(row.name, '')
            Theme.SetText(row.tag, '')
            Theme.SetText(row.value, '')
            Theme.SetText(row.change, '')
        end
        teamArea.mark:Update()
    end
    view.watch = Theme.Button(details, T('Watch'), function()
        view:Watch()
    end, 'primary', { icon = 'play', height = low and 34 or 38 })
    view.watch.Left:Set(function() return low and details.Right() - Scale(edge + 160) or details.Left() + Scale(18) end)
    view.watch.Right:Set(textRight)
    view.watch.Width:Set(function() return view.watch.Right() - view.watch.Left() end)
    view.watch.Bottom:Set(function() return details.Bottom() - Scale(edge) end)
    view.download = Theme.Button(details, T('Download'), function()
        view:Download(false)
    end, 'secondary', { icon = 'download', height = low and 34 or 32 })
    view.download.Left:Set(teamArea.Left)
    view.download.Width:Set(function() return view.download.Right() - view.download.Left() end)
    if low then -- beside Watch
        view.download.Right:Set(function() return teamArea.Left() + Scale(160) end)
        view.download.Bottom:Set(view.watch.Bottom)
    else
        view.download.Right:Set(view.watch.Right)
        view.download.Bottom:Set(function() return view.watch.Top() - Scale(10) end)
    end
    -- While results are hidden: shows the chosen replay's, and only its.
    view.peek = Theme.Button(details, T('Show result'), function()
        local item = view.selected
        if item then
            view.peeked[view:Key(item)] = true
            view:Repaint()
        end
    end, 'secondary', { icon = 'eye', caps = false, height = low and 28 or 30 })
    view.peek.Left:Set(teamArea.Left)
    view.peek.Top:Set(TeamTop)
    local function PlayersTop()
        return TeamTop() + (view.peekShown and Scale(low and 34 or 42) or 0)
    end
    teamArea.Top:Set(PlayersTop)
    --- The players go under Show result while it shows.
    function view:PlacePeek(shown)
        if self.peekShown ~= shown then
            self.peekShown = shown
            teamArea.Top:Set(PlayersTop)
        end
        Theme.SetVisible(self.peek, shown)
    end
    view.detailNote = Theme.Paragraph(details, 12, C.muted)
    view.detailNote.maxLines = 2
    view.detailNote.Left:Set(view.watch.Left)
    view.detailNote.Right:Set(view.watch.Right)
    view.detailNote.Top:Set(function() return view.download.Top() - Scale(40) end)
    teamArea.Bottom:Set(function() return math.max(teamArea.Top(), view.detailNote.Top() - Scale(4)) end)

    -- -------------------------------------------------------------------------------------------------------------

    function view:Hiding()
        return Prefs.GetOption(kHidePref) ~= 0
    end

    --- Hides or shows every replay's results, kept in the options; the ones shown one by one are hidden again.
    function view:SetHiding(hiding)
        Prefs.SetOption(kHidePref, hiding and 1 or 0)
        self.peeked = {}
        self:Repaint()
    end

    function view:Key(item)
        return item.path or item.id
    end

    --- Whether a replay's results are hidden: all are while hiding, but the ones shown one by one.
    function view:Hidden(item)
        return item ~= nil and self:Hiding() and not self.peeked[self:Key(item)]
    end

    --- The switch says what the results are now (the Options page can change them too).
    function view:PaintResults()
        local hiding = self:Hiding()
        if self.resultsButton.text then
            self.resultsButton:SetLabel(hiding and T('Results hidden') or T('Results shown'))
        end
        self.resultsButton:SetIconName(hiding and 'eyeOff' or 'eye')
    end

    function view:Repaint()
        self:PaintResults()
        self.localList:Paint()
        self.vaultList:Paint()
        self:ShowDetails()
    end

    --- What a local replay's head says, read once per file.
    function view:Info(item)
        if self.infos[item.path] == nil then
            self.infos[item.path] = ReadHeader(item)
            self.localFilter = nil
        end
        return self.infos[item.path]
    end

    --- Whether a replay's own facts are read. Sorting by them needs every replay's: the rest are read a few a frame
    --- (a thousand take over a second), and the list is put in order again at the end.
    function view:Known(item)
        if self.infos[item.path] == nil and not self.readingAll then
            self.readingAll = true
            local items = self.localItems or {}
            ForkThread(function()
                -- Counts files read, not list positions: cached replays cost nothing and must not skip a frame.
                local reads = 0
                for _, replay in items do
                    if self.infos[replay.path] == nil then
                        self:Info(replay)
                        reads = reads + 1
                        if reads == 8 then
                            reads = 0
                            WaitFrames(1)
                        end
                    end
                    if items ~= self.localItems or IsDestroyed(self.localList) then
                        return
                    end
                end
                self.readingAll = false
                self.localList:Arrange(true)
                self.localList:Paint()
                LOG('LAUNCHER: read ' .. table.getn(items) .. ' replays to sort them')
            end)
        end
        return self.infos[item.path] ~= nil
    end

    function view:Title(item)
        local info = self:Info(item)
        if info and info.title and info.title ~= '' then
            return info.title
        end
        return item.file
    end

    function view:MapText(item)
        local info = self:Info(item)
        return info and Widgets.MapTitle(info.map) or ''
    end

    function view:TeamsText(item)
        local info = self:Info(item)
        if not info then
            return ''
        end
        local found = info.uid and self.lookups and self.lookups[info.uid]
        local source = found or info
        local hidden = self:Hidden(item)
        local key = hidden and 'hiddenTeamsText' or 'teamsText'
        if not source[key] then
            source[key] = TeamsText(Teams(found and found.players or HeadPlayers(info)), hidden)
        end
        return source[key]
    end

    --- A FAF replay's game in the vault (ratings, results), asked once per game while signed in.
    function view:LookUp(uid)
        self.lookups = self.lookups or {}
        if not uid or uid == '' or self.lookups[uid] ~= nil or self.lookupJob then
            return
        end
        if not (rawget(_G, 'FafOnline_Status') and FafOnline_Status().signIn == 'signedin') then
            return
        end
        self.lookups[uid] = false
        self.lookupJob = FafLibrary_SearchReplays({ id = uid, pageSize = 1 })
        self.lookupFor = uid
    end

    --- A replay file's game time, read once per file (the whole file: only for the selected one).
    function view:GameLength(path)
        self.lengths = self.lengths or {}
        if self.lengths[path] == nil then
            self.lengths[path] = rawget(_G, 'FafLibrary_ReplayLength') and FafLibrary_ReplayLength(path) or false
        end
        return self.lengths[path]
    end

    function view:ScanLocal()
        local items, infos, lengths, lookups = {}, {}, {}, {}
        local selected = self.tab == 'local' and self.selected
        if selected then self.selected = nil end
        if Available() then
            for _, replay in FafLibrary_LocalReplays() do
                replay.key = replay.path
                local info = self.infos[replay.path]
                if info and info.fileTime == replay.time and info.fileSize == replay.size then
                    infos[replay.path] = info
                    if self.lengths then lengths[replay.path] = self.lengths[replay.path] end
                    if info.uid and self.lookups then lookups[info.uid] = self.lookups[info.uid] end
                end
                if selected and selected.path == replay.path then self.selected = replay end
                table.insert(items, replay)
            end
        end
        table.sort(items, function(a, b) return a.time > b.time end)
        self.localItems, self.infos, self.lengths, self.lookups = items, infos, lengths, lookups
        self.localFilter, self.readingAll = nil, false
        LOG('LAUNCHER: ' .. table.getn(items) .. ' replays on this computer')
    end

    --- Reuse the list itself so VirtualList can retain its sorted order across refreshes. Only the latest
    --- filter is kept. A map installed or removed in the vault can change its title without a rescan.
    function view:LocalRows(filter)
        if filter == '' then
            self.localFilter = nil
            return self.localItems
        end
        local cache = self.localFilter
        if cache and cache.filter == filter then
            local current = true
            for folder, title in cache.maps do
                if Widgets.MapTitle(folder) ~= title then
                    current = false
                    break
                end
            end
            if current then return cache.rows end
        end

        -- Search filenames immediately. Only use headers already read for a row or a sort.
        local rows, maps = {}, {}
        for _, item in self.localItems do
            local info = self.infos[item.path]
            local match = Contains(item.file, filter)
            if not match and info then
                match = Contains(info.title, filter) or Contains(info.map, filter)
                if not match and info.map then
                    local title = maps[info.map] or Widgets.MapTitle(info.map)
                    maps[info.map] = title
                    match = Contains(title, filter)
                end
                if not match then
                    for index = 1, table.getn(info.roster), 2 do
                        if Contains(info.roster[index], filter) then
                            match = true
                            break
                        end
                    end
                end
            end
            if match then table.insert(rows, item) end
        end
        self.localFilter = { filter = filter, rows = rows, maps = maps }
        return rows
    end

    function view:SetTab(key)
        self:CancelLive()
        self.tab = key
        self.selected = nil
        if key == 'live' then self.liveList.selectedKey = nil end
        self:PlaceSearch()
        if key == 'vault' then
            self:LoadFeaturedMods()
        end
        if key == 'vault' and not self.vaultSearched then
            self:SearchVault(1)
        end
        self:Refresh()
    end

    -- The vault's filters ------------------------------------------------------------------------------------------

    --- Every picker at its first choice, the filter fields empty, Exact name on.
    function view:ClearFilters()
        self.filters = {}
        for _, picker in kPickers do
            self.filters[picker.key] = picker.choices[1][1]
        end
        for _, entry in self.fieldRow do
            self.fields[entry[1]].edit:SetText('')
        end
        self.rankedMap:SetOn(false)
        self.exact:SetOn(true)
        self:PaintFilters()
    end

    --- The filters as they were last searched (the profile keeps them).
    function view:LoadFilters()
        self:ClearFilters()
        local saved = Prefs.GetFromCurrentProfile('scfa_replay_search')
        if type(saved) ~= 'table' then
            return
        end
        for _, picker in kPickers do
            for _, choice in self:Choices(picker) do
                if saved[picker.key] == choice[1] then
                    self.filters[picker.key] = choice[1]
                end
            end
        end
        if type(saved.mod) == 'string' then
            self.filters.mod = saved.mod -- one of FAF's own list, which arrives later
        end
        for _, entry in self.fieldRow do
            if type(saved[entry[1]]) == 'string' then
                self.fields[entry[1]].edit:SetText(saved[entry[1]])
            end
        end
        if type(saved.player) == 'string' then
            self.player.edit:SetText(saved.player)
        end
        self.exact:SetOn(saved.exact ~= false)
        self.rated:SetOn(saved.rated == true)
        self.rankedMap:SetOn(saved.rankedMap == true)
        self:PaintFilters()
    end

    function view:SaveFilters()
        local saved = { player = self.player.edit:GetText(), exact = self.exact.on,
            rated = self.rated.on, rankedMap = self.rankedMap.on }
        for _, picker in kPickers do
            saved[picker.key] = self.filters[picker.key]
        end
        for _, entry in self.fieldRow do
            saved[entry[1]] = self.fields[entry[1]].edit:GetText()
        end
        Prefs.SetToCurrentProfile('scfa_replay_search', saved)
    end

    --- A picker's choices: the mods' from FAF once they arrived.
    function view:Choices(picker)
        if picker.key == 'mod' and self.featuredMods then
            return self.featuredMods
        end
        return picker.choices
    end

    --- Each picker says what it has; Filters says how many filters are on besides the defaults.
    function view:PaintFilters()
        local count = 0
        for _, picker in kPickers do
            local label = tostring(self.filters[picker.key])
            for _, choice in self:Choices(picker) do
                if choice[1] == self.filters[picker.key] then
                    label = T(choice[2])
                end
            end
            self.pickers[picker.key]:SetLabel(T(picker.title) .. ': ' .. label)
            if self.filters[picker.key] ~= picker.choices[1][1] then
                count = count + 1
            end
        end
        for _, entry in self.fieldRow do
            if self.fields[entry[1]].edit:GetText() ~= '' then
                count = count + 1
            end
            self.fields[entry[1]]:Refresh()
        end
        if self.rankedMap.on then
            count = count + 1
        end
        if low then -- these two stand among them
            count = count + (self.rated.on and 1 or 0) + (self.exact.on and 0 or 1)
        end
        self.filterButton:SetLabel(count > 0 and T('Filters (%d)', count) or T('Filters'))
    end

    --- A pick or a tick: searched again at once in the vault.
    function view:FiltersChanged()
        self:PaintFilters()
        if self.tab == 'vault' then
            self:SearchVault(1)
        end
    end

    --- FAF's featured mods for the Mod picker, asked once (the Java client's list is FAF's too).
    function view:LoadFeaturedMods()
        if self.modsJob or self.featuredMods or not rawget(_G, 'FafLibrary_Api') then
            return
        end
        self.modsJob = FafLibrary_Api('/data/featuredMod', { filter = 'visible==true', sort = 'order',
            ['fields[featuredMod]'] = 'technicalName,displayName', ['page[size]'] = '100' }) or false
    end

    --- A number typed in a filter field; nil when it holds none.
    local function Number(field)
        return tonumber((string.gsub(field.edit:GetText(), '^%s*(.-)%s*$', '%1')))
    end

    --- What the vault is asked: the toolbar and the filters.
    function view:Query(number)
        local f = self.filters
        local query = { map = self.search.edit:GetText(), player = self.player.edit:GetText(),
            exact = self.exact.on and true or false, rated = self.rated.on and true or false,
            rankedMap = self.rankedMap.on and true or false, page = number, pageSize = kPageSize,
            title = self.fields.title.edit:GetText(), host = self.fields.host.edit:GetText(),
            mapAuthor = self.fields.mapAuthor.edit:GetText(), id = self.fields.id.edit:GetText(),
            minRating = Number(self.fields.minRating), maxRating = Number(self.fields.maxRating),
            minMinutes = Number(self.fields.minMinutes), maxMinutes = Number(self.fields.maxMinutes),
            mod = f.mod, leaderboard = f.leaderboard, faction = f.faction, victory = f.victory,
            minReview = f.review, days = f.days, sort = f.sort }
        if f.slots and f.slots ~= '' then
            local _, _, low, high = string.find(f.slots, '^(%d*)-(%d*)$')
            query.mapMinPlayers = tonumber(low or '')
            query.mapMaxPlayers = tonumber(high or '')
        end
        return query
    end

    function view:SearchVault(number)
        if number < 1 or (self.vaultPages > 0 and number > self.vaultPages) then
            return
        end
        if self.searchJob then
            self.searchAgain = number -- a pick while a search runs: searched once that one is in
            return
        end
        if not Available() then
            return
        end
        self.searchAgain = nil
        self.vaultSearched = true
        self:SaveFilters()
        self.searchServer = (launcher.lastStatus and launcher.lastStatus.server) or
            (rawget(_G, 'FafOnline_Server') and FafOnline_Server().name)
        self.searchJob = FafLibrary_SearchReplays(self:Query(number))
        self.searchPage = number
        self.status, self.statusColor = T('Searching FAF\'s replay vault...'), C.accent
        self:Refresh()
    end

    --- The selected vault replay into the launcher's replay folder; `andWatch`: watch it once it's there.
    function view:Download(andWatch)
        local item = self.selected
        if not item or self.tab ~= 'vault' or self.downloadJob then
            return
        end
        self.downloadJob = FafLibrary_DownloadReplay(item.id, item.title)
        self.downloadFor = item.id
        self.watchAfter = andWatch
        self.status, self.statusColor = T('Downloading the replay of %s...', item.title), C.accent
        self:Refresh()
    end

    function view:CancelLive()
        if self.liveRequest and self.liveRequest.streaming then
            FafOnline_LiveReplay('')
        end
        self.liveRequest, self.liveMessage, self.liveError = nil, nil, nil
    end

    function view:LiveReason(item)
        if launcher.hosted then return T('Leave your lobby before watching a live replay.') end
        if not rawget(_G, 'FafOnline_LiveReplay') then return T('Live playback requires an updated FAF-RE engine.') end
        if item.delay > 0 then return T('Available in %s after the five-minute delay.', Length(item.delay)) end
    end

    function view:Watch()
        local item = self.selected
        if not item then
            return
        end
        if self.tab == 'live' then
            if self.liveRequest then
                self:CancelLive()
                self:ShowDetails()
            elseif not self:LiveReason(item) and not self.downloadJob then
                launcher:WatchLiveReplay(item.key)
            end
            return
        end
        if self.tab == 'vault' then
            local path = self.downloaded and self.downloaded[item.id]
            if not path then
                self:Download(true)
                return
            end
            item = { path = path }
        end
        self:WatchPath(item.path)
    end

    --- Watches the replay file at `path`, with how it goes (its map, mods and game files) on this page's status line;
    --- also what the launcher runs when it comes back from the menu battle that a Watch ended.
    function view:WatchPath(path)
        local ok, why = launcher:WatchReplay(path, function(text, bad)
            -- How far the replay's own game files got (Launcher:WatchOnOwnFiles).
            self.status, self.statusColor = text, bad and C.bad or C.subtle
            self:Refresh()
        end)
        if not ok then
            self.status, self.statusColor = T("Can't watch it: %s", EngineSays(why)), C.bad
            self:Refresh()
        end
    end

    --- The answers of the searches and downloads under way.
    function view:Poll()
        if self.lookupJob then
            local job = FafLibrary_Job(self.lookupJob)
            if not job or job.state ~= 'working' then
                self.lookupJob = nil
                local found = job and job.state == 'done' and job.items and job.items[1]
                self.lookups[self.lookupFor] = found or false
                LOG('LAUNCHER: replay ' .. tostring(self.lookupFor) .. (found and ' found in the vault' or
                    ' not found in the vault'))
            end
        end
        if self.searchJob then
            local job = FafLibrary_Job(self.searchJob)
            if not job or job.state ~= 'working' then
                self.searchJob = nil
                if job and job.state == 'done' then
                    for _, item in job.items do
                        item.key = item.id
                        item.link = VaultReplayLink(item, self.searchServer)
                        item.when = LocalTime(item.startTime)
                        item.color = (not item.available) and C.subtle or nil
                    end
                    self.vaultItems = job.items
                    self.vaultPage = self.searchPage
                    self.vaultPages = job.totalPages or 0
                    self.vaultTotal = job.totalRecords or 0
                    self.vaultList:ResetScroll()
                    -- A name typed in part: whose games these are.
                    self.status, self.statusColor = EngineSays(job.message or ''), C.subtle
                    LOG('LAUNCHER: replay vault page ' .. self.vaultPage .. ' of ' .. self.vaultPages .. ', ' ..
                        table.getn(job.items) .. ' games' .. ((job.message or '') ~= '' and (': ' .. job.message) or ''))
                else
                    self.status = T('The search failed: %s', EngineSays(job and job.message or T('no answer')))
                    self.statusColor = C.bad
                    WARN('LAUNCHER: ' .. self.status)
                end
                if self.searchAgain then
                    self:SearchVault(self.searchAgain)
                end
            end
        end
        if self.modsJob then
            local job = FafLibrary_Job(self.modsJob)
            if not job or job.state ~= 'working' then
                self.modsJob = nil
                local mods = { { '', Mark('Any') } }
                for _, mod in (job and job.state == 'done' and job.data and job.data.data) or {} do
                    local attributes = mod.attributes or {}
                    if attributes.technicalName and attributes.technicalName ~= '' then
                        table.insert(mods, { attributes.technicalName, attributes.displayName or attributes.technicalName })
                    end
                end
                -- None (signed out, no answer): the built-in list, and asked again on the next search.
                self.featuredMods = table.getn(mods) > 1 and mods or nil
                self:PaintFilters()
            end
        end
        if self.downloadJob then
            local job = FafLibrary_Job(self.downloadJob)
            if job and job.state == 'working' then
                if job.total > 0 then
                    self.status = T('Downloading the replay... %d%%', math.floor(job.received * 100 / job.total))
                end
            else
                self.downloadJob = nil
                if job and job.state == 'done' then
                    self.downloaded = self.downloaded or {}
                    self.downloaded[self.downloadFor] = job.path
                    self.localItems = nil -- the local list shows it too
                    self.status, self.statusColor = T('Downloaded: %s', job.path), C.good
                    LOG('LAUNCHER: replay downloaded to ' .. job.path)
                    if self.watchAfter and self.selected and self.selected.id == self.downloadFor then
                        self:Watch()
                    end
                else
                    self.status = T('The download failed: %s', EngineSays(job and job.message or T('no answer')))
                    self.statusColor = C.bad
                    WARN('LAUNCHER: ' .. self.status)
                end
            end
        end
    end

    local function TeamName(team)
        if not team or team <= 1 then
            return T('No team')
        end
        return T('Team %d', team - 1)
    end

    function view:ShowDetails()
        local item = self.selected
        Theme.SetVisible(self.details, self:Listed())
        if not self:Listed() then
            return
        end
        local link = self.tab == 'vault' and item and item.link or nil
        if link ~= self.link then
            if linkTip then linkTip:Quiet() end
            self.link = link
            self.peek.Top:Set(TeamTop)
            teamArea.Top:Set(PlayersTop)
        end
        Theme.SetVisible(linkRow, self.link ~= nil)
        Theme.SetText(address, self.link or '')
        local live = self.tab == 'live'
        self.watch:SetLabel(live and (self.liveRequest and T('Cancel') or T('Watch live')) or T('Watch'))
        if not item then
            self.mapFrame:SetMap(nil)
            self.detailTitle:SetText(live and T('Pick a live game to see its players.') or T('Pick a replay to see its players.'), C.subtle)
            self.detailLines:SetText('')
            self:ShowTeams({}, '')
            self:PlacePeek(false)
            self.detailNote:SetText('')
            self.watch:SetEnabled(false)
            self.watch:SetBusy(false)
            Theme.SetVisible(self.download, false)
            return
        end
        local lines = {}
        local players = {}
        local teamNote = nil
        local map, title
        -- Game time (the replay's beats) against the time on the wall clock from start to end; a game that ran slower
        -- than real time (a slow machine, pauses) shows a longer wall time.
        local hidden = not live and self:Hidden(item)
        local function Times(game, wall)
            local parts = {}
            if hidden and ((game and game > 0) or (wall and wall > 0)) then
                table.insert(lines, T('Game time %s', kHiddenLength))
                return
            end
            if game and game > 0 then
                table.insert(parts, T('Game time %s', Length(game)))
            end
            if wall and wall > 0 then
                table.insert(parts, T('real time %s', Length(wall)))
            end
            if table.getn(parts) > 0 then
                table.insert(lines, table.concat(parts, '  -  '))
            end
        end
        if live then
            title, map, players = item.title, item.map, item.players
            table.insert(lines, Widgets.MapTitle(map))
            table.insert(lines, T('Host: %s', item.host))
            table.insert(lines, T('Featured mod: %s', item.featuredMod))
            if item.elapsed then table.insert(lines, T('Elapsed: %s', Elapsed(item.elapsed))) end
            if item.mods and item.mods[1] then
                local names = {}
                for _, mod in item.mods do table.insert(names, mod.name) end
                table.insert(lines, T('Mods: %s', table.concat(names, ', ')))
            end
        elseif self.tab == 'local' then
            local info = self:Info(item)
            title = self:Title(item)
            if info then
                map = info.map
                table.insert(lines, Widgets.MapTitle(info.map))
                if info.featuredMod and info.featuredMod ~= '' then
                    table.insert(lines, T('Featured mod: %s', info.featuredMod))
                end
                table.insert(lines, LocalTime(info.launchedAt ~= 0 and info.launchedAt or item.time))
                local wall = (info.gameEnd and info.launchedAt and info.gameEnd > info.launchedAt) and
                    (info.gameEnd - info.launchedAt) or nil
                Times(self:GameLength(item.path), wall)
                if table.getn(info.mods or {}) > 0 then
                    table.insert(lines, T('Mods: %s', table.concat(info.mods, ', ')))
                end
                players = nil
                if info.kind == 'faf' and info.uid and info.uid ~= '' then
                    self:LookUp(info.uid)
                    local found = self.lookups and self.lookups[info.uid]
                    if found then
                        players = found.players
                    elseif self.lookupJob and self.lookupFor == info.uid then
                        teamNote = T('Asking FAF for ratings and results...')
                    elseif found == false then
                        teamNote = T('FAF has no ratings for this game, or you aren\'t signed in.')
                    end
                end
                players = players or HeadPlayers(info)
            else
                table.insert(lines, T('Its head can\'t be read.'))
            end
            local source = kSourceNames[item.source] and T(kSourceNames[item.source]) or item.source
            table.insert(lines, source .. ' - ' .. item.file)
        else
            title = item.title
            map = item.map
            table.insert(lines, item.mapName)
            table.insert(lines, item.validity == 'VALID' and T('Featured mod: %s, rated', item.featuredMod) or
                T('Featured mod: %s', item.featuredMod))
            table.insert(lines, item.when)
            Times(item.seconds, item.wallSeconds)
            if item.reviews > 0 then
                table.insert(lines, T('Reviews: %.1f of 5 (%d)', item.reviewScore, item.reviews))
            end
            players = item.players
        end
        self.mapFrame:SetMap(map)
        self.detailTitle:SetText(title or '', C.text)
        self.detailLines:SetText(table.concat(lines, low and '  -  ' or '\n'), C.muted)

        local note = ''
        local canWatch = true
        -- This replay's download running: its button (Download, or Watch that waits for it) shows it working.
        local fetching = self.tab == 'vault' and self.downloadJob ~= nil and self.downloadFor == item.id
        self.download:SetBusy(fetching and not self.watchAfter)
        self.watch:SetBusy(fetching and self.watchAfter)
        if live then
            Theme.SetVisible(self.download, false)
            local reason = self:LiveReason(item)
            canWatch = not reason or self.liveRequest ~= nil
            note = self.liveMessage or reason or T('Live replays run five minutes behind the game.')
        elseif self.tab == 'vault' then
            Theme.SetVisible(self.download, true)
            local have = self.downloaded and self.downloaded[item.id]
            self.download:SetEnabled(item.available and not have and (not self.downloadJob or fetching))
            if not item.available then
                canWatch = false
                note = T('FAF has no replay of this game.')
            elseif have then
                note = T('Downloaded to %s', have)
            end
        else
            Theme.SetVisible(self.download, false)
        end
        self.watch:SetEnabled(canWatch and (not self.downloadJob or fetching))
        -- A low window has both notes under the players.
        self:PlacePeek(hidden)
        self:ShowTeams(Teams(players), teamNote or low and note ~= '' and note or nil, hidden)
        self.detailNote:SetText(low and '' or note, C.muted)
    end

    --- Whether the list and the details show: a low window's open filters take their place.
    function view:Listed()
        return not (low and self.tab == 'vault' and self.showFilters)
    end

    function view:Refresh()
        self:Poll()
        local vault = self.tab == 'vault'
        local live = self.tab == 'live'
        Theme.SetVisible(self.player, vault)
        Theme.SetVisible(self.exact, vault)
        Theme.SetVisible(self.rated, vault)
        Theme.SetVisible(self.filterButton, vault)
        Theme.SetVisible(self.filterArea, vault and self.showFilters)
        Theme.SetVisible(self.searchButton, vault)
        self.searchButton:SetBusy(self.searchJob ~= nil) -- the vault answers on a worker; the page stays usable
        self:PlaceList()
        if vault and self.showFilters then
            self:LoadFeaturedMods()
            for _, entry in self.fieldRow do
                self.fields[entry[1]]:Refresh() -- their hints show again otherwise, after the filters were hidden
            end
        end
        local listed = self:Listed()
        Theme.SetVisible(self.rescan, self.tab == 'local')
        Theme.SetVisible(self.resultsButton, listed and not live)
        self:PaintResults()
        Theme.SetVisible(self.localList, self.tab == 'local')
        Theme.SetVisible(self.vaultList, vault and listed)
        Theme.SetVisible(self.previous, vault and listed)
        Theme.SetVisible(self.next, vault and listed)
        Theme.SetVisible(self.pageText, vault and listed)
        Theme.SetVisible(self.footer, listed)
        if self.showFound then
            self.showFound:SetLabel(self.vaultTotal > 0 and N(self.vaultTotal, 'Show %d game', 'Show %d games') or
                T('Show the games'))
        end
        Theme.SetVisible(self.liveList, live)
        self.search:Refresh()
        if vault then
            self.player:Refresh() -- its hint shows again otherwise, over the local tab
        end

        local empty = ''
        local loading = false
        if live then
            local status = launcher.lastStatus or {}
            local filter = self.search.edit:GetText()
            local items = {}
            if not rawget(_G, 'FafOnline_Games') or status.signIn ~= 'signedin' then
                empty = T('Sign in to FAF to see live replays.')
            elseif status.lobbyPaused then
                empty = T('Disconnected from the FAF lobby. Press Reconnect to go back online.')
            elseif status.lobby ~= 'signedin' then
                empty = T('Waiting for the FAF lobby connection.')
            else
                items = LiveItems(FafOnline_Games(), filter)
                if not items[1] then
                    empty = filter ~= '' and T('No live game matches the search.') or T('No public games are running.')
                end
            end
            self.liveList:SetItems(items)
            self.selected = self.liveList:Selected()
            if not self.selected then
                self.liveList.selectedKey = nil
                self:CancelLive()
            end
        elseif not Available() then
            empty = T('This build of the game has no replay library.')
        elseif vault then
            if self.searchJob and table.getn(self.vaultItems) == 0 then
                empty, loading = T('Searching FAF\'s replay vault...'), true
            elseif table.getn(self.vaultItems) == 0 and self.vaultSearched and not self.searchJob then
                empty = T('No game matches.')
                for _, choice in kPeriods do
                    if self.filters.days ~= 0 and choice[1] == self.filters.days then
                        empty = T('No game in the period "%s" matches (Filters: Period).', T(choice[2]))
                    end
                end
            end
            self.vaultList:SetItems(self.vaultItems)
            self.selected = self.vaultList:Selected()
            Theme.SetText(self.pageText, self.vaultPages > 0 and
                T('Page %d of %d', self.vaultPage, self.vaultPages) or '')
            self.previous:SetEnabled(self.vaultPage > 1 and not self.searchJob)
            self.next:SetEnabled(self.vaultPage < self.vaultPages and not self.searchJob)
        else
            if not self.localItems then
                self:ScanLocal()
            end
            local filter = string.lower(self.search.edit:GetText())
            local shown = self:LocalRows(filter)
            if table.getn(shown) == 0 then
                empty = filter ~= '' and T('No replay matches the search.') or T('No replays on this computer yet.')
            end
            self.localList:SetItems(shown)
        end
        self.tabs:Set(self.tab, { ['local'] = self.localItems and table.getn(self.localItems) or nil,
            vault = vault and self.vaultTotal > 0 and self.vaultTotal or nil,
            live = live and table.getn(self.liveList.items) or nil })
        Theme.SetText(self.empty, listed and empty or '')
        Theme.SetVisible(self.loader, loading and listed)
        local feedback = vault and self.copyUntil and GetSystemTimeSeconds() < self.copyUntil
        Theme.SetText(self.footer, feedback and self.copyMessage or
            live and Theme.Clicks('Double-click a live game to watch. The countdown shows when viewing opens.') or
            self.status ~= '' and self.status or (vault and
            (Theme.Touch() and Theme.Clicks('Double-click a game to watch it.') or
                T('Double-click to watch. Right-click to copy the replay link.')) or
            Theme.Clicks('Double-click a replay to watch it.')))
        Theme.SetColor(self.footer, feedback and self.copyColor or live and C.subtle or self.statusColor)
        self:ShowDetails()
    end

    view:LoadFilters()
    return view
end
