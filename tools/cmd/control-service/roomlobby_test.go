package main

import (
	"context"
	"crypto/ed25519"
	"fmt"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"faf-main/tools/opsig"
)

// lobbyEnv is a plane with a host for lobbies and, unless late, one for games, and a master with a room for a lobby.
type lobbyEnv struct {
	*env
	fm          *fakeMaster
	lobby, game *fakeHost
}

func newLobbyEnv(t *testing.T) *lobbyEnv {
	t.Helper()
	priv, pemBytes, err := opsig.Generate()
	if err != nil {
		t.Fatal(err)
	}
	l := &lobbyEnv{lobby: newFakeHost(t, 10), game: newFakeHost(t, 20)}
	l.fm = &fakeMaster{t: t, pub: priv.Public().(ed25519.PublicKey), reports: map[string]map[string]any{}, nonces: map[string]bool{},
		state: "open", launches: []Launch{{Room: "room1", Region: "eu", Map: "scmp_009", Lobby: true, GameVersion: 3841,
			Seats: []seatIn{{UID: uidPlayerA, Name: "PlayerA"}, {Kind: "human"}, {Kind: "human"}}}}}
	l.fm.srv = httptest.NewServer(l.fm)
	t.Cleanup(l.fm.srv.Close)
	for _, h := range []*fakeHost{l.lobby, l.game} {
		h.poolEnabled, h.autoLobby, h.gameVersion = true, true, 3841
	}
	every, ask, wait, lost, say := lobbyEvery, askEvery, gameWait, lobbyLost, lobbySay
	lobbyEvery, askEvery, lobbyLost, lobbySay = 10*time.Millisecond, 10*time.Millisecond, 300*time.Millisecond, 50*time.Millisecond
	l.env = newEnv(t, map[string]*fakeHost{"eu-lobby": l.lobby, "eu-game": l.game}, envOpts{store: testStore(t), files: map[string]string{"op.key": string(pemBytes)},
		extraYAML: "master:\n  url: " + l.fm.srv.URL + "\n  name: plane1\n  key_file: op.key\n  heartbeat_seconds: 0.05\n  lobbies: true\n  lobby_hosts: [eu-lobby]\n"})
	t.Cleanup(func() { // the lobbies' keepers stop first
		l.fm.srv.Close()
		l.s.master.idle(t)
		lobbyEvery, askEvery, gameWait, lobbyLost, lobbySay = every, ask, wait, lost, say
	})
	eventually(t, "the hosts polled", func() bool {
		a, b := hostNamed(l.env, "eu-lobby"), hostNamed(l.env, "eu-game")
		return a != nil && b != nil && a["reachable"] == true && b["reachable"] == true
	})
	return l
}

// idle cancels what looks after lobbies and waits until nothing does.
func (m *masterLink) idle(t *testing.T) {
	m.mu.Lock()
	if m.stop != nil {
		m.stop()
	}
	m.mu.Unlock()
	eventually(t, "no lobby looked after", func() bool {
		m.mu.Lock()
		defer m.mu.Unlock()
		return len(m.kept) == 0 && len(m.inFlight) == 0
	})
}

// up starts the plane and waits until the master has the room's lobby; it answers the lobby's id.
func (l *lobbyEnv) up() string {
	l.t.Helper()
	if err := l.s.startPlane(l.s.cfg.Load()); err != nil {
		l.t.Fatal(err)
	}
	eventually(l.t, "the room's lobby reported", func() bool { return l.saidOf("room1 lobby") > 0 })
	l.lobby.mu.Lock()
	defer l.lobby.mu.Unlock()
	return l.lobby.requests[0]["lobby"].(map[string]any)["id"].(string)
}

func (l *lobbyEnv) saidOf(what string) int {
	l.fm.mu.Lock()
	defer l.fm.mu.Unlock()
	n := 0
	for _, s := range l.fm.said {
		if s == what {
			n++
		}
	}
	return n
}

