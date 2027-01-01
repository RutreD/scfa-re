# Control service

`control-service` (`tools/cmd/control-service`, Go) is the web side of the dedicated servers. It does these things:

- signs users in with their FAF account and gives them roles;
- keeps the tournaments' allowlists;
- follows every server host (`server-host`, see [SERVER_DASHBOARD.md](SERVER_DASHBOARD.md));
- makes organised lobbies on the host chosen, the least loaded one that fits, or the one with the lowest worst player ping;
- sends players' requests for games they host;
- pushes the live state of every host and lobby to web clients as Server-Sent Events.

The state is cached in Redis, or in memory when the service runs without Redis.

It is never in the game's path: players' games connect to the lobby servers the hosts run, and the service only talks to the hosts' REST APIs. When it stops, running lobbies and games go on.

The control service is one operator's control plane. Two more parts come with it:

- **Master link:** under a master server, the plane reports its regions' capacity and starts the rooms the master gives it ([MASTER_LINK.md](MASTER_LINK.md)).
- **Provisioning:** it makes and removes its hosts' machines at cloud providers as demand asks ([PROVISIONING.md](PROVISIONING.md)).

```
web clients ──HTTPS── control-service ──HTTP + admin token── server-host (one per machine) ── server (one per lobby)
                          │                                                                      ▲
                       Redis (cache, events)                                    players' games ──┘
```

## Build and run

```
cd tools
go build -o ../build/control-service ./cmd/control-service
control-service --config control.yaml --redis 127.0.0.1:6379
```

| Option | What |
|---|---|
| `--config` | the configuration file (below); default `control.yaml` |
| `--listen` | where the API listens; default the configuration's `listen`, else `127.0.0.1:27190` |
| `--redis` | Redis (6.2 or newer) as `host:port`. Without it the cache and the event channel are in memory, with the same behaviour for one instance. With it, a Redis that doesn't answer stops the start |
| `--redis-password-file`, `--redis-db` | Redis' password (from a file) and database number |

`SIGHUP` reads the configuration again (roles, tournaments, hosts, sign-in settings); so does `POST /api/v1/admin/reload`. Run one instance: each instance follows every host itself.

The API is plain HTTP. For anything reached over a network, bind `listen` to `127.0.0.1` and put a TLS proxy in front, as for the host ([SERVER_DASHBOARD.md](SERVER_DASHBOARD.md) section 5); set `public_url` to the proxy's `https://` address so the session cookie is marked `Secure`. Redis holds sessions and every lobby's join lines: keep it on a loopback address or a private network.

## Configuration

```yaml
listen: 127.0.0.1:27190
public_url: https://control.example.org   # where browsers reach the service
cors_origin: http://localhost:5173        # a web UI on another origin (e.g. Vite's dev server); optional
admin_token_file: control-admin.token     # a bearer token with the admin role, for scripts; optional
monitor_token_file: monitor.token         # a bearer token that reads GET /api/v1/overview only (the control panel); optional
session_hours: 12
poll_seconds: 2                           # how often each host is read
player_hosting: true                      # signed-in players may ask for a game they host
key_prefix: "faf-control:"                # Redis keys and channel
scfa_api: https://api.faforever.com       # players' profiles (below); this is the default

oidc:
  issuer: https://hydra.faforever.com/
  client_id: <the client id FAF registers>
  client_secret_file: oidc-client.secret  # leave out for a public client (PKCE alone)
  redirect_url: https://control.example.org/auth/callback   # default <public_url>/auth/callback
  scopes: [openid, public_profile]
  accept_access_tokens: true              # also take FAF access tokens as Authorization: Bearer
  required_scope: lobby                   # a scope those tokens must carry; optional

roles:
  admins: [1]            # FAF user ids
  organisers: [2, 3]     # may run organised lobbies of every tournament

tournaments:
  - id: spring-cup
    name: Spring Cup
    organisers: [4]      # run this tournament's lobbies only
    players: [10, 11, 12, 13]
    observers: [20]      # casters, referees

hosts:
  - name: eu-1
    url: http://203.0.113.5:27180
    token_file: eu-1.token   # the host's --token-file
    region: eu
    rtt_echo: 203.0.113.5:27180   # where players probe its ping; optional, default what the host reports
```

