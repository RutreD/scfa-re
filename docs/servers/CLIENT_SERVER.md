# Client-server games

In a server game one machine runs the only simulation and every player's game shows what that server sends ([the dedicated server plan](../../README.md), `src/server`, `src/remote`). A lockstep game runs the whole simulation on every player's machine and waits for the slowest. This page covers three parts of server games: where the games are listed (the master server), who may host them, and how a player's own units feel responsive although the simulation runs elsewhere.

## The master server

The control service (`tools/cmd/control-service`, [CONTROL_SERVICE.md](CONTROL_SERVICE.md)) is the master server. It runs on our Kubernetes cluster at `scfare-master.draiget.dev` (the older name `c2s-scfa.draiget.dev` stays for games already released). A launcher that reaches FAF through its relay in Russia uses `scfare-master-ru.draiget.dev`: the same server behind the same relay, for networks where Cloudflare hangs. It is never in a game's path: it lists hosts and games, signs players in with their FAF account, places lobbies and passes requests on.

Two kinds of host appear in its list:

| Kind | What runs the game | How it gets listed |
|---|---|---|
| Dedicated host | `server-host` on a server machine, one `server` process per lobby | in the service's configuration, or registered by its operator with an operator key and renewed every heartbeat ([CONTROL_SERVICE.md](CONTROL_SERVICE.md) "Registration") |
| Player-hosted game | a player's own game starts the `server` program next to itself and joins it like any other player | listed by that player's game under `/api/v1/games` with the player's FAF sign-in, renewed every heartbeat |

An entry that misses three heartbeats is dropped, so a host that crashed or lost its network leaves the list 45 to 53 seconds after its last heartbeat at the default heartbeat of 15 seconds (the service checks every half heartbeat).

A player-hosted game runs the whole simulation on the host player's machine, so that player could in principle read what the fog of war hides. Tournaments and rated games therefore stay on dedicated hosts; player-hosted games are for ordinary lobbies, where they replace lockstep's wait for the slowest player with one machine's pace.

### Hosting on your own PC

In the launcher's Host game window, "On my PC" (shown when a master server answers, the game was built with server mode and the server program is beside it, which it is not in the Windows x86 package, nor on Android) hosts a game this way (`src/online/HostedGame.cpp`, `FafOnline_HostServerGame`):

1. The game writes a match file into its data folder (`hosted/match.lua`): the host in seat 1 with a host's powers in the lobby (`MatchLobbyControl = 'player'`), one open seat per other player, each with its own random token.
2. It asks the router to forward UDP port 27300 to this PC (`src/online/PortMapping.cpp`, on libplum: PCP, which includes NAT-PMP, then UPnP-IGD). It then starts `server_x64.exe` (`server` on Linux) from its own folder as a child process, on the game files it has loaded, which are FAF's usual ones (on another featured mod's the game goes to them first), listening on UDP port 27300 over IPv4 and IPv6. The server's output goes to `hosted/server.out`. Closing the game ends the server. On Windows, when the host's game crashes after the launch, the server goes on for the other players and starts a new window, which takes the host's seat again. The seat waits for it, however long it loads ([CARRIED_PLAYERS_LOBBY.md](../network/CARRIED_PLAYERS_LOBBY.md#when-the-window-crashes) says how; `net_KeepSimulating 0` turns it off). In the lobby a crash of the host's game still ends the server. After a crash nobody renews the listing or the router's forward: the game leaves the list, and a player whose connection breaks may not get back in.
3. Before the first listing it waits up to 10 seconds for the router's answer and asks public STUN servers (Google's, Cloudflare's and ours, `faf-ru1.draiget.dev`, which counts only when fewer than two others answer: Google's doesn't in Russia) which outside address this PC's datagrams leave from (`src/online/HostReach.cpp`). It lists the game on the master server with the open seats' join lines and the join code, if one was given, at the address the STUN servers agree on and the outside port the router forwards. When neither is known the address is sent as `:27300` and the master fills in the address the listing came from. The address and port stay as first listed, since claimed seats are matched by their join line.
4. Once the server's log says its lobby is open, the game joins it over `127.0.0.1` like any other player.

Other players see the game in the launcher's games list and join it there: their game claims a seat from the master (with the code, if the game has one) and connects with the join line it gets. The listing is renewed every 5 seconds while the lobby waits and every heartbeat once the game runs, and is taken off when the server ends.

The host can change the map while the lobby is open, as in any lobby (the server runs with `--host-maps`, [SWITCHES.md](../reference/SWITCHES.md)). The host's game tells the server each map its lobby changes to:

- When the server can play it, the game is on that map. The list shows it from the next renewal on, and a host that takes over starts its lobby with it. A map the host downloaded or generated after the server had started is mounted when it is picked.
- When it can't (it doesn't have the map, it is no skirmish map, it has too few start spots), the host's lobby says so and why at once. A launch with it is refused with the same reason.

The seats stay as the game was opened with. A game opened for two players takes two on a larger map too, and one opened for eight goes on offering all its seats in the list on a map for two. FAF's lobby makes observers of the players past the new map's slots, and a server's game has no observers from the lobby: whoever has no slot at the launch is out of the game. The host's lobby says so when more players are in it than the map has start spots.

When the lobby's time runs out without a launch, the players who are in start on the picked map, or on the one the game was opened on when they are too many for it. A game that goes on from a save is played on the save's map.

