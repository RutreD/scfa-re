# Provisioning game hosts

A control service (`tools/cmd/control-service`) can make and remove its game hosts' machines at cloud providers. It keeps enough hosts in each region for the rooms its master server reserved there ([MASTER_LINK.md](MASTER_LINK.md)), plus a warm spare. It removes a machine it made once that machine has been idle long enough, and removes a machine that never registered. Without a master it keeps the warm spare only.

## Providers

A provider is the API subset the plane needs: make a machine, list its own machines by a tag, delete a machine. Four kinds ship:

| Kind | Cloud | `server_type` | `image` | `location` | The tag lives in |
|---|---|---|---|---|---|
| `hetzner` | Hetzner Cloud | server type, e.g. `cx22` | image or snapshot id or name | location, e.g. `hel1` | labels |
| `timeweb` | Timeweb Cloud | preset id (a number) | `os_id` (a number) or `image_id` (uuid) | `availability_zone` | the server's comment |
| `openstack` | Selectel and other OpenStack clouds | flavor id | image id | availability zone | metadata |
| `script` | anything else | passed through | passed through | passed through | yours to keep |

A `script` provider runs the operator's command with one JSON object on stdin and reads one JSON object from stdout:

| stdin | stdout |
|---|---|
| `{"op":"create","name","region","location","server_type","image","user_data","tag"}` | `{"vm":{"id","name","ip","created"}}` |
| `{"op":"list","tag"}` | `{"vms":[{"id","name","ip","created"}]}` |
| `{"op":"delete","id"}` | `{}` |

A non-zero exit fails the call, and the plane logs the command's stderr.

For `openstack`, `network` must be a network whose subnet gives machines public addresses (on Selectel, a public subnet). The plane attaches no floating IP. A machine's registered address is the one the provider reports, from the create answer or, when that has none yet, from the next list.

## Configuration

```yaml
provision:
  control_url: https://plane.example.org   # where new machines register; default public_url
  prefix: scfa-                            # every machine's name starts with it
  interval_seconds: 20
  providers:
    - name: hz
      kind: hetzner
      token_file: hetzner.token
    - name: tw
      kind: timeweb
      token_file: timeweb.token
    - name: sel
      kind: openstack
      auth_url: https://cloud.api.selcloud.ru/identity/v3
      username: scfa-service
      password_file: selectel.password
      user_domain: "123456"                # the account number
      project_id: 0123456789abcdef
      os_region: ru-3                      # or compute_url
  regions:
    - region: eu
      provider: hz
      location: hel1
      server_type: cx32
      image: "123456789"                   # a snapshot with server-host, the server and the game data
      game_version: 3841                   # FAF's version of the image's game data: rooms of this version wait for it
      max_hosts: 4                         # the most machines it ever keeps here: the cost cap
      warm_spare: 1                        # idle hosts kept ready, so a room never waits for a boot
      games_per_host: 2                    # the pool's max_games on a new host
      idle_minutes: 20
      register_minutes: 10
      user_data_file: cloud-init.sh.tmpl
```

`user_data_file` is the machine's first-boot script, a Go template of `.Name`, `.Region`, `.Token`, `.Control` and `.Games` (the region's `games_per_host`, which the script must give the host's pool as `max_games`: the plane counts on it). [tools/provision/cloud-init.sh.tmpl](../../tools/provision/cloud-init.sh.tmpl) is a starting point. It writes the token, starts server-host with `--control` and the token as its key file, and turns player hosting on.

`game_version` tells the master which rooms a machine of this region can take. Change it together with `image` when a new snapshot has newer game data. Machines with another version then no longer count as free capacity or as warm spares. The plane makes new ones, and removes the old ones when they are idle and no room of their version is reserved on them. When `max_hosts` leaves no place for a new machine that a room or the warm spare needs, an idle old one goes without waiting `idle_minutes`. Without `game_version` every host counts, and the master sends the plane rooms only for the versions its running hosts report, or for any version while it has no host.

## How a region is kept

Every `interval_seconds`, and whenever the master's demand changes, the plane does the following for each region:

1. It lists its machines by the tag `scfa-plane=<plane>,region=<region>`.
2. It removes a machine that hasn't registered `register_minutes` after it was made, because a failed boot would otherwise cost money forever.
3. It counts what the region can take: the games the reachable hosts' pools can start now, plus `games_per_host` for each machine still booting.
4. When the rooms the master reserved here exceed that count, it makes enough machines to cover the difference. When fewer than `warm_spare` made hosts are idle, it makes more. It never goes past `max_hosts`.
5. When nothing waits, a made host with no game for `idle_minutes`, beyond the warm spare, is marked as being removed and gets no new game. On a later tick, at least three host polls later, the plane reads the host again. If it still has no game, queued request or lobby, its machine is deleted. If it got one meanwhile, it stays, and so does every host being removed once the region is short again.

Hosts in the configuration and hosts registered with an operator key count toward capacity, but the plane never removes them.

Two guards keep a mistake from costing money or games:

- **Restart:** after a restart, registrations come back only with each host's next heartbeat. So the plane takes no machine for one that never registered until it has itself been up for `register_minutes`.
- **Lost tag:** a machine the plane made counts as booting even while the provider's list doesn't show it yet. A cloud that drops the tag therefore can't make the plane create machines on every tick; such a machine is deleted by its id once `register_minutes` pass without a registration. The plane finds these machines again after a restart from their stored registration tokens, which keep each machine's id.

Provisioning needs the Redis cache (`--redis`). The machines' tokens live there, and with the cache in memory a restart would leave every made host unable to register again. The service refuses to start provisioning without it.

## Machine tokens

Each machine gets its own random token. The plane keeps only the token's SHA-256. A server-host that registers with a machine token is accepted for that machine's name only, in the region it was made for. Its API address is taken from the address the provider gave the machine, whatever the registration says. The token goes when the machine goes, so a removed machine can't register again.
