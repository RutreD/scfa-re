-- Engine hook (data/scfa, mounted by the engine at /scfa and registered as a hook directory): appended to
-- /lua/ui/dialogs/eschandler.lua.
--
-- The launcher's background battle (/scfa/modules/lua/ui/launcher/battle.lua) is a game session, so closing the
-- window over it reached FAF's in-game question, "Are you sure you'd like to quit?" with Restart Session. The battle
-- is not the player's game: over it, closing asks the launcher's own exit question instead (Yes, No), and the
-- player's quick-exit option still quits at once.
do
    local battleHandleEsc = HandleEsc
    function HandleEsc(quit_game)
        if quit_game then
            local inRoom = false
            local roomCheckOk, roomCheck = pcall(function()
                if SessionIsActive() then
                    return false
                end
                local view = import('/scfa/modules/lua/ui/room/roomview.lua')
                local room = view.Current and view.Current()
                return room and room.root and not room.classic and not room.root:IsHidden() and view or false
            end)
            if roomCheckOk and roomCheck then
                inRoom = true
                local function LeaveLobby()
                    roomCheck.LeaveLobby()
                end
                if Prefs.GetOption('quick_exit') == 'true' then
                    LeaveLobby()
                    return
                end
                local shownOk, shown = pcall(roomCheck.ConfirmExit, LeaveLobby)
                if shownOk and shown then
                    return
                end
            end
            local ok, launcher = pcall(function()
                if inRoom then
                    return false
                end
                local current = import('/scfa/modules/lua/ui/launcher/launcher.lua').Current()
                if not current or not current.root or IsDestroyed(current.root) then
                    return false
                end
                if import('/scfa/modules/lua/ui/launcher/battle.lua').InBattle()
                    or (not SessionIsActive() and not current.root:IsHidden()) then
                    return current
                end
                return false
            end)
            if ok and launcher and launcher.Exit then
                if Prefs.GetOption('quick_exit') == 'true' then
                    SafeQuit()
                else
                    launcher:Exit()
                end
                return
            end
        end
        battleHandleEsc(quit_game)
    end
end

-- Closing the window in a game (ShowEscapeDialog(true)) quits, also in one the in-game launcher started: its Yes,
-- and the quick-exit option, set ScfaQuitToDesktop for the engine's ExitApplication, as the game menu's Exit to
-- Windows does (data/scfa/lua/ui/game/tabs.lua). End Game and the score screen still go back to the launcher; in a
-- lobby, and over the launcher's background battle, closing does what it did.
do
    local closeHandleEsc = HandleEsc
    local function QuitToDesktop()
        rawset(_G, 'ScfaQuitToDesktop', true)
        SafeQuit()
    end
    function HandleEsc(quit_game)
        local ok, inBattle = pcall(function()
            return import('/scfa/modules/lua/ui/launcher/battle.lua').InBattle()
        end)
        if not quit_game or (ok and inBattle) or not SessionIsActive() then
            return closeHandleEsc(quit_game)
        end
        if Prefs.GetOption('quick_exit') == 'true' then
            QuitToDesktop()
            return
        end
        if quickDialog then
            return
        end
        GetCursor():Show()
        local text3, fn3
        if SessionIsActive() and SessionCanRestart() then
            local langOk, Lang = pcall(import, '/scfa/modules/lua/ui/launcher/lang.lua')
            text3 = (langOk and type(Lang) == 'table' and type(Lang.T) == 'function') and Lang.T('Restart Session') or "Restart Session"
            fn3 = function() RestartSession() end
        end
        quickDialog = UIUtil.QuickDialog(GetFrame(0), "<LOC EXITDLG_0000>Are you sure you'd like to quit?",
            "<LOC _Yes>", QuitToDesktop,
            "<LOC _No>", function() quickDialog:Destroy() quickDialog = false end,
            text3, fn3,
            true,
            {escapeButton = 2, enterButton = 1}
        )
    end
end
