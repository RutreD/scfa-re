package handoff

import (
	"encoding/json"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	"faf-main/tools/gpgnet"
)

const wait = 5 * time.Second

// seatLog is what one player's seat got from the lobby.
type seatLog struct {
	mu     sync.Mutex
	game   []gpgnet.Message
	sent   []gpgnet.Message
	events []string
}

func (s *seatLog) player(id int, login string) Player {
	return Player{ID: id, Login: login,
		Game:  func(m gpgnet.Message) { s.mu.Lock(); s.game = append(s.game, m); s.mu.Unlock() },
		Sent:  func(m gpgnet.Message, _ error) { s.mu.Lock(); s.sent = append(s.sent, m); s.mu.Unlock() },
		Event: func(text string) { s.mu.Lock(); s.events = append(s.events, text); s.mu.Unlock() },
	}
}

func (s *seatLog) games() []gpgnet.Message {
	s.mu.Lock()
	defer s.mu.Unlock()
	return append([]gpgnet.Message(nil), s.game...)
}

func (s *seatLog) eventsText() string {
	s.mu.Lock()
	defer s.mu.Unlock()
	return strings.Join(s.events, "\n")
}

func newLobby(t *testing.T, opts LobbyOptions) *Lobby {
	t.Helper()
	l, err := NewLobby(opts)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(l.Close)
	return l
}

func signedIn(t *testing.T, l *Lobby, p Player) *FakeEngine {
	t.Helper()
	tokens, err := l.AddPlayer(p)
	if err != nil {
		t.Fatal(err)
	}
	e := NewFakeEngine(tokens())
	if err := e.SignIn(l.WebSocketURL()); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(e.Close)
	return e
}

func number(v any) int {
	n, _ := v.(json.Number).Int64()
	return int(n)
}

func args(m map[string]any) []any {
	a, _ := m["args"].([]any)
	return a
}

// session, auth, welcome: the game signs in as the seat's player, by the token the seat handed over; the lobby's
// lists follow.
func TestLobbySignIn(t *testing.T) {
	l := newLobby(t, LobbyOptions{})
	var log seatLog
	e := signedIn(t, l, log.player(7, "Seven"))
	if e.ID != 7 || e.Login != "Seven" {
		t.Fatalf("welcome me = %d %q", e.ID, e.Login)
	}
	if !l.SignedIn(7) {
		t.Fatal("not signed in")
	}
	if _, err := e.Next(wait, func(m map[string]any) bool { return m["command"] == "player_info" }); err != nil {
		t.Fatal(err)
	}
	list, err := e.Next(wait, func(m map[string]any) bool { return m["command"] == "game_info" })
	if err != nil {
		t.Fatal(err)
	}
	if games, ok := list["games"].([]any); !ok || len(games) != 0 {
		t.Fatalf("game list %v", list)
	}
	if err := e.Send(map[string]any{"command": "matchmaker_info"}); err != nil {
		t.Fatal(err)
	}
	if _, err := e.Next(wait, func(m map[string]any) bool { return m["command"] == "matchmaker_info" }); err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(log.eventsText(), "signed in as Seven") {
		t.Fatalf("events %q", log.eventsText())
	}

	stranger := NewFakeEngine("a token this lobby never issued")
	defer stranger.Close()
	if err := stranger.SignIn(l.WebSocketURL()); err == nil || !strings.Contains(err.Error(), "refused") {
		t.Fatalf("an unknown token signed in: %v", err)
	}
}

// Each token of a player's source signs in as that player, the old connection is signed out (FAF keeps one per
// account).
func TestLobbyFreshTokenSignsInAgain(t *testing.T) {
	l := newLobby(t, LobbyOptions{})
	var log seatLog
	tokens, err := l.AddPlayer(log.player(3, "Three"))
	if err != nil {
		t.Fatal(err)
	}
	first, second := tokens(), tokens()
	if first == second {
		t.Fatal("the token source gave the same token twice")
	}
	a := NewFakeEngine(first)
	defer a.Close()
	if err := a.SignIn(l.WebSocketURL()); err != nil {
		t.Fatal(err)
	}
	b := NewFakeEngine(second)
	defer b.Close()
	if err := b.SignIn(l.WebSocketURL()); err != nil {
		t.Fatal(err)
	}
	if _, err := a.Next(wait, func(m map[string]any) bool { return m["command"] == "notice" && m["style"] == "kick" }); err != nil {
		t.Fatalf("the older connection wasn't signed out: %v", err)
	}
	if b.ID != 3 {
		t.Fatalf("second sign-in as %d", b.ID)
	}
}

