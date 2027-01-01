<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: `FafLibrary_` functions

36 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## FafLibrary_Api

```lua
number FafLibrary_Api( string path, [table query] )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Reads FAF's API (/data/... or /me); FafLibrary_Job(id).data has it.

**Arguments**

1. `string` **path**: the API's path: `/data/...` or `/me`
2. `table` **query** (optional): the request's parameters, name to value

**Returns**

1. `number` **id**: the job's number for `FafLibrary_Job`

**Example**

```lua
local id = FafLibrary_Api('/data/clan', { ['page[size]'] = '10' })
-- later, from the frame function:
local job = FafLibrary_Job(id)
if job and job.state == 'done' then
    Show(job.data)
end
```

## FafLibrary_BugReportInfo

```lua
table FafLibrary_BugReportInfo()
```

*Interface · since 2026.12.006 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

What a bug report attaches: {files, sends, crash, offer}.

What a bug report would attach. The first call also starts keeping this run's log for one.

**Returns**

1. `table` **info**: `files` (a list of `{name=, size=}`), `sends` (false when reports are only saved), `crash` (the time of the newest crash that wasn't sent, or an empty string) and `offer` (whether to ask about that crash)

## FafLibrary_DeleteReview

```lua
number, string FafLibrary_DeleteReview( table options )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Takes the player's review off FAF.

**Arguments**