func (l *lobbyEnv) report() map[string]any {
	l.fm.mu.Lock()
	defer l.fm.mu.Unlock()
	return l.fm.reports["room1"]
}

func (l *lobbyEnv) launches(id, state string, launch int, inside bool) {
	l.lobby.setStatus(id, map[string]any{"ok": true, "phase": "lobby", "handoff": map[string]any{"state": state, "launch": launch},
		"seats": []any{map[string]any{"uid": uidPlayerA, "joined": inside, "gone": false}}})
}

func opsOf(h *fakeHost, op string) []string {
	h.mu.Lock()
	defer h.mu.Unlock()
	out := []string{}
	for _, o := range h.ops {
		if strings.HasPrefix(o, op+" ") {
			out = append(out, o)
		}
	}
	return out
}

func requestStates(h *fakeHost) string {
	h.mu.Lock()
	defer h.mu.Unlock()
	out := []string{}
	for _, r := range h.requests {
		out = append(out, fmt.Sprint(r["state"]))
	}
	return strings.Join(out, " ")
}

func TestARoomsLobbyHandsItsPlayersOver(t *testing.T) {
	l := newLobbyEnv(t)
	id := l.up()
	// The lobby is on the host for lobbies, with a line for each seat, open ones too.
	l.fm.mu.Lock()
	var beat RegionCapacity
	if n := len(l.fm.beats); n > 0 {
		beat = l.fm.beats[n-1].Regions[0]
	}
	l.fm.mu.Unlock()
	if beat.Hosts != 1 || len(beat.GameVersions) != 1 || !beat.GameVersions[0].Lobbies || beat.GameVersions[0].Hosts != 1 {
		t.Fatalf("heartbeat: %+v", beat)
	}
	l.lobby.mu.Lock()
	asked := l.lobby.requests[0]
	l.lobby.mu.Unlock()
	if asked["lobby_only"] != true || len(asked["seats"].([]any)) != 3 || requestStates(l.game) != "" {
		t.Fatalf("asked for: %v; games: %s", asked, requestStates(l.game))
	}
	l.lobby.addLobby(map[string]any{"id": id, "state": "lobby"})
	l.launches(id, "none", 0, true)

	// A launch that is called off takes its game back; the next one is served.
	l.game.mu.Lock()
	l.game.autoLobby = false // its server is still starting
	l.game.mu.Unlock()
	l.launches(id, "waiting", 1, true)
	eventually(t, "a game asked for", func() bool { return requestStates(l.game) == "queued" })
	l.launches(id, "none", 1, true)
	eventually(t, "the game taken back", func() bool { return requestStates(l.game) == "cancelled" })
	l.game.mu.Lock()
	l.game.autoLobby = true
	l.game.mu.Unlock()
	l.launches(id, "waiting", 2, true)
	eventually(t, "the players handed over", func() bool { return l.report()["state"] == "handed" })
	l.game.mu.Lock()
	req := l.game.requests[1]
	l.game.mu.Unlock()
	if req["launch"] != "MatchSeed = 7" || req["map"] != nil || req["seats"] != nil || req["game_version"] != 3841.0 {
		t.Fatalf("the game's request: %v", req)
	}
	ops := strings.Join(opsOf(l.lobby, "handoff"), "\n")
	if !strings.Contains(ops, `"address":"203.0.113.5:27200"`) || !strings.Contains(ops, `"count":2`) || !strings.Contains(ops, `"token":"t1"`) ||
		!strings.Contains(ops, `"uid":10`) || !strings.Contains(ops, `"uid":1001`) || strings.Contains(ops, `"count":1`) {
		t.Fatalf("handed over with: %s", ops)
	}
	rep := l.report()
	if join, _ := rep["join"].(map[string]any); rep["host"] != "eu-game" || len(join) != 2 {
		t.Fatalf("report: %v", rep)
	}
	eventually(t, "the record gone", func() bool {
		_, kept, _ := l.store.Get(context.Background(), launchKey("room1"))
		return !kept
	})
	if states := requestStates(l.game); states != "cancelled lobby" {
		t.Fatalf("the players' game: %s", states)
	}
}

