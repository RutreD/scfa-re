package main

import (
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"testing"
	"time"
)

const setonsScenario = `version = 3
ScenarioInfo = {
    name = "Seton's Clutch",
    description = "<LOC SCMP_009_Description>Dozens of battles.",
    type = 'skirmish',
    size = {1024, 1024},
    map = '/maps/SCMP_009/SCMP_009.scmap',
    Configurations = {
        ['standard'] = {
            teams = {
                { name = 'FFA', armies = {'ARMY_1','ARMY_2','ARMY_3','ARMY_4','ARMY_5','ARMY_6','ARMY_7','ARMY_8',} },
            },
            customprops = {},
        },
    }}
`

func TestParseScenario(t *testing.T) {
	name, desc, size, players, ok := parseScenario(setonsScenario)
	if !ok || name != "Seton's Clutch" || desc != "Dozens of battles." || size != [2]int{1024, 1024} || players != 8 {
		t.Fatalf("got %q %q %v %d %v", name, desc, size, players, ok)
	}
	if _, _, _, _, ok := parseScenario(strings.Replace(setonsScenario, "'skirmish'", "'campaign_coop'", 1)); ok {
		t.Fatal("a non-skirmish map was listed")
	}
	for in, want := range map[int]int{256: 5, 512: 10, 1024: 20, 2048: 40, 4096: 81} {
		if got := kmOf([2]int{in, in}); got != want {
			t.Errorf("kmOf(%d) = %d, want %d", in, got, want)
		}
	}
}

func TestScanMaps(t *testing.T) {
	dir := t.TempDir()
	if err := os.MkdirAll(filepath.Join(dir, "SCMP_009"), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(dir, "SCMP_009", "SCMP_009_scenario.lua"), []byte(setonsScenario), 0o644); err != nil {
		t.Fatal(err)
	}
	_ = os.MkdirAll(filepath.Join(dir, "empty"), 0o755)
	got := scanMaps([]mapDir{{"fa", dir}, {"missing", filepath.Join(dir, "nope")}})
	if len(got) != 1 || got[0].ID != "scmp_009" || got[0].File != "/maps/SCMP_009/SCMP_009_scenario.lua" || got[0].KM != 20 || got[0].Source != "fa" {
		t.Fatalf("got %+v", got)
	}
}

func TestProcStat(t *testing.T) {
	a := parseProcStat(strings.NewReader("cpu  10 0 10 80 0 0 0 0 0 0\ncpu0 100 0 100 800 0 0 0 0 0 0\ncpu1 0 0 0 1000 0 0 0 0 0 0\nintr 5\n"))
	b := parseProcStat(strings.NewReader("cpu0 150 0 150 900 0 0 0 0 0 0\ncpu1 0 0 0 1100 0 0 0 0 0 0\n"))
	if len(a) != 2 {
		t.Fatalf("cpus %v", a)
	}
	if got := busyPercent(a[0], b[0]); got != 50 {
		t.Errorf("cpu0 %v, want 50", got)
	}
	if got := busyPercent(a[1], b[1]); got != 0 {
		t.Errorf("cpu1 %v, want 0", got)
	}
}

func TestHint(t *testing.T) {
	h := hintFor(2, 10)
	if h.MeanCores != 0.066 || h.WorstCores != 0.144 || h.SuggestedCores != 1 {
		t.Fatalf("1v1 10 km: %+v", h)
	}
	if h.MinConnectionKBps != 165 || h.ServerUploadKBps != 205 || h.MaxPlayers != 16 {
		t.Fatalf("1v1 minimums: %+v", h)
	}
	if m := hintFor(8, 20); m.MinConnectionKBps != 360 || m.ServerUploadKBps != 2300 {
		t.Fatalf("8 players minimums: %+v", m)
	}
	if m := hintFor(16, 40); m.MinConnectionKBps != 360 || m.ServerUploadKBps != 2600 {
		t.Fatalf("16 players minimums: %+v", m)
	}
	h = hintFor(12, 81)
	if h.WorstCores != 1.002 || h.SuggestedCores != 2 || !strings.Contains(h.Basis, "estimate") {
		t.Fatalf("12 players 81 km: %+v", h)
	}
}