// game_host is answered with game_launch at once; a game_join waits until the host's game reports its lobby, then
// gets game_launch for the same game and featured mod. The seats see every target-game message, in the link's types.
func TestLobbyHostAndJoin(t *testing.T) {
	l := newLobby(t, LobbyOptions{FirstGameUID: 4242})
	var hostLog, joinLog seatLog
	hp := hostLog.player(1, "Host")
	jp := joinLog.player(2, "Joiner")
	jp.InitMode = 1
	host := signedIn(t, l, hp)
	joiner := signedIn(t, l, jp)

	if err := host.Send(map[string]any{"command": "game_host", "access": "public", "options": []any{}, "version": 0,
		"title": "mpemu", "mod": "mpemu_localvault",
		"mapname": "SCMP_009", "visibility": "public", "enforce_rating_range": false}); err != nil {
		t.Fatal(err)
	}
	launch, err := host.Next(wait, func(m map[string]any) bool { return m["command"] == "game_launch" })
	if err != nil {
		t.Fatal(err)
	}
	if number(launch["uid"]) != 4242 || launch["mod"] != "mpemu_localvault" || number(launch["init_mode"]) != 0 {
		t.Fatalf("host's game_launch %v", launch)
	}
	info, err := joiner.Next(wait, func(m map[string]any) bool { return m["command"] == "game_info" && m["uid"] != nil })
	if err != nil {
		t.Fatal(err)
	}
	if number(info["uid"]) != 4242 || info["featured_mod"] != "mpemu_localvault" || info["host"] != "Host" ||
		info["mapname"] != "SCMP_009" {
		t.Fatalf("listed game %v", info)
	}

	// The engine sends the uid as a number (FafServerSession JoinGame, JsonDigits).
	if err := joiner.Send(map[string]any{"command": "game_join", "uid": 4242}); err != nil {
		t.Fatal(err)
	}
	if early, err := joiner.Next(300*time.Millisecond, func(m map[string]any) bool { return m["command"] == "game_launch" }); err == nil {
		t.Fatalf("game_launch before the host's lobby: %v", early)
	}
	if err := host.SendGame("GameState", "Idle"); err != nil {
		t.Fatal(err)
	}
	if err := host.SendGame("GameState", "Lobby"); err != nil {
		t.Fatal(err)
	}
	launch, err = joiner.Next(wait, func(m map[string]any) bool { return m["command"] == "game_launch" })
	if err != nil {
		t.Fatal(err)
	}
	if number(launch["uid"]) != 4242 || launch["mod"] != "mpemu_localvault" || number(launch["init_mode"]) != 1 {
		t.Fatalf("joiner's game_launch %v", launch)
	}
	waitFor(t, "the host's states at its seat", func() bool { return len(hostLog.games()) == 2 })
	got := hostLog.games()
	if got[0].Command != "GameState" || got[0].Str(0) != "Idle" || got[1].Str(0) != "Lobby" {
		t.Fatalf("host's seat got %v", got)
	}

	// A late joiner gets game_launch at once now.
	var lateLog seatLog
	late := signedIn(t, l, lateLog.player(3, "Late"))
	if err := late.Send(map[string]any{"command": "game_join", "uid": "4242"}); err != nil {
		t.Fatal(err)
	}
	if _, err := late.Next(wait, func(m map[string]any) bool { return m["command"] == "game_launch" }); err != nil {
		t.Fatal(err)
	}

	// The host leaves: the game is listed closed.
	host.Close()
	closed, err := joiner.Next(wait, func(m map[string]any) bool { return m["command"] == "game_info" && m["state"] == "closed" })
	if err != nil {
		t.Fatal(err)
	}
	if number(closed["uid"]) != 4242 {
		t.Fatalf("closed %v", closed)
	}
	waitFor(t, "the close at the host's seat", func() bool { return strings.Contains(hostLog.eventsText(), "closed") })
}

