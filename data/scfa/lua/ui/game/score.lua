-- Engine hook (data/scfa, appended to FAF's /lua/ui/game/score.lua, so this file's locals are FAF's): the score
-- panel's "Observer" row stays hidden while the panel is.
--
-- FAF's _OnBeat shows the row (observerLine:Show()) the first time the player watches without an army. A Maui control
-- draws by its own hidden flag, not its parents', so when the panel was hidden before that beat the row drew alone
-- over the screen: the launcher's background battle hides the HUD as it starts and has no army for the player, and the
-- row stood over the launcher; a game watched with the panel collapsed showed it too. Hidden again here, the row comes
-- back with the panel, as the panel's Show copies its hidden flag to every child.
do
    local fafOnBeat = _OnBeat
    local warned = false

    local function KeepObserverRowWithPanel()
        local panel = controls.bg
        if panel and observerLine and panel:IsHidden() and not observerLine:IsHidden() then
            observerLine:Hide()
        end
    end

    -- FAF adds the row to the list whenever it is hidden, so a row hidden with its panel was added a second time and
    -- laid out below itself. Once it is listed, FAF's test sees it shown for that beat. FAF's own fix marks the row
    -- `listed` (issue #712); with that field this steps aside.
    local function Listed()
        for _, line in controls.armyLines or {} do
            if line == observerLine then
                return true
            end
        end
        return false
    end

    -- FAF stores the sum of the rows' heights in the frame as a number, which a new UI scale in the match leaves as it
    -- was, so the last rows stood outside. As a function it follows every row; FAF sets the number again as it adds
    -- the observer's row.
    local rowsInFrame = 0

    local function FrameFollowsRows()
        local rows = table.getn(controls.armyLines or {})
        if rows ~= rowsInFrame and controls.armyGroup then
            rowsInFrame = rows
            controls.armyGroup.Height:Set(armyGroupHeight)
        end
    end

    local fafCreateScoreUI = CreateScoreUI
    function CreateScoreUI(parent)
        rowsInFrame = 0
        fafCreateScoreUI(parent)
        local ok, why = pcall(FrameFollowsRows)
        if not ok then
            WARN('scfa-re score hook: the frame does not follow the UI scale: ' .. tostring(why))
        end
    end

    function _OnBeat()
        local guard = observerLine and rawget(observerLine, 'listed') == nil and observerLine:IsHidden() and Listed()
        if guard then
            observerLine.IsHidden = function() return false end
        end
        local ok, why = pcall(fafOnBeat)
        if guard then
            observerLine.IsHidden = nil
        end
        if not ok then
            error(why, 0)
        end
        ok, why = pcall(FrameFollowsRows)
        if ok then
            ok, why = pcall(KeepObserverRowWithPanel)
        end
        if not ok and not warned then
            warned = true
            WARN('scfa-re score hook: the observer row or the frame was not kept with the panel: ' .. tostring(why))
        end
    end
end

-- Remastered UI look (Options > Interface): the observer's eye is the design's glyph, not FAF's mask over the row's
-- colour, so no colour square stands behind it.
do
    local fafSetupPlayerLines = SetupPlayerLines
    function SetupPlayerLines()
        fafSetupPlayerLines()
        local ok, why = pcall(function()
            -- FAF's observerLine, a local of this file, joins controls.armyLines only later
            local icon = observerLine and observerLine.faction
            if icon and observerLine.color and rawget(icon, '_scfaDrawn') then
                observerLine.color:SetSolidColor('00000000')
            end
        end)
        if not ok then
            WARN("scfa-re score hook: the observer's eye keeps its square: " .. tostring(why))
        end
    end
end

-- Remastered UI look: the frame counter at the right end of the panel's map line
-- (/scfa/modules/lua/ui/remaster/fpsmeter.lua), made with the lines; it shows only while the look is on.
do
    local fafSetupPlayerLines = SetupPlayerLines
    function SetupPlayerLines()
        fafSetupPlayerLines()
        local ok, why = pcall(function()
            for _, line in controls.armyLines or {} do
                if line.MapName then
                    import('/scfa/modules/lua/ui/remaster/fpsmeter.lua').Attach(line, controls.bg)
                end
            end
        end)
        if not ok then
            WARN('scfa-re score hook: the frame counter was not made: ' .. tostring(why))
        end
    end
end

-- Remastered UI look: the header's clock and unit-count icons as the design's glyphs (kit.js clock and tank), square,
-- centred on the header row with their texts and spaced from them as in the design; FAF's layout puts the texts against
-- the icons' tops and stretches the tank wide.
do
    local fafSetLayout = SetLayout
    local Glyphs = import('/scfa/modules/lua/ui/remaster/vector.lua').Glyphs

    -- `glyph` (48 units) in `color` as a square picture `units` layout units wide.
    local function Glyph(glyph, color, units)
        local svg = rawget(_G, 'ScfaUi_Svg')
        local px = math.max(1, math.floor(LayoutHelpers.ScaleNumber(units) + 0.5))
        return svg and svg(px, px, { '<svg xmlns="http://www.w3.org/2000/svg" width="' .. px .. '" height="' .. px ..
            '" viewBox="0 0 48 48"><g color="#' .. color .. '">' .. glyph .. '</g></svg>' })
    end

    local function Header()
        local Remaster = import('/scfa/modules/lua/ui/remaster/remaster.lua')
        if not Remaster.Enabled() or not controls.bgTop or not controls.timeIcon or not controls.unitIcon then
            return
        end
        local clock, tank = Glyph(Glyphs.clock, 'e9f7fb', 11.2), Glyph(Glyphs.tank, 'dfe8ea', 24)
        if not clock or not tank then
            return
        end
        local top = controls.bgTop
        -- the header row's middle, 10.8 units under the panel's top in the design
        local function Middle(c)
            return function() return math.floor(top.Top() + LayoutHelpers.ScaleNumber(10.8) - c.Height() / 2 + 0.5) end
        end
        controls.timeIcon:SetTexture(clock)
        LayoutHelpers.SetDimensions(controls.timeIcon, 11.2, 11.2)
        LayoutHelpers.AtLeftIn(controls.timeIcon, top, 10)
        controls.timeIcon.Top:Set(Middle(controls.timeIcon))
        LayoutHelpers.RightOf(controls.time, controls.timeIcon, 2.8)
        LayoutHelpers.AtVerticalCenterIn(controls.time, controls.timeIcon)
        controls.unitIcon:SetTexture(tank)
        LayoutHelpers.SetDimensions(controls.unitIcon, 24, 24)
        LayoutHelpers.AtRightIn(controls.unitIcon, top, 16)
        controls.unitIcon.Top:Set(Middle(controls.unitIcon))
        LayoutHelpers.LeftOf(controls.units, controls.unitIcon, 4.8)
        LayoutHelpers.AtVerticalCenterIn(controls.units, controls.unitIcon)
    end

    function SetLayout()
        fafSetLayout()
        local ok, why = pcall(Header)
        if not ok then
            WARN('scfa-re score hook: the header icons were not drawn: ' .. tostring(why))
        end
    end
end
