# The game's own network (native mode)

Issue #274. The game runs every peer link itself: ICE over libjuice, a link that FAF's Java ICE adapter accepts as one of its own, and WebRTC between two of our builds. No ICE adapter runs beside it.

In native mode a FAF client doesn't run the game's lobby or relay its messages. It hands the game the player's sign-in and the game to play, and the game signs in to FAF's lobby server and does the rest. [LAUNCHER_HANDOFF.md](LAUNCHER_HANDOFF.md) has the details and says who may start the game that way. The in-game launcher's own matches run the same way. The lobby server needs no change.

## The lobby server's messages for the game

Inside the game, FAF's lobby connection and the game's launcher link pass these to each other in memory (`src/online/GameLink.h`, `moho::LAUNCHLINK_AttachInProcess`). The names are FAF's lobby server's.

1. **On the game's `GameState Idle`** the game's lobby connection gives its link:
   - `IceServers [json]`: the TURN/STUN list for this game, as a JSON text: a list of `{urls, username, credential}` (`urls` may be a list or a single string, `url` works too), or the API's ICE session object with the list under `servers`. URLs may be `turn:host:port` or `turn://host:port`, with `?transport=udp|tcp`.
   - `CreateLobby [init mode, port, login, id, 1]`: init mode 1 for matchmaker games, else 0; the port may be 0.
2. **Every lobby-server message with `"target": "game"`**, with its arguments as the server sends them:

   | Message | Arguments | What the game does |
   |---|---|---|
   | `HostGame` | map | a new game session |
   | `JoinGame` | login, id | a new game session; a link to the host as answerer |
   | `ConnectToPeer` | login, id, offer | a link to that player, offerer when `offer` is 1 |
   | `DisconnectFromPeer` | id | closes the link |
   | `IceMsg` | sender id, text | that player's signalling, for its link |

   The link has no booleans: `offer` goes as an int (0 or 1).
