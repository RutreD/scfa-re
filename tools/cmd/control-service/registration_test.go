package main

import (
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/netip"
	"reflect"
	"strings"
	"testing"
	"time"
)

const (
	keyAlice = "alice-operator-key-0123456789"
	keyBob   = "bob-operator-key-0123456789ab"
)

func registrationEnv(t *testing.T, configured map[string]*fakeHost) *env {
	t.Helper()
	return newEnv(t, configured, envOpts{
		files: map[string]string{"alice.key": keyAlice + "\n", "bob.key": keyBob},
		extraYAML: "registration:\n  heartbeat_seconds: 60\n  player_games: true\n  operators:\n" +
			"    - name: alice\n      key_file: alice.key\n      max_hosts: 1\n      regions: [eu]\n" +
			"    - name: bob\n      key_file: bob.key\n",
	})
}

func operatorHdr(key string) map[string]string {
	return map[string]string{"Authorization": "Bearer " + key}
}

// hostNamed is the host of that name in GET /api/v1/hosts as the admin sees it, or nil.
func hostNamed(e *env, name string) map[string]any {
	_, out := e.do(nil, http.MethodGet, "/api/v1/hosts", nil, e.adminHdr())
	hosts, _ := out["hosts"].([]any)
	for _, h := range hosts {
		if m, ok := h.(map[string]any); ok && m["name"] == name {
			return m
		}
	}
	return nil
}

func TestRegisteredHostIsFollowedLikeAConfiguredOne(t *testing.T) {
	h := newFakeHost(t, 12)
	e := registrationEnv(t, nil)
	body := map[string]any{"name": "ext-1", "url": h.srv.URL, "token": h.token, "region": "eu"}
	code, out := e.do(nil, http.MethodPost, "/api/v1/register/host", body, operatorHdr(keyAlice))
	if code != 200 || out["heartbeat_seconds"] != 60.0 {
		t.Fatalf("register: %d %v", code, out)
	}
	eventually(t, "the registered host polled", func() bool {
		m := hostNamed(e, "ext-1")
		return m != nil && m["reachable"] == true && m["operator"] == "alice"
	})
	// Registering again is the heartbeat: same answer, still one host.
	if code, out := e.do(nil, http.MethodPost, "/api/v1/register/host", body, operatorHdr(keyAlice)); code != 200 {
		t.Fatalf("heartbeat: %d %v", code, out)
	}
	// Players see it, with its operator.
	_, out = e.do(e.browser(uidPlayerA), http.MethodGet, "/api/v1/hosts", nil, nil)
	if hosts, _ := out["hosts"].([]any); len(hosts) != 1 {
		t.Fatalf("player's host list: %v", out)
	}
	// A lobby may be placed on it by name.
	if !e.s.knownHost(e.s.cfg.Load(), "ext-1") {
		t.Fatal("ext-1 not known for placement")
	}
	// The operator takes it off.
	if code, out := e.do(nil, http.MethodDelete, "/api/v1/register/host/ext-1", nil, operatorHdr(keyAlice)); code != 200 {
		t.Fatalf("leave: %d %v", code, out)
	}
	eventually(t, "the host gone", func() bool { return hostNamed(e, "ext-1") == nil })
}

func TestRegistrationRefusals(t *testing.T) {
	h := newFakeHost(t, 12)
	configured := newFakeHost(t, 5)
	e := registrationEnv(t, map[string]*fakeHost{"eu-main": configured})
	body := func(name, region string) map[string]any {
		return map[string]any{"name": name, "url": h.srv.URL, "token": h.token, "region": region}
	}
	cases := []struct {
		what string
		key  string
		body map[string]any
		code int
	}{
		{"no key", "", body("ext-1", "eu"), 401},
		{"the admin token is no operator key", e.admin, body("ext-1", "eu"), 401},
		{"a region the operator may not use", keyAlice, body("ext-1", "us"), 400},
		{"a bad name", keyAlice, body("Ext 1", "eu"), 400},
		{"a short token", keyAlice, map[string]any{"name": "ext-1", "url": h.srv.URL, "token": "short", "region": "eu"}, 400},
		{"a configured host's name", keyBob, body("eu-main", "eu"), 409},
		{"first", keyAlice, body("ext-1", "eu"), 200},
		{"over the operator's hosts", keyAlice, body("ext-2", "eu"), 409},
		{"another operator's name", keyBob, body("ext-1", "eu"), 409},
		{"another operator, any region", keyBob, body("ext-3", "us"), 200},
	}
	for _, c := range cases {
		hdr := map[string]string{}
		if c.key != "" {
			hdr = operatorHdr(c.key)
		}
		if code, out := e.do(nil, http.MethodPost, "/api/v1/register/host", c.body, hdr); code != c.code {
			t.Errorf("%s: %d, want %d: %v", c.what, code, c.code, out)
		}
	}
	if code, _ := e.do(nil, http.MethodDelete, "/api/v1/register/host/ext-1", nil, operatorHdr(keyBob)); code != 404 {
		t.Errorf("bob took alice's host off: %d", code)
	}
}

