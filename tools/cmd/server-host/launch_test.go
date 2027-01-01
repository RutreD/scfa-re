package main

import (
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"runtime"
	"slices"
	"strconv"
	"strings"
	"testing"
)

// As a lobby's server writes it (src/server/ServerMain.cpp, --lobby-only).
const testLaunch = `MatchSeed = 12345
MatchConfig = {['GameMods']={},['GameOptions']={['AllowObservers']=true,['RestrictedCategories']={[1]='T3',},['ScenarioFile']='/maps/SCMP_009/scmp_009_scenario.lua',['TeamLock']='locked',['UnitCap']='1500',['Victory']='sandbox',},['Observers']={},['PlayerOptions']={[1]={['AIPersonality']='adaptive',['Faction']=1,['Human']=false,['PlayerName']='AI One',['StartSpot']=1,['Team']=2,},[3]={['Civilian']=false,['DIV']='',['Faction']=3,['Human']=true,['MEAN']=1500.5,['OwnerID']='1001',['PlayerName']='Bo\'s "x" \\ ]]--\n',['StartSpot']=3,['Team']=4,},[4]={['Faction']=4,['Human']=true,['OwnerID']='77',['PlayerName']='Йо',['StartSpot']=4,['Team']=5,},},}
`

func TestLaunchIsReadAsPlainValuesOnly(t *testing.T) {
	config, err := readLaunch(testLaunch)
	if err != nil {
		t.Fatal(err)
	}
	mapID, seats, options, err := launchGame(config)
	if err != nil || mapID != "scmp_009" {
		t.Fatalf("map %q, %v", mapID, err)
	}
	if len(seats) != 3 || seats[0].Kind != "human" || seats[0].UID != 1001 || seats[0].Seat != 3 || seats[0].Name != "Bo's \"x\" \\ ]]--\n" ||
		seats[1].UID != 77 || seats[1].Name != "Йо" || seats[2].Kind != "ai" || seats[2].Seat != 1 {
		t.Fatalf("seats %+v", seats)
	}
	// What the records can't hold is left out of them; the server gets the launch itself.
	if options["Victory"] != "sandbox" || options["AllowObservers"] != true || options["RestrictedCategories"] != nil ||
		options["ScenarioFile"] != nil || options["TeamLock"] != nil {
		t.Fatalf("options %+v", options)
	}

	deep := "MatchSeed = 1\nMatchConfig = " + strings.Repeat("{['a']=", 40) + "1" + strings.Repeat("}", 40)
	for name, bad := range map[string]string{
		"a call":             "MatchSeed = 1\nMatchConfig = os.execute('x')",
		"a call in a table":  "MatchSeed = 1\nMatchConfig = {['a']=f(),}",
		"a call after it":    testLaunch + "os.execute('x')",
		"another name":       testLaunch + "MatchTokens = {}",
		"a name twice":       testLaunch + "MatchSeed = 2",
		"a function":         "MatchSeed = 1\nMatchConfig = {['a']=function() end,}",
		"a comment":          testLaunch + "-- x",
		"a long string":      "MatchSeed = 1\nMatchConfig = {['a']=[[x]],}",
		"joined strings":     "MatchSeed = 1\nMatchConfig = {['a']='x'..y,}",
		"an open string":     "MatchSeed = 1\nMatchConfig = {['a']='x",
		"an escape too big":  `MatchSeed = 1` + "\n" + `MatchConfig = {['a']='\999',}`,
		"an open table":      "MatchSeed = 1\nMatchConfig = {['a']=1,",
		"no seed":            "MatchConfig = {}",
		"no configuration":   "MatchSeed = 1",
		"nothing":            "",
		"tables too deep":    deep,
		"more than is taken": testLaunch + strings.Repeat(" ", maxLaunch),
	} {
		if _, err := readLaunch(bad); err == nil {
			t.Errorf("taken: %s", name)
		}
	}
	for name, change := range map[string][2]string{
		"no map":            {"['ScenarioFile']='/maps/SCMP_009/scmp_009_scenario.lua',", ""},
		"a map outside":     {"/maps/SCMP_009/", "/maps/SCMP_009/../../"},
		"a player with 0":   {"['OwnerID']='77'", "['OwnerID']='0'"},
		"a player without":  {"['OwnerID']='77',", ""},
		"a player's number": {"[4]={", "[5]=7,[4]={"},
	} {
		config, err := readLaunch(strings.Replace(testLaunch, change[0], change[1], 1))
		if err != nil {
			t.Fatalf("%s: %v", name, err)
		}
		if _, _, _, err := launchGame(config); err == nil {
			t.Errorf("taken: %s", name)
		}
	}
}

