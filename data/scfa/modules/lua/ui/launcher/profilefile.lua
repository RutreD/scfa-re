-- Added in our engine implementation: a profile as a file, to take to another device or back after a new install: the
-- options page's Export and Import. The file is JSON (the engine reads and writes it, ScfaProfile_..., and never runs
-- it): the profile's preferences and a list of the UI mods that are on, each by its uid, name and version. The mods
-- themselves aren't in it: the import gets a missing one from FAF's mod vault, by its uid. Nor is anything of the FAF
-- sign-in, which the preferences don't have.
--
-- An import never writes over a profile: it makes a new one and uses it. The new one takes the name, as the launcher uses
-- the profile named after the login once the player signs in (ProfileForLogin); one that had it gets a number.

local UIUtil = import('/lua/ui/uiutil.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
EngineSays = Lang.EngineSays
local T, N = Lang.T, Lang.N

local kFormat = 'scfa-re profile'
local kVersion = 1
local kFileName = 'scfa-re-profile.json'

-- What a profile's file leaves out and an import doesn't take: who the player is online, the address last connected to,
-- and the key actions mods add, which are console commands. Mods add theirs again when they load.
local kLeftOut = { NetName = true, SteamId = true, scfa_profile_login = true, scfa_profile_auto = true,
    last_dc_ipaddress = true, last_dc_port = true, UserKeyActions = true }

-- What goes by the device: an import from another one leaves it as it is. In the profile, the class its options were
-- filled for (optionslogic.lua), whether the player knows that the processor draws (softwarerenderer.lua), how its
-- interface's sizes count (uiscale.lua) and where panels stand; of the options these, the Video tab's and those that
-- start different in every class (Options).
local kDeviceKeys = { scfa_device_class = true, scfa_software_renderer_told = true, WindowedLobby = true,
    MassFabsPanelPos = true, RecallPanelPos = true, scfa_interface_own_pixels = true }
local kDeviceOptions = { ui_scale = true, ui_scale_auto = true, menu_scale = true, menu_text_scale = true }

-- A mod list longer than this is no player's.
local kMostMods = 200

local function Mods()
    return import('/lua/mods.lua')
end

--- Where the launcher has them: an engine without the file dialog's functions has no export.
function Available()
    return rawget(_G, 'ScfaProfile_Export') ~= nil
end

-- ---------------------------------------------------------------------------------------------------------------------
-- What is in the file

--- The file of `profile`: `uiMods` is a list of { uid, name, version }, `device` what Device says.
function Contents(profile, uiMods, device)
    local kept = {}
    for key, value in profile do
        if not kLeftOut[key] then
            kept[key] = value
        end
    end
    return { format = kFormat, version = kVersion, device = device, profile = kept, uiMods = uiMods }
end

--- The mods of `installed` (by uid) that `active` (uid -> true) has on and that only change the interface, by name.
function ActiveUiMods(installed, active)
    local list = {}
    for uid, mod in installed do
        if mod.ui_only and active[uid] then
            table.insert(list, { uid = uid, name = tostring(mod.name), version = tonumber(mod.version) })
        end
    end
    table.sort(list, function(a, b)
        if a.name ~= b.name then
            return a.name < b.name
        end
        return a.uid < b.uid
    end)
    return list
end

-- Windows' names of devices, which no folder may have (FAF's filepicker.lua).
local kDeviceNames = { CON = true, PRN = true, AUX = true, ['CLOCK$'] = true, NUL = true }

--- Whether `name` may name a profile: it is the folder of the profile's saved games and replays (GetSpecialFilePath),
--- so it is checked as FAF's profile dialog checks it (filepicker.lua IsFilenameInvalid).
local function FolderName(name)
    local length = type(name) == 'string' and (rawget(_G, 'STR_Utf8Len') or string.len)(name) or 0
    if length == 0 or length > 30 or string.find(name, '[\\/:%*%?<>|\'"%.%c]') or
        string.find(name, '^ ') or string.find(name, ' $') then
        return false
    end
    local upper = string.upper(name)
    return not kDeviceNames[upper] and not string.find(upper, '^COM%d$') and not string.find(upper, '^LPT%d$')
end

