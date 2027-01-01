
-- Remastered UI look (Options > Interface): the hover tooltips in the design's glass. FAF builds and sizes the tooltip
-- as before; with the option on its black body and grey frame turn clear and a glass plate with rounded corners and a
-- dim faction rim takes exactly the place they covered, so no tooltip grows. The pieces are four fixed corners and
-- solid strips, so the pictures stay four however many tooltip sizes a game shows.
do
    local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
    local kRadius = 3
    local kBody = 'f0060b0e'

    local function Palette()
        local skin = UIUtil.GetCurrentSkinName and UIUtil.GetCurrentSkinName() or 'uef'
        return import('/scfa/modules/lua/ui/remaster/vector.lua').Palette(skin)
    end

    local function Wanted()
        return rawget(_G, 'ScfaUi_Corner') ~= nil and import('/scfa/modules/lua/ui/remaster/remaster.lua').Enabled()
    end

    local function Piece(tooltip, color, texture)
        local b = Bitmap(tooltip)
        if texture then
            b:SetTexture(texture)
        else
            b:SetSolidColor(color)
        end
        b:DisableHitTest()
        b.Depth:Set(function() return tooltip.Depth() - 1 end)
        return b
    end

    local function Span(b, left, top, right, bottom)
        b.Left:Set(left)
        b.Top:Set(top)
        b.Width:Set(function() return math.max(0, right() - left()) end)
        b.Height:Set(function() return math.max(0, bottom() - top()) end)
    end

    -- The glass plate over the rectangle `left`, `top`, `right`, `bottom` (functions, screen pixels).
    local function Plate(tooltip, T, left, top, right, bottom)
        local r = math.max(2, math.floor(LayoutHelpers.ScaleNumber(kRadius) + 0.5))
        local rim = 'c0' .. T.dim
        local corner = ScfaUi_Corner
        local function Plus(f, n) return function() return f() + n end end
        local pieces = {}
        local function Add(color, texture, l, t, rr, bb)
            local b = Piece(tooltip, color, texture)
            Span(b, l, t, rr, bb)
            table.insert(pieces, b)
        end
        -- corners: 0 top left, then clockwise
        Add(nil, corner(0, r, kBody, rim, 1), left, top, Plus(left, r), Plus(top, r))
        Add(nil, corner(1, r, kBody, rim, 1), Plus(right, -r), top, right, Plus(top, r))
        Add(nil, corner(2, r, kBody, rim, 1), Plus(right, -r), Plus(bottom, -r), right, bottom)
        Add(nil, corner(3, r, kBody, rim, 1), left, Plus(bottom, -r), Plus(left, r), bottom)
        -- rim between the corners
        Add(rim, nil, Plus(left, r), top, Plus(right, -r), Plus(top, 1))
        Add(rim, nil, Plus(left, r), Plus(bottom, -1), Plus(right, -r), bottom)
        Add(rim, nil, left, Plus(top, r), Plus(left, 1), Plus(bottom, -r))
        Add(rim, nil, Plus(right, -1), Plus(top, r), right, Plus(bottom, -r))
        -- the body inside the rim
        Add(kBody, nil, Plus(left, r), Plus(top, 1), Plus(right, -r), Plus(bottom, -1))
        Add(kBody, nil, Plus(left, 1), Plus(top, r), Plus(left, r), Plus(bottom, -r))
        Add(kBody, nil, Plus(right, -r), Plus(top, r), Plus(right, -1), Plus(bottom, -r))
        return pieces
    end

    local fafCreateToolTip = CreateToolTip
    function CreateToolTip(parent, text)
        local tooltip = fafCreateToolTip(parent, text)
        if tooltip and Wanted() then
            local ok, why = pcall(function()
                local T = Palette()
                local bg = tooltip.bg
                -- FAF shows its title fill two pixels wider than the text and its frame a pixel above and below
                Plate(tooltip, T, bg.Left, function() return tooltip.Top() - 1 end, bg.Right,
                    function() return tooltip.Bottom() + 1 end)
                bg:SetSolidColor('00000000')
                tooltip.border:SetSolidColor('00000000')
                tooltip:SetColor('ff' .. T.core)
            end)
            if not ok then
                WARN('scfa-re tooltip: ' .. tostring(why))
            end
        end
        return tooltip
    end

    local fafCreateExtendedToolTip = CreateExtendedToolTip
    function CreateExtendedToolTip(parent, text, desc, width, padding, descFontSize, textFontSize)
        local tooltip = fafCreateExtendedToolTip(parent, text, desc, width, padding, descFontSize, textFontSize)
        if tooltip and Wanted() then
            local ok, why = pcall(function()
                local T = Palette()
                -- FAF's frame is a pixel outside the tooltip on every side
                Plate(tooltip, T, function() return tooltip.Left() - 1 end, function() return tooltip.Top() - 1 end,
                    function() return tooltip.Right() + 1 end, function() return tooltip.Bottom() + 1 end)
                tooltip:SetSolidColor('00000000')
                tooltip.extborder:SetSolidColor('00000000')
                if tooltip.bg then
                    tooltip.bg:SetSolidColor('24' .. T.glow)
                    local hair = Piece(tooltip, '80' .. T.dim)
                    hair.Depth:Set(function() return tooltip.bg.Depth() end)
                    Span(hair, tooltip.bg.Left, function() return tooltip.bg.Bottom() - 1 end, tooltip.bg.Right,
                        tooltip.bg.Bottom)
                end
                if tooltip.title then
                    tooltip.title:SetColor('ff' .. T.core)
                end
                for _, line in tooltip.desc or {} do
                    line:SetColor('ff' .. T.soft)
                end
            end)
            if not ok then
                WARN('scfa-re tooltip: ' .. tostring(why))
            end
        end
        return tooltip
    end
