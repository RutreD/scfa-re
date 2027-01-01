-- Engine hook (data/scfa, mounted by the engine at /scfa and registered as a hook directory): appended to FAF's
-- /lua/ui/dialogs/saveload.lua, so this file's locals are FAF's.
--
-- The save and load dialogs have the look of the screen that opens them (/scfa/modules/lua/ui/windowlook.lua): over the
-- launcher and the lobby room they are a window of the menus (/scfa/modules/lua/ui/launcher/savewindow.lua), in a battle
-- with the updated visuals the design's window (/scfa/modules/lua/ui/game/saveglass.lua). The original ones fit a window
-- with fewer units than they are large, as a phone's: their buttons were under its lower edge.

do
    local Fitted = import('/scfa/modules/lua/ui/uiscale.lua').Fitted
    local kWidth, kHeight = 740, 620 -- FAF's panel with the brackets around it

    local kDrawings = { menus = '/scfa/modules/lua/ui/launcher/savewindow.lua', battle = '/scfa/modules/lua/ui/game/saveglass.lua' }

    local ScfaCreateDialog = CreateDialog
    CreateDialog = function(over, isLoad, callback, exitBehavior, fileType)
        -- without `over` it is a menu screen of its own, with the menu's background
        local drawing = over and kDrawings[import('/scfa/modules/lua/ui/windowlook.lua').Now('saves')]
        if drawing then
            local ok, made = pcall(function() return import(drawing).Open(over, isLoad, callback, exitBehavior, fileType) end)
            if ok then
                return made
            end
            WARN('SAVE DIALOG: the updated dialog failed: ' .. tostring(made))
            pcall(function() import(drawing).Abandon() end)
        end
        return Fitted(kWidth, kHeight, function()
            return ScfaCreateDialog(over, isLoad, callback, exitBehavior, fileType)
        end)
    end
end
