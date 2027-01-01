-- The score panel's frame counter for the Remastered UI look (Options > Interface): the frames per second and a small
-- line of the last frame times at the right end of the panel's map line, green, amber or red. A click opens the
-- engine's performance panel and closes it (moho/render/PerformancePanel.cpp). With the look off the counter shows
-- nothing.
--
-- The number is the frames of the last second divided by the time they took, as the panel's FPS is.

local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Group = import('/lua/maui/group.lua').Group
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Remaster = import('/scfa/modules/lua/ui/remaster/remaster.lua')
local Frame = import('/scfa/modules/lua/ui/remaster/frame.lua')
local T = import('/scfa/modules/lua/ui/launcher/lang.lua').T

local Scale = LayoutHelpers.ScaleNumber
local kPart = 0.25 -- seconds between two updates, and what one part of the counted second is long
local kParts = 4
local kLine = 30   -- frame times in the line
local kLineTop = 1 / 50 -- the line's full height, in seconds
local kGood, kFair, kBad = 'ff8fe06a', 'ffffc04a', 'ffff5a4a'

-- Green starts a little below 60: a display of 60 Hz gives 59 now and then, and the colour would flicker.
local function ColorFor(fps)
    return fps >= 55 and kGood or fps >= 28 and kFair or kBad
end

--- Counts frames: `Add(seconds)` takes each frame's time and answers true when `Rate` and `Line` have news.
function NewCounter()
    local counter = {}
    local parts, part = {}, 1          -- the counted second, in parts that are written over in turn
    local frames, seconds = 0, 0       -- the part being counted
    local times, at = {}, 0            -- the last frame times, written over in turn
    local line = {}

    counter.Add = function(delta)
        if not delta or delta <= 0 then
            return false
        end
        at = math.mod(at, kLine) + 1
        times[at] = delta
        frames, seconds = frames + 1, seconds + delta
        if seconds < kPart then
            return false
        end
        parts[part] = { frames, seconds }
        part = math.mod(part, kParts) + 1
        frames, seconds = 0, 0
        return true
    end

    --- The frames per second as a whole number.
    counter.Rate = function()
        local count, time = 0, 0
        for _, one in parts do
            count, time = count + one[1], time + one[2]
        end
        return time > 0 and math.floor(count / time + 0.5) or 0
    end

    --- The last frame times, the oldest first, and the line's full height for them: doubled up to 160 ms until all but
    --- the slowest one fit, so a game below 50 frames a second still shows a line.
    counter.Line = function()
        local n = table.getn(times)
        local worst, second = 0, 0
        for i = 1, n do
            local v = times[math.mod(at + i - 1, n) + 1]
            line[i] = v
            if v > worst then
                worst, second = v, worst
            elseif v > second then
                second = v
            end
        end
        local top = kLineTop
        while top < 0.16 and second > top do
            top = top * 2
        end
        return line, top
    end
    return counter
end

local function Text(parent, text, size, font, color)
    local t = UIUtil.CreateText(parent, text, size, font)
    t:SetColor(color)
    t:DisableHitTest()
    t.Depth:Set(function() return parent.Depth() + 3 end)
    return t
end

--- Puts the counter on `line`, the score panel's map line, which is inside `panel`, and answers it. It goes with the
--- line.
function Attach(line, panel)
    local m = Group(line)
    LayoutHelpers.SetDimensions(m, 77, 15)
    -- a ranked game's icon keeps the line's right end (FAF's score.lua)
    local ranked = line.RankedIcon
    m.Right:Set(function()
        return ranked and ranked.Left() - Scale(3) or line.Right() + Scale(2)
    end)
    LayoutHelpers.AtVerticalCenterIn(m, line)
    m.Depth:Set(function() return line.Depth() + 5 end)

    -- FAF clips the map's name 32 pixels before the line's end; beside the counter it ends before that
    local name = line.MapName
    local function NameEnd(on)
        if name then
            name.Right:Set(function() return on and m.Left() - Scale(4) or line.Right() - 32 end)
            name:SetClipToWidth(true)
        end
    end

    local parts = {}
    local frame = Frame.Attach(m, 'btn_off', UIUtil.GetCurrentSkinName(), 0)
    for _, cell in frame and frame.cells or {} do
        table.insert(parts, cell.bitmap)
    end
    local number = Text(m, '--', 11, Remaster.BoldFont(), kGood)
    number.Right:Set(function() return m.Right() - Scale(19) end)
    LayoutHelpers.AtVerticalCenterIn(number, m)
    table.insert(parts, number)
    local unit = Text(m, 'FPS', 7, UIUtil.bodyFont, 'ff8fb4bc')
    unit.Left:Set(function() return number.Right() + Scale(2) end)
    LayoutHelpers.AtVerticalCenterIn(unit, m, 1)
    table.insert(parts, unit)
    -- the line needs a renderer that draws shapes; without one the number stands alone
    local plot = Bitmap(m)
    plot:DisableHitTest()
    plot.Depth:Set(function() return m.Depth() + 3 end)
    LayoutHelpers.AtLeftTopIn(plot, m, 4, 3)
    LayoutHelpers.SetDimensions(plot, 28, 10)
    table.insert(parts, plot)

    local counter = NewCounter()
    local shown = nil
    local function Tick(delta)
        local news = counter.Add(delta)
        local on = Remaster.Enabled() and not panel:IsHidden()
        -- FAF shows the score's rows again now and then, which shows every child: hidden parts are hidden again
        if on ~= shown or (not on and not number:IsHidden()) then
            shown = on
            for _, one in parts do
                if on then one:Show() else one:Hide() end
            end
            -- hidden, it takes no mouse either: no tooltip and no click over the score's line
            if on then m:EnableHitTest() else m:DisableHitTest() end
            NameEnd(on)
        end
        if not on or not news then
            return
        end
        local fps = counter.Rate()
        local color = ColorFor(fps)
        number:SetText(tostring(fps))
        number:SetColor(color)
        if plot.SetPlot and ScfaUi_ShapesActive() then
            local times, top = counter.Line()
            plot:SetPlot(times, top, color, 1.05, nil, kLine)
        end
    end
    m.OnFrame = function(self, delta)
        local ok, why = pcall(Tick, delta)
        if not ok then
            self:SetNeedsFrameUpdate(false)
            WARN('The frame counter stops: ' .. tostring(why))
        end
    end
    m.HandleEvent = function(self, event)
        if event.Type == 'ButtonPress' and event.Modifiers.Left and shown then
            import('/lua/debug/uidebug.lua').ShowFPS()
            return true
        end
        return false
    end
    -- after HandleEvent, which it wraps
    import('/lua/ui/game/tooltip.lua').AddControlTooltip(m, { text = T('Frames per second'),
        body = T('Opens the performance panel, which shows what holds the game back.') })
    m:SetNeedsFrameUpdate(true)
    return m
end
