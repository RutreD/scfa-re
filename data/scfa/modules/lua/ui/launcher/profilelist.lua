-- Added in our engine implementation (issue #1412): the player's profiles, without a drawing: which there are, the one
-- in use, and what the original profile dialog (/lua/ui/dialogs/profile.lua) does with them. The preferences are written
-- as it writes them: a choice counts at once, and Cancel puts the profiles back as they were.

local FilePicker = import('/lua/ui/controls/filepicker.lua')
local OptionsLogic = import('/lua/options/optionslogic.lua')
local Prefs = import('/lua/user/prefs.lua')

--- The profiles as the window opens. `list` is their names in order, `current` the place of the one in use, or false.
---   Use(index)     takes that one into use
---   Create(name)   makes one and takes it into use; what is wrong with the name, or nil
---   Delete()       deletes the one in use; returns its name, or nil when it is the only one
---   Cancel()       everything as it was; false when there is no profile to go back to
---   Finish(ask)    keeps the choice and applies its options; false when there is no profile. ask(yes, no): one of them
---                  needs a restart
function Model()
    local before = { profiles = GetPreference('profile.profiles'), current = GetPreference('profile.current') }
    local model = { list = {}, current = false }

    local function Read()
        model.list = {}
        for i, profile in GetPreference('profile.profiles') or {} do
            model.list[i] = profile.Name
        end
        local current = GetPreference('profile.current')
        model.current = model.list[current or 0] and current or false
    end

    function model.Use(index)
        SetPreference('profile.current', index)
        import('/scfa/modules/lua/ui/uiscale.lua').OnProfileUsed()
        OptionsLogic.Repopulate()
        Read()
    end
    function model.Create(name)
        if name == '' then
            return LOC('<LOC PROFILE_0010>Please fill in a profile name')
        end
        -- the name becomes a folder of saved games and replays
        local wrong = FilePicker.IsFilenameInvalid(name)
        if wrong == 'invalidchars' or wrong == 'invalidlast' or wrong == 'invalidname' then
            return LOC('<LOC PROFILE_0017>Profile names can not begin or end with a space, be a reserved windows file name, ' ..
                'or contain the characters \\ / : * ? < > | \" \' .')
        end
        for _, other in model.list do
            if string.lower(other) == string.lower(name) then
                return LOC('<LOC PROFILE_0014>That name is already in use')
            end
        end
        if not Prefs.CreateProfile(name) then
            return LOC('<LOC PROFILE_0013>That name is already in use')
        end
        Read()
        return nil
    end
    function model.Delete()
        local profiles = GetPreference('profile.profiles')
        if not model.current or table.getn(model.list) < 2 then
            return nil
        end
        local name = model.list[model.current]
        table.remove(profiles, model.current)
        SetPreference('profile.profiles', profiles)
        SetPreference('profile.current', 1)
        SavePreferences()
        import('/scfa/modules/lua/ui/uiscale.lua').OnProfileUsed()
        Read()
        return name
    end
    function model.Cancel()
        if not before.profiles or not Prefs.ProfilesExist() then
            return false
        end
        SetPreference('profile.current', before.current)
        SetPreference('profile.profiles', before.profiles)
        return true
    end
    function model.Finish(ask)
        if not Prefs.ProfilesExist() then
            return false
        end
        local old = before.profiles and before.profiles[before.current or 0]
        if old then
            OptionsLogic.SetSummonRestartDialogCallback(ask)
            OptionsLogic.SetCurrent(OptionsLogic.GetCurrent(), old.options)
        end
        return true
    end

    Read()
    return model
end
