-- The launcher's LAN page: games hosted on this network (found by the engine's discovery service, as FAF's LAN screen
-- finds them), hosting one, and connecting to a game by its address. Joining and hosting open FAF's own lobby
-- (lobby.lua CreateLobby / JoinGame / HostGame) on a launcher screen; leaving the lobby comes back here. A co-op
-- mission is hosted and joined on FAF's co-op files, any other game on its usual ones: the game goes to those first
-- (Launcher:RestartOn) and on with the lobby (view:Play).

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local Prefs = import('/lua/user/prefs.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
EngineSays = Lang.EngineSays
local GameCards = import('/scfa/modules/lua/ui/launcher/gamecards.lua')
local JoinObserve = import('/scfa/modules/lua/ui/launcher/joinobserve.lua')
local SwitchMod = import('/scfa/modules/lua/ui/launcher/switchmod.lua')
local T = Lang.T
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local UI = import('/scfa/modules/lua/ui/core/ui.lua')
local C = Theme.Colors
local Scale = Theme.Scale

local kDefaultPort = 16010 -- FAF's LAN screens' default
local kRowHeight = 76
local kRows = 10

local function NameOk(name)
    return name and string.find(name, '%S') ~= nil
end

--- A field's caption over it.
local function Labelled(parent, text, field, gap)
    local label = Theme.Text(parent, Theme.Upper(text), 10, C.muted, true)
    label.Left:Set(field.Left)
    label.Bottom:Set(function() return field.Top() - Scale(gap or 6) end)
    return label
end

--- A port typed in a field: the default when empty, nil when it isn't one.
local function PortOf(field)
    local text = field.edit:GetText()
    if text == '' then
        return kDefaultPort
    end
    local port = tonumber(text)
    if not port or math.floor(port) ~= port or port < 1 or port > 65535 then
        return nil
    end
    return port
end

local function Status()
    return rawget(_G, 'FafOnline_Status') and FafOnline_Status() or {}
end

--- The "co-op mission" choice of a dialog at `down`: none when FAF's co-op files aren't on this computer.
local function CoopChoice(panel, down)
    if not GameCards.ModFiles('coop', Status()) then
        return nil
    end
    local choice = Theme.Checkbox(panel, T('Co-op mission'), function() end)
    LayoutHelpers.AtLeftTopIn(choice, panel, 26, down)
    choice:SetOn(Status().loadedMod == 'coop')
    return choice
end

--- The featured mod a dialog's game is for.
local function ModOf(dialog)
    return dialog.coop and dialog.coop.on and 'coop' or SwitchMod.ModForMaps(Status())
end

--- A dialog over the launcher: title, its fields (built by fill(panel, dialog)), a line for what went wrong, and the
--- action and Cancel along its bottom.
local function Dialog(launcher, title, height, actionText, actionIcon, fill, onAction)
    local _, dialog = UI.Dialog(launcher.root, { width = 480, height = height, children = {
        { 'title', text = title, style = 'title', at = { left = 26, top = 22 } },
        { 'custom', make = fill },
        { 'paragraph', id = 'problem', style = 'warn', at = { left = 26, right = 26, topFromBottom = 108 } },
        { 'button', id = 'action', label = actionText, kind = 'primary', icon = actionIcon, width = 200,
            at = { right = 26, bottom = 22 }, onClick = onAction },
        { 'button', label = T('Cancel'), kind = 'secondary', width = 120, at = { leftOf = 'action', gap = 12, bottom = 22 },
            onClick = function(d) d:Close() end },
    } })
    dialog.problem = dialog.nodes.problem
    dialog.Say = function(self, text)
        self.problem:SetText(text or '', C.warn)
    end
    return dialog
end

function Build(launcher, page)
    local view = { games = {}, rows = {}, top = 1, total = 0 }
    launcher.lanView = view

    local top = page.Top
    if not Theme.Low() then
        local title = Theme.Title(page, T('LAN'), 24)
        LayoutHelpers.AtLeftTopIn(title, page, 0, 6)
        local subtitle = Theme.Text(page, T('Games on this network, or one at an address you know'), 13, C.subtle)
        subtitle.Left:Set(function() return title.Right() + Scale(24) end)
        subtitle.Bottom:Set(function() return title.Bottom() - Scale(3) end)
        local divider = Theme.Rect(page, C.line)
        divider.Left:Set(page.Left)
        divider.Right:Set(page.Right)
        divider.Top:Set(function() return title.Bottom() + Scale(14) end)
        divider.Height:Set(1)
        divider.Width:Set(function() return divider.Right() - divider.Left() end)
        divider:DisableHitTest()
        top = function() return divider.Bottom() + Scale(16) end
    end

    -- The toolbar: the player's name, Host game, Connect by address.
    view.hostButton = Theme.Button(page, T('Host game'), function() view:OpenHost() end, 'primary', { icon = 'plus' })
    LayoutHelpers.AtLeftIn(view.hostButton, page, 0)
    view.hostButton.Top:Set(top)
    view.connectButton = Theme.Button(page, T('Connect by address'), function() view:OpenConnect() end, 'secondary',
        { icon = 'globe' })
    view.connectButton.Left:Set(function() return view.hostButton.Right() + Scale(12) end)
    view.connectButton.Top:Set(view.hostButton.Top)
    view.name = Theme.TextField(page, 220, T('Your name in the game'), 'user', 30)
    view.name.Left:Set(function() return math.max(view.connectButton.Right() + Scale(24), page.Right() - view.name.Width()) end)
    view.name.Top:Set(view.hostButton.Top)
    view.name.edit:SetText(Prefs.GetFromCurrentProfile('NetName') or Prefs.GetFromCurrentProfile('Name') or '')
    view.name:Refresh()
    view.name:OnChange(function(text)
        if NameOk(text) then
            Prefs.SetToCurrentProfile('NetName', text)
        end
    end)

    -- The games found on this network.
    local list = Group(page)
    list.Left:Set(page.Left)
    list.Right:Set(page.Right)
    list.Top:Set(function() return view.hostButton.Bottom() + Scale(22) end)
    list.Bottom:Set(page.Bottom)
    Theme.SizeFromEdges(list)
    view.list = list
    local heading = Theme.Text(list, Theme.Upper(T('Games on this network')), 12, C.accent, true)
    LayoutHelpers.AtLeftTopIn(heading, list, 0, 0)
    view.count = Theme.Text(list, '', 12, C.subtle)
    view.count.Left:Set(function() return heading.Right() + Scale(12) end)
    LayoutHelpers.AtVerticalCenterIn(view.count, heading)
    view.searching = Theme.Loader(list)
    view.searching.Left:Set(function() return view.count.Right() + Scale(14) end)
    LayoutHelpers.AtVerticalCenterIn(view.searching, heading)
    -- What the last action said (a missing name), right of the heading.
    view.status = Theme.Cell(list, 12, C.warn)
    view.status.Left:Set(function() return view.searching.Right() + Scale(20) end)
    view.status.Right:Set(list.Right)
    LayoutHelpers.AtVerticalCenterIn(view.status, heading)

    local area = Group(list)
    area.Left:Set(list.Left)
    area.Right:Set(list.Right)
    area.Top:Set(function() return heading.Bottom() + Scale(14) end)
    area.Bottom:Set(list.Bottom)
    Theme.SizeFromEdges(area)
    area:SetClip(true)
    local content = Widgets.ScrollContent(area)
    local besideBar = Theme.Low() and 10 or 0
    for i = 1, kRows + 2 do
        local offset = (i - 1) * (kRowHeight + 8)
        local row = Theme.Panel(content, C.field, C.line)
        row.Left:Set(content.Left)
        row.Right:Set(function() return content.Right() - Scale(besideBar) end)
        row.Top:Set(function() return content.Top() + Scale(offset) end)
        LayoutHelpers.SetHeight(row, kRowHeight)
        row.Width:Set(function() return row.Right() - row.Left() end)
        row.frame = Theme.Panel(row, C.field, C.line)
        LayoutHelpers.SetDimensions(row.frame, 58, 58)
        LayoutHelpers.AtLeftIn(row.frame, row, 10)
        LayoutHelpers.AtVerticalCenterIn(row.frame, row)
        Widgets.MapPicture(row.frame)
        row.watch = Theme.Button(row, T('Watch'), function() view:Join(row.game, true) end, 'secondary', { width = 90 })
        LayoutHelpers.AtRightIn(row.watch, row, 12)
        LayoutHelpers.AtVerticalCenterIn(row.watch, row)
        row.join = Theme.Button(row, T('Join'), function() view:Join(row.game, false) end, 'primary', { width = 96 })
        LayoutHelpers.AtVerticalCenterIn(row.join, row)
        -- Left of Watch, or where Watch is when nobody may watch (Paint).
        row.join.Right:Set(function() return (row.canWatch and row.watch.Left() or row.Right()) - Scale(12) end)
        row.canWatch = true
        row.players = Theme.Text(row, '', 14, C.text, true)
        row.players.Right:Set(function() return row.join.Left() - Scale(20) end)
        LayoutHelpers.AtVerticalCenterIn(row.players, row)
        row.name = Theme.Cell(row, 15, C.text, true)
        row.name.Left:Set(function() return row.frame.Right() + Scale(16) end)
        row.name.Right:Set(function() return row.players.Left() - Scale(16) end)
        row.name.Top:Set(function() return row.Top() + Scale(12) end)
        row.map = Theme.Cell(row, 13, C.muted)
        row.map.Left:Set(row.name.Left)
        row.map.Right:Set(row.name.Right)
        row.map.Top:Set(function() return row.Top() + Scale(32) end)
        row.where = Theme.Cell(row, 12, C.subtle)
        row.where.Left:Set(row.name.Left)
        row.where.Right:Set(row.name.Right)
        row.where.Top:Set(function() return row.Top() + Scale(52) end)
        view.rows[i] = row
    end
    view.empty = Theme.Paragraph(list, 14, C.subtle)
    view.empty.Left:Set(list.Left)
    view.empty.Right:Set(function() return list.Left() + math.min(list.Width(), Scale(640)) end)
    view.empty.Top:Set(function() return area.Top() + Scale(8) end)
    view.empty:SetText(T('Looking for games on this network. A game hosted on another computer here (or on this ' ..
        'one) shows up by itself; one elsewhere joins through Connect by address.'), C.subtle)
    -- More games than rows: the wheel, a finger and the bar move through them.
    local function ExactRoom()
        return math.max(1, (view.list.Height() - Scale(30)) / Scale(kRowHeight + 8))
    end
    local rowScroller = Widgets.RowScroller(view, content, {
        exactShown = ExactRoom,
        total = function() return view.total or 0 end,
        pitch = function() return Scale(kRowHeight + 8) end,
        paint = function(fromScroller) view:Paint(fromScroller) end,
        wheelStep = 1.0,
    })
    function view:Scrolled()
        return rowScroller:Scrolled()
    end
    function view:ScrollToFloat(first)
        rowScroller:Jump(first)
    end
    function view:ScrollWheel(event)
        rowScroller:Wheel(event)
    end
    view.mark = Widgets.ScrollMark(area, view)
    Theme.WheelArea(area, function(_, _, event)
        view:ScrollWheel(event)
    end)

    ----------------------------------------------------------------------------------------------------------------

    --- Listens for games while the page shows (FAF's LAN screen does the same with the engine's discovery service).
    function view:Start()
        if self.discovery then
            return
        end
        local ok, service = pcall(function() return import('/lua/ui/lobby/lobbycomm.lua').CreateDiscoveryService() end)
        if not ok or not service then
            self:Say(T("This game can't look for LAN games: %s", tostring(service)))
            return
        end
        self.discovery = service
        self.games = {}
        -- The service numbers games from 0.
        service.GameFound = function(_, index, config)
            view.games[index + 1] = config
            LOG('LAUNCHER: LAN game found: ' .. tostring(config.GameName) .. ' at ' .. tostring(config.Address))
            view:Paint()
        end
        service.GameUpdated = function(_, index, config)
            view.games[index + 1] = config
            view:Paint()
        end
        service.RemoveGame = function(_, index)
            view.games[index + 1] = nil
            view:Paint()
        end
    end

    --- Stops listening (before a lobby opens, and when the page goes).
    function view:Stop()
        if self.discovery then
            pcall(self.discovery.Destroy, self.discovery)
            self.discovery = false
        end
        self.games = {}
    end

    function view:Say(text)
        self.statusText = text or ''
        Theme.SetText(self.status, self.statusText)
    end

    function view:PlayerName(dialog)
        local name = self.name.edit:GetText()
        if not NameOk(name) then
            local why = T('Type the name you want to play under first (at the top right).')
            if dialog then
                dialog:Say(why)
            else
                self:Say(why)
            end
            return nil
        end
        Prefs.SetToCurrentProfile('NetName', name)
        return name
    end

    --- FAF's lobby on a launcher screen; leaving it comes back to this page.
    function view:OpenLobby(what, start)
        self:Stop()
        self:Say('')
        launcher:OpenScreen(what, function(host, back)
            local lobby = import('/lua/ui/lobby/lobby.lua')
            start(lobby, host, back)
        end, true)
    end

    --- Opens FAF's lobby for `action` on the files of its featured mod `mod`: at once, or when the launcher comes back
    --- on those files (Launcher:Resume). Its fields are plain values, as a new start of the game keeps no others.
    function view:Play(action)
        local loaded = Status().loadedMod or ''
        if loaded ~= '' and action.mod ~= '' and action.mod ~= loaded then
            local ok, why = launcher:RestartOn(action.mod, action)
            if not ok then
                self:Say(EngineSays(why))
            end
            return
        end
        if action.host then
            local scenario = Prefs.GetFromCurrentProfile('LastScenario')
            local default = import('/lua/ui/uiutil.lua').defaultScenario
            if action.mod == 'coop' then
                -- The last map played is a skirmish's as a rule. Co-op's own default names a mission without its
                -- version, which no folder has: the first one on this computer (co-op's map list has only missions).
                local MapUtil = import('/lua/ui/maputil.lua')
                local last = scenario and MapUtil.LoadScenario(scenario)
                if not last or last.type ~= 'campaign_coop' then
                    local first = MapUtil.EnumerateSkirmishScenarios()[1]
                    scenario = first and first.file
                end
            end
            LOG('LAUNCHER: hosting the LAN game ' .. action.title .. ' on port ' .. tostring(action.port))
            self:OpenLobby('LAN game', function(lobby, host, back)
                lobby.CreateLobby('UDP', action.port, action.name, nil, nil, host, back)
                lobby.HostGame(action.title, scenario or default, false)
            end)
            return
        end
        -- FAF's lobby.JoinGame takes `observe` but seats everyone as a player: the room view moves this one
        -- (issue #753, joinobserve.lua).
        if action.observe then
            JoinObserve.Request(action.address)
        else
            JoinObserve.Clear()
        end
        self:OpenLobby('LAN game', function(lobby, host, back)
            lobby.CreateLobby(action.protocol, 0, action.name, nil, nil, host, back)
            lobby.JoinGame(action.address, action.observe)
        end)
    end

    function view:Join(game, observe)
        local name = self:PlayerName()
        if not name or not game then
            return
        end
        LOG('LAUNCHER: joining the LAN game ' .. tostring(game.GameName) .. ' at ' .. tostring(game.Address) ..
            (observe and ' to watch' or ''))
        -- What the network says picks between the two alone: any other mod's name in it changes no files.
        local mod = game.ScfaMod == 'coop' and 'coop' or SwitchMod.ModForMaps(Status())
        self:Play({ kind = 'lan', mod = mod, name = name,
            address = game.Address, protocol = game.Protocol or 'UDP', observe = observe and true or false })
    end

    --- The host dialog: the game's name, a port or any free one.
    function view:OpenHost()
        if self.dialog then
            self.dialog:Close()
        end
        self.dialog = Dialog(launcher, T('Host a LAN game'), 374, T('Host game'), 'plus', function(panel, dialog)
            dialog.gameName = Theme.TextField(panel, 428, T('A name others see in their list'), nil, 40)
            LayoutHelpers.AtLeftTopIn(dialog.gameName, panel, 26, 92)
            Labelled(panel, T('Game name'), dialog.gameName)
            dialog.gameName.edit:SetText(Prefs.GetFromCurrentProfile('last_game_name') or '')
            dialog.gameName:Refresh()
            dialog.port = Theme.TextField(panel, 120, tostring(kDefaultPort), nil, 5)
            LayoutHelpers.AtLeftTopIn(dialog.port, panel, 26, 166)
            Labelled(panel, T('Port'), dialog.port)
            local lastPort = Prefs.GetFromCurrentProfile('LastPort')
            dialog.port.edit:SetText(lastPort and tostring(lastPort) or '')
            dialog.port:Refresh()
            dialog.anyPort = Theme.Checkbox(panel, T('Any free port'), function(self)
                Prefs.SetToCurrentProfile('scfa_lan_any_port', self.on)
            end)
            dialog.anyPort.Left:Set(function() return dialog.port.Right() + Scale(18) end)
            LayoutHelpers.AtVerticalCenterIn(dialog.anyPort, dialog.port)
            dialog.anyPort:SetOn(Prefs.GetFromCurrentProfile('scfa_lan_any_port') ~= false)
            dialog.coop = CoopChoice(panel, 220)
        end, function(dialog) view:Host(dialog) end)
        return self.dialog
    end

    function view:Host(dialog)
        dialog = dialog or self.dialog
        local name = self:PlayerName(dialog)
        if not name or not dialog then
            return
        end
        local gameName = dialog.gameName.edit:GetText()
        if not NameOk(gameName) then
            gameName = T("%s's game", name)
        end
        local port = 0 -- the engine picks a free one
        if not dialog.anyPort.on then
            port = PortOf(dialog.port)
            if not port then
                dialog:Say(T('The port is a number from 1 to 65535.'))
                return
            end
            Prefs.SetToCurrentProfile('LastPort', port)
        end
        Prefs.SetToCurrentProfile('last_game_name', gameName)
        local mod = ModOf(dialog)
        dialog:Close()
        self.dialog = false
        self:Play({ kind = 'lan', mod = mod, host = true, name = name, title = gameName, port = port })
    end

    --- The address dialog: an IP address or host name, and its port.
    function view:OpenConnect()
        if self.dialog then
            self.dialog:Close()
        end
        self.dialog = Dialog(launcher, T('Connect by address'), 304, T('Connect'), 'arrowRight', function(panel, dialog)
            dialog.address = Theme.TextField(panel, 296, T('IP address or host name'), 'globe', 60)
            LayoutHelpers.AtLeftTopIn(dialog.address, panel, 26, 92)
            Labelled(panel, T('Address'), dialog.address)
            dialog.address.edit:SetText(Prefs.GetFromCurrentProfile('last_dc_ipaddress') or '')
            dialog.address:Refresh()
            dialog.address.edit.OnEnterPressed = function()
                view:Connect(dialog)
                return true
            end
            dialog.port = Theme.TextField(panel, 120, tostring(kDefaultPort), nil, 5)
            dialog.port.Left:Set(function() return dialog.address.Right() + Scale(12) end)
            dialog.port.Top:Set(dialog.address.Top)
            Labelled(panel, T('Port'), dialog.port)
            dialog.port.edit:SetText(Prefs.GetFromCurrentProfile('last_dc_port') or '')
            dialog.port:Refresh()
            dialog.coop = CoopChoice(panel, 146)
        end, function(dialog) view:Connect(dialog) end)
        return self.dialog
    end

    function view:Connect(dialog)
        dialog = dialog or self.dialog
        local name = self:PlayerName(dialog)
        if not name or not dialog then
            return
        end
        local address = dialog.address.edit:GetText()
        local port = PortOf(dialog.port)
        if not port then
            dialog:Say(T('The port is a number from 1 to 65535.'))
            return
        end
        local valid = address ~= '' and ValidateIPAddress(address .. ':' .. port)
        if not valid then
            dialog:Say(T("This game can't find %s. Check the address, or the host's name on your network.",
                address ~= '' and address or T('an empty address')))
            return
        end
        Prefs.SetToCurrentProfile('last_dc_ipaddress', address)
        Prefs.SetToCurrentProfile('last_dc_port', tostring(port))
        LOG('LAUNCHER: connecting to ' .. tostring(valid))
        local mod = ModOf(dialog)
        dialog:Close()
        self.dialog = false
        self:Play({ kind = 'lan', mod = mod, name = name, address = valid, protocol = 'UDP', observe = false })
    end

    --- The games this game version can join, by name.
    function view:Shown()
        local shown = {}
        local product = import('/lua/productcode.lua').productCode
        for _, game in self.games do
            if game.ProductCode == nil or game.ProductCode == product then
                table.insert(shown, game)
            end
        end
        table.sort(shown, function(a, b) return tostring(a.GameName) < tostring(b.GameName) end)
        return shown
    end

    function view:Paint(fromScroller)
        local shown = self:Shown()
        local count = table.getn(shown)
        Theme.SetText(self.count, count == 0 and '' or Lang.N(count, '%d game', '%d games'))
        Theme.SetVisible(self.searching, self.discovery and true or false)
        Theme.SetVisible(self.empty, count == 0)
        Theme.SetText(self.status, self.statusText or '')
        self.total = count
        rowScroller:SyncPaint(fromScroller)
        self.mark:Update()
        local slotCount = math.min(table.getn(self.rows), math.ceil(ExactRoom()) + 1)
        for i, row in self.rows do
            local game = (i <= slotCount) and shown[self.top + i - 1] or nil
            row.game = game
            Theme.SetVisible(row, game ~= nil)
            if game then
                local options = game.Options or {}
                local scenarioFile = options.ScenarioFile and string.lower(options.ScenarioFile) or ''
                local _, _, found = string.find(scenarioFile, '^/maps/([^/]+)/')
                local folder = found or ''
                local scenario = folder ~= '' and Widgets.LocalScenario(folder)
                row.frame:SetMap(scenario and folder or nil)
                local most = 0
                if scenario and scenario.Configurations and scenario.Configurations.standard then
                    most = table.getsize(scenario.Configurations.standard.teams[1].armies)
                end
                Theme.SetText(row.name, tostring(game.GameName or T('A LAN game')))
                Theme.SetText(row.map, scenario and LOC(scenario.name) or
                    (folder ~= '' and folder or T('A map not on this computer')))
                Theme.SetText(row.where, (game.ScfaMod == 'coop' and T('Co-op mission') .. '  ·  ' or '') ..
                    T('Hosted by %s at %s', tostring(game.Hostname or '?'), tostring(game.Address or '?')))
                Theme.SetText(row.players, most > 0 and string.format('%d / %d', game.PlayerCount or 0, most) or
                    tostring(game.PlayerCount or 0))
                local watch = options.AllowObservers and true or false
                Theme.SetVisible(row.watch, watch)
                if row.canWatch ~= watch then
                    local thisRow = row -- Lua 5.0: the loop's own variable is gone by the time the closure runs
                    thisRow.canWatch = watch
                    thisRow.join.Right:Set(function()
                        return (thisRow.canWatch and thisRow.watch.Left() or thisRow.Right()) - Scale(12)
                    end)
                end
            end
        end
    end

    --- On each launcher refresh while the page shows.
    function view:Refresh()
        self:Start()
        self:Paint()
    end

    view:Paint()
    return view
end