end

--- The tooltip on the screen, or nil: it hangs in the control that it is of, but is no part of its panel.
function ScfaTip()
    return mouseoverDisplay and not IsDestroyed(mouseoverDisplay) and mouseoverDisplay or nil
end

--- FAF finds a tooltip's side by the layout. Where the player put the panel elsewhere (/scfa/modules/lua/ui/hud/places.lua)
--- the tooltip goes with it and may end up outside the window: it is moved back in, under `parent` when there is no room
--- over it.
local function KeepInWindow(tooltip, parent)
    if not tooltip.GetScreenRect then
        return -- an engine without it
    end
    local left, top, right, bottom = tooltip:GetScreenRect()
    local pLeft, pTop, pRight, pBottom = parent:GetScreenRect()
    if pLeft == parent.Left() and pTop == parent.Top() and pRight == parent.Right() or right <= left then
        return -- where the layout has it
    end
    local frame = GetFrame(0)
    local x = math.max(0, math.min(left, frame.Width() - (right - left)))
    local y = math.max(0, math.min(top < 0 and pBottom + 10 or top, frame.Height() - (bottom - top)))
    if x ~= left or y ~= top then
        local scale = (right - left) / (tooltip.Right() - tooltip.Left())
        tooltip:SetPlacement(1, (x - left) / scale, (y - top) / scale)
    end
end

-- Touch screens (issue #480): each tooltip says when it shows and goes, so that one a finger held on the screen stays
-- after the lift until the next finger comes, and the rest that read it clicks nothing where a right click does nothing
-- of its own (/scfa/modules/lua/ui/core/touchtips.lua). FAF's hover tooltips go through these, its idle engineers'
-- avatars' too, which have their tooltip's key themselves.
do
    local hoverKey = false

    local createMouseoverDisplay = CreateMouseoverDisplay
    function CreateMouseoverDisplay(parent, ID, ...)
        hoverKey = ID
        createMouseoverDisplay(parent, ID, unpack(arg))
        hoverKey = false
        if mouseoverDisplay then
            local ok, why = pcall(KeepInWindow, mouseoverDisplay, parent)
            if not ok then
                WARN('scfa-re tooltip: ' .. tostring(why))
            end
        end
    end

    local function Told(parent, tooltip)
        if tooltip then
            local tips = import('/scfa/modules/lua/ui/core/touchtips.lua')
            tips.ShowsAsItFadesIn(tooltip, tips.RightClicks(hoverKey or parent and parent.tooltipKey, parent))
        end
        return tooltip
    end

    local createToolTip = CreateToolTip
    function CreateToolTip(parent, text)
        return Told(parent, createToolTip(parent, text))
    end

    local createExtendedToolTip = CreateExtendedToolTip
    function CreateExtendedToolTip(parent, text, desc, width, padding, descFontSize, textFontSize)
        return Told(parent, createExtendedToolTip(parent, text, desc, width, padding, descFontSize, textFontSize))
    end
end

--- Puts the tooltip on screen to the left of `control`, level with `row`: for a panel at the screen's right edge, which
--- the usual place would cover.
function ScfaBeside(control, row)
    local tip = mouseoverDisplay
    if not tip then
        return
    end
    local gap = LayoutHelpers.ScaleNumber(24)
    tip.Right:Set(function() return control.Left() - gap end)
    tip.Left:Set(function() return tip.Right() - tip.Width() end)
    tip.Top:Set(function() return math.min(row.Top(), GetFrame(0).Bottom() - tip.Height()) end)
    tip.Bottom:Set(function() return tip.Top() + tip.Height() end)
end