// What the rig sends a game goes as {"command", "target": "game", "args"} with ints as numbers; IceMsg [receiver,
// text] reaches the receiver as IceMsg [sender, text], by player id; one for a player outside the lobby goes to
// IceElsewhere.
func TestLobbyGameMessagesAndIceRouting(t *testing.T) {
	type routed struct {
		from, to int
		text     string
	}
	var elsewhere []routed
	var mu sync.Mutex
	l := newLobby(t, LobbyOptions{IceElsewhere: func(from, to int, text string) bool {
		mu.Lock()
		defer mu.Unlock()
		elsewhere = append(elsewhere, routed{from, to, text})
		return to == 9
	}})
	var aLog, bLog seatLog
	a := signedIn(t, l, aLog.player(1, "A"))
	b := signedIn(t, l, bLog.player(2, "B"))

	if err := l.SendGame(2, gpgnet.New("JoinGame", "A", 1)); err != nil {
		t.Fatal(err)
	}
	if err := l.SendGame(1, gpgnet.New("ConnectToPeer", "B", 2, 1)); err != nil {
		t.Fatal(err)
	}
	join, err := b.NextGame(wait, "JoinGame")
	if err != nil {
		t.Fatal(err)
	}
	if a := args(join); len(a) != 2 || a[0] != "A" || number(a[1]) != 1 {
		t.Fatalf("JoinGame %v", join)
	}
	connect, err := a.NextGame(wait, "ConnectToPeer")
	if err != nil {
		t.Fatal(err)
	}
	if c := args(connect); len(c) != 3 || c[0] != "B" || number(c[1]) != 2 || number(c[2]) != 1 {
		t.Fatalf("ConnectToPeer %v", connect)
	}

	if err := a.SendGame("IceMsg", 2, `{"type":"offer","ufrag":"x"}`); err != nil {
		t.Fatal(err)
	}
	ice, err := b.NextGame(wait, "IceMsg")
	if err != nil {
		t.Fatal(err)
	}
	if i := args(ice); len(i) != 2 || number(i[0]) != 1 || i[1] != `{"type":"offer","ufrag":"x"}` {
		t.Fatalf("relayed IceMsg %v", ice)
	}
	if err := b.SendGame("IceMsg", 1, "answer"); err != nil {
		t.Fatal(err)
	}
	if ice, err = a.NextGame(wait, "IceMsg"); err != nil || number(args(ice)[0]) != 2 || args(ice)[1] != "answer" {
		t.Fatalf("answer %v %v", ice, err)
	}
	if err := a.SendGame("IceMsg", 9, "to the adapter"); err != nil {
		t.Fatal(err)
	}
	if err := a.SendGame("IceMsg", 8, "to nobody"); err != nil {
		t.Fatal(err)
	}
	waitFor(t, "IceMsg outside the lobby", func() bool {
		mu.Lock()
		defer mu.Unlock()
		return len(elsewhere) == 2
	})
	if elsewhere[0] != (routed{1, 9, "to the adapter"}) {
		t.Fatalf("elsewhere %v", elsewhere)
	}
	waitFor(t, "the undelivered note", func() bool { return strings.Contains(aLog.eventsText(), "player 8 not delivered") })

	// Every game message reached its seat too, numbers as int32.
	waitFor(t, "seat A's messages", func() bool { return len(aLog.games()) == 3 })
	if m := aLog.games()[0]; m.Command != "IceMsg" || m.Args[0] != int32(2) {
		t.Fatalf("seat A got %#v", m)
	}
	if err := l.SendGame(5, gpgnet.New("HostGame", "SCMP_009")); err == nil {
		t.Fatal("a message for no player went somewhere")
	}
}

