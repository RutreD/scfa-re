-- Added in our engine implementation (issue #729): the language chosen in Options applies at once in the menus and
-- the launcher. FAF's language() (/lua/system/Localization.lua) reads the new strings, picks the voices and keeps the
-- choice; the launcher's Options page paints itself again after Apply, and FAF's main menu, which looks its text up
-- once, is built again (uiscale.lua's rebuild). In a match FAF's game interface keeps the text it was built with, so
-- there the option is one that needs a restart (optionslogic.lua sets it each time the options are listed), which a
-- match does not list (restart.lua). The menus'
-- Lua lives until the game ends, so a language saved while they didn't show is taken up when they are built (CatchUp,
-- from main.lua's CreateUI); a match makes its own Lua and reads the saved language (SessionInit.lua).

local pending = nil

--- A match runs: not the menus, nor the launcher's battle under them.
function InMatch()
    local active = rawget(_G, 'SessionIsActive')
    return active ~= nil and active() and not import('/scfa/modules/lua/ui/uiscale.lua').InMenu()
end

--- The language asks for a restart where what shows can't be built again: in a match, or on a screen over FAF's main
--- menu (a lobby, the replays).
function NeedsRestart()
    return InMatch() or not import('/scfa/modules/lua/ui/uiscale.lua').CanRebuildMenus()
end

-- The language now, by FAF's language(), which keeps the folder's name (lower case) of the one chosen.
local function IsCurrent(chosen)
    return string.lower(chosen) == string.lower(tostring(rawget(_G, '__language') or ''))
end

local function SyncAndroid(chosen)
    local setApp = rawget(_G, 'ScfaAndroid_SetAppLanguage')
    if setApp and type(chosen) == 'string' and chosen ~= '' then
        pcall(setApp, chosen)
    end
end

local function Switch(chosen)
    local switch = rawget(_G, 'language')
    if not switch then
        return false
    end
    switch(chosen)
    local active = rawget(_G, '__language') or chosen
    if IsCurrent(chosen) then -- one the game's files lack reads as English, which the app doesn't follow
        SyncAndroid(active)
    end
    LOG('Language: now ' .. tostring(active))
    return true
end

--- The options' set callback of `selectedlanguage`: the options screen saves its table after the callbacks, so the
--- language changes a frame later.
function OnChosen(key, value, startup)
    if startup or type(value) ~= 'string' or value == '' then
        return
    end
    local first = pending == nil
    pending = value
    if not first then
        return
    end
    ForkThread(function()
        WaitSeconds(0)
        local chosen = pending
        pending = nil
        if IsCurrent(chosen) or NeedsRestart() then
            SyncAndroid(chosen)
            return
        end
        if Switch(chosen) then
            import('/scfa/modules/lua/ui/uiscale.lua').RebuildMenus()
        end
    end)
end

-- The saved choice CatchUp last acted on: one that isn't installed (FAF's language() reads 'us' then) is read once.
local caught = nil

--- The menus are built (main.lua's CreateUI, also after a match): a language saved while they didn't show, without the
--- restart the options ask for in a match, applies now, before the menus look up their text.
function CatchUp()
    local options = import('/lua/user/prefs.lua').GetFromCurrentProfile('options')
    local chosen = type(options) == 'table' and options.selectedlanguage
    if type(chosen) ~= 'string' or chosen == '' or chosen == caught or IsCurrent(chosen) then
        return
    end
    caught = chosen
    Switch(chosen)
end
