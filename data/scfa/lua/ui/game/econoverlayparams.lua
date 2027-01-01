-- Engine hook (data/scfa, appended to FAF's /lua/ui/game/econoverlayparams.lua): the sizes of the economy overlay, the
-- income drawn on each unit on the map. FAF takes its pictures and the size of its font for the layout's factor as the
-- file loads. That factor stays 1 where the engine enlarges the interface (uiscale.lua, issue #1113), and the engine
-- draws the overlay in pixels of its picture, so it asks here for the sizes in pixels, again after each change.
do
    local steps = {
        { 0.8, '_0.8x' }, { 1, '' }, { 1.25, '_1.25x' }, { 1.5, '_1.5x' }, { 1.75, '_1.75x' }, { 2, '_2.0x' },
    }
    local Factor = import('/lua/maui/layouthelpers.lua').GetPixelScaleFactor

    -- The step that FAF has pictures for.
    local function Nearest(scale)
        local best = steps[2]
        for _, step in steps do
            if math.abs(step[1] - scale) < math.abs(best[1] - scale) then
                best = step
            end
        end
        return best
    end

    local made = Nearest(Factor())

    function ParamsInPixels()
        local step = Nearest(Factor() * import('/scfa/modules/lua/ui/uiscale.lua').PicturePixelsPerUnit())
        if step == made then
            return EconOverlayParams
        end
        local params = {}
        for key, value in EconOverlayParams do
            params[key] = value
        end
        for _, key in { 'leftTexture', 'midTexture', 'rightTexture' } do
            local file = type(params[key]) == 'string' and
                string.gsub(string.gsub(params[key], '_%d%.%d+x%.dds$', '.dds'), '%.dds$', step[2] .. '.dds')
            -- a mod's own pictures have one size, and its numbers go with them
            if not file or not DiskGetFileInfo(file) then
                return EconOverlayParams
            end
            params[key] = file
        end
        for _, key in { 'fontSize', 'energyTopOffset', 'massTopOffset' } do
            if type(params[key]) == 'number' then
                params[key] = math.floor(params[key] * step[1] / made[1])
            end
        end
        return params
    end
end