--- A file as Contents made it: { name, profile, uiMods, device }, or nil and why it is none.
function Read(data)
    if type(data) ~= 'table' or data.format ~= kFormat or type(data.profile) ~= 'table' then
        return nil, T('This file is not a profile.')
    end
    if type(data.version) ~= 'number' or data.version > kVersion then
        return nil, T('A newer version of the game made this profile file.')
    end
    local mods = {}
    for _, mod in type(data.uiMods) == 'table' and data.uiMods or {} do
        -- A uid goes into the vault's search: only what a uid is made of.
        if type(mod) == 'table' and type(mod.uid) == 'string' and string.find(mod.uid, '^[%w_%.%-]+$') and
            table.getn(mods) < kMostMods then
            table.insert(mods, { uid = mod.uid, name = type(mod.name) == 'string' and mod.name or mod.uid })
        end
    end
    local name = data.profile.Name
    return {
        name = FolderName(name) and name or T('Profile'),
        profile = data.profile,
        uiMods = mods,
        device = type(data.device) == 'table' and data.device or {},
    }
end

--- Whether an option may hold `value`. FAF's options put theirs into console commands, so a text that could end one
--- and start another is none.
local function Plain(value)
    if type(value) == 'string' then
        return not string.find(value, '[;"%c\\]')
    end
    if type(value) == 'table' then
        for key, inner in value do
            if not Plain(key) or not Plain(inner) then
                return false
            end
        end
    end
    return true
end

--- `name`, or with a number behind it when one of `profiles` has it.
function FreeName(profiles, name)
    local taken = {}
    for _, profile in profiles do
        taken[tostring(profile.Name)] = true
    end
    local free, number = name, 2
    while taken[free] do
        free = name .. ' ' .. number
        number = number + 1
    end
    return free
end

--- The new profile an import of `file` (Read) makes, called `name`. `current` is the profile in use. `items` has the
--- game's options by key: { default =, device = } (Options). What goes by the device comes from `current` unless the file
--- is from one like `device`, and so does an option the file hasn't: its device may not have had it (touch controls).
function Imported(file, name, current, items, device)
    local same = file.device.platform == device.platform and file.device.screen == device.screen
    local profile = {}
    for key, value in file.profile do
        -- FAF puts some of a profile's own values into console commands as well (its overlay filters and range rings,
        -- each a key's tostring); a table goes into none of them whole, and may hold text such as escaped messages.
        if key == 'options' or (Plain(key) and (type(value) == 'table' or Plain(value))) then
            profile[key] = value
        end
    end
    for _, own in same and { kLeftOut } or { kLeftOut, kDeviceKeys } do
        for key in own do
            profile[key] = current[key]
        end
    end
    profile.Name = name
    local function OfDevice(key)
        return kDeviceOptions[key] or (items[key] and items[key].device)
    end
    local options = {}
    for key, value in type(file.profile.options) == 'table' and file.profile.options or {} do
        local default = items[key] and items[key].default
        if (same or not OfDevice(key)) and Plain(key) and Plain(value) and
            (default == nil or type(default) == type(value)) then
            options[key] = value
        end
    end
    for key, value in current.options or {} do
        if options[key] == nil then
            options[key] = value
        end
    end
    profile.options = options
    return profile
end

--- Adds the profile an import of `file` makes to `profiles`, of which `current` is in use. Returns its name, and the one
--- the profile now has that was called so (nil: none was).
function Add(profiles, current, file, items, device)
    local inUse = profiles[current] or {}
    local name = inUse.scfa_profile_login or file.name
    local renamed
    for _, profile in profiles do
        if profile.Name == name then
            renamed = FreeName(profiles, name)
            profile.Name = renamed
        end
    end
    table.insert(profiles, Imported(file, name, inUse, items, device))
    return name, renamed
end

-- ---------------------------------------------------------------------------------------------------------------------
-- The export and the import

--- What a file says of where it was made.
local function Device()
    local frame = GetFrame(0)
    return { platform = ScfaProfile_Platform(), screen = frame.Width() .. 'x' .. frame.Height() }
end

--- The game's options by key, for Imported: `current` is the profile in use.
local function Options(current)
    local items = {}
    for section, info in import('/lua/options/optionsLogic.lua').GetOptionsData() do
        for _, item in info.items do
            if item.key then
                items[item.key] = { default = item.default, device = section == 'video' }
            end
        end
    end
    local features = rawget(_G, 'GetRenderFeatures') and GetRenderFeatures(current.options)
    for key in features and features.device and features.device.options or {} do
        if items[key] then
            items[key].device = true
        end
    end
    return items
