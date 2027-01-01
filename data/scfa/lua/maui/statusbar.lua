
-- Remastered UI look (Options > Interface): the design's bars are cut in quarters by lines that stay where they are
-- while the bar fills. With the option on, a left-to-right bar whose fill is drawn from the design shows
-- the left part of it, cropped to the value, instead of stretching it or showing its right end, so the lines keep their
-- places. Other fills are drawn as before.
do
    local init = StatusBar.__init
    local remaster = nil
    local function Sectioned(fill)
        if not rawget(fill, '_scfaDrawn') then
            return false
        end
        if remaster == nil then
            local ok, module = pcall(import, '/scfa/modules/lua/ui/remaster/remaster.lua')
            remaster = ok and module or false
        end
        return remaster and remaster.Enabled() or false
    end
    StatusBar.__init = function(self, parent, rangeMin, rangeMax, vertical, negative, background, bar, stretchTextures,
                                debugname)
        init(self, parent, rangeMin, rangeMax, vertical, negative, background, bar, stretchTextures, debugname)
        if vertical or negative then
            return
        end
        local cropped = false
        self._bar.Right:SetFunction(function()
            local rangePercent = self:_CalcRangePercent()
            if Sectioned(self._bar) then
                self._bar:SetUV(0, 0, rangePercent, 1)
                cropped = true
            elseif not self._stretch then
                self._bar:SetUV(1 - rangePercent, 0, 1, 1)
            elseif cropped then
                -- the option was turned off or the fill changed: a stretched bar shows its whole picture again
                self._bar:SetUV(0, 0, 1, 1)
                cropped = false
            end
            return MathFloor(self.Left() + (rangePercent * (self.Right() - self.Left())))
        end)
    end
end