func TestRegisteredHostWithoutHeartbeatsIsDropped(t *testing.T) {
	h := newFakeHost(t, 12)
	e := registrationEnv(t, nil)
	body := map[string]any{"name": "ext-1", "url": h.srv.URL, "token": h.token, "region": "eu"}
	if code, out := e.do(nil, http.MethodPost, "/api/v1/register/host", body, operatorHdr(keyAlice)); code != 200 {
		t.Fatalf("register: %d %v", code, out)
	}
	eventually(t, "followed", func() bool { return hostNamed(e, "ext-1") != nil })
	e.s.expireOnce(time.Now().Add(-time.Hour)) // renewed within the hour: stays
	if hostNamed(e, "ext-1") == nil {
		t.Fatal("dropped while fresh")
	}
	e.s.expireOnce(time.Now().Add(time.Minute)) // as if three heartbeats went by
	eventually(t, "dropped", func() bool { return hostNamed(e, "ext-1") == nil })
	// The operator's slot is free again.
	if code, out := e.do(nil, http.MethodPost, "/api/v1/register/host", body, operatorHdr(keyAlice)); code != 200 {
		t.Fatalf("register again: %d %v", code, out)
	}
}

func TestPlayerGames(t *testing.T) {
	e := registrationEnv(t, nil)
	a := e.browser(uidPlayerA)
	b := e.browser(uidPlayerB)
	game := map[string]any{"name": "A's game", "map": "scmp_009", "address": "203.0.113.7:27240", "region": "eu",
		"version": "3841", "players": 1, "max_players": 4, "state": "lobby"}
	code, out := e.do(a, http.MethodPost, "/api/v1/games", game, nil)
	if code != 200 {
		t.Fatalf("list: %d %v", code, out)
	}
	g, _ := out["game"].(map[string]any)
	id, _ := g["id"].(string)
	if id == "" || g["host_uid"] != float64(uidPlayerA) || g["host_name"] != "PlayerA" {
		t.Fatalf("listed game: %v", out)
	}
	if code, _ := e.do(a, http.MethodPost, "/api/v1/games", game, nil); code != 409 {
		t.Errorf("a second game for the same player: %d, want 409", code)
	}
	// Everyone signed in sees it, with the address to join.
	_, out = e.do(b, http.MethodGet, "/api/v1/games", nil, nil)
	games, _ := out["games"].([]any)
	if len(games) != 1 || games[0].(map[string]any)["address"] != "203.0.113.7:27240" {
		t.Fatalf("B's list: %v", out)
	}
	// Only the host renews or takes it off.
	game["players"], game["state"] = 4, "playing"
	if code, _ := e.do(b, http.MethodPut, "/api/v1/games/"+id, game, nil); code != 404 {
		t.Errorf("B renewed A's game: %d", code)
	}
	if code, out := e.do(a, http.MethodPut, "/api/v1/games/"+id, game, nil); code != 200 ||
		out["game"].(map[string]any)["state"] != "playing" {
		t.Errorf("A's heartbeat: %d %v", code, out)
	}
	bad := map[string]any{"name": "x", "map": "scmp_009", "address": "no-port", "players": 1, "max_players": 4,
		"state": "lobby"}
	if code, _ := e.do(b, http.MethodPost, "/api/v1/games", bad, nil); code != 400 {
		t.Errorf("an address without a port: %d, want 400", code)
	}
	// Unrenewed, it goes.
	e.s.expireOnce(time.Now().Add(time.Minute))
	_, out = e.do(b, http.MethodGet, "/api/v1/games", nil, nil)
	if games, _ := out["games"].([]any); len(games) != 0 {
		t.Fatalf("still listed after its heartbeats stopped: %v", out)
	}
	if code, _ := e.do(a, http.MethodPut, "/api/v1/games/"+id, game, nil); code != 404 {
		t.Errorf("renewing a dropped game: %d, want 404", code)
	}
}

