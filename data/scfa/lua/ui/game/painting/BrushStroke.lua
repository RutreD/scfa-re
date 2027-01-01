-- Engine hook (data/scfa, appended to FAF's /lua/ui/game/painting/BrushStroke.lua): a line painted on the map is wider at
-- a larger interface size. FAF asks the layout's factor for it, which stays 1 where the engine enlarges the interface
-- (uiscale.lua, issue #1113).
do
    BrushStroke.GetBrushWidth = function(self)
        local scale = import('/lua/maui/layouthelpers.lua').GetPixelScaleFactor() *
            import('/scfa/modules/lua/ui/uiscale.lua').PicturePixelsPerUnit()
        return math.clamp(0.5 * (1 + scale) - 1, 0, 1)
    end
end