// The API's ICE session gives each player its own servers and forceRelay; the replay service keeps the replay's
// bytes without the stream's opening line.
func TestLobbyIceSessionAndReplay(t *testing.T) {
	l := newLobby(t, LobbyOptions{})
	replay := filepath.Join(t.TempDir(), "replay-1.scfareplay")
	tokens, err := l.AddPlayer(Player{ID: 1, Login: "One", ForceRelay: true, ReplayFile: replay,
		IceServers: []map[string]any{{"urls": []string{"turn:127.0.0.1:3478"}, "username": "u", "credential": "c"}}})
	if err != nil {
		t.Fatal(err)
	}
	token := tokens()
	get := func(path, token string) (*http.Response, map[string]any) {
		req, _ := http.NewRequest("GET", l.URL()+path, nil)
		if token != "" {
			req.Header.Set("Authorization", "Bearer "+token)
		}
		resp, err := http.DefaultClient.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		defer resp.Body.Close()
		var body map[string]any
		_ = json.NewDecoder(resp.Body).Decode(&body)
		return resp, body
	}
	if resp, _ := get("/ice/session/game/100", ""); resp.StatusCode != http.StatusUnauthorized {
		t.Fatalf("no token: %s", resp.Status)
	}
	resp, session := get("/ice/session/game/100", token)
	if resp.StatusCode != http.StatusOK || session["forceRelay"] != true {
		t.Fatalf("ICE session %s %v", resp.Status, session)
	}
	servers, _ := session["servers"].([]any)
	if len(servers) != 1 || servers[0].(map[string]any)["username"] != "u" {
		t.Fatalf("servers %v", session["servers"])
	}

	resp, access := get("/replay/access", token)
	url, _ := access["accessUrl"].(string)
	if resp.StatusCode != http.StatusOK || !strings.HasPrefix(url, "ws://127.0.0.1:") {
		t.Fatalf("replay access %s %v", resp.Status, access)
	}
	c, err := Dial(url, wait)
	if err != nil {
		t.Fatal(err)
	}
	_ = c.WriteBinary([]byte("P/100/One.SCFAre"))
	_ = c.WriteBinary([]byte("play\x00REPLAY"))
	_ = c.WriteBinary([]byte("-BYTES"))
	_ = c.Close()
	waitFor(t, "the replay file", func() bool {
		b, err := os.ReadFile(replay)
		return err == nil && string(b) == "REPLAY-BYTES"
	})

	for _, env := range l.Env() {
		name, value, _ := strings.Cut(env, "=")
		if !strings.HasPrefix(name, "SCFA_ONLINE_") {
			t.Errorf("env %q", env)
		}
		if value != "" && !strings.Contains(value, "127.0.0.1:") && name != "SCFA_ONLINE_TEST_UNIQUE_ID" {
			t.Errorf("%s points off this machine's loopback: %q", name, value)
		}
	}
}

