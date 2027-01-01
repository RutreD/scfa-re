-- Remastered UI look (Options > Interface): the sky of the game being played. A button beside the map's pings (FAF's
-- multifunction.lua, which the hook beside it calls from) opens a small window that picks the weather and the hour; a
-- right click on the button hides the weather or shows it again. Only this player sees it, and only in this game: the
-- options, the map and the lobby's host decide again in the next one (ren_WeatherHold, ren_DayNightHour).

local Dragger = import('/lua/maui/dragger.lua').Dragger
local Group = import('/lua/maui/group.lua').Group
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Tooltip = import('/lua/ui/game/tooltip.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
local Glass = import('/scfa/modules/lua/ui/remaster/glass.lua')
local Vector = import('/scfa/modules/lua/ui/remaster/vector.lua')

local P = Vector.Parts
local N = P.N
local Argb = Glass.Argb

local kUnits = 0.8 -- the design's pixels are screen pixels at UI scale 1.25
local W, H = 470, 250
local kPlace = 'scfa_sky_glass'
local kTouched = 'scfa_sky_touched' -- this window changed something the program keeps until it ends

-- What the chips pick: a value of ren_WeatherHold, an hour; -1 leaves it to the options, the map and the host.
local kWeathers = { { -1, Lang.Mark('Auto') }, { 0, Lang.Mark('None') }, { 1, Lang.Mark('Rain') }, { 2, Lang.Mark('Snow') },
    { 3, Lang.Mark('Thunderstorm') } }
local kHours = { { -1, Lang.Mark('Auto') }, { 8, Lang.Mark('Morning') }, { 12, Lang.Mark('Noon') },
    { 19, Lang.Mark('Evening') }, { 0, Lang.Mark('Night') } }

local weather, hour = -1, -1
local window = false
local button = false

--- Whether the engine has the switches and this look can draw the button.
function Available()
    return rawget(_G, 'ScfaUi_Svg') ~= nil and rawget(_G, 'GetEnvironment') ~= nil and
        import('/scfa/modules/lua/ui/interfacetext.lua').Supported('ren_WeatherHold') and
        import('/scfa/modules/lua/ui/remaster/remaster.lua').Enabled()
end

-- Direct3D 11 draws the time of day and no weather.
local function DrawsWeather()
    return rawget(_G, 'GetRenderFeatures') == nil or GetRenderFeatures().api ~= 'd3d11'
end

local function Touched()
    if not GetPreference(kTouched) then
        SetPreference(kTouched, true)
    end
end

--- A new game starts with what its options, its map and its host say, also after one that ended with a pick of ours.
function Reset()
    weather, hour = -1, -1
    if GetPreference(kTouched) then
        ConExecute('ren_WeatherHold -1')
        ConExecute('ren_DayNightHour -1')
        SetPreference(kTouched, false)
    end
end

local function Repaint()
    if window then
        window.Paint()
    end
    if button and not IsDestroyed(button) then
        button.Paint()
    end
end

function SetWeather(kind)
    weather = kind
    ConExecute('ren_WeatherHold ' .. kind)
    Touched()
    Repaint()
end

function SetHour(at)
    hour = at
    ConExecute('ren_DayNightHour ' .. at)
    Touched()
    Repaint()
end

--- The weather and the hour picked here, -1 each while they are left alone.
function Picked()
    return weather, hour
end

--- Hides the weather, or shows it again. Where neither the options, the map nor the host have any, showing it is rain.
function Toggle()
    if weather ~= 0 and GetEnvironment().weather ~= 'clear' then
        SetWeather(0)
        return
    end
    SetWeather(-1)
    ForkThread(function()
        WaitSeconds(0.2)
        if weather == -1 and GetEnvironment().weather == 'clear' then
            SetWeather(1)
        end
    end)
end

local function Clock(at)
    at = math.mod(at, 24)
    local whole = math.floor(at)
    return string.format('%02d:%02d', whole, math.floor((at - whole) * 60 + 0.01))
end

local function Place()
    local width, height = Widgets.FrameUnits()
    local w, h = W * kUnits, H * kUnits
    local saved = GetPreference(kPlace)
    local left, top = 250, 90 -- right of the map's buttons
    if type(saved) == 'table' and type(saved.left) == 'number' and type(saved.top) == 'number' then
        left, top = saved.left, saved.top
    end
    return math.max(0, math.min(left, width - w)), math.max(0, math.min(top, height - h))
end

function Close()
    if window then
        local root = window.root
        window = false
        if not IsDestroyed(root) then
            root:Destroy()
        end
        Repaint()
    end
end

--- The window: not modal, moved by its title band, its place kept.
function Open()
    if window then
        Close()
        return
    end
    local frame = GetFrame(0)
    local root = Group(frame, 'sky window')
    local px = Glass.Px()
    local left, top = Place()
    root.Width:Set(math.floor(W * px))
    root.Height:Set(math.floor(H * px))
    root.Left:Set(frame.Left() + LayoutHelpers.ScaleNumber(left))
    root.Top:Set(frame.Top() + LayoutHelpers.ScaleNumber(top))
    root.Depth:Set(frame:GetTopmostDepth() + 1)
    local skin = Frame.Faction(UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef')
    local canvas = Glass.Canvas(root, skin)
    local T = canvas.T
    local fixed, chips = {}, {}
    canvas.Glass(W, H, 14)
    canvas.Picture(fixed, -16, -16, W + 32, H + 32, 1, 'sky' .. W .. 'x' .. H, function()
        local d = P.Box(0, 0, W, H, 14)
        return P.Glass(d, 0.92) .. P.Tube(T, d, 1.5, 0.9) .. P.Hair(T, 18, 47, W - 18, 47, 0.55)
    end)
    canvas.Text(fixed, 22, 32, Lang.T('Weather and time'), 19, 'fff4fbfc', 'title')
    -- The whole window takes the mouse, so no click goes through to the world; its title band moves it.
    canvas.Area(fixed, 0, 0, W, H, 3, function(event)
        if event.Type == 'ButtonPress' and event.Modifiers.Left and event.MouseY < root.Top() + 46 * px then
            local dx, dy = event.MouseX - root.Left(), event.MouseY - root.Top()
            local dragger = Dragger()
            dragger.OnMove = function(self, x, y)
                if IsDestroyed(root) then
                    self:Destroy()
                    return
                end
                root.Left:Set(math.max(frame.Left(), math.min(x - dx, frame.Right() - root.Width())))
                root.Top:Set(math.max(frame.Top(), math.min(y - dy, frame.Bottom() - root.Height())))
            end
            dragger.OnRelease = function(self)
                if not IsDestroyed(root) then
                    SetPreference(kPlace, { left = LayoutHelpers.InvScaleNumber(root.Left() - frame.Left()),
                        top = LayoutHelpers.InvScaleNumber(root.Top() - frame.Top()) })
                end
                self:Destroy()
            end
            PostDragger(root:GetRootFrame(), event.KeyCode, dragger)
        end
        return event.Type == 'ButtonPress' or event.Type == 'ButtonDClick' or event.Type == 'WheelRotation'
    end)
    local cross = {}
    for i, color in { T.arrow, 'ffffff' } do
        local stroke = color
        cross[i] = canvas.Picture(fixed, W - 46, 8, 32, 32, 6, 'skycross', function()
            return '<path d="M' .. N(W - 37) .. ' 17l14 14m0 -14l-14 14" stroke="#' .. stroke ..
                '" stroke-width="2.4" fill="none"/>'
        end)
    end
    local Light = Glass.Lights(cross[1], cross[2])
    canvas.Area(fixed, W - 46, 8, 32, 32, 20, function(event)
        if event.Type == 'MouseEnter' then
            Light(true)
        elseif event.Type == 'MouseExit' then
            Light(false)
        elseif event.Type == 'ButtonPress' then
            Close()
            return true
        end
    end)._scfaLabel = 'close'

    canvas.Text(fixed, 22, 72, Lang.T('Weather'), 14, Argb(T.glow), true)
    canvas.Text(fixed, 22, 148, Lang.T('Time of day'), 14, Argb(T.glow), true)
    local clock = canvas.Text(fixed, W - 22, 148, '', 17, 'ffffffff', true, 'end')

    -- The hour's line: the whole day across, in quarters of an hour.
    local x0, wide, y0 = 30, W - 60, 172
    canvas.Picture(fixed, x0 - 6, y0 - 8, wide + 12, 22, 5, 'skyline', function()
        local s = '<path d="M' .. N(x0) .. ' ' .. N(y0) .. 'H' .. N(x0 + wide) .. '" stroke="#' .. T.dim ..
            '" stroke-width="2"/>'
        for at = 0, 24, 3 do
            s = s .. '<path d="M' .. N(x0 + wide * at / 24) .. ' ' .. N(y0 + 5) .. 'v' .. (math.mod(at, 6) == 0 and 6 or 3) ..
                '" stroke="#' .. T.dim .. '"/>'
        end
        return s
    end)
    local knob = canvas.Picture(fixed, x0 - 10, y0 - 12, 20, 24, 8, 'skyknob', function()
        return '<path d="M' .. N(x0 - 5) .. ' ' .. N(y0 - 10) .. 'h10l3 4v12l-3 4h-10l-3 -4v-12z" fill="#0b1113" stroke="#' ..
            T.core .. '" stroke-width="1.5"/><path d="M' .. N(x0) .. ' ' .. N(y0 - 5.5) .. 'V' .. N(y0 + 5.5) ..
            '" stroke="#' .. T.glow .. '" stroke-width="2.6"/>'
    end)
    local function ShowHour(at)
        clock:SetText(Clock(at))
        local along = math.floor((x0 + wide * math.mod(at, 24) / 24 - 10) * px)
        knob.Left:Set(function() return root.Left() + along end)
    end
    local function HourAt(mouseX)
        local share = math.max(0, math.min(1, (mouseX - root.Left() - x0 * px) / (wide * px)))
        return math.min(23.75, math.floor(share * 96 + 0.5) / 4)
    end
    canvas.Area(fixed, x0 - 12, y0 - 14, wide + 24, 30, 20, function(event)
        if event.Type == 'ButtonPress' and event.Modifiers.Left then
            SetHour(HourAt(event.MouseX))
            local dragger = Dragger()
            dragger.OnMove = function(self, x)
                if IsDestroyed(root) then
                    self:Destroy()
                elseif HourAt(x) ~= hour then
                    SetHour(HourAt(x))
                end
            end
            PostDragger(root:GetRootFrame(), event.KeyCode, dragger)
            return true
        end
    end)._scfaLabel = 'time of day'

    local function Row(y, entries, chosen, pick)
        local gap = 6
        local cell = (W - 44 - gap * (table.getn(entries) - 1)) / table.getn(entries)
        for i, entry in entries do
            local value = entry[1]
            canvas.Chip(chips, 22 + (i - 1) * (cell + gap), y, cell, Lang.T(entry[2]), value == chosen,
                function() pick(value) end)
        end
    end

    window = { root = root, canvas = canvas }
    local draws = DrawsWeather()
    if not draws then
        canvas.Text(fixed, 22, 101, Lang.T('Needs Direct3D 9, 12 or Vulkan'), 14, Argb(T.soft))
    end
    local shown = nil
    function window.Paint()
        if IsDestroyed(root) then
            return
        end
        ShowHour(hour >= 0 and hour or GetEnvironment().hour or 12)
        local state = weather .. '/' .. hour
        if state ~= shown then
            shown = state
            -- after the click that changed it, which may be on one of them
            ForkThread(function()
                if shown == state and not IsDestroyed(root) then
                    canvas.Clear(chips)
                    if draws then
                        Row(80, kWeathers, weather, SetWeather)
                    end
                    Row(198, kHours, hour, SetHour)
                end
            end)
        end
    end
    window.Paint()
    -- an hour that runs by itself moves the knob
    root:SetNeedsFrameUpdate(true)
    local since = 0
    root.OnFrame = function(self, delta)
        since = since + delta
        if since > 0.5 then
            since = 0
            if hour < 0 and window and window.root == root then
                ShowHour(GetEnvironment().hour or 12)
            end
        end
    end
    Repaint()
    return window
end

-- The button's sign on a 34 x 26 cell: a cloud before the sun with rain under it, struck through while the weather is
-- hidden.
local function Sign(T, hidden, lit)
    local color = lit and 'ffffff' or T.arrow
    return '<g fill="none" stroke="#' .. color .. '" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">' ..
        '<path d="M20.5 4.2V5.6M26.6 9.6H28M24.9 5.3L25.8 4.4M16.8 6.3a4.1 4.1 0 0 1 6.9 4.6"/>' ..
        '<path d="M10.6 17h10.6a3.4 3.4 0 0 0 .5 -6.7a5.4 5.4 0 0 0 -10.2 -1.1a4 4 0 0 0 -.9 7.8z"/>' ..
        (hidden and '<path d="M8 22.5L27 4.5" stroke="#ff6a55" stroke-width="2.2"/>' or
            '<path d="M12.5 19.8l-1 2.6M16.6 19.8l-1 2.6M20.7 19.8l-1 2.6"/>') .. '</g>'
end

--- Puts the button behind FAF's four ping buttons, which move to the left edge of the cells below them to make room;
--- `controls` is multifunction.lua's. Called again when the layout or the skin changes.
function Attach(controls)
    if button and not IsDestroyed(button) then
        button:Destroy()
    end
    button = false
    local pings = controls.pingBtns
    local last = pings and pings[table.getn(pings)]
    if not last or not Available() then
        Close()
        return
    end
    LayoutHelpers.AtLeftTopIn(pings[1], controls.bg, 3, 6)
    button = Group(controls.bg, 'weather button')
    button.Width:Set(last.Width)
    button.Height:Set(last.Height)
    LayoutHelpers.RightOf(button, last, -7)
    button.Depth:Set(last.Depth)
    local own = button
    local skin = Frame.Faction(UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef')
    local canvas = Glass.Canvas(button, skin)
    local T = canvas.T
    local looks = {}
    local over = false
    function button.Paint()
        canvas.Clear(looks)
        local px = Glass.Px()
        local w, h = own.Width() / px, own.Height() / px
        local hidden, lit = weather == 0, over or window and true or false
        local cw, ch = 36, 28
        local x, y = (w - cw) / 2, (h - ch) / 2
        local picture = canvas.Picture(looks, x - 4, y - 4, cw + 8, ch + 8, 2, 'skybtn' .. (hidden and 'h' or '') .. (lit and 'l' or ''),
            function()
                local d = P.Box(x, y, cw, ch, 5)
                return '<path d="' .. d .. '" fill="#05090b" fill-opacity=".85"/>' ..
                    (lit and '<path d="' .. d .. '" fill="#' .. T.glow .. '" fill-opacity=".28"/>' or '') ..
                    '<path d="' .. d .. '" fill="none" stroke="#' .. (lit and T.core or T.glow) .. '" stroke-opacity="' ..
                    (lit and '1' or '.75') .. '" stroke-width="1.5"/><g transform="translate(' .. N(x + 1) .. ' ' .. N(y + 1) .. ')">' ..
                    Sign(T, hidden, lit) .. '</g>'
            end)
        if controls.bg:IsHidden() then
            picture:Hide()
        end
    end
    button.HandleEvent = function(self, event)
        if event.Type == 'MouseEnter' then
            over = true
            self.Paint()
            PlaySound(Sound({ Cue = 'UI_Tab_Rollover_01', Bank = 'Interface' }))
        elseif event.Type == 'MouseExit' then
            over = false
            self.Paint()
        elseif event.Type == 'ButtonPress' or event.Type == 'ButtonDClick' then
            PlaySound(Sound({ Cue = 'UI_Tab_Click_01', Bank = 'Interface' }))
            if event.Modifiers.Right and DrawsWeather() then
                Toggle()
            else
                Open()
            end
            return true
        end
    end
    button._scfaLabel = 'weather and time'
    Tooltip.AddControlTooltip(button, { text = Lang.T('Weather and time'),
        body = Lang.T('Left click: pick the weather and the hour. Right click: hide or show the weather. Only you see it, and only in this game.') })
    button.Paint()
    if window then
        -- an open window takes the new skin's colours
        Close()
        Open()
    end
    return button
end

--- For tests.
function Parts()
    return button, window
end
