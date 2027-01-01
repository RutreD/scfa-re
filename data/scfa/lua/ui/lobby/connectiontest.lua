-- Connection-probe test over the lobby's actual peer links. Every peer's engine announces it can answer
-- (EPeerFeature::LobbyConnectionTest, docs/modding/PEER_FEATURES.md): CLobby.GetPeers gives `features.LobbyConnectionTest`.
local Score = import('/scfa/lua/ui/lobby/connectionscore.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Layout = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local Popup = import('/lua/ui/controls/popups/popup.lua').Popup

local langMod
local function Lang()
    if langMod == nil then
        local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/lang.lua')
        langMod = ok and type(m) == 'table' and type(m.T) == 'function' and m or false
    end
    return langMod or nil
end
local function T(text, ...)
    local m = Lang()
    if m then return m.T(text, unpack(arg)) end
    return arg.n > 0 and string.format(text, unpack(arg)) or text
end
local function Mark(text) return text end

local kScoreReasons = {
    Mark('Waiting'),
    Mark('Inconclusive: local pause'),
    Mark('Inconclusive: peer paused'),
    Mark('Incomplete'),
    Mark('No opponents'),
    Mark('Missing report'),
}

local comm, host, generation = nil, nil, 0
local roster, reports = {}, {}
local current, resultToken, reportDeadline, button, popup, body
local messageType = 'FafConnectionTest1'
local receiveLimits, lastStart = {}, -100

local function CleanReport(report)
    if type(report) ~= 'table' or type(report.links) ~= 'table' then return nil end
    local clean = {links = {}, invalid = report.invalid and true or nil}
    for id in pairs(roster) do
        local link = report.links[id]
        if type(link) == 'table' and link.sent == Score.SampleCount
            and type(link.onTime) == 'number' and link.onTime >= 0
            and link.onTime <= Score.SampleCount and link.onTime == math.floor(link.onTime) then
            clean.links[id] = {sent = Score.SampleCount, onTime = link.onTime}
        end
    end
    return clean
end

local function LocalID() return tonumber(comm:GetLocalPlayerID()) end
-- The connected players by id, this one included; `capable` holds those whose engine announced the test.
local function Peers()
    local peers, capable = {}, {}
    for _, peer in pairs(comm:GetPeers()) do
        if peer.status == 'Established' then
            local id = tonumber(peer.id)
            peers[id] = peer.name
            capable[id] = type(peer.features) == 'table' and peer.features.LobbyConnectionTest == true
        end
    end
    peers[LocalID()] = comm:GetLocalPlayerName()
    return peers, capable
end
local function SameRoster(a, b)
    for id, name in pairs(a) do if b[id] ~= name then return false end end
    for id, name in pairs(b) do if a[id] ~= name then return false end end
    return true
end
local function Send(id, action, extra)
    local data = extra or {}
    data.Type, data.action, data.version = messageType, action, 1
    -- A disconnect can race with an echo or report; never interrupt the lobby.
    return pcall(function() comm:SendData(id, data) end)
end
local function Broadcast(action, extra)
    for id in pairs(roster) do
        if id ~= LocalID() then Send(id, action, extra) end
    end
end
local function Summary()
    local names, lines = {}, {}
    for id, name in pairs(roster) do table.insert(names, {id = id, name = name}) end
    table.sort(names, function(a, b) return a.name < b.name end)
    for _, player in ipairs(names) do
        local value, other, reason = Score.Worst(reports, player.id, roster)
        if reason == 'Waiting' and reportDeadline and GetSystemTimeSeconds() > reportDeadline then
            reason = 'Missing report'
        end
        table.insert(lines, player.name .. ': ' .. (value and
            string.format('%.1f%% -> %s', value, other) or T(reason)))
    end
    return table.concat(lines, '\n')
end
local initialStatus = Mark('Host: press Lag Test. Every player needs this engine.')
local status = initialStatus
local function Refresh()
    if body then
        if not current and next(reports) then
            local complete = true
            for id in pairs(roster) do if not reports[id] then complete = false end end
            status = complete and Mark('Test complete.') or
                (reportDeadline and GetSystemTimeSeconds() > reportDeadline and
                    Mark('Incomplete: missing peer reports. Run a fresh test.') or Mark('Waiting for outstanding peer reports.'))
        end
        local shownStatus = T(status)
        body:SetText(shownStatus .. '\n\n' .. Summary() ..
            '\n\n' .. T('Score: replies within 500 ms / 240 probes per peer.') ..
            '\n' .. T('Higher is better. Worst link shown for each player.') ..
            '\n' .. T('Probe RTT includes both directions and scheduling.') ..
            '\n' .. T('Not a simulation test or a guarantee of game performance.'))
    end
end

local function Begin(token)
    reports, resultToken, reportDeadline = {}, token, nil
    local now = GetSystemTimeSeconds()
    lastStart = now
    current = {token = token, start = now, last = nil, next = now,
        sequence = 0, links = {}, received = {}, invalid = nil}
    for id in pairs(roster) do if id ~= LocalID() then current.links[id] = Score.New() end end
    status = Mark('Testing for about 60 seconds. Keep the game responsive; avoid CPU benchmarks.')
    Refresh()
end

local function Start()
    if not comm:IsHost() then status = Mark('Only the host can start the test.'); Refresh(); return end
    if current then return end
    if GetSystemTimeSeconds() - lastStart < 65 then
        status = Mark('Please wait before starting another test.'); Refresh(); return
    end
    local capable
    roster, capable = Peers()
    reports = {}
    local count = 0
    for id, name in pairs(roster) do
        count = count + 1
        if id ~= LocalID() and not capable[id] then
            status = T('Cannot test: %s runs a game without this test.', name)
            Refresh(); return
        end
    end
    if count < 2 then status = Mark('At least two connected players are needed.'); Refresh(); return end
    generation = generation + 1
    local token = tostring(LocalID()) .. ':' .. tostring(GetSystemTimeSeconds()) .. ':' .. generation
    Broadcast('start', {token = token})
    Begin(token)
end

function Show(parent, anchor)
    if button and not IsDestroyed(button) then button:Destroy() end
    if popup and IsDestroyed(popup) then popup, body = nil, nil end
    button = UIUtil.CreateButtonStd(parent, '/BUTTON/medium/', T('Lag Test'), 12)
    Layout.SetDimensions(button, 130, 32)
    if anchor then
        -- Beside the lobby's Settings button, in the top bar, which has room at every window size: FAF's own buttons
        -- keep their places.
        button.Right:Set(function() return anchor.Left() - Layout.ScaleNumber(8) end)
        button.Top:Set(function() return anchor.Top() end)
    else
        Layout.AtRightTopIn(button, parent, 25, 45)
    end
    Layout.DepthOverParent(button, parent, 100)
    button.OnClick = function()
        if popup then popup:Destroy(); popup = nil; body = nil end
        local content = Group(parent)
        Layout.SetDimensions(content, 640, 600)
        local title = UIUtil.CreateText(content, T('Connection score - worst peer link'), 18, UIUtil.titleFont)
        Layout.AtLeftTopIn(title, content, 20, 15)
        body = import('/lua/ui/controls/textarea.lua').TextArea(content, 600, 480)
        body:SetFont(UIUtil.bodyFont, 14)
        Layout.AtLeftTopIn(body, content, 20, 55)
        local run = UIUtil.CreateButtonStd(content, '/BUTTON/medium/', T('Lag Test'), 12)
        Layout.SetDimensions(run, 130, 32)
        Layout.AtLeftBottomIn(run, content, 20, 15)
        run.OnClick = Start
        local close = UIUtil.CreateButtonStd(content, '/BUTTON/medium/', T('Close'), 12)
        Layout.SetDimensions(close, 130, 32)
        Layout.AtRightBottomIn(close, content, 20, 15)
        popup = Popup(parent, content)
        local function Close() popup:Destroy(); popup = nil; body = nil end
        close.OnClick = Close
        popup.OnEscapePressed = Close
        popup.OnShadowClicked = Close
        if not current then roster = Peers() end
        Refresh()
    end
end

function Attach(connection)
    if comm == connection then return end
    comm, host, reports, roster, current, resultToken, reportDeadline = connection, nil, {}, {}, nil, nil, nil
    receiveLimits, lastStart, status = {}, -100, initialStatus
    local this = comm
    local oldHosting, oldConnected = comm.Hosting, comm.ConnectionToHostEstablished
    comm.Hosting = function(self)
        host = LocalID()
        oldHosting(self)
    end
    comm.ConnectionToHostEstablished = function(self, localId, localName, hostId)
        host = tonumber(hostId)
        oldConnected(self, localId, localName, hostId)
    end
    local oldReceive = comm.DataReceived
    comm.DataReceived = function(self, data)
        if data.Type ~= messageType then return oldReceive(self, data) end
        local sender = tonumber(data.SenderID)
        if data.version ~= 1 or not sender then return end
        local now = GetSystemTimeSeconds()
        local limit = receiveLimits[sender]
        if not limit or now - limit.start >= 1 then
            limit = {start = now, count = 0}; receiveLimits[sender] = limit
        end
        limit.count = limit.count + 1
        if limit.count > 32 or not Peers()[sender] then return end
        if data.action == 'start' and sender == host and type(data.token) == 'string'
            and string.len(data.token) < 100 and not current
            and data.token ~= resultToken and now - lastStart >= 65 then
            roster = Peers()
            Begin(data.token)
        elseif current and data.token == current.token and roster[sender] then
            if data.action == 'probe' and type(data.sequence) == 'number'
                and data.sequence >= 1 and data.sequence <= Score.SampleCount
                and data.sequence == math.floor(data.sequence) then
                local received = current.received[sender] or {}
                current.received[sender] = received
                if received[data.sequence] then return end
                received[data.sequence] = true
                Send(sender, 'echo', {token = data.token, sequence = data.sequence})
            elseif data.action == 'echo' and current.links[sender] then
                current.links[sender]:Reply(data.sequence, GetSystemTimeSeconds())
            elseif data.action == 'report' and type(data.report) == 'table' and not reports[sender] then
                -- Only the engine-authenticated sender can provide its own row.
                reports[sender] = CleanReport(data.report)
            end
        elseif not current and data.action == 'report' and type(data.report) == 'table'
            and roster[sender] and not reports[sender] and data.token == resultToken then
            reports[sender] = CleanReport(data.report)
        end
        Refresh()
    end
    local oldDestroy = comm.Destroy
    comm.Destroy = function(self)
        if button then button:Destroy(); button = nil end
        if popup then popup:Destroy(); popup = nil; body = nil end
        comm, current = nil, nil
        oldDestroy(self)
    end
    ForkThread(function()
        while comm == this do
            local peers, now = Peers(), GetSystemTimeSeconds()
            if current then
                if not SameRoster(peers, roster) then
                    current, resultToken, reportDeadline = nil, nil, nil; reports = {}; status = Mark('Lobby changed. Run a fresh test.')
                else
                    -- Local scheduling stalls contaminate RTT; never blame a route for them.
                    if current.last and now - current.last > 0.2 then current.invalid = 'Inconclusive: local pause' end
                    current.last = now
                    if now >= current.next and current.sequence < Score.SampleCount then
                        current.sequence = current.sequence + 1
                        current.next = now + Score.Interval
                        for id, score in pairs(current.links) do
                            score:Send(current.sequence, now)
                            Send(id, 'probe', {token = current.token, sequence = current.sequence})
                        end
                    elseif current.sequence == Score.SampleCount and now >= current.next + Score.Deadline then
                        local report = {links = {}, invalid = current.invalid}
                        for id, score in pairs(current.links) do
                            report.links[id] = {sent = score.sent, onTime = score.onTime}
                        end
                        reports[LocalID()] = report
                        reportDeadline = now + 5
                        Broadcast('report', {token = current.token, report = report})
                        current = nil
                        status = Mark('Test complete. Waiting for any outstanding peer reports.')
                    end
                end
                Refresh()
            elseif not SameRoster(peers, roster) and next(reports) then
                reports, roster, resultToken, reportDeadline = {}, peers, nil, nil
                status = Mark('Lobby changed. Results cleared; run a fresh test.')
                Refresh()
            end
            for id in pairs(receiveLimits) do
                if not peers[id] then receiveLimits[id] = nil end
            end
            if not current and reportDeadline then Refresh() end
            -- Probes go every 0.25 s while a test runs; between tests only the roster is watched.
            WaitSeconds(current and 0.05 or 0.5)
        end
    end)
end
