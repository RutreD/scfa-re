
-- Remastered UI look (Options > Interface): a battle panel's plate texture is drawn as a vector picture from the
-- design while the option is on (/scfa/modules/lua/ui/remaster/chrome.lua); the bitmap gets a clear texture of the
-- same size in its place, so the game's layout is unchanged. Only the interface's textures (/textures/ui/) are looked
-- at.
do
    local setNewTexture = Bitmap.SetNewTexture
    local chrome = nil
    Bitmap.SetNewTexture = function(self, texture, border)
        -- whether the design's drawing took the texture's place: a status bar reads it to know its fill
        -- (/lua/maui/statusbar.lua)
        rawset(self, '_scfaDrawn', nil)
        if type(texture) == 'string' and string.find(texture, '/textures/ui/', 1, true) then
            if chrome == nil then
                local ok, module = pcall(import, '/scfa/modules/lua/ui/remaster/chrome.lua')
                chrome = ok and module or false
                if not ok then
                    WARN('scfa-re panel frames are off: ' .. tostring(module))
                end
            end
            if chrome then
                local ok, swapped = pcall(chrome.Swap, self, texture)
                if ok and swapped then
                    rawset(self, '_scfaDrawn', true)
                    texture = swapped
                elseif not ok then
                    WARN('scfa-re panel frame for ' .. texture .. ': ' .. tostring(swapped))
                end
            end
        end
        return setNewTexture(self, texture, border)
    end
end
