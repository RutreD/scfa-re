-- Added in our engine implementation: the way back into a match that still runs after this player's game crashed. The
-- engine remembers the match in a file (src/online/RunningMatch.h) and knows how it stands (FafOnline_RunningMatch).
-- The next start asks once, and sends the crash's report along; after "Not now" the match stays in the top bar and as
-- the first entry of the games list, whatever the sorting, the filters and the search say, until the player returns,
-- gives the seat up or the match is over.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local T = Lang.T
local N = Lang.N
local EngineSays = Lang.EngineSays
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local BugReport = import('/scfa/modules/lua/ui/launcher/bugreport.lua')
local C = Theme.Colors
local Scale = Theme.Scale

local kWidth, kHeight = 720, 344
local kAnswered = 'scfa_left_match_answered' -- front-end data: the match the player gave an answer for in this run
-- The notice of a crash waits this long for the match: a moment at least, as the sign-in takes some frames to start.
local kCrashWaits = { least = 3, most = 30 }

--- The match the player fell out of, or nil: { kind, key, title, map, ask, stage, why, secondsLeft, gameSeconds, host,
--- players }. Older engines have none.
function Now()
    return rawget(_G, 'FafOnline_RunningMatch') and FafOnline_RunningMatch() or nil
end

--- 872 as '14:32', 4000 as '1:06:40'.
function Clock(seconds)
    seconds = math.max(0, math.floor(seconds or 0))
    local minutes = math.floor(seconds / 60)
    if minutes < 60 then
        return string.format('%d:%02d', minutes, math.mod(seconds, 60))
    end
    return string.format('%d:%02d:%02d', math.floor(minutes / 60), math.mod(minutes, 60), math.mod(seconds, 60))
end

--- Whether the time to return ran out, by the last word on it.
function RanOut(match)
    return match.stage == 'waiting' and match.secondsLeft and match.secondsLeft <= 0 or false
end

--- Whether the player can go back to the match now.
function CanReturn(match)
    return match.stage == 'waiting' and not RanOut(match)
end

--- How long the match waits for the player, and the words' colour. In whole minutes, the last one in seconds. Between
--- players the time is the others' own limit, and they can vote the player out before it: "up to".
function SeatText(match)
    local left = match.secondsLeft
    if not left then
        return T('Still running'), C.muted
    end
    if left <= 0 then
        return T('The time to return has run out'), C.bad
    end
    local color = left > 60 and C.good or left > 20 and C.warn or C.bad
    if match.kind == 'server' then
        if left >= 60 then
            return N(math.floor(left / 60), 'Waits for you for %d more minute', 'Waits for you for %d more minutes'), color
        end
        return N(math.ceil(left), 'Waits for you for %d more second', 'Waits for you for %d more seconds'), color
    end
    if left >= 60 then
        return N(math.ceil(left / 60), 'Waits for you for up to %d more minute', 'Waits for you for up to %d more minutes'),
            color
    end
    return N(math.ceil(left), 'Waits for you for up to %d more second', 'Waits for you for up to %d more seconds'), color
end

local function IsMe(player)
    local status = rawget(_G, 'FafOnline_Status') and FafOnline_Status() or {}
    return player.name ~= '' and player.name == status.login
end

--- How many other people still play, or nil when the match doesn't say who is in it.
function StillPlaying(match)
    local count, people = 0, 0
    for _, player in match.players or {} do
        if not IsMe(player) then
            people = people + 1
            if not player.lost and not player.gone then
                count = count + 1
            end
        end
    end
    return people > 0 and count or nil
end

--- Whether the seat still waits, or the player is on the way back to it.
function Waits(match)
    return match ~= nil and match ~= false and (match.stage == 'waiting' or match.stage == 'returning')
end

local function Title(match)
    return match.title ~= '' and match.title or Widgets.MapTitle(match.map)
end

--- The match as an item of the games list, for the details beside it.
function Item(match)
    local players = table.getn(match.players or {})
    return { source = match.kind == 'server' and 'server' or 'faf', uid = match.key, key = 'left:' .. match.key, left = match,
        title = Title(match), map = match.map, players = players, maxPlayers = players, featuredMod = '',
        host = match.host or '', state = 'playing', joinable = true, why = '' }
end

