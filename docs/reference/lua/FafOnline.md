<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: `FafOnline_` functions

65 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## FafOnline_Avatar

```lua
string, string FafOnline_Avatar( string login )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The address of the picture FAF gave a player and its tip; nothing without.

**Arguments**

1. `string` **login**: the player's FAF name

**Returns**

1. `string` **url**: the picture's address; nothing when the player has none
2. `string` **tip**: the picture's description

## FafOnline_BringToFront

```lua
FafOnline_BringToFront()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Brings the game's window up, or has its taskbar entry flash.

## FafOnline_CancelServerRequest

```lua
boolean, string FafOnline_CancelServerRequest()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Cancels the player's request for a game on our servers.

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_CancelSignIn

```lua
FafOnline_CancelSignIn()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Stops waiting for the browser's approval.

## FafOnline_CanHostServerGame

```lua
bool, string FafOnline_CanHostServerGame()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Whether this game can start a server on this computer, or why not.

**Returns**

1. `bool`
2. `string`

## FafOnline_CanSteamInvite

```lua
bool FafOnline_CanSteamInvite()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Whether Steam friends can be invited to the lobby or room this player is in now.

**Returns**

1. `bool`

## FafOnline_Contacts

```lua
table FafOnline_Contacts()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Friends and foes: online ones with login, country, clan and rating, others by id.

**Returns**

1. `table`: the friends and foes; online ones with `login`, `country`, `clan` and rating, the others by id

## FafOnline_DesktopNotice

```lua
FafOnline_DesktopNotice( string title, string text )
```

*Interface · since 2026.12.004 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Show a launcher notification while another application has focus.

**Arguments**

1. `string` **title**: the notice's title
2. `string` **text**: its text

## FafOnline_DisconnectLobby

```lua
bool, string FafOnline_DisconnectLobby()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Disconnects from FAF's lobby while keeping the sign-in token.

**Returns**

1. `bool`
2. `string`

## FafOnline_FeaturedModFiles

```lua
boolean, string FafOnline_FeaturedModFiles( string mod )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Whether the game can play on that featured mod (with a restart).

**Arguments**

1. `string` **mod**: the featured mod's name

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_ForgetServerRequest

```lua
FafOnline_ForgetServerRequest()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Drops a finished request once shown.

## FafOnline_GameListReady

```lua
boolean FafOnline_GameListReady()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Whether FAF's lobby has supplied the first game list, even an empty one.

**Returns**

1. `boolean`: true once the first list has come

## FafOnline_Games

```lua
table FafOnline_Games()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Open and running games. With open and a revision, returns changed open games or nil and the current revision.

**Returns**

1. `table`: the games, each with its `mods` and its `teams`, whose `players` have `login` and, once the lobby told us about them, `id`, `rating`, `games`, `country`, `clan`, `friend` and `foe`

## FafOnline_GiveUpRunningMatch

```lua
FafOnline_GiveUpRunningMatch()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The player won't return to that match.

## FafOnline_Host

```lua
boolean, string FafOnline_Host( table options )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Hosts a P2P game on FAF; with steam, players who have Steam too are linked over it.

**Arguments**

1. `table` **options**: `title`, `map`, `mod`, `password`, `visibility`, `ratingMin`, `ratingMax` and `enforceRating`

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

**Example**

```lua
local ok, why = FafOnline_Host({ title = 'Seton 4v4', map = 'scmp_009', mod = 'faf', visibility = 'public' })
if not ok then
    ShowNotice(why)
end
```

## FafOnline_HostedGame

```lua
table FafOnline_HostedGame()
```

*Interface · since 2026.12.004 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The game this player hosts (running, status, listed, joining), or nil.

**Returns**

1. `table`: `running`, `status`, `listed` and `joining`; nil when the player hosts none

## FafOnline_HostServerGame

```lua
boolean, string FafOnline_HostServerGame( table options )
```

*Interface · since 2026.12.004 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Hosts a game on a server this game starts, listed on the master server.

