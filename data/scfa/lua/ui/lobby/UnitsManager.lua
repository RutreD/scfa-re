-- Engine hook (data/scfa, mounted by the engine at /scfa and registered as a hook directory): appended to FAF's
-- /lua/ui/lobby/UnitsManager.lua, so this file's globals are FAF's.
--
-- Opened from the lobby room, the unit restrictions are the design's window in the menus' style
-- (/scfa/modules/lua/ui/room/restrictglass.lua); FAF's lobby keeps FAF's window.

do
    local ScfaCreateDialog = CreateDialog
    CreateDialog = function(parent, initial, OnOk, OnCancel, isHost)
        if import('/scfa/modules/lua/ui/windowlook.lua').Now('restrictions') == 'menus' then
            local window = import('/scfa/modules/lua/ui/room/restrictglass.lua')
            local ok, why = pcall(window.Open, parent, initial, OnOk, OnCancel, isHost, function()
                ScfaCreateDialog(parent, initial, OnOk, OnCancel, isHost)
            end)
            if ok then
                return
            end
            WARN('RESTRICTIONS: the updated window failed: ' .. tostring(why))
            pcall(window.Abandon)
        end
        return ScfaCreateDialog(parent, initial, OnOk, OnCancel, isHost)
    end
end
