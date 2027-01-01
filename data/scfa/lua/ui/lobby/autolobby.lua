-- scfa-re hook of FAF's lua/ui/lobby/autolobby.lua, the matchmaker's lobby. FAF's client leaves it by ending the program;
-- the in-game launcher goes on in the same one, so the lobby has to be closed: left open, its threads kept telling the
-- server and the other players a status, and failed on the screen that was gone. The engine appends this file to FAF's
-- (SCR_LuaDoFileConcat), so the file's local AutolobbyCommunicationsInstance is in scope.

--- Closes the matchmaker's lobby, its connections and its screen, as lobby.lua's function of this name closes the
--- custom one. True when there was a lobby to close.
function ReturnToMenu()
    local lobby = AutolobbyCommunicationsInstance
    AutolobbyCommunicationsInstance = false
    if not lobby or IsDestroyed(lobby) then
        return false
    end
    lobby:Destroy()
    local screen = import('/lua/ui/lobby/autolobby/autolobbyinterface.lua').GetSingleton()
    if not IsDestroyed(screen) then
        screen:Destroy()
    end
    return true
end