func testManager(t *testing.T) *manager {
	dir := t.TempDir()
	if err := os.MkdirAll(filepath.Join(dir, "maps", "SCMP_009"), 0o755); err != nil {
		t.Fatal(err)
	}
	_ = os.WriteFile(filepath.Join(dir, "maps", "SCMP_009", "SCMP_009_scenario.lua"), []byte(setonsScenario), 0o644)
	maps := scanMaps([]mapDir{{"fa", filepath.Join(dir, "maps")}})
	return newManager(config{runsDir: filepath.Join(dir, "runs"), publicHost: "203.0.113.5", listenIP: "127.0.0.1", portFirst: 27200, portLast: 27210, maxLobbies: 2},
		func() []Map { return maps }, func() []CPU { return []CPU{{ID: 0}, {ID: 1}} })
}

func TestValidateAndMatchFile(t *testing.T) {
	m := testManager(t)
	req := CreateRequest{Map: "SCMP_009", Seats: []Seat{{Kind: "human", Name: "O'Neil"}, {Kind: "ai", AI: "rush", Faction: 2, Team: 3}, {Kind: "human", Faction: 5}}}
	mp, err := m.validate(&req)
	if err != nil {
		t.Fatal(err)
	}
	if req.Seats[0].UID != 1001 || req.Seats[2].UID != 1002 || req.Seats[1].Name != "AI: rush" || req.Control != "player" {
		t.Fatalf("seats %+v control %q", req.Seats, req.Control)
	}
	if f := req.Seats[2].Faction; f < 1 || f > 4 {
		t.Fatalf("random faction not resolved: %d", f)
	}
	if !req.Seats[0].Open || !req.Seats[2].Open || req.Seats[1].Open {
		t.Fatalf("seats asked for without a player are open, the AI isn't: %+v", req.Seats)
	}
	// A player's seat isn't open, and a request can't mark one open itself.
	named := CreateRequest{Map: "SCMP_009", Seats: []Seat{{Kind: "human", UID: 77, Open: true}, {Kind: "human"}}}
	if _, err := m.validate(&named); err != nil {
		t.Fatal(err)
	}
	if named.Seats[0].Open || !named.Seats[1].Open || named.Seats[1].UID == 77 {
		t.Fatalf("a player's seat marked open, or the open one took their id: %+v", named.Seats)
	}
	l := &Lobby{ID: "l1", Name: "test", Control: req.Control, Seats: req.Seats, Options: map[string]any{"Victory": "sandbox"}}
	text := matchFile(l, mp.File)
	for _, want := range []string{"MatchLobbyControl = 'player'", "['1001'] = '" + req.Seats[0].token + "'", "ScenarioFile = '/maps/SCMP_009/SCMP_009_scenario.lua'",
		"Victory = 'sandbox'", "PlayerName = 'O\\'Neil'", "AIPersonality = 'rush'", "StartSpot = 3"} {
		if !strings.Contains(text, want) {
			t.Errorf("match file lacks %q:\n%s", want, text)
		}
	}
	for _, bad := range []CreateRequest{
		{Map: "nope", Seats: []Seat{{Kind: "human"}}},
		{Map: "scmp_009", Seats: []Seat{{Kind: "ai"}}},
		{Map: "scmp_009", Seats: make([]Seat, 9)},
		{Map: "scmp_009", Seats: []Seat{{Kind: "human"}}, Options: map[string]any{"ScenarioFile": "/x"}},
		{Map: "scmp_009", Seats: []Seat{{Kind: "human"}}, Options: map[string]any{"bad key": "1"}},
		{Map: "scmp_009", Seats: []Seat{{Kind: "ai", AI: "nobody"}, {Kind: "human"}}},
		{Map: "scmp_009", Seats: []Seat{{Kind: "human", UID: 5}, {Kind: "human", UID: 5}}},
		{Map: "scmp_009", Seats: []Seat{{Kind: "human"}}, Control: "anyone"},
	} {
		b := bad
		if _, err := m.validate(&b); err == nil {
			t.Errorf("accepted %+v", bad)
		}
	}
}

