-- Which army each player of the session has, for the windows that list connections (connglass.lua, netglass.lua, and the
-- rejoin rows in the hook of /lua/ui/dialogs/disconnect.lua).

--- The army of each of `clients` (GetSessionClients) among `armies` (GetArmiesTable().armiesTable), by the client's
--- index; none for an observer. The two lists are numbered apart as soon as an AI has a place before a player's: the
--- clients are the people alone. So the name decides, which nobody else in the game has.
function Of(clients, armies)
    local byName, found = {}, {}
    for _, army in armies or {} do
        if army.human and army.nickname then
            byName[army.nickname] = army
        end
    end
    for index, client in clients or {} do
        found[index] = client.name and byName[client.name] or nil
    end
    return found
end