Relative file names are read from the configuration file's folder. Token files hold at least 16 characters; spaces and line ends at their end are dropped. Unknown keys are refused.

## Registration

Hosts don't have to be in the configuration. An operator the `registration` section names runs `server-host` with `--control <service URL>` and the operator key, and the host registers itself; the service then follows it exactly as a configured host (polls, lobbies, requests, placement). The host registers again every heartbeat, and the service drops a host it hasn't heard from for three heartbeats. A stopping host takes itself off. Players list the games their own game hosts (player-hosted server games, [CLIENT_SERVER.md](CLIENT_SERVER.md)) the same way, with their FAF sign-in instead of a key.

```yaml
registration:
  heartbeat_seconds: 15      # default 15
  player_games: true         # signed-in players may list games their own game hosts
  max_player_games: 1        # per player, default 1
  operators:
    - name: alice            # lowercase letters, digits and dashes
      key_file: alice.key    # at least 16 characters; give it to the operator
      max_hosts: 4           # default 4
      regions: [eu]          # leave out for any region
```

`server-host` registers with `--control <service URL> --control-key-file <operator key file> --control-name <name> --control-url <where the service reaches its REST API> --control-region <region>`. It sends its admin token with the registration: the service needs it to read the host, as for a configured host's `token_file`. A configured host's name can't be registered, and a name stays its operator's until that host is dropped. Registrations are kept in memory: after a restart of the service the hosts are back within a heartbeat, and players' games likewise.