--- The four facts beside the map of the details panel: { name, value }.
function Facts(match)
    local mod = match.featuredMod or ''
    local players = table.getn(match.players or {})
    local named = (match.host or '') ~= ''
    return { { T('Game time'), Clock(match.gameSeconds) }, { T('Players'), players > 0 and tostring(players) or '-' },
        { T('Featured mod'), import('/scfa/modules/lua/ui/launcher/gamecards.lua').ModName(mod ~= '' and mod or 'faf') },
        { named and T('Server') or '', named and match.host or '' } }
end

--- The lines of the details panel: { left, right, color, header }. `beside`: its Facts stand beside the map.
function DetailLines(match, beside)
    local lines = {}
    if not beside then
        table.insert(lines, { T('Game time'), Clock(match.gameSeconds), C.text })
        if (match.host or '') ~= '' then
            table.insert(lines, { T('Server'), match.host, C.muted })
        end
    end
    for _, player in match.players or {} do
        local me = IsMe(player)
        local state = ''
        if me then
            state = T('You dropped')
        elseif player.gone then
            state = T('Left the game')
        elseif player.lost then
            state = T('Away')
        else
            state = T('Playing')
        end
        table.insert(lines, { player.name, state, me and C.warn or (player.gone or player.lost) and C.muted or C.text })
    end
    return lines
end

--- What happens on the way back, in the player's words.
function About(match)
    if match.kind == 'server' then
        return T("The server sends you the game as it is now. The others don't wait.") .. ' ' ..
            T('Until then your units carry on with their last orders.')
    end
    return T('Another player sends you a save of the game: usually under a minute.') .. ' ' ..
        T('Everyone waits a few seconds while the save is made.')
end

-- The player's answer: not asked again in this run, also when the front end is built again meanwhile.
local function Answered(match)
    SetFrontEndData(kAnswered, match.key)
end

local function Asks(match)
    if not match or not match.ask then
        return false
    end
    local ok, answered = pcall(GetFrontEndData, kAnswered)
    return not (ok and answered == match.key)
end

--- Asks whether to give the seat up.
function AskGiveUp(launcher, match, after)
    local UI = import('/scfa/modules/lua/ui/core/ui.lua')
    local cover
    cover = UI.Dialog(launcher.root, { width = 520, height = 190, children = {
        { 'title', text = T('Give up your seat'), size = 16, color = C.text, at = { left = 24, top = 20 } },
        { 'paragraph', text = T("You can't come back into this game after that. The others play on without you."), size = 13,
            color = C.muted, maxLines = 4, at = { left = 24, right = 24, top = 60 } },
        { 'button', label = T('Keep it'), kind = 'secondary', width = 130, at = { right = 24, bottom = 20 },
            onClick = function() cover:Destroy() end },
        { 'button', label = T('Give up'), kind = 'danger', width = 130, at = { left = 24, bottom = 20 },
            onClick = function()
                cover:Destroy()
                LOG('LAUNCHER: the seat in ' .. match.key .. ' given up')
                FafOnline_GiveUpRunningMatch()
                if after then
                    after()
                end
                launcher:Refresh()
            end },
    } })
    return cover
end

-- ---------------------------------------------------------------------------------------------------------------------
-- The window: the question, the way back, and the match that went on without the player.

--- The window's words for `match`: { which, heading, text, note, main, mainDoes }.
function Said(match, crashed)
    if match.stage == 'returning' then
        return { which = 'returning', heading = T('Returning to the game'), text = About(match),
            note = match.kind == 'server' and T('The others play on meanwhile.') or
                T('The others see your progress and can still eject you.') }
    elseif match.stage == 'ended' then
        return { which = 'ended', heading = T('The match went on without you'), text = EngineSays(match.why), note = '',
            main = T('Open replays'), mainDoes = 'replays' }
    elseif match.stage == 'refused' and match.kind == 'server' then
        return { which = 'refused', heading = T('The match went on without you'), text = EngineSays(match.why), note = '' }
    elseif match.stage == 'refused' then
        -- Only the refusal that is about somebody's engine (ReturnPlan.cpp) needs the rule; a vote or a lost key doesn't.
        local engine = string.find(match.why or '', 'has the original game or another version', 1, true)
        return { which = 'refused', heading = T("This match can't take you back"), text = EngineSays(match.why),
            note = engine and
                T('Returning works on our servers, and when all players use the same version of this engine.') or '',
            main = rawget(_G, 'FafOnline_LiveReplay') and T('Watch live') or nil, mainDoes = 'live' }
    elseif RanOut(match) then
        return { which = 'late', heading = T('The match went on without you'), text = T('The time to return has run out'),
            note = '' }
    end
    return { which = 'ask', heading = crashed and T('The game crashed. Your match is still running.') or
        T('Your match is still running'), text = T('You can go back to your seat and play on.'), note = '',
        main = T('Return to the game'), mainDoes = 'return' }
