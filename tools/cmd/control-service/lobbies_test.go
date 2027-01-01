package main

import (
	"encoding/json"
	"fmt"
	"net/http"
	"slices"
	"strconv"
	"strings"
	"testing"
	"time"
)

func TestRolesAndOrganising(t *testing.T) {
	cfg := &Config{Tournaments: []Tournament{{ID: "cup", Organisers: []int{uidTO}, Players: []int{uidPlayerA}}}}
	cfg.Roles.Admins, cfg.Roles.Organisers = []int{uidAdmin}, []int{uidOrganiser}
	cases := []struct {
		uid        int
		roles      string
		cup, loose bool
	}{
		{uidAdmin, "admin organiser player", true, true},
		{uidOrganiser, "organiser player", true, true},
		{uidTO, "organiser player", true, false},
		{uidPlayerA, "player", false, false},
		{uidOutsider, "player", false, false},
	}
	for _, c := range cases {
		p := cfg.principal(c.uid, "x", "session")
		if got := strings.Join(cfg.roles(p), " "); got != c.roles {
			t.Errorf("%d: roles %q, want %q", c.uid, got, c.roles)
		}
		if cfg.canOrganise(p, "cup") != c.cup || cfg.canOrganise(p, "") != c.loose {
			t.Errorf("%d: organise cup %v, outside tournaments %v", c.uid, cfg.canOrganise(p, "cup"), cfg.canOrganise(p, ""))
		}
		if cfg.canOrganise(p, "nope") != (c.uid == uidAdmin || c.uid == uidOrganiser) {
			t.Errorf("%d: an unknown tournament", c.uid)
		}
	}
}

func TestAllowlist(t *testing.T) {
	cfg := &Config{Tournaments: []Tournament{{ID: "cup", Name: "Cup", Organisers: []int{uidTO}, Players: []int{uidPlayerA, uidPlayerB}, Observers: []int{uidCaster}}}}
	ok := createBody{Tournament: "cup", Seats: []seatIn{{Kind: "human", UID: uidPlayerA}, {Kind: "human", UID: uidPlayerB}, {Kind: "ai", AI: "rush"}},
		Observers: []observerIn{{UID: uidCaster, Name: "Caster"}, {UID: uidTO, Name: "TO", Referee: true}}}
	if err := checkAllowlist(cfg, &ok); err != nil {
		t.Fatalf("the listed players and observers: %v", err)
	}
	bad := map[string]createBody{
		"unlisted player":   {Tournament: "cup", Seats: []seatIn{{Kind: "human", UID: uidOutsider}}},
		"open seat":         {Tournament: "cup", Seats: []seatIn{{Kind: "human"}}},
		"player twice":      {Tournament: "cup", Seats: []seatIn{{Kind: "human", UID: uidPlayerA}, {Kind: "human", UID: uidPlayerA}}},
		"unlisted observer": {Tournament: "cup", Seats: []seatIn{{Kind: "human", UID: uidPlayerA}}, Observers: []observerIn{{UID: uidOutsider, Name: "x"}}},
		"player observing":  {Tournament: "cup", Seats: []seatIn{{Kind: "human", UID: uidPlayerA}}, Observers: []observerIn{{UID: uidPlayerA, Name: "x"}}},
		"nameless observer": {Seats: []seatIn{{Kind: "human"}}, Observers: []observerIn{{}}},
		"AI with an id":     {Seats: []seatIn{{Kind: "ai", UID: 5}}},
		"no tournament":     {Tournament: "nope", Seats: []seatIn{{Kind: "human"}}},
	}
	for name, b := range bad {
		if err := checkAllowlist(cfg, &b); err == nil {
			t.Errorf("%s: accepted", name)
		}
	}
	loose := createBody{Seats: []seatIn{{Kind: "human"}, {Kind: "human", UID: uidOutsider}}}
	if err := checkAllowlist(cfg, &loose); err != nil {
		t.Errorf("a lobby outside tournaments has no list: %v", err)
	}
}

func lobbyKeys(t *testing.T, e *env) []string {
	t.Helper()
	ls, err := e.s.cachedLobbies(t.Context())
	if err != nil {
		t.Fatal(err)
	}
	keys := []string{}
	for _, l := range ls {
		keys = append(keys, l.Key)
	}
	return keys
}

func cupLobby() map[string]any {
	return map[string]any{"tournament": "cup", "map": "scmp_009", "start_when_ready": 10,
		"seats": []any{map[string]any{"kind": "human", "name": "A", "uid": uidPlayerA, "team": 2},
			map[string]any{"kind": "human", "name": "B", "uid": uidPlayerB, "team": 3}},
		"observers": []any{map[string]any{"uid": uidCaster, "name": "Caster"}}}
}