func TestPlayerGamesOff(t *testing.T) {
	e := newEnv(t, nil, envOpts{})
	game := map[string]any{"name": "A's game", "map": "scmp_009", "address": "203.0.113.7:27240", "players": 1,
		"max_players": 4, "state": "lobby"}
	if code, _ := e.do(e.browser(uidPlayerA), http.MethodPost, "/api/v1/games", game, nil); code != 403 {
		t.Errorf("listing with player_games off: %d, want 403", code)
	}
}

func TestPlayerGameSeatClaims(t *testing.T) {
	e := registrationEnv(t, nil)
	host := e.browser(uidPlayerA)
	line2 := "/connectserver 203.0.113.7:27240 /servertoken seat-two-token /serveruid 2"
	line3 := "/connectserver 203.0.113.7:27240 /servertoken seat-three-token /serveruid 3"
	game := map[string]any{"name": "A's game", "map": "scmp_009", "address": "203.0.113.7:27240", "players": 1,
		"max_players": 3, "state": "lobby", "seats": []string{line2, line3}}
	code, out := e.do(host, http.MethodPost, "/api/v1/games", game, nil)
	if code != 200 {
		t.Fatalf("list: %d %v", code, out)
	}
	id := out["game"].(map[string]any)["id"].(string)
	if out["game"].(map[string]any)["open_seats"] != 2.0 {
		t.Fatalf("open seats: %v", out)
	}
	claim := func(c *http.Client, body map[string]any) (int, map[string]any) {
		return e.do(c, http.MethodPost, "/api/v1/games/"+id+"/claim", body, nil)
	}
	b := e.browser(uidPlayerB)
	if code, out := claim(b, nil); code != 200 || out["join"] != line2 {
		t.Fatalf("B's claim: %d %v", code, out)
	}
	if code, out := claim(b, nil); code != 200 || out["join"] != line2 {
		t.Fatalf("B's claim again: %d %v", code, out)
	}
	if code, out := claim(e.browser(uidCaster), map[string]any{}); code != 200 || out["join"] != line3 {
		t.Fatalf("the caster's claim: %d %v", code, out)
	}
	if code, _ := claim(e.browser(uidOutsider), nil); code != 409 {
		t.Errorf("a claim with no seat left: %d, want 409", code)
	}
	if code, _ := claim(host, nil); code != 409 {
		t.Errorf("the host's claim on its own game: %d, want 409", code)
	}
	// The list never shows a join line.
	req, _ := http.NewRequest(http.MethodGet, e.ts.URL+"/api/v1/games", nil)
	resp, err := b.Do(req)
	if err != nil {
		t.Fatal(err)
	}
	raw, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if strings.Contains(string(raw), "servertoken") || !strings.Contains(string(raw), `"open_seats":0`) {
		t.Fatalf("the list: %s", raw)
	}
	// The host's heartbeat learns who took which seat; offering the claimed lines again opens nothing.
	code, out = e.do(host, http.MethodPut, "/api/v1/games/"+id, game, nil)
	claims, _ := out["claims"].(map[string]any)
	if code != 200 || claims["11"] != line2 || claims["20"] != line3 || out["game"].(map[string]any)["open_seats"] != 0.0 {
		t.Fatalf("heartbeat: %d %v", code, out)
	}
}

