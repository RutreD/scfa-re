-- Added in our engine implementation: Escape while a game loads asks whether to leave it (FAF ignores the key there), so
-- a load that takes too long or hangs doesn't hold the player. Yes goes back to the menu, or ends the program when the
-- FAF client started it, as leaving a running game does. The hook of uimain.lua calls this for the key.

local dialog = false

--- Asks, when a game loads that the player started. Returns whether this took the key.
function OnEscape()
    if not WorldIsLoading() and import('/lua/ui/game/gamemain.lua').supressExitDialog ~= true then
        return false
    end
    local Battle = import('/scfa/modules/lua/ui/launcher/battle.lua')
    if Battle.Loading() or Battle.InBattle() then
        return false -- the menu's background game, which has the launcher over it
    end
    if dialog and not IsDestroyed(dialog) then
        return true
    end
    GetCursor():Show()
    dialog = import('/lua/ui/uiutil.lua').QuickDialog(GetFrame(0), "<LOC EXITDLG_0000>Are you sure you'd like to quit?",
        '<LOC _Yes>', function()
            LOG('LOADING: the player leaves the game')
            if HasCommandLineArg('/gpgnet') then
                import('/lua/ui/dialogs/eschandler.lua').SafeQuit()
            else
                ExitGame()
            end
        end,
        '<LOC _No>', function()
            dialog = false
            GetCursor():Hide()
        end,
        nil, nil, true, { escapeButton = 2, enterButton = 1 })
    return true
end
