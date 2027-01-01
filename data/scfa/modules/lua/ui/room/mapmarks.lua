-- The marks on the lobby's map picture, at the share of the picture they have in FAF's lobby. FAF's control
-- (/lua/ui/controls/resmappreview.lua) draws them for its picture of 200 units; on ours, up to 1,300 units wide, they
-- were dots: https://github.com/Draiget/scfa-re/issues/1424

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local UIUtil = import('/lua/ui/uiutil.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Scale = Theme.Scale

local kFafWidth = 200

--- The sizes of a picture's marks, in whole units, for a picture `width` units wide. Never below FAF's.
function Sizes(width)
    local grown = math.max(1, width / kFafWidth)
    local function Of(units)
        return math.ceil(units * grown - 0.001)
    end
    return { grown = grown, mass = Of(3), hydro = Of(5), wreck = Of(6), startWide = Of(8), startHigh = Of(10),
        name = Of(10), nameAbove = Of(5), closed = Of(20), teamDown = Of(5), teamBeside = Of(1) }
end

--- `mark` with these sides in pixels, its middle `x`, `y` pixels from the picture's corner.
local function Place(mark, picture, x, y, wide, high)
    mark.Width:Set(wide)
    mark.Height:Set(high)
    mark.Left:Set(function() return math.floor(picture.Left() + x - wide / 2 + 0.5) end)
    mark.Top:Set(function() return math.floor(picture.Top() + y - high / 2 + 0.5) end)
end

--- Gives the marks of `preview`, FAF's control with a map it has just been given, these sizes (Sizes). FAF puts a
--- mark's corner at its place less half its side, and scales that half with the interface once more: only at 100 % is
--- the middle where it belongs, so each mark is placed anew by its middle.
function Fit(preview, sizes)
    local picture = preview.mapPreview
    local unit = Scale(100) / 100
    local grown = sizes.grown
    -- Where FAF wanted the middle: `half` is what it took off, in pixels.
    local function Middle(mark, halfWide, halfHigh)
        return mark.Left() - picture.Left() + halfWide * unit, mark.Top() - picture.Top() + halfHigh * unit
    end
    for units, marks in { [sizes.mass] = preview.massmarkers, [sizes.hydro] = preview.hydromarkers } do
        local side = Scale(units)
        for _, mark in marks do
            local x, y = Middle(mark, side / 2, side / 2)
            Place(mark, picture, x, y, side, side)
        end
    end
    if grown > 1 then
        for _, mark in preview.wreckagemarkers do
            local x, y = Middle(mark, 0, 0)
            Place(mark, picture, x, y, Scale(sizes.wreck), Scale(sizes.wreck))
        end
    end
    for slot, loopMark in preview.startPositions do
        local mark = loopMark
        local x, y = Middle(mark, mark.Width() / 2, mark.Height() / 2)
        local wide, high = Scale(sizes.startWide), Scale(sizes.startHigh)
        Place(mark, picture, x, y, wide, high)
        mark.marker.Width:Set(wide)
        mark.marker.Height:Set(high)
        -- The commander's outline, the team's number and the light under the mouse are pictures with sizes of their own.
        for control, share in { [mark.markerOverlay] = 1, [mark.teamIndicator] = 1, [mark.indicator] = 0.3 } do
            local drawn, part = control, share * grown
            drawn.Width:Set(function() return Scale(drawn.BitmapWidth() * part) end)
            drawn.Height:Set(function() return Scale(drawn.BitmapHeight() * part) end)
        end
        LayoutHelpers.AnchorToRight(mark.teamIndicator, mark.marker, sizes.teamBeside)
        LayoutHelpers.AtTopIn(mark.teamIndicator, mark.marker, sizes.teamDown)
        mark.textOverlay:SetFont(UIUtil.bodyFont, sizes.closed)
        local name = preview.ratingLabel[slot]
        name:SetFont('Arial Gras', sizes.name)
        LayoutHelpers.CenteredAbove(name, mark, sizes.nameAbove)
    end
end