// Issue #802: the host's server and a player who claimed a seat learn each other's outside address, and nobody else.
func TestPlayerGameMeeting(t *testing.T) {
	e := registrationEnv(t, nil)
	host, b := e.browser(uidPlayerA), e.browser(uidPlayerB)
	line := "/connectserver 203.0.113.7:27240 /servertoken seat-two-token /serveruid 2"
	line3 := "/connectserver 203.0.113.7:27240 /servertoken seat-three-token /serveruid 3"
	game := map[string]any{"name": "A's game", "map": "scmp_009", "address": "203.0.113.7:27240", "players": 1,
		"max_players": 3, "state": "lobby", "seats": []string{line, line3},
		"punch": []string{"203.0.113.7:40001", "203.0.113.7:40001", "[2001:db8::7]:27300", "[fd00::5]:27300",
			netip.AddrPortFrom(netip.AddrFrom4([4]byte{100, 64, 3, 4}), 27300).String(), "224.0.0.1:5000", "127.0.0.1:5000", "203.0.113.7:53", "nonsense"},
		"lan": []string{"[fd00::5]:27300", "203.0.113.99:27300"}}
	at := func(ip string) map[string]string { return map[string]string{"CF-Connecting-IP": ip} }
	code, out := e.do(host, http.MethodPost, "/api/v1/games", game, at("203.0.113.7"))
	if code != 200 {
		t.Fatalf("list: %d %v", code, out)
	}
	if peers, _ := out["peers"].(map[string]any); len(peers) != 0 {
		t.Fatalf("peers before any claim: %v", out)
	}
	id := out["game"].(map[string]any)["id"].(string)
	// From another network: the public addresses only.
	code, out = e.do(b, http.MethodPost, "/api/v1/games/"+id+"/claim", nil, at("198.51.100.2"))
	if want := []any{"203.0.113.7:40001", "[2001:db8::7]:27300"}; code != 200 || !reflect.DeepEqual(out["punch"], want) {
		t.Fatalf("the claim's answer: %d %v, want punch %v", code, out, want)
	}
	// The claim again, now with where the player's game is: the host's next renewal hands it over.
	code, out = e.do(b, http.MethodPost, "/api/v1/games/"+id+"/claim",
		map[string]any{"punch": []string{"198.51.100.2:51000", "[fd00::8]:51000"}}, at("198.51.100.2"))
	if code != 200 || out["join"] != line {
		t.Fatalf("the claim again: %d %v", code, out)
	}
	_, out = e.do(host, http.MethodPut, "/api/v1/games/"+id, game, at("203.0.113.7"))
	if want := map[string]any{"11": []any{"198.51.100.2:51000"}}; !reflect.DeepEqual(out["peers"], want) {
		t.Fatalf("the host's peers: %v, want %v", out["peers"], want)
	}
	// A player can't send the host's server to ever more addresses.
	for i := range maxNamed + 4 {
		e.do(b, http.MethodPost, "/api/v1/games/"+id+"/claim",
			map[string]any{"punch": []string{fmt.Sprintf("198.51.100.3:%d", 52000+i)}}, at("198.51.100.2"))
		_, out = e.do(host, http.MethodPut, "/api/v1/games/"+id, game, at("203.0.113.7"))
		given := out["peers"].(map[string]any)["11"].([]any)
		if want := i < maxNamed-1; (len(given) == 1) != want { // one was named before
			t.Fatalf("address %d: %v, want it passed on: %v", i, given, want)
		}
	}
	// Behind the host's own router: its address in that network too.
	_, out = e.do(e.browser(uidCaster), http.MethodPost, "/api/v1/games/"+id+"/claim", nil, at("203.0.113.7"))
	if want := []any{"203.0.113.7:40001", "[2001:db8::7]:27300", "[fd00::5]:27300"}; !reflect.DeepEqual(out["punch"], want) {
		t.Fatalf("a claim from the host's network: %v, want %v", out["punch"], want)
	}
	// Neither side's address is in the list, and a player without a seat gets none.
	_, out = e.do(b, http.MethodGet, "/api/v1/games", nil, nil)
	raw, _ := json.Marshal(out)
	for _, secret := range []string{"40001", "51000", "fd00::5"} {
		if strings.Contains(string(raw), secret) {
			t.Errorf("the list shows %s: %s", secret, raw)
		}
	}
	code, out = e.do(e.browser(uidOutsider), http.MethodPost, "/api/v1/games/"+id+"/claim", nil, nil)
	if code != 409 || out["punch"] != nil {
		t.Errorf("a claim with no seat left: %d %v", code, out)
	}
	// A player who stopped asking is no longer handed out.
	e.s.regs.mu.Lock()
	g := e.s.regs.games[id]
	g.peers[uidPlayerB] = seatPeer{at: g.peers[uidPlayerB].at, seen: time.Now().Add(-peerFresh)}
	e.s.regs.mu.Unlock()
	_, out = e.do(host, http.MethodPut, "/api/v1/games/"+id, game, at("203.0.113.7"))
	if peers, _ := out["peers"].(map[string]any); len(peers) != 0 {
		t.Errorf("a quiet player is still handed out: %v", out["peers"])
	}
}

