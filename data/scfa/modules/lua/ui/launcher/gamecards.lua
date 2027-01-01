-- A game of FAF's lobby (or of our servers) as the launcher shows it: what its fields say, its tags, the details panel
-- and the card under the mouse. Shared by Custom games (launcher.lua) and Co-op (coop.lua).

local UIUtil = import('/lua/ui/uiutil.lua')
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Group = import('/lua/maui/group.lua').Group
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local T = Lang.T
EngineSays = Lang.EngineSays
local N = Lang.N
local Mark = Lang.Mark
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local C = Theme.Colors
local Scale = Theme.Scale
local LocalScenario = Widgets.LocalScenario
local MapTitle = Widgets.MapTitle
local MapPicture = Widgets.MapPicture

-- The featured mods a host can pick, as the Rust client offers them (FAForeverRustClient, HostGameModal.tsx).
FeaturedMods = {
    { id = 'faf', name = 'FAF', short = 'FAF', text = 'Standard game balance' },
    { id = 'fafbeta', name = 'FAF Beta', short = 'Beta', text = 'Upcoming balance changes' },
    { id = 'fafdevelop', name = 'FAF Develop', short = 'Develop', text = 'Bleeding-edge development' },
    { id = 'nomads', name = 'Nomads', short = 'Nomads', text = 'Adds the 5th Nomads faction' },
}

-- Featured mods with their own page, not picked in Host game.
local kOtherMods = { coop = Mark('Co-op'), tutorials = Mark('Tutorials') }

-- Reuse only the server snapshot. The list's order, selection, joinability and non-FAF
-- lobbies are local to each refresh. Older engines always return a fresh list.
function OpenGames(launcher)
    if launcher.lastStatus and launcher.lastStatus.lobbyPaused then
        launcher.openGames = nil
        return {}
    end
    local cache = launcher.openGames
    local games, revision = FafOnline_Games('open', cache and cache.revision)
    local now = GetSystemTimeSeconds()
    if games then
        launcher.openGames = revision and { games = games, revision = revision, at = now }
        return games
    end
    if not cache then return {} end
    local elapsed = math.max(0, math.floor(now - cache.at))
    if elapsed > 0 then
        cache.at = cache.at + elapsed
        for _, game in cache.games do
            if game.openSeconds then game.openSeconds = game.openSeconds + elapsed end
        end
    end
    return cache.games
end

function ModName(id)
    for _, mod in FeaturedMods do
        if mod.id == id then
            return mod.name
        end
    end
    return kOtherMods[id] and T(kOtherMods[id]) or id or ''
end

-- Whether the game can play on a featured mod: the one loaded, or one whose game files are on this computer (the game
-- goes to them first). Kept 10 s per mod, as the list asks for every game on each refresh.
local modFilesCache = {}
function ModFiles(id, status)
    if id == '' or id == status.loadedMod then
        return true
    end
    if not rawget(_G, 'FafOnline_FeaturedModFiles') then
        return false, T("this build can't switch featured mod")
    end
    local cached = modFilesCache[id]
    if not cached or GetSystemTimeSeconds() - cached.at > 10 then
        local ready, why = FafOnline_FeaturedModFiles(id)
        cached = { ready = ready, why = why, at = GetSystemTimeSeconds() }
        modFilesCache[id] = cached
    end
    return cached.ready, cached.why
end

function ForgetModFiles(id)
    if id then
        modFilesCache[id] = nil
    else
        modFilesCache = {}
    end
end

function IsAddonMod(id)
    return type(id) == 'string' and string.find(id, '^[a-z0-9_]+$') ~= nil and
        id ~= 'faf' and id ~= 'fafbeta' and id ~= 'fafdevelop'
end

--- Whether the game can get to the files of `id`: in place (switchmod.lua), or by a new start, which the Android app
--- can't do.
function CanReachMod(id)
    return import('/scfa/modules/lua/ui/launcher/switchmod.lua').Possible(id) or
        import('/scfa/modules/lua/ui/launcher/look.lua').Platform() ~= 'android'
end

local function IsFeaturedModId(id)
    if type(id) ~= 'string' then
        return false
    end
    return string.find(string.lower(id), '^[a-z0-9_]+$') ~= nil
end

--- Returns 'ready' when `id` can be downloaded alongside the loaded mod now, 'sign_in' when the player needs to
--- sign in to FAF first, or false otherwise.
function ModInstallStatus(id, status)
    if not rawget(_G, 'FafGameFiles_InstallMod') or not IsFeaturedModId(id) then
        return false
    end
    local mod = string.lower(id)
    if not CanReachMod(mod) then
        return false
    end
    local loaded = status and string.lower(status.loadedMod or '') or ''
    if loaded == '' or loaded == mod then
        return false
    end
    if status.signIn ~= 'signedin' then
        return 'sign_in'
    end
    return 'ready'
end

--- Whether the missing files of `id` are worth a download now (Launcher:InstallModAndRestart).
function CanInstallMod(id, status)
    return ModInstallStatus(id, status) == 'ready'
end

function ModShort(id)
    for _, mod in FeaturedMods do
        if mod.id == id then
            return mod.short
        end
    end
    return kOtherMods[id] and T(kOtherMods[id]) or id or ''
end

function RatingText(game)
    if not game.ratingMin and not game.ratingMax then
        return nil
    end
    local low = game.ratingMin and tostring(math.floor(game.ratingMin)) or 'any'
    local high = game.ratingMax and tostring(math.floor(game.ratingMax)) or 'any'
    return low .. ' - ' .. high
end

--- The same as words: "1000 - 1500", "1000+", "Under 1500" or "Any rating".
function RangeText(game)
    if game.ratingMin and game.ratingMax then
        return RatingText(game)
    elseif game.ratingMin then
        return math.floor(game.ratingMin) .. '+'
    elseif game.ratingMax then
        return T('Under %d', math.floor(game.ratingMax))
    end
    return T('Any rating')
end

--- The player's own rating for a game's kind of rating, or nil when FAF hasn't said. `me`: Widgets.PlayerFacts.
function MyRating(game, me)
    local kind = (game.ratingType or '') ~= '' and game.ratingType or 'global'
    local rating = me and me.ratings and me.ratings[kind]
    return rating and rating.rating or nil
end

--- Whether the player's rating is in the range a game asks for; true when either isn't known.
function Fits(game, me)
    local mine = MyRating(game, me)
    if not mine then
        return true
    end
    return mine >= (game.ratingMin or mine) and mine <= (game.ratingMax or mine)
end

--- A map's width in km, or nil when the map isn't on this computer (FAF's lobby doesn't say it).
function MapKm(map)
    local scenario = LocalScenario(map)
    return scenario and scenario.size and math.floor(scenario.size[1] / 51.2 + 0.5) or nil
end

--- A player's colour in a game's list: friends green, foes red, the player themself in the accent; nil for others.
function RelationColor(player, me)
    if me and me.login and me.login ~= '' and player.login == me.login then
        return C.accent
    end
    return player.friend and C.good or (player.foe and C.bad or nil)
end

--- A game's host for a player tag, with what the roster says of them.
function HostOf(game, me)
    for _, team in game.teams or {} do
        for _, player in team.players do
            if player.login == game.host then
                return { login = player.login, clan = player.clan, country = player.country,
                    color = RelationColor(player, me) }
            end
        end
    end
    return { login = game.host or '' }
end

--- Team "1" is FA's "no team" (free for all); "2" is the lobby's Team 1; FAF puts observers in "-1".
function IsObservers(team)
    return (tonumber(team) or 0) < 0
end

--- The seats taken: FAF's player count has the observers in it too.
function Seats(game)
    local seats = game.players
    for _, team in game.teams or {} do
        if IsObservers(team.team) then
            seats = seats - table.getn(team.players)
        end
    end
    return math.max(0, seats)
end

--- How many of this player's FAF friends are in the game, those who only watch too.
function FriendsIn(game)
    local count = 0
    for _, team in game.teams or {} do
        for _, player in team.players do
            if player.friend then
                count = count + 1
            end
        end
    end
    return count
end

function TeamName(team)
    local number = tonumber(team) or 0
    if number < 0 then
        return T('Observers')
    end
    if number <= 1 then
        return T('No team')
    end
    return T('Team %d', number - 1)
end

--- Each team's players with ratings, their sums and the game's average (nil without ratings). Observers come last and
--- have no part in a rating.
function TeamFigures(game)
    local teams = {}
    local sum, count = 0, 0
    for _, team in game.teams or {} do
        local entry = { team = team.team, players = team.players, total = 0, rated = 0 }
        for _, player in team.players do
            if player.rating and not IsObservers(team.team) then
                entry.total = entry.total + player.rating
                entry.rated = entry.rated + 1
                sum = sum + player.rating
                count = count + 1
            end
        end
        table.insert(teams, entry)
    end
    table.sort(teams, function(a, b)
        if IsObservers(a.team) ~= IsObservers(b.team) then
            return IsObservers(b.team)
        end
        return (tonumber(a.team) or 0) < (tonumber(b.team) or 0)
    end)
    return teams, count > 0 and math.floor(sum / count + 0.5) or nil
end

