-- Added in our engine implementation (#853): the window of a room on the room server (docs/servers/CLIENT_SERVER.md,
-- "Rooms"). Players gather in it, press ready, and its owner starts the game; the engine takes each player to the game's
-- server by itself once it has a place there (OnlineLauncher.cpp PollRoom). A room with a lobby on a server (#854)
-- has no ready and no start here: its players are taken to that lobby, and the game starts from there.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local SteamInvites = import('/scfa/modules/lua/ui/launcher/steaminvites.lua')
local T = Lang.T
local EngineSays = Lang.EngineSays
local C = Theme.Colors
local Scale = Theme.Scale

local kWidth, kHeight = 560, 384
local kSaidSeconds = 8 -- what an invite did stays this long
local kRows = 8 -- members in one column; a larger room has a second one

--- The room server's state and the player's room in it, or nil where no room server is set up.
function Now()
    return rawget(_G, 'FafOnline_Room') and FafOnline_Room() or nil
end

--- How many of the room's players have pressed ready, and how many there are.
local function CountReady(room)
    local ready, all = 0, 0
    for _, member in room.members do
        all = all + 1
        if member.ready then
            ready = ready + 1
        end
    end
    return ready, all
end

--- What the room waits for, with its colour.
function Said(room, status)
    if room.refusal ~= '' then
        return T('The room server refused: %s', EngineSays(room.refusal)), C.bad
    end
    if room.state == 'launching' then
        return T('Our server is starting the game') .. '.', C.accent
    elseif room.state == 'handed' then
        if status.match == 'failed' then
            return EngineSays(status.matchMessage), C.bad
        end
        return T('Connecting to the game server') .. '.', C.accent
    elseif room.state ~= 'open' then
        return room.error ~= '' and T('The room is closed: %s', EngineSays(room.error)) or T('The room is closed.'), C.bad
    end
    if room.lobby then
        if status.match == 'failed' then
            return EngineSays(status.matchMessage), C.bad
        end
        return T("The room's lobby is being started on a server."), C.accent
    end
    local ready, all = CountReady(room)
    if all < 2 then
        return T('A game needs a second player.'), C.muted
    elseif ready < all then
        return T('The game can start once everyone is ready: %d of %d are.', ready, all), C.muted
    elseif room.waiting ~= '' then
        return T('Everyone is ready, but the game has no server yet: %s.', EngineSays(room.waiting)), C.warn
    elseif room.yours then
        return T('Everyone is ready. Start the game.'), C.accent
    end
    return T('Everyone is ready. The owner of the room starts the game.'), C.accent
end

--- Which of the window's buttons there are for the room now: { ready, start, startEnabled, again, leave }.
function Buttons(room, status)
    local open = room.state == 'open'
    local gathers = open and not room.lobby
    local failed = (room.state == 'handed' or (open and room.lobby)) and status.match == 'failed'
    return {
        ready = gathers,
        start = gathers and room.yours,
        startEnabled = gathers and room.yours and room.allReady and room.waiting == '' and not room.busy,
        again = failed,
        leave = open or failed or (room.state ~= 'launching' and room.state ~= 'handed'),
    }
end

--- The room's window. It closes with the room, and Hide leaves the room as it is (the footer opens it again).
function Open(launcher)
    local first = Now()
    if launcher.roomBox and (not first or not first.id or launcher.roomBox.room == first.id) then
        return launcher.roomBox
    elseif launcher.roomBox then
        launcher.roomBox.Close() -- of the room the player was in before
    end
    local cover = Widgets.Modal(launcher.root, kWidth, kHeight)
    local panel = cover.panel
    launcher.roomBox = cover
    cover.room = first.id

    local head = Theme.Title(panel, first.name, 18)
    LayoutHelpers.AtLeftTopIn(head, panel, 26, 22)
    local what = Theme.Cell(panel, 12, C.muted)
    LayoutHelpers.AtLeftTopIn(what, panel, 26, 52)
    LayoutHelpers.AtRightIn(what, panel, 26)
    Theme.SetText(what, T('%s  -  region %s  -  game version %d', Widgets.MapTitle(first.map), string.upper(first.region),
        first.gameVersion))

    -- A Steam friend into the room, with its join code; shown while one can be invited.
    local invite = Theme.Text(panel, T('Invite from Steam'), 12, C.accent)
    LayoutHelpers.AtRightIn(invite, panel, 26)
    LayoutHelpers.AtTopIn(invite, panel, 26)
    head.Right:Set(function() return invite.Left() - Scale(16) end)
    local invited = Theme.Tip(panel, 320, true)
    local saidAt = -100
    local function InviteFriend()
        local lines = {}
        local function Say(text, color)
            table.insert(lines, text)
            saidAt = GetSystemTimeSeconds()
            invited:Say(table.concat(lines, '\n'), color or C.text, invite)
        end
        cover.friends = SteamInvites.Open(invite, Say, function(text) Say(text, C.warn) end)
    end
    local inviteHit = Theme.HitArea(invite, function(control, event)
        if event.Type == 'ButtonPress' and event.Modifiers.Left then
            Theme.ClickSound()
            InviteFriend()
            return true
        end
        return false
    end)
    cover.InviteFriend = InviteFriend -- for the test walk

    local rows = {}
    local columns = first.maxPlayers > kRows and 2 or 1
    local wide = math.floor((kWidth - 52) / columns)
    for i = 1, first.maxPlayers do
        local column = math.floor((i - 1) / kRows)
        local left, top = 26 + column * wide, 84 + math.mod(i - 1, kRows) * 22
        local name = Theme.Cell(panel, 13, C.text)
        LayoutHelpers.AtLeftTopIn(name, panel, left, top)
        name.Right:Set(function() return panel.Left() + Scale(left + wide - 96) end)
        local ready = Theme.Cell(panel, 12, C.muted)
        LayoutHelpers.AtLeftTopIn(ready, panel, left + wide - 90, top + 1)
        ready.Right:Set(function() return panel.Left() + Scale(left + wide - 6) end)
        rows[i] = { name = name, ready = ready }
    end
    local said = Theme.Paragraph(panel, 12, C.muted)
    LayoutHelpers.AtLeftTopIn(said, panel, 26, 272)
    LayoutHelpers.AtRightIn(said, panel, 26)

    cover.Close = function()
        if launcher.roomBox == cover then
            launcher.roomBox = false
        end
        cover:Destroy()
    end
    local hide = Theme.Button(panel, T('Hide'), cover.Close, 'secondary', { width = 100 })
    LayoutHelpers.AtRightIn(hide, panel, 26)
    LayoutHelpers.AtBottomIn(hide, panel, 22)
    local leave = Theme.Button(panel, T('Leave'), function()
        local room = Now()
        FafOnline_RoomDo(room and room.state == 'open' and 'leave' or 'forget')
    end, 'secondary', { width = 100 })
    leave.Right:Set(function() return hide.Left() - Scale(10) end)
    LayoutHelpers.AtBottomIn(leave, panel, 22)
    local start = Theme.Button(panel, T('Start game'), function()
        FafOnline_RoomDo('start')
    end, 'primary', { width = 140 })
    LayoutHelpers.AtLeftIn(start, panel, 26)
    LayoutHelpers.AtBottomIn(start, panel, 22)
    local again = Theme.Button(panel, T('Join again'), function()
        local room = Now()
        if room and room.id then
            launcher:Join({ source = 'server', uid = 'room/' .. room.id })
        end
    end, 'primary', { width = 140 })
    LayoutHelpers.AtLeftIn(again, panel, 26)
    LayoutHelpers.AtBottomIn(again, panel, 22)
    local ready = Theme.Button(panel, T('Ready'), function()
        local room = Now()
        FafOnline_RoomDo(room and room.ready and 'notready' or 'ready')
    end, 'primary', { width = 130 })
    ready.Left:Set(function() return panel.Left() + Scale(first.yours and 176 or 26) end)
    LayoutHelpers.AtBottomIn(ready, panel, 22)
    cover.buttons = { ready = ready, start = start, again = again, leave = leave, hide = hide } -- for the test walk

    local shown, shownColor
    cover.Update = function()
        local room = Now()
        if not room or room.id ~= first.id then
            cover.Close()
            return
        end
        first.yours = room.yours -- the room is the next player's when its owner leaves
        for i, row in rows do
            local member = room.members[i]
            local text = member and member.name or T('Free place')
            if member and member.owner then
                text = text .. '  -  ' .. T('owner')
            end
            Theme.SetText(row.name, text)
            Theme.SetColor(row.name, not member and C.subtle or member.you and C.accent or C.text)
            Theme.SetText(row.ready, member and (member.ready and T('ready') or T('not ready')) or '')
            Theme.SetColor(row.ready, member and member.ready and C.good or C.muted)
        end
        local status = FafOnline_Status()
        local text, color = Said(room, status)
        if text ~= shown or color ~= shownColor then
            shown, shownColor = text, color
            said:SetText(text, color)
        end
        local canInvite = SteamInvites.Can()
        Theme.SetVisible(invite, canInvite)
        Theme.SetVisible(inviteHit, canInvite)
        if GetSystemTimeSeconds() - saidAt > kSaidSeconds then
            invited:Quiet()
        end
        local can = Buttons(room, status)
        Theme.SetVisible(ready, can.ready)
        ready:SetLabel(room.ready and T('Not ready') or T('Ready'))
        ready:SetEnabled(not room.busy)
        ready.Left:Set(function() return panel.Left() + Scale(first.yours and 176 or 26) end)
        Theme.SetVisible(start, can.start)
        start:SetEnabled(can.startEnabled)
        Theme.SetVisible(again, can.again)
        Theme.SetVisible(leave, can.leave)
        leave:SetLabel(room.state == 'open' and T('Leave') or T('Close'))
    end
    -- Updated a few times a second on a control of its own (a hidden one gets no frames).
    local ticker = Group(panel)
    ticker:DisableHitTest()
    LayoutHelpers.SetDimensions(ticker, 1, 1)
    LayoutHelpers.AtLeftTopIn(ticker, panel, 0, 0)
    local since = 0
    ticker:SetNeedsFrameUpdate(true)
    ticker.OnFrame = function(self, delta)
        since = since + delta
        if since >= 0.25 then
            since = 0
            local ok, err = pcall(cover.Update)
            if not ok then
                WARN('LAUNCHER: the room window failed: ' .. tostring(err))
                ticker:SetNeedsFrameUpdate(false)
            end
        end
    end
    cover.Update()
    return cover
end

--- Called at each refresh of the launcher: opens the window once for each room the player comes into, and gives a
--- refusal without a window to the footer. Returns what the footer says: { text, color, action }, or nil.
function Follow(launcher)
    local room = Now()
    if not room then
        return nil
    end
    if not room.id then
        launcher.roomSeen = false
        if room.busy then
            return { text = T('Asking the room server') .. '.', color = C.accent }
        elseif room.refusal ~= '' then
            return { text = T('The room server refused: %s', EngineSays(room.refusal)), color = C.bad }
        end
        return nil
    end
    if launcher.roomSeen ~= room.id then
        launcher.roomSeen = room.id
        LOG('LAUNCHER: in the room ' .. room.id .. ' (' .. room.name .. ')')
        Open(launcher)
    end
    local ready, all = CountReady(room)
    return { text = T('You are in the room %s: %d of %d are ready.', room.name, ready, all), color = C.accent,
        action = 'room' }
end