1. `table` **options**: `kind` and `review` (the review's id)

**Returns**

1. `number` **id**: the job's number for `FafLibrary_Job`; nil when the request can't be made
2. `string` **why**: the reason when `id` is nil

## FafLibrary_DownloadReplay

```lua
number FafLibrary_DownloadReplay( string gameId, string name )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Downloads that game's replay; FafLibrary_Job(id) follows it.

**Arguments**

1. `string` **gameId**: the game's id
2. `string` **name**: the file name to save it under

**Returns**

1. `number` **id**: the job's number for `FafLibrary_Job`

## FafLibrary_Downloads

```lua
table FafLibrary_Downloads()
```

*Interface · since 2026.12.001 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

The map, mod and replay downloads under way: {kind, name, received, total, waiting, retryIn}.

**Returns**

1. `table`: a list of `{ kind, name, received, total, waiting, retryIn }`

## FafLibrary_Events

```lua
number FafLibrary_Events()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

FAF's community events catalogue, as the job's data.

**Returns**

1. `number` **id**: the job's number; `FafLibrary_Job(id).data` has the answer once it is done

## FafLibrary_GenerateMap

```lua
number, string FafLibrary_GenerateMap( table options )
```

*Interface · since 2026.12.004 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Makes a generated map (FAF's map generator) in the maps folder; FafLibrary_Job(id) follows it.

**Arguments**

1. `table` **options**: `name`: a generated map's name, which holds its settings

**Returns**

1. `number` **id**: the job's number for `FafLibrary_Job`; nil when the request can't be made
2. `string` **why**: the reason when `id` is nil

## FafLibrary_HasFetchedMod

```lua
boolean FafLibrary_HasFetchedMod( string uid )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Whether an earlier replay left that mod in the app's cache.

**Arguments**

1. `string` **uid**: the mod's uid

**Returns**

1. `boolean`: true when the mod is in the app's cache

## FafLibrary_InstallMap

```lua
number FafLibrary_InstallMap( table options )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Downloads a map from FAF's vault into the maps folder, mounted at once; without a url, the map in the folder `name`.

**Arguments**

1. `table` **options**: `url` (on FAF's content server; without it, the map in the folder `name`), `name` and `forGame`

**Returns**

1. `number` **id**: the job's number for `FafLibrary_Job`; nil with a reason when the address is not FAF's

## FafLibrary_InstallMod

```lua
number FafLibrary_InstallMod( table options )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Downloads a mod from FAF's vault and makes it usable at once.

**Arguments**

1. `table` **options**: `url` (on FAF's content server), `uid`, `name` and `forGame`

**Returns**

1. `number` **id**: the job's number for `FafLibrary_Job`; nil with a reason when the address is not FAF's

## FafLibrary_Job

```lua
table FafLibrary_Job( number id )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

A search's or download's state, and its answer once done (then forgotten).

**Arguments**

1. `number` **id**: a job's number, as the function that started it returned

**Returns**

1. `table`: `kind`, `state` (`'working'`, `'done'` or `'failed'`), `step`, `message`, `path` and, once done, the answer; a finished job is forgotten after it was read

## FafLibrary_LocalReplays

```lua
table FafLibrary_LocalReplays()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

The replays on this computer: {path, file, source, size, time}.

**Returns**

1. `table`: a list of `{ path, file, source, size, time }`

## FafLibrary_LocalTime

```lua
string FafLibrary_LocalTime( number | string when )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Seconds since 1970 or an ISO time, as this computer's local time.

**Arguments**

1. `number | string` **when**: seconds since 1970, or an ISO time such as `'2026-10-28T19:30:00Z'`

**Returns**

1. `string`: the time on this computer's clock

## FafLibrary_MapPreview

```lua
string, number FafLibrary_MapPreview( string folder )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

A map's small preview from the content server, as Thumbnail.

**Arguments**

1. `string` **folder**: the map's folder name

**Returns**

1. `string` **path**: the picture's game path once it is there; nil until then
2. `number` **id**: the download's job while it is fetched

## FafLibrary_ModsFolder

```lua
string FafLibrary_ModsFolder()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

The vault's mods folder on disk.

**Returns**

1. `string`: the folder's path on disk

## FafLibrary_MountThumbnails

```lua
boolean FafLibrary_MountThumbnails()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Makes the pictures downloaded since the last call readable.

**Returns**

1. `boolean`: true when there were new pictures to make readable

## FafLibrary_News

```lua
number FafLibrary_News( table options )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

FAF's news posts or categories; FafLibrary_Job(id).data.

**Arguments**

1. `table` **options**: `page`, `categories` and `list`

**Returns**

1. `number` **id**: the job's number; `FafLibrary_Job(id).data` has the answer once it is done

## FafLibrary_PrepareReplay

```lua
boolean, string FafLibrary_PrepareReplay( string path )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

A file LaunchReplaySession plays (a FAF replay decoded).

**Arguments**

1. `string` **path**: a replay's file

**Returns**

1. `boolean` **ok**: true when a file to play was made
2. `string` **result**: the file for `LaunchReplaySession`, or the reason when `ok` is false

## FafLibrary_Releases

```lua
number FafLibrary_Releases()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

This engine's releases on GitHub, newest first, as the job's data.

**Returns**

1. `number` **id**: the job's number; `FafLibrary_Job(id).data` has the answer once it is done

## FafLibrary_RemoveMap

```lua
boolean, string FafLibrary_RemoveMap( string folder )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Takes a vault map out of the game and off the disk.

**Arguments**

1. `string` **folder**: the map's folder name

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafLibrary_RemoveMod

```lua
boolean, string FafLibrary_RemoveMod( string folder )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Takes a mod out of the game and off the disk.

**Arguments**

1. `string` **folder**: the mod's folder name

**Returns**

1. `boolean` **ok**: true when it worked
2. `string` **why**: the reason when it did not

## FafLibrary_ReplayInfo

```lua
table, string FafLibrary_ReplayInfo( string path )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

What a replay's head says (title, map, players, mods...).

**Arguments**

1. `string` **path**: a replay's file

**Returns**

1. `table` **info**: what the replay's head says: `kind`, `name`, `host`, `map`, `players`, `mods` and more; nil when it can't be read
2. `string` **why**: the reason when `info` is nil

## FafLibrary_ReplayLength

```lua
number, string FafLibrary_ReplayLength( string path )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

The game's length in a replay, in game seconds.

**Arguments**

1. `string` **path**: a replay's file

**Returns**

1. `number` **seconds**: the game's length in game seconds; nil when the replay can't be read
2. `string` **why**: the reason when `seconds` is nil

## FafLibrary_Report

```lua
number, string FafLibrary_Report( table options )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Sends the player's report of another player to FAF's moderators.

**Arguments**

1. `table` **options**: `reporter`, `player`, `text`, `game` and `time`

**Returns**

1. `number` **id**: the job's number for `FafLibrary_Job`; nil when the request can't be made
2. `string` **why**: the reason when `id` is nil

## FafLibrary_SaveReview

```lua
number, string FafLibrary_SaveReview( table options )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Writes the player's review of a map, mod or game to FAF.

**Arguments**

1. `table` **options**: `kind`, `subject`, `review` (an existing review's id), `player`, `score` and `text`

**Returns**

1. `number` **id**: the job's number for `FafLibrary_Job`; nil when the request can't be made
2. `string` **why**: the reason when `id` is nil

## FafLibrary_SearchMods

```lua
number FafLibrary_SearchMods( table query )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Searches FAF's mod vault; FafLibrary_Job(id) has the answer.

**Arguments**

1. `table` **query**: what to search for

**Returns**

1. `number` **id**: the job's number for `FafLibrary_Job`

## FafLibrary_SearchReplays

```lua
number FafLibrary_SearchReplays( table query )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Searches FAF's replay vault; FafLibrary_Job(id) has the answer.

**Arguments**

1. `table` **query**: what to search for; `exact = false` also finds names that only hold the text

**Returns**

1. `number` **id**: the job's number for `FafLibrary_Job`

## FafLibrary_SendBugReport

```lua
number, string FafLibrary_SendBugReport( table report )
```

*Interface · since 2026.12.006 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Sends a bug report with the logs and the last crashes to this engine's developers.

**Arguments**

1. `table` **report**: `what`, `contact`, `player` and `attach` (whether the logs and crashes go along)

**Returns**

1. `number` **id**: the job's number for `FafLibrary_Job`, whose data is `{number=, sent=}` and whose path is the packed report; nil when the request can't be made
2. `string` **why**: the reason when `id` is nil

## FafLibrary_ShowBugReports

```lua
boolean FafLibrary_ShowBugReports()
```

*Interface · since 2026.12.006 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Opens the folder of the bug reports that weren't sent.

**Returns**

1. `boolean` **opened**: whether the folder opened; always false on Android

## FafLibrary_StopJob

```lua
FafLibrary_StopJob( number id )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Ends a download or a generated map's making that nobody wants any more.

**Arguments**

1. `number` **id**: a job's number; it soon ends as `'failed'` with the message `stopped`, which `FafLibrary_Job` says as for any other. What came of a download is kept, and the next one of the same file goes on from it

## FafLibrary_TakeSharedMods

```lua
table FafLibrary_TakeSharedMods()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

The UI mods the app took from a computer into the mods folder; their list, nil without any.

**Returns**

1. `table`: the list of mods, given once; nil without any

## FafLibrary_Thumbnail

```lua
string, number FafLibrary_Thumbnail( string url )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

A picture of FAF's content server: its game path, or a download.

**Arguments**

1. `string` **url**: the picture's address on FAF's content server

**Returns**

1. `string` **path**: the picture's game path once it is there
2. `number` **id**: the download's job otherwise

## FafLibrary_Upload

```lua
number, string FafLibrary_Upload( table options )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Uploads a vault map or mod folder to FAF.

**Arguments**

1. `table` **options**: `kind` (`'map'` or `'mod'`), `folder` and `ranked`

**Returns**

1. `number` **id**: the job's number for `FafLibrary_Job`; nil when the request can't be made
2. `string` **why**: the reason when `id` is nil

## FafLibrary_UseFetchedMods

```lua
FafLibrary_UseFetchedMods( table uids )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

The mods in the app's cache that the replay just launched needs, until it ends.

**Arguments**

1. `table` **uids**: a list of mod uids

## FafLibrary_UtcDate

```lua
string FafLibrary_UtcDate( number daysAgo )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

The UTC date that many days back, as 2026-10-28T00:00:00Z.

**Arguments**

1. `number` **daysAgo**: how many days back

**Returns**

1. `string`: the date, as `2026-10-28T00:00:00Z`

## FafLibrary_UtcNow

```lua
number FafLibrary_UtcNow()
```

*Interface · since 2026.11.016 · [source](../../../src/moho/app/LauncherLibrary.cpp)*

Seconds since 1970, UTC.

**Returns**

1. `number`: seconds since 1970, UTC
