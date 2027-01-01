# Multiplayer saves

Players in a multiplayer game can save it together and continue it later. Issues #579 (overview), #575 (vote and save), #576 (restore from a lobby), #577 (server games), #578 (co-op operations), #580 (save and rehost after a player drops), #608 (the replay of a saved and restored game).

This page describes all of it:

- the vote and the save in lockstep games;
- restoring a save in a lobby, FAF's custom games included, with FAF's lobby server unchanged;
- save and rehost after a player drops;
- server games and co-op operations;
- the replay of a restored game.

Saving is a peer feature ([PEER_FEATURES.md](../modding/PEER_FEATURES.md)). It is offered only when every player's game announces it, so a game with the shipped game in it never sees the vote.

## Who votes

Every active player has to agree. A player is active when:

- their game is still connected: not ejected, and heard from in the last 5 seconds (as FAF's Connectivity dialog counts it);
- they control an army that is still in the game (not defeated).

Observers, AI armies, defeated players and players whose game has crashed or lost its link don't vote. The player who asks agrees by asking.

A vote ends without a save when a voter says no, when 30 seconds pass without every answer, when a voter's link is lost, or when the player who asked leaves. The same player can ask again 20 seconds after their last request.

## When it is offered

The game menu shows "Save game (every player agrees)" in a multiplayer game when every player's engine announces the peer feature `SessionSave` ([PEER_FEATURES.md](../modding/PEER_FEATURES.md)). That needs `net_PeerFeatures 1` on every player, and `net_SessionSave 1`, the default. With a retail player in the game the entry isn't shown and nothing extra is sent.

## The messages

The vote travels as peer feature traffic, `CLIMSG_PeerFeatures` (type 58) with kinds 9 to 12, on the ordered game link. Nothing enters the command stream, so the sim and the replay are the same as without the vote. The asking player's `SaveCommit` is only their word, so every game checks it for itself before it saves or ejects anyone (`SESSIONSAVE_CheckCommit`):

- its own player said yes, if they are still playing;
- it has a yes from every voter over that voter's own link;
- every player it sees as still playing was among the voters;
- for save and rehost, every player named as dropped is one it has lost too.

What can still arrive is waited for until the vote's time is up. Anything else ends the vote in that game with no save and nobody ejected. All integers are little-endian:

| Kind | Name | Payload after the kind | Sent by |
|---|---|---|---|
| 9 | `SaveVoteAsk` | u32 vote, u8 asking client, u8 voter count, one u8 client index per voter, u8 flags (1: save and rehost), u8 dropped count, one u8 client index per dropped player | the player who asks, to every peer |
| 10 | `SaveVoteAnswer` | u32 vote, u8 1 yes / 0 no | each voter, to every peer |
| 11 | `SaveCommit` | u32 vote, i32 beat to save at (-1: where the game leaves the dropped players), 16-byte save id, i64 unix time | the player who asked, once every voter agreed |
| 12 | `SaveVoteEnd` | u32 vote, u8 reason (0 no, 1 timeout, 2 voter left, 3 asker left, 4 failed) | the player who asked |

If two players ask at the same moment, the one with the lower client index wins on every machine.

## The save beat

Every player has to save the same beat. The player who asked picks it when the last yes arrives: the next beat it will issue plus 30. It reads that number and sends the commit while holding the sim driver's lock, the same lock the issue thread holds while it sends beats. So every beat this player has issued leaves before the commit. No other player can run a beat before this player has issued it, so when the commit arrives nobody can be past the chosen beat. The 30 beats of margin give each game's main frame time to hand the save to its driver.

The driver (`CSimDriver::RequestSaveGameAtBeat`) holds the save aside and queues it once exactly that many beats have run (`mDispatchBeat`), before the next beat starts. It can't queue it earlier: a queued save stops the issue thread, and the beat would never come. A save whose beat has already passed fails instead of saving another beat.

## Save and rehost after a drop

A lockstep game can't go past the last beat it has from a player whose game crashed or lost its link: everyone waits in FAF's Connectivity dialog until that player is ejected. Ejecting them runs `CArmyImpl::OnCommandSourceTerminated` (`0x00700FC0`) and FAF's "AbandonedByPlayer", which can give their units away or destroy them. Save and rehost keeps their army as it was instead.

While a player has dropped out (not heard from for 5 seconds, not yet ejected) and still has an army in the game, the game shows a panel with **Save and rehost** (`ScfaSave_Request(true)`). The players still connected vote as for any save; the dropped players don't. When every one of them agrees, every player ejects the dropped players, as the Connectivity dialog's Eject does, and holds the save with no beat (`CSimDriver::RequestSaveGameWhen`).

The remaining games agree on the beat where the dropped players leave (the eject's cut: the lowest last beat any remaining player holds from them), and each game's stream writes their `CMDST_CommandSourceTerminated` in the first beat after the cut (`CClientBase::UpdateState`). Before the driver dispatches that beat it asks the held save whether this beat ends a dropped player; the save is taken then, so it holds the game before the sim hands their army away, at the same beat on every machine. A cut that passes without the save taken fails the vote.

The save marks each player as connected or not when it was taken. In the restore lobby the seats of players who weren't connected are open: the same player can take theirs back, or anyone else can sit there (the engine then gets the new name for that seat, `ScfaSave_Arm`'s replacements). The saved army still has its command source, because the save was taken before the game left the dropped player, so whoever sits in the seat plays that army.

The seat can also stay empty: at the launch the host's lobby puts a stand-in AI in it (`FillOpenSeats` in `restore.lua`), so every army keeps its slot, and the stand-in controls nothing because the restored sim's armies all come from the save.

A lobby numbers command sources by slot, so an empty seat would give every later player another number than the saved game has. Each player's game therefore puts the launch's command sources back in the saved numbering before the game starts (`RenumberSourcesAsSaved` in `SessionSave.cpp`). Each saved player is found by name, or by the name now in their open seat. The empty seat keeps its saved number with no client behind it. The clients' source sets, the local source, each army's sources and the focus army follow.

That army gets no orders and plays on idle. A player who was connected at the save must be there. The host then opens a new lobby, picks the save with Load save and everyone joins it as an ordinary game.

## Server games

In a client-server game the server runs the only sim, so the server saves it (issue #577). `server --save-at-beat <n>` saves once that many beats have run, and the control API's `save` request saves a few beats from now; either writes a multiplayer save into `--out`, with every seat of the match as a saved player. `server --restore <file>.scfamp` starts the server's sim from a save instead of a new game; the match file has to seat the saved players as the save has them, or the server stops with the reason.

The server's sync routing wraps some of the sim's Lua functions in C closures (`remote/SyncRouting.cpp`), and a save stores Lua C functions only by name. A save writes each wrapper as the function it wraps (`gLuaSaveCClosureAs`), and a restored server wraps them again when its first beat's `Sync` arrives, as a new game does.

The players vote in a server game too: the game menu's Save asks the server (`ESeatMessage::SaveVote`, `remote/SaveVoteMessages.h`), which runs the vote (`server/ServerSaveVote.h`). The voters are the humans whose seat is connected and whose army is still in the game; every one of them has to agree within 30 seconds, and one no, a voter losing the connection or the time running out ends it. Then the server saves a few beats ahead, as the control API's `save` does, and tells every player how it went, with the save's file name. Each player's game shows the server's vote in the same panel a lockstep game's vote uses: `ScfaSave_State` reports what the server last sent. A server that doesn't answer an ask within 10 seconds doesn't run votes (an older one), and the panel says so. "Save and rehost" stays a lockstep game's: a server keeps the seats of players who dropped out.

A game hosted on a player's PC ("On my PC") restores from the host's lobby, as an ordinary lobby does: the host picks Load save. The server runs beside the host's game and holds the only sim, so the server restores the save, not the players' games. restore.lua puts the save's id in the game options (`ScfaRestoreSave`) instead of choosing it on each player's game. The game starts the server with `--restore-folder <the host's save folder>`. At the launch the server finds the save there and starts from it, each saved seat going to whoever the host's lobby put in it (the lobby checked who may take which seat, as in any restore). The other players need no copy of the save. The game changes to the save's map, whichever map it was opened on. The server refuses a launch that names a save and another map.

## The file

Each player writes their own copy into their save folder, as `MP_<date>_<time>_<map>_<id>_<player>.scfamp`. The player's name is in the file name because several games on one machine share one save folder. Every copy of one save has the same save id, beat and checksum.

| Part | Contents |
|---|---|
| magic | `SCFAMPS1` |
| u32 | format version, 1 |
| u32 + bytes | the save's own header: save id, beat, sim beat and tick, the newest checksum the game computed and its beat (a multiplayer game checks every `sim_ChecksumPeriod` beats), build, unix time, map, the player whose copy it is, and the players: name, FAF id, army, command source, connected when saved |
| u64 + u64 + bytes | the game's launch information, as the original game's save header (`SSavedGameHeader`: launch info, scenario info, army names): its size, then packed with zstd |
| u64 + u64 + bytes | the game: the keyframe header and the exact sim save that rejoin uses (`gSimExactArchive`), its size, then packed with zstd |
| u64 + u64 + u32 + bytes | optional (issue #608): the game's replay so far, header and every command up to the saved beat: its size, its packed size, the beats it holds (the saved beat minus one), then packed with zstd. A save written before it ends after the game |

The exact save leaves the sim as it was, so saving doesn't change the game that goes on, and loading it continues the game beat for beat. A save from one build loads only in the same build.

## Restoring a save

The host of a lobby presses **Load save** (our lobby screen, beside Launch game) and picks a save. The lobby then:

1. takes the save's map and game options;
2. puts every saved player back in the slot their army had (by FAF id), and the saved AIs back in theirs, with the saved faction, colour and team;
3. tells every player which save it is, as one more message type in FAF's own lobby data (`ScfaRestore`). Each player's game looks for a copy with that save id in its save folder (any player's copy will do) and answers whether it has one (`ScfaRestoreHave`).

A player who hasn't got the save (a new machine, a deleted file) is asked first whether to take the host's copy. A save holds the whole sim, its script code included, so loading one means running what its sender wrote; the loader checks the numbers it uses as sizes and indices, but no check makes a stranger's save safe. Nothing is fetched or loaded before the yes, a no lasts until the host picks a save again, and a player's own copy is used without a question.

After a yes the copy comes over the lobby link: kinds 3 to 5 of the lobby's `LOBMSG_PeerFeatures` ([PEER_FEATURES.md](../modding/PEER_FEATURES.md)).

The player asks for a window of 8 pieces of 60,000 bytes from an offset (SaveWant: save id, offset). The host answers with the pieces (SaveChunk: save id, offset, file size, bytes), or with SaveNone when it hasn't got the save or isn't restoring it. An ask is ignored while more than two windows are still unsent to that player. The player asks for the next window once the last piece of this one is in, so a link never holds more than one window.

The received file is unpacked as a test before it goes into the save folder, under the host's file name, and the player then answers that it has the save. The lobby chat shows the progress by quarters.

Every player's lobby screen shows the restore (`restore.lua` `View`, drawn by `roomview.lua`). The line under the title reads "Restoring a saved game on <map>, saved at <game time>", then a status in green when nothing is missing, else in amber. For the host, the status is what the launch waits for, the same check the launch makes, for example "postman's seat is empty". For the other players it says whether they have the save, or how far the copy from the host has come. Each empty seat says whose it is: "Kept for <name>" for a player who was connected at the save, or "<name>'s army: anyone may take it, else it stays idle" for one who dropped. A player sitting in someone else's saved seat gets a tag: "Plays <name>'s army" in an open seat, or "<name>'s seat" in red where the launch will refuse them.

The launch waits until every saved player sits in their seat and has the save. Then every player's game starts from the save instead of a new game (`SESSIONSAVE_PrepareRestore`): it checks the build and that each saved player has the command source they had, unpacks the game, and hands the sim the saved state as rejoin does. Every new session counts beats from 0, and the restored sim goes on from the saved beat, so the players' checksums stay comparable with the original game's.

The checks rest on how a launch numbers command sources: by army slot, humans first in slot order, then observers (`LaunchInfoBuilder.cpp`, as the binary's `CMatchLobby::AssignCommandSource` at `0x007C4F60`). A lobby with every player in their saved slot gives everyone their saved number. The saved sim checks orders against those numbers, so a player in the wrong seat would control the wrong army; the game refuses to start instead.

FAF's lobby server and client see an ordinary custom game on the save's map. Nothing on their side changes.

A lobby without our screen (FAF's automatic lobby, tests) can restore with `/restoresave latest` or `/restoresave <save id>` on every player's command line.

Headless can play a game's replay on from a multiplayer save: `headless --resume-from <file>.scfamp` checks every checksum the replay recorded after the saved beat.

## Co-op operations

FAF's co-op games run through the same lobby (`lobby.lua` with the co-op mod's hooks, `lobby_coop.cop`), so the vote, the save and Load save work as in any lobby game. Two things differ:

- A campaign refuses to save while a cinematic plays: entering one sets `ScenarioInfo.OpEnded` until it ends (`/lua/cinematics.lua`), and `Sim::SaveState` checks it. A save the players agreed on then waits for the first beat after its own that the sim will save (`CSimDriver::PreparePendingSaveRequestLocked`, at most ten minutes of game time). Every player's sim is the same, so every player saves that same beat. A save at a drop's cut ("Save and rehost") can't move past the cut, so it fails during a cinematic instead.
- FAF's co-op lobby launches every army of the scenario: the players at their `Player` armies, the operation's scripted armies as armies with no AI personality (the co-op mod's `lobbyComm.lua`). Those armies never had a lobby slot, so the lobby restore leaves them out (and civilians too); the co-op lobby makes them again at the launch.

## A server that stops in the game

A server game whose server process stops in the middle of the game (a crash, or the process killed) goes on in a new server process (issue #196). Two switches make it:

- `server --autosave-beats <n>` saves the game every `n` beats into `<--out>/autosave/`, keeping the newest two. A save is written on a background thread and doesn't hold up the sim: in a two-player test game a save took 1.1-6.5 s to write and was 6.6 MB.
- `server --recover <the old --out folder> --out <a new folder>` starts from the newest of those saves that opens. It then plays the old game's replay from the save's beat to the last whole beat it recorded, into the players' seats and as fast as the sim runs, and the players come back to it as to a server they lost. While it catches up, orders from the players are refused, and the players see the game paused for the time it takes. In the test, 302 beats were played in about a second, and both players were back within about 10 s of the old server being killed.

The new server's replay is the whole game: the old replay up to the save, then the beats played again and the rest of the game. The old replay's header has to be the one this match file and build write, or the new server refuses with the reason. For a game that went through a lobby, the new server takes the game options the host set there from the old replay, and checks the rest. Pause allowances start again from the match file's.

What is played again:

- Each player's orders, on the beats they were recorded on. A player who left in that time leaves again on the same beat.
- The old server's own pauses and resumes (an operator's, or while a player was away), also on their beats: a paused game doesn't move on, so the game is only the same with them. They go in under a player's name, so the game shows that player as the one who paused. If the old server had the game paused when it stopped, the new one resumes it once it has caught up; its own operator and away pauses start again from there.
- Not the old server's checksums: the new server makes its own.

While it catches up, the new server takes no pause from its operator and pauses for nobody who is away. A game whose replay records its end isn't recovered: its server stopped after the game was over. A player who had left before the save gets the reconnect window like everyone else, and when it runs out the server ends their seat again; their army is already out of their hands, so this changes nothing in the game.

server-host does this by itself (`--autosave-beats`, default 3000 beats, which is 5 minutes of game time; 0 turns it off). It acts when a lobby's server exits after its game began, other than by ending the game itself (exit 0, 2, 4 or 5) or by being stopped. If the game has an autosave and hasn't ended (no `result.json`), server-host starts a new server once on the same port and CPUs, with `--recover <lobby>/out --out <lobby>/out-r1`. Its log is `server-r1.log`, the lobby's `recoveries` counts it, and a `recovered` warning names the beat. A second stop ends the lobby as `failed`: a crash that the game itself causes happens again on the same beat when the replay is played again.

## Replays of a restored game

A restored game's replay plays from the start of the game to its end, as one game, however many times the game was saved and restored (issue #608).

A game that can be saved keeps a copy of its own replay in memory, header and every command it dispatched. It is the copy rejoin uses (`REJOIN_WrapRecording`). The game needs it because a FAF game sends its replay to the FAF client (`/savereplay gpgnet://...`) and has no file it could read back. The sim's decoder writes each beat's commands to the replay as it dispatches them, on the sim thread. A save is taken there between two beats, so at that moment the copy holds exactly the beats before the saved one. The sim counts from 1, so a save at beat S holds `S - 1` beats. The save keeps it as the file's last part.

A game that starts from such a save writes that replay first, the original game's header and its commands up to the saved beat, and then what it dispatches itself (`SESSIONSAVE_BeginRecording`, used by the game client, a game server and headless `--record`). The restore goes on from the saved beat with the same sim, its checksum checks carry the sim's own beat, and its command sources are in the saved numbering, so a viewer plays the joined replay as one game, with every checksum check matching. A save of a restored game keeps the whole replay from the start, so any number of saves and restores chain. FAF's replay server gets an ordinary replay: the original game's (up to the save) and the restored game's (from the start to the end) are both in the vault.

A server serves observers and a live replay from that replay too. A save written before the replay part restores without a replay; a server then refuses observers and a live replay for it.

A player who took a dropped player's seat shows in the replay under the original player's name, from the original game's header. Rejoining a restored game, which catches up from its recording, hasn't been tried (`net_RejoinAccept` is off by default). When a player drops out of a restored game, "Save and rehost" saves it again for a new lobby.

## Switches

| Switch | Default | What it does |
|---|---|---|
| `net_SessionSave` | 1 | 0 turns multiplayer saves off for this player |
| `net_SessionSaveTestAsk` | 0 | Test switch: this player asks for a save once the game has run this many beats |
| `net_SessionSaveTestAnswer` | -1 | Test switch: this player answers every vote by itself, 1 yes or 0 no |
| `net_SessionSaveTestRehost` | 0 | Test switch: 1 makes this player ask to save and rehost once another player drops out |
| `/restoresavelobby latest\|<path>` | | Test switch: the host's lobby starts restoring that save as soon as it is up |
| `/restoresavelobbylaunch` | | Test switch, with `/restoresavelobby` or `/loadsavepress`: the host launches once the lobby matches the save and every human is ready |
| `/restoresavelobbyaccept` | | Test switch: takes the host's copy of a save without the question |
| `/loadsavepress` | | Test switch: the host's lobby screen presses Load save 5 s after it opens, then the newest save in the list, each through its button's own click handler. In a skirmish it only presses Load save |
| `/savevotepress` | | Test switch: in the game, presses "Save and rehost" when the panel offers it and Save in a vote this player can answer, 3 s after each shows |
| `/restoresavelobbyoption <key> <value>` | | Test switch, with `/restoresavelobby`: changes one game option after the restore set the save's (the launch must refuse it) |
| `SCFA_SAVE_FOLDER` (environment) | | Test hook: this game keeps its multiplayer saves in that folder, so two games on one PC each have their own, as two players' PCs do |

Scenarios: `tools/scenarios/3p-mpsave-vote.yaml`, `3p-mpsave-refused.yaml`, `3p-mpsave-timeout.yaml`, `3p-mpsave-restore.yaml` (after the vote scenario).

## Lua

The game UI reads the vote from the engine (`data/scfa/modules/lua/ui/game/savevote.lua`):

| Function | Returns |
|---|---|
| `ScfaSave_Available()` | whether this game can be saved by a vote, and why not |
| `ScfaSave_Request([rehost])` | asks every active player (with `rehost` true, to save and rehost without the players who dropped out); false and a reason when it can't |
| `ScfaSave_Answer(yes)` | this player's answer |
| `ScfaSave_State()` | `phase` (idle, voting, saving, saved, failed), `text`, `path`, `asker`, `askerIsLocal`, `secondsLeft`, `canAnswer`, `rehost`, `voters` (name, answer, isLocal), `dropped` (names of players who dropped out) |
| `ScfaSave_List()` | the multiplayer saves in the save folder: path, id, map, time, beat, gameSeconds, players, sameBuild |
| `ScfaSave_Find(id)` | the path of a save with that id, or nil |
| `ScfaSave_Launch(path)` | a save's header plus `scenario` (its ScenarioInfo) and `armies` (each army's player options) |
| `ScfaSave_Arm(path [, replacements])` | the next game starts from this save; `replacements` maps a saved player's name to the name now in their seat |
| `ScfaSave_Disarm()`, `ScfaSave_Armed()` | the next game starts fresh; the id of the chosen save |
| `ScfaSave_Fetch(hostId, id)` | asks lobby player `hostId` for their copy of save `id`; false and why when it can't |
| `ScfaSave_FetchState()` | `phase` (idle, fetching, done, failed), `id`, `received`, `total`, `path`, `text` |