// TestContentPolicy: a lobby's content policy (plan WP17.8) goes into its match file as the server reads it, and a
// lobby without one leaves the server's default.
func TestContentPolicy(t *testing.T) {
	m := testManager(t)
	allowed := []string{"ui-a", "ui-b"}
	req := CreateRequest{Map: "scmp_009", Seats: []Seat{{Kind: "human"}}, Control: "organiser", ContentCheck: "refuse", UIMods: &allowed}
	mp, err := m.validate(&req)
	if err != nil {
		t.Fatal(err)
	}
	text := matchFile(&Lobby{ID: "l1", Control: req.Control, ContentCheck: req.ContentCheck, UIMods: req.UIMods, Seats: req.Seats}, mp.File)
	for _, want := range []string{"MatchContentCheck = 'refuse'", "MatchUiMods = { 'ui-a', 'ui-b' }"} {
		if !strings.Contains(text, want) {
			t.Errorf("match file lacks %q:\n%s", want, text)
		}
	}
	none := []string{}
	if text := matchFile(&Lobby{ID: "l2", Control: "organiser", UIMods: &none, Seats: req.Seats}, mp.File); !strings.Contains(text, "MatchUiMods = {  }") || strings.Contains(text, "MatchContentCheck") {
		t.Errorf("no UI mods allowed, the default check:\n%s", text)
	}
	if text := matchFile(&Lobby{ID: "l3", Control: "organiser", Seats: req.Seats}, mp.File); strings.Contains(text, "MatchUiMods") || strings.Contains(text, "MatchContentCheck") {
		t.Errorf("a lobby without a policy writes one:\n%s", text)
	}
	tooMany := make([]string, maxUIMods+1)
	for i := range tooMany {
		tooMany[i] = "m" + strconv.Itoa(i)
	}
	twice := []string{"ui-a", "ui-a"}
	empty := []string{""}
	for _, bad := range []CreateRequest{
		{Map: "scmp_009", Seats: []Seat{{Kind: "human"}}, ContentCheck: "maybe"},
		{Map: "scmp_009", Seats: []Seat{{Kind: "human"}}, UIMods: &tooMany},
		{Map: "scmp_009", Seats: []Seat{{Kind: "human"}}, UIMods: &twice},
		{Map: "scmp_009", Seats: []Seat{{Kind: "human"}}, UIMods: &empty},
	} {
		b := bad
		if _, err := m.validate(&b); err == nil {
			t.Errorf("accepted content_check %q, ui_mods %v", bad.ContentCheck, bad.UIMods)
		}
	}
}

