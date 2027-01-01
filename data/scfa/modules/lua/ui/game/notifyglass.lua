-- Remastered UI look (Options > Interface): FAF's Notify Management as the design draws it (windows.js notifySet()): the
-- switches for what the player sees of the allies' messages, and under them the player's own messages in groups that
-- fold, each typed over where it stands. What the switches do and where the messages are kept stay FAF's
-- (/lua/ui/notify); the customiser's hook gives this window the messages.

local Edit = import('/lua/maui/edit.lua').Edit
local Notify = import('/lua/ui/notify/notify.lua')
local NotifyOverlay = import('/lua/ui/notify/notifyoverlay.lua')
local Prefs = import('/lua/user/prefs.lua')
local Tooltip = import('/lua/ui/game/tooltip.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
local GlassWin = import('/scfa/modules/lua/ui/game/glasswin.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')

local P = Vector.Parts
local Argb = Glass.Argb

local kWidth, kHeight = 960, 820
local kLeft, kRight = 40, 920
local kField, kFieldWide = 330, 400 -- where a message stands, from the list's left
local kRow = 42
local kMaxChars = 60
local kText = 'ffe6f0f2'
local current = false

--- The groups in the order shown, with the sign of a faction's (0-based).
local kGroups = {
    { key = 'aeon', name = 'Aeon', faction = 1 },
    { key = 'uef', name = 'UEF', faction = 0 },
    { key = 'cybran', name = 'Cybran', faction = 2 },
    { key = 'seraphim', name = 'Seraphim', faction = 3 },
    { key = 'nomads', name = 'Nomads', faction = 4 },
    { key = 'experimentals', name = '<LOC notify_0014>Experimentals' },
    { key = 'tech', name = '<LOC notify_0017>Tech' },
    { key = 'other', name = '<LOC notify_0020>Other' },
}

-- { what of the profile switches it off, words, tooltip title and text }
local kSwitches = {
    { 'all', '<LOC notify_0029>Notify Enabled', '<LOC notify_0031>Toggle Notify', '<LOC notify_0032>Toggles all aspects of Notify functionality, leaving subsettings intact for when you want to re-enable the feature' },
    { 'acus', '<LOC notify_0011>ACUs', '<LOC notify_0012>Toggle ACUs', '<LOC notify_0013>Toggles showing ACU upgrade notifications from other players' },
    { 'experimentals', '<LOC notify_0014>Experimentals', '<LOC notify_0015>Toggle Experimentals', '<LOC notify_0016>Toggles showing Experimental-related notifications from other players' },
    { 'tech', '<LOC notify_0017>Tech', '<LOC notify_0018>Toggle Tech', '<LOC notify_0019>Toggles showing Tech-Upgrade-related notifications from other players' },
    { 'other', '<LOC notify_0020>Other', '<LOC notify_0021>Toggle Other', '<LOC notify_0022>Toggles showing miscellaneous notifications from other players' },
    { 'overlay', '<LOC notify_0023>Overlays', '<LOC notify_0024>Toggle Overlay', '<LOC notify_0025>Toggles showing ACU upgrade completion and ETA overlays' },
    { 'custom', '<LOC notify_0026>Show Custom', '<LOC notify_0027>Toggle Custom', '<LOC notify_0028>Toggles displaying custom messages from other players instead of default ones' },
}

--- The window on screen, or false.
function Current()
    return current
end

--- Takes down a window that failed while it was filled, so FAF's own can stand in for it.
function Abandon()
    if current then
        current.Abandon()
        current = false
    end
end

--- `messages` (by category, then by what the message is about) as the list's groups: { key, name, faction, entries },
--- each entry { category, source, name, text } by name. What `names` has no name for is left out, as in FAF's window,
--- and so is a faction `factions` doesn't know.
function Groups(messages, names, factions)
    local groups = {}
    for _, def in kGroups do
        if messages[def.key] and (not def.faction or factions[def.key]) then
            local entries = {}
            for source, text in messages[def.key] do
                if names[source] then
                    table.insert(entries, { category = def.key, source = source, name = names[source], text = text })
                end
            end
            if table.getn(entries) > 0 then
                table.sort(entries, function(a, b)
                    if a.name == b.name then
                        return a.source < b.source
                    end
                    return a.name < b.name
                end)
                table.insert(groups, { key = def.key, name = def.name, faction = def.faction, entries = entries })
            end
        end
    end
    return groups
end

--- Whether the profile has `what` of the switches on.
function IsOn(what)
    return not Prefs.GetFromCurrentProfile('Notify_' .. what .. '_disabled')
end

--- Switches `what` over, as FAF's button for it does.
function Switch(what)
    local off = IsOn(what)
    if what == 'all' then
        Notify.toggleNotifyPermanent(off)
    elseif what == 'overlay' then
        NotifyOverlay.toggleOverlay(off, false)
    elseif what == 'custom' then
        Notify.toggleCustomMessages(off)
    else
        Notify.toggleCategoryChat(what)
    end
end

--- Opens it over the battle. `o.Messages()` gives the messages as they stand, `o.names` what each is about in words,
--- `o.factions` the factions known, `o.Default(category, source)` a message's original text, `o.Change(category, source,
--- text)` keeps another one and `o.Reset()` puts all originals back; `o.OnClosed()` runs when the window is gone.
function Open(o)
    local win
    win = GlassWin.Open(GetFrame(0), kWidth, kHeight, '<LOC notify_0000>Notify Management', {
        name = 'glass notify',
        onEnter = function() win.Cancel() end,
        onCancel = function() o.OnClosed() end,
    })
    current = win
    local root, canvas, fixed, T = win.root, win.canvas, win.fixed, win.canvas.T
    local OnDestroy = root.OnDestroy
    root.OnDestroy = function(self)
        if current == win then
            current = false
        end
        OnDestroy(self)
    end
    win.open = {} -- the groups unfolded, by key
    win.editing = false

    local list, edit, field, groups
    local function Fill(keep)
        groups = Groups(o.Messages(), o.names, o.factions)
        win.items = {}
        for _, group in groups do
            table.insert(win.items, { h = kRow + 4, group = group })
            if win.open[group.key] then
                for _, entry in group.entries do
                    table.insert(win.items, { h = kRow, entry = entry })
                end
            end
        end
        list.Set(win.items, keep)
    end

    --- Folds or unfolds the group `key`.
    function win.Fold(key)
        win.Keep()
        win.open[key] = not win.open[key]
        Fill(true)
        if win.open[key] then
            for _, item in win.items do
                if item.entry and item.entry.category == key then
                    list.Bring(item) -- the first of its messages
                    return
                end
            end
        end
    end

    --- Ends the typing: keeps what was typed (nothing typed: the original), or not with `drop`.
    function win.Keep(drop)
        local entry = win.editing
        if not entry then
            return
        end
        win.editing = false
        local text = edit:GetText()
        edit:AbandonFocus()
        edit:Hide()
        if text == '' then
            text = o.Default(entry.category, entry.source)
        end
        if not drop and text ~= entry.text then
            o.Change(entry.category, entry.source, text)
        end
        Fill(true)
    end

    --- Types over the message of `item`.
    function win.Type(item)
        win.Keep()
        for _, other in win.items do -- drawn anew when another message was being typed
            if other.entry and other.entry.category == item.entry.category and other.entry.source == item.entry.source then
                item = other
            end
        end
        list.Bring(item)
        win.editing = item.entry
        if item.words then
            item.words:Hide()
        end
        win.Later(function()
            list.scroll.canvas.Pin(edit, kLeft + kField + 12, item.y + 11, kFieldWide - 24, 20)
        end)
        edit:Show()
        edit:SetText(item.entry.text)
        edit:AcquireFocus()
    end

    local function Row(canvas, shown, item, y)
        local L, R = kLeft, kRight
        item.y = y
        local lit = canvas.Solid(shown, L + 4, y, R - L - 24, item.h - 2, 1, Argb(T.glow, 0.1))
        lit:Hide()
        local function Lights(event)
            if event.Type == 'MouseEnter' then
                lit:Show()
            elseif event.Type == 'MouseExit' then
                lit:Hide()
            end
        end
        local group, entry = item.group, item.entry
        if group then
            local open = win.open[group.key]
            local cx, cy = L + 22, y + 21
            canvas.Picture(shown, cx - 9, cy - 9, 18, 18, 4, 'nfold' .. (open and 'o' or 'c'), function()
                return '<path d="M' .. P.N(cx) .. ' ' .. P.N(cy) .. (open and 'm-6 -3l6 6l6 -6' or 'm-3 -6l6 6l-6 6') ..
                    '" fill="none" stroke="#' .. T.arrow .. '" stroke-width="2"/>'
            end)
            local x = L + 42
            if group.faction then
                canvas.Sign(shown, group.faction, Argb(T.glow), x, y + 9, 24, 4)
                x = x + 34
            end
            canvas.Text(shown, x, y + 27, LOC(group.name), 17, 'fff4fbfc', 'title')
            canvas.Text(shown, R - 34, y + 27, tostring(table.getn(group.entries)), 14, Argb(T.soft), false, 'end')
            canvas.Area(shown, L + 4, y, R - L - 24, item.h - 2, 20, function(event)
                Lights(event)
                if (event.Type == 'ButtonPress' or event.Type == 'ButtonDClick') and event.Modifiers.Left then
                    PlaySound(Sound({ Cue = 'UI_Menu_MouseDown_Sml', Bank = 'Interface' }))
                    win.Fold(group.key)
                    return true
                end
            end)._scfaLabel = group.key
            return
        end
        local changed = entry.text ~= o.Default(entry.category, entry.source)
        win.Fit(canvas.Text(shown, L + 42, y + 26, '', 15.5, kText), entry.name, kField - 56)
        canvas.Picture(shown, L + kField - 1, y + 4, kFieldWide + 2, 32, 3, 'nfield', function()
            return '<path d="' .. P.Box(L + kField, y + 5, kFieldWide, 30, 5) .. '" fill="#04080a" fill-opacity=".75" stroke="#' ..
                T.dim .. '" stroke-opacity=".7"/>'
        end)
        item.words = canvas.Text(shown, L + kField + 12, y + 26, '', 15.5, 'ffffffff', true)
        win.Fit(item.words, entry.text, kFieldWide - 24)
        if win.editing and win.editing.category == entry.category and win.editing.source == entry.source then
            item.words:Hide()
        end
        canvas.Area(shown, L + 4, y, kField + kFieldWide, item.h - 2, 20, function(event)
            Lights(event)
            if event.Type == 'ButtonPress' and event.Modifiers.Left then
                win.Type(item)
                return true
            end
        end)._scfaLabel = entry.category .. ' ' .. entry.source
        if changed then
            local reset = canvas.Text(shown, R - 34, y + 26, LOC('<LOC _Reset>Reset'), 14, Argb(T.arrow), true, 'end')
            canvas.Area(shown, L + kField + kFieldWide + 12, y, R - 24 - (L + kField + kFieldWide + 12), item.h - 2, 20,
                function(event)
                    Lights(event)
                    if event.Type == 'MouseEnter' then
                        reset:SetColor('ffffffff')
                    elseif event.Type == 'MouseExit' then
                        reset:SetColor(Argb(T.arrow))
                    elseif event.Type == 'ButtonPress' and event.Modifiers.Left then
                        win.Keep(true)
                        o.Change(entry.category, entry.source, o.Default(entry.category, entry.source))
                        Fill(true)
                        return true
                    end
                end)._scfaLabel = 'reset ' .. entry.category .. ' ' .. entry.source
        end
    end

    win.Later(function()
        win.Head(kLeft, kRight, 104, LOC('<LOC scfa_notify_0001>Messages you get from your allies'))
        for i, def in kSwitches do
            local what = def[1]
            local x, y = kLeft + math.mod(i - 1, 4) * 222, 138 + math.floor((i - 1) / 4) * 40
            local switch
            local function Paint()
                switch.Set(IsOn(what))
                if what == 'all' then
                    switch.SetText(LOC(IsOn(what) and '<LOC notify_0029>Notify Enabled' or '<LOC notify_0030>Notify Disabled'))
                end
            end
            switch = win.Switch(x, y, LOC(def[2]), function()
                Switch(what)
                Paint()
            end, 150)
            Tooltip.AddControlTooltip(switch.area, { text = LOC(def[3]), body = LOC(def[4]) })
            Paint()
        end
        win.Head(kLeft, kRight, 226, LOC('<LOC scfa_notify_0002>Messages your allies get when you start or finish one of these'))
        list = win.List(fixed, kLeft - 4, 242, kRight - kLeft + 8, kHeight - 92 - 242, Row)
        win.list = list

        edit = Edit(list.scroll.canvas.panel)
        win.edit = edit
        list.scroll.canvas.Pin(edit, kLeft + kField + 12, 253, kFieldWide - 24, 20)
        list.scroll.canvas.Depth(edit, 24)
        edit:SetFont(UIUtil.titleFont, 15.5 * 0.8)
        edit:SetForegroundColor('ffffffff')
        edit:SetBackgroundColor('00000000')
        edit:SetHighlightForegroundColor('ff05090b')
        edit:SetHighlightBackgroundColor(Argb(T.glow))
        edit:SetCaretColor(Argb(T.core))
        edit:ShowBackground(false)
        edit:SetDropShadow(false)
        edit:SetMaxChars(kMaxChars)
        edit.OnEnterPressed = function()
            win.Keep()
            return true
        end
        edit.OnEscPressed = function()
            win.Keep(true)
            return true
        end
        edit:Hide()

        local y = kHeight - 74
        canvas.Button(fixed, kLeft, y, 230, 48, LOC('<LOC notify_0008>Default Preset'), 18, function()
            win.Keep()
            UIUtil.QuickDialog(root, '<LOC notify_0009>Are you sure you want to reset all messages to their defaults?',
                '<LOC _Yes>', function()
                    o.Reset()
                    Fill(true)
                end, '<LOC _No>', nil, nil, nil, true, { escapeButton = 2, enterButton = 1, worldCover = false })
        end, { inset = 6 })
        canvas.Button(fixed, kRight - 210, y, 210, 48, LOC('<LOC _Ok>Ok'), 18, function() win.Cancel() end, { inset = 6 })
    end)
    Fill()
    -- what is being typed is kept however the window is left
    local Close = win.Close
    win.Close = function(done)
        if not win.closed then
            win.Keep()
        end
        Close(done)
    end
    LOG('NOTIFY: open (updated visuals)')
    return win
end
