-- Remastered UI look (Options > Interface): the Connectivity dialog as the design draws it (dialogs.js connection()).
-- Every player in one list, two columns of up to eight, the players without contact on top: slot number, faction sign
-- and name, then how long they have been quiet and when the game ejects them, or their ping, or that they were
-- defeated or ejected. A quiet player's row has a meter of the votes to eject them (a click lights up the voters) and
-- the Eject button once it unlocks; every voter's row says whom they voted to eject. FAF's rules stay as they are:
-- eject unlocks after the lobby's disconnection delay, the game ejects by itself after twice that, and the game of a
-- player who only watches votes by itself. In a game that takes a player back (issue #275) the window stays open until
-- they play again, their row says how far they have got, and waiting.lua says how long the match waits for them and
-- when a watching player's game votes. FAF's dialog (/lua/ui/dialogs/disconnect.lua) hands over its Update.

local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Group = import('/lua/maui/group.lua').Group
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
local ClientArmies = import('/scfa/modules/lua/ui/game/clientarmies.lua')
local Waiting = import('/scfa/modules/lua/ui/game/waiting.lua')

local langMod
local function Lang()
    if langMod == nil then
        local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/lang.lua')
        langMod = ok and type(m) == 'table' and type(m.T) == 'function' and m or false
    end
    return langMod or nil
end
local LangUI = {
    T = function(text, ...)
        local m = Lang()
        if m then return m.T(text, unpack(arg)) end
        return arg.n > 0 and string.format(text, unpack(arg)) or text
    end,
    WidthChars = Glass.WidthChars,
}

local P = Vector.Parts
local N = P.N
local Argb = Glass.Argb

local kW, kPer, kRow, kGap = 1240, 8, 66, 26
local current = false

local function Clock(seconds)
    seconds = math.max(0, math.floor(seconds))
    return string.format('%d:%02d', math.floor(seconds / 60), math.mod(seconds, 60))
end

-- FAF's test for the dialog: a player quiet for over 5 s, or votes to eject someone.
-- How many of the four bars a client's link has. The ping is 0 until it is measured: no bar yet, but one's own PC, which
-- a game without a server never measures, has them all.
function PingBars(client)
    local ping = client.ping or 0
    if ping <= 0 then return client['local'] and 4 or 0 end
    return ping < 80 and 4 or ping < 150 and 3 or ping < 300 and 2 or 1
end

local function Needed(clients)
    local stillin = {}
    for index, client in clients do
        if client.connected then
            table.insert(stillin, index)
        end
    end
    local quiet = {}
    local need = false
    for index, client in clients do
        if client.quiet > 5000 or Waiting.IsReturning(client) then
            table.insert(quiet, client.name)
            need = true
        end
        if client.connected then
            if not table.equal(client.ejectedBy, {}) then
                need = true
            end
        elseif not table.equal(table.sorted(client.ejectedBy), stillin) then
            need = true
        end
    end
    return need, quiet
end

local function Contains(list, value)
    for _, v in list or {} do
        if v == value then
            return true
        end
    end
    return false
end

--- The dialog on screen (tests), or false.
function Current()
    return current
end

function Close()
    if current then
        import('/scfa/modules/lua/ui/launcher/anim.lua').Leave(current.root)
        current = false
        pcall(function() import('/lua/ui/override/sessionclients.lua').ResetInterval() end)
    end
end

local function Create(clients, quietNames)
    pcall(function() import('/lua/ui/override/sessionclients.lua').FastInterval() end)
    pcall(function() import('/lua/ui/game/worldview.lua').UnlockInput() end)
    pcall(function() import('/lua/ui/game/gamemain.lua').KillWaitingDialog() end)
    GetCursor():Show()
    WARN('Connection dialogue opening due to disconnection by players:')
    for _, name in quietNames do
        LOG(name)
    end
    local count = table.getsize(clients)
    local per = math.max(4, math.min(kPer, math.ceil(count / 2)))
    local H = 806 - (kPer - per) * kRow
    local frame = GetFrame(0)
    local root = Group(frame, 'connectivity layer')
    LayoutHelpers.FillParent(root, frame)
    root.Depth:Set(function() return frame.Depth() + 5000 end)
    root:DisableHitTest()
    local cover = Widgets.Modal(root, kW * 0.8, H * 0.8, { bare = true, dim = '6b000000' })
    cover.Close = function() end -- the game waits on it: Esc doesn't close it
    local panel = cover.panel
    local skin = Frame.Faction(UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef')
    Frame.Attach(panel, 'holo', skin, 0)
    local dialog = { root = root, panel = panel, H = H, per = per, time = 0, focus = nil,
        canvas = Glass.Canvas(panel, skin), fixed = {}, rows = {} }
    dialog.canvas.Open(kW, H)
    local scenario = SessionGetScenarioInfo()
    dialog.options = scenario and scenario.Options or {}
    dialog.stages = {} -- by the client's index: the step a returning player is at, and since when
    --- How long the returning player at `index` has been at their step.
    dialog.StageAge = function(index, client)
        local stage = dialog.stages[index]
        if not stage or stage.name ~= client.rejoinStage then
            stage = { name = client.rejoinStage, since = dialog.time }
            dialog.stages[index] = stage
            LOG('REJOIN: showing ' .. tostring(client.name) .. ' as ' .. stage.name .. ' (updated visuals)')
        end
        return dialog.time - stage.since
    end
    panel:SetNeedsFrameUpdate(true)
    panel.OnFrame = function(self, delta)
        dialog.time = dialog.time + delta
    end

    local c = dialog.canvas
    local T = c.T
    local title = LangUI.T('Connection Interrupted')
    c.Text(dialog.fixed, kW / 2, 47, title, 27, 'fff4fbfc', 'title', 'middle')
    c.Picture(dialog.fixed, kW / 2 - 504, 29, 1008, 18, 7, 'ctitle', function()
        return P.HoloTitle(T, kW / 2, 47 - 27 * 0.34, 1000, LangUI.WidthChars(title) * 27 * 0.3 + 30)
    end)
    local L, R = 36, kW - 36
    local top = 146
    local cw = (R - L - kGap) / 2
    c.Solid(dialog.fixed, L + cw + kGap / 2, top + 6, 1, per * kRow - 12, 3, Argb(T.dim, 0.35))
    local fy = top + per * kRow + 10
    c.Solid(dialog.fixed, L + 8, fy, R - L - 16, 1, 3, Argb(T.dim, 0.35))
    c.Text(dialog.fixed, L + 12, fy + 26, LangUI.T('The game is paused for everyone until each player is back or ejected. Each row says whom that player voted to eject; click Votes to light up the voters.'), 14.5, Argb(T.soft))
    -- Leave the Game: FAF's End Game, with its question first.
    c.Button(dialog.fixed, R - 236, H - 72, 236, 46, LangUI.T('Leave the Game'), 17, function()
        UIUtil.QuickDialog(GetFrame(0), "<LOC EXITDLG_0001>Are you sure you'd like to quit?",
            '<LOC _Yes>', function() import('/lua/ui/game/tabs.lua').EndGame() end, '<LOC _No>', nil, nil, nil,
            true, { escapeButton = 3, enterButton = 1, worldCover = true })
    end, { rim = 'ff5a4a', color = 'ffffd2cb' })
    LOG('CONNECTIVITY: open (updated visuals), ' .. count .. ' players')
    return dialog
end

-- The army of each of `clients`, by the client's index; a test brings its own.
local function ArmiesOf(dialog, clients)
    return dialog.armies or ClientArmies.Of(clients, GetArmiesTable().armiesTable)
end

-- The rows for `clients` (FAF's GetSessionClients), drawn again on each update.
local function Paint(dialog, clients)
    local c = dialog.canvas
    local T = c.T
    c.Clear(dialog.rows)
    local list = dialog.rows
    local armies = ArmiesOf(dialog, clients)
    local me = nil
    local inGame = 0
    for index, client in clients do
        if client['local'] then
            me = index
        end
        if client.connected and not (armies[index] and armies[index].outOfGame) then
            inGame = inGame + 1
        end
    end
    local function Quiet(index)
        return Waiting.IsAway(clients[index])
    end
    local order = {}
    for index in clients do
        if Quiet(index) then table.insert(order, index) end
    end
    table.sort(order)
    local rest = {}
    for index in clients do
        if not Quiet(index) then table.insert(rest, index) end
    end
    table.sort(rest)
    for _, index in rest do
        table.insert(order, index)
    end
    local L, R = 36, kW - 36
    local cw = (R - L - kGap) / 2
    local top, rh = 146, kRow

    -- The header: who is quiet, and the game's timings.
    local quietNames = {}
    for _, index in order do
        if Quiet(index) then table.insert(quietNames, clients[index].name) end
    end
    local waiting = table.getn(quietNames) > 0
    c.Text(list, kW / 2, 96, waiting and LangUI.T('Waiting for %s.', table.concat(quietNames, LangUI.T(' and '))) or
        LangUI.T('Every player is back. The game goes on.'), 18, waiting and 'ffffd2cb' or 'ffd8f4d0', true, 'middle')
    if waiting then
        local first = clients[order[1]]
        local _, unlock, force = Waiting.Times(first, dialog.options, dialog.time)
        local rule = first.awaySeconds and
            LangUI.T('The match waits %s in all for each player who drops out; a vote can end the wait after %s.',
                Clock(force), Clock(unlock)) or
            LangUI.T('Eject unlocks after %s without contact; after %s the game ejects the player itself.',
                Clock(unlock + 5), Clock(force + 5))
        c.Text(list, kW / 2, 120, rule, 15, Argb(T.soft), false, 'middle')
    end

    for k, index in order do
        if k > 2 * dialog.per then
            break
        end
        local client = clients[index]
        local army = armies[index]
        local col = math.floor((k - 1) / dialog.per)
        local x = L + col * (cw + kGap)
        local y = top + math.mod(k - 1, dialog.per) * rh
        local dead = army and army.outOfGame
        local ejected = not client.connected
        local out = dead or ejected
        local quiet = Quiet(index)
        local returning = Waiting.IsReturning(client)
        local silent = Waiting.IsSilent(client)
        local coming = returning and not silent
        local away, unlock, force = Waiting.Times(client, dialog.options, dialog.time)
        local mine = index == me
        local voters = quiet and client.ejectedBy or {}
        local lit = dialog.focus and clients[dialog.focus] and Contains(clients[dialog.focus].ejectedBy, index)
        local key = (coming and 'r' or quiet and 'q' or lit and 'l' or 'n')
        c.Picture(list, x - 2, y + 1, cw + 4, rh - 4, 2, 'crow' .. key, function()
            local fill = coming and T.glow or quiet and 'ff5a4a' or lit and 'ff8a7c' or '04080a'
            local stroke = coming and T.glow or (quiet or lit) and 'ff5a4a' or T.dim
            return '<path d="' .. P.Box(x, y + 3, cw, rh - 8, 6) .. '" fill="#' .. fill .. '" fill-opacity="' ..
                (quiet and '.1' or lit and '.16' or '.5') .. '" stroke="#' .. stroke .. '" stroke-opacity="' ..
                (quiet and '.6' or lit and '.9' or '.3') .. '"/><path d="' .. P.Box(x + 8, y + 12, 34, 34, 4) ..
                '" fill="#0b1214" stroke="#' .. T.dim .. '" stroke-opacity=".5"/>'
        end)
        c.Text(list, x + 25, y + 35, tostring(index), 16, out and Argb(T.dim) or 'fff1f6f7', true, 'middle')
        -- the faction's sign in the player's colour (grey once out), as the score panel shows it
        if army then
            c.Sign(list, army.faction, out and 'ff5a6468' or army.color, x + 54, y + 13, 18, 7)
        end
        c.Text(list, x + 80, y + 28, mine and LangUI.T('%s (you)', tostring(client.name)) or tostring(client.name), 17,
            out and 'ff7d8a8e' or 'fff1f6f7', true)
        if ejected then
            c.Text(list, x + 54, y + 50, table.getn(client.ejectedBy or {}) > 0 and LangUI.T('Ejected') or LangUI.T('Not connected'), 14,
                'ffff8a7c')
        elseif dead then
            c.Picture(list, x + 53, y + 37, 16, 16, 8, 'cskull', function()
                return '<g transform="translate(' .. N(x + 61) .. ' ' .. N(y + 45) .. ')" fill="#8a9599"><path d="M0 -7a6.5 6 ' ..
                    '0 0 0 -6.5 6c0 2.3 1.2 3.7 2.6 4.5V6h7.8V3.5C5.3 2.7 6.5 1.3 6.5 -1A6.5 6 0 0 0 0 -7z"/><circle ' ..
                    'cx="-2.4" cy="-1" r="1.7" fill="#05090b"/><circle cx="2.4" cy="-1" r="1.7" fill="#05090b"/></g>'
            end)
            c.Text(list, x + 74, y + 50, LangUI.T('Defeated, watching'), 14, 'ff8a9599')
        elseif quiet then
            local left = math.max(0, force - away)
            local room = cw - (table.getn(voters) > 0 and 248 or 116)
            if returning then
                -- What the player's game does now, over the whole line; the time left stands at the name's height.
                c.Fit(c.Text(list, x + 54, y + 50, Waiting.StageText(client, dialog.StageAge(index, client), LangUI.T, Clock), 14,
                    silent and 'ffff8a7c' or Argb(T.glow), true), room - 54)
            else
                if client.rejoinStage then
                    dialog.StageAge(index, client) -- 'lost' is a step for the log too
                end
                c.Fit(c.Text(list, x + 54, y + 50, LangUI.T('No contact for %s', Clock(client.quiet / 1000)), 14, 'ffff8a7c', true), 144)
                -- the votes stand beside it once there are any, else the Eject button
                local what = client.awaySeconds and (left > 0 and LangUI.T('waits %s more', Clock(left)) or LangUI.T('the wait is over')) or
                    (left > 0 and LangUI.T('auto eject in %s', Clock(left)) or LangUI.T('auto eject now'))
                c.Fit(c.Text(list, x + 204, y + 50, what, 13, 'ffffb0a6'), room - 204)
            end
            -- The bar is how far a returning player has got, else how much of the wait is used up.
            local fraction = coming and Waiting.Share(client) or math.min(1, away / force)
            c.Solid(list, x + 8, y + rh - 9, cw - 16, 3, 5, coming and Argb(T.dim, 0.45) or '2eff5a4a')
            if fraction > 0 then
                c.Solid(list, x + 8, y + rh - 9, (cw - 16) * fraction, 3, 6, coming and Argb(T.glow) or 'ffff5a4a')
            end
        else
            local ping = client.ping or 0
            local bars = PingBars(client)
            local pc = ping < 150 and '8fe06a' or ping < 300 and 'ffc04a' or 'ff5a4a'
            c.Picture(list, x + 53, y + 37, 20, 15, 8, 'cping' .. bars, function()
                local s = ''
                for j = 0, 3 do
                    s = s .. '<rect x="' .. N(x + 54 + j * 5) .. '" y="' .. N(y + 47 - j * 3) .. '" width="3" height="' ..
                        (3 + j * 3) .. '" fill="#' .. (j < bars and pc or T.dim) .. '" opacity="' .. (j < bars and '1' or '.5') ..
                        '"/>'
                end
                return s
            end)
            c.Text(list, x + 80, y + 50, ping > 0 and LangUI.T('%d ms', math.floor(ping)) or '–', 14, Argb(T.soft))
        end
        -- The votes to eject a quiet player: a meter; a click lights up who voted.
        if quiet and table.getn(voters) > 0 then
            local vx, vw = x + cw - 240, 112
            local on = dialog.focus == index
            c.Fit(c.Text(list, vx, y + 25, on and LangUI.T('Voters lit') or LangUI.T('Votes'), 12, on and 'ffffd2cb' or Argb(T.soft)),
                66)
            c.Text(list, vx + vw + 4, y + 25, LangUI.T('%d of %d', table.getn(voters), inGame), 13, 'ffffd2cb', true, 'end')
            c.Solid(list, vx, y + 33, vw, 5, 6, Argb(T.dim, 0.35))
            c.Solid(list, vx, y + 33, vw * math.min(1, table.getn(voters) / math.max(1, inGame)), 5, 7, 'ffff8a7c')
            local target = index
            c.Area(list, vx - 6, y + 8, vw + 16, 42, 20, function(event)
                if event.Type == 'ButtonPress' and event.Modifiers.Left then
                    dialog.focus = dialog.focus ~= target and target or nil
                    ForkThread(function() if current == dialog then Paint(dialog, dialog.clients) end end)
                    return true
                end
            end)
        end
        -- On each voter's row: whom they voted to eject.
        if not out and not quiet then
            local by = {}
            for _, target in order do
                if Quiet(target) and Contains(clients[target].ejectedBy, index) then
                    table.insert(by, target)
                end
            end
            if table.getn(by) > 0 then
                local tx = x + cw - 12 - table.getn(by) * 52
                c.Text(list, tx - 8, y + 35, mine and LangUI.T('You voted to eject') or LangUI.T('Voted to eject'), 12.5, 'ffffb0a6', false,
                    'end')
                for _, target in by do
                    local tarmy = armies[target]
                    local hot = dialog.focus == target
                    local x0 = tx
                    c.Picture(list, x0 - 1, y + 18, 48, 26, 8, 'ctag' .. (hot and 'on' or ''), function()
                        return '<path d="' .. P.Box(x0, y + 19, 46, 24, 4) .. '" fill="#04080a" fill-opacity=".7" ' ..
                            'stroke="#ff5a4a" stroke-opacity="' .. (hot and '1' or '.5') .. '"/>'
                    end)
                    if tarmy then
                        c.Sign(list, tarmy.faction, tarmy.color, x0 + 5, y + 23, 16, 9)
                    end
                    c.Text(list, x0 + 35, y + 36, tostring(target), 13, 'fff1f6f7', true, 'middle')
                    tx = tx + 52
                end
            end
        end
        -- Eject: on a quiet player's row, once it unlocks; until then when it does.
        if quiet and not mine then
            local ex = x + cw - 106
            local canEject = away > unlock
            if returning and table.getn(voters) == 0 then
                c.Fit(c.Text(list, ex - 10, y + 28, away < force and LangUI.T('waits %s more', Clock(force - away)) or
                    LangUI.T('the wait is over'), 13, Argb(T.soft), false, 'end'), 150)
            end
            if canEject and Contains(client.ejectedBy, me) then
                c.Picture(list, ex - 1, y + 11, 98, 38, 8, 'cvoted', function()
                    return '<path d="' .. P.Box(ex, y + 12, 96, 36, 6) .. '" fill="#ff5a4a" fill-opacity=".18" ' ..
                        'stroke="#ff5a4a" stroke-opacity=".7"/>'
                end)
                c.Fit(c.Text(list, ex + 48, y + 35, LangUI.T('Voted'), 14, 'ffffd2cb', true, 'middle'), 88)
            elseif canEject then
                local target = index
                c.Picture(list, ex - 12, y, 120, 60, 8, 'ceject', function()
                    return P.HButton({ glow = 'ff5a4a', core = 'ffd9d3' }, ex, y + 12, 96, 36, 'ff5a4a', false,
                        { c = 7, inset = 6, flat = true })
                end)
                c.Fit(c.Text(list, ex + 48, y + 30 + 15 * 0.35, LangUI.T('Eject'), 15, 'ffffd2cb', 'title', 'middle'), 82)
                c.Area(list, ex, y + 12, 96, 36, 20, function(event)
                    if event.Type == 'ButtonPress' and event.Modifiers.Left then
                        EjectSessionClient(target)
                        LOG('CONNECTIVITY: voted to eject ' .. tostring(target))
                        return true
                    end
                end)
            else
                c.Picture(list, ex - 1, y + 11, 98, 38, 8, 'cwait', function()
                    return '<path d="' .. P.Box(ex, y + 12, 96, 36, 6) .. '" fill="#04080a" fill-opacity=".5" stroke="#' ..
                        T.dim .. '" stroke-opacity=".4"/>'
                end)
                -- What the time is for stands above it: the wait's own time is beside this box.
                c.Fit(c.Text(list, ex + 48, y + 27, LangUI.T('Eject'), 12, Argb(T.dim), false, 'middle'), 88)
                c.Fit(c.Text(list, ex + 48, y + 42, LangUI.T('in %s', Clock(unlock - away)), 13, Argb(T.soft), false,
                    'middle'), 88)
            end
        end
    end
end

-- The players whose return was announced; the engine says 'back' for some seconds.
local announced = {}

--- Tells of a player who plays again as gameresult.lua tells of a defeated one: at their line of the score board, or
--- from the top without one.
function TellWhoIsBack(clients)
    for index, client in clients do
        if client.rejoinStage ~= 'back' then
            announced[index] = nil
        elseif not announced[index] then
            announced[index] = true
            LOG('REJOIN: showing ' .. tostring(client.name) .. ' as back (updated visuals)')
            local text = client['local'] and LangUI.T('You are back in the game!') or
                LangUI.T('%s is back in the game!', tostring(client.name))
            local ok, why = pcall(function()
                for army, info in GetArmiesTable().armiesTable do
                    -- false: no line for that army; a score board that returns nothing showed it
                    if info.nickname == client.name and import('/lua/ui/game/score.lua').ArmyAnnounce(army, text) ~= false then
                        return
                    end
                end
                import('/lua/ui/game/announcement.lua').CreateAnnouncement(text)
            end)
            if not ok then
                WARN('REJOIN: the return was not announced: ' .. tostring(why))
            end
        end
    end
end

--- FAF's Update with this dialog: opens, updates or closes it for `clients`, and ejects as FAF's does. `test` (rig
--- only): `armies` by the clients' index in place of the session's, `time` the seconds the dialog has been open,
--- `quiet` true: no ejects; the session's own updates are ignored until Close.
function Update(clients, test)
    if current and current.held and not test then
        return -- showing a test's players: the session's own updates wait until it closes
    end
    if not test then
        TellWhoIsBack(clients)
    end
    local need, quietNames = Needed(clients)
    if not need then
        Close()
        return
    end
    if not current then
        -- a notice at the screen's top would read through this window's glass at large interface scales
        pcall(function() import('/scfa/modules/lua/ui/game/noticeglass.lua').Abort() end)
        current = Create(clients, quietNames)
    end
    local dialog = current
    dialog.clients = clients
    if test then
        dialog.held = true
        dialog.armies = test.armies
        dialog.time = test.time or dialog.time
        if test.time then
            dialog.panel:SetNeedsFrameUpdate(false)
        end
    end
    local armies = ArmiesOf(dialog, clients)
    local me = nil
    for index, client in clients do
        if client['local'] then me = index end
    end
    for index, client in test and test.quiet and {} or clients do
        if Waiting.IsAway(client) then
            local away, unlock, force = Waiting.Times(client, dialog.options, dialog.time)
            if Waiting.IsOver(client, away, force) then
                EjectSessionClient(index) -- the match has waited long enough
            elseif client.quiet > 5000 and Waiting.OnlyWatches(me, armies) and
                Waiting.WatcherVotes(client, index, clients, armies, away, unlock) then
                EjectSessionClient(index)
            end
        end
    end
    Paint(dialog, clients)
end