func TestObservers(t *testing.T) {
	m := testManager(t)
	req := CreateRequest{Map: "scmp_009", Seats: []Seat{{Kind: "human"}}, Observers: []Observer{{Name: "Caster"}, {Referee: true}}}
	mp, err := m.validate(&req)
	if err != nil {
		t.Fatal(err)
	}
	if req.Observers[1].Name != "Observer 2" || req.Observers[0].token == "" || req.Observers[0].token == req.Observers[1].token {
		t.Fatalf("observers %+v", req.Observers)
	}
	l := &Lobby{ID: "l1", Control: "organiser", Seats: req.Seats, Observers: req.Observers, ObserverDelay: 120, DelayFixed: true, Hint: hintFor(1, 20)}
	text := matchFile(l, mp.File)
	for _, want := range []string{"MatchObservers = { '" + req.Observers[0].token + "' }", "MatchReferees = { '" + req.Observers[1].token + "' }",
		"MatchRules = { MinConnectionKBps = 165, ObserverDelaySeconds = 120 }"} {
		if !strings.Contains(text, want) {
			t.Errorf("match file lacks %q:\n%s", want, text)
		}
	}
	// Without a delay in the request the lobby option decides, so the match has no rule for it.
	l.DelayFixed = false
	if strings.Contains(matchFile(l, mp.File), "ObserverDelaySeconds") {
		t.Error("a delay nobody asked for written as a rule")
	}
	if strings.Contains(matchFile(&Lobby{ID: "l2", Control: "player", Seats: req.Seats}, mp.File), "MatchObservers") {
		t.Error("observers written for a lobby without any")
	}
	// A player's game on the pool needs two players in its lobby; an operator's lobby is the operator's to fill.
	if text := matchFile(&Lobby{ID: "l3", Control: "player", Side: "pool", Seats: req.Seats, Hint: hintFor(2, 10)}, mp.File); !strings.Contains(text, "MinPlayers = 2") {
		t.Errorf("a pool game without MinPlayers:\n%s", text)
	}
	if text := matchFile(&Lobby{ID: "l4", Control: "player", Side: "operator", Seats: req.Seats}, mp.File); strings.Contains(text, "MinPlayers") {
		t.Errorf("an operator lobby with MinPlayers:\n%s", text)
	}
	for _, bad := range []CreateRequest{
		{Map: "scmp_009", Seats: []Seat{{Kind: "human"}}, ObserverDelay: new(float64)},
		{Map: "scmp_009", Seats: []Seat{{Kind: "human"}}, Observers: make([]Observer, 33)},
	} {
		b := bad
		if b.ObserverDelay != nil {
			*b.ObserverDelay = -1
		}
		if _, err := m.validate(&b); err == nil {
			t.Errorf("accepted %+v", bad)
		}
	}
}

func TestSpectatorDelay(t *testing.T) {
	exact := 45.0
	live := 0.0
	for _, c := range []struct {
		name    string
		request *float64
		option  any
		delay   float64
		fixed   bool
	}{
		{"nothing says", nil, nil, 600, false},
		{"the option", nil, "300", 300, false},
		{"live by the option", nil, "0", 0, false},
		{"a number", nil, 120.0, 120, false},
		{"not a delay", nil, "soon", 600, false},
		{"not a number", nil, "NaN", 600, false},
		{"below zero", nil, "-5", 600, false},
		{"the request over the option", &exact, "300", 45, true},
		{"live by the request", &live, "300", 0, true},
	} {
		options := map[string]any{}
		if c.option != nil {
			options[spectatorDelayOption] = c.option
		}
		delay, fixed := spectatorDelay(c.request, options)
		if delay != c.delay || fixed != c.fixed {
			t.Errorf("%s: %v, %v", c.name, delay, fixed)
		}
		if want := strconv.FormatFloat(c.delay, 'f', 0, 64); fixed && options[spectatorDelayOption] != want {
			t.Errorf("%s: the lobby's options show %v", c.name, options[spectatorDelayOption])
		}
	}
}

// An organiser changes options in the lobby through the host, whose record of the lobby follows what its server took.
func TestSetOptionsUpdatesTheLobby(t *testing.T) {
	refuse := false
	child := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		body, _ := io.ReadAll(r.Body)
		if r.URL.Path != "/api/v1/ops/set_options" || !strings.Contains(string(body), "ScfaSpectatorDelay=") {
			t.Errorf("the lobby's server got %s %s", r.URL.Path, body)
		}
		if refuse {
			w.WriteHeader(http.StatusBadRequest)
		}
	}))
	defer child.Close()
	port, _ := strconv.Atoi(child.URL[strings.LastIndex(child.URL, ":")+1:])
	m := testManager(t)
	l := &Lobby{ID: "l1", State: "lobby", Options: map[string]any{"Victory": "sandbox"}, ObserverDelay: 600, restPort: port, restToken: "x"}
	m.lobbies["l1"] = l
	a := &api{token: "0123456789abcdef0123", m: m, maps: m.maps, procDir: t.TempDir(), hostName: "h"}
	set := func(options string) {
		r := httptest.NewRequest(http.MethodPost, "/api/v1/lobbies/l1/api/v1/ops/set_options", strings.NewReader(`{"options": "`+options+`"}`))
		a.proxy(httptest.NewRecorder(), r, "l1", "/api/v1/ops/set_options")
	}
	set("ScfaSpectatorDelay=0,Victory=demoralization")
	if l.ObserverDelay != 0 || l.Options["Victory"] != "demoralization" {
		t.Errorf("after the change: %v s, %v", l.ObserverDelay, l.Options)
	}
	refuse = true
	set("ScfaSpectatorDelay=300")
	if l.ObserverDelay != 0 || l.Options[spectatorDelayOption] != "0" {
		t.Errorf("a refused change was taken: %v s, %v", l.ObserverDelay, l.Options)
	}
}

