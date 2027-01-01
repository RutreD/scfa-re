-- Engine hook (data/scfa, mounted by the engine at /scfa and registered as a hook directory): appended to FAF's
-- /lua/ui/lobby/ModsManager.lua, so this file's globals are FAF's.
--
-- FAF's manager doesn't let the host turn on a sim mod that a player in the lobby lacks. In a LAN game such a player can
-- get it from the host's computer (docs/playing/LAN_FILES.md).

do
    local createDialog = CreateDialog

    function CreateDialog(parent, isHost, availableMods, saveBehaviour)
        -- The players' mods: only a lobby has some. The main menu hands over an empty table, or a function.
        if isHost and type(availableMods) == 'table' and next(availableMods) then
            availableMods = import('/lua/ui/lobby/lobby.lua').ScfaLobbyApi.PlayersMods()
        end
        return createDialog(parent, isHost, availableMods, saveBehaviour)
    end
end