// A lobby alone takes one core, whatever its seats, its map and the pool's games take.
func TestALobbyAloneIsSmall(t *testing.T) {
	req := CreateRequest{Seats: make([]Seat, 8), Cores: 4}
	for _, alone := range []bool{false, true} {
		req.LobbyOnly = alone
		n, err := needOf(&req, LobbyMap{KM: 40}, "pool")
		q := QueueItem{Side: "pool", Seats: 8, Map: LobbyMap{KM: 40}, req: req}
		if want := map[bool]int{false: 4, true: 1}[alone]; err != nil || n.cores != want || q.need().cores != want {
			t.Errorf("alone %v: %d and %d cores, %v", alone, n.cores, q.need().cores, err)
		}
		if est := estimateOf(&req, 40); alone != (est == estimateFor(1, 5)) {
			t.Errorf("alone %v: estimate %+v", alone, est)
		}
	}
}

func TestALobbyAloneAndTheServerOfItsLaunch(t *testing.T) {
	if runtime.GOOS != "linux" {
		t.Skip("a lobby's server is pinned to its CPUs, which needs Linux")
	}
	m := testManager(t)
	m.cfg.serverBin = os.Args[0]
	m.cpus = func() []CPU {
		return []CPU{{ID: 0, Core: 0, Lobbies: []string{}}, {ID: 1, Core: 1, Lobbies: []string{}}}
	}
	m.nodes = func() []Node { return []Node{{ID: 0, CPUs: []int{0, 1}}} }
	t.Setenv("SERVER_HOST_FAKE_SERVER", "1")
	defer m.stopAll()
	if _, err := m.updatePool(PoolUpdate{Enabled: boolp(true), CPUs: &[]int{0, 1}, MaxGames: intp(3), Cores: intp(1)}); err != nil {
		t.Fatal(err)
	}
	m.pool.Options = map[string]any{"Share": "ShareUntilDeath"}
	started := func(v *RequestView, status int, err error) *Lobby {
		t.Helper()
		if err != nil || status != http.StatusOK || v.Lobby == nil {
			t.Fatalf("%+v, %d, %v", v, status, err)
		}
		return m.lobbies[v.Lobby.ID]
	}

	lobby := started(m.submitRequest(RequestBody{Player: "Ann", Map: "scmp_009", LobbyOnly: true}, "198.51.100.1"))
	if !lobby.LobbyOnly || !slices.Contains(lobby.args, "--lobby-only") || !slices.Contains(lobby.args, "--lobby-seconds") || len(lobby.CPUs) != 1 {
		t.Fatalf("lobby %+v, args %v", lobby, lobby.args)
	}
	if _, err := m.launchOf(lobby.ID); err == nil {
		t.Fatal("a launch before there was one")
	}
	if err := os.WriteFile(filepath.Join(lobby.outDir, launchFile), []byte(testLaunch), 0o600); err != nil {
		t.Fatal(err)
	}
	launch, err := m.launchOf(lobby.ID)
	if err != nil || launch != testLaunch {
		t.Fatalf("launch %q, %v", launch, err)
	}

	// The same player's game, beside the lobby it comes from.
	view, status, err := m.submitRequest(RequestBody{Player: "Ann", Launch: launch}, "198.51.100.1")
	game := started(view, status, err)
	if game.LobbyOnly || slices.Contains(game.args, "--lobby-only") || slices.Contains(game.args, "--lobby-seconds") || len(game.CPUs) != 1 {
		t.Fatalf("game %+v, args %v", game, game.args)
	}
	uids := []int{}
	for _, s := range view.Lobby.Seats {
		if s.Kind == "human" && s.Join != "" && !s.Open {
			uids = append(uids, s.UID)
		}
	}
	if !slices.Equal(uids, []int{1001, 77}) {
		t.Fatalf("join lines of %v", uids)
	}
	text, err := os.ReadFile(filepath.Join(game.Dir, "match.lua"))
	if err != nil {
		t.Fatal(err)
	}
	if s := string(text); !strings.HasSuffix(s, " }\n"+testLaunch) || strings.Count(s, "MatchSeed") != 1 || strings.Count(s, "MatchConfig") != 1 ||
		!strings.Contains(s, "['77'] = ") || strings.Contains(s, "MinPlayers") {
		t.Fatalf("match file:\n%s", s)
	}
	if _, err := m.launchOf(game.ID); err == nil {
		t.Fatal("a game's own launch was given")
	}

	for name, bad := range map[string]RequestBody{
		"not a launch":  {Player: "Cy", Launch: "os.exit()"},
		"a map as well": {Player: "Cy", Launch: testLaunch, Map: "scmp_009"},
		"a lobby again": {Player: "Cy", Launch: testLaunch, LobbyOnly: true},
	} {
		if _, status, err := m.submitRequest(bad, "198.51.100.9"); err == nil || status != http.StatusBadRequest {
			t.Errorf("%s: %d, %v", name, status, err)
		}
	}
}