// A player who runs the lobby changes its options in the game's own lobby: the host reads the delay in use from the
// game's status, except where the request fixed it.
func TestWatchFollowsTheGamesSpectatorDelay(t *testing.T) {
	child := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		_, _ = io.WriteString(w, `{"phase": "game", "beat": 7, "observer_delay_seconds": 0, "seats": []}`)
	}))
	defer child.Close()
	port, _ := strconv.Atoi(child.URL[strings.LastIndex(child.URL, ":")+1:])
	m := testManager(t)
	m.client = child.Client()
	for _, c := range []struct {
		fixed bool
		want  float64
	}{{false, 0}, {true, 600}} {
		l := &Lobby{ID: "l1", State: "lobby", ObserverDelay: 600, DelayFixed: c.fixed, restPort: port, restToken: "x", done: make(chan struct{})}
		go m.watch(l)
		for i := 0; i < 100; i++ {
			time.Sleep(50 * time.Millisecond)
			m.mu.Lock()
			beat := l.Beat
			m.mu.Unlock()
			if beat == 7 {
				break
			}
		}
		close(l.done)
		m.mu.Lock()
		if l.Beat != 7 || l.ObserverDelay != c.want {
			t.Errorf("fixed %v: beat %d, %v s behind, want %v", c.fixed, l.Beat, l.ObserverDelay, c.want)
		}
		m.mu.Unlock()
	}
}

func TestSettingsHaveTheSpectatorDelay(t *testing.T) {
	const faf = `{"key": "Victory", "label": "Victory", "default": 1, "values": [{"key": "demoralization", "text": "Assassination"}]}`
	const own = `{"key": "ScfaSpectatorDelay", "label": "Its own", "default": 2, "values": [{"key": "0", "text": "Off"}, {"key": "60", "text": "1 minute"}]}`
	for name, c := range map[string]struct{ global, label, def string }{
		"a server that doesn't describe it": {faf, "Spectator Delay", "600"},
		"a server that does":                {faf + "," + own, "Its own", "60"},
	} {
		s, err := parseSettings([]byte(`{"lobby": {"globalOpts": [` + c.global + `]}}`))
		if err != nil {
			t.Fatal(err)
		}
		n := 0
		for _, o := range s.Options {
			if o.Key != spectatorDelayOption {
				continue
			}
			n++
			known := false
			for _, v := range o.Values {
				known = known || v.Key == o.Default
			}
			if o.Label != c.label || o.Default != c.def || !known {
				t.Errorf("%s: %+v", name, o)
			}
		}
		if n != 1 {
			t.Errorf("%s: %d times in the settings", name, n)
		}
	}
}

