-- Remastered UI look (Options > Interface): what the design's full windows in a game share (windows.js fwin()): the
-- world dimmed, the notched glass window rising in the middle of the screen, its title, the cross that closes it, Enter
-- and Esc, and the fade as it goes. A window fills `win.canvas` (glass.lua) with its own contents.

local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Dragger = import('/lua/maui/dragger.lua').Dragger
local Group = import('/lua/maui/group.lua').Group
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local WrapText = import('/lua/maui/text.lua').WrapText
local Anim = import('/scfa/modules/lua/ui/launcher/anim.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
local Typing = import('/scfa/modules/lua/ui/typing.lua')
local UiScale = import('/scfa/modules/lua/ui/uiscale.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')

local P = Vector.Parts
local kUnits = 0.8 -- the design's pixels are screen pixels at UI scale 1.25
local kTitle = 26

--- Whether these windows can be drawn: the updated visuals are on and the engine draws the shapes.
function Available()
    return import('/scfa/modules/lua/ui/remaster/remaster.lua').Enabled() and rawget(_G, 'ScfaUi_Svg') ~= nil
end

local function Build(parent, W, H, title, win, o)
    local head = parent:GetRootFrame():GetTargetHead()
    local frame = GetFrame(head)
    local root = Group(parent, o.name or 'glass window')
    win.root = root
    LayoutHelpers.FillParent(root, frame)
    root.Depth:Set(frame:GetTopmostDepth() + 1)
    Anim.AttachOver(root)
    root.OnDestroy = function(self)
        for _, other in win.covers do
            if not IsDestroyed(other) then
                other:Destroy()
            end
        end
    end
    for other = 0, GetNumRootFrames() - 1 do
        if other ~= head then -- the second screen takes no orders meanwhile, as with FAF's dialogs
            local dark = Bitmap(GetFrame(other))
            dark:SetSolidColor(o.dim or '6b020507')
            LayoutHelpers.FillParent(dark, GetFrame(other))
            dark.Depth:Set(GetFrame(other):GetTopmostDepth() + 1)
            dark.HandleEvent = function() return true end
            table.insert(win.covers, dark)
        end
    end
    local style = o.style
    local cover = Widgets.Modal(root, W * kUnits, H * kUnits, { bare = not style, dim = o.dim or not style and '6b020507' or nil })
    local panel = cover.panel
    local skin = style and style.skin or Frame.Faction(UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef')
    if not style then
        Frame.Attach(panel, 'holo', skin, 0)
    end
    local canvas = Glass.Canvas(panel, skin, { wheel = function(event) return win.OnWheel and win.OnWheel(event) end, style = style })
    win.panel, win.canvas, win.W, win.H = panel, canvas, W, H
    win.fixed = {}
    if not style then
        canvas.Open(W, H)
    end
    win.px = Glass.Px() -- of this window: one fitted to a small screen has its own scale

    local T = canvas.T
    title = LOC(title)
    --- The title and the cross in `win.fixed`; a window that changed its size (`win.W`) clears the list and draws them again.
    function win.Top()
        if style then
            style.Top(win, title)
            return
        end
        local shown = canvas.Text(win.fixed, win.W / 2, 47, title, kTitle, 'fff4fbfc', 'title', 'middle')
        local half = shown.Width() / Glass.Px() / 2 + 24
        local wide = math.min(win.W - 170, 900)
        canvas.Picture(win.fixed, (win.W - wide) / 2 - 4, 29, wide + 8, 18, 5, 'wtitle' .. title, function()
            return P.HoloTitle(T, win.W / 2, 47 - kTitle * 0.34, wide, half)
        end)
        if o.stay then
            return
        end
        -- the cross at the top right
        local looks = {}
        for i, color in { T.arrow, 'ffffff' } do
            local stroke = color
            looks[i] = canvas.Picture(win.fixed, win.W - 60, 20, 38, 38, 6, 'wcross', function()
                return '<path d="M' .. P.N(win.W - 49) .. ' 31l16 16m0 -16l-16 16" stroke="#' .. stroke ..
                    '" stroke-width="2.6" fill="none"/>'
            end)
        end
        local Light = Glass.Lights(looks[1], looks[2])
        canvas.Area(win.fixed, win.W - 60, 20, 38, 38, 20, function(event)
            if event.Type == 'MouseEnter' then
                Light(true)
            elseif event.Type == 'MouseExit' then
                Light(false)
            elseif event.Type == 'ButtonPress' and event.Modifiers.Left then
                win.Cancel()
                return true
            end
        end)._scfaLabel = 'close'
    end
    win.Top()
    if o.stay then
        cover.Close = function() end
        UIUtil.MakeInputModal(root, function() win.Enter() end, function() end)
        return root
    end
    cover.Close = function() win.Cancel() end
    UIUtil.MakeInputModal(root, function() win.Enter() end, function() win.Cancel() end)
    return root
end

--- What the windows are filled with besides the canvas's own parts. All of it is added in `win.Later`.
local function Parts(win)
    local canvas, fixed, T = win.canvas, win.fixed, win.canvas.T
    local px = win.px

    -- `text` cut to `wide` design pixels, with dots.
    function win.Fit(control, text, wide)
        control:SetText(text)
        while control.Width() > wide * px and STR_Utf8Len(text) > 1 do
            text = STR_Utf8SubString(text, 1, STR_Utf8Len(text) - 1)
            control:SetText(text .. '..')
        end
    end

    --- A section's heading from x0 with a hairline to x1, its baseline at y.
    function win.Head(x0, x1, y, label)
        local text = canvas.Text(fixed, x0, y, label, 14, Glass.Argb(T.glow), true)
        local from = x0 + text.Width() / px + 14
        canvas.Picture(fixed, from - 1, y - 6, x1 - from + 2, 3, 5, 'whead', function()
            return P.Hair(T, from, y - 4.5, x1, y - 4.5, 0.55)
        end)
    end

    --- A switch with its words, its middle at y; a click calls `onSwitch(on)` with the other state. `wide` is
    --- their room: longer words get smaller, then are cut. Returns Set(on), SetText(text) and SetHidden(hidden).
    function win.Switch(x, y, label, onSwitch, wide)
        local looks, on, hidden = {}, false, false
        for i, state in { true, false } do
            local lit = state
            looks[i] = canvas.Picture(fixed, x - 6, y - 18, 56, 34, 6, 'wswitch', function()
                local d = P.Box(x, y - 12, 44, 22, 5)
                return (lit and '<path d="' .. d .. '" fill="#' .. T.glow .. '" opacity=".4" filter="blur(3.4)"/>' or '') ..
                    '<path d="' .. d .. '" fill="#' .. (lit and T.glow or '04080a') .. '" fill-opacity="' ..
                    (lit and '.5' or '.7') .. '" stroke="#' .. (lit and T.core or T.dim) .. '"/><path d="' ..
                    P.Box(x + (lit and 25 or 3), y - 9, 16, 16, 3) .. '" fill="#' .. (lit and 'ffffff' or T.soft) .. '"/>'
            end)
        end
        local words = canvas.Text(fixed, x + 56, y + 5, label, 15.5, 'ffe6f0f2')
        local function Words(text)
            words:SetText(text)
            if wide then
                canvas.Fit(words, wide)
                win.Fit(words, text, wide)
            end
        end
        Words(label)
        local function Paint()
            looks[1]:SetHidden(hidden or not on)
            looks[2]:SetHidden(hidden or on)
            words:SetHidden(hidden)
        end
        local area = canvas.Area(fixed, x - 6, y - 17, (wide or words.Width() / px) + 70, 32, 20, function(event)
            if event.Type == 'MouseEnter' then
                words:SetColor('ffffffff')
            elseif event.Type == 'MouseExit' then
                words:SetColor('ffe6f0f2')
            elseif (event.Type == 'ButtonPress' or event.Type == 'ButtonDClick') and not hidden then
                onSwitch(not on)
                return true
            end
        end)
        area._scfaLabel = label
        Paint()
        return {
            area = area,
            Set = function(state) on = state and true or false Paint() end,
            SetText = function(text) area._scfaLabel = text Words(text) end,
            SetHidden = function(state) hidden = state and true or false Paint() end,
        }
    end

    --- A slider of whole numbers `from` .. `to` over `w` pixels from x, its line at y and the number with `unit` to its
    --- right; a click or a drag calls `onSet(value)`. Returns Set(value).
    function win.Slider(x, y, w, from, to, unit, onSet)
        local value
        canvas.Solid(fixed, x, y - 1, w, 2, 4, Glass.Argb(T.dim, 0.7))
        local glow = canvas.Solid(fixed, x, y - 3, w, 6, 5, Glass.Argb(T.glow, 0.28))
        local line = canvas.Solid(fixed, x, y - 1, w, 2, 6, Glass.Argb(T.core, 1))
        local knob = canvas.Picture(fixed, x - 10, y - 12, 20, 24, 8, 'wknob', function()
            return '<path d="M' .. P.N(x - 5) .. ' ' .. P.N(y - 10) .. 'h10l3 4v12l-3 4h-10l-3 -4v-12z" fill="#0b1113" ' ..
                'stroke="#' .. T.core .. '" stroke-width="1.5"/>'
        end)
        local number = canvas.Text(fixed, x + w + 66, y + 5.5, '', 15.5, 'ffffffff', true, 'end')
        local area
        local function Set(to2)
            if to2 == value then
                return
            end
            value = to2
            local along = math.floor(w * px * math.max(0, math.min(1, (value - from) / (to - from))))
            local middle = math.floor(knob.Width() / 2)
            knob.Left:Set(function() return glow.Left() + along - middle end)
            glow.Width:Set(math.max(1, along))
            line.Width:Set(math.max(1, along))
            number:SetText(value .. unit)
        end
        local function At(mouseX)
            local share = (mouseX - glow.Left()) / (w * px)
            local v = math.max(from, math.min(to, math.floor(from + share * (to - from) + 0.5)))
            if v ~= value then
                onSet(v)
            end
        end
        area = canvas.Area(fixed, x - 10, y - 16, w + 20, 32, 20, function(event)
            if event.Type == 'ButtonPress' then
                At(event.MouseX)
                local dragger = Dragger()
                dragger.OnMove = function(self, mouseX)
                    if win.closed then
                        self:Destroy()
                    else
                        At(mouseX)
                    end
                end
                PostDragger(win.root:GetRootFrame(), event.KeyCode, dragger)
                return true
            end
        end)
        return { area = area, At = At, Set = Set }
    end

    --- `text` in lines at most `wide` design pixels long, in the font of the text control `sample`.
    function win.Wrap(text, wide, sample)
        return WrapText(text or '', wide * px, function(line) return sample:GetStringAdvance(line) end)
    end

    --- `text` over several lines `step` apart in the list `parts`, the first one's baseline at y; what doesn't fit into
    --- `most` lines ends in dots. Returns the baseline after the last.
    function win.Words(parts, x, y, wide, text, size, color, step, most, face)
        local first = canvas.Text(parts, x, y, '', size, color, face)
        local lines = win.Wrap(text, wide, first)
        local count = table.getn(lines)
        for i = 1, math.min(count, most) do
            local control = i == 1 and first or canvas.Text(parts, x, y + (i - 1) * step, '', size, color, face)
            control:SetText(lines[i])
            if i == most and count > most then
                win.Fit(control, lines[i] .. ' ' .. lines[i + 1], wide)
            end
        end
        return y + math.max(1, math.min(count, most)) * step
    end

    --- A list in the box x, y, w, h of the list `parts` that scrolls (glass.lua ScrollArea). Every item is a table with
    --- its height `h`; `paint(canvas, shown, item, y)` adds its parts to `shown` with its top at y, on the canvas that
    --- moves with the list. Returns Set(items, keep), which starts at the top unless `keep`, and Bring(item).
    function win.List(parts, x, y, w, h, paint)
        local list = { items = {} }
        local shown = {}
        canvas.Picture(parts, x - 2, y - 2, w + 4, h + 4, 2, 'wlist', function()
            return '<path d="' .. P.Box(x, y, w, h, 8) .. '" fill="#04080a" fill-opacity=".62" stroke="#' .. T.dim ..
                '" stroke-opacity=".4"/>'
        end)
        list.scroll = canvas.ScrollArea(parts, x + 2, y + 3, w - 4, h - 6, 3, {
            wheelStep = 96, consumeWheel = true, bar = { bx = x + w - 9, b0 = y + 10, bh = h - 20 },
        })
        function list.Set(items, keep)
            win.Later(function()
                list.items = items
                canvas.Clear(shown)
                local at = 4
                for _, item in items do
                    item.at = at
                    paint(list.scroll.canvas, shown, item, y + 3 + at)
                    at = at + item.h
                end
                list.scroll:SetContentHeight(at + 4, not keep)
            end)
        end
        --- Scrolls so that `item` is in view.
        function list.Bring(item)
            list.scroll:EnsureVisible(item.at - 4, item.h + 8)
        end
        return list
    end
end

--- Opens a window of `W` x `H` design pixels over `parent` with `title`. `o.onEnter()` runs on Enter, `o.onCancel()` once
--- when the player leaves it (Esc, the cross, win.Cancel()), `o.dim` is the cover's colour, `o.name` the root's name;
--- `o.stay` leaves the cross out and Esc does nothing; `o.style` draws it in the menus' look (launcher/menuglass.lua).
--- Returns the window: `root`, `panel`, `canvas`, `fixed` (a list for parts that stay), and
---   Cancel()        leaves it as Esc does
---   Close(done)     fades it out, then destroys it and calls `done`; a second call does nothing
---   Abandon()       destroys it at once: one that failed while it was filled, which takes every click
---   Later(paint)    runs `paint`, which adds parts after the window was opened (they keep its scale)
---   Head, Switch, Slider, Words, List  parts most windows have (above)
---   OnWheel(event)  set by the caller: a wheel turn no part of the window used
function Open(parent, W, H, title, o)
    o = o or {}
    local win = { closed = false, covers = {} }
    local GiveKeysBack = Typing.Take(parent)
    function win.Close(done)
        if win.closed then
            return
        end
        win.closed = true
        RemoveInputCapture(win.root) -- the game takes keys again at once, not after the fade
        Anim.Leave(win.root)
        GiveKeysBack()
        if done then
            done()
        end
    end
    function win.Abandon()
        win.closed = true
        if win.root and not IsDestroyed(win.root) then
            RemoveInputCapture(win.root)
            win.root:Destroy()
        end
        GiveKeysBack()
    end
    function win.Cancel()
        if not win.closed then
            win.Close(o.onCancel)
        end
    end
    function win.Enter()
        if not win.closed and o.onEnter then
            o.onEnter()
        end
    end
    function win.Later(paint)
        UiScale.AddFitted(win.root, paint)
    end
    local ok, why = pcall(function()
        UiScale.Fitted(W * kUnits + 24, H * kUnits + 24, function()
            return Build(parent, W, H, title, win, o)
        end)
        Parts(win)
    end)
    if not ok then
        win.Abandon()
        error(why, 0)
    end
    return win
end
