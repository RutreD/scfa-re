-- Remastered UI look (Options > Interface): the desync dialog as the design draws it (dialogs.js desync()). In a game
-- the players' games went apart and the match will likely end; in a replay the playback no longer follows the match,
-- and Go Back returns to half a minute before it. Under a plain line of what happened: whose game went apart, at
-- which beat, the replay's ID and a Copy for a report. FAF's dialog (/lua/ui/dialogs/desync.lua) opens it.

local Group = import('/lua/maui/group.lua').Group
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')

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

local current = false

local function Clock(seconds)
    seconds = math.max(0, math.floor(seconds))
    return string.format('%d:%02d', math.floor(seconds / 60), math.mod(seconds, 60))
end

-- The armies by player name: faction and colour for the players whose games went apart.
local function Armies()
    local byName = {}
    local ok, armies = pcall(GetArmiesTable)
    for _, army in ok and armies and armies.armiesTable or {} do
        if army.nickname then
            byName[army.nickname] = army
        end
    end
    return byName
end

--- The dialog on screen (tests), or false.
function Current()
    return current
end

--- Opens the dialog for a desync at `beat` (the session's tick) with the engine's `lines` (the players whose games
--- went apart, then the recorder's dump). `onClosed(quiet)` runs when it goes: quiet when the box was ticked.
--- `replay` forces the replay case (tests); else the session says which.
function Open(beat, lines, onClosed, replay)
    if current then
        return current
    end
    -- a notice at the screen's top would read through this window's glass at large interface scales
    pcall(function() import('/scfa/modules/lua/ui/game/noticeglass.lua').Abort() end)
    if replay == nil then
        replay = SessionIsReplay() == true
    end
    local skin = Frame.Faction(UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef')
    local W, H = 680, replay and 600 or 560
    local L, R = 44, W - 44
    local frame = GetFrame(0)
    local root = Group(frame, 'desync layer')
    LayoutHelpers.FillParent(root, frame)
    root.Depth:Set(function() return frame.Depth() + 5000 end)
    root:DisableHitTest()
    local cover = Widgets.Modal(root, W * 0.8, H * 0.8, { bare = true, dim = '59000000' })
    local panel = cover.panel
    local dialog = { cover = cover, quiet = false, replay = replay }
    current = dialog
    Frame.Attach(panel, 'holo', skin, 0)
    local canvas = Glass.Canvas(panel, skin)
    canvas.Open(W, H)
    local T = canvas.T
    local Picture, Text, Area = canvas.Picture, canvas.Text, canvas.Area
    local list = {}

    local players, dump = {}, nil
    for _, line in lines or {} do
        local text = tostring(line)
        if string.sub(text, 1, 13) == 'Desync dump: ' then
            dump = string.sub(text, 14)
        else
            table.insert(players, text)
        end
    end
    local seconds = math.floor((beat or 0) / 10)
    local replayId = UIUtil.GetReplayId and UIUtil.GetReplayId() or nil
    local version = nil
    local okVersion, versionModule = pcall(import, '/lua/version.lua')
    if okVersion and versionModule.GetVersion then
        version = versionModule.GetVersion()
    end

    -- Title and what happened.
    local titleEn = replay and 'Replay Out of Step' or 'Desync Detected'
    local title = replay and LangUI.T('Replay Out of Step') or LangUI.T('Desync Detected')
    Text(list, W / 2, 47, title, 27, 'fff4fbfc', 'title', 'middle')
    Picture(list, W / 2 - 284, 47 - 9.18 - 9, 568, 18, 7, 'dtitle', function()
        return P.HoloTitle(T, W / 2, 47 - 27 * 0.34, 560, LangUI.WidthChars(title) * 27 * 0.3 + 30)
    end)
    local head = replay and LangUI.T('This replay no longer matches the recorded game.') or
        LangUI.T('The players’ games no longer agree.')
    local said = replay and { LangUI.T('From here the playback may show things that did not happen.'),
        LangUI.T('It usually means a different game version or mods than the match.'),
        LangUI.T('Go back to watch the match up to that point again.') } or
        { LangUI.T('From this point each player may see a different battle.'), LangUI.T('The game will most likely end on its own soon.'),
            LangUI.T('The replay keeps the moment it happened: its ID is below for a report.') }
    Picture(list, L - 2, 80, W - 84, 38, 3, 'dalert', function()
        return '<path d="' .. P.Box(L, 82, W - 88, 34, 5) .. '" fill="#ff5a4a" fill-opacity=".12" stroke="#ff5a4a" ' ..
            'stroke-opacity=".55"/><g transform="translate(' .. N(L + 12) .. ' 90)" fill="none" stroke="#ff8a7c" ' ..
            'stroke-width="2"><path d="M9 1L18 17H0Z" stroke-linejoin="round"/><path d="M9 7v5M9 14v1"/></g>'
    end)
    Text(list, L + 40, 104, head, 16, 'ffffd2cb', true)
    for i, line in said do
        Text(list, L, 148 + (i - 1) * 24, line, 16, 'ffe6f0f2')
    end

    -- Diagnostic info: a section heading over a dark box.
    local section = Text(list, L, 244, LangUI.T('Diagnostic info'), 14, Argb(T.glow), true)
    local px = Glass.Px()
    local hair = canvas.Solid(list, L, 239, 1, 1, 4, Argb(T.dim, 0.55))
    hair.Left:Set(function() return section.Right() + math.floor(14 * px) end)
    hair.Width:Set(function() return math.max(1, panel.Left() + math.floor(R * px) - hair.Left()) end)
    local by = 258
    Picture(list, L - 2, by - 2, W - 84, 164, 3, 'dbox', function()
        return '<path d="' .. P.Box(L, by, W - 88, 160, 6) .. '" fill="#04080a" fill-opacity=".66" stroke="#' .. T.dim ..
            '" stroke-opacity=".45"/>'
    end)
    local white = 'fff1f6f7'
    if replay then
        canvas.Fit(Text(list, L + 18, by + 32, LangUI.T('Playing with'), 14, Argb(T.soft)), 124)
        Text(list, L + 150, by + 32, LangUI.T('game version %s', tostring(version or '?')), 16, white, true)
    else
        canvas.Fit(Text(list, L + 18, by + 32, LangUI.T('Out of step'), 14, Argb(T.soft)), 124)
        local armies = Armies()
        local shown = math.min(2, table.getn(players))
        for i = 1, shown do
            local name = players[i]
            if i == shown and table.getn(players) > shown then
                name = LangUI.T('%s and %d more', name, table.getn(players) - shown)
            end
            local army = armies[players[i]]
            local y = by + 18 + (i - 1) * 26
            if army then
                -- the faction's sign in the player's colour, as the score panel shows it
                canvas.Sign(list, army.faction, army.color, L + 150, y, 16, 7)
            end
            Text(list, L + 174, by + 32 + (i - 1) * 26, name, 16, white, true)
        end
    end
    Text(list, L + 18, by + 102, LangUI.T('At'), 14, Argb(T.soft))
    Text(list, L + 150, by + 102, LangUI.T('Beat %s', tostring(beat or 0)), 16, white, true)
    Text(list, L + 262, by + 102, LangUI.T('game time %s', Clock(seconds)), 15, Argb(T.soft))
    Text(list, L + 18, by + 130, LangUI.T('Replay'), 14, Argb(T.soft))
    Text(list, L + 150, by + 130, replayId and tostring(replayId) or LangUI.T('not saved'), 16, white, true)

    -- Copy: the facts as text for a report.
    local report = titleEn .. '\nBeat ' .. tostring(beat or 0) .. ' (game time ' .. Clock(seconds) .. ')\n' ..
        (replay and '' or ('Out of step: ' .. table.concat(players, ', ') .. '\n')) ..
        'Replay ID: ' .. tostring(replayId or 'not saved') .. '\nGame version: ' .. tostring(version or '?') ..
        (dump and ('\nDesync dump: ' .. dump) or '')
    local copyLit = Picture(list, R - 104, by + 14, 90, 28, 9, 'dcopylit', function()
        return '<path d="' .. P.Box(R - 104, by + 14, 90, 28, 5) .. '" fill="#' .. T.glow .. '" opacity=".2"/>'
    end)
    copyLit:Hide()
    Picture(list, R - 106, by + 12, 94, 32, 8, 'dcopy', function()
        return '<path d="' .. P.Box(R - 104, by + 14, 90, 28, 5) .. '" fill="#04080a" fill-opacity=".7" stroke="#' ..
            T.dim .. '"/>'
    end)
    local copyText = canvas.Fit(Text(list, R - 59, by + 33, LangUI.T('Copy'), 14, Argb(T.core), true, 'middle'), 80)
    Area(list, R - 104, by + 14, 90, 28, 20, function(event)
        if event.Type == 'MouseEnter' then
            copyLit:Show()
        elseif event.Type == 'MouseExit' then
            copyLit:Hide()
        elseif event.Type == 'ButtonPress' and event.Modifiers.Left then
            local copied = rawget(_G, 'CopyToClipboard') and CopyToClipboard(report)
            copyText:SetText(copied ~= false and LangUI.T('Copied') or LangUI.T('Copy'))
            canvas.Fit(copyText, 80)
            LOG('DESYNC DIALOG: copied ' .. string.len(report) .. ' characters')
            return true
        end
    end)

    -- Don't tell me again: a lit square when ticked.
    local cy = replay and H - 104 or H - 52
    local quietText = replay and LangUI.T('Don’t tell me again for this replay') or LangUI.T('Don’t tell me any more')
    local boxes = {}
    for _, on in { false, true } do
        local lit = on
        boxes[on and 2 or 1] = Picture(list, L - 2, cy - 12, 22, 22, 8, 'dchk' .. (on and 'on' or ''), function()
            local s = '<path d="' .. P.Box(L, cy - 10, 18, 18, 3) .. '" fill="#' .. (lit and T.glow or '04080a') ..
                '" fill-opacity="' .. (lit and '.9' or '.6') .. '" stroke="#' .. (lit and T.core or T.dim) .. '"/>'
            if lit then
                s = s .. '<path d="M' .. N(L + 4) .. ' ' .. N(cy - 1) .. 'l4 4l7 -9" fill="none" stroke="#04090b" ' ..
                    'stroke-width="2.4"/>'
            end
            return s
        end)
    end
    boxes[2]:Hide()
    Text(list, L + 28, cy + 4, quietText, 15, Argb(T.text))
    Area(list, L - 4, cy - 15, LangUI.WidthChars(quietText) * 8.2 + 40, 26, 20, function(event)
        if event.Type == 'ButtonPress' and event.Modifiers.Left then
            dialog.quiet = not dialog.quiet
            if dialog.quiet then boxes[1]:Hide() boxes[2]:Show() else boxes[2]:Hide() boxes[1]:Show() end
            return true
        end
    end)

    function dialog:Close()
        if self.closed then
            return
        end
        self.closed = true
        if current == dialog then
            current = false
        end
        import('/scfa/modules/lua/ui/launcher/anim.lua').Leave(root)
        if onClosed then
            pcall(onClosed, self.quiet)
        end
    end
    cover.Close = function() dialog:Close() end

    -- The buttons: Keep Playing in a game; Go Back and Keep Watching in a replay.
    local function Button(x, w, label, size, act)
        canvas.Button(list, x, H - 82, w, 50, label, size, act)
    end
    if replay then
        local back = math.max(0, seconds - 30)
        Button(R - 440, 206, LangUI.T('Go Back to %s', Clock(back)), 18, function()
            dialog:Close()
            if rawget(_G, 'ReplaySeek') then
                ReplaySeek(back * 10)
            end
        end)
        Button(R - 220, 220, LangUI.T('Keep Watching'), 19, function() dialog:Close() end)
    else
        Button(R - 220, 220, LangUI.T('Keep Playing'), 19, function() dialog:Close() end)
    end
    LOG('DESYNC DIALOG: open (updated visuals), beat ' .. tostring(beat) .. (replay and ', replay' or ''))
    return dialog
end