func TestHostsArePolledAndCached(t *testing.T) {
	a, b := newFakeHost(t, 50), newFakeHost(t, 10)
	a.addLobby(map[string]any{"id": "l7", "name": "from the dashboard", "state": "lobby", "seats": []any{}, "observers": []any{}})
	a.setStatus("l7", map[string]any{"phase": "lobby", "seats": []any{map[string]any{"uid": 1001, "name": "X", "ready": "yes",
		"ping_ms": 40, "mods": "secret mod list", "joined": true, "country": "RU", "address": "198.51.100.7:50123"}}})
	e := newEnv(t, map[string]*fakeHost{"a": a, "b": b}, envOpts{store: testStore(t)})
	eventually(t, "lobby a/l7 cached", func() bool { return slices.Contains(lobbyKeys(t, e), "a/l7") })
	eventually(t, "both hosts in the store", func() bool {
		ka, _ := e.store.Keys(t.Context(), "host:")
		return len(ka) == 2
	})
	_, out := e.do(nil, http.MethodGet, "/api/v1/hosts", nil, e.adminHdr())
	hosts := out["hosts"].([]any)
	if len(hosts) != 2 || hosts[0].(map[string]any)["load"] != float64(50) || hosts[0].(map[string]any)["cpu_model"] != "Fake CPU" {
		t.Fatalf("hosts for an admin: %v", hosts)
	}
	_, out = e.do(e.browser(uidPlayerA), http.MethodGet, "/api/v1/hosts", nil, nil)
	if h := out["hosts"].([]any)[0].(map[string]any); h["cpu_model"] != nil || h["reachable"] != true {
		t.Fatalf("hosts for a player: %v", h)
	}
	// A player sees the status without its mods or the player's address (the flag is public, as in FAF's lobby); the
	// admin all of it.
	_, out = e.do(e.browser(uidPlayerA), http.MethodGet, "/api/v1/lobbies/a/l7", nil, nil)
	l := out["lobby"].(map[string]any)
	seat := l["status"].(map[string]any)["seats"].([]any)[0].(map[string]any)
	if seat["mods"] != nil || seat["address"] != nil || seat["country"] != "RU" || seat["ready"] != "yes" || l["origin"] != "host" || l["can_operate"] != false || l["host_record"] != nil {
		t.Fatalf("player's view: %v", l)
	}
	_, out = e.do(nil, http.MethodGet, "/api/v1/lobbies/a/l7", nil, e.adminHdr())
	if s := out["lobby"].(map[string]any)["status"].(map[string]any)["seats"].([]any)[0].(map[string]any); s["mods"] != "secret mod list" || s["address"] != "198.51.100.7:50123" {
		t.Fatalf("admin's view: %v", out)
	}
	// Organisers can't run a lobby made outside the service; admins can.
	if code, _ := e.do(e.browser(uidOrganiser), http.MethodPost, "/api/v1/lobbies/a/l7/ops/pause", map[string]any{}, nil); code != 403 {
		t.Fatalf("organiser on a dashboard lobby: %d", code)
	}
	if code, _ := e.do(nil, http.MethodPost, "/api/v1/lobbies/a/l7/ops/pause", map[string]any{}, e.adminHdr()); code != 200 {
		t.Fatalf("admin on a dashboard lobby: %d", code)
	}
	// The lobby leaves the host's list: it leaves the cache.
	a.mu.Lock()
	a.lobbies = nil
	a.mu.Unlock()
	eventually(t, "a/l7 gone", func() bool { return !slices.Contains(lobbyKeys(t, e), "a/l7") })
}

// TestLostSeatIsToldToItsPlayer: the player who fell out of a running game sees that their seat waits and how long;
// everybody else sees only that they are away, as before.
func TestLostSeatIsToldToItsPlayer(t *testing.T) {
	seats := []any{map[string]any{"seat": 1, "kind": "human", "name": "Ann", "uid": uidPlayerA, "join": "join-a"},
		map[string]any{"seat": 2, "kind": "human", "name": "Open", "uid": 1001, "open": true, "join": "join-b"}}
	lobby, _ := json.Marshal(map[string]any{"id": "l1", "state": "game", "seats": seats})
	status := func(a, b string) json.RawMessage {
		return json.RawMessage(`{"phase":"game","seats":[{"uid":` + strconv.Itoa(uidPlayerA) + `,"name":"Ann"` + a + `},{"uid":1001,"name":"Bob"` + b + `}]}`)
	}
	st := &LobbyState{Key: "h/l1", Host: "h", Lobby: lobby, Status: status(`,"lost":true,"gone":false,"return_seconds":212`, `,"lost":false,"gone":false`),
		Meta: &lobbyMeta{Kind: "hosted", CreatedBy: uidTO, Claims: []seatClaim{{Seat: 2, UID: uidPlayerB, Name: "Bob"}}}}
	cfg := &Config{}
	a, b := viewLobby(cfg, Principal{UID: uidPlayerA}, st), viewLobby(cfg, Principal{UID: uidPlayerB}, st)
	if a.You == nil || !a.You.Lost || a.You.Gone || a.You.ReturnSeconds == nil || *a.You.ReturnSeconds != 212 {
		t.Fatalf("the lost player's own seat: %+v", a.You)
	}
	if b.You == nil || b.You.Join != "join-b" || b.You.Lost || b.You.ReturnSeconds != nil {
		t.Fatalf("a player who is in the game: %+v", b.You)
	}
	for _, v := range []lobbyView{a, b, viewLobby(cfg, Principal{UID: uidOutsider}, st)} {
		if s := mustJSON(v.Status); strings.Contains(s, "return_seconds") {
			t.Fatalf("the public status tells the time a seat has left: %s", s)
		}
	}
	// A claimed seat has the host's stand-in id in the server's status, not its player's.
	st.Status = status("", `,"lost":true,"return_seconds":9.5`)
	if b := viewLobby(cfg, Principal{UID: uidPlayerB}, st); !b.You.Lost || b.You.ReturnSeconds == nil || *b.You.ReturnSeconds != 9.5 {
		t.Fatalf("a claimed seat: %+v", b.You)
	}
	// A server from before the field, a host that didn't answer, and a seat that was given up.
	st.Status = status(`,"lost":true`, "")
	if a := viewLobby(cfg, Principal{UID: uidPlayerA}, st); !a.You.Lost || a.You.ReturnSeconds != nil {
		t.Fatalf("an older server: %+v", a.You)
	}
	st.Status, st.Stale = status(`,"lost":true,"return_seconds":200`, ""), true
	if a := viewLobby(cfg, Principal{UID: uidPlayerA}, st); !a.You.Lost || a.You.ReturnSeconds != nil {
		t.Fatalf("a host that didn't answer: %+v", a.You)
	}
	st.Status, st.Stale = status(`,"lost":true,"gone":true`, ""), false
	if a := viewLobby(cfg, Principal{UID: uidPlayerA}, st); !a.You.Gone {
		t.Fatalf("a seat given up: %+v", a.You)
	}
	// The time running down is no change to push.
	st.Status = status(`,"lost":true,"return_seconds":200`, "")
	one := signature(st)
	st.Status = status(`,"lost":true,"return_seconds":198`, "")
	if signature(st) != one {
		t.Fatal("a seat's time counts as a change")
	}
	// A ping that isn't measured yet is null (a server from before that said 100 or 0), and its first value is news.
	st.Status = status(`,"ping_ms":null`, "")
	unknown := signature(st)
	if a := viewLobby(cfg, Principal{UID: uidPlayerA}, st); a.You == nil || a.You.Lost {
		t.Fatalf("a seat without a ping: %+v", a.You)
	}
	st.Status = status(`,"ping_ms":100`, "")
	if signature(st) == unknown {
		t.Fatal("a ping that was measured looks like one that wasn't")
	}
}