func TestARoomsLobbyWithoutAGameServer(t *testing.T) {
	l := newLobbyEnv(t)
	gameWait = 100 * time.Millisecond
	l.game.mu.Lock()
	l.game.poolEnabled = false
	l.game.mu.Unlock()
	id := l.up()
	l.lobby.addLobby(map[string]any{"id": id, "state": "lobby"})
	l.launches(id, "waiting", 1, true)
	eventually(t, "the lobby told", func() bool { return len(opsOf(l.lobby, "handoff_failed")) > 0 })
	if op := opsOf(l.lobby, "handoff_failed")[0]; !strings.Contains(op, "no game server: ") || !strings.Contains(op, `"count":1`) {
		t.Fatalf("told: %s", op)
	}
	l.launches(id, "none", 1, true)
	// The lobby ends by itself: the master hears why.
	l.lobby.mu.Lock()
	l.lobby.requests[0]["state"], l.lobby.requests[0]["reason"] = "ended", "every player left"
	l.lobby.mu.Unlock()
	eventually(t, "the end reported", func() bool { return l.report()["state"] == "ended" })
	if why := fmt.Sprint(l.report()["error"]); !strings.Contains(why, "every player left") {
		t.Fatalf("why: %s", why)
	}
}

func TestAnEmptyLobbyOfAClosedRoomIsStopped(t *testing.T) {
	l := newLobbyEnv(t)
	id := l.up()
	l.lobby.addLobby(map[string]any{"id": id, "state": "lobby"})
	l.launches(id, "none", 0, true)
	l.fm.mu.Lock()
	l.fm.state = "closed"
	l.fm.mu.Unlock()
	before := l.saidOf("room1 lobby")
	eventually(t, "said again twice", func() bool { return l.saidOf("room1 lobby") > before+2 })
	if s := requestStates(l.lobby); s != "lobby" {
		t.Fatalf("stopped with a player in it: %s", s)
	}
	l.launches(id, "none", 0, false)
	eventually(t, "the lobby stopped", func() bool { return requestStates(l.lobby) == "cancelled" })
	eventually(t, "the end reported", func() bool { return l.saidOf("room1 ended") == 1 })
}

// A start of the service goes on with the lobbies it kept, and one whose players were already sent tells the master.
func TestARoomsLobbyOutlivesTheService(t *testing.T) {
	l := newLobbyEnv(t)
	id := l.up()
	l.lobby.addLobby(map[string]any{"id": id, "state": "lobby"})
	l.launches(id, "none", 0, true)
	l.s.master.idle(t)
	l.launches(id, "waiting", 1, true)
	time.Sleep(50 * time.Millisecond)
	if requestStates(l.game) != "" {
		t.Fatal("a stopped service asked for a game")
	}
	// Its lobby refuses the hand-over at first: it is tried again, with the same game.
	l.lobby.mu.Lock()
	l.lobby.refuseOps = true
	l.lobby.mu.Unlock()
	if err := l.s.startPlane(l.s.cfg.Load()); err != nil {
		t.Fatal(err)
	}
	eventually(t, "tried", func() bool { return len(opsOf(l.lobby, "handoff")) > 2 })
	if l.saidOf("room1 handed") != 0 {
		t.Fatal("handed although the lobby refused")
	}
	l.lobby.mu.Lock()
	l.lobby.refuseOps = false
	l.lobby.mu.Unlock()
	eventually(t, "the players handed over", func() bool { return l.saidOf("room1 handed") == 1 })
	if states := requestStates(l.game); states != "lobby" {
		t.Fatalf("games: %s", states)
	}
	if n := l.saidOf("room1 ended"); n != 0 || requestStates(l.lobby) != "lobby" {
		t.Fatalf("ended %d times, lobbies %s", n, requestStates(l.lobby))
	}
}