func TestAHostSaysItsGameVersionAndRefusesAnother(t *testing.T) {
	s, err := parseSettings([]byte(`{"game_version": 3841, "lobby": {"globalOpts": [{"key": "Victory", "label": "Victory", "default": 1, "values": [{"key": "demoralization", "text": "Assassination"}]}]}}`))
	if err != nil || s.GameVersion != 3841 {
		t.Fatalf("the settings' game version: %d %v", s.GameVersion, err)
	}
	m := testManager(t)
	m.pool = Pool{Enabled: true, Access: "open", CPUs: []int{0, 1}, MaxGames: 2, MaxPlayers: 8, LobbyMinutes: 5}
	m.settings = &settingsSource{base: &s}
	m.settings.version.Store(3841)
	a := &api{token: "0123456789abcdef0123", m: m, maps: m.maps, procDir: t.TempDir(), hostName: "h", settings: m.settings}
	req := httptest.NewRequest(http.MethodGet, "/api/v1/host", nil)
	req.Header.Set("Authorization", "Bearer "+a.token)
	rec := httptest.NewRecorder()
	a.ServeHTTP(rec, req)
	if !strings.Contains(rec.Body.String(), `"game_version":3841`) {
		t.Errorf("the host's answer: %s", rec.Body)
	}
	body := RequestBody{Player: "Ann", Map: "scmp_009", GameVersion: 3840}
	if _, status, err := m.submitRequest(body, "198.51.100.1"); status != http.StatusConflict || !strings.Contains(fmt.Sprint(err), "3841") {
		t.Errorf("players with other game data: %d %v", status, err)
	}
	seats := []Seat{{Seat: 1, Kind: "human", Name: "Ann", UID: 1}}
	if text := matchFile(&Lobby{ID: "l1", Control: "player", Seats: seats, GameVersion: 3841}, "x"); !strings.Contains(text, "GameVersion = 3841") {
		t.Errorf("the match doesn't hold its server to the version:\n%s", text)
	}
	if text := matchFile(&Lobby{ID: "l2", Control: "player", Seats: seats}, "x"); strings.Contains(text, "GameVersion") {
		t.Errorf("a match that asks for no version:\n%s", text)
	}
}

func TestAPIAuthAndRoutes(t *testing.T) {
	m := testManager(t)
	a := &api{token: "0123456789abcdef0123", corsOrigin: "http://localhost:5173", m: m, maps: m.maps, procDir: t.TempDir(), hostName: "h"}
	do := func(method, path, token, origin string) *httptest.ResponseRecorder {
		r := httptest.NewRequest(method, path, nil)
		if token != "" {
			r.Header.Set("Authorization", "Bearer "+token)
		}
		if origin != "" {
			r.Header.Set("Origin", origin)
		}
		w := httptest.NewRecorder()
		a.ServeHTTP(w, r)
		return w
	}
	if w := do("GET", "/api/v1/host", "", ""); w.Code != http.StatusUnauthorized {
		t.Fatalf("no token: %d", w.Code)
	}
	if w := do("GET", "/api/v1/host", "0123456789abcdef0124", ""); w.Code != http.StatusUnauthorized {
		t.Fatalf("wrong token: %d", w.Code)
	}
	if w := do("OPTIONS", "/api/v1/lobbies", "", "http://localhost:5173"); w.Code != http.StatusNoContent || w.Header().Get("Access-Control-Allow-Origin") != "http://localhost:5173" {
		t.Fatalf("preflight: %d %v", w.Code, w.Header())
	}
	if w := do("GET", "/api/v1/host", "0123456789abcdef0123", "http://evil.example"); w.Header().Get("Access-Control-Allow-Origin") != "" {
		t.Fatal("CORS for another origin")
	}
	w := do("GET", "/api/v1/host", "0123456789abcdef0123", "")
	var host struct {
		OK   bool `json:"ok"`
		Host struct {
			CPUs    []CPU    `json:"cpus"`
			AI      []string `json:"ai"`
			Lobbies int      `json:"lobbies"`
		} `json:"host"`
	}
	if err := json.Unmarshal(w.Body.Bytes(), &host); err != nil || !host.OK || len(host.Host.CPUs) != 2 || len(host.Host.AI) == 0 || host.Host.Lobbies != 0 {
		t.Fatalf("host: %s", w.Body)
	}
	if w := do("GET", "/api/v1/maps", "0123456789abcdef0123", ""); !strings.Contains(w.Body.String(), `"players":8`) {
		t.Fatalf("maps: %s", w.Body)
	}
	if w := do("GET", "/api/v1/hint?players=8&km=20", "0123456789abcdef0123", ""); !strings.Contains(w.Body.String(), `"suggested_cores":1`) {
		t.Fatalf("hint: %s", w.Body)
	}
	if w := do("GET", "/api/v1/lobbies/l9/api/v1/status", "0123456789abcdef0123", ""); w.Code != http.StatusNotFound {
		t.Fatalf("proxy to no lobby: %d", w.Code)
	}
}