end

--- Opens the window for `match`. `crash` (bugreport.lua CrashToOffer): the crash whose report goes along.
function Open(launcher, match, crash)
    local said = Said(match, crash ~= nil)
    local ask = said.which == 'ask'
    local cover = Widgets.Modal(launcher.root, kWidth, kHeight)
    local panel = cover.panel
    launcher.returnBox = cover
    cover.which = said.which

    local heading = Theme.Cell(panel, 19, C.text, true)
    LayoutHelpers.AtLeftTopIn(heading, panel, 26, 22)
    LayoutHelpers.AtRightIn(heading, panel, 26)
    Theme.SetText(heading, said.heading)
    local text = Theme.Paragraph(panel, 13, C.muted)
    LayoutHelpers.AtLeftTopIn(text, panel, 26, 52)
    LayoutHelpers.AtRightIn(text, panel, 26)
    text.maxLines = 2
    text:SetText(said.text)

    local frame = Theme.Panel(panel, C.field, C.line)
    LayoutHelpers.SetDimensions(frame, 104, 104)
    LayoutHelpers.AtLeftTopIn(frame, panel, 26, 96)
    Widgets.MapPicture(frame)
    frame:SetMap(match.map)
    local function Line(top, size, color, bold)
        local cell = Theme.Cell(panel, size, color, bold)
        LayoutHelpers.AtLeftTopIn(cell, panel, 146, top)
        LayoutHelpers.AtRightIn(cell, panel, 26)
        return cell
    end
    local title = Line(98, 16, C.text, true)
    Theme.SetText(title, Title(match))
    local where = Line(124, 13, C.muted)
    local people = Line(146, 13, C.text)
    local seat = Line(172, 15, C.muted, true)
    local note = Theme.Paragraph(panel, 13, C.muted)
    LayoutHelpers.AtLeftTopIn(note, panel, 26, 218)
    LayoutHelpers.AtRightIn(note, panel, 26)
    note.maxLines = 2
    note:SetText(said.note)

    local report = nil
    if ask and crash then
        report = Theme.Checkbox(panel, T('Send the crash report while I play'), function() end)
        LayoutHelpers.AtLeftTopIn(report, panel, 26, 212)
        report:SetOn(true)
    end
    -- What every answer to the question does: the crash isn't asked about again, and its report goes when wanted.
    local function Answer()
        if ask then
            Answered(match)
            if crash then
                BugReport.MarkOffered(crash.crash)
                if report.on then
                    BugReport.SendCrash(launcher, crash)
                end
            end
        end
    end
    local function Shut()
        if launcher.returnBox == cover then
            launcher.returnBox = false
        end
        cover:Destroy()
    end
    cover.Close = function()
        Answer()
        Shut()
        if ask then
            LOG('LAUNCHER: not now: the seat in ' .. match.key .. ' waits')
            FafOnline_PutRunningMatch()
            launcher:Refresh()
        elseif said.which == 'returning' then
            launcher.returnHidden = true
        else
            FafOnline_GiveUpRunningMatch() -- read: there is nothing left to come back to
            launcher:Refresh() -- its bar and its entry go with it
        end
    end

    cover.buttons = {}
    if said.main then
        local main = Theme.Button(panel, said.main, function()
            if said.mainDoes == 'return' then
                Answer()
                Shut()
                launcher:ReturnToMatch()
                return
            end
            cover.Close()
            if said.mainDoes == 'replays' then
                launcher:Replays()
            else
                launcher:WatchLiveReplay(match.key)
            end
        end, 'primary', { width = 320, height = 44 })
        LayoutHelpers.AtLeftIn(main, panel, 26)
        LayoutHelpers.AtBottomIn(main, panel, 24)
        cover.buttons.main = main
    end
    local close = Theme.Button(panel, ask and T('Not now') or said.which == 'returning' and T('Hide') or T('Close'), cover.Close,
        'secondary', { width = 140, height = 44 })
    LayoutHelpers.AtBottomIn(close, panel, 24)
    if said.main then
        close.Left:Set(function() return cover.buttons.main.Right() + Scale(12) end)
    else
        LayoutHelpers.AtRightIn(close, panel, 26)
    end
    cover.buttons.close = close
    if ask then
        local giveUp = Theme.Button(panel, T('Give up seat'), function()
            AskGiveUp(launcher, match, function()
                Answer()
                Shut()
            end)
        end, 'secondary', { width = 180, height = 44 })
        LayoutHelpers.AtRightIn(giveUp, panel, 26)
        LayoutHelpers.AtBottomIn(giveUp, panel, 24)
        cover.buttons.giveUp = giveUp
    end
    cover.report = report
    if said.which == 'returning' then
        local loader = Theme.Loader(panel)
        LayoutHelpers.AtLeftIn(loader, panel, 28)
        LayoutHelpers.AtBottomIn(loader, panel, 38)
    end

    --- The clocks, twice a second (Follow).
    cover.Update = function(now)
        local place = now.kind == 'server' and ((now.host or '') ~= '' and now.host or T('Server game')) or T('P2P game')
        local map = Widgets.MapTitle(now.map)
        Theme.SetText(where, map ~= Title(now) and map .. '  -  ' .. place or place)
        local still = StillPlaying(now)
        local running = said.which == 'ask' or said.which == 'returning'
        local clock = T('Game time') .. ' ' .. Clock(now.gameSeconds)
        Theme.SetText(people, not running and '' or still and clock .. '  -  ' .. N(still, '%d other player still in the game',
            '%d other players still in the game') or clock)
        local line, color = '', C.accent
        if said.which == 'returning' then
            local status = FafOnline_Status()
            line = status.match == 'preparing' and status.matchMessage ~= '' and EngineSays(status.matchMessage) or ''
        elseif running then
            line, color = SeatText(now)
        end
        Theme.SetText(seat, line)
        Theme.SetColor(seat, color)
    end
    cover.Update(match)
    return cover