// A running game keeps the seat of a player whose connection is lost; restore_game_session gives it back without a
// word, and the game's messages reach the new connection. Told that the player's game ended, the seat is gone for
// good and the others drop their link.
func TestLobbyRunningGameGivesASeatBack(t *testing.T) {
	l := newLobby(t, LobbyOptions{FirstGameUID: 51})
	var hostLog, joinLog seatLog
	host := signedIn(t, l, hostLog.player(1, "Host"))
	tokens, err := l.AddPlayer(joinLog.player(2, "Joiner"))
	if err != nil {
		t.Fatal(err)
	}
	signIn := func() *FakeEngine {
		t.Helper()
		e := NewFakeEngine(tokens())
		if err := e.SignIn(l.WebSocketURL()); err != nil {
			t.Fatal(err)
		}
		t.Cleanup(e.Close)
		return e
	}
	restore := func(e *FakeEngine, uid int) {
		t.Helper()
		if err := e.Send(map[string]any{"command": "restore_game_session", "request_id": "r", "game_id": uid}); err != nil {
			t.Fatal(err)
		}
	}
	refused := func(e *FakeEngine, reason string) {
		t.Helper()
		m, err := e.Next(wait, func(m map[string]any) bool { return m["command"] == "game_restore_failed" })
		if err != nil || m["reason"] != reason {
			t.Fatalf("game_restore_failed %v, want %s: %v", m, reason, err)
		}
	}
	joiner := signIn()

	_ = host.Send(map[string]any{"command": "game_host", "access": "public", "options": []any{}, "version": 0,
		"title": "mpemu", "mod": "faf", "mapname": "SCMP_009", "visibility": "public", "enforce_rating_range": false})
	_ = host.SendGame("GameState", "Lobby")
	waitFor(t, "the host's lobby", func() bool { return len(hostLog.games()) == 1 })
	restore(joiner, 51)
	refused(joiner, "not_in_game")
	_ = joiner.Send(map[string]any{"command": "game_join", "uid": 51})
	if _, err := joiner.Next(wait, func(m map[string]any) bool { return m["command"] == "game_launch" }); err != nil {
		t.Fatal(err)
	}
	_ = host.SendGame("GameState", "Launching")
	playing, err := host.Next(wait, func(m map[string]any) bool { return m["state"] == "playing" })
	if err != nil || playing["launched_at"] == nil {
		t.Fatalf("the launched game is listed as %v: %v", playing, err)
	}

	// The joiner's game crashes: the game goes on, listed as playing to the next sign-in.
	joiner.Close()
	waitFor(t, "the lost connection", func() bool { return strings.Contains(joinLog.eventsText(), "keeps the player's seat") })
	joiner = signIn()
	list, err := joiner.Next(wait, func(m map[string]any) bool { return m["command"] == "game_info" && m["games"] != nil })
	if err != nil {
		t.Fatal(err)
	}
	if games := list["games"].([]any); len(games) != 1 || games[0].(map[string]any)["state"] != "playing" {
		t.Fatalf("game list %v", list)
	}
	restore(joiner, 50)
	refused(joiner, "game_not_found")
	restore(joiner, 51)
	waitFor(t, "the seat", func() bool { return strings.Contains(joinLog.eventsText(), "has its seat in game 51 back") })
	_ = joiner.SendGame("IceMsg", 1, "a new offer")
	if ice, err := host.NextGame(wait, "IceMsg"); err != nil || args(ice)[1] != "a new offer" {
		t.Fatalf("IceMsg after the return %v %v", ice, err)
	}

	// The host's crash ends nothing either.
	host.Close()
	waitFor(t, "the host's lost connection", func() bool { return strings.Contains(hostLog.eventsText(), "keeps the player's seat") })

	// The end of the joiner's game is its own: no way back after it. The host is away, so the game goes on empty.
	_ = joiner.SendGame("GameState", "Ended")
	waitFor(t, "the end", func() bool {
		games := joinLog.games()
		return len(games) > 0 && games[len(games)-1].Str(0) == "Ended"
	})
	restore(joiner, 51)
	refused(joiner, "not_in_game")
}

// A player whose game ended leaves the running game's others: they are told to drop the link, and the last one out
// closes it.
func TestLobbyEndOfAPlayersGame(t *testing.T) {
	l := newLobby(t, LobbyOptions{FirstGameUID: 51})
	var hostLog, joinLog seatLog
	host := signedIn(t, l, hostLog.player(1, "Host"))
	joiner := signedIn(t, l, joinLog.player(2, "Joiner"))
	_ = host.Send(map[string]any{"command": "game_host", "access": "public", "options": []any{}, "version": 0,
		"title": "mpemu", "mod": "faf", "mapname": "SCMP_009", "visibility": "public", "enforce_rating_range": false})
	_ = host.SendGame("GameState", "Lobby")
	waitFor(t, "the host's lobby", func() bool { return len(hostLog.games()) == 1 })
	_ = joiner.Send(map[string]any{"command": "game_join", "uid": 51})
	if _, err := joiner.Next(wait, func(m map[string]any) bool { return m["command"] == "game_launch" }); err != nil {
		t.Fatal(err)
	}
	_ = host.SendGame("GameState", "Launching")
	_ = host.SendGame("GameState", "Ended")
	gone, err := joiner.NextGame(wait, "DisconnectFromPeer")
	if err != nil || number(args(gone)[0]) != 1 {
		t.Fatalf("DisconnectFromPeer %v %v", gone, err)
	}
	_ = joiner.SendGame("GameState", "Ended")
	if _, err := joiner.Next(wait, func(m map[string]any) bool { return m["state"] == "closed" }); err != nil {
		t.Fatalf("the empty game wasn't closed: %v", err)
	}
}

// Every replay stream of a player is kept: a game that came back sends its own.
func TestReplayFileOf(t *testing.T) {
	for n, want := range map[int]string{1: "replay-2.scfareplay", 2: "replay-2-2.scfareplay", 3: "replay-2-3.scfareplay"} {
		if got := replayFileOf("replay-2.scfareplay", n); got != want {
			t.Fatalf("stream %d goes to %s, want %s", n, got, want)
		}
	}
}
