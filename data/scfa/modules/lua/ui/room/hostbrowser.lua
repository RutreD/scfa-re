-- The live room stays underneath the main menu. Its player count comes from FAF's
-- local slots, independent of launcher filters and the server listing's refresh rate.
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local UI = import('/scfa/modules/lua/ui/core/ui.lua')
local Cards = import('/scfa/modules/lua/ui/launcher/gamecards.lua')
local Launcher = import('/scfa/modules/lua/ui/launcher/launcher.lua')
local Escape = import('/lua/ui/dialogs/eschandler.lua')
local Group = import('/lua/maui/group.lua').Group
local L = import('/lua/maui/layouthelpers.lua')
local T = import('/scfa/modules/lua/ui/launcher/lang.lua').T
local C = Theme.Colors
local Scale = Theme.Scale

local function CheckSwitch(target)
    local status = FafOnline_Status()
    -- A lobby on our server needs no FAF lobby connection; a FAF game to switch to does.
    if status.match ~= 'running' or (status.lobby ~= 'signedin' and not (status.serverGame and target.server)) then
        return T('Disconnected from FAF. Your room may no longer be listed.')
    end
    local game = Launcher.FindListedGame(target.uid, target.server)
    if not game or (not target.server and not status.serverGame and game.uid == status.matchGame) or (target.server and game.seated) then
        return T('That game is no longer available.')
    end
    return Cards.WhyNotJoinable(game, status)
end

