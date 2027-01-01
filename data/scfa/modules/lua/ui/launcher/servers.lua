-- Added in our engine implementation: what the launcher calls FAF's servers and the ways to them, by the name the
-- engine gives an entry (FafOnline_Status().server, FafOnline_Server; src/update/FafServers.cpp). There are two servers,
-- main and test. Each is reached directly or, by the entry with '-ru' on its name, through FAF's relay in Russia: the
-- same server with the same accounts and games, for networks that cannot reach the usual addresses. So the launcher
-- offers two choices, the server and the way to it, and what asks which server it is asks Base or IsTest.

local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local T = Lang.T
local Mark = Lang.Mark

-- short: beside the connection's state; button: on the sign-in card and in the menus. Shown through T.
local kServers = {
    ['main'] = { short = 'FAF', button = Mark('Main server') },
    ['test'] = { short = Mark('FAF test server'), button = Mark('Test server') },
}

-- The ways to a server, the direct one first. key: what follows the server's name in the entry's; button: on the
-- sign-in card; menu: in the menus, with its icon. Shown through T.
kRegions = {
    { key = '', button = Mark('FAF directly'), menu = Mark('Direct connection'), icon = 'p2p' },
    { key = '-ru', button = Mark('FAF relay in Russia'), menu = Mark('Relay in Russia'), icon = 'globe' },
}

--- The server behind an entry's name, 'main' or 'test', and the key of the way to it. A name not known here (or none
--- yet) is the main server, directly, as the engine takes it.
local function Split(name)
    for _, region in kRegions do
        for base in kServers do
            if name == base .. region.key then
                return base, region.key
            end
        end
    end
    return 'main', ''
end

--- 'main' or 'test': the server behind `name`, whichever way it is reached.
function Base(name)
    local base = Split(name)
    return base
end

--- The key (kRegions) of the way `name` takes to its server.
function Region(name)
    local _, region = Split(name)
    return region
end

--- The entry for that server, reached that way.
function Named(base, region)
    return base .. region
end

--- The server's texts, the same whichever way it is reached.
function Names(name)
    return kServers[Base(name)]
end

--- What stands beside the connection's state, in the player's language: "FAF", or "FAF via Russia".
function Short(name)
    local short = T(Names(name).short)
    return Region(name) == '-ru' and T('%s via Russia', short) or short
end

--- Whether `name` is FAF's test server.
function IsTest(name)
    return Base(name) == 'test'
end

--- The menus' items for the ways to the server behind an entry's name: each way's label and icon, the entry it picks
--- and whether it is the one in use.
function Ways(name)
    local base, region = Split(name)
    local ways = {}
    for _, way in kRegions do
        table.insert(ways, { name = Named(base, way.key), chosen = way.key == region, label = T(way.menu),
            icon = way.icon })
    end
    return ways
end
