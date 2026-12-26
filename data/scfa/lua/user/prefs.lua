-- Engine hook (data/scfa, registered as a hook directory): appended to /lua/user/prefs.lua.
--
-- A freshly created profile (Profile Manager, first start, FAF login) has FAF's option defaults filled by
-- optionslogic.lua's GetCurrent() inside CreateProfile, including desktop 100 % scale. Seed the new profile
-- for this display at once so phones and HiDPI displays do not shrink to 100 %.
do
    local baseCreateProfile = CreateProfile

    function CreateProfile(name)
        if not baseCreateProfile(name) then
            return false
        end
        local ok, why = pcall(function()
            import('/scfa/modules/lua/ui/uiscale.lua').SeedNewProfile()
        end)
        if not ok then
            WARN('scfa-re prefs hook: could not seed UI scale for new profile: ' .. tostring(why))
        end
        return true
    end
end