3. **Every game message goes to the lobby server**, the game's signalling `IceMsg [receiver id, text]` included. The server routes it: `GameConnection.handle_ice_message` sends it to the receiver's game as `IceMsg [sender id, text]` (FAF's server `server/gameconnection.py:465-485`).

Link states are in the game log (`NETLINK: peer …`).

## When the game crashes in a match

The player starts the game again and comes back to the match (issue #275). This works in every FAF match the game itself runs, whether from its in-game launcher or handed over by a FAF client, as long as every player's engine takes a returning player. It is on by default; `net_LauncherRejoin 0` turns it off. A match with Carried Players or Crash Protection on has no such way back: there a program beside the window plays the match and starts a new window after a crash ([CARRIED_PLAYERS_LOBBY.md](CARRIED_PLAYERS_LOBBY.md)), so the launcher doesn't keep such a match, and a player whose whole PC fell out can't return.

**Versions.** The returning game goes on from a save of another player's game, and a save only loads in the build that wrote it, with the same word size (32 or 64 bits). So a seat is held, and the way back offered, only while another player in the match plays the same build. A player on another build answers a request for the save with `ERejoinRefusal::Build`, and the returning game asks the next one.

**Two players at once.** A returning game needs an answer from every player who is still in the match or whose seat is held. Two players on the way back at the same time therefore can't get in: each is told so as soon as the others have answered, and can try again once the match has stopped waiting for the other one. Each is told so only after the whole save of the match has arrived (9.4 MB in a test after a little over two minutes of play), and the second transfer slows down once the first player has given up, so the answer can take up to about 40 seconds. When every player's game is gone, as after two crashes in a 1v1, no game holds the match any more and nobody can return to it.

**While the match runs.** The game's launcher starts the match with `/rejoinoffer /rejoinkeyfile <file>` and sets `net_PeerFeatures` and `net_RejoinAccept` to 1 for that match only. Both go back to what they were when it ends. As the match begins, the game writes a new private key for its seat to that file (`seat_<game>_<player>.key` in the launcher's data folder, one per match); only the public half goes to the other players. Once every player's engine has announced that it takes a returning player, the game names everyone's place in the order stream (`RejoinOffer`). With the original game in the match, or no other player on the same version, that never happens, and a lost player is handled as in the original game. The same goes for a game that crashes before this, while the map loads or in the first seconds of the match: it has no way back.

From the start of the match the launcher keeps a small file, `running_match.json` beside the preferences (`src/online/RunningMatch.h`): FAF's game number, the player, the seat's place and key file, the match's switches, and who the lobby server named in `JoinGame` and `ConnectToPeer`. The server sends those once, so the file is what a restarted game has of them. The file goes when the match ends, when the player leaves it, or when the player gives the seat up. After a crash it is still there. The players in the match aren't told that somebody gave up: they vote the seat out, or it is held until its time is used up.

**The way back** (`src/moho/app/PeerReturn.h`, decided in `src/online/ReturnPlan.h`):

1. The restarted game signs in to FAF's lobby server and waits for its list of games. A match that is no longer listed as playing is over. The lobby server and the game service each send a list, and only one of them has the match, so this is decided 5 seconds after the last list.
2. It sends `restore_game_session` with the game's number. FAF's server keeps the seat of a player whose connection was lost for as long as the game runs, and passes that game's messages to the new connection from then on. It answers only when it refuses (`game_restore_failed`).
3. It asks FAF's API for ICE servers again, as for any match, and gives its own launcher link `IceServers`, `CreateLobby`, then the remembered `JoinGame` and `ConnectToPeer`, each link in the role it had. The game never reports `Idle` or `Lobby`: the server would take the running match for a lobby again.
4. Each side of a link starts it again. The player who offered it first offers again; the other answers a new offer at any time, so a returning player who used to answer waits for the next offer, which comes within about ten seconds of the last one failing.
5. The game takes its seat (`/rejoin`): it proves the seat with its key to every other player, gets the match's recording and a save from the first of them whose link comes up, and catches up. A player who has left the match meanwhile never answers: once all the others have, and each says that one has left, the game goes on without that answer.

**Who still plays.** FAF's server doesn't tell the launchers who leaves a running match, but the game knows: it sends `RejoinOffer` again, with only the players still in the match, whenever one leaves. A player it no longer names isn't asked on the way back. When it names only the player's own seat, nobody who is left could give the game back (they play other builds), and the way back is closed. A game that has come back sends one too, once it has caught up, so a launcher that keeps `/rejoinoffer` in the returning game's switches hears that the player is back in play. The seconds in it are always the option's full limit.

**How long the match waits.** The lobby option `ScfaRejoinWait` is the total time one player may be away in the whole match, in seconds (300 without the option, 0 for no such limit). Every second between losing contact and playing again counts, over every crash. A game that was started again has counted nothing itself, so each of the others tells it how long everybody was away, themselves included (`RejoinAway` in `src/moho/net/PeerFeatures.h`). It uses the shortest count, so no player can use up another one's time with a false number. The launcher works out what is left from three numbers in `running_match.json`, since a restarted game can't ask the others before it is back: `alive`, when the player was last known to play (written every five seconds, off the game's thread), `wait`, the option, and `away`, the seconds used up by earlier absences. `away` grows only when the player has caught up, so a second crash on the way back goes on with the same absence. `PEERRETURN_State` gives the rest as `secondsLeft`. Once it is used up, plus 15 seconds because the others notice an absence a little later, the way back is refused with that reason.

It fails for good, with the reason shown, when a player voted the seat out, the key is gone or not accepted, FAF no longer counts the player as part of the match, or nobody else in the match plays the same build. Another try may work when a player doesn't answer within a minute, when no more of the game arrives for 90 seconds (the game that sent it may have crashed too), or when another player is on the way back. A game that another launcher started with `/rejoin` tells it so with `RejoinFailed <1 or 0> <reason>`: 1 when another try can't help, 0 when it may. Without the message (an older game, or no connection yet) the failure counts as final. The save loads only in the build that made it, so an update between the crash and the return closes the way back.

FAF counts the player as in the match again as soon as it has taken `restore_game_session`, also when the game then doesn't get in, and lets them into no other game meanwhile. A failed try that may work later says nothing, since `GameState Ended` takes the player out of the match for good, and the next one doesn't ask again. A refusal for good, or giving up after a failed try, sends it.

**The replay.** The returned game writes the whole match from its first beat, taking the beats before the return from the recording it got, and sends that to FAF's replay service as a new stream. The stream that broke off at the crash is the shorter one.

## Telling our exe from the original

In FAF both files are `ForgedAlliance.exe`, and the x86 build is 32-bit like the original, so a launcher reads the exe's version resource (issue #314, `src/moho/app/MohoVersion.rc`):

| Field | Our exe | The original |
|---|---|---|
| `ProductName` | `scfa-re` | `Supreme Commander Forged Alliance` |
| `ProductVersion`, `FileVersion` | the release tag, for example `2026.11.001` or `2026.11.001-nightly`; any other build has its commit, for example `7104a74` | `1, 5, 0, 1` |
| numeric file version | `2026.11.1.0` for that tag; `0.0.0.0` for other builds | `1.5.0.1` |
| `FafGameVersion` | the FAF game version the build is made for: the newest one whose engine patches it carries, for example `3841`. The engine reads the game version it plays from the game data's `/lua/version.lua`, so nothing patches the exe. Game data newer than this needs engine patches the build lacks: the game logs that it may desync and the in-game launcher shows a notice, so a client should not start this build for it | absent |
| `FafTestedGameVersions` | the FAF game versions the build's replay parity checks play, ascending and comma-separated, for example `3835,3840` | absent |
| `ScfaNativeNetwork` | `gpgnet`: the exe takes `/gpgnet` together with `/nativenet` ([LEGACY_GPGNET.md](LEGACY_GPGNET.md)) | absent |

A launcher checks `ProductName` only, under the string table `040904b0`. On Windows it is `VerQueryValue` with `\StringFileInfo\040904b0\ProductName` (JNA's `Version` in Java). A launcher that also runs on Linux, where the game runs under Wine, reads it from the file's resource section instead.

## Game command line

| Option | Meaning |
|---|---|
| `/nativenet` | native mode (the console variable `net_NativeNet 1` does the same) |
| `/nativenetrelay` | only TURN-relayed candidates: the client's "force relay" setting, or the API session's `forceRelay` |
| `/steamlinks` | every game of this player's links over Steam where the other player has it too, as `net_Steam 2` ([Steam links](#steam-links)) |
| `/nativenetbind <address>` | ICE host candidates use this local address. Optional; for machines that drop loopback UDP to sockets bound to every interface |

`net_NativeNetWebRtc` (default 0; 1 enables it) offers a WebRTC data channel to peers that are our builds too (#239). A channel opens only when both sides offer it. It stays off because raw ICE with the lane came out ahead in the comparison posted on PR #277. `net_NativeNetRedundancy` (default 2) carries game datagrams to those peers on the redundant lane, each repeated up to that many times until acked (#240).

`net_NativeNetEncrypt` (default 1; 0 turns it off) encrypts that lane with peers that offer it too, with keys agreed per connection from public keys in the ICE ufrag (#289). A Java adapter peer keeps the plain ICE link; an older build of ours gets the lane unencrypted.

`net_GameChannel` (default 1) offers the game channel: with a peer that offers it too, each connection carries its stream on a net channel instead of the lane, encrypted with the same keys ([NETWORK_MEASUREMENTS.md](../measurements/NETWORK_MEASUREMENTS.md)). Its ufrag mark, `s+`, is unknown to builds from before it, so between such a build and this one the lane stays on and neither end encrypts it.

## Steam links

A player who hosts on FAF with **P2P (Steam)** in the host dialog runs the game's links over Steam: `ISteamNetworkingSockets` of the running Steam client, as Forged Alliance (app 9420), between the players' Steam accounts. The packets go through Valve's relays, or straight to the other player when Steam finds a way and both accounts allow it. The choice shows only while the game is connected to Steam (`steam_Status`). **Host a game** on the Maps page opens the same dialog on the chosen map; **Host this mission** on the Co-op page asks for P2P or Steam. The players' line in the lobby, the in-game network window, the performance panel (Shift+F11), the network panel and the tray icon name the links that run over Steam.

- **The game is an ordinary FAF game**: it stands in FAF's list and anyone can join. Two players are linked over Steam when both run a build with it and both have Steam; every other pair is linked as without it. A joining player's game learns the mode from the host's link, and from no other player's.
- **ICE stays beside it.** The ICE link is made as always. It carries the signalling, and the game when Steam doesn't connect or fails later; then the game moves to ICE and back once Steam is there again. So the players of a Steam game still learn each other's addresses, and also each other's Steam accounts.
- **What the links say to each other.** `fafSteam: true` in the `IceMsg` JSON tells a peer whose ufrag carries our prefix that this end can use Steam. Then each end sends one `IceMsg` with a `steam` object: `want` (the game runs over Steam), `id` (the sender's Steam ID), `have` (it knows the receiver's), `key` (a public key) and, from the offerer, `iceKeys`. Other clients and older builds of ours get neither.
- **A player who comes back after a crash** has a new link that knows nothing of the round before. `fafLink` in the `IceMsg` JSON and `link` in the `steam` object name the sender's link; when that name changes, or an offer comes without the one it had, the other end drops its Steam connection and keys and starts over. A guest learns again from the host that the game runs over Steam, and a host who comes back learns it from any player. Only a unit test covers this so far (`SteamPath.APlayerWhoComesBackGetsKeysThatFit`, with a stand-in for Steam); no match between two Steam accounts has been left and joined again.
- **Encryption.** A game connection takes its keys once, when it opens. While both ends can still use Steam, the game's datagrams wait until one round over Steam has settled whether new connections take the keys of the Steam signals or those of the ICE attempt. The wait ends after 20 seconds without a Steam connection, after 4 when the peer has Steam but doesn't want it for this game, or at once when the peer has no Steam.
- With `/nativenetrelay` Steam too is told to use Valve's relays only, so the address stays hidden.
- A path picked in the network panel (relay only, no relay) is one of ICE's: such a link leaves Steam until **Auto** is picked again.

`net_Steam` (default 1): 1 uses Steam in games hosted so, 2 (or `/steamlinks`) in every game, with the players who have 2 as well and with those who joined a game this player hosts, 0 never, which also keeps this player's Steam account from the others.

## Steam invites

A player in a lobby invites Steam friends with **Invite from Steam** in the players' heading or from an empty seat's menu, and in a room with the same words at the top of the room's window. The list holds the friends who are online, those in Forged Alliance first. It works for every place in the host dialog (P2P over ICE or Steam, Client-Server, the player's own PC, a room), with the password or join code where there is one. It shows while the game is connected to Steam (`steam_Status`), the lobby is listed, and the game hasn't started. A full co-op game, server game or room has none until a place is free. Matchmaker games and games whose seats are all given out (a tournament's, a room's once it is on its server) have no invites.

- **The invite** (`InviteUserToGame`) is the text `+scfa_join faf:<game>[:<password>]` or `+scfa_join server:<game>[:<password>]`, the password in Base64. Steam delivers it to the chosen friend alone, and their game joins with the password without asking for it. The password isn't encrypted: whoever is invited has it, as if the host had told them. When the game doesn't know the password any more (a room found again after a restart), the inviting player is told that the friend will be asked for it.
- **Join Game in Steam's friends list** comes from the rich presence key `connect`, which every Steam friend of the player can read. It names the game and never carries the password, so joining a passworded game that way asks for it. A game for the host's FAF friends has no **Join Game**, because FAF would refuse most Steam friends. Steam's own **Invite to Game** (friends list, overlay) sends this text as well, so its invites bring no password either; the game's own list does.
- **Accepting** goes the launcher's usual way into the game: map, mods and game files are fetched, and FAF's own checks still count (a friends-only game takes only the host's FAF friends). The game's window comes to the front, or its taskbar entry flashes, except during a battle. Inside another lobby or a room the player is asked before leaving it. An invite that can't be followed yet (no sign-in to FAF, a battle, a skirmish, FAF's own lobby screen, which doesn't ask) waits up to 10 minutes. The launcher says that it waits for the sign-in, and afterwards when the lobby has closed or the invite has become too old. Only the invite accepted last counts.
- **The lobby has to be scfa-re's own.** A lobby that FAF's client started has no invites, and neither has FAF's own lobby screen.
- **The friend's scfa-re has to be running.** Steam hands the invite to the running game. Steam's list says only that a friend plays Forged Alliance, not whether it is the original game, which ignores the invite. Without a running game, Steam starts app 9420 with the text on its command line, and that is the original game, unless the friend's launch options in Steam start scfa-re. scfa-re reads the invite from its command line, once.
- A text that isn't exactly of this form does nothing: friends' games write it, so it is read as a stranger's.

## Inside the game

`src/moho/net/NetlinkPeers.cpp` (`NATIVENET_*`), on the game's own peer links (#233):

- `CGpgNetInterface::PullTask` passes each launcher message to `NATIVENET_HandleCommand` first.
  - `IceServers` and `IceMsg` are taken there.
  - The server's `JoinGame [login, id]` and `ConnectToPeer [login, id, offer]` start the link. They are then rewritten to the shipped form `[address, login, id]` with the peer's engine address (`240.x.y.z:p`, `src/netlink/EngineLinks.h`), so the lobby script runs unchanged.
  - `DisconnectFromPeer` closes the link; `HostGame` and `JoinGame` start a new session.
- `CreateLobby` gives the game its own player id for the links.
- Signalling from a link goes out as `IceMsg [receiver id, text]`.
- When the game sends `GameEnded`, links stop restarting.

## Network panel

With no adapter there is no adapter window, so the game shows its links itself and lets the player act on them (#322): `net_ShowPanel 1`, or Ctrl+Shift+F11 in the game window (F11 alone stays FAF's connectivity screen). The renderer draws it in the same pass as the debug overlays (`src/moho/app/NetworkPanel.cpp`), so it shows in the lobby, on the loading screen and in a game, over Direct3D 11, 12 and Vulkan. Mouse presses on the panel go to the panel, with the release that ends them; the game never sees them, and moves still reach it. Its text is Consolas from Windows' fonts folder, drawn from an MSDF atlas like the interface's text; without that file it is Courier New through GDI.

Along the top: **Copy diagnostics** (the build, every link with its counts, the log file's path and the network log lines), **Log folder**, and **X** to close. Three tabs:

- **Peers**: one row per peer.

  | Column | From |
  |---|---|
  | state | the link's state (`LinkStateName`); `#n` after the n-th connection attempt |
  | path | `direct` or `relayed`, then the selected pair's candidate types, local/remote (`host`, `srflx`, `prflx`, `relay`); `Steam (Valve's relays)` or `Steam (direct)` while the game runs over Steam |
  | round trip | the offerer's echo; on the answerer, which sends no echo, the lane's smoothed RTT, or the game channel's on a link that runs it; on neither, the median of the last nine round trips the game's own packets show (each names the serial it answers, as the game's ping reads it) |
  | loss, resends, copies | the game protocol's own counts on this link (`src/netlink/GameCounters.h`, as faf-netbridge's statistics lines): serial numbers that never arrived, DATA packets the game sent again because no acknowledgement came in time, and DATA packets sent twice on purpose while the link has resent lately (`net_DuplicateGapMs`). On a link with jitter the resends include packets that were only late, and each one turns the copies on for 10 s, so both counts can climb with nothing lost |
  | lane | `encrypted`, `plain` or `off` (#240, #289) |
  | picked | the path picked for this link: `auto`, `relay only`, `relay via host:port` or `no relay` |

  A click on a row selects the peer. Under the table: **Reconnect** (as the link is), **Auto**, **Relay only**, **No relay**, and **Relay via** one button per TURN server. Each reconnects the link on that path and keeps it for the link's later attempts. Auto is FAF's adapter policy: every candidate type on the first attempt, no host candidates after one attempt within 2 minutes, relayed only after two. A picked path holds over that policy and starts it afresh. With `/nativenetrelay` the game takes relayed candidates only, and No relay is greyed out.
- **Log**: the game log file's path and the last 200 `NETLINK:` and `NET:` lines, 18 at a time; the mouse wheel and **Older** / **Newer** scroll, **Copy log** copies them.
- **ICE servers**: the TURN and STUN servers new links use (from `IceServers`), with **Every peer through this relay** per TURN server, and Auto, Relay only or No relay for every peer at once.

**Log folder** opens Explorer with the log file selected (`SHOpenFolderAndSelectItems`). When the shell refuses, for example for a game run as another Windows user than the desktop's, the log file's path goes on the clipboard and the panel says so.

Each end of a link filters candidates by its own attempt history, the peer's included, so a path picked on one end alone could lose to the other's policy. The pick therefore travels with the candidates: a `fafPath` field (`auto`, `relay` or `norelay`) in the `IceMsg` JSON, sent only to a peer whose ufrag carries our prefix, since the Java adapter rejects unknown fields. Our peer follows it for that attempt; `auto` restarts its policy once. Older builds of ours ignore the field.


## Tray icon

With no adapter there is no adapter tray icon either, so the game shows one while it runs its own links (#321, `src/moho/app/NetworkTray.cpp`, switch `net_TrayIcon`). It comes with the first link setup (native mode), or with the first launcher notice that arrives while another app is in front (a Windows notification needs the icon), and goes when the launcher link shuts down or the game exits. Its tooltip counts links up, relayed and lost, and those over Steam when there are any (one that Steam relays counts there, not as relayed). A click opens its menu:

- one line per peer: state, path and round trip, as on the panel;
- **Network panel**: shows or hides the panel, as Ctrl+Shift+F11 does;
- **Reconnect**: drops the link to one peer and connects again. The offerer offers again at once; when the answerer asks, the offerer notices within 10 s, when its echo goes unanswered. A new attempt within 2 minutes of another offers no host candidates, as the Java adapter does;
- **Open log folder**: Explorer with the game's `/log` file selected; when the shell refuses, the path goes on the clipboard and a notification says so;
- **Copy diagnostics**: the build, every link with its counts, the log file's path and the latest network log lines, for a bug report.

The icon has its own thread and window, so the menu works while the game window is minimised after alt-tab.

## Change points in the launcher

[LAUNCHER_HANDOFF.md](LAUNCHER_HANDOFF.md#what-the-client-does) is the whole contract. For downlords-faf-client (FAForever/downlords-faf-client#3599), when the exe is ours and its version resource says `handoff-signed`:

1. check its signed `release.json` before the launch;
2. sign out of the lobby server;
3. serve the handoff on 127.0.0.1;
4. start the exe with `/scfahandoff`;
5. show the states;
6. sign in again when it quits.

No ICE adapter, no GPGNet listener and no message relay for our exe; the original exe keeps the adapter.

## Testing

`tests/online/LauncherHandoffTests.cpp` plays a client's side of the handoff. Peer links are covered by `tests/net` and by the multiplayer rig (`tools/seat`, mpemu), which drives test builds.

A crash and a return are covered by `tests/online/ReturnPlanTests.cpp` and, with real games, by the scenarios `2p-return-launcher`, `2p-return-launcher-host`, `2p-return-launcher-twice` (the same player three times, the last one too late), `3p-return-launcher` and `4p-return-launcher-host` in `tools/scenarios`: a game is killed and started again with nothing about the match on its command line, against a stand-in lobby that gives the seat back as FAF's server does.