// TestCreatePassesTheContentPolicy: an organised lobby's content policy goes to the host as given, a lobby without
// one sends none, and every viewer sees the policy the host has.
func TestCreatePassesTheContentPolicy(t *testing.T) {
	b := newFakeHost(t, 10)
	e := newEnv(t, map[string]*fakeHost{"b": b}, envOpts{store: testStore(t)})
	eventually(t, "host polled", func() bool { hb, _ := e.s.reg.get("b").state(); return hb.Reachable })
	to := e.browser(uidTO)
	l := cupLobby()
	l["content_check"] = "refuse"
	l["ui_mods"] = []any{"ui-a"}
	if code, out := e.do(to, http.MethodPost, "/api/v1/lobbies", l, nil); code != 200 {
		t.Fatalf("create: %d %v", code, out)
	}
	if code, out := e.do(to, http.MethodPost, "/api/v1/lobbies", cupLobby(), nil); code != 200 {
		t.Fatalf("create without a policy: %d %v", code, out)
	}
	b.mu.Lock()
	with, without := b.created[0], b.created[1]
	b.mu.Unlock()
	if with["content_check"] != "refuse" || fmt.Sprint(with["ui_mods"]) != "[ui-a]" {
		t.Fatalf("the policy the host got: %v", with)
	}
	if _, ok := without["content_check"]; ok {
		t.Fatalf("a lobby without a policy sent one: %v", without)
	}
	if _, ok := without["ui_mods"]; ok {
		t.Fatalf("a lobby without a policy sent ui_mods: %v", without)
	}
	// As the host lists it: a player sees the policy, and an empty allowlist stays empty (none allowed).
	b.addLobby(map[string]any{"id": "l9", "name": "policy", "state": "lobby", "content_check": "refuse", "ui_mods": []any{},
		"seats": []any{}, "observers": []any{}})
	eventually(t, "b/l9 listed", func() bool { return slices.Contains(lobbyKeys(t, e), "b/l9") })
	code, out := e.do(e.browser(uidPlayerA), http.MethodGet, "/api/v1/lobbies/b/l9", nil, nil)
	view, _ := out["lobby"].(map[string]any)
	if code != 200 || view["content_check"] != "refuse" || fmt.Sprint(view["ui_mods"]) != "[]" {
		t.Fatalf("a player's view of the policy: %d %v", code, out)
	}
}