end

local function Profiles()
    return GetPreference('profile.profiles') or {}, GetPreference('profile.current')
end

--- The names of `mods`, the first few.
local function Names(mods)
    local names = {}
    local count = table.getn(mods)
    for index, mod in mods do
        if index > 6 and count > 7 then
            table.insert(names, T('%d more', count - 6))
            break
        end
        table.insert(names, mod.name)
    end
    return table.concat(names, ', ')
end

--- The mods' names, those with one `why` together before it.
local function WithReasons(mods)
    local reasons, byReason = {}, {}
    for _, mod in mods do
        local why = EngineSays(mod.why)
        if not byReason[why] then
            byReason[why] = {}
            table.insert(reasons, why)
        end
        table.insert(byReason[why], mod)
    end
    local parts = {}
    for _, why in reasons do
        table.insert(parts, Names(byReason[why]) .. ' (' .. why .. ')')
    end
    return table.concat(parts, ', ')
end

--- Waits for the file dialog's answer (a thread's).
local function Answered()
    local answer = ScfaProfile_Answer()
    while not answer do
        WaitSeconds(0.1)
        answer = ScfaProfile_Answer()
    end
    return answer
end

--- Asks where to save the profile in use. `say(text, bad)` hears how it went.
function Export(say)
    local profiles, current = Profiles()
    local mods = ActiveUiMods(Mods().AllMods(), Mods().GetSelectedMods())
    local asked, why = ScfaProfile_Export(kFileName, Contents(profiles[current] or {}, mods, Device()))
    if not asked then
        say(T("Can't export it: %s", EngineSays(why)), true)
        return
    end
    ForkThread(function()
        local answer = Answered()
        if answer.chosen then
            LOG('LAUNCHER: exported the profile with ' .. table.getn(mods) .. ' UI mod(s)')
            say(N(table.getn(mods), 'Saved, with %d UI mod in the list.', 'Saved, with %d UI mods in the list.'))
        elseif answer.why then
            say(T("Can't export it: %s", EngineSays(answer.why)), true)
        end
    end)
end

--- Turns those of `mods` on that are here; the mods on now stay on. Returns the ones that aren't on, each with `why`: a
--- mod that changes the game itself is none of a profile's.
local function TurnOn(mods)
    local installed = Mods().AllMods()
    local selected, failed = {}, {}
    for uid, on in Mods().GetSelectedMods() do
        selected[uid] = on
    end
    for _, mod in mods do
        local here = installed[mod.uid]
        if here and here.ui_only then
            selected[mod.uid] = true
        else
            mod.why = mod.why or (here and T('it is no UI mod')) or T('it is not installed')
            table.insert(failed, mod)
        end
    end
    Mods().SetSelectedMods(selected)
    SavePreferences()
    return failed
end

--- Gets those of `mods` from the vault that aren't here. For a thread.
local function GetMissing(launcher, mods, say)
    local installed = Mods().AllMods()
    local missing = {}
    for _, mod in mods do
        if not installed[mod.uid] then
            table.insert(missing, mod)
        end
    end
    for index, mod in missing do
        say(T("Getting %s from FAF's mod vault (%d of %d)...", mod.name, index, table.getn(missing)))
        local ok, why = launcher:FetchMod(mod.uid)
        mod.why = not ok and why or nil
    end
    if missing[1] then
        Mods().ClearCache()
    end
end

--- How an import went, as the player reads it: `name` is the new profile's, nil when only the mods were wanted, and
--- `renamed` what the profile is called now that had the name.
local function Result(name, renamed, mods, failed)
    local on = table.getn(mods) - table.getn(failed)
    local text = name and T('Imported as the profile %s.', name) or ''
    if renamed then
        text = text .. ' ' .. T('The one before is now %s.', renamed)
    end
    if on > 0 then
        text = text .. (name and ' ' or '') .. N(on, '%d UI mod is on.', '%d UI mods are on.')
    end
    if failed[1] then
        text = text .. (text ~= '' and ' ' or '') .. T('Not on: %s.', WithReasons(failed))
    end
    return text
end

local function Tell(text)
    UIUtil.QuickDialog(GetFrame(0), text, T('OK'), nil, nil, nil, nil, nil, true,
        { worldCover = true, enterButton = 1, escapeButton = 1 })
end

