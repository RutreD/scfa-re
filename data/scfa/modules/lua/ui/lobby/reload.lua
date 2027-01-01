-- FAF's lobby loads again for every game the launcher starts in this process: its scripts read the game's switches as
-- they load. A module that kept the lobby in a local as it loaded (FAF's presets.lua) has to load again with it, or it
-- goes on reading the lobby that was left: its "last game" preset then failed in the launch, and the player stayed in
-- the room while the game started without them.

local LOBBY_MODULES = {
    '/lua/ui/lobby/lobby.lua',
    '/lua/ui/lobby/autolobby.lua',
    '/lua/multiplayer/gpgnet.lua',
}

--- Takes module `name` out of the loaded ones, and every module that imported it as it loaded (import.lua's `used_by`).
local function Forget(modules, name)
    local module = modules[name]
    if not module then
        return
    end
    modules[name] = nil
    local info = rawget(module, '__moduleinfo')
    for user, _ in (info and info.used_by) or {} do
        Forget(modules, user)
    end
end

--- The next import of the lobby, and of whatever holds on to it, loads it anew.
function ForgetLobby()
    local modules = rawget(_G, '__modules')
    if not modules then
        return
    end
    for _, name in LOBBY_MODULES do
        Forget(modules, name)
    end
end

--- Closes the lobby that is open: the matchmaker's, else FAF's custom one (each file's ReturnToMenu).
function LeaveLobby()
    local modules = rawget(_G, '__modules') or {}
    for _, name in { '/lua/ui/lobby/autolobby.lua', '/lua/ui/lobby/lobby.lua' } do
        local leave = modules[name] and rawget(modules[name], 'ReturnToMenu')
        if leave then
            local left, closed = pcall(leave, false)
            if not left then
                WARN('LOBBY: leaving ' .. name .. ': ' .. tostring(closed))
            elseif closed then
                return
            end
        end
    end
end