| Request | Does |
|---|---|
| `POST /api/v1/register/host` | with `Authorization: Bearer <operator key>`: `{"name": "ext-1", "url": "https://ext-1.example.org", "token": "<host admin token>", "region": "eu", "rtt_echo": "203.0.113.5:27180"}` registers or renews; answers `name` and `heartbeat_seconds`. `400` for a bad field or a region the operator may not use, `401` without a known key, `409` for a configured host's name, another operator's or the operator's `max_hosts` reached |
| `DELETE /api/v1/register/host/<name>` | the operator takes its host off |
| `GET /api/v1/games` | every listed player-hosted game: `id`, `name`, `map`, `address` (host:port to join), `region`, `version`, `players`, `max_players`, `password`, `open_seats` (join lines left to claim), `state` (`lobby`, `playing`), `host_uid`, `host_name`, `created`, `seen`; every signed-in user. Join lines and codes are never listed |
| `POST /api/v1/games` | a signed-in player lists a game their own game hosts: `{"name": "...", "map": "scmp_009", "address": "203.0.113.7:27240", "region": "eu", "version": "3841", "players": 1, "max_players": 4, "state": "lobby", "seats": ["/connectserver 203.0.113.7:27240 /servertoken ... /serveruid 2", ...], "code": ""}`; `seats` are the free seats' join lines, at most 15, handed out one per claiming player; `code`, when set, is the join code a claim must carry (and `password` is then true). An `address` of `:<port>` gets the address the listing came from (`CF-Connecting-IP` behind Cloudflare, else the first `X-Forwarded-For` entry, else the connection's), in the join lines' `/connectserver :<port>` as well. `punch` (up to 4 public `ip:port`) says where the game's server is seen from outside and `lan` where it is in the host's own network, for [players who can't reach `address`](CLIENT_SERVER.md#meeting-through-both-routers); neither is ever listed. Answers `game`, `heartbeat_seconds`, `claims` (FAF id to the join line that player took) and `peers` (FAF id to the addresses that player is seen at, for 10 seconds after their last claim). `403` with `player_games` off or for the admin token, `409` past `max_player_games` |
| `PUT /api/v1/games/<id>` | the same body: renews the listing (its heartbeat) and updates it; the host only, `404` for a game already dropped |
| `POST /api/v1/games/<id>/claim` | `{"code": "..."}` (only when the game has a code): one free seat's join line for the signed-in player, `join`; the same line again when that player asks twice. The body may carry `punch`, where the player's own game is seen from outside, for the host's `peers`. The answer carries the host's `punch`, with its `lan` added for a player whose claim comes from the same address as the host's listing. `403` for a wrong code, `409` for the host itself or when no seat is free |
| `DELETE /api/v1/games/<id>` | takes it off; the host or an admin |

## Control panel

`tools/dashboard/master.html` is the master server's control panel. It shows the servers the service follows (configured and registered, with their machine, load, running lobbies and players), the lobbies running on them, the games players host on their own PCs, the counts since the service started and the last day of totals. It reads `GET /api/v1/overview` every 5 seconds and changes nothing.

`GET /api/v1/overview` answers admins and the monitor token (`monitor_token_file`), which opens this one request and nothing else; it may not be the admin token or an operator key. The page sends no token: the web server it is served from passes `/master-api/overview` to the service with the monitor token added, so put that page where only operators reach it. For a dev build, `VITE_MASTER_OVERVIEW_URL` names another address.

The answer: `now`, `started`, `uptime_seconds`, `public_url`, `heartbeat_seconds`, `player_games_on`, `history_every_seconds` (30), and

- `totals`: `hosts`, `hosts_reachable`, `hosts_registered`, `server_lobbies` (running on the hosts), `server_games` (of those, in game), `server_players` (their human seats), `server_connected` (of those, joined and neither lost nor gone), `pool_games`, `pool_queued`, `cpus`, `player_games`, `player_games_playing`, `player_players`, `player_open_seats`;
- `hosts`: each host as `GET /api/v1/hosts` gives it to an admin, with `kind` (`configured`, `registered`), `url`, `seen_seconds` (a registered host's last heartbeat), `players`, `connected`, `ais`, `lobby_states` (running lobbies by state), `stale` and `lobby_list`. `lobby_list` holds each running lobby's `id`, `name`, `state`, `phase`, `beat`, `kind`, `origin`, `map`, `players`, `ais`, `connected`, `observers`, `created`, `started_at` and `stale`, and no join lines;
- `player_games`: each listed game as `GET /api/v1/games` gives it, with `claimed` (seats players took), `age_seconds` and `seen_seconds`;
- `counts` since the service started: `hosts_registered`, `hosts_left`, `hosts_expired`, `games_listed`, `games_ended`, `games_expired`, `seats_claimed`, `claims_refused`;
- `peaks` of the sampled totals, and `history`: a sample every 30 s for the last day (`t`, `hosts`, `hosts_reachable`, `server_lobbies`, `server_players`, `server_connected`, `player_games`, `player_players`). Counts, peaks and history are kept in memory and start again with the service.

## Sign-in

The service is an OpenID Connect client of FAF's provider (Hydra) and signs users in with the authorization-code flow and PKCE (S256):

1. The web UI sends the browser to `GET /auth/login?return=<path or URL>`. The service finds the provider's endpoints at `<issuer>/.well-known/openid-configuration`, keeps a state, a nonce and a PKCE verifier for 10 minutes, and redirects to the provider.
2. The provider sends the browser back to `GET /auth/callback?code=...&state=...`. The state is used once. The service trades the code (with the verifier, and the client secret when there is one) for tokens. It then checks the ID token: RS256 signature against the provider's JWKS (fetched again when a new key id shows up), issuer, audience (the client id), expiry and nonce.
3. The FAF user id is the token's `sub`. The name is the ID token's `preferred_username` (or `nickname`, `name`), else the provider's userinfo answer, else `FAF user <id>`.
4. The service sets an `HttpOnly`, `SameSite=Lax` session cookie (`Secure` with an `https` `public_url`) and redirects to `return`, which must be a path on the service or a URL on `cors_origin`.

`POST /auth/logout` ends the session. A change (`POST`, `PUT`, `DELETE`) made with the cookie must carry an `Origin` header of the service or of `cors_origin`; others are refused with `403`.

Scripts and other programs authenticate with `Authorization: Bearer`: the admin token, or (with `accept_access_tokens`) a FAF access token, checked as FAF's lobby server checks it (signature, issuer, expiry, and `required_scope` in its `scp`).

What FAF needs to provide: a registered OAuth client for the service (client id, a secret or a public client, the redirect URL `<public_url>/auth/callback`, the scopes `openid` and `public_profile`). Until then the service can be tried against `tools/cmd/oidc-mock`, a local stand-in that signs a configured user in without a password (never expose it).

## Roles

| Role | Who | May |
|---|---|---|
| admin | `roles.admins` | everything: every lobby on every host (also those made on a host's own dashboard), force a lobby past the planner's errors, reload the configuration |
| organiser | `roles.organisers` (every tournament, and lobbies outside tournaments), or a tournament's `organisers` (that tournament) | make organised lobbies, run and stop them (ops, armies), read hosts' maps, settings and planner |
| player | every signed-in FAF user | see the hosts and the lobbies, their own join or watch line, and ask for a game they host when `player_hosting` is on |

The one who made a lobby may also run it. Roles come from the configuration only and apply at once after a reload.

## Tournament allowlists

An organised lobby made for a tournament (`"tournament": "<id>"`) takes only the tournament's listed players in its human seats, each with their FAF id, and only listed observers or organisers as its observers, each once. AI seats are free. A lobby outside any tournament (admins and global organisers) has no list and may have open seats.

The host gets the seats with their FAF ids; the players' join lines are then their own credentials. A viewer of a lobby sees their own line under `you`; those who run the lobby see every line.

## Hosts and lobbies

Every `poll_seconds` the service reads each host's machine (`/api/v1/host`), player hosting (`/api/v1/pool`) and lobbies (`/api/v1/lobbies`), and each lobby's status (players joined, ready, ping) while it is open or in game. It also follows each running lobby's event stream through the host's proxy and relays it; an event other than a log line or the 2-second stats reads that lobby again at once. Everything goes into the cache (`host:<name>`, `lobby:<host>/<id>`), and each change goes out on the event channel. A host that stops answering is shown unreachable with its error, and its lobbies stay, marked `stale`.

A new organised lobby goes to the host named in the request, else to the least loaded host of the request's region that has the map and whose planner (`POST /api/v1/plan`) says it fits now. When a host refuses with a conflict (taken meanwhile), the next one is tried. The service never queues a lobby on a host; when nothing fits, the answer is `409` with each host's reason.

With `"placement": "ping"` the order is the players' ping instead of the load (below, "Placement by the players' ping").

A player's request for a game they host goes to a host with player hosting on: the one named, else the one with the shortest queue, then the fewest games, then the least load. It goes through that host's public request API in the player's name, with the player in seat 1 and their FAF id. The service keeps the request's key and the pool's access code and never shows them.

## Placement by the players' ping

Each host answers ping probes on a UDP echo (`server-host --rtt-echo`, [SERVER_DASHBOARD.md](SERVER_DASHBOARD.md) section 3). A signed-in player measures every host and reports the result; a lobby or request made with `"placement": "ping"` then goes to the host whose worst player ping is lowest.

1. The player's program reads `GET /api/v1/rtt/hosts` (each host's `name`, `region`, `rtt_echo`, `reachable`, and how to probe), sends a few probes to each echo and reports `POST /api/v1/rtt` with each host's median ping and loss. `tools/cmd/rtt-probe --control <url> --token-file <FAF access token file>` does all three; the package `tools/rttprobe` is for other programs (the launcher).
2. The service keeps the report under the player's FAF id for 30 minutes; a host reported again replaces its entry, others stay until they are 30 minutes old.
3. With `"placement": "ping"`, the hosts are checked as usual (reachable, in the region, with the map, the planner says it fits). Of those, every human seat's player with a report counts: a host's worst ping is the highest of their pings to it. The hosts every measured player reached come first, then those some player reported but got no reply from; among the first, those a measured player didn't report at all go after those everyone reported. Within each group the lowest worst ping goes first, and hosts within 10 ms of it are a tie that the usual order breaks (organised lobbies: the least load; requests: the shortest queue, then the fewest games, then the least load).
4. Players without a report (an open seat, or nothing reported in the last 30 minutes) don't block the placement: the order is made from the others, and the answer lists them under `missing`. When nobody reported, the order is the usual one.

The answer carries `placement`:

- `mode` (`ping`), `margin_ms` (10) and `players` (human seats);
- `measured` and `missing` (each `seat`, `uid`, `name`, `why`);
- `basis` (the rule in words) and `picked` (the host it went to);
- `hosts`, each with `host`, `region`, `worst_ms` (null when no measured player reported it), `worst_player`, `measured`, `unmeasured` and `unreachable_for` (player names), `load`, `candidate` (it could take the lobby), `reason` (why not) and `rank` (the order it was tried in).

A refusal (`409`) carries it too. `POST /api/v1/placement` answers the same for a lobby body without making anything, for a form to show before it creates. A host named by `host` and `"placement": "ping"` don't go together (`400`).

A report is what the player's program measured and sent; nothing checks it against the network, so a player could report other numbers to move a lobby. Organisers see the table with each host's slowest player.

## The web UI

The server dashboard (`tools/dashboard`, [SERVER_DASHBOARD.md](SERVER_DASHBOARD.md) section 4, "Through the control service") is the service's web UI as well as one host's. Its connect form takes the service's address and signs in through `/auth/login` with the page as `return`. The page then shows every host and lobby live from `/api/v1/events`, as the viewer's role allows. Serve it from `cors_origin` (or from `public_url` behind the same proxy), on the same site as the service: the session cookie is `SameSite=Lax`, so a page on another site doesn't get it. The preview images go through `/api/v1/hosts/<name>/maps/<id>/preview.png` with the cookie, so only organisers and admins see them.

`npm run smoke-control -- <service url> <admin token file> [--organiser <uid> --player <uid>] [--origin <web UI origin>]` (in `tools/dashboard`) runs the page's client against a running service:

- With the admin token it checks the health, a request without credentials, the hosts and the lobbies.
- With `--organiser` and `--player`, against `oidc-mock` only (its authorize step takes `login_as`), both sign in through `/auth/login`. The organiser reads a host's maps, settings, plan and a preview, and makes an organised lobby with the player in it. The checks follow the lobby as each sees it, then stop it: the organiser sees every line; the player sees their own line, no ops, no armies and no other seat's line in their event stream.

## API

Every request under `/api/v1/` needs a session cookie or a bearer token (above), except `GET /api/v1/health` (and `GET /api/v1/overview`, which takes the monitor token as well); otherwise the answer is `401`. Answers are `200 {"ok": true, ...}`, or `{"ok": false, "error": "..."}` with one of:

- `400`: refused, with the reason;
- `401`: not signed in;
- `403`: the roles don't allow it, or a cookie change from another origin;
- `404`: no such path, host, lobby or request;
- `409`: no host can take it now;
- `502`: a host didn't answer;
- `503`: the cache didn't answer.

A host's own refusal is passed on with its status and reason.

Lobbies are named `<host>/<id>` (`key`), for example `eu-1/l3`.

| Request | Does |
|---|---|
| `GET /api/v1/health` | `store` (`redis` or `memory`), `hosts` (configured and registered), `hosts_reachable`, `games` (player-hosted); no sign-in |
| `GET /api/v1/overview` | the control panel's document ("Control panel" above); admins and the monitor token |
| `GET /auth/login?return=<where>` | starts the sign-in (above) |
| `GET /auth/callback` | the provider's redirect back |
| `POST /auth/logout` | ends the session |
| `GET /api/v1/me` | `user` (`uid`, `name`, `via`: `session`, `access_token` or `admin_token`), `roles`, `tournaments` (as below), `player_hosting` |
| `GET /api/v1/tournaments` | admins and global organisers: every tournament with its lists; others: the ones they are in, with `you` (`organiser`, `player`, `observer`), and the lists where they organise |
| `GET /api/v1/hosts` | each host. Organisers and admins: `name`, `region`, `reachable`, `error`, `machine`, `cpu_model`, `cpus`, `nodes`, `load` (mean CPU % over 10 s), `memory_total_mb`, `memory_available_mb`, `lobbies` (running), `player_hosting`, `pool_games`, `pool_queued`, `pool_max_games`, `rtt_echo`, `operator` (a registered host's), `checked`. Players: `name`, `region`, `reachable`, `lobbies`, `player_hosting`, `rtt_echo`, `operator` |
| `GET /api/v1/hosts/<name>` | one host (organisers, admins) |
| `GET /api/v1/hosts/<name>/maps`, `/settings[?map=<id>]`, `/hint?players=<n>&km=<km>`, `POST /api/v1/hosts/<name>/plan`, `GET /api/v1/hosts/<name>/maps/<id>/preview.png` | the host's own answers ([SERVER_DASHBOARD.md](SERVER_DASHBOARD.md)), for a lobby form (organisers, admins) |
| `GET /api/v1/lobbies[?host=<name>&tournament=<id>&running=1]` | every lobby, as its viewer may see it (below) |
| `POST /api/v1/lobbies` | an organised lobby (below); answers `lobby`, and `placement` when placed by ping |
| `POST /api/v1/placement` | a lobby body with `"placement": "ping"`: where it would go now, as `placement` (above); nothing is made. Those who may make the lobby |
| `GET /api/v1/rtt/hosts` | each host's `name`, `region`, `rtt_echo` and `reachable`, with `probe` (`format`, `count`, `interval_ms`, `timeout_ms`) and `max_age_minutes`; every signed-in user |
| `POST /api/v1/rtt` | the signed-in player's pings: `{"rtts": [{"host": "eu-1", "ms": 31.5, "loss_pct": 0}, {"host": "eu-2", "loss_pct": 100}]}`; `ms` is the median, 0 to 2000, left out when nothing came back (`loss_pct` 100); known hosts only, each once. One report every 2 s (`429` sooner). Answers `rtt` as kept. FAF users only (`403` for the admin token) |
| `GET /api/v1/rtt` | the signed-in player's report: `rtt` with `uid`, `name`, `updated` and `hosts` (each `ms`, `loss_pct`, `at`) |
| `GET /api/v1/lobbies/<host>/<id>` | one lobby |
| `DELETE /api/v1/lobbies/<host>/<id>` | stops it (its server gets SIGTERM): those who run it, and the player whose request made it |
| `POST /api/v1/lobbies/<host>/<id>/claim` | an open seat of a player's hosted lobby (`origin` `hosted`) for the signed-in player: answers that seat's `join` line; the same seat again when that player asks twice, their own seat's line when they have one. The lobby then shows the player in that seat (`uid`, `name`) and gives them the line as `you`. A claim lapses, and the seat is open again, when its player hasn't joined the lobby 90 s after claiming or has left it; claims belong to that lobby (its key and creation time), so a host's new lobby with the same id starts with none. `403` for a lobby no player asked for (its seats are given by those who run it), `409` for the requesting player, after the lobby (`game`, ended) or when no seat is free |
| `POST /api/v1/lobbies/<host>/<id>/ops/<op>` | a control op with its fields as a JSON object, passed to the lobby server: `force_start`, `pause`, `resume`, `eject`, `set_options`, `set_player`, `allow`, `disallow`, `substitute`, `extend_timeouts`, `end`, `approve_observer`, `refuse_observer` (fields in [SWITCHES.md](../reference/SWITCHES.md) under `--control` and `--rest`). Those who run the lobby |
| `GET /api/v1/lobbies/<host>/<id>/armies` | during the game, each army's economy and units (the lobby server's `/api/v1/armies`). Those who run the lobby only: a player would see the enemy's |
| `POST /api/v1/requests` | a game the signed-in player hosts: `{"map": "scmp_007", "seats": [{"kind": "human"}, {"kind": "human", "name": "Bo"}, {"kind": "ai", "ai": "rush"}], "options": {"UnitCap": "500"}, "host": "", "region": "", "placement": "load"}`; seat 1 is the player, and at least 2 seats are human (named or open; AI seats may fill the rest), else `400`; no seats means the player and one open seat; `"placement": "ping"` picks the host by the requesting player's own ping report and answers `placement` too. Answers `request` as the host keeps it (`id`, `state`, `position`, `waiting_for`, `download` while the host downloads a map it doesn't have from FAF's vault ([SERVER_DASHBOARD.md](SERVER_DASHBOARD.md), "Maps from FAF's vault"), `reason`, `lobby` with its join lines once it runs), with `ref` (`<host>/<id>`) and without its key. `403` with `player_hosting` off, `409` when no host takes players' games now |
| `GET /api/v1/requests` | the signed-in player's requests, each as the host has it now |
| `GET /api/v1/players/<uid>` | admins and organisers: a player's FAF profile (`login`, `since`: when the account was made, `ratings`: each leaderboard's `rating`, `games`, `won`, and `fetched`). FAF's API answers only a signed-in caller and FAF has no public page per player, so the service reads the profile with the player's own access token when they use it (a game's launcher sends one with each call), at most once an hour, and keeps it in memory; `404` for a player who hasn't used the service since it started |
| `GET /api/v1/requests/<host>/<id>` | one of them |
| `DELETE /api/v1/requests/<host>/<id>` | cancels it (out of the queue, or its lobby stopped before the game) |
| `POST /api/v1/admin/reload` | reads the configuration again (admins) |
| `GET /api/v1/events[?lobby=<host>/<id>]` | Server-Sent Events, below |

### A new organised lobby

`POST /api/v1/lobbies` takes the host's lobby fields ([SERVER_DASHBOARD.md](SERVER_DASHBOARD.md), `POST /api/v1/lobbies`) and four of its own:

```json
{"tournament": "spring-cup", "host": "", "region": "eu", "placement": "ping",
 "name": "Spring Cup, semi-final 1", "map": "scmp_009",
 "seats": [{"kind": "human", "name": "Ann", "uid": 10, "team": 2, "faction": 1},
           {"kind": "human", "name": "Bo", "uid": 11, "team": 3, "faction": 3}],
 "observers": [{"uid": 20, "name": "Caster"}, {"uid": 4, "name": "Referee", "referee": true}],
 "options": {"Victory": "demoralization"}, "observer_delay_seconds": 120,
 "start_when_ready": 10, "lobby_minutes": 60, "cpus": "auto", "cores": 1,
 "content_check": "refuse", "ui_mods": []}
```

- `tournament`: whose lists apply and who may run it; leave it out for a lobby outside tournaments.
- `host`: a host by name; leave it empty for the least loaded one that fits. CPUs picked by id (`"cpus": [3, 11]`) need a host.
- `region`: only hosts of this region when picking.
- `placement`: `load` (the default) tries the least loaded host first; `ping` the one with the lowest worst player ping ("Placement by the players' ping" above). Only without `host`.
- Observers carry their FAF id here; the host gets their names.
- `observer_delay_seconds`: how far behind the game the observers watch, for this match whatever its options say; leave it out for the lobby option Spectator Delay (`ScfaSpectatorDelay` in `options`, 10 minutes by default).
- `content_check` and `ui_mods`: the content policy, passed to the host (its `POST /api/v1/lobbies`, docs/servers/SERVER_DASHBOARD.md). Every viewer of the lobby sees them.
- The lobby is always organised (`control` `organiser`, `kind` `tournament`): nobody hosts it, and it starts from the ops or by its countdown. `force` is for admins only; `queue` isn't taken.

### A lobby as its viewer sees it

The fields, in their order:

- `key`, `host`, `id`, `name`;
- `state`: `starting`, `lobby`, `game`, `ended`, `failed` or `stopped`;
- `phase`, `beat`, `tick` (the sim's tick, which stands in a pause), `kind`, `control`;
- `origin`: `organised` made through the service, `hosted` a player's request, `host` made on the host itself;
- `tournament`, `created_by` (`uid`, `name`), `map`, `options`;
- `seats`: `seat`, `kind`, `name`, `uid`, `open`, `ai`, `faction`, `team`. `open` marks a human seat asked for without a player, which has no `uid`: the host's stand-in uid for it is no FAF id and never makes a viewer that seat's player;
- `observers` (`name`, `uid`, `referee`), `observer_delay_seconds`, `created`, `started_at`, `exit`;
- `status`, from the lobby server while it runs: `phase`, `host`, `beat`, `tick`, `paused`, `started`, `countdown_seconds`, and each seat's `uid`, `name`, `joined`, `loaded`, `lost`, `gone`, `away`, `ping_ms` (null until its connection is measured), `ready`, `slot`;
- `stale`, `updated`;
- `you`: the viewer's `seat` and `join` line, or `watch` line. In a running game also `lost` (the server lost the player's connection and keeps the seat), `return_seconds` (what is left of the time the player may be away from the match, all absences together; missing when the host's report is stale or its server is older) and `gone` (the seat is given up; with `return_seconds` 0, because that time was used up). Only the player themselves is told how long their seat waits;
- `can_operate`, `can_stop`.

Those who run the lobby, and the player whose request made it, also get every seat's `join` and observer's `watch` line, the whole `status` (with each seat's mods, load and network figures) and `host_record`: the host's record as it came (CPUs, port, warnings, live use).

### Events

`GET /api/v1/events` is a Server-Sent Events stream (`EventSource` with credentials, or a bearer token from a script). Each event's `data` is one JSON object:

| Event | Data |
|---|---|
| `snapshot` | first, once: `hosts`, `lobbies` and `games` now, as the GETs give them |
| `host` | a host whose state changed (reachability, lobbies, player hosting, load by 5 points or more) |
| `host_removed` | `name`: a host taken out of the configuration, or a registered one that left or missed its heartbeats |
| `game` | a player-hosted game listed or renewed, whole |
| `game_removed` | `id`: a player-hosted game taken off or dropped |
| `lobby` | a lobby that changed, whole, as its viewer may see it |
| `lobby_removed` | `key`: a lobby the host no longer lists |
| `lobby_event` | to those who run the lobby (and the requesting player of a hosted one): `key`, `event` (the lobby server's: `joined`, `left`, `ready`, `countdown`, `launched`, `game_started`, `result`, `game_ended`, `observer_request`, `log`, ...) and its `data` |

With `?lobby=<host>/<id>` the stream carries that lobby only. A comment line every 15 s keeps proxies from closing it. A client that falls behind loses events; the next `lobby` event carries the whole lobby again, and reconnecting gives a fresh `snapshot`.

## The cache

| Key (after `key_prefix`) | Holds | Kept |
|---|---|---|
| `host:<name>` | a host's state | 2 minutes, written every poll |
| `lobby:<host>/<id>` | a lobby's state: the host's record, the lobby server's status, the service's record | 2 minutes, written every poll; removed when the host no longer lists it |
| `meta:<host>/<id>` | who made an organised lobby, for which tournament, its observers' FAF ids | 30 days |
| `request:<host>/<id>`, `myrequest:<uid>:<host>/<id>` | a player's request with its key | 7 days |
| `rtt:<uid>` | a player's pings to the hosts, each with its time | 30 minutes after the last report |
| `session:<sha-256 of the cookie>` | a signed-in user's id and name | `session_hours` |
| `login:<state>` | a sign-in in progress | 10 minutes, used once |

The channel `events` carries the changes. Roles, tournaments and hosts aren't in the cache: the configuration is their only source.

## Tests

`go test ./cmd/control-service` runs:

- the sign-in against the mock provider (`tools/oidcmock`): public and confidential clients, a reused state, a wrong PKCE verifier, a wrong nonce, and access tokens with a missing scope, another key, another issuer, or expired;
- roles and allowlists;
- the host registry against fake hosts: polling, least loaded placement, a host that doesn't fit, a host that stops answering, views per viewer, ops, stopping, players' requests;
- ping reports and placement by ping: validation, the order with ties, unreachable and unmeasured hosts, open seats, the preview, a request;
- registration: a registered host followed and taken off, every refusal, a host dropped after its heartbeats; players' games listed, renewed only by their host, dropped; seats claimed once per player, never listed, refused without the code;
- the event stream.

`go test ./cmd/server-host -run Registration` checks the host's side: it renews every heartbeat, leaves on stop and never sends its key in the body. With `CONTROL_TEST_REDIS=<host:port>` the same tests run on that Redis (each under its own key prefix, removed afterwards).

The plane's own tests:

- `-run Provision` keeps a region against an in-memory cloud: the warm spare, demand from the master, the cap, a machine that never registers, an idle host removed, machine tokens for one name only and gone with their machine;
- `-run MasterLink` launches a room through a fake master that checks every signature: heartbeat, work, the join lines handed back, a launch sent twice made once;
- `-run "Hetzner|Timeweb|OpenStack|ScriptProvider"` checks each provider's calls against a fake of its API.

`go test ./opsig` checks the signatures (a changed body, path or method, an old or future time, another key, a replayed nonce).