func TestSeatsKeepTheirStartSpots(t *testing.T) {
	m := testManager(t)
	req := CreateRequest{Map: "scmp_009", Seats: []Seat{{Kind: "human", Seat: 5}, {Kind: "human"}, {Kind: "ai", Seat: 2}}}
	if _, err := m.validate(&req); err != nil {
		t.Fatal(err)
	}
	if req.Seats[0].Seat != 5 || req.Seats[1].Seat != 1 || req.Seats[2].Seat != 2 {
		t.Fatalf("spots %d %d %d", req.Seats[0].Seat, req.Seats[1].Seat, req.Seats[2].Seat)
	}
	for _, bad := range [][]Seat{{{Kind: "human", Seat: 9}}, {{Kind: "human", Seat: 2}, {Kind: "ai", Seat: 2}}} {
		r := CreateRequest{Map: "scmp_009", Seats: bad}
		if _, err := m.validate(&r); err == nil {
			t.Errorf("accepted %+v", bad)
		}
	}
}

func TestCORSOriginList(t *testing.T) {
	m := testManager(t)
	a := &api{token: "0123456789abcdef0123", corsOrigin: "http://localhost:5173, http://127.0.0.1:5173", m: m, maps: m.maps, procDir: t.TempDir(), hostName: "h"}
	for origin, want := range map[string]string{
		"http://localhost:5173": "http://localhost:5173",
		"http://127.0.0.1:5173": "http://127.0.0.1:5173",
		"http://evil.example":   "",
	} {
		r := httptest.NewRequest("OPTIONS", "/api/v1/lobbies", nil)
		r.Header.Set("Origin", origin)
		w := httptest.NewRecorder()
		a.ServeHTTP(w, r)
		if got := w.Header().Get("Access-Control-Allow-Origin"); got != want {
			t.Errorf("origin %s: allowed %q, want %q", origin, got, want)
		}
	}
}

// Beats go on in a pause and the sim's ticks don't: the lobby carries the tick its server reports, and no tick at all
// for a server that reports none.
func TestWatchTakesTheGamesTick(t *testing.T) {
	for _, c := range []struct {
		status string
		want   int
	}{{`{"phase": "game", "beat": 7, "tick": 5}`, 5}, {`{"phase": "game", "beat": 7}`, 0}} {
		child := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
			_, _ = io.WriteString(w, c.status)
		}))
		port, _ := strconv.Atoi(child.URL[strings.LastIndex(child.URL, ":")+1:])
		m := testManager(t)
		m.client = child.Client()
		l := &Lobby{ID: "l1", State: "lobby", restPort: port, restToken: "x", done: make(chan struct{})}
		go m.watch(l)
		for i := 0; i < 100; i++ {
			time.Sleep(50 * time.Millisecond)
			m.mu.Lock()
			beat := l.Beat
			m.mu.Unlock()
			if beat == 7 {
				break
			}
		}
		close(l.done)
		child.Close()
		m.mu.Lock()
		for name, v := range map[string]any{"lobby": l, "claim": claimLobbyOf(l)} {
			var out map[string]any
			b, _ := json.Marshal(v)
			_ = json.Unmarshal(b, &out)
			if tick, has := out["tick"]; has != (c.want != 0) || has && tick != float64(c.want) || out["beat"] != float64(7) {
				t.Errorf("%s from %s: beat %v, tick %v", name, c.status, out["beat"], out["tick"])
			}
		}
		m.mu.Unlock()
	}
}