-- Abramowitz and Stegun 7.1.26: how likely a normally spread value is below x.
local function NormalBelow(x)
    local z = math.abs(x) / math.sqrt(2)
    local t = 1 / (1 + 0.3275911 * z)
    local tail = ((((1.061405429 * t - 1.453152027) * t + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t *
        math.exp(-z * z)
    return x < 0 and tail / 2 or 1 - tail / 2
end

--- Two rated teams (of TeamFigures): the first one's chance to win (0 to 1) and the game quality in percent, as FAF's
--- lobby works it out (/lua/ui/lobby/trueskill.lua, beta 250); nil unless FAF's lobby told us every player's rating.
function Balance(first, second, ratingType)
    local kind = (ratingType or '') ~= '' and ratingType or 'global'
    local lead, spread, count = 0, 0, 0
    for sign, team in { first, second } do
        for _, player in team.players do
            local ratings = Widgets.PlayerFacts(player.login).ratings
            local rating = ratings and ratings[kind]
            if not (rating and rating.mean and rating.deviation) then
                return nil
            end
            lead = lead + (sign == 1 and rating.mean or -rating.mean)
            spread = spread + rating.deviation * rating.deviation
            count = count + 1
        end
    end
    local all = count * 250 * 250 + spread
    return NormalBelow(lead / math.sqrt(all)),
        math.exp(-lead * lead / (2 * all)) * math.sqrt(count * 250 * 250 / all) * 100
end

--- The two teams every seated player is in, of TeamFigures' teams; nil with players in a third team or in none.
function TwoTeams(teams)
    local found = {}
    for _, team in teams do
        if not IsObservers(team.team) and table.getn(team.players) > 0 then
            if (tonumber(team.team) or 0) < 2 then
                return nil
            end
            table.insert(found, team)
        end
    end
    if table.getn(found) == 2 then
        return found[1], found[2]
    end
    return nil
end

--- A map's folder without its version ("x1ca_coop_001.v0030"), lower case.
local function MapBase(map)
    return (string.gsub(string.lower(map or ''), '%.v%d+$', ''))
end

-- FAF's co-op missions by map folder (MapBase), once the Co-op page read them.
local missions = {}
function SetMissions(list)
    missions = {}
    for _, mission in list do
        if mission.folder ~= '' then
            missions[MapBase(mission.folder)] = mission
        end
    end
end

--- The co-op mission a game's map is, or nil.
function MissionOf(map)
    return missions[MapBase(map)]
end

--- A game's map by name: its co-op mission's, else the map's on this computer, else its folder.
function MapName(map)
    local mission = MissionOf(map)
    local name = mission and mission.name or MapTitle(map)
    local _, _, ver, tail = string.find(name or '', '^neroxis_map_generator_([%d%.]+)_([%w]+)')
    if ver then
        return 'Neroxis ' .. ver .. ' (' .. string.sub(tail, 1, 6) .. ')'
    end
    -- Clean up raw map folder fallbacks (e.g. "water_gap.v0003" -> "Water Gap", "astro_crater_battles" -> "Astro Crater Battles").
    if not mission and type(name) == 'string' and
        (string.find(name, '^[^%s]+%.v%d+$') or (not string.find(name, '%s') and string.find(name, '_'))) then
        local clean = string.gsub(name, '%.v%d+$', '')
        clean = string.gsub(clean, '_', ' ')
        clean = string.gsub(clean, '(%a)([%w]*)', function(first, rest)
            return string.upper(first) .. rest
        end)
        return clean
    end
    return name
end

--- The game's sim mods by name, in order: { {name, uid, missing}, ... }; missing: not on this computer.
function SimMods(game)
    local list = {}
    local ok, installed = pcall(function() return import('/lua/mods.lua').AllMods() end)
    for _, mod in game.mods or {} do
        local name = (mod.name and mod.name ~= '') and mod.name or mod.uid
        table.insert(list, { name = name, uid = mod.uid, icon = ok and Widgets.ModIcon(installed[mod.uid]) or nil,
            missing = ok and installed[mod.uid] == nil })
    end
    table.sort(list, function(a, b) return string.lower(a.name) < string.lower(b.name) end)
    return list
end

--- "Mod A, Mod B", '' for none.
function SimModsText(game)
    local names = {}
    for _, mod in SimMods(game) do
        table.insert(names, mod.name)
    end
    return table.concat(names, ', ')
end

--- "45 s", "12 min", "2 h 05" for how long a lobby has been open; '' when FAF didn't say.
function OpenFor(game)
    local seconds = game.openSeconds
    if not seconds then
        return ''
    elseif seconds < 60 then
        return T('%d s', math.floor(seconds))
    elseif seconds < 3600 then
        return T('%d min', math.floor(seconds / 60))
    end
    return T('%d h %02d', math.floor(seconds / 3600), math.mod(math.floor(seconds / 60), 60))
end

--- The featured mod on whose files the game starts again to join `game`, or nil when it is on them already.
function StartsAgainOn(game, status)
    if not game or not status then
        return nil
    end
    local mod = game.source == 'server' and 'faf' or (game.featuredMod or '')
    local loaded = status.loadedMod or ''
    if mod == '' or mod == loaded then
        return nil
    end
    if game.source == 'server' and (loaded == '' or import('/scfa/modules/lua/ui/launcher/switchmod.lua').Possible(mod)) then
        return nil
    end
    return mod
end

--- Whether Join enters this game as an observer, as Observe does: an open FAF lobby, not co-op, whose player seats
--- are all taken (FAF's lobby seats a joiner as an observer when no slot is free).
function JoinAsObserver(game)
    return game.source == 'faf' and game.state == 'open' and game.featuredMod ~= 'coop'
        and (game.maxPlayers or 0) > 0 and Seats(game) >= game.maxPlayers
end

--- What has to happen first while a search for a match runs, or nil when none does: FAF's lobby lets a player who
--- searches join no game, and a new start of this one would end the search and the party.
function SearchFirst(status)
    if status.matchmaking == 'searching' or status.matchmaking == 'found' then
        return T('Stop the search for a match first, on the Matchmaking page.')
    end
    return nil
end

--- Why this build can't play a game right now, or nil. `asObserver`: the Observe button's join. A full co-op game
--- takes no one, as co-op needs a player slot; a game on our servers has no FAF lobby room to observe from.
function WhyNotJoinable(game, status, asObserver)
    if game.left then -- the match this player fell out of (returnmatch.lua)
        return game.left.stage == 'returning' and T('Returning to the game') or
            import('/scfa/modules/lua/ui/launcher/returnmatch.lua').RanOut(game.left) and T('The time to return has run out') or nil
    end
    if asObserver and game.source == 'server' then
        return T('Joining as an observer is for FAF lobby games.')
    end
    if game.source == 'server' then
        if game.joinable then
            return nil
        end
        return game.why ~= '' and EngineSays(game.why) or T("This game can't be joined from here.")
    end
    if game.state ~= 'open' then
        return T('The game has started.')
    end
    local first = SearchFirst(status)
    if first then
        return first
    end
    if status.loadedMod == '' then
        return T("This game was not started on FAF's game files (/init init_faf.lua).")
    end
    if game.featuredMod ~= '' and game.featuredMod ~= status.loadedMod then
        local ready, why = ModFiles(game.featuredMod, status)
        if not ready and not CanInstallMod(game.featuredMod, status) then
            return T('It runs %s: %s.', ModName(game.featuredMod), EngineSays(why))
        end
    end
    if game.featuredMod == 'coop' and not asObserver and Seats(game) >= game.maxPlayers and game.maxPlayers > 0 then
        return T('The game is full.')
    end
    return nil
end

-- ---------------------------------------------------------------------------------------------------------------
-- Pieces.

function StatBlock(parent, caption)
    local block = Group(parent)
    block:DisableHitTest()
    block.value = Theme.Text(block, '', 17, C.text, true)
    LayoutHelpers.AtLeftTopIn(block.value, block, 0, 0)
    block.caption = Theme.Caption(block, caption)
    LayoutHelpers.AtLeftTopIn(block.caption, block, 0, 21)
    LayoutHelpers.SetDimensions(block, 84, 34)
    return block
end

--- Tags that sit in a row, each after the last, inside the row's Left and Right; :SetTags({ {text, color}, ... }).
--- A tag that doesn't fit first steps its text down (10 to 8 points); if it still doesn't, it and the ones after it
--- are left out, and a "+N" tag at the end says how many.
function TagRow(parent, count)
    local row = Group(parent)
    row:DisableHitTest()
    LayoutHelpers.SetHeight(row, 18)
    row.tags = {}
    for i = 1, count do
        local tag = Theme.Tag(row, '', C.muted)
        LayoutHelpers.AtTopIn(tag, row, 0)
        if i == 1 then
            tag.Left:Set(row.Left)
        else
            local before = row.tags[i - 1]
            tag.Left:Set(function() return before.Right() + Scale(6) end)
        end
        row.tags[i] = tag
    end
    row.more = Theme.Tag(row, '', C.muted)
    LayoutHelpers.AtTopIn(row.more, row, 0)
    row.more.Left:Set(row.Left)
    row.SetTags = function(self, tags)
        local total = table.getn(tags)
        local gap = Scale(6)
        local right = self.Right()
        local x = self.Left()
        local shown = 0
        for i, tag in self.tags do
            local want = tags[i]
            local fits = false
            if want and shown == i - 1 then
                -- Room for this tag; when more come after it, also for the "+N" tag that would name them.
                local reserve = i < total and (Scale(36) + gap) or 0
                tag:SetTag(want[1], want[2], right - x - reserve)
                fits = x + tag.Width() + reserve <= right or (i == total and x + tag.Width() <= right)
            end
            Theme.SetVisible(tag, fits)
            if fits then
                shown = i
                x = x + tag.Width() + gap
            end
        end
        local left = total - shown
        Theme.SetVisible(self.more, left > 0)
        if left > 0 then
            self.more:SetTag('+' .. left, C.muted)
            local after = self.tags[shown]
            self.more.Left:Set(after and function() return after.Right() + gap end or self.Left)
        end
    end
    return row
end

--- The lobby's mark of a friend (room/roomview.lua) with how many of them a game has: :SetCount(n), hidden for 0. It
--- stands for people; a game that only the host's friends may join has the tag "Friends" (GameTags).
function FriendMark(parent, fill)
    local mark = Theme.Rect(parent, fill or C.clear)
    mark:DisableHitTest()
    LayoutHelpers.SetHeight(mark, 20)
    local icon = Theme.Icon(mark, 'userCheck', 16, C.good)
    LayoutHelpers.AtLeftIn(icon, mark, 5)
    LayoutHelpers.AtVerticalCenterIn(icon, mark)
    local count = Theme.Text(mark, '', 12, C.good, true)
    count.Left:Set(function() return icon.Right() + Scale(3) end)
    LayoutHelpers.AtVerticalCenterIn(count, mark)
    -- From its parts' widths, not their places, so it can stand at a right edge too.
    mark.Width:Set(function() return icon.Width() + count.Width() + Scale(13) end)
    mark.SetCount = function(self, friends)
        Theme.SetText(count, tostring(friends))
        Theme.SetVisible(self, friends > 0)
    end
    return mark
end

--- How many filters are on, as a small filled badge: :SetCount(n), hidden for 0.
function CountBadge(parent)
    local Look = import('/scfa/modules/lua/ui/launcher/look.lua')
    local badge = Theme.Panel(parent, C.accent, C.accent, 'chip')
    local count = Theme.Text(badge, '', 11, Look.Modern() and Look.OnAccent or C.page, true)
    LayoutHelpers.AtCenterIn(count, badge)
    LayoutHelpers.SetHeight(badge, 18)
    badge.Width:Set(function() return math.max(Scale(18), count.Width() + Scale(10)) end)
    badge.SetCount = function(self, number)
        Theme.SetText(count, tostring(number))
        Theme.SetVisible(self, number > 0)
    end
    badge:SetCount(0)
    return badge
end

--- The chips for how a game runs, each { key, label[, icon] }: :Set(key, counts) marks the chosen one and says how many
--- games each has.
function KindFilter(parent, kinds, onPick)
    local row = Theme.Panel(parent, C.field, C.line, 'chip')
    row:DisableHitTest()
    LayoutHelpers.SetHeight(row, 34)
    row.chips = {}
    for i, kind in kinds do
        local key, name = kind[1], kind[3]
        local before = row.chips[i - 1]
        local chip = Theme.Choice(row, T(kind[2]), 60, function() onPick(key) end)
        LayoutHelpers.SetHeight(chip, 30)
        chip.key, chip.label = key, kind[2]
        LayoutHelpers.AtTopIn(chip, row, 2)
        chip.Left:Set(before and function() return before.Right() + Scale(2) end or function() return row.Left() + Scale(2) end)
        local lead = 10
        if name then
            local icon = Theme.Icon(chip, name, 15, C.muted, 2)
            LayoutHelpers.AtLeftIn(icon, chip, 8)
            LayoutHelpers.AtVerticalCenterIn(icon, chip)
            local basePaint = chip.Paint
            chip.Paint = function(self, over)
                basePaint(self, over)
                if chip.selected then
                    chip:SetColors(Theme.WithAlpha(C.accent, 0.16), Theme.WithAlpha(C.accent, 0.55))
                    Theme.SetColor(chip.text, C.accent)
                else
                    chip:SetColors(over and Theme.WithAlpha(C.text, 0.06) or '00000000', '00000000')
                    Theme.SetColor(chip.text, over and C.text or C.muted)
                end
                icon:SetIcon(name, chip.text.shownColor or C.muted)
            end
            lead = 26
        else
            local basePaint = chip.Paint
            chip.Paint = function(self, over)
                basePaint(self, over)
                if chip.selected then
                    chip:SetColors(Theme.WithAlpha(C.accent, 0.16), Theme.WithAlpha(C.accent, 0.55))
                    Theme.SetColor(chip.text, C.accent)
                else
                    chip:SetColors(over and Theme.WithAlpha(C.text, 0.06) or '00000000', '00000000')
                    Theme.SetColor(chip.text, over and C.text or C.muted)
                end
            end
        end
        chip.text.Left:Set(function() return chip.Left() + Scale(lead) end)
        chip.Width:Set(function() return chip.text.Width() + Scale(lead + 8) end)
        row.chips[i] = chip
    end
    -- From the chips' widths, not their edges: the toolbar asks for it before it places the row.
    row.Width:Set(function()
        local width = Scale(4) + Scale(2) * (table.getn(row.chips) - 1)
        for _, chip in row.chips do
            width = width + chip.Width()
        end
        return width
    end)
    row.Set = function(self, chosen, counts)
        for _, chip in self.chips do
            Theme.SetText(chip.text, T(chip.label) .. '  ' .. (counts[chip.key] or 0))
            chip.selected = chip.key == chosen
            chip:Paint(false)
        end
    end
    return row
end

--- A dot for each seat (friends green, foes red, the player in the accent, open ones hollow), the count, and how many
--- watch: :SetGame(game, me). row.roomRight: the edge it may reach; many seats stand closer, and too many leave only
--- the count.
function SeatDots(parent)
    local row = Group(parent)
    row:DisableHitTest()
    LayoutHelpers.SetDimensions(row, 10, 16)
    row.dots = {}
    local count = Theme.Text(row, '', 13, C.text, true)
    LayoutHelpers.AtVerticalCenterIn(count, row)
    local eye = Theme.Icon(row, 'eye', 14, C.subtle)
    LayoutHelpers.AtVerticalCenterIn(eye, row)
    eye.Left:Set(function() return count.Right() + Scale(12) end)
    local watching = Theme.Text(row, '', 12, C.subtle, true)
    LayoutHelpers.AtVerticalCenterIn(watching, row)
    watching.Left:Set(function() return eye.Right() + Scale(4) end)
    row.count, row.watching = count, watching
    row.SetGame = function(self, game, me)
        local colors, watchers = {}, 0
        for _, team in game.teams or {} do
            if IsObservers(team.team) then
                watchers = watchers + table.getn(team.players)
            else
                for _, player in team.players do
                    table.insert(colors, RelationColor(player, me) or C.text)
                end
            end
        end
        local taken, seats = Seats(game), game.maxPlayers or 0
        Theme.SetText(count, taken .. ' / ' .. seats)
        Theme.SetColor(count, seats > 0 and taken >= seats and C.gold or C.text)
        Theme.SetText(watching, watchers > 0 and tostring(watchers) or '')
        Theme.SetVisible(eye, watchers > 0)
        local room = (self.roomRight and self.roomRight() or 1e6) - self.Left() - count.Width() - Scale(8) -
            (watchers > 0 and Scale(34) or 0)
        local pitch = seats > 0 and math.min(Scale(15), math.floor(room / seats)) or 0
        local shown = pitch >= Scale(7) and seats or 0
        local size = math.min(Scale(11), pitch - Scale(2))
        for i = 1, math.max(shown, table.getn(self.dots)) do
            local dot = self.dots[i]
            if not dot then
                dot = Theme.Dot(self, 11, C.text)
                LayoutHelpers.AtVerticalCenterIn(dot, self)
                self.dots[i] = dot
            end
            Theme.SetVisible(dot, i <= shown)
            if i <= shown then
                if i <= taken then
                    dot:SetDotColor(colors[i] or C.text)
                else
                    dot:SetDotColor('00000000', C.subtle)
                end
                local at = (i - 1) * pitch
                dot.Left:Set(function() return row.Left() + at end)
                dot.Width:Set(size)
                dot.Height:Set(size)
            end
        end
        local after = shown > 0 and shown * pitch + Scale(6) or 0
        count.Left:Set(function() return row.Left() + after end)
    end
    return row
end

--- The rating a game asks for, as a chip: red when the player's own is outside it and the host enforces it, amber when
--- it is only a wish. :SetGame(game, me).
function RangeChip(parent)
    local chip = Theme.Panel(parent, C.field, C.line, 'chip')
    LayoutHelpers.SetHeight(chip, 20)
    local icon = Theme.Icon(chip, 'trophy', 13, C.muted)
    LayoutHelpers.AtLeftIn(icon, chip, 7)
    LayoutHelpers.AtVerticalCenterIn(icon, chip)
    local text = Theme.Text(chip, '', 12, C.text, true)
    text.Left:Set(function() return icon.Right() + Scale(5) end)
    LayoutHelpers.AtVerticalCenterIn(text, chip)
    chip.text = text
    chip.Width:Set(function() return icon.Width() + text.Width() + Scale(7 + 5 + 9) end)
    chip.SetGame = function(self, game, me)
        local outside = not Fits(game, me) and (game.enforceRating and C.bad or C.warn) or nil
        Theme.SetText(text, RangeText(game))
        Theme.SetColor(text, outside or C.text)
        icon:SetIcon('trophy', outside or C.muted)
        self:SetColors(outside and Theme.WithAlpha(outside, 0.14) or C.field, outside or C.line)
    end
    return chip
end

--- How a game runs, as a chip: "P2P", or where our server that runs it is (Place). :SetGame(game);
--- chip.roomRight: the edge it may reach.
function KindChip(parent)
    local chip = Theme.Panel(parent, C.field, C.line, 'chip')
    LayoutHelpers.SetHeight(chip, 24)
    chip.icons = {}
    for _, name in { 'server', 'p2p' } do
        local icon = Theme.Icon(chip, name, 14, name == 'server' and C.accent or C.subtle, 2.2)
        LayoutHelpers.AtLeftIn(icon, chip, name == 'server' and 8 or 2)
        LayoutHelpers.AtVerticalCenterIn(icon, chip)
        chip.icons[name] = icon
    end
    local text = Theme.Cell(chip, 12, C.text, true)
    LayoutHelpers.AtLeftIn(text, chip, 28)
    text.Right:Set(function() return chip.Right() - Scale(8) end)
    LayoutHelpers.AtVerticalCenterIn(text, chip)
    chip.text = text
    chip.SetGame = function(self, game)
        local _, name = NetworkKind(game)
        for key, icon in self.icons do
            Theme.SetVisible(icon, key == name)
        end
        local server = game.source == 'server'
        local label = Place(game)
        local lead = server and 28 or 20
        local tail = server and 8 or 2
        LayoutHelpers.AtLeftIn(text, self, lead)
        text.Right:Set(function() return self.Right() - Scale(tail) end)
        Theme.SetText(text, label)
        Theme.SetColor(text, server and C.text or C.subtle)
        -- Only server games get a framed pill; P2P is the default for FAF and stays quiet so cards stay scannable.
        self:SetColors(server and Theme.WithAlpha(C.accent, 0.12) or C.clear,
            server and Theme.WithAlpha(C.accent, 0.55) or C.clear)
        local want = math.ceil(text:GetStringAdvance(label)) + 2 + Scale(lead + tail)
        self.Width:Set(math.max(Scale(40), math.min(want, self.roomRight and self.roomRight() - self.Left() or want)))
    end
    return chip
end

--- Whether a game's `host` names one of our servers; a client-server game a player hosts, or a room, names the player.
function OnNamedServer(game)
    return game.source == 'server' and not game.byPlayer and (game.host or '') ~= ''
end

--- Where a game runs, in a word: the server's name, the region of a client-server game a player made, or "P2P".
function Place(game)
    if OnNamedServer(game) then
        return game.host
    elseif game.source == 'server' and (game.region or '') ~= '' then
        return game.region
    end
    return (NetworkKind(game))
end

--- How a game runs: on our server (client-server) or between the players (P2P, every FAF game).
function NetworkKind(game)
    if game.source == 'server' then
        return 'SERVER', 'server', C.accent, T('Server game')
    end
    return 'P2P', 'p2p', C.subtle, T('P2P game')
end

--- `noRange`: without the rating it asks for, where a chip or a column says it.
--- `noPassword`: without the Password chip, where a lock icon already marks the map preview.
function GameTags(game, status, noRange, noPassword)
    local tags = {}
    if game.source ~= 'server' and game.featuredMod ~= '' and game.featuredMod ~= 'faf' then
        table.insert(tags, { ModShort(game.featuredMod), C.violet })
    end
    if game.state ~= 'open' then
        table.insert(tags, { T('Started'), C.subtle })
    end
    local range = RatingText(game)
    if range and not noRange then
        table.insert(tags, { range, game.enforceRating and C.warn or C.muted })
    end
    if game.simMods and game.simMods > 0 then
        table.insert(tags, { N(game.simMods, '%d sim mod', '%d sim mods'), C.warn })
    end
    if game.password and not noPassword then
        table.insert(tags, { T('Password'), C.bad })
    end
    if game.visibility == 'friends' then
        table.insert(tags, { T('Friends'), C.good })
    end
    return tags
end

-- ---------------------------------------------------------------------------------------------------------------
-- The selected game: its map, its teams with their share of the rating, and Join.

--- opts.onJoin: what Join does (default: the game chosen on Custom games); opts.hint: what it says with no game;
--- opts.joinHint: the other way to join; opts.showcase: a large map with the game's facts beside it, the players as a
--- table, and a row to click for each open seat (Custom games; a low window has no room for it).
function DetailsPanel(parent, launcher, opts)
    opts = opts or {}
    -- In a low window the title takes the caption's place, and the map is a small picture beside its line and the bar:
    -- the players get the room.
    local low = Theme.Low()
    local showcase = opts.showcase and not low
    local edge = low and 12 or 18
    local rowUnits = showcase and (Theme.Touch() and Theme.RowHeight() or 30) or 22
    local panel = Theme.Panel(parent, C.panel, C.lineStrong)
    if not low and not showcase then
        local caption = Theme.Caption(panel, T('Game details'), C.accent)
        LayoutHelpers.AtLeftTopIn(caption, panel, 18, 16)
    end
    local sourceTag = Theme.Tag(panel, 'FAF', C.subtle)
    LayoutHelpers.AtRightTopIn(sourceTag, panel, edge, low and 11 or 13)

    local content = Group(panel)
    LayoutHelpers.AtLeftTopIn(content, panel, edge, low and 11 or (showcase and 18 or 40))
    content.Right:Set(function() return panel.Right() - Scale(edge) end)
    content.Bottom:Set(function() return panel.Bottom() - Scale(low and 70 or 96) end)
    content:DisableHitTest()

    local title = Theme.Cell(content, low and 15 or 18, C.text, true)
    title.Left:Set(content.Left)
    title.Right:Set(low and function() return sourceTag.Left() - Scale(8) end or content.Right)
    LayoutHelpers.AtTopIn(title, content, 0)
    local meta = Theme.Cell(content, 12, C.muted)
    meta.Left:Set(content.Left)
    meta.Right:Set(content.Right)
    LayoutHelpers.AtTopIn(meta, content, low and 21 or 26)

    local frame = Theme.Panel(content, C.field, C.line)
    frame.Left:Set(content.Left)
    LayoutHelpers.AtTopIn(frame, content, low and 42 or 50)
    if low then
        LayoutHelpers.SetDimensions(frame, 50, 50)
    else
        frame.Right:Set(content.Right)
        -- A short panel keeps its room for the players and the mods.
        frame.Height:Set(function()
            local share = math.floor((content.Bottom() - content.Top()) * 0.25)
            return math.max(0, math.min(frame.Width(), Scale(150), share))
        end)
        frame.Width:Set(function() return frame.Right() - frame.Left() end)
    end
    MapPicture(frame)
    local mapLine = Theme.Cell(content, showcase and 17 or 12, showcase and C.text or C.muted, showcase)
    mapLine.Left:Set(low and function() return frame.Right() + Scale(10) end or content.Left)
    mapLine.Right:Set(content.Right)
    mapLine.Top:Set(low and function() return frame.Top() + Scale(3) end or function() return frame.Bottom() + Scale(6) end)

    -- The showcase: the map's name, size and the game's facts beside its picture, the title and its line under it.
    local mapFacts, factRows = nil, {}
    if showcase then
        frame.Width:Set(function()
            return math.floor(math.min(Scale(156), content.Width() * 0.34, (content.Bottom() - content.Top()) * 0.24))
        end)
        frame.Right:Set(function() return frame.Left() + frame.Width() end)
        frame.Height:Set(frame.Width)
        LayoutHelpers.AtTopIn(frame, content, 0)
        mapLine.Left:Set(function() return frame.Right() + Scale(16) end)
        mapLine.Top:Set(frame.Top)
        mapFacts = Theme.Cell(content, 12, C.muted)
        mapFacts.Left:Set(mapLine.Left)
        mapFacts.Right:Set(content.Right)
        mapFacts.Top:Set(function() return mapLine.Bottom() + Scale(2) end)
        for i = 1, 4 do
            local at = i
            local row = { name = Theme.Text(content, '', 12, C.muted), value = Theme.Cell(content, 13, C.text, true) }
            row.name.Left:Set(mapLine.Left)
            -- The last one ends at the picture's foot, the others stand evenly above it.
            row.name.Top:Set(function()
                local pitch = math.min(Scale(26), (frame.Bottom() - mapFacts.Bottom()) / 4)
                return math.floor(frame.Bottom() - (4 - at) * pitch - row.name.Height())
            end)
            row.value.Right:Set(content.Right)
            -- At the panel's right edge, cut where a long one would meet its name.
            row.SetValue = function(self, text)
                if self.shown ~= text then
                    self.shown = text
                    Theme.SetText(self.value, text)
                    local width = self.value:GetStringAdvance(text)
                    self.value.Left:Set(function()
                        return math.max(self.name.Right() + Scale(10), content.Right() - width - 1)
                    end)
                end
            end
            row:SetValue('')
            LayoutHelpers.AtVerticalCenterIn(row.value, row.name)
            factRows[i] = row
        end
        title.Top:Set(function() return frame.Bottom() + Scale(14) end)
        title.Right:Set(function() return sourceTag.Left() - Scale(8) end)
        sourceTag.Top:Set(function() return title.Top() + Scale(3) end)
        meta.Top:Set(function() return title.Bottom() + Scale(4) end)
    end

    -- The share of the rating each team brings, or TrueSkill win chance + game quality for two equal teams.
    local balanceCaption = Theme.Caption(content, T('Share of team rating'))
    balanceCaption.Left:Set(content.Left)
    local overBar = showcase and meta or mapLine
    balanceCaption.Top:Set(function() return overBar.Bottom() + Scale(14) end)
    local teamCount = Theme.Text(content, '', 11, C.subtle)
    teamCount.Right:Set(content.Right)
    teamCount.Top:Set(balanceCaption.Top)
    panel.qualityText = Theme.Text(content, '', 11, C.good, true)
    panel.qualityText.Left:Set(function()
        return content.Left() + math.floor((content.Width() - panel.qualityText.Width()) / 2)
    end)
    panel.qualityText.Top:Set(balanceCaption.Top)
    local bar = Group(content)
    bar:DisableHitTest()
    bar.Left:Set(showcase and content.Left or mapLine.Left)
    bar.Right:Set(content.Right)
    bar.Top:Set(low and function() return frame.Bottom() - bar.Height() end or
        function() return balanceCaption.Bottom() + Scale(6) end)
    bar.Height:Set(Scale(20))
    bar.Width:Set(function() return bar.Right() - bar.Left() end)
    local segments = {}
    for i = 1, 8 do
        local segment = Theme.Rect(bar, C.clear)
        segment:DisableHitTest()
        segment.Top:Set(bar.Top)
        segment.Bottom:Set(bar.Bottom)
        segment.Height:Set(function() return segment.Bottom() - segment.Top() end)
        segment.label = Theme.Text(bar, '', 11, C.page, true)
        LayoutHelpers.AtVerticalCenterIn(segment.label, segment)
        segment.label.Depth:Set(function() return segment.Depth() + 1 end)
        segments[i] = segment
    end

    -- The players, team by team, in rows of one height.
    local roster = Group(content)
    roster:DisableHitTest()
    roster.Left:Set(content.Left)
    roster.Right:Set(content.Right)
    -- The showcase's table has its titles over it.
    local heads = nil
    if showcase then
        heads = Group(content)
        heads:DisableHitTest()
        heads.Left:Set(content.Left)
        heads.Right:Set(content.Right)
        LayoutHelpers.SetHeight(heads, 18)
        for i, words in { T('Player'), T('Rating'), T('Games') } do
            local head = Theme.Text(heads, words, 12, C.subtle, true)
            LayoutHelpers.AtVerticalCenterIn(head, heads)
            if i == 1 then
                LayoutHelpers.AtLeftIn(head, heads, 10)
            else
                LayoutHelpers.AtRightIn(head, heads, i == 2 and 90 or 20)
            end
        end
    end
    -- Under the bar when it shows, else straight under the map's line; in a low window both are beside the map.
    local function PlaceRoster()
        if showcase then
            heads.Top:Set(function() return (panel.barShown and bar.Bottom() or meta.Bottom()) + Scale(12) end)
            roster.Top:Set(function() return panel.headsShown and heads.Bottom() + Scale(4) or heads.Top() end)
            return
        end
        roster.Top:Set(function()
            if low then
                return frame.Bottom() + Scale(8)
            end
            return (panel.barShown and bar.Bottom() or mapLine.Bottom()) + Scale(14)
        end)
    end
    PlaceRoster()
    roster.Bottom:Set(content.Bottom)
    local rosterRows = {}
    local rosterLines = {}
    --- The lines the panel shows now, each `{ left, right, seatTiles? }`, for the launcher's tests
    --- (/launcherservercardtest).
    panel.RosterLines = function(self)
        local out = {}
        for _, line in rosterLines do
            table.insert(out, { tostring(line[1]), tostring(line[2]), seatTiles = line.seatTiles })
        end
        return out
    end
    panel.RowAt = function(i) return rosterRows[i] end -- its controls, for tests
    roster:SetClip(true)
    local rosterContent = Widgets.ScrollContent(roster)
    local function RosterFit()
        return math.max(0, math.floor(roster.Height() / Scale(rowUnits)))
    end
    local function RosterExactFit()
        return math.max(1, roster.Height() / Scale(rowUnits))
    end
    local rowScroller = Widgets.RowScroller(roster, rosterContent, {
        exactShown = RosterExactFit,
        total = function() return table.getn(rosterLines) end,
        pitch = function() return Scale(rowUnits) end,
        paint = function(fromScroller) roster:Paint(fromScroller) end,
        wheelStep = 2.0,
    })
    function roster:Scrolled()
        return rowScroller:Scrolled()
    end
    function roster:ScrollToFloat(first)
        rowScroller:Jump(first)
    end
    function roster:ScrollWheel(event)
        rowScroller:Wheel(event)
    end
    Theme.WheelArea(roster, function(_, _, event)
        roster:ScrollWheel(event)
    end)

    local empty = Theme.Text(panel, opts.hint or T('Pick a game to see its players.'), 13, C.subtle)
    LayoutHelpers.AtCenterIn(empty, panel)

    local buttonsUp = low and 26 or (showcase and 18 or 40)
    local join = Theme.Button(panel, showcase and T('Join') or T('Join game'), function()
        if opts.onJoin then
            opts.onJoin()
        else
            launcher:JoinSelected()
        end
    end, 'primary', { height = low and 36 or 44 })
    join.Left:Set(function() return panel.Left() + Scale(edge) end)
    join.Width:Set(function() return join.Right() - join.Left() end)
    LayoutHelpers.AtBottomIn(join, panel, buttonsUp)
    -- Issue #753: into the lobby as an observer, a full one too (custom games only; co-op passes its own onJoin).
    local observe = nil
    local giveUp, about = nil, nil
    if not opts.onJoin then
        local iconOnly = false -- always show label beside the eye icon so its purpose is clear without hovering
        observe = Theme.Button(panel, iconOnly and '' or T('Observe'), function()
            launcher:JoinSelected(true)
        end, 'secondary', { height = low and 36 or 44, width = low and 104 or (iconOnly and 48 or 124),
            icon = not low and 'eye' or nil })
        if iconOnly then
            -- Without its word the button names itself in a tip, or says why it can't be pressed.
            local tip = Theme.Tip(panel, 240)
            local function Say(on)
                if on then
                    tip:Say(panel.whyNotObserve or T('Observe'), panel.whyNotObserve and C.warn or nil, observe)
                else
                    tip:Quiet()
                end
            end
            observe.onHover = Say
            observe.onDisabledHover = Say
        end
        observe.Right:Set(function() return panel.Right() - Scale(edge) end)
        LayoutHelpers.AtBottomIn(observe, panel, buttonsUp)
        join.Right:Set(function() return observe.Left() - Scale(8) end)
        -- For the match this player fell out of: the way to give the seat up, and what a return does.
        giveUp = Theme.Button(panel, T('Give up seat'), function()
            if launcher.leftMatch then
                import('/scfa/modules/lua/ui/launcher/returnmatch.lua').AskGiveUp(launcher, launcher.leftMatch)
            end
        end, 'secondary', { height = low and 36 or 44, width = low and 104 or 124 })
        giveUp.Right:Set(observe.Right)
        giveUp.Bottom:Set(observe.Bottom)
        Theme.SetVisible(giveUp, false)
        about = Theme.Paragraph(panel, 12, C.muted)
        about.Left:Set(content.Left)
        about.Right:Set(content.Right)
        about.maxLines = low and 4 or 5
        about.Bottom:Set(function() return content.Bottom() end)
        about.Top:Set(function() return about.Bottom() - about.Height() end)
    else
        join.Right:Set(function() return panel.Right() - Scale(edge) end)
    end
    panel.observe, panel.giveUp = observe, giveUp
    local note = Theme.Cell(panel, 12, C.subtle)
    note.Left:Set(join.Left)
    note.Right:Set(function() return panel.Right() - Scale(edge) end) -- as wide as both buttons
    if showcase then
        note.Bottom:Set(function() return join.Top() - Scale(8) end)
    else
        LayoutHelpers.AtBottomIn(note, panel, low and 7 or 16)
    end
    panel.join = join

    local function RosterRow(i)
        local row = rosterRows[i]
        if not row then
            row = Group(rosterContent)
            row:DisableHitTest()
            row.Left:Set(rosterContent.Left)
            row.Right:Set(function() return rosterContent.Right() - Scale(10) end) -- the scroll bar's
            row.Top:Set(function() return rosterContent.Top() + (i - 1) * Scale(rowUnits) end)
            row.Height:Set(Scale(rowUnits))
            row.Width:Set(function() return row.Right() - row.Left() end)
            row.start = row.Left
            if showcase then
                -- A player's or mod's row stands on its own ground; the open seats are tiles in one row without any.
                row.start = function() return row.Left() + Scale(row.indent or 0) end
                row.ground = Theme.Panel(row, C.field, C.line, 'row')
                row.ground.Left:Set(row.Left)
                row.ground.Right:Set(row.Right)
                row.ground.Width:Set(row.Width)
                LayoutHelpers.AtTopIn(row.ground, row, 2)
                row.ground.Height:Set(Scale(rowUnits - 4))
                row.ground.Depth:Set(function() return row.Depth() + 0.2 end)
                row.games = Theme.Text(row, '', 12, C.muted)
                LayoutHelpers.AtRightIn(row.games, row, 10)
                LayoutHelpers.AtVerticalCenterIn(row.games, row)
                row.EnsureSeatBar = function(self)
                    if self.seatBar then
                        return self.seatBar
                    end
                    local bar = Group(self)
                    bar:DisableHitTest()
                    bar.Left:Set(self.Left)
                    bar.Right:Set(self.Right)
                    bar.Top:Set(self.Top)
                    bar.Bottom:Set(self.Bottom)
                    bar.Width:Set(self.Width)
                    bar.Height:Set(self.Height)
                    bar.Depth:Set(function() return self.Depth() + 1 end)
                    bar.tiles = {}
                    bar.more = Theme.Text(bar, '', 11, C.subtle, true)
                    LayoutHelpers.AtVerticalCenterIn(bar.more, bar)
                    self.seatBar = bar
                    return bar
                end
                row.PaintSeatBar = function(self, open)
                    local bar = self:EnsureSeatBar()
                    local tileW, tileH, gap = 28, 22, 6
                    local pitch = Scale(tileW + gap)
                    local avail = math.max(Scale(tileW), self.Width() - Scale(4))
                    local maxFit = math.max(1, math.floor((avail + Scale(gap)) / pitch))
                    local overflow = open > maxFit
                    local shown = overflow and math.max(1, maxFit - 1) or open
                    local leftOver = open - shown
                    for t = 1, math.max(shown, table.getn(bar.tiles)) do
                        local tile = bar.tiles[t]
                        if not tile and t <= shown then
                            local idx = t
                            tile = Theme.Panel(bar, C.clear, Theme.WithAlpha(C.lineStrong, 0.55), 'box')
                            tile:DisableHitTest()
                            LayoutHelpers.SetDimensions(tile, tileW, tileH)
                            tile.Left:Set(function() return bar.Left() + (idx - 1) * Scale(tileW + gap) end)
                            LayoutHelpers.AtVerticalCenterIn(tile, bar)
                            tile.icon = Theme.Icon(tile, 'plus', 11, C.subtle, 2)
                            LayoutHelpers.AtCenterIn(tile.icon, tile)
                            bar.tiles[t] = tile
                        end
                        if tile then
                            Theme.SetVisible(tile, t <= shown)
                        end
                    end
                    Theme.SetVisible(bar.more, leftOver > 0)
                    if leftOver > 0 then
                        Theme.SetText(bar.more, '+' .. leftOver)
                        bar.more.Left:Set(function() return bar.Left() + shown * Scale(tileW + gap) + Scale(4) end)
                    end
                end
            end
            row.left = Theme.Cell(row, 13, C.text)
            row.thumbnail = Widgets.Thumbnail(row, 18, row.start)
            row.left.Left:Set(row.start)
            row.afterIcon = function() return row.thumbnail.Right() + Scale(4) end
            row.left.Right:Set(function() return row.Right() - Scale(70) end)
            LayoutHelpers.AtVerticalCenterIn(row.left, row)
            row.right = Theme.Text(row, '', 12, C.muted)
            row.right.Right:Set(function() return row.Right() - Scale(row.rightRoom or 0) end)
            LayoutHelpers.AtVerticalCenterIn(row.right, row)
            -- A player's line: the kit's player tag (flag, [clan], name) in place of the plain text.
            row.player = Widgets.PlayerTag(row, 13, function(login) launcher:ShowProfile(login) end)
            row.player.Left:Set(row.start)
            row.player.roomRight = function() return row.Right() - Scale(showcase and 130 or 70) end -- the rating's place
            LayoutHelpers.AtVerticalCenterIn(row.player, row)
            rosterRows[i] = row
        end
        return row
    end

    -- Parts of ShowGame: one function may use no more than 32 locals of the functions around it (Lua 5.0).

    --- For the match this player fell out of (`left`), or for any other game (false).
    local function ShowLeft(left)
        panel.leftShown = left and true or false
        Theme.SetVisible(giveUp, panel.leftShown)
        Theme.SetVisible(observe, not panel.leftShown)
        local beside = left and giveUp or observe
        join.Right:Set(function() return beside.Left() - Scale(8) end)
        join:SetLabel(left and T('Return') or T('Join game'))
        about:SetText(left and import('/scfa/modules/lua/ui/launcher/returnmatch.lua').About(left) or '')
        roster.Bottom:Set(function() return content.Bottom() - (left and about.Height() + Scale(10) or 0) end)
    end

    local function ShowMap(map)
        frame:SetMap(map)
        local scenario = LocalScenario(map)
        local mapText = MapName(map)
        if showcase then
            Theme.SetText(mapFacts, scenario and scenario.size and T('%d x %d km',
                math.floor(scenario.size[1] / 51.2 + 0.5), math.floor(scenario.size[2] / 51.2 + 0.5)) or
                (not scenario and T('not on this computer') or ''))
            Theme.SetColor(mapFacts, (not scenario) and C.warn or C.muted)
        elseif scenario and scenario.size then
            mapText = mapText .. T('  -  %d x %d km', math.floor(scenario.size[1] / 51.2 + 0.5),
                math.floor(scenario.size[2] / 51.2 + 0.5))
        elseif not scenario then
            mapText = mapText .. '  -  ' .. T('not on this computer')
        end
        Theme.SetText(mapLine, mapText)
    end

    --- The teams' shares of `total`, or TrueSkill win chance + game quality when two equal rated teams play.
    local function ShowBar(rated, total, chance, quality)
        local showBar = table.getn(rated) >= 2
        Theme.SetVisible(balanceCaption, showBar and not low)
        Theme.SetVisible(teamCount, showBar and not low)
        Theme.SetVisible(panel.qualityText, showBar and not low and chance ~= nil)
        Theme.SetVisible(bar, showBar)
        if showBar then
            if chance then
                local firstPct = math.floor(chance * 100 + 0.5)
                local c1 = Theme.TeamColors[math.mod((tonumber(rated[1].team) or 2) - 2, 8) + 1]
                local c2 = Theme.TeamColors[math.mod((tonumber(rated[2].team) or 2) - 2, 8) + 1]
                Theme.SetText(balanceCaption, T('%s: %d%%', TeamName(rated[1].team), firstPct))
                Theme.SetColor(balanceCaption, c1)
                Theme.SetText(teamCount, T('%s: %d%%', TeamName(rated[2].team), 100 - firstPct))
                Theme.SetColor(teamCount, c2)
                local q = math.floor((quality or 0) + 0.5)
                Theme.SetText(panel.qualityText, T('Quality %d%%', q))
                Theme.SetColor(panel.qualityText, q >= 80 and C.good or (q >= 60 and C.gold or C.bad))
                bar.Height:Set(Scale(10))
            else
                Theme.SetText(balanceCaption, Theme.Upper(T('Share of team rating')))
                Theme.SetColor(balanceCaption, C.subtle)
                Theme.SetText(teamCount, N(table.getn(rated), '%d team', '%d teams'))
                Theme.SetColor(teamCount, C.subtle)
                bar.Height:Set(Scale(20))
            end
            local x = 0
            local width = bar.Width()
            for i, loopSegment in segments do
                -- Lua 5.0 keeps one loop variable for every pass: the closures below need their own copy.
                local segment = loopSegment
                local team = rated[i]
                Theme.SetVisible(segment, team ~= nil)
                Theme.SetVisible(segment.label, team ~= nil and not chance)
                if team then
                    local share = chance and (i == 1 and chance or 1 - chance) or (team.total / total)
                    local from, to = x, (i == table.getn(rated)) and width or math.floor(x + width * share)
                    segment.Left:Set(function() return bar.Left() + from end)
                    segment.Right:Set(function() return bar.Left() + to - (team ~= rated[table.getn(rated)] and Scale(2) or 0) end)
                    segment.Width:Set(function() return segment.Right() - segment.Left() end)
                    local color = Theme.TeamColors[math.mod((tonumber(team.team) or 2) - 2, 8) + 1]
                    segment:SetSolidColor(color)
                    Theme.SetText(segment.label, chance and '' or string.format('%d%%', math.floor(share * 100 + 0.5)))
                    segment.label.Left:Set(function() return segment.Left() + Scale(6) end)
                    x = to
                end
            end
        end
    end

    --- Not Show: that is the control's own, which SetVisible calls.
    panel.ShowGame = function(self, game, status, gone)
        local hasGame = game ~= nil
        local left = hasGame and game.left or false
        if about and self.leftShown ~= (left and true or false) then
            ShowLeft(left)
        end
        Theme.SetVisible(content, hasGame)
        Theme.SetVisible(sourceTag, hasGame)
        Theme.SetVisible(empty, not hasGame)
        self.whyNotObserve = nil
        if not hasGame then
            join:SetEnabled(false)
            if showcase then
                join:SetLabel(T('Join'))
            end
            if observe then
                observe:SetEnabled(false)
            end
            -- `gone`: why the game that was chosen isn't there any more.
            Theme.SetText(empty, gone or opts.hint or T('Pick a game to see its players.'))
            Theme.SetText(note, Theme.Clicks('Double-click a game to join it directly.'))
            Theme.SetColor(note, C.subtle)
            return
        end
        local _, _, kindColor, kindName = NetworkKind(game)
        sourceTag:SetTag(kindName, kindColor)
        Theme.SetText(title, game.title)
        local metaText
        if left then
            metaText = T('Your game is still running')
        elseif game.source == 'server' and game.byPlayer then
            metaText = game.state == 'open' and T('hosted by %s', game.host or '') or T('Started')
        elseif game.source == 'server' then
            metaText = game.state == 'open' and T('Waiting for players on %s', game.host or '') or
                T('In game on %s', game.host or '')
        else
            metaText = T('%s - hosted by %s', ModName(game.featuredMod), game.host or '')
            if RatingText(game) then
                metaText = T('%s - rating %s', metaText, RatingText(game))
            end
        end
        local why = WhyNotJoinable(game, status)
        local busy = status.match == 'preparing' or (status.match == 'running' and not launcher.hosted)
        local server = game.source == 'server'
        if showcase and not server and not left then
            local parts = { game.ratingMin == nil and game.ratingMax == nil and T('Any rating') or
                T('Rating %s', RangeText(game)) }
            if game.state ~= 'open' then
                table.insert(parts, T('Started'))
            elseif OpenFor(game) ~= '' then
                table.insert(parts, T('open for %s', OpenFor(game)))
            end
            for _, tag in GameTags(game, status, true) do
                if tag[1] == T('Password') or tag[1] == T('Friends') then
                    table.insert(parts, tag[1])
                end
            end
            metaText = table.concat(parts, '  -  ')
        end
        Theme.SetText(meta, metaText)
        if showcase then
            join:SetLabel(left and T('Return') or server and T('Take a seat') or T('Join'))
            local facts = { { T('Players'), Seats(game) .. ' / ' .. (game.maxPlayers or 0) },
                { OnNamedServer(game) and T('Server') or T('Host'), game.host or '' },
                { T('Featured mod'), ModName((game.featuredMod or '') ~= '' and game.featuredMod or 'faf') },
                { T('Sim mods'), (game.simMods or 0) > 0 and tostring(game.simMods) or T('None') } }
            if server and (game.region or '') ~= '' then -- our servers run no sim mods
                facts[4] = { T('Region'), game.region }
            end
            if left then
                facts = import('/scfa/modules/lua/ui/launcher/returnmatch.lua').Facts(left)
            end
            for i, row in factRows do
                Theme.SetText(row.name, facts[i][1])
                row:SetValue(facts[i][2])
            end
        end
        ShowMap(game.map)

        local teams = TeamFigures(game)
        local rated = {}
        local total = 0
        for _, team in teams do
            if team.total > 0 and (tonumber(team.team) or 0) > 1 then
                table.insert(rated, team)
                total = total + team.total
            end
        end
        local showBar = table.getn(rated) >= 2
        local chance, quality = nil, nil
        local first, second = TwoTeams(teams)
        if first and table.getn(rated) == 2 and table.getn(first.players) == table.getn(second.players) then
            chance, quality = Balance(first, second, game.ratingType)
        end
        local showHeads = game.source ~= 'server' and not left -- our servers don't tell who sits where
        if panel.barShown ~= showBar or panel.headsShown ~= showHeads then
            panel.barShown, panel.headsShown = showBar, showHeads
            PlaceRoster()
        end
        if heads then
            Theme.SetVisible(heads, showHeads)
        end
        ShowBar(rated, total, chance, quality)

        -- Rows: a header per team, then its players; open seats at the end. FAF doesn't say which team an open seat is
        -- in, so the showcase has them under a title of their own.
        local lines = {}
        local function AddOpenSeats(into, open)
            if showcase and open > 0 and game.state == 'open' then
                table.insert(into, { Theme.Upper(N(open, '%d open slot', '%d open slots')), '', C.subtle, true })
                table.insert(into, { '', '', C.subtle, true, seatTiles = open })
            end
        end
        if left then
            lines = import('/scfa/modules/lua/ui/launcher/returnmatch.lua').DetailLines(left, showcase)
        elseif game.source == 'server' then
            table.insert(lines, { T('Seats taken'), T('%d of %d', game.players, game.maxPlayers), C.text })
            -- The download each player needs (the server's MatchRules.MinConnectionKBps), so a player can tell
            -- before joining whether their connection will keep up.
            if (game.minConnectionKBps or 0) > 0 then
                table.insert(lines, { T('Connection needed'),
                    T('%.1f Mbit/s down', game.minConnectionKBps * 8 / 1000), C.text })
            end
            if not showcase then -- it is among the facts beside the map
                if OnNamedServer(game) then
                    table.insert(lines, { T('Server'), game.host, C.muted })
                end
                if (game.region or '') ~= '' then
                    table.insert(lines, { T('Region'), game.region, C.muted })
                end
            end
            AddOpenSeats(lines, game.joinable and math.max(0, (game.maxPlayers or 0) - (game.players or 0)) or 0)
        else
            for _, team in teams do
                local number = tonumber(team.team) or 0
                local color = number > 1 and Theme.TeamColors[math.mod(number - 2, 8) + 1] or C.muted
                local average = team.rated > 0 and math.floor(team.total / team.rated + 0.5) or nil
                table.insert(lines, { Theme.Upper(TeamName(team.team)),
                    average and T('avg %d  total %d', average, math.floor(team.total + 0.5)) or '', color, true })
                for _, player in team.players do
                    local games = player.games and tostring(math.floor(player.games)) or '-'
                    table.insert(lines, { player.login .. (player.clan and player.clan ~= '' and (' [' .. player.clan .. ']') or ''),
                        player.rating and tostring(math.floor(player.rating + 0.5)) or '-', C.text,
                        icon = player.friend and Theme.IconTexture('userCheck', 18, C.good) or nil, games = games,
                        player = { login = player.login, clan = player.clan or '', country = player.country,
                            color = RelationColor(player, launcher.me) } })
                end
            end
            local open = math.max(0, game.maxPlayers - Seats(game))
            if open > 0 and not showcase then
                table.insert(lines, { N(open, '%d open slot', '%d open slots'), '', C.subtle })
            end
            AddOpenSeats(lines, open)
            local mods = SimMods(game)
            if table.getn(mods) > 0 then
                local missing = 0
                for _, mod in mods do
                    if mod.missing then
                        missing = missing + 1
                    end
                end
                local modSummary = missing > 0 and
                    (tostring(table.getn(mods)) .. '  -  ' .. T('%d not on this computer', missing)) or
                    tostring(table.getn(mods))
                table.insert(lines, { Theme.Upper(T('Sim mods')), modSummary, C.warn, true })
                for _, mod in mods do
                    local fallbackIcon = Theme.IconTexture('mods', 16, mod.missing and C.warn or C.muted)
                    table.insert(lines, { mod.name, mod.missing and T('not installed') or '', mod.missing and C.warn or C.text,
                        icon = mod.icon or fallbackIcon, indentIcon = true })
                end
            end
        end
        if self.rosterKey ~= game.key then
            self.rosterKey = game.key
            roster.top = 1
            roster.paintedTop = nil
            if rowScroller.SyncTo then
                rowScroller:SyncTo(1)
            end
        end
        rosterLines = lines
        roster:Paint()

        join:SetEnabled(why == nil and not busy)
        local whyNotObserve = observe and WhyNotJoinable(game, status, true)
        if observe then
            self.whyNotObserve = whyNotObserve or nil
            observe:SetEnabled(whyNotObserve == nil and not busy)
        end
        -- A full game still takes an observer: the note says so in place of "full".
        local hint = observe and not why and not busy and JoinAsObserver(game) and T('Full: Join as an observer.')
        local mine = MyRating(game, launcher.me)
        local outside = showcase and not left and not why and not Fits(game, launcher.me)
        local restartsOn = not left and not why and not busy and StartsAgainOn(game, status) or nil
        if outside then
            hint = T("Your rating %d is outside this game's %s.", math.floor(mine), RangeText(game))
        elseif restartsOn then
            hint = T("Joining starts the game again on %s's files.", ModName(restartsOn))
        elseif showcase and not hint and not why and not busy and game.password then
            hint = T('Private game: Join asks for its password.')
        end
        Theme.SetText(note, hint or why or (busy and T('A game is starting.') or opts.joinHint or ''))
        Theme.SetColor(note, (why or outside) and C.warn or (restartsOn and C.accent or C.subtle))
        if left and not why then
            local text, color = import('/scfa/modules/lua/ui/launcher/returnmatch.lua').SeatText(left)
            Theme.SetText(note, text)
            Theme.SetColor(note, color)
        end
    end

    function roster:Paint(fromScroller)
        rowScroller:SyncPaint(fromScroller)
        -- Avoid painting a half-clipped button at rest; include extra rows only while scrolled.
        local slotCount = math.max(1, RosterFit() + ((rowScroller.Scrolled and rowScroller:Scrolled()) and 2 or 0))
        for i = 1, math.max(slotCount, table.getn(rosterRows)) do
            local line = rosterLines[self.top + i - 1]
            if i <= slotCount then
                local row = RosterRow(i)
                Theme.SetVisible(row, line ~= nil)
                if line then
                    if showcase then
                        local plain = line[4] -- a team's title: no ground, at the row's edge
                        local indent = plain and 0 or 10
                        local rightRoom = plain and 0 or (line.player and 90 or 10)
                        if row.indent ~= indent or row.rightRoom ~= rightRoom then
                            row.indent, row.rightRoom = indent, rightRoom
                            local this = row
                            row.thumbnail.Left:Set(row.start)
                            row.left.Left:Set((line.icon or line.indentIcon) and row.afterIcon or row.start)
                            row.player.Left:Set((line.icon or line.indentIcon) and row.afterIcon or row.start)
                            row.right.Right:Set(function() return this.Right() - Scale(this.rightRoom) end)
                            row.rightText = nil
                        end
                        Theme.SetVisible(row.ground, not plain)
                        Theme.SetText(row.games, line.games or '')
                        if line.seatTiles then
                            row:PaintSeatBar(line.seatTiles)
                            Theme.SetVisible(row.seatBar, true)
                        elseif row.seatBar then
                            Theme.SetVisible(row.seatBar, false)
                        end
                    end
                    -- The name gives way to what's on the right ("not installed").
                    if row.rightText ~= line[2] then
                        row.rightText = line[2]
                        local this = row
                        row.left.Right:Set(function()
                            return this.Right() - math.max(Scale(70), this.right.Width() + Scale(8 + (this.rightRoom or 0)))
                        end)
                    end
                    local wantIcon = line.icon or line.indentIcon
                    if row.indentIcon ~= (wantIcon and true or false) or row.thumbnail.path ~= line.icon then
                        row.indentIcon = wantIcon and true or false
                        row.left.Left:Set(wantIcon and row.afterIcon or row.start)
                        row.player.Left:Set(wantIcon and row.afterIcon or row.start)
                    end
                    row.thumbnail:ShowPath(line.icon)
                    Theme.SetText(row.left, line.player and '' or line[1])
                    Theme.SetColor(row.left, line[3])
                    if line.player then
                        row.player:Set(line.player)
                    end
                    Theme.SetVisible(row.player, line.player ~= nil)
                    Theme.SetText(row.right, line[2])
                    Theme.SetColor(row.right, line[4] and line[3] or C.muted)
                end
            elseif rosterRows[i] then
                Theme.SetVisible(rosterRows[i], false)
            end
        end
        self.mark:Update()
    end
    roster.mark = Widgets.ScrollMark(roster, roster)
    panel.roster = roster -- for the test walk
    return panel
end

-- ---------------------------------------------------------------------------------------------------------------
-- The game under the mouse, after a short pause: the share of the rating each team brings and the teams side by side,
-- each player with flag and rating, the open slots and the sim mods by name (FAF games; our servers' lobbies have no
-- rated roster here).

local kHoverDelay = 0.55
local kHoverRow = 22
local kHoverMods = 6 -- mods named on the card; the rest are counted

--- A country's flag as FAF ships them (/countries/<code>.dds, lower case), or nil.
local function FlagFile(country)
    if country and country ~= '' then
        local path = UIUtil.UIFile('/countries/' .. string.lower(country) .. '.dds')
        if DiskGetFileInfo(path) then
            return path
        end
    end
    return nil
end

local function TeamColor(team)
    local number = tonumber(team) or 0
    return number > 1 and Theme.TeamColors[math.mod(number - 2, 8) + 1] or C.muted
end

--- clicks(game), optional: what a click on the game does, for the card's last line; nil for none.
--- bounds, optional: control the card must stay inside (e.g. the game grid, never overlapping the details panel).
function HoverCard(parent, launcher, clicks, bounds)
    -- Opaque: what is under it (another game's row) would read through its text.
    local card = Theme.Panel(parent, Theme.Solid(), C.lineStrong, 'pop')
    card.Depth:Set(function() return parent.Depth() + 200 end)
    Theme.Brackets(card, Theme.WithAlpha(C.accent, 0.55))
    LayoutHelpers.SetDimensions(card, 10, 10)
    LayoutHelpers.AtLeftTopIn(card, parent, 0, 0)
    card:DisableHitTest(true)
    Theme.SetVisible(card, false)
    -- A Show on the page shows every child, this card too: hidden again unless it shows a game now.
    card.Paint = function(self)
        if not (self.shown and self.content) then
            Theme.SetVisible(self, false)
        end
    end
    Theme.Paintable(card)

    -- The pause before it shows, counted on a control of its own (a hidden one gets no frames).
    local ticker = Group(parent)
    ticker:DisableHitTest()
    LayoutHelpers.SetDimensions(ticker, 1, 1)
    LayoutHelpers.AtLeftTopIn(ticker, parent, 0, 0)
    ticker:SetNeedsFrameUpdate(true)
    ticker.OnFrame = function(self, delta)
        if card.want and not card.shown and GetSystemTimeSeconds() - card.since >= kHoverDelay then
            card.shown = true
            local ok, err = pcall(card.Build, card, card.want, card.anchor)
            if not ok then
                WARN('LAUNCHER: the game card failed: ' .. tostring(err))
                Theme.SetVisible(card, false)
            end
        end
    end

    --- The game the mouse is over now (nil: none), and its tile.
    card.Want = function(self, item, cell)
        if item and self.want and self.want.key == item.key then
            return
        end
        self.want = item
        self.anchor = cell
        self.since = GetSystemTimeSeconds()
        self.shown = false
        Theme.SetVisible(self, false)
    end

    -- What the card shows of a game, to see when it changed.
    local function Facts(game)
        local facts = { game.title, game.state, tostring(game.map), tostring(game.players), tostring(game.maxPlayers),
            tostring(game.password), tostring(game.visibility), SimModsText(game) }
        for _, team in game.teams or {} do
            table.insert(facts, 'team ' .. team.team)
            for _, player in team.players do
                table.insert(facts, player.login .. ' ' .. tostring(player.rating) .. ' ' .. tostring(player.friend))
            end
        end
        return table.concat(facts, '|')
    end

    --- The games listed now: a card that shows one of them follows it (a player came in), and goes with it.
    card.Follow = function(self, games)
        if not self.want then
            return
        end
        for _, game in games do
            if game.key == self.want.key then
                local changed = Facts(game) ~= Facts(self.want)
                self.want = game
                if self.shown and changed then
                    self.shown = false -- the ticker builds it again
                end
                return
            end
        end
        self:Want(nil)
    end

    card.Build = function(self, game, cell)
        if self.content then
            self.content:Destroy()
            self.content = false
        end
        local mods = SimMods(game)
        local empty = table.getn(game.teams or {}) == 0 and table.getn(mods) == 0
        if game.source == 'server' or empty or not cell then
            return
        end
        local content = Group(self)
        content:DisableHitTest()
        self.content = content
        local area = bounds or parent
        local teamCount = table.getn(game.teams or {})
        local minHover = (teamCount <= 1 and Seats(game) <= 2) and Scale(380) or Scale(460)
        local width = math.min(math.min(math.max(cell.Width(), minHover), Scale(540)), area.Width() - Scale(8))
        local pad = Scale(16)
        local inner = width - 2 * pad
        content.Left:Set(function() return self.Left() + pad end)
        content.Top:Set(function() return self.Top() + pad end)
        content.Width:Set(inner)
        content.Height:Set(10)
        local y = 0
        local function At(control, x, top)
            control.Left:Set(function() return content.Left() + x end)
            control.Top:Set(function() return content.Top() + top end)
        end

        local title = Theme.Cell(content, 16, C.text, true)
        At(title, 0, 0)
        title.Right:Set(function() return content.Left() + inner end)
        title:SetText(game.title or '')
        local facts = Theme.Cell(content, 12, C.muted)
        At(facts, 0, Scale(22))
        facts.Right:Set(function() return content.Left() + inner end)
        local lobbyAge = OpenFor(game)
        local km = MapKm(game.map)
        local asked = RatingText(game) and T('Rating %s', RangeText(game)) or
            (game.featuredMod ~= 'coop' and T('Any rating') or nil)
        facts:SetText(MapName(game.map) .. (km and ('  -  ' .. T('%d km', km)) or '') ..
            (asked and ('  -  ' .. asked) or '') .. '  -  ' .. T('hosted by %s', game.host or '') ..
            ((game.state == 'open' and lobbyAge ~= '') and ('  -  ' .. T('open for %s', lobbyAge)) or ''))
        y = Scale(46)
        if game.password or game.visibility == 'friends' then
            local tags = {}
            if game.password then
                table.insert(tags, { T('Password'), C.bad })
            end
            if game.visibility == 'friends' then
                table.insert(tags, { T('Friends'), C.good })
            end
            local row = TagRow(content, 2)
            At(row, 0, y)
            row.Right:Set(function() return content.Left() + inner end)
            row:SetTags(tags)
            y = y + Scale(26)
        end

        -- The bar: each team's chance to win and the game quality, of two teams whose ratings FAF's lobby told; else each
        -- team's share of the rating, when two or more teams have ratings.
        local teams = TeamFigures(game)
        local rated, total = {}, 0
        for _, team in teams do
            if (tonumber(team.team) or 0) > 1 and team.total > 0 then
                table.insert(rated, team)
                total = total + team.total
            end
        end
        local chance, quality = nil, nil
        local first, second = TwoTeams(teams)
        if first and table.getn(rated) == 2 and table.getn(first.players) == table.getn(second.players) then
            chance, quality = Balance(first, second, game.ratingType)
        end
        if chance then
            local first = math.floor(chance * 100 + 0.5)
            local left = Theme.Text(content, T('%s: %d%% to win', TeamName(rated[1].team), first), 12,
                TeamColor(rated[1].team), true)
            At(left, 0, y)
            local right = Theme.Text(content, T('%s: %d%% to win', TeamName(rated[2].team), 100 - first), 12,
                TeamColor(rated[2].team), true)
            right.Right:Set(function() return content.Left() + inner end)
            right.Top:Set(left.Top)
            local middle = Theme.Text(content, T('Game quality %d%%', math.floor(quality + 0.5)), 12,
                quality >= 80 and C.good or (quality >= 60 and C.gold or C.bad), true)
            middle.Left:Set(function() return content.Left() + math.floor((inner - middle.Width()) / 2) end)
            middle.Top:Set(left.Top)
            y = y + Scale(20)
        end
        if table.getn(rated) >= 2 then
            local x = 0
            for i, team in rated do
                local share = team.total / total
                if chance then
                    share = i == 1 and chance or 1 - chance
                end
                local segmentWidth = (i == table.getn(rated)) and (inner - x) or math.floor(inner * share)
                local segment = Theme.Rect(content, TeamColor(team.team))
                At(segment, x, y)
                segment.Width:Set(math.max(1, segmentWidth - (i < table.getn(rated) and Scale(2) or 0)))
                segment.Height:Set(Scale(chance and 8 or 18))
                local label = Theme.Text(content, chance and '' or string.format('%d%%', math.floor(share * 100 + 0.5)), 11,
                    C.page, true)
                label.Left:Set(function() return segment.Left() + Scale(6) end)
                LayoutHelpers.AtVerticalCenterIn(label, segment)
                label.Depth:Set(function() return segment.Depth() + 1 end)
                x = x + segmentWidth
            end
            y = y + Scale(chance and 16 or 26)
            if chance and Seats(game) < (game.maxPlayers or 0) then
                local note = Theme.Text(content, T('Excluding open seats'), 11, C.subtle)
                At(note, 0, y - Scale(4))
                y = y + Scale(16)
            end
        end

        -- The teams side by side, two to a band; with two teams "VS" between them.
        local gap = Scale(36)
        local vsLabel = T('VS')
        if table.getn(teams) == 2 and not IsObservers(teams[2].team) then
            local probe = Theme.Text(content, vsLabel, 13, C.subtle, true)
            gap = math.max(gap, math.ceil(probe:GetStringAdvance(vsLabel)) + Scale(24))
            probe:Destroy()
        end
        local columnWidth = math.floor((inner - gap) / 2)
        local function TeamColumn(team, x, top)
            local color = TeamColor(team.team)
            local head = Theme.Caption(content, TeamName(team.team), color)
            At(head, x, top)
            local figures = Theme.Text(content, '', 11, C.subtle)
            if team.rated > 0 then
                figures:SetText(T('Avg %d  -  Total %d', math.floor(team.total / team.rated + 0.5),
                    math.floor(team.total + 0.5)) ..
                    (chance and team.total > 0 and total > 0 and tonumber(team.team) > 1 and
                    string.format('  -  %d%%', math.floor(team.total / total * 100 + 0.5)) or ''))
            end
            figures.Right:Set(function() return content.Left() + x + columnWidth end)
            figures.Top:Set(function() return content.Top() + top end)
            local line = Theme.Rect(content, C.line)
            At(line, x, top + Scale(16))
            line.Width:Set(columnWidth)
            line.Height:Set(1)
            local rowTop = top + Scale(22)
            for _, player in team.players do
                -- The closures below keep this row's place; rowTop itself moves on (Lua keeps the variable).
                local thisTop = rowTop
                local flagFile = FlagFile(player.country)
                if flagFile then
                    local flag = Bitmap(content, flagFile)
                    flag:DisableHitTest()
                    LayoutHelpers.SetDimensions(flag, 20, 14)
                    At(flag, x, rowTop + Scale(4))
                end
                local nameLeft = x + Scale(28)
                if player.friend then
                    local mark = Theme.Icon(content, 'userCheck', 16, C.good)
                    At(mark, nameLeft, rowTop + Scale(3))
                    nameLeft = nameLeft + Scale(22)
                end
                local name = Theme.Text(content, player.login .. ((player.clan and player.clan ~= '') and
                    (' [' .. player.clan .. ']') or ''), 13, RelationColor(player, launcher.me) or C.text)
                At(name, nameLeft, rowTop + Scale(2))
                if player.login == game.host then
                    local star = Theme.Icon(content, 'star', 13, C.gold, 2)
                    star.Left:Set(function() return name.Right() + Scale(6) end)
                    star.Top:Set(function() return name.Top() + Scale(2) end)
                end
                local rating = Theme.Text(content, player.rating and tostring(math.floor(player.rating + 0.5)) or '-', 13,
                    player.rating and C.muted or C.subtle)
                rating.Right:Set(function() return content.Left() + x + columnWidth end)
                rating.Top:Set(function() return content.Top() + thisTop + Scale(2) end)
                rowTop = rowTop + Scale(kHoverRow)
            end
            return rowTop
        end
        local i = 1
        while teams[i] do
            local left, right = teams[i], teams[i + 1]
            local bottom = TeamColumn(left, 0, y)
            if right then
                bottom = math.max(bottom, TeamColumn(right, columnWidth + gap, y))
                if table.getn(teams) == 2 and not IsObservers(right.team) then
                    local versus = Theme.Text(content, T('VS'), 13, C.subtle, true)
                    versus.Left:Set(function()
                        return content.Left() + columnWidth + math.floor((gap - versus.Width()) / 2)
                    end)
                    local bandTop = y
                    versus.Top:Set(function() return content.Top() + bandTop + Scale(40) end)
                end
            end
            y = bottom + Scale(12)
            i = i + 2
        end

        local open = math.max(0, (game.maxPlayers or 0) - Seats(game))
        if open > 0 then
            local note = Theme.Text(content, N(open, '%d open slot', '%d open slots'), 12, C.subtle)
            At(note, 0, y)
            y = y + Scale(20)
        end

        -- The sim mods, two to a line; one this computer doesn't have in the warning colour.
        if table.getn(mods) > 0 then
            y = y + Scale(8)
            local missing = 0
            for _, mod in mods do
                if mod.missing then
                    missing = missing + 1
                end
            end
            local head = Theme.Caption(content, N(table.getn(mods), '%d sim mod', '%d sim mods'), C.warn)
            At(head, 0, y)
            if missing > 0 then
                local note = Theme.Text(content, T('%d not on this computer', missing), 11, C.warn)
                note.Right:Set(function() return content.Left() + inner end)
                note.Top:Set(head.Top)
            end
            local line = Theme.Rect(content, C.line)
            At(line, 0, y + Scale(16))
            line.Width:Set(inner)
            line.Height:Set(1)
            y = y + Scale(22)
            local named = math.min(table.getn(mods), kHoverMods)
            local singleMod = named == 1
            for index = 1, named do
                local mod = mods[index]
                local left = (singleMod or math.mod(index, 2) == 1) and 0 or (columnWidth + gap)
                local modWidth = singleMod and inner or columnWidth
                local name = Theme.Cell(content, 13, mod.missing and C.warn or C.text)
                if mod.icon then
                    local icon = Bitmap(content, mod.icon)
                    icon:DisableHitTest()
                    LayoutHelpers.SetDimensions(icon, 16, 16)
                    At(icon, left, y)
                else
                    local icon = Theme.Icon(content, 'mods', 14, mod.missing and C.warn or C.subtle)
                    At(icon, left + Scale(1), y + Scale(1))
                end
                At(name, left + Scale(20), y)
                name.Right:Set(function() return content.Left() + left + modWidth end)
                name:SetText(mod.name)
                if singleMod or math.mod(index, 2) == 0 or index == named then
                    y = y + Scale(20)
                end
            end
            if table.getn(mods) > named then
                local more = Theme.Text(content, T('+ %d more', table.getn(mods) - named), 12, C.subtle)
                At(more, 0, y)
                y = y + Scale(20)
            end
        end

        local does = clicks and clicks(game)
        if does then
            local line = Theme.Cell(content, 11, C.subtle)
            At(line, 0, y + Scale(6))
            line.Right:Set(function() return content.Left() + inner end)
            line:SetText(does)
            y = y + Scale(24)
        end

        -- Never cover the hovered card, cursor, or details panel: clamp strictly inside `area`.
        local height = y + 2 * pad
        self.Width:Set(width)
        self.Height:Set(height)
        local gapEdge = Scale(8)
        local belowTop = cell.Bottom() + gapEdge
        local aboveTop = cell.Top() - gapEdge - height
        local left = math.max(area.Left(), math.min(cell.Left(), area.Right() - width))
        local top = belowTop
        if belowTop + height <= area.Bottom() then
            top = belowTop
        elseif aboveTop >= area.Top() then
            top = aboveTop
        else
            -- Too tall for above or below inside `area`: place beside the hovered card inside `area` when it fits,
            -- otherwise allow extending into `parent` above/below (or to the wider side) so we never cover the cursor.
            local rightSpace = area.Right() - (cell.Right() + gapEdge)
            local leftSpace = (cell.Left() - gapEdge) - area.Left()
            if rightSpace >= width then
                left = cell.Right() + gapEdge
                top = math.max(area.Top(), math.min(cell.Top(), area.Bottom() - height))
            elseif leftSpace >= width then
                left = cell.Left() - gapEdge - width
                top = math.max(area.Top(), math.min(cell.Top(), area.Bottom() - height))
            elseif belowTop + height <= parent.Bottom() - gapEdge then
                top = belowTop
            elseif aboveTop >= parent.Top() + gapEdge then
                top = aboveTop
            else
                if rightSpace >= leftSpace then
                    left = math.min(cell.Right() + gapEdge, parent.Right() - width)
                else
                    left = math.max(parent.Left(), cell.Left() - gapEdge - width)
                end
                top = math.max(parent.Top(), math.min(cell.Top(), parent.Bottom() - height))
            end
        end
        self.Left:Set(left)
        self.Top:Set(top)
        self:DisableHitTest(true)
        Theme.SetVisible(self, true)
    end
    return card
end