function Open(view)
    local api = view.api
    if api.IsSinglePlayer() or view.browser then return end
    local hosting = api.IsHost()
    local leaveLabel = hosting and T('Close lobby') or T('Leave lobby')
    Theme.ReleaseTextFields()
    local cover = Theme.Rect(view.root, C.rail)
    L.FillParent(cover, view.root)
    Theme.SizeFromEdges(cover)
    cover.Depth:Set(function() return view.root.Depth() + 500 end)
    cover.HandleEvent = function() return true end
    view.browser = cover

    local root = Group(cover, 'hosted launcher')
    L.FillParent(root, cover)
    Theme.SizeFromEdges(root)
    root.Depth:Set(function() return cover.Depth() + 1 end)
    local heading, title -- the texts of the dock
    local confirmation
    local function Detach()
        if view.browser == cover then
            view.browser = nil
            Escape.PopEscapeHandler()
        end
    end
    local function Back()
        if view.browser ~= cover then return end
        Detach()
        Theme.ReleaseTextFields()
        cover:Destroy()
    end
    cover.Back = Back
    local function Cancel()
        if confirmation and not IsDestroyed(confirmation) then
            confirmation:Destroy()
        end
        confirmation = nil
    end
    -- Esc closes the confirmation, else returns to the room. FAF's chat line, which keeps the keyboard, calls it too.
    local function OnEscape()
        if confirmation then Cancel() else Back() end
        return true
    end
    cover.Escape = OnEscape
    Escape.PushEscapeHandler(OnEscape)
    -- A UI scale change can rebuild the room without a click on Return.
    cover.OnDestroy = Detach
    local function Confirm(game, password)
        if confirmation then return end
        local width = Widgets.FrameUnits()
        local question = game
            and (hosting and T('Close your lobby and switch games?') or T('Leave this lobby and switch games?'))
            or (hosting and T('Close your lobby?') or T('Leave this lobby?'))
        local function Leave()
            if view.browser ~= cover or api.IsHost() ~= hosting then return end
            if game then
                local target = { uid = game.uid, server = game.source == 'server' }
                local why = CheckSwitch(target)
                if why then
                    Cancel()
                    Widgets.Message(cover, hosting and T('Still hosting') or T('Still in the lobby'), why)
                    return
                end
                target.at = GetSystemTimeSeconds()
                target.password = password -- an invite's
                SetFrontEndData('scfaHostedRoomJoin', target)
            end
            Back()
            -- FAF's confirmed Exit: its room handler goes, and under /gpgnet the engine closes the room through
            -- lobby.ReturnToMenu once; calling ReturnToMenu here as well ran it twice.
            Escape.PopEscapeHandler()
            if HasCommandLineArg('/gpgnet') then
                Escape.SafeQuit()
            else
                import('/lua/ui/lobby/lobby.lua').ReturnToMenu(false)
            end
        end
        local function Said(top, size, color, text)
            return { 'text', text = text, size = size, color = color, bold = true, at = { left = 24, top = top, right = 24 } }
        end
        confirmation = UI.Dialog(cover, { width = math.min(540, width - 24), height = 186, children = {
            Said(20, 17, C.text, question),
            Said(54, 13, C.warn, hosting and T('Everyone in your room will be disconnected.') or
                T('Only you will leave. The host and other players will stay.')),
            Said(78, 13, C.text, game and T('Join %s hosted by %s', game.title, game.host) or
                T('You will return to the main menu.')),
            { 'button', label = T('Cancel'), kind = 'ghost', width = 110, at = { left = 24, bottom = 20 }, onClick = Cancel },
            { 'button', label = game and (hosting and T('Close and join') or T('Leave and join')) or leaveLabel, kind = 'danger',
                width = 165, at = { right = 24, bottom = 20 }, onClick = Leave },
        } })
        -- Esc reaches Widgets.CloseNewest first, which calls this instead of destroying the dialog behind our back.
        confirmation.Close = Cancel
    end
    -- The lobby in the menu's top bar: who is in it and its name; a click anywhere on it returns, the cross leaves.
    local function Dock(bar, low)
        local dock = Theme.Panel(bar, C.raised, C.accent, 'button')
        L.SetHeight(dock, low and 34 or 44)
        dock:SetLit(true)
        local light = Theme.Wash(dock, nil, nil, 'button')
        local tip
        Theme.HitArea(dock, function(self, event)
            if event.Type == 'MouseEnter' then
                light:Light(true)
                tip = tip or Theme.Tip(bar, 260)
                tip:Say(hosting and T('Back to your lobby. It stays open while you browse.') or
                    T('Back to the lobby. The host can start the game while you browse.'), C.text, dock)
            elseif event.Type == 'MouseExit' then
                light:Light(false)
                if tip then tip:Quiet() end
            elseif event.Type == 'ButtonPress' and event.Modifiers.Left then
                Theme.ClickSound()
                Back()
                return true
            end
            return false
        end)
        local arrow = Theme.Icon(dock, 'arrowLeft', 16, C.accent)
        L.AtLeftIn(arrow, dock, 10)
        L.AtVerticalCenterIn(arrow, dock)
        local close = Theme.Button(dock, '', function() Confirm(nil) end, 'ghost', { icon = 'close', width = 28, height = 28 })
        close.Depth:Set(function() return dock.Depth() + 40 end)
        close.onHover = function(over)
            tip = tip or Theme.Tip(bar, 260)
            if over then
                tip:Say(hosting and T('Close the lobby: everyone in it is disconnected') or T('Leave the lobby'), C.text, close)
            else
                tip:Quiet()
            end
        end
        L.AtRightIn(close, dock, 6)
        L.AtVerticalCenterIn(close, dock)
        heading, title = Theme.Cell(dock, 11, C.accent, true), Theme.Cell(dock, low and 12 or 14, C.text, true)
        for _, label in { heading, title } do
            label.Left:Set(function() return arrow.Right() + Scale(10) end)
            label.Right:Set(function() return close.Left() - Scale(6) end)
        end
        heading.Top:Set(function() return dock.Top() + Scale(low and 2 or 6) end)
        title.Top:Set(function() return heading.Bottom() + Scale(low and 0 or 2) end)
        return dock
    end

    local function Refresh()
        local info = api.GameInfo()
        if not heading or not info or not info.PlayerOptions or not info.PlayerOptions.pairs then return end
        local humans = 0
        for _, player in info.PlayerOptions:pairs() do
            if player.Human then humans = humans + 1 end
        end
        local count = '   ' .. humans .. '/' .. api.NumSlots()
        local status = FafOnline_Status()
        local role = hosting and T('Your lobby') or T('In a lobby')
        Theme.SetText(title, view.title.shown or '')
        -- A lobby on our server is listed by the server, with or without FAF's lobby connection.
        local connected = status.lobby == 'signedin'
        if status.serverGame or connected and view.match and view.match.state == 'open' then
            Theme.SetColor(heading, C.accent)
            Theme.SetText(heading, role .. count)
        else
            Theme.SetColor(heading, C.warn)
            Theme.SetText(heading, (connected and T('Not listed on FAF') or T('Disconnected from FAF')) .. count)
        end
    end
    cover.RefreshGames = Refresh
    local ok, menu = pcall(Launcher.OpenHostedMenu, root, Back, Confirm, Dock) -- the menu, or why it did not open
    if not ok then
        Back()
        WARN('Hosted launcher: ' .. tostring(menu))
        Widgets.Message(view.root, T('Main menu unavailable'), T('Your lobby is still open.'))
        return
    end
    cover.menu = menu -- its notices tell who joined and left meanwhile (roomalerts.lua)
    cover.Busy = function() return confirmation and true or false end
    cover.Switch = Confirm
    Refresh()
end

--- An invite the player accepted in Steam while in this lobby: asks before leaving it, as a switch in the menu does.
function TakeSteamInvite(view)
    if view.api.IsSinglePlayer() or view.browser and not (view.browser.Busy and not view.browser.Busy()) then
        return
    end
    local asked, game = Launcher.NextSteamJoin()
    if not asked then
        return
    end
    local status = FafOnline_Status()
    if game and (asked.server and game.seated or
        not asked.server and not status.serverGame and game.uid == status.matchGame) then
        return -- this lobby's own
    end
    -- A lobby another program runs (FAF's client) isn't ours to leave for a game.
    local why = asked.late and T('The invite is too old. Ask your friend for a new one.') or
        status.match ~= 'running' and T('Leave the lobby before starting another session or changing accounts.') or
        CheckSwitch({ uid = asked.uid, server = asked.server })
    if why then
        LOG('LOBBY: an invite from Steam to game ' .. asked.uid .. ' refused: ' .. why)
        Widgets.Message(view.root, T('Could not join from %s', 'Steam'), why)
        return
    end
    if not view.browser then
        Open(view)
    end
    if view.browser and view.browser.Switch then
        view.browser.Switch(game, asked.password ~= '' and asked.password or nil)
    end
end