// A renewal that changes nothing the list shows is no news: hosts renew every few seconds.
func TestPlayerGameChanged(t *testing.T) {
	g := &PlayerGame{ID: "g1", Name: "x", Players: 1}
	if !g.changed() {
		t.Error("a new listing is news")
	}
	g.Seen = "2026-01-01T00:00:00Z"
	if g.changed() {
		t.Error("the time alone is no news")
	}
	g.Players = 2
	if !g.changed() || g.changed() {
		t.Error("another player is news, once")
	}
}

func TestPlayerGameJoinCode(t *testing.T) {
	e := registrationEnv(t, nil)
	line := "/connectserver 203.0.113.9:27240 /servertoken seat-two-token /serveruid 2"
	game := map[string]any{"name": "Friends only", "map": "scmp_009", "address": "203.0.113.9:27240", "players": 1,
		"max_players": 2, "state": "lobby", "seats": []string{line}, "code": "tea-and-biscuits"}
	code, out := e.do(e.browser(uidPlayerA), http.MethodPost, "/api/v1/games", game, nil)
	if code != 200 || out["game"].(map[string]any)["password"] != true {
		t.Fatalf("list: %d %v", code, out)
	}
	id := out["game"].(map[string]any)["id"].(string)
	b := e.browser(uidPlayerB)
	if code, _ := e.do(b, http.MethodPost, "/api/v1/games/"+id+"/claim", map[string]any{"code": "coffee"}, nil); code != 403 {
		t.Errorf("a wrong code: %d, want 403", code)
	}
	if code, out := e.do(b, http.MethodPost, "/api/v1/games/"+id+"/claim", map[string]any{"code": "tea-and-biscuits"}, nil); code != 200 || out["join"] != line {
		t.Errorf("the right code: %d %v", code, out)
	}
	bad := map[string]any{"name": "x", "map": "scmp_009", "address": "203.0.113.9:27240", "players": 1, "max_players": 2,
		"state": "lobby", "seats": []string{"rm -rf /"}}
	if code, _ := e.do(e.browser(uidCaster), http.MethodPost, "/api/v1/games", bad, nil); code != 400 {
		t.Errorf("a seat that isn't a join line: %d, want 400", code)
	}
}

func TestPlayerGameAddressFromTheListing(t *testing.T) {
	e := registrationEnv(t, nil)
	line := "/connectserver :27240 /servertoken seat-two-token /serveruid 2"
	game := map[string]any{"name": "Behind a router", "map": "scmp_009", "address": ":27240", "players": 1,
		"max_players": 2, "state": "lobby", "seats": []string{line}}
	code, out := e.do(e.browser(uidPlayerA), http.MethodPost, "/api/v1/games", game, nil)
	if code != 200 || out["game"].(map[string]any)["address"] != "127.0.0.1:27240" {
		t.Fatalf("list from the connection's address: %d %v", code, out)
	}
	id := out["game"].(map[string]any)["id"].(string)
	want := "/connectserver 127.0.0.1:27240 /servertoken seat-two-token /serveruid 2"
	if code, out := e.do(e.browser(uidPlayerB), http.MethodPost, "/api/v1/games/"+id+"/claim", nil, nil); code != 200 || out["join"] != want {
		t.Fatalf("claim: %d %v", code, out)
	}
	// The heartbeat sends the same ":port" lines: the claimed one stays claimed.
	code, out = e.do(e.browser(uidPlayerA), http.MethodPut, "/api/v1/games/"+id, game, nil)
	if code != 200 || out["game"].(map[string]any)["open_seats"] != 0.0 {
		t.Fatalf("heartbeat: %d %v", code, out)
	}
	// Behind the ingress: the forwarded address.
	game["name"] = "Forwarded"
	code, out = e.do(e.browser(uidCaster), http.MethodPost, "/api/v1/games", game,
		map[string]string{"X-Forwarded-For": "2001:db8::7, 198.51.100.4"})
	if code != 200 || out["game"].(map[string]any)["address"] != "[2001:db8::7]:27240" {
		t.Fatalf("forwarded: %d %v", code, out)
	}
	// Behind Cloudflare: its client header wins over the X-Forwarded-For the ingress makes of Cloudflare's address.
	game["name"] = "Through Cloudflare"
	code, out = e.do(e.browser(uidPlayerB), http.MethodPost, "/api/v1/games", game,
		map[string]string{"CF-Connecting-IP": "203.0.113.50", "X-Forwarded-For": "198.51.100.9"})
	if code != 200 || out["game"].(map[string]any)["address"] != "203.0.113.50:27240" {
		t.Fatalf("through Cloudflare: %d %v", code, out)
	}
}
