-- Engine module (/scfa/modules/lua/ui/windowedmenu.lua): switches the window between windowed
-- mode (when in the launcher, main menu, or lobby) and the user's configured fullscreen
-- primary_adapter (when a real match starts).

local Prefs = import('/lua/user/prefs.lua')

-- Whether the window is in the menu's window now. A preference, as the front end and each match have their own Lua
-- state: the engine sets it at startup (CScApp's windowed start), each switch here and Alt+Enter keep it current.
local activePreference = 'scfa_windowed_menu_active'

---@return boolean
local function IsWindowedNow()
    return GetPreference(activePreference) == true
end

---@param windowed boolean
local function SetWindowedNow(windowed)
    SetPreference(activePreference, windowed)
end

---@return boolean
local function IsCommandLineOverridden()
    if HasCommandLineArg('/windowed')
        or HasCommandLineArg('/fullscreen')
        or HasCommandLineArg('/window')
        or HasCommandLineArg('/borderless')
    then
        return true
    end
    return GetPreference('options_overrides.primary_adapter.default') == 'overridden'
end

--- Returns the configured fullscreen primary_adapter string (e.g. "1920,1080,60" or "borderless"),
--- or nil when windowed mode is already enforced via CLI or primary_adapter == 'windowed'.
---@return string | nil
function GetTargetAdapter()
    if IsCommandLineOverridden() then
        return nil
    end

    local options = Prefs.GetFromCurrentProfile('options')
    local adapter = options and options.primary_adapter
    if adapter == nil and Prefs.GetOption then
        adapter = Prefs.GetOption('primary_adapter')
    end
    if adapter == nil then
        adapter = 'borderless'
    end
    if not adapter or adapter == 'windowed' or adapter == 'overridden' then
        return nil
    end
    -- A second monitor's head can't be added back by SC_PrimaryAdapter once a window dropped it. The heads this start
    -- made count, not the kept secondary_adapter: its monitor may be away (CScApp's SetUpHeads).
    if adapter ~= 'borderless' and GetNumRootFrames() > 1 then
        return nil
    end

    return adapter
end

--- Returns whether windowed mode in menu & lobby is enabled for the current profile. The choice is stored once, as
--- the profile's WindowedLobby, which the lobby's own "Windowed mode" checkbox writes too; the option shows it.
---@return boolean
function IsEnabled()
    local stored = Prefs.GetFromCurrentProfile('WindowedLobby')
    if stored ~= nil then
        return stored == 'true'
    end
    local options = Prefs.GetFromCurrentProfile('options')
    return options ~= nil and options.windowed_menu == 1
end

--- Copies the stored choice into options.windowed_menu, after the lobby checkbox changed it or for a profile that
--- chose before the option existed. A profile that never chose stores the option's value, so the checkbox shows it.
function SyncOption()
    local stored = Prefs.GetFromCurrentProfile('WindowedLobby')
    local options = Prefs.GetFromCurrentProfile('options')
    if not options then
        return
    end
    if stored == nil then
        Prefs.SetToCurrentProfile('WindowedLobby', options.windowed_menu == 1 and 'true' or 'false')
        return
    end
    local value = stored == 'true' and 1 or 0
    if options.windowed_menu ~= value then
        options.windowed_menu = value
        Prefs.SetToCurrentProfile('options', options)
    end
end

--- The option's set: at startup it only takes the stored choice (the option's default must not overwrite it); a
--- change in Options stores it and applies it outside a match.
---@param value number
---@param startup boolean
function OnOptionSet(value, startup)
    if startup then
        SyncOption()
        return
    end
    Prefs.SetToCurrentProfile('WindowedLobby', value == 1 and 'true' or 'false')
    if not IsInRealGame() then
        Apply(value == 1)
    end
end

--- Returns true when an actual match (not the launcher's background battle) is active.
---@return boolean
function IsInRealGame()
    local active = rawget(_G, 'SessionIsActive')
    if not active or not active() then
        return false
    end
    local ok, Battle = pcall(import, '/scfa/modules/lua/ui/launcher/battle.lua')
    if ok and Battle and Battle.InBattle and Battle.InBattle() then
        return false
    end
    return true
end

--- Switches between windowed mode and the user's configured primary_adapter. No-op when primary_adapter is already
--- windowed/overridden or the window is already in the requested state: each SC_PrimaryAdapter resets the device.
---@param wantWindowed boolean
function Apply(wantWindowed)
    local targetAdapter = GetTargetAdapter()
    if not targetAdapter then
        return
    end

    if wantWindowed == IsWindowedNow() then
        return
    end

    if wantWindowed then
        ConExecute('SC_PrimaryAdapter windowed')
    else
        ConExecute('SC_PrimaryAdapter ' .. tostring(targetAdapter))
    end

    SetWindowedNow(wantWindowed)
end

--- Applies windowed mode if enabled in the current profile (for Launcher / Main Menu / Lobby).
function ApplyIfInMenu()
    Apply(IsEnabled())
end

--- Restores the configured fullscreen primary_adapter when entering a real match, if the menu's window is up.
function RestoreForGame()
    Apply(false)
end

--- Keeps the state current when primary_adapter is changed via Options -> Video or Alt+Enter.
---@param value string
function OnPrimaryAdapterChanged(value)
    SetWindowedNow(value == 'windowed')
end
