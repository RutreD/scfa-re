# Working under a master server

The master server is where players meet: rooms, operators and trust levels. It is run privately and isn't part of this repository. An operator runs this repository's control service (`tools/cmd/control-service`) as their control plane. The plane follows the operator's game hosts, makes machines for them ([PROVISIONING.md](PROVISIONING.md)), and starts the games of the rooms the master gives it. This page is the plane's side of that link.

The plane only ever calls the master. The master needs no address of the plane's and no credential for it, so a plane can sit behind NAT.

## The operator's key

```
control-service keygen --out operator.key
```

This writes an Ed25519 private key (PKCS#8 PEM, mode 0600) and prints the public key as `ed25519:<base64>` together with its key id. The private key never leaves the plane. The master keeps only the public key. The master's operators read the operator's public key and grant it a trust level. A new operator gets no players until the master's admins accept them.

`control-service keygen --public --out operator.key` prints the public key of an existing file again.

## Configuration

```yaml
master:
  url: https://master.example.org
  name: eu-plane          # this plane's name at the master
  key_file: operator.key
  regions: [eu]           # the regions it serves; empty: its hosts' regions
  heartbeat_seconds: 15
  lobbies: true           # rooms get a lobby on a server before their game has one
  lobby_hosts: [eu-small] # the hosts that run those lobbies, and no games; empty: every host runs both
```

## Signed requests

Every call carries

```
Authorization: Scfa-Sig key=<key id>,ts=<unix seconds>,nonce=<32 hex>,sig=<base64url>
```

`sig` is an Ed25519 signature of the text below, built with these values:

- `<path and query>`: the request's path, plus `?` and its query when it has one.
- `<ts>` and `<nonce>`: the same values the header carries.
- The last line: the hex SHA-256 of the request body.

```
scfa-sig-v1
<METHOD>
<path and query>
<ts>
<nonce>
<hex SHA-256 of the body>
```

The key id is the hex of the first 16 bytes of the SHA-256 of the raw public key. The master refuses a request whose time is more than two minutes from its own clock, and a nonce it has already seen in that window. [tools/opsig](../../tools/opsig) implements both sides.

## Calls

| Call | Body | Answer |
|---|---|---|
| `PUT /api/v1/planes/<name>`, every heartbeat | `{"version", "regions":[{"region","hosts","free_games","games","provisioning","max_hosts","can_provision","game_versions":[{"version","hosts","free_games","lobbies"}],"provision_version"}]}` | `{"status","level","heartbeat_seconds"}` |
| `GET /api/v1/planes/<name>/work?wait=25`, a long poll | none | `{"launches":[{"room","region","name","map","game_version","seats":[{"uid","name","faction","team"}],"options","lobby"}], "demand":[{"region","game_version","rooms","seats"}]}` |
| `POST /api/v1/planes/<name>/rooms/<room>` | `{"state":"handed","host","request","join":{"<FAF id>":"/connectserver …"}}` or `{"state":"failed","error"}`; for a room's lobby also `"lobby"` and `"ended"` (below) | `{"ok":true,"state"}`: what the room is now |

In the heartbeat:

- `free_games` counts the games the region's reachable hosts can start now through their player-hosting pools.
- `provisioning` counts the machines being made in that region.
- `game_versions` says which FAF game version (such as 3841) those hosts and free games have. A host that doesn't say its version is counted in `hosts` and `free_games` only. `provision_version` is the version of the machines the plane makes ([PROVISIONING.md](PROVISIONING.md), `game_version`), and is absent when the configuration doesn't say.

In the work answer:

- `demand` is the rooms the master reserved on this plane, for each region and game version. The provisioner keeps capacity for them. When the master hasn't answered for 2 minutes, the last demand no longer counts, so a master that went away doesn't keep machines up.
- `game_version` is the game version the room's players have. The game's server and its players must have the same game data, or the game desyncs, so a room goes only to a host with that version.
- Each launch becomes a player's request on the region's host with the most free games, among the hosts with the room's game version. When the region has none, the launch fails with a reason that names the versions its hosts have. The plane waits for that request's lobby, then hands back every player's join line, keyed by FAF id. The master gives each player only their own line.

## A room's lobby

With `lobbies: true` a plane runs a lobby for a room before the room has a game server, so its players set the game up while a machine may still be made for it. Its hosts need player hosting on, and their server-host has to be as new as the plane. Hosts in `lobby_hosts` run only lobbies: a lobby takes one core, whatever the map is, so a small machine that is always up can hold many. Their free games count for no room.

1. The master sends a launch with `lobby: true` as soon as the room is made. Its seats are the room's players and an open seat, without a FAF id, for each place left. The plane starts a server with `--lobby-only` ([SWITCHES.md](../reference/SWITCHES.md)) on a lobby host and answers `{"state":"lobby","host","request","join"}`: a join line for every seat, by the seat's id, open seats too.
2. The plane looks at the lobby every 2 seconds and says `lobby` again, without lines, every 30 seconds, and at once when a launch starts to wait for its game server or is called off. `starting` says whether one waits: the room takes nobody meanwhile. When the master then says that the room is no longer open and nobody is in the lobby, the plane stops it.
3. When the lobby launches, the plane takes the setup from it, starts the game on a game host of the room's region and version, and waits for its join lines. While no host has room it asks again every 5 seconds, for 8 minutes at most. The room still counts in the demand, so the provisioner makes a machine if it may.
4. Then the lobby's server tells each player's game the address and the token of the game server, and the plane answers `{"state":"handed","host","request","join"}` with the lines of the game server.
5. When no game server can be had, the lobby hears why and opens again. When a player leaves or comes in meanwhile, or the setup is changed, the lobby calls the launch off and the plane takes the game back.

`ended` says that the lobby is over without a game. `failed` answers a lobby that never started. The plane keeps the lobby in its record of the room, so after a restart it goes on with it.

## Launches sent again

A launch the master sends again is followed, not made again: the plane keeps each room's request under `launch:<room>` in its store. A launch that fails cancels its request on the host and drops that record, so the master may send the room to this plane again.

The heartbeat answer's `status` is the operator's standing at the master. While it is `suspended` or `banned`, the plane makes no new machine (it still removes idle ones). The same holds while the master refuses the plane's calls: a revoked or unknown key (401), a ban (403), or a plane name or count it won't take (409). The overview then shows `refused`, and the work poll waits longer after each refusal, up to a minute.
