-- Engine hook (data/scfa, mounted by the engine at /scfa and registered as a hook directory): appended to FAF's
-- /lua/ui/lobby/presets.lua, so this file's locals are FAF's.
--
-- Opened from the lobby room, the presets are a window of the menus (/scfa/modules/lua/ui/launcher/presetwindow.lua) that
-- works through FAF's own functions. FAF's window, over FAF's lobby, fits one with fewer units than it is large, as a
-- phone's: its buttons were out of reach.
do
    local fafCreateUI = CreateUI
    function CreateUI(parent)
        if import('/scfa/modules/lua/ui/windowlook.lua').Now('presets') == 'menus' then
            local ok, why = pcall(function()
                import('/scfa/modules/lua/ui/launcher/presetwindow.lua').Open(parent, {
                    List = loadPresetsList,
                    Keep = savePresetsList,
                    Make = getPresetFromSettings,
                    Apply = function(index) Lobby.ApplyGameSettings(loadPreset(index)) end,
                })
            end)
            if ok then
                return
            end
            WARN('PRESETS: the menus\' window failed: ' .. tostring(why))
        end
        import('/scfa/modules/lua/ui/uiscale.lua').Fitted(620, 550, function()
            fafCreateUI(parent)
            return GUI:GetParent()
        end)
    end

    -- The lobby saves the "last game" preset right before it launches: a preset that can't be saved must not keep the
    -- player in the room while the others play.
    local fafSaveLastGamePreset = SaveLastGamePreset
    function SaveLastGamePreset()
        local ok, problem = pcall(fafSaveLastGamePreset)
        if not ok then
            WARN("the last game's preset wasn't saved: " .. tostring(problem))
        end
    end
end
