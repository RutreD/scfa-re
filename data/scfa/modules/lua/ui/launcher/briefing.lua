-- An operation's briefing (/lua/ui/campaign/operationbriefing.lua) in the launcher's look: its film with the buttons
-- that play it, what is said in it, the difficulty, the side and Launch. The launcher opens it from the Campaign page,
-- and the game opens it after an operation, with no launcher behind it (the operationbriefing.lua hook).

local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Group = import('/lua/maui/group.lua').Group
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Movie = import('/lua/maui/movie.lua').Movie
local Prefs = import('/lua/user/prefs.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Campaigns = import('/scfa/modules/lua/ui/launcher/campaigns.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
local Look = import('/scfa/modules/lua/ui/launcher/look.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
EngineSays = Lang.EngineSays

local C = Theme.Colors
local Scale = Theme.Scale
local T, Mark = Lang.T, Lang.Mark

local kFilmWide, kFilmHigh = 1824, 1024 -- the briefing films' picture
local kSecondsPerLetter = 0.06 -- how long the game's briefing leaves a line up before the next one
local kFactionNames = { uef = 'UEF', aeon = 'Aeon', cybran = 'Cybran' }
local kDifficulties = { Mark('Easy'), Mark('Medium'), Mark('Hard') }
local kOverBack = 'menu_background.sfd' -- shown when the film is over

local current = false

--- The briefing on screen (tests), or false.
function Current()
    return current
end

--- "1:48" of `seconds`.
function Clock(seconds)
    seconds = math.max(0, math.floor(seconds or 0))
    return string.format('%d:%02d', math.floor(seconds / 60), math.mod(seconds, 60))
end

--- When each line of `texts` ({ character, text }) is said, in seconds from the film's start.
function Cues(texts)
    local cues, at = {}, 0
    for i, line in texts or {} do
        cues[i] = at
        at = at + string.len((line.character or '') .. ': ' .. (LOC(line.text) or '')) * kSecondsPerLetter
    end
    return cues
end

--- The side to start with among those `open` ({ uef = true, ... }): the one played last, or the first open one.
function StartingFaction(open, last)
    if last and open[last] then
        return last
    end
    for _, faction in Campaigns.kFactions do
        if open[faction] then
            return faction
        end
    end
    return 'uef'
end

--- Builds the briefing of the operation on `map` ("/maps/X1CA_001/X1CA_001_scenario.lua") over all of `host`.
--- `onBack()` runs when the player leaves it; `onLaunch()` after the game was started.
function Build(host, map, onBack, onLaunch)
    local operation = import((string.gsub(map, '_scenario.lua', '_operation.lua'))).operationData
    local Manager = import('/lua/ui/campaign/campaignmanager.lua')
    local films = operation.opMovies and operation.opMovies.briefing or {}
    local texts = operation.opBriefingText or {}
    local cues = Cues(texts)
    local low = Theme.Low()
    local first = operation.key == 'X1CA_001'
    local view = { host = host, playing = false, over = false, time = 0, said = 0, phase = 1, length = 0 }
    current = view
    Prefs.SetToCurrentProfile('Last_Op_Selected', { id = operation.key })

    local open = {}
    for _, faction in Campaigns.kFactions do
        open[faction] = not first and Manager.IsOperationSelectable(faction, operation.key) and true or false
    end
    local lastIndex = Prefs.GetFromCurrentProfile('LastFaction')
    view.faction = first and 'uef' or
        StartingFaction(open, Campaigns.kFactions[lastIndex or 0] or Prefs.GetFromCurrentProfile('last_faction'))
    view.difficulty = tonumber(Prefs.GetFromCurrentProfile('LobbyOpt_Difficulty')) or 3 -- as the Campaign page shows it

    local back = Theme.Rect(host, C.page)
    LayoutHelpers.FillParent(back, host)
    Theme.SizeFromEdges(back)
    -- It takes the clicks of everything under it, as a page of its own.
    back.HandleEvent = function() return true end
    local page = Group(back)
    local side = low and 10 or 36
    if Look.Metal() and Frame.Has('holo_full', 'uef') then -- the launcher's own window
        local window = Group(back)
        LayoutHelpers.FillParentFixedBorder(window, back, Theme.WindowMargin)
        Theme.SizeFromEdges(window)
        window.Depth:Set(function() return back.Depth() + 1 end)
        window:DisableHitTest()
        Frame.Attach(window, 'holo_full', 'uef', 0)
        page.Depth:Set(function() return back.Depth() + 4 end)
        side = low and 22 or 40
    end
    LayoutHelpers.FillParentFixedBorder(page, back, side)
    Theme.SizeFromEdges(page)

    local title = Theme.TitleText(page, LOC(operation.long_name) or operation.key, low and 17 or 24, C.text)
    title.Left:Set(function() return page.Left() + math.floor((page.Width() - title.Width()) / 2) end)
    title.Top:Set(page.Top)

    -- The buttons under it all; a low window has the choices in the same row.
    local height = low and 36 or 46
    view.backButton = Theme.Button(page, T('Back'), function() view:Leave() end, 'secondary',
        { icon = 'arrowLeft', height = height, width = low and 92 or 170 })
    view.backButton.Left:Set(page.Left)
    view.backButton.Bottom:Set(page.Bottom)
    view.launchButton = Theme.Button(page, T('Launch'), function() view:Launch() end, 'primary',
        { icon = 'play', height = height, width = low and 112 or 260 })
    view.launchButton.Right:Set(page.Right)
    view.launchButton.Bottom:Set(page.Bottom)

    local choices = low and Group(page) or Theme.Panel(page, C.panel, C.line)
    if low then
        choices.Left:Set(function() return view.backButton.Right() + Scale(10) end)
        choices.Right:Set(function() return view.launchButton.Left() - Scale(10) end)
        choices.Top:Set(view.launchButton.Top)
        choices.Bottom:Set(view.launchButton.Bottom)
    else
        choices.Left:Set(page.Left)
        choices.Right:Set(page.Right)
        choices.Bottom:Set(function() return view.launchButton.Top() - Scale(16) end)
        choices.Top:Set(function() return choices.Bottom() - Scale(86) end)
    end
    Theme.SizeFromEdges(choices)

    local logShown = import('/lua/lazyvar.lua').Create(Prefs.GetFromCurrentProfile('briefing_log') ~= false)
    view.logShown = logShown
    local filmPanel = Theme.Panel(page, 'ff000000', C.lineStrong)
    Theme.Brackets(filmPanel, C.accent)
    local logPanel = Theme.Panel(page, C.panel, C.line)
    local top = function() return title.Bottom() + Scale(low and 6 or 16) end
    local bottom = function() return choices.Top() - Scale(low and 8 or 14) end
    for _, panel in { filmPanel, logPanel } do
        panel.Top:Set(top)
        panel.Bottom:Set(bottom)
    end
    logPanel.Right:Set(page.Right)
    logPanel.Left:Set(function() return logPanel.Right() - math.min(Scale(480), math.floor(page.Width() * 0.32)) end)
    filmPanel.Left:Set(page.Left)
    filmPanel.Right:Set(function() return logShown() and logPanel.Left() - Scale(low and 8 or 14) or page.Right() end)
    Theme.SizeFromEdges(filmPanel)
    Theme.SizeFromEdges(logPanel)

    ----------------------------------------------------------------------------------------------------------------
    -- The film, as large as its panel leaves it over the row of its buttons.

    local barHeight = low and 34 or 46
    local film = Movie(filmPanel)
    view.film = film
    film:DisableHitTest()
    film.Depth:Set(function() return filmPanel.Depth() + 2 end)
    local function Room()
        return filmPanel.Width() - 4, filmPanel.Height() - 4 - Scale(barHeight)
    end
    film.Width:Set(function()
        local wide, high = Room()
        return math.max(1, math.floor(math.min(wide, high * kFilmWide / kFilmHigh)))
    end)
    film.Height:Set(function()
        local wide, high = Room()
        return math.max(1, math.floor(math.min(high, wide * kFilmHigh / kFilmWide)))
    end)
    film.Left:Set(function() return filmPanel.Left() + math.floor((filmPanel.Width() - film.Width()) / 2) end)
    film.Top:Set(function()
        local _, high = Room()
        return filmPanel.Top() + 2 + math.floor((high - film.Height()) / 2)
    end)

    local function BarButton(icon, label, after, onClick)
        local button = Theme.Button(filmPanel, '', onClick, 'ghost', { icon = icon, height = barHeight - 8, width = barHeight - 4 })
        button.Left:Set(function() return after and after.Right() + Scale(4) or filmPanel.Left() + Scale(8) end)
        button.Bottom:Set(function() return filmPanel.Bottom() - Scale(5) end)
        button._scfaLabel = label
        return button
    end
    view.againButton = BarButton('refresh', T('Play it again'), nil, function() view:Again() end)
    view.playButton = BarButton('pause', T('Pause'), view.againButton, function() view:Toggle() end)
    view.skipButton = BarButton('arrowRight', T('Skip the film'), view.playButton, function() view:Skip() end)
    view.clock = Theme.Text(filmPanel, '', low and 11 or 13, C.muted)
    view.clock.Right:Set(function() return filmPanel.Right() - Scale(14) end)
    view.clock.Left:Set(function() return view.clock.Right() - view.clock.Width() end)
    LayoutHelpers.AtVerticalCenterIn(view.clock, view.playButton)
    local track = Theme.Rect(filmPanel, C.lineStrong)
    track.Left:Set(function() return view.skipButton.Right() + Scale(16) end)
    track.Right:Set(function() return filmPanel.Right() - Scale(low and 100 or 120) end)
    track.Width:Set(function() return track.Right() - track.Left() end)
    track.Height:Set(Scale(3))
    LayoutHelpers.AtVerticalCenterIn(track, view.playButton)
    local done = Theme.Rect(filmPanel, C.accent)
    done.Left:Set(track.Left)
    done.Top:Set(track.Top)
    done.Height:Set(track.Height)
    done.Depth:Set(function() return track.Depth() + 1 end)
    view.share = import('/lua/lazyvar.lua').Create(0)
    done.Width:Set(function() return math.floor(track.Width() * view.share()) end)

    --- The film's time, the line under it and the buttons.
    function view:PaintFilm()
        local share = self.over and 1 or (self.length > 0 and math.min(1, self.time / self.length) or 0)
        if math.abs(share - self.share()) > 0.0005 then
            self.share:Set(share)
        end
        Theme.SetText(self.clock, self.length > 0 and
            (Clock(self.over and self.length or self.time) .. ' / ' .. Clock(self.length)) or '')
        self.playButton:SetIconName(self.playing and 'pause' or 'play')
        self.playButton._scfaLabel = self.playing and T('Pause') or T('Play')
        self.playButton:SetEnabled(not self.over)
        self.skipButton:SetEnabled(not self.over)
    end

    -- What is said shows as it is said; after the film all of it.
    local logTitle = Theme.Caption(logPanel, T('Log'), C.accent)
    logTitle.Left:Set(function() return logPanel.Left() + Scale(low and 10 or 16) end)
    logTitle.Top:Set(function() return logPanel.Top() + Scale(low and 8 or 14) end)
    view.log = Widgets.TextView(logPanel)
    view.log.Left:Set(logTitle.Left)
    view.log.Right:Set(function() return logPanel.Right() - Scale(low and 6 or 12) end)
    view.log.Top:Set(function() return logTitle.Bottom() + Scale(8) end)
    view.log.Bottom:Set(function() return logPanel.Bottom() - Scale(low and 6 or 12) end)
    Theme.SizeFromEdges(view.log)
    function view:Say(count)
        if count == self.said then
            return
        end
        self.said = count
        local blocks = {}
        for i = 1, count do
            table.insert(blocks, { style = 'h2', text = LOC(texts[i].character) or '' })
            table.insert(blocks, { style = 'chat', text = LOC(texts[i].text) or '' })
            table.insert(blocks, { style = 'gap', text = '' })
        end
        self.log:SetBlocks(blocks)
        if not self.over then
            self.log:ScrollToEnd()
        end
    end

    local function Pause(on)
        PauseSound('Op_Briefing', on)
        PauseVoice('VO', on)
    end
    --- Shows film `index` of the briefing, or what stands after the last one.
    function view:Show(index)
        local name = films.movies and films.movies[index]
        self.phase = index
        self.over = name == nil
        self.playing = false
        self.length = 0
        film.OnLoaded = function(movie)
            movie:Play()
            if name and view.film then
                view.playing = true
                view.length = movie:GetLength() or 0
                view:PaintFilm()
            end
        end
        local missing = true
        film.OnStopped = function() -- called at once by Set for a film that can't play
            if missing then
                missing = 'failed'
            end
        end
        film:Loop(name == nil)
        if name then
            local sound, voice = films.bgsound and films.bgsound[index], films.voice and films.voice[index]
            film:Set('/movies/' .. name, sound and Sound(sound), voice and Sound(voice))
        else
            film:Set('/movies/' .. kOverBack)
            self:Say(table.getn(texts))
        end
        local failed = missing == 'failed'
        missing = false
        if name and failed then
            LOG('BRIEFING: the film ' .. tostring(name) .. " can't play")
            return self:Show(table.getn(films.movies) + 1)
        end
        self:PaintFilm()
    end
    film.OnFinished = function()
        if not view.over then
            view.time = 0
            view:Show(view.phase + 1)
        end
    end
    function view:Toggle()
        if self.over then
            return
        end
        self.playing = not self.playing
        if self.playing then
            film:Play()
        else
            film:Stop()
        end
        Pause(not self.playing)
        self:PaintFilm()
    end
    function view:Again()
        Pause(false)
        self.time, self.talk = 0, 0
        self.over = false
        self:Say(0)
        self:Show(1)
    end
    function view:Skip()
        if not self.over then
            Pause(false)
            self.time = 0
            self:Show(table.getn(films.movies or {}) + 1)
        end
    end
    view.talk = 0 -- the seconds the films ran together, which the lines follow
    local logWide = false
    page.OnFrame = function(self, delta)
        local wide = view.log.Width()
        if logWide ~= wide then
            if logWide and view.said > 0 then
                view.log:SetBlocks(view.log.blocks) -- the window was made wider or narrower: its lines are broken again
                if not view.over then
                    view.log:ScrollToEnd()
                end
            end
            logWide = wide
        end
        if view.playing then
            view.time = view.time + delta
            view.talk = view.talk + delta
            local count = view.said
            while cues[count + 1] and view.talk > cues[count + 1] do
                count = count + 1
            end
            view:Say(count)
            view:PaintFilm()
        end
    end
    page:SetNeedsFrameUpdate(true)

    ----------------------------------------------------------------------------------------------------------------
    -- How it is played.

    local function Narrow()
        return not low and page.Width() < Scale(1130)
    end
    local function Cell(label, width, left, onClick)
        local cell = Theme.Panel(choices, C.field, C.line)
        cell.Left:Set(left)
        cell.Width:Set(function() return math.floor(Scale(width) * (Narrow() and 0.72 or 1)) end)
        cell.Height:Set(Scale(36))
        cell.Bottom:Set(function() return choices.Bottom() - Scale(low and 0 or 14) end)
        cell.Top:Set(function() return cell.Bottom() - cell.Height() end)
        cell.text = Theme.Text(cell, label, low and 12 or 14, C.text, true)
        LayoutHelpers.AtCenterIn(cell.text, cell)
        cell._scfaLabel = label
        Theme.HitArea(cell, function(self, event)
            if event.Type == 'MouseEnter' or event.Type == 'MouseExit' then
                cell.over = event.Type == 'MouseEnter'
                view:PaintChoices()
            elseif event.Type == 'ButtonPress' and event.Modifiers.Left and not cell.off then
                Theme.ClickSound()
                onClick()
                view:PaintChoices()
                return true
            end
            return false
        end)
        return cell
    end
    view.difficultyCells, view.factionCells = {}, {}
    local edge = low and 0 or 16
    local before = nil
    local function After(gap)
        local previous = before
        return function()
            return previous and previous.Right() + math.floor(Scale(gap) * (Narrow() and gap > 8 and 0.5 or 1)) or
                choices.Left() + Scale(edge)
        end
    end
    for i, name in kDifficulties do
        local difficulty = i
        before = Cell(T(name), low and 62 or 120, After(low and 4 or 8), function()
            view.difficulty = difficulty
            Prefs.SetToCurrentProfile('LobbyOpt_Difficulty', difficulty)
        end)
        view.difficultyCells[i] = before
    end
    for i, faction in Campaigns.kFactions do
        local key, index = faction, i
        before = Cell(kFactionNames[faction], low and 62 or 150, After(i == 1 and (low and 12 or 36) or (low and 4 or 8)),
            function()
                view.faction = key
                Prefs.SetToCurrentProfile('last_faction', key)
                Prefs.SetToCurrentProfile('LastFaction', index)
            end)
        before.faction = faction
        before.off = not open[faction]
        local drawn = import('/scfa/modules/lua/ui/remaster/signs.lua').Badge(faction, Scale(20))
        local icon = drawn or UIUtil.UIFile('/faction_icon-sm/' .. faction .. '_ico.dds')
        if not low and icon and (drawn or DiskGetFileInfo(icon)) then
            before.icon = Bitmap(before, icon)
            before.icon:DisableHitTest()
            LayoutHelpers.SetDimensions(before.icon, 20, 20)
            Theme.CenterPair(before, before.icon, before.text, 6)
        end
        view.factionCells[i] = before
    end
    if not low then
        for _, entry in { { T('Difficulty'), view.difficultyCells[1] },
                { first and T('Your faction: the mission asks you as it starts') or T('Your faction'), view.factionCells[1] } } do
            local caption = Theme.Caption(choices, entry[1], C.accent)
            caption.Left:Set(entry[2].Left)
            caption.Top:Set(function() return choices.Top() + Scale(12) end)
        end
    elseif first then
        -- A low window has no captions: these words stand where the sides are.
        local words = Theme.Paragraph(choices, 12, C.muted)
        words.Left:Set(view.factionCells[1].Left)
        words.Right:Set(before.Right)
        LayoutHelpers.AtVerticalCenterIn(words, before)
        words:SetText(T('Your faction: the mission asks you as it starts'))
        for _, cell in view.factionCells do
            Theme.SetVisible(cell, false)
        end
    end
    view.logSwitch = Theme.Checkbox(choices, low and T('Log') or T('Show the log'), function(box) view:SetLog(box.on) end)
    view.logSwitch.Left:Set(function() return before.Right() + Scale((low or Narrow()) and 12 or 36) end)
    LayoutHelpers.AtVerticalCenterIn(view.logSwitch, before)
    function view:SetLog(on)
        Prefs.SetToCurrentProfile('briefing_log', on)
        self.logSwitch:SetOn(on)
        logShown:Set(on)
        Theme.SetVisible(logPanel, on)
        Theme.RepaintAll()
    end
    function view:PaintChoices()
        for i, cell in self.difficultyCells do
            local on = i == self.difficulty
            cell:SetColors(on and Theme.WithAlpha(C.accent, 0.22) or (cell.over and Theme.HoverOn(C.field) or C.field),
                on and C.accent or (cell.over and C.lineStrong or C.line))
            Theme.SetColor(cell.text, on and C.text or C.muted)
        end
        for _, cell in self.factionCells do
            local light = Vector.Palette(cell.faction)
            local on = cell.faction == self.faction and not first
            cell:SetColors(Theme.WithAlpha('ff' .. light.glow, on and 0.26 or (cell.over and not cell.off and 0.12 or 0.04)),
                cell.off and C.line or ('ff' .. (on and light.core or (cell.over and light.glow or light.dim))))
            Theme.SetColor(cell.text, cell.off and C.subtle or on and 'ffffffff' or ('ff' .. light.soft))
            if cell.icon then
                cell.icon:SetAlpha(cell.off and 0.35 or 1)
            end
        end
    end

    ----------------------------------------------------------------------------------------------------------------

    local ambience = PlaySound(Sound({ Cue = 'AMB_SER_OP_Briefing', Bank = 'AmbientTest' }))
    local OnDestroy = back.OnDestroy
    back.OnDestroy = function(self)
        if current == view then
            current = false
        end
        if ambience then
            StopSound(ambience)
            ambience = false
        end
        view.playing = false
        view.film = false
        Pause(false)
        OnDestroy(self)
    end
    function view:Leave()
        if not self.left then
            self.left = true
            onBack()
        end
    end
    view.launchButton:SetEnabled(first or open[view.faction] == true)
    function view:Launch()
        if self.left or not first and not open[self.faction] then
            return
        end
        local ok, why = pcall(function()
            local scenario = import('/lua/ui/maputil.lua').LoadScenario(operation.opMap)
            if not scenario then
                error(T('the map %s is missing', tostring(operation.opMap)), 0)
            end
            LaunchSinglePlayerSession(import('/lua/singleplayerlaunch.lua').SetupCampaignSession(scenario, self.difficulty,
                import('/lua/factions.lua').FactionIndexMap[self.faction],
                { opKey = operation.key, campaignID = self.faction, difficulty = self.difficulty }, false))
        end)
        LOG('BRIEFING: launch ' .. tostring(operation.key) .. ', ' .. self.faction .. ', difficulty ' .. self.difficulty ..
            ': ' .. tostring(ok) .. (ok and '' or (' ' .. tostring(why))))
        if ok then
            self.left = true
            onLaunch()
        else
            Widgets.Message(host, T('The operation did not start'), EngineSays(why))
        end
    end

    view:PaintChoices()
    view:SetLog(logShown() and true or false)
    view:Show(1)
    LOG('BRIEFING: open, ' .. tostring(operation.key) .. ', ' .. table.getn(films.movies or {}) .. ' films, ' ..
        table.getn(texts) .. ' lines')
    return view
end

--- The briefing with no launcher behind it, as the game opens it after an operation: `onBack()` when it is left.
function Open(map, onBack)
    local UiScale = import('/scfa/modules/lua/ui/uiscale.lua')
    UIUtil.SetCurrentSkin('uef')
    UiScale.BeginScreen(true)
    local root = UIUtil.CreateScreenGroup(GetFrame(0), 'operation briefing')
    import('/scfa/modules/lua/ui/launcher/anim.lua').Attach(root)
    local function Leave()
        if not IsDestroyed(root) then
            root:Destroy()
        end
    end
    local ok, view = pcall(Build, root, map, function()
        Leave()
        onBack()
    end, function()
        Leave()
        import('/lua/ui/menus/menucommon.lua').MenuCleanup()
    end)
    if not ok then
        Leave()
        error(view, 0)
    end
    import('/lua/ui/uimain.lua').SetEscapeHandler(function() view:Leave() end)
    return view
end
