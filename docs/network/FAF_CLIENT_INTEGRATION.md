# Running the engine from FAF's client: a staged plan

How FAF players get from today's unchanged FAF client to games where the engine runs its own network, in stages. Each stage starts only when the one before passed its checks in real games. The easiest stage comes first.

## Where things stand (December 2026)

- **FAF's Java client** (downlords-faf-client) starts the game with `/gpgnet` and runs FAF's Java ICE adapter beside it, which it downloads at runtime. It has no native adapter. Two open pull requests add one, a C++ adapter on libjuice (#3623) and faf-pioneer (#3331). Both still talk to the game over GPGNet.
- Before every game the client restores `bin\ForgedAlliance.exe` from FAF's file list and writes the game version into it at fixed offsets. A change that skipped this for our exe (#3591) was merged on 2026-11-11 and reverted on 2026-12-11. The handoff change (#3599) was closed on 2026-12-11.
- **This engine** runs its own peer network (ICE over libjuice, [LAUNCHER_NATIVE_NETWORK.md](LAUNCHER_NATIVE_NETWORK.md)), which links with FAF's Java adapter as one of its own. It is started by its in-game launcher, or by a client that hands it the game ([LAUNCHER_HANDOFF.md](LAUNCHER_HANDOFF.md)). Since stage 1, FAF's unchanged client can start it too, through the adapter ([LEGACY_GPGNET.md](LEGACY_GPGNET.md)).

## Stage 1: the legacy launch (built, being tested)

FAF's unchanged Java client starts the engine for FAF, FAF Beta and FAF Develop games through its usual GPGNet and Java ICE adapter, by a wrapper in the client's setting "Command Line Format for Executable" ([LEGACY_GPGNET.md](LEGACY_GPGNET.md)). Setup offers to set it, and the wrapper is in the x64 package. The engine says in the lobby that the adapter carries the game, with no promise about connection speed or performance.

Needs nothing from FAF. Costs the player one answer in setup.

**Passed when**, on FAF and FAF Develop with the real client:

1. Custom games hosted and joined with our engine on every seat, and mixed with the original exe; matchmaker games.
2. Games run to their end with no desync. Results and the replay reach FAF (the replay in the vault, the game's result on the player's page).
3. The notice shows and closes, by itself and by its X.
4. With the setting, other featured mods and game versions the engine doesn't have start FAF's exe with the same arguments as without it, and replays play in the engine.
5. Refusals tell the player why.
6. Rig scenario `2p-legacy-jar` passes in CI-like runs, alongside the unit tests.

## Stage 2: the engine's own network behind FAF's client

The adapter carries the game in stage 1 because it also holds the game's signalling: the client hands it the lobby server's ICE messages over JSON-RPC, and the game never sees them. The engine can only run its own links if those messages reach it. In order of how much they need from others:

**2a. Use the native adapter when FAF ships it.** If #3623 (libjuice) or faf-pioneer lands, players pick it in the client, and stage 1 runs over it unchanged, as both keep GPGNet. Engine work: test it, and say in the notice which adapter is in use when the game can tell. This changes how fast the adapter is, not who runs the links.

**2b. A pass-through mode in the adapter.** The game tells the adapter at `GameState Idle` that it runs its own links. It can use the peer announcement it already has for this (`PeerFeatures`, [PEER_FEATURES.md](../modding/PEER_FEATURES.md)). The adapter then stops being a peer: it hands `IceServers` and every `IceMsg` to the game over GPGNet, and sends the game's `IceMsg` back to the client. The game runs native mode as it does after a handoff (`/nativenet`'s message handling, `NATIVENET_HandleCommand`). Peers still behind an adapter keep working, as the engine's ICE links with FAF's adapter today. Needs a change in one adapter, most likely the libjuice one, whose author is active; no change in the client or the lobby server. Engine work: the announcement at `Idle`, native mode on for a GPGNet start once the adapter agrees, and the notice dropped in that case.

**2c. An adapter of our own.** The client starts whatever its configuration names as the adapter. A small program of ours that speaks the adapter's contract (JSON-RPC to the client, GPGNet to the game) could pass everything to the engine. Only worth it if the client's adapter source can be chosen by the player, which it can't today, so this would need a client setting.

Recommended order: 2a as soon as a native adapter ships (nothing to build), then propose 2b to the adapter's maintainers. 2c only if neither moves.

**Passed when:** the stage 1 checks hold with the engine's own links, and the network panel and tray icon show real links. Games mixed with adapter peers connect as well as adapter-only games, measured the same way as in [NETWORK_MEASUREMENTS.md](../measurements/NETWORK_MEASUREMENTS.md).

## Stage 3: changes in the launcher

What only the client can do, offered once stages 1 and 2 have a record of real games behind them:

1. **No version stamp for our exe**: #3591 again, or the same check in another form. Then FAF's file list can carry our exe as `ForgedAlliance.exe` for FAF Develop, and the wrapper goes.
2. **The handoff** ([LAUNCHER_HANDOFF.md](LAUNCHER_HANDOFF.md)): the client hands the game its sign-in and the game to play, and runs no adapter for it. This is the end state: the engine owns its network and its lobby connection.
3. **Return to a match after a crash**, which needs whoever holds the lobby connection to replay `JoinGame` and `ConnectToPeer` to the restarted game ([LAUNCHER_NATIVE_NETWORK.md](LAUNCHER_NATIVE_NETWORK.md#when-the-game-crashes-in-a-match)).
4. **Featured mods beyond FAF, FAF Beta and FAF Develop**, one at a time, each with its own replay parity record.

Until FAF takes these, our own build of the client (which has the handoff) remains the way to try them.

## What stays the same at every stage

- Only official signed releases are started from outside the game; test builds only on the rigs.
- The original exe, and every featured mod a stage doesn't name, run as they do today.