**Arguments**

1. `table` **options**: `name`, `map`, `scenario`, `seats`, `code` and `port`

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_Join

```lua
boolean, string FafOnline_Join( string uid, [string password] )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Asks FAF to join that game; the match starts in this game.

**Arguments**

1. `string` **uid**: the game's id in FAF's list of games
2. `string` **password** (optional): the game's password

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

**Example**

```lua
local ok, why = FafOnline_Join(game.uid, passwordEdit:GetText())
if not ok then
    ShowNotice(why)
end
```

## FafOnline_JoinServer

```lua
boolean, string FafOnline_JoinServer( string key, [string code] )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Joins a game on our servers or a player's, or says why not.

**Arguments**

1. `string` **key**: the game's key in the list of server games
2. `string` **code** (optional): the code of a private game

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_LiveReplay

```lua
boolean, string FafOnline_LiveReplay( [string uid], [boolean checkOnly] )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Check, start, poll or cancel a live replay.

**Arguments**

1. `string` **uid** (optional): the game's id
2. `boolean` **checkOnly** (optional): true to only ask whether the game can be watched

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_MakeRoom

```lua
bool, string FafOnline_MakeRoom( {name=, map=, region=, players=, code=} )
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

A room in which players gather for a game on our servers.

**Arguments**

1. `table` **options** with the fields `name`, `map`, `region`, `players`, `code`

**Returns**

1. `bool`
2. `string`

## FafOnline_MatchProblem

```lua
FafOnline_MatchProblem( string text )
```

*Interface · since 2026.12.004 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The match's lobby couldn't start the game: logged, and the launcher shows it.

**Arguments**

1. `string` **text**: what went wrong, as a sentence for the player

## FafOnline_OpenSignInPage

```lua
FafOnline_OpenSignInPage()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Hands FAF's sign-in page to the browser (again).

## FafOnline_Party

```lua
table FafOnline_Party()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

This player's matchmaker party: owner, members, invites.

**Returns**

1. `table`: `owner`, `members` and `invites`

## FafOnline_PartyAccept

```lua
boolean, string FafOnline_PartyAccept( string id )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Joins the party of the player who invited this one.

**Arguments**

1. `string` **id**: the FAF player's id

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_PartyDecline

```lua
boolean, string FafOnline_PartyDecline( string id )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Forgets a party invite.

**Arguments**

1. `string` **id**: the FAF player's id

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_PartyInvite

```lua
boolean, string FafOnline_PartyInvite( string id )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Invites a player into this player's matchmaker party.

**Arguments**

1. `string` **id**: the FAF player's id

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_PartyKick

```lua
boolean, string FafOnline_PartyKick( string id )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The party's owner removes a member.

**Arguments**

1. `string` **id**: the FAF player's id

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_PartyLeave

```lua
boolean, string FafOnline_PartyLeave()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Leaves the matchmaker party.

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_Player

```lua
table FafOnline_Player( string login )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

What FAF's lobby said about a player: id, country, clan, avatar, ratings; or nil.

**Arguments**

1. `string` **login**: the player's FAF name

**Returns**

1. `table`: `id`, `login`, `country`, `clan`, `avatar`, `avatarTip` and the ratings (`mean`, `deviation`); nil when FAF's lobby has not named the player

## FafOnline_Players

```lua
table, number FafOnline_Players( string text, [number limit] )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The players online in FAF's lobby whose login holds the text.

**Arguments**

1. `string` **text**: a part of the login; empty for everyone
2. `number` **limit** (optional): the most players to return; 100 without it

**Returns**

1. `table` **list**: the players found
2. `number` **total**: how many players are online when the text is empty, otherwise how many logins hold it

**Example**

```lua
local _, online = FafOnline_Players('', 1)
counter:SetText(online .. ' players online')
```

## FafOnline_PlayReplayOn

```lua
boolean, string FafOnline_PlayReplayOn( string init, string replay )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Starts the game again on a replay's own game files (FafGameFiles_Prepare's init file), playing the replay; quit this one after.