func TestCreateOnLeastLoadedHostThatFits(t *testing.T) {
	a, b := newFakeHost(t, 50), newFakeHost(t, 10)
	e := newEnv(t, map[string]*fakeHost{"a": a, "b": b}, envOpts{store: testStore(t)})
	eventually(t, "hosts polled", func() bool {
		ha, _ := e.s.reg.get("a").state()
		hb, _ := e.s.reg.get("b").state()
		return ha.Reachable && hb.Reachable
	})
	to := e.browser(uidTO)
	code, out := e.do(to, http.MethodPost, "/api/v1/lobbies", cupLobby(), nil)
	if code != 200 || out["lobby"].(map[string]any)["host"] != "b" {
		t.Fatalf("create: %d %v", code, out)
	}
	b.mu.Lock()
	sent := b.created[0]
	b.mu.Unlock()
	if sent["control"] != "organiser" || sent["kind"] != "tournament" || sent["name"] != "The Cup" {
		t.Fatalf("what the host got: %v", sent)
	}
	if o := sent["observers"].([]any)[0].(map[string]any); o["uid"] != nil || o["name"] != "Caster" {
		t.Fatalf("observers go to the host without FAF ids: %v", o)
	}
	// b no longer fits: the next lobby goes to a.
	b.mu.Lock()
	b.fits = false
	b.mu.Unlock()
	code, out = e.do(to, http.MethodPost, "/api/v1/lobbies", cupLobby(), nil)
	if code != 200 || out["lobby"].(map[string]any)["host"] != "a" {
		t.Fatalf("second create: %d %v", code, out)
	}
	// Neither fits: 409 with each host's reason.
	a.mu.Lock()
	a.fits = false
	a.mu.Unlock()
	code, out = e.do(to, http.MethodPost, "/api/v1/lobbies", cupLobby(), nil)
	if code != 409 || !strings.Contains(out["error"].(string), "no free cores") {
		t.Fatalf("nothing fits: %d %v", code, out)
	}
	// A map no host has.
	l := cupLobby()
	l["map"] = "nowhere"
	code, out = e.do(to, http.MethodPost, "/api/v1/lobbies", l, nil)
	if code != 409 || !strings.Contains(out["error"].(string), `no map "nowhere"`) {
		t.Fatalf("unknown map: %d %v", code, out)
	}
	// A named host gets the request as it is (its own answer stands).
	l = cupLobby()
	l["host"] = "a"
	if code, _ = e.do(to, http.MethodPost, "/api/v1/lobbies", l, nil); code != 409 {
		t.Fatalf("named host that doesn't fit: %d", code)
	}
	l["host"] = "zz"
	if code, _ = e.do(to, http.MethodPost, "/api/v1/lobbies", l, nil); code != 404 {
		t.Fatalf("unknown host: %d", code)
	}
}

func TestCreateFollowsRolesAndAllowlist(t *testing.T) {
	h := newFakeHost(t, 10)
	e := newEnv(t, map[string]*fakeHost{"h": h}, envOpts{store: testStore(t)})
	eventually(t, "host polled", func() bool { s, _ := e.s.reg.get("h").state(); return s.Reachable })
	player, to := e.browser(uidPlayerA), e.browser(uidTO)
	if code, _ := e.do(player, http.MethodPost, "/api/v1/lobbies", cupLobby(), nil); code != 403 {
		t.Fatalf("a player making a cup lobby: %d", code)
	}
	loose := cupLobby()
	delete(loose, "tournament")
	if code, _ := e.do(to, http.MethodPost, "/api/v1/lobbies", loose, nil); code != 403 {
		t.Fatalf("the cup's organiser outside the cup: %d", code)
	}
	if code, _ := e.do(e.browser(uidOrganiser), http.MethodPost, "/api/v1/lobbies", loose, nil); code != 200 {
		t.Fatalf("a global organiser outside tournaments: %d", code)
	}
	l := cupLobby()
	l["seats"] = append(l["seats"].([]any), map[string]any{"kind": "human", "uid": uidOutsider})
	code, out := e.do(to, http.MethodPost, "/api/v1/lobbies", l, nil)
	if code != 400 || !strings.Contains(out["error"].(string), "player list") {
		t.Fatalf("an unlisted player: %d %v", code, out)
	}
	l = cupLobby()
	l["force"] = true
	if code, _ := e.do(to, http.MethodPost, "/api/v1/lobbies", l, nil); code != 403 {
		t.Fatalf("force by an organiser: %d", code)
	}
	l = cupLobby()
	l["queue"] = true
	if code, _ := e.do(to, http.MethodPost, "/api/v1/lobbies", l, nil); code != 400 {
		t.Fatalf("an unknown field: %d", code)
	}
}

