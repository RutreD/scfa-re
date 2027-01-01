<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: CLobby

4 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## CLobby:FetchFromPeer

```lua
number | nil, string CLobby:FetchFromPeer( string uid, table asked )
```

*Interface · since 2026.12.006 · [source](../../../src/moho/net/MatchLobbyLanFiles.cpp)*

Gets a map or sim mod that this player gives on the local network (ScfaLanShare_Give); a job for FafLibrary_Job.

**Arguments**

1. `string` **uid**: the player who gives it, as `GetPeers` has the id
2. `table` **asked**: `kind` (`'map'` or `'mod'`), the player's `port` and `key`, `file` (the share's name for it), `name` (the map's folder or the mod's uid), `title` (a mod's name) and `kib` (what the player agreed to, in KiB of its files)

**Returns**

1. `number | nil` **id**: a job for `FafLibrary_Job`; nil when it can't start
2. `string` **why**: the reason when it can't

## CLobby:GetCarryPlan

```lua
table CLobby:GetCarryPlan()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/net/MatchLobbyCarry.cpp)*

Who simulates and who is carried in the game this lobby would launch.

The lobby host's last plan for a game with carried players ([CARRIED_PLAYERS_LOBBY.md](../../network/CARRIED_PLAYERS_LOBBY.md)). The engine calls the lobby object's `CarryPlanChanged(self)`, when it has one, each time the plan changes.

**Returns**

1. `table`: `on` (the host turned the mode on), `active` (some players are carried), `text` (the line the lobby's chat got), `reason` (why the plan is what it is), `overLinks` (the game travels over the lobby's links) and `players`, by player id as a string: `{ simulates = true, carries = { ids } }` for a simulating player, `{ carriedBy = id }` for a carried one. `players` is empty while every PC simulates

**Example**

```lua
local plan = lobbyComm:GetCarryPlan()
local mine = plan.players[lobbyComm:GetLocalPlayerID()]
if mine and mine.carriedBy then
    LOG('carried by player ' .. mine.carriedBy)
end
```

## CLobby:SetCarriedPlayers

```lua
CLobby:SetCarriedPlayers( boolean on )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/net/MatchLobbyCarry.cpp)*

The lobby host's choice of a game in which only the fastest PCs simulate.

Turns the mode on or off for this lobby, as the game option Carried Players does. Only the host's game makes the plan: in another player's game the call changes nothing. `net_CarriedPlayers 1` on the host turns the mode on whatever this says.

**Arguments**

1. `boolean` **on**: true: the fastest PCs simulate when a player's PC would slow the game down

## CLobby:SetOwnPrograms

```lua
CLobby:SetOwnPrograms( on )
```

*Interface · since 2026.12.007 · [source](../../../src/moho/net/MatchLobbyCarry.cpp)*

The lobby host's choice of a game that every PC simulates in a program of its own.

**Arguments**

1. **on**