**Arguments**

1. `string` **init**: the init file `FafGameFiles_Prepare` made
2. `string` **replay**: the replay's file

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_PutRunningMatch

```lua
FafOnline_PutRunningMatch()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Not now: the match stays on screen but isn't asked about again.

## FafOnline_Queues

```lua
table FafOnline_Queues()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

FAF's matchmaker queues and this player's search.

**Returns**

1. `table`: the queues, and which of them this player searches in

## FafOnline_ReplayFilesDone

```lua
boolean FafOnline_ReplayFilesDone()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

On a replay's own game files: the replay is over (or there is none), so the game goes back.

**Returns**

1. `boolean`: true when the game should go back to its own files

## FafOnline_RequestServerGame

```lua
boolean, string FafOnline_RequestServerGame( table options )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Asks our control service for a game the player hosts.

**Arguments**

1. `table` **options**: what game to ask for

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_RestartGame

```lua
boolean, string FafOnline_RestartGame( [boolean check] )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Starts the game again on the files it was started on (options that take effect at a start), or with check only says whether it could; quit this one after.

**Arguments**

1. `boolean` **check** (optional): true to only ask whether it could

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_RestartOn

```lua
boolean, string FafOnline_RestartOn( string mod, table action )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Starts the game again on that featured mod's files, with the action for the new start; quit this one after.

**Arguments**

1. `string` **mod**: the featured mod's name
2. `table` **action**: what the new start does first

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_RetryLobby

```lua
boolean FafOnline_RetryLobby()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Connects to FAF's lobby again now, when the connection failed or was disconnected.

**Returns**

1. `boolean`: true when a new connection was started

## FafOnline_ReturnFromReplayFiles

```lua
boolean, string FafOnline_ReturnFromReplayFiles()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

On a replay's own game files: starts the game again on the files it was first started on; quit this one after.

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_ReturnInit

```lua
string FafOnline_ReturnInit()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

On a replay's own game files, the init file the game goes back to; else nil.

**Returns**

1. `string`: the init file's path; nil on the game's own files

## FafOnline_ReturnToMatch

```lua
bool, string FafOnline_ReturnToMatch()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Goes back to that match, or says why not.

**Returns**

1. `bool`
2. `string`

## FafOnline_Room

```lua
table FafOnline_Room()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The room server's regions and the room this player is in, or nil without a room server.

**Returns**

1. `table`

## FafOnline_RoomDo

```lua
FafOnline_RoomDo( string what )
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

In the player's room: 'ready', 'notready', 'start', 'leave' or 'forget'.

**Arguments**

1. `string` **what**

## FafOnline_RunningMatch

```lua
table|nil FafOnline_RunningMatch()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The match the player's game crashed in, and whether they can return to it.

**Returns**

1. `table|nil`

## FafOnline_Search

```lua
boolean, string FafOnline_Search( string queue, boolean on )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Starts or stops searching in a matchmaker queue.

**Arguments**

1. `string` **queue**: the matchmaker queue's name
2. `boolean` **on**: true to start searching, false to stop

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_Server

```lua
table FafOnline_Server()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The FAF server played on (name, title) and the servers there are, each with the account its kept sign-in is for. A name with '-ru' is the same server through FAF's relay in Russia.

**Returns**

1. `table`: `name`, `title` and the list of servers, each with the account its kept sign-in is for

## FafOnline_ServerGames

```lua
table FafOnline_ServerGames()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The games on our servers, from the control services in control-services.txt.

**Returns**

1. `table`: a list of games

## FafOnline_ServerRequest

```lua
table FafOnline_ServerRequest()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The player's request for a game on our servers, or nil.

**Returns**

1. `table`: the request and its state; nil without one

## FafOnline_SetFactions

```lua
boolean, string FafOnline_SetFactions( table list )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The factions the matchmaker may give this player.

**Arguments**