end

-- ---------------------------------------------------------------------------------------------------------------------
-- The match in the top bar and first among the games.

--- The match in the top bar, on every page: its name and clock, Return, and the way to give the seat up.
function Dock(bar, launcher, low)
    local dock = Theme.Panel(bar, C.raised, C.warn, 'button')
    LayoutHelpers.SetHeight(dock, low and 34 or 44)
    local close = Theme.Button(dock, '', function()
        if launcher.leftMatch then
            AskGiveUp(launcher, launcher.leftMatch)
        end
    end, 'ghost', { icon = 'close', width = 28, height = 28 })
    LayoutHelpers.AtRightIn(close, dock, 6)
    LayoutHelpers.AtVerticalCenterIn(close, dock)
    local tip
    close.onHover = function(over)
        tip = tip or Theme.Tip(bar, 260)
        if over then
            tip:Say(T('Give up the seat: the others play on without you'), C.text, close)
        else
            tip:Quiet()
        end
    end
    local back = Theme.Button(dock, T('Return'), function() launcher:ReturnToMatch() end, 'primary', { height = low and 26 or 32 })
    back.Right:Set(function() return close.Left() - Scale(4) end)
    LayoutHelpers.AtVerticalCenterIn(back, dock)
    local heading, title = Theme.Cell(dock, 11, C.warn, true), Theme.Cell(dock, low and 12 or 14, C.text, true)
    for _, label in { heading, title } do
        label.Left:Set(function() return dock.Left() + Scale(12) end)
        label.Right:Set(function() return back.Left() - Scale(8) end)
    end
    heading.Top:Set(function() return dock.Top() + Scale(low and 2 or 6) end)
    title.Top:Set(function() return heading.Bottom() + Scale(low and 0 or 2) end)
    dock.back, dock.giveUp = back, close
    dock.Update = function(self, match)
        Theme.SetText(heading, T('Your game is running') .. '  ' .. Clock(match.gameSeconds))
        Theme.SetText(title, Title(match))
        back:SetEnabled(CanReturn(match))
    end
    return dock