func TestLobbyViewsOpsAndStop(t *testing.T) {
	h := newFakeHost(t, 10)
	e := newEnv(t, map[string]*fakeHost{"h": h}, envOpts{store: testStore(t)})
	eventually(t, "host polled", func() bool { s, _ := e.s.reg.get("h").state(); return s.Reachable })
	to := e.browser(uidTO)
	code, out := e.do(to, http.MethodPost, "/api/v1/lobbies", cupLobby(), nil)
	if code != 200 {
		t.Fatalf("create: %d %v", code, out)
	}
	key := out["lobby"].(map[string]any)["key"].(string)
	eventually(t, "lobby cached", func() bool { return slices.Contains(lobbyKeys(t, e), key) })
	path := "/api/v1/lobbies/" + key
	view := func(uid int) map[string]any {
		_, out := e.do(e.browser(uid), http.MethodGet, path, nil, nil)
		return out["lobby"].(map[string]any)
	}
	joins := func(l map[string]any) int {
		n := 0
		for _, s := range l["seats"].([]any) {
			if s.(map[string]any)["join"] != nil {
				n++
			}
		}
		return n
	}
	a := view(uidPlayerA)
	if joins(a) != 0 || a["you"].(map[string]any)["join"] != "/connectserver 203.0.113.5:27200 /servertoken secret1 /serveruid 10" || a["host_record"] != nil {
		t.Fatalf("player A sees: %v", a)
	}
	if b := view(uidPlayerB); !strings.Contains(b["you"].(map[string]any)["join"].(string), "secret2") {
		t.Fatalf("player B sees: %v", b)
	}
	c := view(uidCaster)
	if c["you"].(map[string]any)["watch"] != "/replay gpgnet://203.0.113.5:27201/watch1" || c["observers"].([]any)[0].(map[string]any)["uid"] != float64(uidCaster) {
		t.Fatalf("the caster sees: %v", c)
	}
	if o := view(uidOutsider); o["you"] != nil || joins(o) != 0 || strings.Contains(mustJSON(o), "secret") || strings.Contains(mustJSON(o), "watch1") {
		t.Fatalf("an outsider sees: %v", o)
	}
	// The connection each player needs is shown to everyone, so a player can tell before joining.
	if o := view(uidOutsider); o["min_connection_kbps"] != float64(165) || strings.Contains(mustJSON(o), "server_upload_kbps") {
		t.Fatalf("an outsider sees the connection needed as: %v", o["min_connection_kbps"])
	}
	if t2 := view(uidTO); joins(t2) != 2 || t2["host_record"] == nil || t2["can_operate"] != true || t2["origin"] != "organised" || t2["tournament"] != "cup" {
		t.Fatalf("the organiser sees: %v", t2)
	}
	// Ops: the cup's organisers and admins; not players; only the known ops.
	if code, _ := e.do(e.browser(uidPlayerA), http.MethodPost, path+"/ops/force_start", nil, nil); code != 403 {
		t.Fatalf("player op: %d", code)
	}
	if code, _ := e.do(to, http.MethodPost, path+"/ops/eject", map[string]any{"uid": uidPlayerB, "reason": "test"}, nil); code != 200 {
		t.Fatalf("organiser op: %d", code)
	}
	if code, _ := e.do(to, http.MethodPost, path+"/ops/rm_rf", nil, nil); code != 400 {
		t.Fatalf("unknown op: %d", code)
	}
	h.mu.Lock()
	ops := slices.Clone(h.ops)
	h.mu.Unlock()
	if len(ops) != 1 || !strings.HasPrefix(ops[0], `eject {"reason":"test","uid":11}`) {
		t.Fatalf("ops the host got: %q", ops)
	}
	if code, _ := e.do(e.browser(uidPlayerA), http.MethodGet, path+"/armies", nil, nil); code != 403 {
		t.Fatalf("player armies: %d", code)
	}
	if code, _ := e.do(to, http.MethodGet, path+"/armies", nil, nil); code != 200 {
		t.Fatalf("organiser armies: %d", code)
	}
	if code, _ := e.do(e.browser(uidPlayerA), http.MethodDelete, path, nil, nil); code != 403 {
		t.Fatalf("player stop: %d", code)
	}
	if code, _ := e.do(to, http.MethodDelete, path, nil, nil); code != 200 {
		t.Fatalf("organiser stop: %d", code)
	}
	eventually(t, "stopped in the cache", func() bool {
		st, _ := e.s.cachedLobby(t.Context(), key)
		return st != nil && st.parsed().State == "stopped"
	})
}

func TestUnreachableHostKeepsLobbiesStale(t *testing.T) {
	h := newFakeHost(t, 10)
	h.addLobby(map[string]any{"id": "l1", "state": "lobby", "seats": []any{}, "observers": []any{}})
	e := newEnv(t, map[string]*fakeHost{"h": h}, envOpts{store: testStore(t)})
	eventually(t, "lobby cached", func() bool { return slices.Contains(lobbyKeys(t, e), "h/l1") })
	h.srv.CloseClientConnections()
	h.srv.Close()
	eventually(t, "stale", func() bool {
		st, _ := e.s.cachedLobby(t.Context(), "h/l1")
		hs, _ := e.s.reg.get("h").state()
		return st != nil && st.Stale && !hs.Reachable && hs.Error != ""
	})
}

func TestPlayerRequests(t *testing.T) {
	h := newFakeHost(t, 10)
	e := newEnv(t, map[string]*fakeHost{"h": h}, envOpts{store: testStore(t)})
	eventually(t, "host polled", func() bool { s, _ := e.s.reg.get("h").state(); return s.Reachable })
	a := e.browser(uidPlayerA)
	// One player against the AI is refused: our servers host players against players.
	alone := map[string]any{"map": "scmp_007", "seats": []any{map[string]any{"kind": "human"}, map[string]any{"kind": "ai", "ai": "rush"}}}
	if code, out := e.do(a, http.MethodPost, "/api/v1/requests", alone, nil); code != 400 || !strings.Contains(out["error"].(string), "2 or more players") {
		t.Fatalf("one player and the AI: %d %v", code, out)
	}
	body := map[string]any{"map": "scmp_007", "seats": []any{map[string]any{"kind": "human"}, map[string]any{"kind": "human"}, map[string]any{"kind": "ai", "ai": "rush"}}}
	if code, _ := e.do(a, http.MethodPost, "/api/v1/requests", body, nil); code != 409 {
		t.Fatalf("player hosting off on every host: %d", code)
	}
	h.mu.Lock()
	h.poolEnabled, h.poolAccess = true, "code"
	h.mu.Unlock()
	eventually(t, "pool seen", func() bool { s, _ := e.s.reg.get("h").state(); return s.PlayerHosting })
	code, out := e.do(a, http.MethodPost, "/api/v1/requests", body, nil)
	if code != 200 {
		t.Fatalf("request: %d %v", code, out)
	}
	req := out["request"].(map[string]any)
	if req["key"] != nil || req["ref"] == nil || req["code"] != nil {
		t.Fatalf("the answer must hide the key and code: %v", req)
	}
	h.mu.Lock()
	sent := h.requests[0]
	h.mu.Unlock()
	seat1 := sent["seats"].([]any)[0].(map[string]any)
	if sent["player"] != "PlayerA" || sent["code"] != "c0de" || seat1["uid"] != float64(uidPlayerA) {
		t.Fatalf("what the host got: %v", sent)
	}
	ref := req["ref"].(string)
	_, out = e.do(a, http.MethodGet, "/api/v1/requests", nil, nil)
	if l := out["requests"].([]any); len(l) != 1 || l[0].(map[string]any)["state"] != "queued" {
		t.Fatalf("my requests: %v", out)
	}
	if code, _ := e.do(e.browser(uidPlayerB), http.MethodGet, "/api/v1/requests/"+ref, nil, nil); code != 404 {
		t.Fatalf("another player's request: %d", code)
	}
	code, out = e.do(a, http.MethodDelete, "/api/v1/requests/"+ref, nil, nil)
	if code != 200 || out["request"].(map[string]any)["state"] != "cancelled" {
		t.Fatalf("cancel: %d %v", code, out)
	}
}