Players reach the host's PC in one of two ways: the router forwards UDP port 27300 to it, or the two games [meet through both routers](#meeting-through-both-routers). The game asks the router for the forward (`net_PortMapping`); one with UPnP or NAT-PMP turned off needs a port forward made by hand. While the game server starts, the launcher's footer says what the check found (`FafOnline_HostedGame().reach`, `reachCause` and `reachPort`, worded in the player's language), and the log has an `ONLINE: hosted game:` line for each answer:

| `reach` | What it means |
|---|---|
| `open` | the router forwards the port, or the PC has a public address itself (a firewall on the PC can still block players: nothing outside sends to the port to check) |
| `through` | nothing forwards the port, but the network keeps one outside address for the server's socket, whoever it sends to: most players get in by the meeting below |
| `closed` | the router didn't open the port itself; a forward made by hand still works, and the line says so |
| `behind` | the router forwards it, but its outside address is a private one (another router in front), a carrier-grade NAT one (the 100.64/10 range, shared between the provider's customers) or not the one the STUN servers see: a forward on the home router doesn't help; the line points to a game on our servers |
| `unknown` | nothing answered |

The host's game joins its server once this is known, and stays 5 seconds longer on a warning so it can be read. A router that takes only permanent UPnP leases gets one; the game removes it when hosting ends, but a game that crashes leaves it on the router until the router restarts or the port is mapped again.

#### A match with a server of your own

`scfa play dev server` starts a match at once in which a server on the same computer runs the simulation, against computer players: to try a change in the server, or to look at what a player gets from one. The game's option `/ownserver <map> <AIs>` does it ([SWITCHES.md](../reference/SWITCHES.md)). It uses the same class as "On my PC" (`src/online/HostedGame.cpp`), with these differences:

| | "On my PC" | `/ownserver` |
|---|---|---|
| Who can join | players whom the master server's list brings | this game alone: the server listens on 127.0.0.1 |
| Port | UDP 27300 | one that the system chooses, so two such games can run at once |
| Before the match | a lobby | nothing: the match starts when the game has joined |
| Needs | a FAF sign-in and a master server that answers | neither |
| Seats | open ones for other players | one, and up to 15 computer players. Without one the match has no winner and goes on until you leave |

The server's match, output and recording are in a folder of the system's temporary files, which the game's log names (`OWNSERVER:`); the next such game removes those older than a day. The window stays black until the server has loaded the map, about ten seconds with the files on a fast disk. The server ends with the game: Windows and Linux see to it, and on macOS the server watches the game itself (`--parent`). After a crash on Windows it goes on and starts a new window instead, as the server of a game "On my PC" does; with `net_KeepSimulating 0`, and on Linux and macOS, it ends then too.

#### Meeting through both routers

A router lets datagrams in as answers to what a PC behind it sent out. So a game that nobody forwards a port for can still be joined when the host's server and the joining game send to each other's outside address at the same time (UDP hole punching). `net_ServerPunch` (on by default) does this for games hosted on a player's PC, over the sockets the game uses anyway:

1. The server asks two of these STUN servers (Google's and Cloudflare's) from its own port where it is seen from outside, over IPv4 and IPv6. The hosting game passes the answers to the master server with the listing. It and its server talk through two small files in the `hosted` folder (`src/remote/net/MeetingFiles.h`).
2. The joining game asks the same STUN servers from the socket it connects with, and sends the answers with its claim of a seat. The claim answers where the server is seen. Players behind the same outside address as the host also get the server's address inside that network.
3. The master server hands the joining player's address to the host with the next renewal of the listing, which comes every 2 seconds while the port isn't open. The server then sends that address a small datagram every 0.2 seconds until the player is in, 300 at most (a player might name somebody else's address, so the master server also takes only 32 addresses of each player for a game), while the player's game tries every address it knows. The first that answers is used for the game.

The listed address is tried as well, so a forwarded port works as before. Nothing of the game passes through the master server, and there is no relay. Players are told only the addresses of a host whose seat they took, and the host only those of players who took a seat. A server takes no more part in this once its lobby is closed.

It doesn't work in every network:

| Host's network | Joining player's network | Result |
|---|---|---|
| port forwarded | any | listed address |
| one outside address for every destination (most home routers, many carrier-grade NATs) | the same kind | meets |
| another outside port for every destination (some carrier-grade NATs and company networks) | reachable from outside | meets |
| one outside address for every destination | another outside port for every destination | no connection over IPv4 |
| another outside port for every destination | not reachable from outside | no connection over IPv4 |
| a provider's shared address | the same shared address, behind another home router | meets only if the provider's NAT hands its own customers' datagrams back, as RFC 4787 asks of it |
| any with IPv6 | any with IPv6 | meets over IPv6 |

When no way opens within 15 seconds, the joining player reads that the host's PC can't be reached and what the host can do. The joining game's log then names the addresses it was seen at and the ones it tried. A player whose outside address changes during the game comes back in only if the host's port is open.

`tools/meeting-test/run.sh` plays these cases in network namespaces with simulated routers and the real control service; it needs Linux and root in a container.

## Rooms

A room is where players gather before their game has a server. It lives on a room server, a master server that also chooses which operator's machines take a game ([MASTER_LINK.md](MASTER_LINK.md)). The launcher follows one when it knows its address: the first line of `room-server.txt` in the game's data folder, or the environment variable `SCFA_ONLINE_ROOMS`. The builds name none yet, so without that file the launcher shows nothing of rooms.

- **Making one:** "Room" in the Host game window, with the map, the number of players, a region that has servers now and, if wanted, a join code. The room has the game version of its owner, and only players with the same one can join.
- **Joining one:** rooms stand in the games list beside the other server games.
- **In the room:** its window shows who is there and who is ready. The owner starts the game when everyone is. When no server can take it yet, the window says why and the room stays open.
- **A lobby on a server:** where the room's operator runs lobbies, the room gets one a few seconds after it is made, and the launcher takes its players there. They set the game up as in any lobby. When its host launches, the lobby stays open while a game server is made ready; then each player's game goes there by itself, without the launcher. When no game server can be had, the lobby says why and can launch again. Leaving the lobby leaves the room. A room without a lobby starts as described below.
- **To the game:** the room server gives each player their own join line, and the launcher connects with it by itself (`src/online/MasterRooms.cpp`, `PollRoom` in `src/moho/app/OnlineLauncher.cpp`). When that fails, "Join again" uses the same line.
- **Leaving:** closing the game or starting another one leaves an open room. A player whose launcher stops asking is taken out after about 90 seconds, so nobody waits for a player who is gone.

## Back into a game after a crash

When a player's game crashes, or its connection is gone for good, the server keeps their seat. A player may be away from a match for 5 minutes in all (`src/server/AwayTime.h`): the clock runs from the last word of the player's game until they play again, so receiving the game and loading it count too, and another crash goes on with what is left. The host sets the time with the lobby option `ScfaRejoinWait`; a tournament's `ReconnectSeconds` comes before it. When the time is used up, the server ejects the player and a return is refused with that reason. A player who is on the way back at that moment gets one more minute, once. The others play on, and the player's units carry on with their last orders. The others read an announcement under the menu at the top when the player drops out (with the time the seat is kept), is on the way back, plays again or is out for good. Their network panel shows the player as quiet; the Connectivity dialog stays closed, because nobody waits for them.

- **What the game remembers:** from the session's first frame the launcher keeps the match in `running_match.json` beside the game's preferences (`src/online/RunningMatch.h`). A proper end removes the file: the game is over, the player left, or the server ended the game. A crash leaves it. While a window plays the match it holds `running_match.json.lock`, so a second window never offers a match that still runs in the first.
- **When the server is gone instead:** a game that loses only its link tries to win it back for `net_ServerReconnect` seconds (60). After that, or when the server closes the game with a reason, a message takes the place of the Connectivity dialog, says once what happened and offers Exit (`src/remote/ServerGameEnd.h`). After a lost link the match stays on file, because the server may still run it, and the message says that the launcher shows the way back. A server that ended the match takes the file with it; after a fault of the server the file stays, as its host may start it again. A match that ended with its score history shows the score screen and no message. One that the organiser stopped shows the score without a winner, and the message over it.
- **What the next start does:** it looks the match up in the servers' list by its key (`src/online/ServerReturn.h`). While the seat waits, one window asks "Return to the game", "Not now" or "Give up seat", and takes the crash report along. The question says how long the match still waits. After "Not now" the match stays in the top bar and as the first entry of the games list, whatever the sorting, the filters and the search say, with the same countdown. When the match has ended or the seat is given up, the window says so once.
- **Ended** is said only after the server's host answered without the game for four seconds. While no list has come, nothing is said.
- **A game on another player's PC** is offered to its guests in the same way while the master server lists it: asked a second time, the service gives a player the same join line. The list says nothing about the seat's time there, so the question has no countdown. On Windows the server goes on when the host's window crashes and starts a new one by itself, so the host isn't asked; their seat waits without a time limit, and the others read that the match goes on without them until the new window plays. The new window doesn't keep the entry in the list: a guest who crashes after the host did finds the match gone once the entry has lapsed. When the host closes the game the server ends, and the match with it.
- **Not offered:** games started from a room. The launcher can't get their join line again after a restart.
- **Given up** is remembered on the player's PC. The server isn't told and gives the seat up when its time runs out.

## Own units on the client

A server-mode client runs no simulation. A view of beat `B` leaves the server, crosses the network, and waits in the view buffer (`src/remote/client/InterpBuffer.h`), which keeps the display a few beats behind the newest view so a late view doesn't freeze the picture. An order goes to the server and is applied at a later beat. Without prediction, a click moves a unit only after the round trip, the server's beat, the unit's own start (a commander turns on the spot first) and the buffer's depth (measured below: 0.7 s on a LAN, 1 s at 100 ms each way).

`net_ClientPredict` (on by default) shows the player's own units where the server will have them when an order given now takes effect, as Source-engine games do with the local player. Everything else, enemies and allies included, stays on the display's beat.

### The model

- The **lead** `K` is the view buffer's depth, plus how far past the newest view a command sent now goes in, plus how many beats the unit takes to act on it. The server answers every command with the beat it applied it at (`CommandAnswer`); the client keeps the last 32 answers and uses their median (the lower of the two middle ones). An answer more than 20 beats late waited out a stalled link and isn't counted: it says how long the stall was, not how long an order takes now, and every order given into one stall comes back so. Before any answer it assumes 3 beats, and while it holds fewer than three answers that guess counts as one more. After a cut link, the one answer that waited out the cut (65 beats late in a test) used to set the lead alone.
- The sim starts a move a few beats after the order goes in (a path search, the steering's first turn). The client measures that **reaction** for every predicted order, from the beat the order went in to the first view where the unit's step or facing changes (by a fifth of a full-speed step or 10 degrees). It uses the median of the last 9, and before any is measured it assumes 2 beats. A predicted move starts that many beats after its order's beat, so the move shows at the click and the server's own start matches it.
- Each own unit is shown at beat `D + K`, where `D` is the display's beat:
  - up to the newest view `N`, from the server's data, which is exact;
  - past `N`, carried on from the unit's state at `N`. While the data holds an order but doesn't show the unit acting on it yet (at most 10 beats), the prediction runs from the unit's state just before the order's beat instead. So a unit that was already walking turns at once and isn't carried straight on until the server's turn arrives.

    A move order the data doesn't hold yet steers the unit towards its target with its blueprint's `MaxSpeed`, `MaxAcceleration`, `MaxBrake` and `TurnRate`. Each is taken times the unit's own multiplier as the views carry it (speed; acceleration, which scales the brake too; turn). So a unit a buff or an upgrade made faster or slower is led at its own pace, as the sim's steering moves it. The sim takes a slowdown twice (a tank at half speed goes at a quarter of it), and so does the client; whether a unit counts as standing when it sets off, and where it starts to brake, go by the blueprint's own speed and brake. Without such an order the unit keeps the last beat's motion and stops at the target of its last order.

    How it gets there is the simulation's own steering rule, played again by the client (`src/remote/client/PredictSteering.h`): a unit that can drive backwards (`MaxSpeedReverse`) backs up all the way to a target behind it that is nearer than its `BackUpDistance`, and to one further off only until it has turned far enough; under way it first rolls out; tracks and legs lose their sideways motion at `MaxSteerForce`, a hovercraft's body follows its motion at `TurnFacingRate`, units with `RotateOnSpot` turn standing, and a ship that can walk ashore (`LayerChangeOffsetHeight` below -0.5) slows down to half its speed in the shallows off a beach. The client then follows that steering beat by beat in the server's data, so it knows whether the unit is backing up or about to set off again. When the data goes another way for three beats (a crowd, a formation), the unit is carried on by its motion instead. Before this, the client turned every unit's nose to its target and drove it there, so a hover tank sent a few units behind itself was drawn turning round and then, with the server's views, back again. `net_ClientPredictMode 0` brings that back. While a unit still turns towards its target, the simulation checks whether it could stop in time ahead of it, and one without that room stops and backs up. The client does the same, by the map's cliffs, slopes and water and the structures it holds (up to 10 views old: `COwnRouteGuesser::MayStand`). It doesn't check for other units in the way, so a unit the server stops for another is drawn on until the views show it.

    A steered unit has a lead of its own, up to the one above. How long it is led depends on what the client can know:
    - A move of one unit to a point: all the way, as the steering rule gives its path. One under way whose point lies more than 177 degrees off its nose is the exception: it goes on as it did until the views show which way round it turns, as the client's heading for it isn't exact enough to tell, and is shown by the views from then on until its next order. One slow enough and near enough to back up all the way has no such side, and answers at the click.
    - A unit moved in a group, a patrol's first leg, an attack-move, an order towards a target (an attack, a build), and a move with another order queued behind it: from the click until the views show the unit acting on the order. Then its lead goes by half a beat a tick, and it is shown by the views until its next order. The places in a formation, and what the units do to each other on the way, are the server's to say; led all the way, a tank group crossing another was put back in six orders of ten.
      Not all of a group turn at once. The simulation gives each unit a place in the formation, and only the first rows look for their way with the order: a unit further back starts 10 beats later for each row. The client learns that from the views, so until then it shows such a unit turning too early. In four recorded games 17 % of the units under way that a move turned by more than 45 degrees, in a group of four or more, started that much later. Which ones can't be told beforehand: of the units that had waited on their last order 41 % waited on the next, of the others 14 %.
    - A move of one unit whose way passes within two cells of a structure it can't drive through: the same. Between buildings the server may take another gap than the one guessed, or the unit bumps into a building and turns there. The same goes for a way of the client's that doesn't reach the point (one out of reach, or so far off that the search was cut short): the server's ship may set off along the coast the other way.
    - Of those, a unit whose point lies too far off its nose: by the views from the start, as the side it turns round on is a guess too. That is more than 150 degrees for one that stands, goes between buildings or on such a way, and more than 177 for one under way. Between buildings and on such a way that also holds when the first corner of the guessed way and the point itself lie on different sides of it.
    - Any other order (guarding, for one): by the views.
    - A standing unit sent to a point in the map cell it already stands in: by the views. The server counts it as arrived and leaves it where it is.
    - A unit the sim holds in place (stunned, warping in, or with its orders blocked): by the views, so an order given meanwhile doesn't show it setting off.

    A unit left to the views is drawn at the newest of them, not at the display's beat: nothing about it is a guess either way, and it shows an order sooner by as many beats as the buffer holds.

    The sim may take an order and drop it the next tick (a point it finds no way to). When a view after the order's beat shows the unit with an empty queue and it never acted on the order, the order is over for the client too, and the unit isn't driven on.

    A unit led all the way is held against the views too. When they had it more than 1.25 of its full steps from the foretold place for two beats in a row, something the client doesn't know moves it, and its lead goes; it is led again after five beats that came as foretold, or at the next order.

    The step a steered unit is drawn with changes by at most the predicted step's own change and a tenth of a full step a tick, and doesn't turn back where the predicted one doesn't. So a unit that was shown going the wrong way slows, waits or curves onto its place instead of being put back. The drawn facing follows the predicted one the same way.

    A unit in the land or seabed layer changes its height as the terrain under it does, so it climbs the slope it is drawn on. One that hovers or floats goes by the water's level where that is higher.

    When the player takes an order back, moves its target, or changes its kind, the client stops predicting it at once: the units acting on it are shown by the views until their next order. Units that have it further back in their queue go on as they were.

    A move with another order queued behind it is let go of within 1 unit of its point, as the server's unit doesn't stop there; one with nothing behind it is steered until it rests.

    Where and when a steered unit ends and starts is taken from the server too:
    - The server stops steering a unit once it is in the same map cell as its route's end (half a unit to each side). From there on the unit only brakes. So it rests up to half a unit short of the point clicked, and the client has it brake from the same place.
    - That doesn't happen when another order came first. From a beat after that order went in the unit has the new point, and drives on as it was until it acts on it.
    - The first view with a new route still has the corner it was searched from, behind the unit or beside it. The client keeps to its own way until the views show the unit acting on the order, and takes the server's corners from then on.
  - Issue #795: the server sends each player the routes its own land units' navigators follow (the twelfth lane of a view, `src/remote/wire/PathLane.h`): the corners of the route from the point the unit steers at, at most 16, sent when they change. A unit keeping its place in a formation gets none: that place moves with the formation every few beats, so it would go again each time, and the unit doesn't stop there; it is carried on as before.

    Past `N`, two kinds of unit steer from corner to corner with their blueprint's motion and brake by the distance left along the route: a unit whose order the data holds, with a route the server sent after that order went in, and a unit no order of this client's moves. They don't carry on, or steer straight at the order's point through what stands in the way.

    It does so while the data shows it following the route: heading within 45 degrees of the route's next corner, turning towards it, or getting going. A unit the server moves some other way, as a fast unit circling in a group or one pushed in a crowd, is carried on by its own motion (`SPredictConfig::routeWhileFollowed`). The rule was measured with the server probe's `--predict-variants` on the same games. On three games of a 17-unit group it lowered or kept the 95th-percentile error (1.62 to 1.51, 1.18 and 0.87 to 0.85 world units). It lowered the mean in one (0.429 to 0.413) and kept it in the others, with the worst error up to 0.14 higher. A single commander's turn and quick re-orders were unchanged.

    The rule doesn't judge a unit before the data shows it acting on its order, while it gets going, or just past a corner whose next leg bends away. A unit it finds off the route is carried on, never sent back to the guessed route or straight at the order's point.

    A move order the data doesn't hold yet goes by a route the client guesses when the order is given (`src/remote/client/PredictRoute.h`). The guess is a search on the map's cells, from the unit's place to its point, round the blocking terrain, slopes and water the map has and the structures the client holds. The route is straight when nothing is in the way, goes to the nearest reachable cell when the point is shut in, and goes on for the point when the search runs out first. A search takes at most 4000 cells, and all of those for one view's orders 24000 together; past that each further unit gets 64, so a large army sent far off doesn't stall the click. A structure takes the layers of its footprint at the cells the sim marks for it (its blueprint's occupy rects, or else its footprint). A unit's test is the sim's: the ground's caps at its origin cell, less the layers taken there. The server's route for the order replaces the guess once it comes. Structures the client doesn't see (under the fog) and other units are not in the guess.
- What an order starts on screen at the click: a move (`Move`, `FormMove`, `AggressiveMove`, `FormAggressiveMove`) or a patrol to a ground point; an order towards a target (an attack, a build, a reclaim, a repair, a capture); and a Stop.

  It does so for the units it is the next thing to do for. When it replaces their orders, those are all of them. For an order added with shift, they are the units whose queue the views show empty and that hold no order of this client's. The views show a queue about a second late, so a quick second click still finds it empty.

  An order towards a target starts as a move does: the unit turns to the target and sets off for the point where it comes into reach. For an attack the reach is the longest range of its weapons that fire by themselves. For the others it is `MaxBuildDistance` plus its own size and the target's (the longer side of the footprint, or of a unit's skirt), as the sim's range gates add them.

  A unit the sim refuses the order for (one that can't build, reclaim, repair or capture: the tanks in a selection sent to a wreck) keeps what it was shown doing. That point, and a patrol's, is only steered at until the data shows the unit on its way, since where it ends is the sim's to say. A unit in reach already isn't moved. One the server hasn't moved by the measured reaction plus 3 beats (a target in reach of another weapon, one it can't get to) is taken back to the data.

  On an attack-move or a patrol the sim may keep a unit where it is: an engineer first reclaims the nearest thing in the area it searches (its `AI.GuardScanRadius` to each side of its way and past both ends), and a unit with an enemy near stays to fight. The client knows the first case when the order is given (`src/remote/client/FirstTargets.h`). An engineer with something reclaimable in reach isn't moved, and one whose nearest lies further off starts towards that, as for a reclaim order. As in the sim, commanders don't search on an attack-move, a tree or a wreck counts only for a resource whose store isn't over three quarters full, an enemy's unit that stands still counts too, at half its squared distance, and nothing outside the playable area or a no-rush circle does. Left out is what the client leaves to the data: a damaged ally an engineer repairs when both stores are nearly full, and anything under the fog. For those, and for a unit that stays to fight, a unit the server hasn't moved by the measured reaction plus 3 beats is taken back to the data, as for a target.

  Before, engineers reclaiming in a forest and sent on an attack-move were drawn driving off towards the click for a second and then sliding back, while the server's never moved: 1.0 units on average with 50 ms each way and 1.9 with 150 ms, on a live server. With the rule those same games drew them away 0. In the game client (three games each, 50 ms each way), 34 of 90 engineers slid back over 0.3 units after an attack-move before, 5 of 90 now. `scfa_server_probe --order-kind attack-move --spawn-in-trees 1` plays it; spawn storage buildings too, since a game starts with full stores, at which the sim leaves trees alone.

  Any other order that replaces a unit's orders (a guard, a transport order, an upgrade) takes the unit off what was predicted for it: from the order's beat it goes by the data's motion instead of on to an old move's point. An order queued behind others changes nothing on screen until the server gets to it.
- A Stop is predicted too: the unit brakes along the way it goes, at its blueprint's `MaxBrake` (its acceleration when it has none), as the sim's steering does once the order is gone. Without this a stopped unit ran on for the beats it is led (1.2 world units for a unit at 3 units per second led 4 beats) and was then drawn back. Three things in it follow what a live server showed:
  - The sim runs a Stop on the tick after the beat it goes in, and that tick's view has the unit two braking steps on (0.29 units for a commander whose full step is 0.17); every later beat is one step. The prediction makes one braking step a beat from the same beat on, so the shown unit never lurches on the click: it is a beat behind the sim's while it brakes and rests at the same place.
  - The data's own steps are not carried on through a stop. Carried on, the double step read as the unit speeding up: the shown unit jumped 0.43 units in a tick, went 0.14 past the place the server rested it and was drawn back.
  - A unit with another in its way when the Stop comes (a group's unit, mostly) is stopped by the sim's steering as for a collision: at twice the brake, one step a beat from the first. So it rests in less than half the way (0.68 units instead of 1.53 for a tank at 0.34 units a beat). Which of the two the sim picks comes out of its collision check on the tick after the Stop, so nothing in the views before tells. The first view after the Stop does: it holds one step shorter than the pace before, where the usual stop's holds two. From that view on the prediction brakes the unit as hard.
  - Places come rounded to 1/64 unit, so one step is known to a 64th only, and a brake worked out from it rests the unit up to a sixth of a unit off, differently each view. The pace the unit brakes from is the mean of its last steps while they agree (at most four).
- Aircraft that don't fly on wings (gunships: a blueprint with `Air.CanFly`, without `Air.Winged`, that carries nothing) are flown by the sim's rule for them instead of the ground model.

  Each beat such an aircraft wants the velocity towards its point as long as the distance to it, at most its top speed (`Air.MaxAirspeed` times its speed multiplier). It accelerates by `Air.KMove` times that, less its velocity times a damping (`KMove` at top speed, more as the wanted speed drops, at most `Air.KMoveDamping`). Its place moves by the mean of the beat's two velocities. An aircraft already flying acts on a new order from the beat after it goes in.

  A Stop flies it at the place one second of its flight ahead of where the Stop found it, so it brakes into that place. Its speed is read from the last views that came. With one missing, the way between two is flown over the beats between them. After more than three missing beats (a link cut) it is shown where the newest view has it until the next one tells.
  - An aircraft is led only while it is under way on a plain move or a Stop of this client's. It gets its own share of the lead `K`, which starts once it flies at a quarter of its top speed. The share ends when it has come to rest, 12 beats after a Stop, or on an order the client doesn't predict.

    Of a group sent by a plain move the client only guesses each aircraft's place. Once one has flown on the order for four steps, the rule read the other way round says where it flies: from its speed and how that changes comes the velocity it wants, which points to its place. At less than its top speed that velocity is also as long as the way there. The simulation holds an aircraft back before rising ground too, so the way counts only when a reading five beats older names the same place.

    Its height goes on with the climb of its last step, a tenth less each beat.

    A formation move (what the game's click on a group sends once the formation has settled), an attack-move and a patrol are such orders. In a formation the aircraft flies at its place in the formation, which moves at the formation's pace. On an attack-move it circles what it meets. On a patrol it turns back before its point. While its share is 0 the aircraft isn't the predictor's at all, and the game draws it from the data as it draws a unit that is never led.

    From rest the sim holds an aircraft back for a second or more (a take-off, an aircraft at rest drifting to its place), so led from the click it started on screen and was drawn back 0.6 units; it starts as the data shows it.
  - The share grows and shrinks a quarter of a beat a tick, so the drawn aircraft flies a quarter faster or slower for a second or two instead of jumping. Beats without game time that come between the display's beat and the one shown ahead (a pause beginning or ending) change the share by as many at once, so the beat the aircraft is drawn at goes on one a tick.

  The stop's prediction ends once the unit has had the time to brake from its full speed (10 beats at least), or as soon as the data shows the unit speeding up again. That is an order the client doesn't predict (an attack, a patrol, a queued move), a script, or a transport. From then on the unit follows the data, and the server's route when it gets one.
- A unit standing on the end of the server's route has arrived and stays there. Before, a unit the data brought onto the end at full speed was drawn past it by the beats it is led, for one tick.
- A group keeps its shape around the click: each unit's goal is the target plus its offset from the group's middle, pulled in to a radius of 2.5 units times the square root of the group's size. The server's formation then corrects the details. That goal is a guess: in modes 1 and 2 a land unit or ship already under way isn't steered at it and keeps its heading until the server's route comes, unless the client knows of something in the way. In mode 0 it is steered at from the click on, or a click on a moving group is answered late.
- Land units stand on the terrain the client holds; other units keep the height in the data. Only a gunship that is led goes on with its climb, see above.
- The body goes with them. A unit's mesh is drawn from its pose's bones, placed by the pose's own world transform. So each led unit gets copies of its poses placed where it is shown. The copies have the bones of the beat it is shown at when the view buffer already holds that view, else those of the newest view that has the unit. Its walk animation runs on the led beat as far as the data goes, and whatever sits on its bones (build and weapon beams, muzzles) starts from where it is drawn. In a game through 100 ms of lag each way, 98 % of the poses shown came from a view ahead of the display. A unit that stands still is led only while its bones move (an arm raised to build, a turret turning). Its first led pose blends on from the pose the screen showed before, so the bones the views ahead already hold are reached over one tick, not in one frame. The other end is the same: a unit no longer led stays in its led pose until the data's next pose, which blends on from it.
- The legs go with them. A led unit stands at a place the data reaches beats later, so its bones can still stand while it walks on the screen, or still walk after it stopped. The sim plays a walking unit's `Display.AnimationWalk` at `AnimationWalkRate` times its speed over `MaxSpeed`, so the clip's time is the distance walked times `AnimationWalkRate / MaxSpeed`. The client keeps that time for the screen from the led steps and for the data from the views whose bones it shows.

  When the two differ, it moves the clip on the pose's bones: the clip starts with the unit's first led step and stops with its last. Once the data walks too, the screen's legs run at no less than half and no more than one and a half times their pace until the two times agree, so they never jump; then the data's bones show as they are. Units with an idle animation (`Display.AnimationIdle`) and units without a walk clip are left to the data.

### Corrections

New knowledge changes where a unit should stand: a view showing the order went in a beat later than guessed, a path around a cliff, a unit blocked by another. Each display tick the client works out again where the unit should have been on the previous tick; the difference from what it showed becomes an offset that fades with a time constant of `net_ClientPredictSmoothMs` (150 ms by default). The unit therefore never jumps; it slows down or catches up for a moment.

A correction that lengthens the drawn step adds at most half of the unit's own step. In modes 1 and 2 of `net_ClientPredictMode` a land unit drawn behind its place may catch up faster, at up to one and a half times its full speed, while the correction points forward along its drawn facing and the prediction drives it that way. A unit on its way, whose order's point is still a few steps off and whose server data still shows it going the way it was drawn going, slows on screen to no less than half of the last tick's step. A new order makes the server slow a walking unit for a few beats, and the prediction, running ahead of the newest view, carries that change of pace on; without this the unit stopped dead or stepped back on screen.

A change of the lead is handled the same way. Issue #795: on the move the drawn facing turns towards the drawn step no faster than the sim would turn the unit: by its turn rate, or by what its turn radius allows at its speed when that is more. While the prediction moves the unit, the drawn step points no further off that facing than 10 degrees, or than the prediction's own step points off its own facing (a hover unit drifting, a unit pushed in a crowd).

A new view can turn the drawn path faster than the unit turns, and the unit then slid sideways while its facing caught up. The part of the step it may not draw yet stays in the offset and is drawn once it faces that way. A unit the prediction holds still and a step that goes back past the unit's side are drawn as before: holding those left units turning on the spot, far from where the server had them. The offset holds back at most a second of the unit's full-speed travel; the rest of the step is drawn as it comes. A correction longer than 12 world units (a teleport, a unit dropped from a transport) is applied at once.

A refused or dropped order removes its prediction, and the unit eases back to where the server keeps it.

While the game stands (a pause, the game over) the server's beats keep coming without game time: the views say so (their state lane, below). Every led unit then holds the place it is drawn at and goes on from there when the game does. The predictor counts its beats in game time for this. A beat the sim didn't tick takes none, so the data it predicts from has no standstill in it. An order given during a pause starts on screen on the tick the game goes on, as a click in a running game does: the server takes it in at once, and the sim acts on it from the first beat that ticks. Carried on from the data, which holds the units still, they rolled back to the server's place when the pause began (by the lead: 1.2 units in the test) and ran at one and a half times their pace to catch up when it ended. Source-engine clients likewise don't extrapolate while paused.

Everything else on the screen stands on the display's beat, and when the next view is late the view buffer makes up to two beats up (`net_ClientExtrapolateBeats`). A view that is late because it is the first of a pause was the bad case: the made-up beats carried every moving unit on, and the paused view drew them back. A pause this client asked for is known before its view. For 1.5 seconds after the request, or until a view shows the game paused, no beat is made up and the picture waits for the view. The driver's buffer line counts the frames it waited. A pause another player asks for is known only from its view, so up to two made-up beats can still come before it. The paused view has no display time, so the units go back to their places at once. The ticks that were made up get no display time a second time when the game goes on: the units pass through them at once.

The display's clock follows the server's own pace, measured from the stamps of its last 30 views. A server that runs under the game speed (a loaded machine, a host waiting for its players) sends fewer beats a second than the speed says. A display that kept to the speed ran ahead of the views: each beat on the screen was made up and its view applied late (at 93 % of the speed, 1777 of 1800 beats in the display model; none with the pace followed). The pace is a rate of its own on the session's clock, from half to 1.25 times the game speed, so it isn't held to the 15 % by which the depth is steered (`wld_SkewRateAdjustMax`). Under a server slower than half the speed the picture waits for views. The gap across an outage on the link measures nothing: the views after it may be another host's, stamped by another clock (a reconnect, `/fallbackserver`). What was measured before holds until the next views replace it. One short stall of the server (0.4 s in the display model) stays in the measure for its 30 views. The display gives the lost time up over them, 12 beats made up against 36 without the pace, and stands up to a beat further behind for some ten seconds.

A led unit's legs and its shots count the same way. The walk clip's time stands through beats without game time. The sim's clip stands mid-stride there; read as a unit that stopped, its time went back to 0 and the legs jumped when the game went on. A shot's fading lead doesn't fade while the shot stands.

Which beats had no game time the server says itself: the state lane of a view (`src/remote/wire/BeatState.h`) names who paused the game and has a bit for whether the sim ticked, in every beat that isn't a plain running one. Earlier clients worked it out from two marks (the pause's name, and an effects lane marked as not ticked), and two cases read wrong. A beat stepped by hand ticks while the game is paused and was taken as standing. A beat after the game is over that re-sends effects was taken as ticking. A client still reads the two marks from a server that doesn't send the bit, and an older client reads the lane's first number as before. The lane also counts the beats so far in which the sim did not tick, and a whole view of a game that has stood carries the lane for that count alone, so a client that joins again learns it. The session's game tick is the beat less that count (`src/remote/client/GameTick.h`): it stands while the game does, a standing beat gets no display time, and the view buffer keeps its depth for up to a second while the session asks for one every frame. From a server that doesn't send the count a client counts the unticked beats it sees itself.

The thirteenth lane of a view marks which of its attached emitters are the ground dust of a moving land unit (`MarkLandMovement` in `src/server/EffectOpEncoder.h`), so `ren_MovementDust` can draw its own trail in their place. It has one bit for each op of that view's own effects lane, after the server left out what the player may not see, so it says nothing about any other effect. A client that doesn't know the lane skips it, and without it every emitter is drawn.

### What isn't led

These are shown on the display's beat with everything else:

- winged aircraft (they bank into their turns, which neither model follows);
- transports;
- an aircraft at rest, taking off, moved in a formation or on a patrol, an attack-move or an attack;
- structures and units without speed;
- units attached to something (loaded in a transport);
- units being built.

A unit at rest looks the same at `D` and at `D + K`, so leading it costs nothing.

Effects are made and ticked when their view arrives, which is about the buffer's depth before that view's beat is displayed.

The effects that follow a led own unit (its hover, exhaust and engine glow, lights, beams from it) read the unit where the screen will draw it when that view's beat is shown: the view's beat plus the lead shown, with the correction the unit is drawn with. Its bones are placed on that transform, not at the server's place `K` beats behind. The predictor takes each view's own units before its effects tick for this. The game log's `hosted effects` line counts these reads (`own units where drawn`).

Projectiles are shown on the display's beat, so a moving own unit is up to `K` beats ahead of where the server fires its shots (at 3 world units per second and a lead of 5 beats, 1.5 units). An own shot new while own units are led therefore takes the lead of the led own unit nearest to where it appeared (within 12 units: the one that fired it) and loses it over `net_ClientPredictShotsMs` (300 ms by default). It leaves the muzzle drawn and is on its real path, and at its real target, from then on. Other players' shots stay as the data has them.

### Switches and counters

| Switch | Default | Does |
|---|---|---|
| `net_ClientPredict` | 1 | 0 shows own units with everything else; Options > Gameplay > Faster Unit Response sets it |
| `net_ClientPredictMode` | 4 | 4 steers each ground and naval unit by the simulation's rule and leaves it to the newest view where that can't be foretold. 0 to 3 are the ways before it, which turn each unit's nose to its target and drive it there: 0 all units ahead by the same number of beats, 1 each by its own, 2 as 1 and less in a crowd, 3 the newest view only |
| `net_ClientPredictMaxLead` | 8 | the most beats own units are shown ahead |
| `net_ClientPredictMaxExtrapolate` | -1 | the most beats own units are shown past the newest view; -1 is no limit of its own |
| `net_ClientPredictCrowdDamp` | 1 | 0 carries a bump of a single beat on past the newest view, as any other motion |
| `net_ClientPredictSmoothMs` | 150 | how long a correction takes to fade; 0 applies it at once |
| `net_ClientPredictPoses` | 1 | 0 leaves own units' bodies and animation on the display's beat (only their position leads) |
| `net_ClientPredictWalk` | 1 | 0 leaves led units' legs as the data's bones have them (needs `net_ClientPredictPoses` 1) |
| `net_ClientPredictShotsMs` | 300 | how long an own shot's start at its led unit fades; 0 shows shots where the server has them |
| `net_ClientPredictTrace` | 0 | an own unit's entity id: its prediction is logged every display tick (`PREDLOG`), for diagnosis |

Every 600 views the game log has a line `server driver: own units: ...` with:

- the moves and stops predicted, the lead, and the reaction (beats, and how many orders measured it);
- how many places were shown ahead, past the newest view and held while the game stood;
- the corrections (count, mean and largest length) and how many snapped;
- how many poses were placed with the led units (and of them, with the bones of a view ahead of the display), and how many of those had their walk clip moved (and of those, while the data's bones still stood);
- how many own shots started at a led unit;
- how many routes came from the server, and the guessed routes by result (straight, round something, to the nearest reachable cell, boxed in, cut short) and the time they took.

The server's `views so far` line has the bytes of the path lanes.

### Measured

`tools/server-probe --predict <csv>` runs the same predictor on what a probe player receives, under a display that stands two beats behind the newest view (three on the lossy link) and ticks once a beat, and writes the ordered unit's places. A server played a one-player match against an AI; the probe ordered its commander 8 world units east, then west, every 8 seconds, 18 orders per run, through the probe's own bad network (`--latency-ms` each way, `--jitter-ms`, `--loss`):

| Network | Order to visible motion, without | with prediction | Shown place against the server's at its beat (median, worst) | Largest step a tick, without / with |
|---|---|---|---|---|
| LAN | 687 ms | 186 ms | 0.015, 0.080 units | 0.18 / 0.20 units |
| 50 ms each way, 10 ms jitter | 815 ms | 115 ms | 0.021, 0.167 units | 0.18 / 0.23 units |
| 100 ms each way, 20 ms jitter, 2 % loss | 1045 ms | 146 ms | 0.025, 0.721 units | 0.51 / 0.81 units |

With `--stop-after <seconds>` the probe sends a Stop that long after each order, and it reads which beats had no game time (`--pause-at`, `--pause-every` pause the game). At 100 ms each way with 20 ms jitter, 100 seconds a run (the commander's largest step before a stop: 0.18 units a beat):

| Case | What was measured | Before | Now |
|---|---|---|---|
| 12 stops in a turn (`--stop-after 2.5`) | shown past the place the server rests the unit (median, worst) | 0.143, 0.232 units | 0.005, 0.014 units |
| | drawn back after the stop | 0.198, 0.315 units | 0.005, 0.014 units |
| | largest step a tick (the data's own: 0.29) | 0.438 units | 0.209, 0.235 units |
| | Stop to the last visible motion, the data as it comes / shown (median; worst) | | 1333 / 1131 ms; 1529 / 2037 ms |
| 11 stops on a straight run (`--stop-after 5`) | Stop to the last visible motion, the data as it comes / shown (median) | | 1389 ms / 1097 ms |
| | shown past the server's rest place; largest step a tick | | 0.005, 0.010 units; 0.17, 0.19 units |
| 3 pauses of 4 seconds while walking | drawn back around a pause | 0.360, 0.486 units | 0.000 units |
| | moved while the game stood | 0.283, 0.367 units | 0.000 units |
| 3 orders given in a pause | the game going on to visible motion, the data as it comes / shown (median) | | 213 ms / the first tick |

"Before" for the stops is the first version of the Stop prediction (it carried the data's steps on); for the pauses it is the build before the game-time counting, with the pauses taken from the probe's schedule. The worst stop in a turn came mid-turn, where the predicted arc differed from the server's: the unit rested 0.25 units beside the server's place and was moved there at 0.03 units a tick, never back. A paused server sent one view per beat in every pause measured.

The same runs on a worse link. With 2 % loss added (12 stops, 3 pauses), a stopped unit was shown at most 0.013 units past the server's rest place and drawn back at most 0.063. Its largest step a tick was 0.23 units at the median and 0.62 at worst, where a view came late (the data's own step there: 0.50). In the pauses it neither moved nor went back (0.000 units). With the link cut for 2 seconds inside a pause, and for 6 seconds from inside one pause to just before the next, the unit stood through all seven pauses (0.000 units moved while the game stood).

In a game window (the Windows client as one of two seats, the other a probe that paused the game three times) the client's own summary line counted 423 of 1977 shown places as held while the game stood, with no snap. The window's commander was standing, so this shows the pause mark reaching the predictor in the client itself, not a unit's motion; a Stop pressed in a game window was not run.

Aircraft (three T3 gunships, `uea0305`, moved with the commander by plain moves: `--spawn uea0305:4 --order-group 4 --air 1`, 11 matches of two minutes at 100 ms each way with 20 ms jitter; the probe logs each unit's own share of the lead). While led, a gunship on 60-unit hops was drawn 0.01 to 0.02 units (median) from where the server had it at the beat shown, within 0.39 to 0.45 in nine of ten ticks and 1.09 at worst. Shown on the display's beat it trails its place at the full lead by 4.5 to 5.0 units at cruise.

In the 1.5 seconds after an order given in flight nine of ten drawn places were within 0.07 to 0.16 units, and in the 2 seconds after a Stop within 0.16 to 0.57 (1.18 at worst). With the order carrying a formation but sent as a plain move (`--order-form 1`) nine of ten were within 0.56 to 0.87 (1.64 at worst). Sent as a formation move (`--order-form 2`) the gunships were not led: led by the hover rule there they were 0.41 to 0.52 off at the median, with steps back of 0.87.

Gunships of another faction (`ura0203`, `xra0305`) were within 0.47 to 0.87 in nine of ten ticks and 1.48 at worst. Through pauses (`--pause-at 9.5 --pause-every 8`) nine of ten were within 1.30 to 1.40 and 2.95 at worst.

After a link cut of 6 seconds (`--partition-at 11 --partition-for 6`) the gunships were at most 2.73 off on the first tick back; before their speed was read over the beats between views it was 47. The commander in that match was drawn 31 units off for that one tick and snapped back: the ground model still reads its speed across such a gap. No aircraft's correction snapped in any match.

A led gunship sent back the way it came is drawn turning before the data's unit does; those steps were the server's own at the beat shown (within 0.02 of its step). Steps back that were corrections: 0.4 to 0.6 units on 3 ticks a gunship in the match with pauses, and 0.39 once after the link cut. T2 gunships that can carry a unit (`uea0203`) count as transports and were shown as before.

Stops of a group (three tanks, `uel0201`, or three hover tanks, `ual0201`, spawned beside the commander and moved with it: `--spawn <bp>:4 --order-group 4`) show where the Stop model ends. A unit stopped at a steady pace mid-run rested within 0.08 units of the server's place: the first view of a tank's stop has the same two braking steps, and a hover tank stops within two beats (drawn 0.07 units past).

The sim's other stop, for a unit with another in its way (twice the brake, above), was the case that went wrong: the shown unit braked the usual way, ran past the server's rest place and was moved back at 0.03 units a tick.

Units at a steady pace that the server stopped this way were shown 0.44 units past their rest place in nine of ten stops and 0.78 at worst. They stood more than 0.25 units past it for 3 display ticks on average and up to 11 (17 such stops in three matches). With the first view's step read, they were 0.33 past at worst, and more than 0.25 past for one tick at most (18 such stops in the same three matches; a second set of them: 0.14 at worst of 20).

Units stopped the usual way at a steady pace were shown within 0.02 units in nine of ten stops before and now; one stop in each set went further (0.47 of 11 before, 0.54 of 19 now). What is left is a unit that wasn't at a steady pace when the Stop came: one arriving at its place in the formation, which the server was already slowing in beats the client hadn't seen, or one the server moves aside after the Stop.

Such stops are shown as before: of 89, nine in ten within 0.55 units of the rest place and the worst 0.88 past it (0.55 and 0.93 of 98 before).

Orders towards a target and patrols were measured the same way as the moves above (the commander alone, and a group of three tanks with it). From the click to visible motion an attack took 398 to 544 ms where the data as it comes took 847 to 900 ms (261 to 351 against 638 to 851 in two earlier sets), and a patrol 260 ms against 851. The shown unit was 0.06 to 0.14 units off the server's place at the median in the 1.5 seconds after such an order (0.28 to 0.47 in nine of ten ticks). With the link cut for 6 seconds the lead stayed at 5 beats; before it went to 67 for 7 seconds. The match allows three pauses, so each pause run has three.

Medians of the 17 orders each run could time. "With" is bounded by the display's tick: the first tick after the click already shows the unit setting off. No correction snapped; the largest, 1.04 units, came on the lossy link. The commander moves about 0.16 units a beat (the median step without prediction), so a median error of 0.02 units is an eighth of a beat's motion.

The model and its corrections are tested without the engine in `tests/remote/OwnUnitPredictorTests.cpp` (`scfa_own_unit_predictor_tests`):

- a click moves the unit on its own tick and the server's data takes over without a jump;
- an order applied later and slower than guessed eases onto the server's track;
- a refused order puts the unit back;
- a change of lead doesn't jump;
- a teleport snaps;
- a catch-up tick holds;
- winged aircraft are left alone;
- a gunship:
  - starts from rest as the data shows it and is led once under way;
  - its lead grows without a jump;
  - turned in flight it acts a beat after its order;
  - it brakes into a Stop as the server's does;
  - led into a pause it is held and flies on without a longer step;
  - a lost view doesn't throw it ahead;
  - in a group it is led to the place it really flies at, with views lost, past the guessed place and held back by rising ground too;
  - it is led down a slope;
  - on a patrol, an attack-move or a formation move, or with `net_ClientPredictAir` off, it isn't drawn by the predictor at all;
- turn rate, stopping at the target and the pairing of answers with commands;
- a Stop:
  - halts the unit where it is drawn;
  - one taken a beat late eases on;
  - a refused one lets the unit go on;
  - a slow-braking unit brakes as the server's does (two steps in the first beat) without a longer step or a way back, also on places rounded as the wire rounds them;
  - a Stop right after a move wins;
  - one given in a pause halts the unit when the game goes on;
  - an order the client doesn't predict ends a Stop (the unit is led again within a second);
  - a move right after a Stop wins;
  - a Stop the server brakes twice as hard is followed from its first view;
- late answers don't set the lead;
- an order queued right after a move waits behind it;
- a unit's multipliers scale its motion and a slowed unit is led at its own pace;
- an order towards a target starts at the click, moves nothing when the target is in reach and is taken back when the server doesn't act on it;
- an order that replaces a move takes the unit off the move's point;
- a patrol's first leg starts at the click and turns with the server;
- an order the client doesn't predict that turns a moving unit off its move's point leaves it running on for its lead only, as a unit with no order does (on the server's place again 1.4 seconds after the turn);
- a pause holds a led unit in place, and an order given in it starts when the game goes on, for a standing unit and for a walking one sent the other way;
- a unit on its route's end stands there;
- a hover tank and a tracked one sent behind themselves back up at once and are never turned further than the server turns them; sent back on the way, they are drawn within 0.05 units and 2 degrees of the server when it starts them as expected, and within 0.7 units when it starts them a beat late, without a step back the server's unit doesn't make;
- orders that reach a tank while it still turns on the last one are started when the server starts them, within 0.3 units;
- a unit with a guessed point answers the click, never steps back and ends at the views' place; one with such a point behind it isn't turned to the guessed side;
- a unit whose way passes buildings answers the click and is then drawn where the views have it;
- a unit something holds up on its way is given to the views without a step back, and is led again once it goes on.

`tests/sim/PredictSteeringTests.cpp` keeps the client's steering rule in step with the simulation's (`CAiPathSpline::Generate`): it runs both from 400 seeded starts for each of 24 kinds of unit (nine of them slowed or sped up, two of them ships on a beach) over 12 beats and compares place and facing.

Recorded games can be played through it too: `headless --focus <army> --predict-trace <file>` writes a replay's units and orders, and `scfa_predict_replay --trace <file>` (`tools/predict-replay`, built on Windows) replays them at chosen pings and prediction modes and measures how fast the drawn units answered an order and how far they were from the server's place. Its own tests are `tests/remote/PredictReplayTests.cpp` (`scfa_predict_replay_tests`).

### Compared with Source's networking

Valve's Source engine is the reference for this design (its SDK's client code and Bernier's "Latency Compensating Methods in Client/Server In-game Protocol Design and Optimization"). The same parts are here. Other units are drawn in the past from a buffer of views, and carried on for at most two beats (0.2 seconds) when a view is late; Source extrapolates for at most 0.25 seconds (`cl_extrapolate_amount`). A player's own units are drawn ahead and worked out again from the newest view every tick, as Source runs a player's unanswered commands again from the last state the server confirmed. An error fades (150 ms here, `net_ClientPredictSmoothMs`; 100 ms in Source, `cl_smoothtime`) and a large one snaps. Nothing is carried on or smoothed through a pause.

Three differences are chosen. The buffer's depth adapts from one beat up, where Source holds two updates (`cl_interp_ratio` 2). At ten views a second a fixed two would put every unit 100 ms further in the past on a good link, and a late view is covered by a made-up beat. The client runs no sim, so only what a model can work out from an order is predicted (ground moves and Stop), where Source runs the game's own movement and weapon code on the client. Attacks, builds and queued orders show the server's motion as it comes. And the server rewinds nothing to judge an order, as Source's lag compensation does for a shot: an order names a unit or a ground point, and the sim does the aiming.
