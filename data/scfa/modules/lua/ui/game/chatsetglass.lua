-- Remastered UI look (Options > Interface): FAF's chat settings as the design draws them (windows.js chatSet()): the
-- colour of each kind of message, the size, the time to fade and the window's opacity, five switches, the players to
-- mute, and a sample of the chat with the choices as they stand. The choices are FAF's draft (ChatConfigModel.Pending),
-- changed and saved by its controller, so a mute typed in the chat shows here too.

local Dragger = import('/lua/maui/dragger.lua').Dragger
local LazyVarDerive = import('/lua/lazyvar.lua').Derive
local Model = import('/lua/ui/game/chat/config/ChatConfigModel.lua')
local Controller = import('/lua/ui/game/chat/config/ChatConfigController.lua')
local ChatUtils = import('/lua/ui/game/chat/ChatUtils.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')
local GlassWin = import('/scfa/modules/lua/ui/game/glasswin.lua')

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
    Mark = function(text) return text end,
}

local P = Vector.Parts
local Argb = Glass.Argb

local kWidth, kHeight = 920, 760
local kLeft, kMid = 40, 470 -- the two columns
local kMuteRows = 4 -- of two players each
local current = false

local kColors = {
    { Model.KeyAllColor, LangUI.Mark('All') },
    { Model.KeyAlliesColor, LangUI.Mark('Allies') },
    { Model.KeyPrivColor, LangUI.Mark('Private') },
    { Model.KeyLinkColor, LangUI.Mark('Links') },
    { Model.KeyNotifyColor, LangUI.Mark('Notify') },
}
local kSwitches = {
    { Model.KeySendType, LangUI.Mark('Default recipient: allies') },
    { Model.KeyFeedBackground, LangUI.Mark('Show feed background') },
    { Model.KeyLinks, LangUI.Mark('Show camera links') },
    { Model.KeyMuteSharedUnits, LangUI.Mark('Mute unit sharing messages') },
    { Model.KeyMuteSharedResources, LangUI.Mark('Mute resource sharing messages') },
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

--- The other players who can be muted, in the order of their armies: { id, name, color }.
function Players(armies)
    local list = {}
    for id, army in armies and armies.armiesTable or {} do
        if not army.civilian and id ~= armies.focusArmy and army.nickname then
            table.insert(list, { id = id, name = army.nickname, color = army.color })
        end
    end
    table.sort(list, function(a, b) return a.id < b.id end)
    return list
end

--- Opens it. `onClosed()` runs when it is gone, by Ok, Cancel, the cross or Esc.
function Open(onClosed)
    local win
    win = GlassWin.Open(GetFrame(0), kWidth, kHeight, LangUI.T('Chat Settings'), {
        name = 'glass chat settings',
        onEnter = function() win.Ok() end,
        onCancel = function()
            Controller.Cancel()
            onClosed()
        end,
    })
    current = win
    local root, canvas, fixed = win.root, win.canvas, win.fixed
    local observer
    local OnDestroy = root.OnDestroy
    root.OnDestroy = function(self)
        if current == win then
            current = false
        end
        if observer then
            observer:Destroy()
        end
        OnDestroy(self)
    end
    win.Ok = function()
        if not win.closed then
            Controller.Apply()
            win.Close(onClosed)
        end
    end

    win.Later(function()
        local T = canvas.T
        local paints = {} -- each takes the draft and shows its own part of it
        local L, R = kLeft, kWidth - kLeft
        local kText = 'ffe6f0f2'

        win.Head(L, kMid - 34, 104, LangUI.T('Message colours'))
        for i, def in kColors do
            local key, y = def[1], 138 + (i - 1) * 40
            canvas.Fit(canvas.Text(fixed, L, y + 5, LangUI.T(def[2]), 16, kText), 90)
            local rings = {}
            for j, color in ChatUtils.ColorPalette do
                local index, x = j, L + 96 + (j - 1) * 36
                canvas.Picture(fixed, x - 1, y - 13, 30, 26, 5, 'ccolor' .. color, function()
                    return '<path d="' .. P.Box(x, y - 12, 28, 24, 5) .. '" fill="#' .. string.sub(color, 3) ..
                        '" fill-opacity=".7" stroke="#04080a"/>'
                end)
                rings[j] = canvas.Picture(fixed, x - 3, y - 15, 34, 30, 6, 'cring' .. color, function()
                    return '<path d="' .. P.Box(x, y - 12, 28, 24, 5) .. '" fill="#' .. string.sub(color, 3) ..
                        '" stroke="#ffffff" stroke-width="2.4"/>'
                end)
                canvas.Area(fixed, x - 3, y - 15, 34, 30, 20, function(event)
                    if event.Type == 'ButtonPress' then
                        Controller.SetOption(key, index)
                        return true
                    end
                end)._scfaLabel = key .. index
            end
            table.insert(paints, function(draft)
                for j, ring in rings do
                    ring:SetHidden(draft[key] ~= j)
                end
            end)
        end

        win.Head(L, kMid - 34, 358, LangUI.T('Size and time'))
        local function Slide(y, label, key, range, unit, scale)
            canvas.Fit(canvas.Text(fixed, L, y + 5, label, 16, kText), 120)
            local slider = win.Slider(L + 130, y, 190, range.Min, range.Max, unit, function(value)
                Controller.SetOption(key, value / scale)
            end)
            table.insert(paints, function(draft)
                slider.Set(math.floor(draft[key] * scale + 0.5))
            end)
        end
        Slide(391, LangUI.T('Font size'), Model.KeyFontSize, Model.FontSizeRange, '', 1)
        Slide(435, LangUI.T('Fades after'), Model.KeyFadeTime, Model.FadeTimeRange, ' s', 1)
        Slide(479, LangUI.T('Window'), Model.KeyWinAlpha, Model.WinAlphaSliderRange, ' %', 100)

        win.Head(kMid, R, 104, LangUI.T('Behaviour'))
        for i, def in kSwitches do
            local key = def[1]
            local switch = win.Switch(kMid, 138 + (i - 1) * 40, LangUI.T(def[2]), function(on)
                Controller.SetOption(key, on)
            end, R - kMid - 56)
            table.insert(paints, function(draft) switch.Set(draft[key]) end)
        end

        -- The players: two a row, the wheel for more than fit.
        local players, first = Players(GetArmiesTable()), 0
        local more = table.getn(players) - kMuteRows * 2
        win.Head(kMid, more > 0 and R - 130 or R, 358, LangUI.T('Muted players'))
        if table.getn(players) == 0 then
            canvas.Text(fixed, kMid, 396, LangUI.T('Nobody else is in this game'), 15, Argb(T.soft))
        end
        local cells = {}
        for i = 1, math.min(kMuteRows * 2, table.getn(players)) do
            local cell = {}
            cell.switch = win.Switch(kMid + math.mod(i - 1, 2) * 206, 392 + math.floor((i - 1) / 2) * 36, '', function(on)
                Controller.SetMuted(cell.player.id, on)
            end, 146)
            cells[i] = cell
        end
        local function PaintPlayers(draft)
            for i, cell in cells do
                cell.player = players[first * 2 + i]
                cell.switch.SetHidden(not cell.player)
                if cell.player then
                    cell.switch.SetText(cell.player.name)
                    cell.switch.Set(draft.muted and draft.muted[cell.player.id])
                end
            end
        end
        table.insert(paints, PaintPlayers)
        win.OnWheel = function(event)
            local most = math.max(0, math.ceil(table.getn(players) / 2) - kMuteRows)
            local to = math.max(0, math.min(most, first + (event.WheelRotation > 0 and -1 or 1)))
            if to ~= first then
                first = to
                PaintPlayers(Model.GetSingleton().Pending())
            end
            return true
        end
        if more > 0 then
            canvas.Text(fixed, R, 358, LangUI.T('scroll for %d more', more), 13, Argb(T.soft), false, 'end')
        end

        -- What the chat will look like.
        local sy, sample = 550, {}
        canvas.Picture(fixed, L - 8, sy - 16, kWidth - 64, 112, 5, 'csample', function()
            return '<path d="' .. P.Box(L - 6, sy - 14, kWidth - 68, 108, 7) .. '" fill="none" stroke="#' .. T.dim ..
                '" stroke-opacity=".5"/>'
        end)
        table.insert(paints, function(draft)
            local size, alpha = draft.font_size, draft.win_alpha
            local look = size .. ':' .. alpha .. ':' .. draft.all_color .. ':' .. draft.allies_color .. ':' .. draft.notify_color
            if look == win.sampled then
                return
            end
            win.sampled = look
            win.Later(function()
                canvas.Clear(sample)
                canvas.Solid(sample, L - 6, sy - 14, kWidth - 68, 108, 4, Argb('04080a', 0.2 + alpha * 0.7))
                canvas.Text(sample, L + 8, sy + 8, LangUI.T('Sample'), 12.5, Argb(T.glow), true)
                local big = size / 0.8 -- the chat's size is in the interface's units, the window's in the design's
                for i, line in {
                    { LangUI.T('Player 2 to all:'), LangUI.T('good luck, have fun'), draft.all_color, 'ffff7847' },
                    { LangUI.T('Player 4 to allies:'), LangUI.T('I take the north mexes'), draft.allies_color, 'ffeebf3a' },
                    { LangUI.T('Player 4 to allies:'), LangUI.T('T3 Engineering started'), draft.notify_color, 'ffeebf3a' },
                } do
                    local x, y = L + 90, sy + 9 + (i - 1) * (big + 6)
                    local who = canvas.Text(sample, x, y, line[1], big, line[4], true)
                    canvas.Text(sample, x + who.Width() / Glass.Px() + 8, y, line[2], big, ChatUtils.ColorPalette[line[3]])
                end
            end)
        end)

        local y, w = kHeight - 78, 196
        local x = kWidth / 2 - (w * 4 + 42) / 2
        for i, def in {
            { LOC('<LOC _Apply>Apply'), function()
                Controller.Apply()
                import('/lua/ui/game/chat/ChatInterface.lua').Open()
            end },
            { LOC('<LOC _Reset>Reset'), function() Controller.Reset() end },
            { LOC('<LOC _Ok>Ok'), function() win.Ok() end },
            { LOC('<LOC _Cancel>Cancel'), function() win.Cancel() end },
        } do
            canvas.Button(fixed, x + (i - 1) * (w + 14), y, w, 48, def[1], 18, def[2], { inset = 6 })
        end

        observer = LazyVarDerive(Model.GetSingleton().Pending, function(pending)
            local draft = table.merged(Model.GetDefaults(), pending())
            for _, paint in paints do
                paint(draft)
            end
        end)
    end)
    LOG('CHAT SETTINGS: open (updated visuals)')
    return win
end