// #352: the open seats of a player's hosted lobby go to other signed-in players, one seat each, from the games list.
// An open seat's uid is the host's stand-in: a FAF account with the same number gets nothing from it.
func TestHostedLobbyOpenSeatsAreClaimed(t *testing.T) {
	h := newFakeHost(t, 10)
	e := newEnv(t, map[string]*fakeHost{"h": h}, envOpts{store: testStore(t)})
	h.mu.Lock()
	h.poolEnabled = true
	h.mu.Unlock()
	eventually(t, "pool seen", func() bool { s, _ := e.s.reg.get("h").state(); return s.PlayerHosting })
	a, b, out99, caster := e.browser(uidPlayerA), e.browser(uidPlayerB), e.browser(uidOutsider), e.browser(uidCaster)
	body := map[string]any{"map": "scmp_009", "seats": []any{map[string]any{"kind": "human"}, map[string]any{"kind": "human"}, map[string]any{"kind": "human"}}}
	code, out := e.do(a, http.MethodPost, "/api/v1/requests", body, nil)
	if code != 200 {
		t.Fatalf("request: %d %v", code, out)
	}
	h.mu.Lock()
	reqID := h.requests[0]["id"].(string)
	h.mu.Unlock()
	// As server-host reports it: the player in seat 1, two open seats with stand-in uids (one the same as a FAF id).
	seat := func(n, uid int, open bool, name string) map[string]any {
		return map[string]any{"seat": n, "kind": "human", "uid": uid, "open": open, "name": name, "faction": 1, "team": 1,
			"join": fmt.Sprintf("/connectserver 203.0.113.5:27200 /servertoken secret%d /serveruid %d", n, uid)}
	}
	h.addLobby(map[string]any{"id": "l9", "name": "A's game", "state": "lobby", "phase": "lobby", "request": reqID,
		"map": map[string]any{"id": "scmp_009"}, "options": map[string]any{}, "observers": []any{},
		"seats": []any{seat(1, uidPlayerA, false, "PlayerA"), seat(2, uidOutsider, true, "Player 2"), seat(3, 1002, true, "Player 3")}})
	h.addLobby(map[string]any{"id": "l8", "name": "organised", "state": "lobby", "map": map[string]any{"id": "scmp_009"},
		"options": map[string]any{}, "observers": []any{}, "seats": []any{seat(1, 1001, true, "Player 1")}})
	view := func(c *http.Client) map[string]any {
		_, out := e.do(c, http.MethodGet, "/api/v1/lobbies/h/l9", nil, nil)
		l, _ := out["lobby"].(map[string]any)
		return l
	}
	eventually(t, "the hosted lobby cached", func() bool { l := view(a); return l != nil && l["origin"] == "hosted" })
	// The FAF account whose id is seat 2's stand-in isn't seated: no join line, and the seat shows open without an id.
	o := view(out99)
	if o["you"] != nil || strings.Contains(mustJSON(o), "secret") {
		t.Fatalf("a stand-in uid gave a FAF account the seat: %v", o)
	}
	if s2 := o["seats"].([]any)[1].(map[string]any); s2["open"] != true || s2["uid"] != nil {
		t.Fatalf("seat 2 as others see it: %v", s2)
	}
	claim := func(c *http.Client, lobby string) (int, string) {
		code, out := e.do(c, http.MethodPost, "/api/v1/lobbies/h/"+lobby+"/claim", nil, nil)
		join, _ := out["join"].(string)
		return code, join
	}
	if code, _ := claim(a, "l9"); code != 409 {
		t.Fatalf("the requesting player claims in their own game: %d", code)
	}
	code, joinB := claim(b, "l9")
	if code != 200 || !strings.Contains(joinB, "secret2") {
		t.Fatalf("B's claim: %d %q", code, joinB)
	}
	if code, again := claim(b, "l9"); code != 200 || again != joinB {
		t.Fatalf("B asks again: %d %q, want the same seat", code, again)
	}
	if code, join := claim(out99, "l9"); code != 200 || !strings.Contains(join, "secret3") {
		t.Fatalf("the next player gets the next seat: %d %q", code, join)
	}
	if code, _ := claim(caster, "l9"); code != 409 {
		t.Fatalf("a claim with no seat left: %d", code)
	}
	if code, _ := claim(b, "l8"); code != 403 {
		t.Fatalf("a claim in a lobby no player asked for: %d", code)
	}
	// B sees their seat and line; others see B in seat 2 and no line; the claims outlast the host's next polls.
	bv := view(b)
	if you, _ := bv["you"].(map[string]any); you == nil || you["join"] != joinB || you["seat"] != 2.0 {
		t.Fatalf("B's view: %v", bv["you"])
	}
	e.s.reg.get("h").refreshSoon()
	eventually(t, "claims kept across a poll", func() bool {
		cv := view(caster)
		s2 := cv["seats"].([]any)[1].(map[string]any)
		s3 := cv["seats"].([]any)[2].(map[string]any)
		return s2["uid"] == float64(uidPlayerB) && s2["name"] == "PlayerB" && s2["open"] == nil && s3["uid"] == float64(uidOutsider) &&
			cv["you"] == nil && !strings.Contains(mustJSON(cv), "secret")
	})
	// Once the game started, no seat is claimed.
	h.setState("l9", "game")
	e.s.reg.get("h").refreshSoon()
	eventually(t, "game state seen", func() bool { return view(a)["state"] == "game" })
	if code, _ := claim(e.browser(uidOrganiser), "l9"); code != 409 {
		t.Fatalf("a claim after the start: %d", code)
	}
}