1. `table` **list**: a list of faction names

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_SetFoe

```lua
boolean, string FafOnline_SetFoe( string id, boolean on )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Adds that FAF player to the foes, or removes them.

**Arguments**

1. `string` **id**: the FAF player's id
2. `boolean` **on**: true to add, false to remove

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_SetFriend

```lua
boolean, string FafOnline_SetFriend( string id, boolean on )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Adds that FAF player to the friends, or removes them.

**Arguments**

1. `string` **id**: the FAF player's id
2. `boolean` **on**: true to add, false to remove

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_SetServer

```lua
boolean, string FafOnline_SetServer( string name )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Plays on FAF's main or test server from now on ('main', 'test'), or on it through FAF's relay in Russia ('main-ru', 'test-ru').

**Arguments**

1. `string` **name**: the server's name

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_SignIn

```lua
FafOnline_SignIn()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Starts FAF's sign-in by device code.

## FafOnline_SignOut

```lua
boolean, string FafOnline_SignOut( [boolean forgetBrowser] )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Forgets the kept sign-in and leaves FAF's lobby; with forgetBrowser also opens FAF's sign-out page in the browser. Returns ok, why.

**Arguments**

1. `boolean` **forgetBrowser** (optional): true to also open FAF's sign-out page in the browser

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_Social

```lua
table FafOnline_Social()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The player's FAF friends and foes: {friends = {[id] = true}, foes = {...}}.

**Returns**

1. `table`: `friends` and `foes`, each a table with the player ids as keys

## FafOnline_Status

```lua
table FafOnline_Status()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The in-game launcher's FAF sign-in, lobby and match state. Absent on the original executable.

**Returns**

1. `table`: `signIn`, `login`, `lobby`, `server`, `match`, `matchGame`, `matchMessage`, `notice`, `loadedMod` and more

## FafOnline_SteamFriends

```lua
table|nil FafOnline_SteamFriends()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The player's Steam friends who are online, {{id, name, playing}, ...}, those in the game first; nil while Steam isn't connected.

**Returns**

1. `table|nil`

## FafOnline_SteamInvite

```lua
bool, string, bool, bool FafOnline_SteamInvite( string id )
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Invites that Steam friend to the lobby or room this player is in, or says why not; then whether its password went along, and whether the friend is asked for it.

**Arguments**

1. `string` **id**

**Returns**

1. `bool`
2. `string`
3. `bool`
4. `bool`

## FafOnline_SteamState

```lua
string FafOnline_SteamState()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

'ready', 'starting', 'failed' or 'off': whether a game can run over Steam now.

**Returns**

1. `string`

## FafOnline_StopHostedGame

```lua
FafOnline_StopHostedGame()
```

*Interface · since 2026.12.004 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Takes the hosted game off the list and ends its server.

## FafOnline_SwitchTo

```lua
boolean, string FafOnline_SwitchTo( string mod )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

Mounts that featured mod's game files in place of the current ones, with no new start; the menus' Lua has to be built anew after.

**Arguments**

1. `string` **mod**: the featured mod's name

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafOnline_TakeDiscordJoin

```lua
string | nil FafOnline_TakeDiscordJoin()
```

*Interface · since 2026.12.004 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The FAF game (uid) a friend's Join click in Discord asked for, once.

**Returns**

1. `string | nil`: the game's uid, given once; nil without a click

## FafOnline_TakeResume

```lua
table FafOnline_TakeResume()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

What to do after a restart on another featured mod (once), or nil.

**Returns**

1. `table`: the action `FafOnline_RestartOn` was given, once; nil without one

## FafOnline_TakeSteamJoin

```lua
table|nil FafOnline_TakeSteamJoin( [bool look] )
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/OnlineLauncher.cpp)*

The game of the invite the player accepted in Steam last, once (with look it stays): {uid, server, password, friend, late}, late when it waited too long to be joined.

**Arguments**

1. `bool` **look** (optional)

**Returns**

1. `table|nil`