end

--- The match as the first entry of the games list, in the place of `cell` (a tile or a row of the grid): lit, with the
--- time it still waits and Return. A click shows its details, a double click returns.
function Entry(content, cell, launcher, mode, inset)
    local low = Theme.Low()
    local row = mode == 'list'
    local fill, lit = Theme.WithAlpha(C.warn, 0.12), Theme.WithAlpha(C.warn, 0.2)
    local entry = Theme.Panel(content, fill, C.warn, not row and 'card' or nil)
    LayoutHelpers.FillParent(entry, cell)
    entry.Width:Set(cell.Width)
    entry.Height:Set(cell.Height)
    local light = Theme.Wash(entry)
    Theme.HitArea(entry, function(self, event)
        if event.Type == 'WheelRotation' then
            launcher.online.grid:ScrollWheel(event)
            return true
        elseif event.Type == 'MouseEnter' then
            light:Light(true)
        elseif event.Type == 'MouseExit' then
            light:Light(false)
        elseif (event.Type == 'ButtonPress' or event.Type == 'ButtonDClick') and event.Modifiers.Left and
            launcher.leftMatch then
            local clicks = Widgets.Clicks(event, entry, launcher.leftMatch.key)
            if not clicks then
                return true
            end
            Theme.ClickSound()
            launcher:SelectGame('left:' .. launcher.leftMatch.key)
            if clicks == 2 then
                launcher:ReturnToMatch()
            end
            return true
        end
        return false
    end)
    local back = Theme.Button(entry, T('Return'), function() launcher:ReturnToMatch() end, 'primary',
        { height = (row or low) and 28 or 34 })
    back.Depth:Set(function() return entry.Depth() + 40 end)
    local frame, heading, seat, kind
    local title = Theme.Cell(entry, (row or low) and 14 or 15, C.text, true)
    if row then
        LayoutHelpers.AtRightIn(back, entry, 6)
        LayoutHelpers.AtVerticalCenterIn(back, entry)
        -- As the other rows stand (launcher.lua MakeRow): how it runs, the map, and two lines beside them.
        kind = Theme.Icon(entry, 'server', 18, C.accent, 2)
        LayoutHelpers.AtLeftIn(kind, entry, 10)
        LayoutHelpers.AtVerticalCenterIn(kind, entry)
        if inset > 0 then
            frame = Theme.Panel(entry, C.field, C.line)
            LayoutHelpers.AtLeftIn(frame, entry, 38)
            LayoutHelpers.AtVerticalCenterIn(frame, entry)
            LayoutHelpers.SetDimensions(frame, 32, 32)
        end
        heading = Theme.Cell(entry, low and 10 or 12, C.warn, true)
        for _, line in { title, heading } do
            line.Left:Set(function() return entry.Left() + Scale(38) + inset end)
            line.Right:Set(function() return entry.Left() + math.floor(entry.Width() * 0.42) end)
        end
        LayoutHelpers.AtTopIn(title, entry, low and 4 or 7)
        LayoutHelpers.AtBottomIn(heading, entry, low and 4 or 7)
        seat = Theme.Cell(entry, 13, C.text, true)
        seat.Left:Set(function() return title.Right() + Scale(14) end)
        seat.Right:Set(function() return back.Left() - Scale(14) end)
        LayoutHelpers.AtVerticalCenterIn(seat, entry)
    else
        local edge = low and 6 or 14
        frame = Theme.Panel(entry, C.field, C.line)
        LayoutHelpers.AtLeftTopIn(frame, entry, edge, edge)
        frame.Bottom:Set(function() return entry.Bottom() - Scale(edge) end)
        frame.Width:Set(function() return frame.Bottom() - frame.Top() end)
        LayoutHelpers.AtRightIn(back, entry, edge)
        LayoutHelpers.AtBottomIn(back, entry, edge)
        local function Beside(control)
            control.Left:Set(function() return frame.Right() + Scale(low and 10 or 14) end)
            control.Right:Set(function() return entry.Right() - Scale(edge) end)
        end
        Beside(title)
        if low then
            LayoutHelpers.AtTopIn(title, entry, 6)
            seat = Theme.Cell(entry, 12, C.text, true)
            Beside(seat)
            seat.Right:Set(function() return back.Left() - Scale(6) end)
            LayoutHelpers.AtVerticalCenterIn(seat, back)
        else
            heading = Theme.Cell(entry, 11, C.warn, true)
            Beside(heading)
            LayoutHelpers.AtTopIn(heading, entry, 13)
            LayoutHelpers.AtTopIn(title, entry, 30)
            seat = Theme.Paragraph(entry, 13, C.text)
            Beside(seat)
            seat.maxLines = 2
            entry.wraps = true
            seat.Top:Set(function() return title.Bottom() + Scale(4) end)
        end
    end
    if frame then
        Widgets.MapPicture(frame)
    end
    entry.back, entry.seat = back, seat
    entry.Update = function(self, match, selected)
        self:SetColors(selected and lit or fill, selected and C.accent or C.warn)
        if frame then
            frame:SetMap(match.map)
        end
        Theme.SetText(title, Title(match))
        if kind then
            kind:SetIcon(match.kind == 'server' and 'server' or 'p2p', match.kind == 'server' and C.accent or C.subtle)
        end
        if heading then
            Theme.SetText(heading, T('Your game is still running') .. '  ' .. Clock(match.gameSeconds))
        end
        local text, color = SeatText(match)
        if low and not row and match.secondsLeft and match.secondsLeft > 0 then
            text = Clock(match.secondsLeft) -- a low tile has no room for the words; the details have them
        end
        if self.said ~= text or self.saidColor ~= color then
            self.said, self.saidColor = text, color
            if self.wraps then
                seat:SetText(text, color)
            else
                Theme.SetText(seat, text)
                Theme.SetColor(seat, color)
            end
        end
        back:SetEnabled(CanReturn(match))
    end
    return entry