// A claim lapses when its player didn't join the lobby within claimHold or left it, and a host that numbers its lobbies
// from l1 again after a restart doesn't hand a new lobby the old one's claims.
func TestHostedLobbyClaimsLapseAndStayWithTheirLobby(t *testing.T) {
	hold := claimHold
	claimHold = 300 * time.Millisecond
	t.Cleanup(func() { claimHold = hold })
	h := newFakeHost(t, 10)
	e := newEnv(t, map[string]*fakeHost{"h": h}, envOpts{store: testStore(t)})
	h.mu.Lock()
	h.poolEnabled = true
	h.mu.Unlock()
	eventually(t, "pool seen", func() bool { s, _ := e.s.reg.get("h").state(); return s.PlayerHosting })
	a, b, c := e.browser(uidPlayerA), e.browser(uidPlayerB), e.browser(uidCaster)
	body := map[string]any{"map": "scmp_009", "seats": []any{map[string]any{"kind": "human"}, map[string]any{"kind": "human"}}}
	if code, out := e.do(a, http.MethodPost, "/api/v1/requests", body, nil); code != 200 {
		t.Fatalf("request: %d %v", code, out)
	}
	h.mu.Lock()
	reqID := h.requests[0]["id"].(string)
	h.mu.Unlock()
	lobby := func(created string) map[string]any {
		return map[string]any{"id": "l1", "name": "A's game", "state": "lobby", "phase": "lobby", "request": reqID, "created": created,
			"map": map[string]any{"id": "scmp_009"}, "options": map[string]any{}, "observers": []any{},
			"seats": []any{
				map[string]any{"seat": 1, "kind": "human", "uid": uidPlayerA, "name": "PlayerA", "join": "/connectserver 203.0.113.5:27200 /servertoken s1 /serveruid 10"},
				map[string]any{"seat": 2, "kind": "human", "uid": 1001, "open": true, "name": "Player 2", "join": "/connectserver 203.0.113.5:27200 /servertoken s2 /serveruid 1001"}}}
	}
	status := func(joined, gone bool) map[string]any {
		return map[string]any{"phase": "lobby", "seats": []any{map[string]any{"uid": uidPlayerA, "joined": true},
			map[string]any{"uid": 1001, "joined": joined, "gone": gone}}}
	}
	h.addLobby(lobby("2026-12-13T01:00:00Z"))
	h.setStatus("l1", status(false, false))
	view := func(cl *http.Client) map[string]any {
		_, out := e.do(cl, http.MethodGet, "/api/v1/lobbies/h/l1", nil, nil)
		l, _ := out["lobby"].(map[string]any)
		return l
	}
	seat2 := func(l map[string]any) map[string]any { return l["seats"].([]any)[1].(map[string]any) }
	claim := func(cl *http.Client) int {
		code, _ := e.do(cl, http.MethodPost, "/api/v1/lobbies/h/l1/claim", nil, nil)
		return code
	}
	eventually(t, "lobby cached", func() bool { l := view(a); return l != nil && l["origin"] == "hosted" })
	// B claims and never joins: after the hold the seat is open again and C gets it.
	if code := claim(b); code != 200 {
		t.Fatalf("B's claim: %d", code)
	}
	if code := claim(c); code != 409 {
		t.Fatalf("C while B holds the seat: %d", code)
	}
	eventually(t, "B's unused claim lapses", func() bool {
		e.s.reg.get("h").refreshSoon()
		return seat2(view(a))["open"] == true
	})
	if code := claim(c); code != 200 {
		t.Fatalf("C after B's claim lapsed: %d", code)
	}
	// C joins: the claim outlives the hold. Then C leaves: the seat opens again.
	h.setStatus("l1", status(true, false))
	eventually(t, "the service read C's join", func() bool {
		p := e.s.reg.get("h")
		p.refreshSoon()
		p.mu.Lock()
		defer p.mu.Unlock()
		st := p.lobbies["h/l1"]
		if st == nil {
			return false
		}
		var s struct {
			Seats []struct {
				UID    int  `json:"uid"`
				Joined bool `json:"joined"`
			} `json:"seats"`
		}
		_ = json.Unmarshal(st.Status, &s)
		for _, seat := range s.Seats {
			if seat.UID == 1001 && seat.Joined {
				return true
			}
		}
		return false
	})
	time.Sleep(2 * claimHold)
	e.s.reg.get("h").refreshSoon()
	time.Sleep(200 * time.Millisecond)
	if s := seat2(view(a)); s["uid"] != float64(uidCaster) {
		t.Fatalf("a joined claimer lost the seat: %v", s)
	}
	h.setStatus("l1", status(true, true))
	eventually(t, "a claimer who left frees the seat", func() bool {
		e.s.reg.get("h").refreshSoon()
		return seat2(view(a))["open"] == true
	})
	// B claims again, then the host restarts: lobby l1 goes, and a new l1 (another creation time) has an open seat.
	h.setStatus("l1", status(false, false))
	if code := claim(b); code != 200 {
		t.Fatalf("B's second claim: %d", code)
	}
	h.mu.Lock()
	h.lobbies = nil
	h.mu.Unlock()
	eventually(t, "old l1 gone", func() bool { e.s.reg.get("h").refreshSoon(); return view(a) == nil })
	h.addLobby(lobby("2026-12-13T02:00:00Z"))
	eventually(t, "new l1 cached", func() bool { e.s.reg.get("h").refreshSoon(); l := view(a); return l != nil && l["origin"] == "hosted" })
	if s := seat2(view(a)); s["open"] != true || view(b)["you"] != nil {
		t.Fatalf("the new lobby took the old one's claim: %v, B's view %v", s, view(b)["you"])
	}
}