local function Apply(launcher, file, withProfile, say, done)
    local name, renamed
    if withProfile then
        local profiles, current = Profiles()
        name, renamed = Add(profiles, current, file, Options(profiles[current] or {}), Device())
        SetPreference('profile.profiles', profiles)
        SetPreference('profile.current', table.getn(profiles))
        SavePreferences()
    end
    GetMissing(launcher, file.uiMods, say)
    local failed = TurnOn(file.uiMods)
    for _, mod in failed do
        WARN('LAUNCHER: the profile\'s UI mod ' .. mod.uid .. ': ' .. tostring(mod.why))
    end
    LOG('LAUNCHER: imported ' .. (withProfile and 'a profile and ' or '') ..
        (table.getn(file.uiMods) - table.getn(failed)) .. ' UI mod(s)')
    local text = Result(name, renamed, file.uiMods, failed)
    say(text, failed[1] ~= nil)
    done()
    if withProfile then
        -- The options are read at the start; to set each now would ask for a restart in the middle of them.
        local label, button = import('/scfa/modules/lua/ui/restart.lua').Button(function() ExitApplication() end)
        UIUtil.QuickDialog(GetFrame(0), text .. ' ' .. T('Its options hold after the game starts again.'),
            T(label), button, T('Later'), nil, nil, nil, true, { worldCover = true, enterButton = 1, escapeButton = 2 })
    elseif failed[1] then
        Tell(text)
    end
end

--- Asks for a file, says what is in it and imports what the player wants of it. `say(text, bad)` hears how far it is,
--- `done()` that the profiles and mods are others now.
function Import(launcher, say, done)
    local asked, why = ScfaProfile_Import()
    if not asked then
        say(T("Can't import it: %s", EngineSays(why)), true)
        return
    end
    ForkThread(function()
        local answer = Answered()
        if not answer.chosen then
            if answer.why then
                say(T("Can't import it: %s", EngineSays(answer.why)), true)
            end
            return
        end
        local file, bad = Read(answer.data)
        if not file then
            say(bad, true)
            return
        end
        local text = T('Import the profile %s? The profiles that are here stay.', file.name)
        local mods = file.uiMods
        if mods[1] then
            text = text .. ' ' .. T('UI mods it turns on: %s.', Names(mods))
        end
        local function Go(withProfile)
            return function()
                ForkThread(Apply, launcher, file, withProfile, say, done)
            end
        end
        UIUtil.QuickDialog(GetFrame(0), text, T('Import'), Go(true),
            mods[1] and T('UI mods only') or T('Cancel'), mods[1] and Go(false) or nil,
            mods[1] and T('Cancel') or nil, nil, true,
            { worldCover = true, enterButton = 1, escapeButton = mods[1] and 3 or 2 })
    end)
end

-- ---------------------------------------------------------------------------------------------------------------------
-- The UI mods of a computer that shares with a phone (phonepage.lua, docs/playing/PHONE_SHARE.md)

--- What the share gives of them: their list, as a file with nothing else in it, and their folders as the game mounts
--- them (/mods/...): the engine knows where they are on this computer.
function ForShare()
    local installed = Mods().AllMods()
    local mods = ActiveUiMods(installed, Mods().GetSelectedMods())
    local folders = {}
    for _, mod in mods do
        table.insert(folders, installed[mod.uid].location)
    end
    return Contents({}, mods, Device()), folders
end

--- On the phone, at the launcher's start: the mods the app took from a computer, and any of the player's own that came
--- back, are in the mods folder from here on. Before a page reads the mods, as FAF then turns off for good each that
--- isn't on the disk (mods.lua GetSelectedMods). Gives the list for TurnOnShared, nil without one.
function TakeShared()
    local take = rawget(_G, 'FafLibrary_TakeSharedMods')
    return take and take()
end

--- Turns on the UI mods of TakeShared's list, if any, and says so. A notice shows one line, so which mods aren't on is a
--- dialog's to say.
function TurnOnShared(launcher, list)
    local file = Read(list)
    if not file or not file.uiMods[1] then
        return
    end
    Mods().ClearCache()
    local failed = TurnOn(file.uiMods)
    local text = Result(nil, nil, file.uiMods, failed)
    LOG('LAUNCHER: the UI mods from the computer: ' .. text)
    if failed[1] then
        Tell(text)
    else
        launcher.notify:Add('mods', T('UI mods from your computer'), text)
    end
end