// The lobby sent its players off, and the answer that said so never came: their game stays, whether the lobby still
// stands or is over already.
func TestAHandOverWhoseAnswerWasLost(t *testing.T) {
	for _, ended := range []bool{false, true} {
		t.Run(fmt.Sprintf("ended=%v", ended), func(t *testing.T) {
			l := newLobbyEnv(t)
			id := l.up()
			l.lobby.addLobby(map[string]any{"id": id, "state": "lobby"})
			l.lobby.mu.Lock()
			l.lobby.refuseOps = true
			l.lobby.mu.Unlock()
			l.launches(id, "waiting", 1, true)
			eventually(t, "places given", func() bool { return len(opsOf(l.lobby, "handoff")) > 0 })
			if ended {
				l.lobby.mu.Lock()
				l.lobby.requests[0]["state"], l.lobby.requests[0]["reason"] = "ended", "handed over"
				l.lobby.mu.Unlock()
			} else {
				l.launches(id, "sent", 1, true)
			}
			eventually(t, "the players handed over", func() bool { return l.report()["state"] == "handed" })
			if states := requestStates(l.game); states != "lobby" || l.saidOf("room1 ended") != 0 {
				t.Fatalf("the players' game: %s, ended %d times", states, l.saidOf("room1 ended"))
			}
		})
	}
}

// Some places were given when the launch came to nothing, and then the lobby ended: nobody was sent to a game, so the
// room is over and no game server is left running.
func TestALobbyThatEndsAfterItsLaunchFailed(t *testing.T) {
	for _, gameOver := range []bool{false, true} {
		t.Run(fmt.Sprintf("gameOver=%v", gameOver), func(t *testing.T) {
			l := newLobbyEnv(t)
			id := l.up()
			l.lobby.addLobby(map[string]any{"id": id, "state": "lobby"})
			l.lobby.mu.Lock()
			l.lobby.refuseOps = true
			l.lobby.mu.Unlock()
			l.launches(id, "waiting", 1, true)
			eventually(t, "places given", func() bool { return len(opsOf(l.lobby, "handoff")) > 0 })
			if gameOver {
				l.game.mu.Lock()
				l.game.requests[0]["state"], l.game.requests[0]["reason"] = "ended", "no player came"
				l.game.mu.Unlock()
				eventually(t, "the lobby told", func() bool { return len(opsOf(l.lobby, "handoff_failed")) > 0 })
			}
			l.lobby.mu.Lock()
			l.lobby.requests[0]["state"], l.lobby.requests[0]["reason"] = "ended", "every player left"
			l.lobby.mu.Unlock()
			eventually(t, "the room over", func() bool { return l.report()["state"] == "ended" })
			if states := requestStates(l.game); l.saidOf("room1 handed") != 0 || states == "lobby" {
				t.Fatalf("handed %d times, games: %s", l.saidOf("room1 handed"), states)
			}
		})
	}
}

// The master hears at once when a launch starts to wait and when it is off: the room takes nobody meanwhile.
func TestTheMasterHearsThatTheGameIsStarting(t *testing.T) {
	l := newLobbyEnv(t)
	l.game.mu.Lock()
	l.game.autoLobby = false
	l.game.mu.Unlock()
	id := l.up()
	l.lobby.addLobby(map[string]any{"id": id, "state": "lobby"})
	l.launches(id, "waiting", 1, true)
	eventually(t, "starting", func() bool { return l.report()["starting"] == true })
	l.launches(id, "none", 1, true)
	eventually(t, "open again", func() bool { return l.report()["starting"] == false })
}

func TestPlaceOf(t *testing.T) {
	address, token := placeOf("/connectserver [2001:db8::1]:27200 /servertoken ab12 /serveruid 10")
	if address != "[2001:db8::1]:27200" || token != "ab12" {
		t.Fatalf("%q %q", address, token)
	}
	if a, b := placeOf("/connectserver"); a != "" || b != "" {
		t.Fatalf("%q %q", a, b)
	}
}