end

-- ---------------------------------------------------------------------------------------------------------------------

--- Starts looking after a crash, as the launcher is built: one question about it, or the ordinary notice.
function Begin(launcher)
    launcher.crashSince = GetSystemTimeSeconds()
    BugReport.CrashToOffer() -- the first call starts keeping this run's log
end

--- Each refresh of the launcher: the match as it stands, the question when it is due, and what became of a return.
function Follow(launcher, status)
    local match = not launcher.hosted and Now() or nil
    local before = launcher.leftMatch
    launcher.leftMatch = Waits(match) and match or false
    -- Its own row in the games list, or its request on our servers, would lead there past the question.
    launcher.leftKey = match and match.stage ~= 'ended' and match.stage ~= 'refused' and match.key or false
    local box = launcher.returnBox
    if box and IsDestroyed(box) then
        box, launcher.returnBox = false, false
    end

    -- A return that didn't come about: said once, the seat still waits.
    if before and before.stage == 'returning' and match and match.stage == 'waiting' then
        launcher.returnHidden = false
        if status.match == 'failed' and status.matchMessage ~= '' then
            launcher.notify:Add('game', T('Could not return to the game'), EngineSays(status.matchMessage))
        end
    end

    -- The question asked may be out of date: the match is over by now, or another window went back to it.
    if box and (not match or match.stage ~= 'checking' and Said(match).which ~= box.which) then
        launcher.returnBox = false
        box:Destroy()
        box = false
    elseif box and match and match.stage ~= 'checking' then
        box.Update(match)
    end

    local asks = Asks(match)
    if not box and match and not launcher.resume and not launcher.screen and Widgets.OpenModals() == 0 then
        if asks then
            LOG('LAUNCHER: the match ' .. match.key .. ' that the player fell out of: ' .. match.stage)
            Open(launcher, match, match.stage == 'waiting' and BugReport.CrashToOffer() or nil)
        elseif match.stage == 'returning' and not launcher.returnHidden then
            Open(launcher, match)
        end
    end

    if launcher.crashSince then
        local waited = GetSystemTimeSeconds() - launcher.crashSince
        local known = waited >= kCrashWaits.least and not (match and match.stage == 'checking')
        if known or waited >= kCrashWaits.most then
            launcher.crashSince = false
            if not asks or match.stage ~= 'waiting' then
                BugReport.OfferCrash(launcher)
            end
        end
    end
end
