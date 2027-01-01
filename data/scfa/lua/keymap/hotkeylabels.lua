-- Engine hook (data/scfa, appended to FAF's /lua/keymap/hotkeylabels.lua, so this file's locals are FAF's): the hotkey
-- labels show the keys that work. FAF reads the profile's own key map, which is there only once the player has changed a
-- key. Until then the keys are those of the chosen preset, and no button said its key but the attack-move's.
do
    local profile = Prefs
    Prefs = setmetatable({
        GetFromCurrentProfile = function(field)
            local value = profile.GetFromCurrentProfile(field)
            if value == nil and field == 'UserKeyMap' then
                return import('/lua/keymap/keymapper.lua').GetDefaultKeyMap()
            end
            return value
        end,
    }, { __index = profile })
end