// Whoever asked for a lobby alone hears from its request why it ended, as its server wrote it down.
func TestALobbysRequestSaysWhyItEnded(t *testing.T) {
	m := testManager(t)
	for _, why := range []string{"handed over", "every player left"} {
		dir := t.TempDir()
		text := `{"name": "Ann's", "ended": false, "stoppedBy": "` + why + `", "error": "", "players": []}`
		if err := os.WriteFile(filepath.Join(dir, "result.json"), []byte(text), 0o600); err != nil {
			t.Fatal(err)
		}
		id := "r-" + strconv.Itoa(len(why))
		r := &PlayerRequest{ID: id, state: "started"}
		m.requests[id] = r
		m.requestEnded(&Lobby{Request: &id, State: "ended", LobbyOnly: true, outDir: dir})
		if r.reason != why {
			t.Errorf("ended with %q, want %q", r.reason, why)
		}
		r = &PlayerRequest{ID: id, state: "started"}
		m.requests[id] = r
		m.requestEnded(&Lobby{Request: &id, State: "ended", outDir: dir})
		if r.reason != "" {
			t.Errorf("a game's request ended with %q", r.reason)
		}
	}
	if why := stoppedBy(t.TempDir()); why != "" {
		t.Errorf("without a result: %q", why)
	}
}

// The control service asks for many rooms from one address: with the host's token a lobby alone or a launch isn't
// counted, and everything else is, whoever asks.
func TestTheServicesRoomsArentCountedByAddress(t *testing.T) {
	m := testManager(t)
	a := &api{m: m, token: "0123456789abcdef0123"}
	refused := func(body, token string) int {
		n := 0
		for range requestsPerMinute + 4 {
			r := httptest.NewRequest(http.MethodPost, "/api/v1/public/requests", strings.NewReader(body))
			r.Header.Set("Authorization", "Bearer "+token)
			w := httptest.NewRecorder()
			a.ServeHTTP(w, r)
			if w.Code == http.StatusTooManyRequests {
				n++
			}
		}
		clear(m.rate)
		return n
	}
	lobby := `{"player": "Ann", "map": "scmp_009", "lobby_only": true}`
	if n := refused(lobby, a.token); n != 0 {
		t.Errorf("%d of the service's lobbies refused", n)
	}
	if n := refused(`{"player": "Ann", "launch": "x"}`, a.token); n != 0 {
		t.Errorf("%d of the service's launches refused", n)
	}
	if n := refused(lobby, "another-token-0123456"); n != 4 {
		t.Errorf("%d lobbies without the token refused, want 4", n)
	}
	if n := refused(`{"player": "Ann", "map": "scmp_009"}`, a.token); n != 4 {
		t.Errorf("%d other requests refused, want 4", n)
	}
}