func mustJSON(v any) string {
	b, _ := json.Marshal(v)
	return string(b)
}

// The host's map cache through the service: admins read and change it on the named host; organisers and players don't.
func TestHostMapCacheIsForAdmins(t *testing.T) {
	h := newFakeHost(t, 10)
	e := newEnv(t, map[string]*fakeHost{"h": h}, envOpts{store: testStore(t)})
	eventually(t, "host polled", func() bool { s, _ := e.s.reg.get("h").state(); return s.Reachable })
	for _, c := range []struct {
		method, path string
		body         any
		seen         string
	}{
		{http.MethodGet, "/api/v1/hosts/h/maps/cache", nil, "GET /api/v1/maps/cache "},
		{http.MethodPut, "/api/v1/hosts/h/maps/cache", map[string]int{"max_bytes": 1 << 30, "max_days": 7}, `PUT /api/v1/maps/cache {"max_bytes":1073741824,"max_days":7}`},
		{http.MethodPost, "/api/v1/hosts/h/maps/cache/survival%20run%20v8.v0001", nil, "POST /api/v1/maps/cache/survival%20run%20v8.v0001 "},
		{http.MethodDelete, "/api/v1/hosts/h/maps/cache/loki.v0002", nil, "DELETE /api/v1/maps/cache/loki.v0002 "},
	} {
		code, out := e.do(nil, c.method, c.path, c.body, e.adminHdr())
		if code != 200 || out["seen"] != c.seen {
			t.Fatalf("admin %s %s: %d %v", c.method, c.path, code, out)
		}
	}
	if code, _ := e.do(nil, http.MethodPost, "/api/v1/hosts/h/maps/cache/a/b", nil, e.adminHdr()); code != http.StatusNotFound {
		t.Fatalf("a nested path: %d", code)
	}
	for _, uid := range []int{uidOrganiser, uidPlayerA} {
		if code, _ := e.do(e.browser(uid), http.MethodGet, "/api/v1/hosts/h/maps/cache", nil, nil); code != http.StatusForbidden {
			t.Fatalf("uid %d reads the cache: %d", uid, code)
		}
		if code, _ := e.do(e.browser(uid), http.MethodDelete, "/api/v1/hosts/h/maps/cache/loki.v0002", nil, nil); code != http.StatusForbidden {
			t.Fatalf("uid %d removes a map: %d", uid, code)
		}
	}
}

// The sim's tick reaches the viewer in the lobby and in its status; a host that sends none leaves both without it.
func TestLobbyViewCarriesTheTick(t *testing.T) {
	h := newFakeHost(t, 10)
	e := newEnv(t, map[string]*fakeHost{"h": h}, envOpts{store: testStore(t)})
	eventually(t, "host polled", func() bool { s, _ := e.s.reg.get("h").state(); return s.Reachable })
	code, out := e.do(e.browser(uidTO), http.MethodPost, "/api/v1/lobbies", cupLobby(), nil)
	if code != 200 {
		t.Fatalf("create: %d %v", code, out)
	}
	key := out["lobby"].(map[string]any)["key"].(string)
	id := key[strings.Index(key, "/")+1:]
	view := func() map[string]any {
		_, out := e.do(e.browser(uidOutsider), http.MethodGet, "/api/v1/lobbies/"+key, nil, nil)
		l, _ := out["lobby"].(map[string]any)
		return l
	}
	status := func() map[string]any {
		st, _ := view()["status"].(map[string]any)
		return st
	}
	h.setStatus(id, map[string]any{"phase": "game", "beat": 70})
	eventually(t, "status without a tick", func() bool { return status()["beat"] == float64(70) })
	if l := view(); l["tick"] != nil || status()["tick"] != nil {
		t.Fatalf("a tick nobody sent: %v", l)
	}
	h.mu.Lock()
	for _, l := range h.lobbies {
		if l["id"] == id {
			l["beat"], l["tick"] = 90, 50
		}
	}
	h.mu.Unlock()
	h.setStatus(id, map[string]any{"phase": "game", "beat": 90, "tick": 50})
	eventually(t, "tick in the view", func() bool { return view()["tick"] == float64(50) && status()["tick"] == float64(50) })
}
