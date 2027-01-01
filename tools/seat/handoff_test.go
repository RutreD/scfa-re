package seat

import (
	"context"
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"testing"
	"time"

	"faf-main/tools/gpgnet"
	"faf-main/tools/handoff"
	"faf-main/tools/journal"
)

// adapterSeat stands in for a seat behind FAF's ICE adapter on the run's IceMsg bus.
type adapterSeat struct {
	mu  sync.Mutex
	got []string
}

func (a *adapterSeat) iceMsg(from int, msg any) bool {
	a.mu.Lock()
	defer a.mu.Unlock()
	a.got = append(a.got, strings.Join([]string{string(rune('0' + from)), msg.(string)}, ":"))
	return true
}

func (a *adapterSeat) list() []string {
	a.mu.Lock()
	defer a.mu.Unlock()
	return append([]string(nil), a.got...)
}

// A handed-over game beside a seat behind an adapter (contract mode, the original exe on FAF's jar): the adapter's
// signalling reaches the game as IceMsg [sender, text] on its lobby connection, and the game's IceMsg for the adapter
// seat leaves the lobby through the bus. The seat itself sends nothing before it started, and refuses another player's key.
func TestHandoffSeatBesideAnAdapterSeat(t *testing.T) {
	bus := NewContractBus()
	lobby, err := handoff.NewLobby(handoff.LobbyOptions{FirstGameUID: 100,
		IceElsewhere: func(from, to int, text string) bool { return bus.Deliver(from, to, text) }})
	if err != nil {
		t.Fatal(err)
	}
	defer lobby.Close()
	adapter := &adapterSeat{}
	bus.add(2, adapter)

	rec := &recorder{}
	s, err := New(Config{UID: 1, Name: "Ours", Window: Window{Width: 1920, Height: 1080}, RunDir: t.TempDir(),
		Exe: thisProgram(t), Init: "init_faf.lua", Prefs: PrefsNone,
		Native:  &Native{Bus: bus, IceServers: []map[string]any{{"urls": "turn:127.0.0.1:3478"}}},
		Handoff: &Handoff{Lobby: lobby, Host: true, Title: "t", Map: "SCMP_009"}}, nil, rec.add)
	if err != nil {
		t.Fatal(err)
	}
	defer s.Close()
	if err := s.Send(gpgnet.New("HostGame", "SCMP_009")); err == nil {
		t.Fatal("a send before the start went out")
	}
	if err := s.Start(context.Background()); err != nil {
		t.Fatal(err)
	}
	s.mu.Lock()
	ch := s.channel
	s.mu.Unlock()
	game, err := handoff.ConnectHandoff(ch.Address(), ch.Nonce())
	if err != nil {
		t.Fatal(err)
	}
	defer game.Close()
	if game.Intent.Kind != "host" || game.Intent.Map != "SCMP_009" {
		t.Fatalf("intent %+v", game.Intent)
	}
	if err := game.SignIn(lobby.WebSocketURL()); err != nil {
		t.Fatal(err)
	}
	if snap := s.Snapshot(); !snap.Handoff || !snap.Connected || snap.GpgPort != ch.Port() {
		t.Fatalf("snapshot %+v", snap)
	}

	// The adapter seat's onIceMsg, through the bus, to the game.
	if !bus.deliver(2, 1, `{"candidate":"x"}`) {
		t.Fatal("not delivered to the handed-over game")
	}
	ice, err := game.NextGame(5*time.Second, "IceMsg")
	if err != nil {
		t.Fatal(err)
	}
	args := ice["args"].([]any)
	if n, _ := args[0].(json.Number).Int64(); n != 2 || args[1] != `{"candidate":"x"}` {
		t.Fatalf("IceMsg %v", args)
	}
	// The game's IceMsg for the adapter seat.
	if err := game.SendGame("IceMsg", 2, "answer"); err != nil {
		t.Fatal(err)
	}
	waitUntil(t, func() bool { return len(adapter.list()) == 1 })
	if got := adapter.list()[0]; got != "1:answer" {
		t.Fatalf("the adapter seat got %q", got)
	}

	// What went to the game and came from it is journaled as GPGNet traffic, the ICE session's servers are the seat's.
	waitUntil(t, func() bool {
		for _, r := range rec.all() {
			if r.Kind == journal.GpgIn && r.Command == "IceMsg" {
				return true
			}
		}
		return false
	})
	var out bool
	for _, r := range rec.all() {
		if r.Kind == journal.GpgOut && r.Command == "IceMsg" && r.Args[0] == int32(2) {
			out = true
		}
	}
	if !out {
		t.Fatal("the relayed IceMsg to the game wasn't journaled")
	}
	if err := s.Rejoin("", 1, 2, true); !errors.Is(err, ErrHandoffRejoin) {
		t.Fatalf("rejoin with another player's key: %v", err)
	}
	if err := s.RejoinElsewhere("2=0", 1); !errors.Is(err, ErrHandoffRejoin) {
		t.Fatalf("rejoin from another machine: %v", err)
	}
}

// A game of ours that crashed starts again with nothing about its match on the command line: a token of its player in
// a file, its own file of the match, and a log of its own.
func TestHandoffRejoinStartsTheGameAsAPlayerDoes(t *testing.T) {
	lobby, err := handoff.NewLobby(handoff.LobbyOptions{FirstGameUID: 77})
	if err != nil {
		t.Fatal(err)
	}
	defer lobby.Close()
	rec := &recorder{}
	cfg := Config{UID: 5, Name: "Five", Window: Window{Width: 1920, Height: 1080}, Exe: thisProgram(t), Init: "init_faf.lua", RunDir: t.TempDir(),
		Prefs: PrefsNone, Args: []string{"/title", "five"}, Native: &Native{IceServers: []map[string]any{}},
		Handoff: &Handoff{Lobby: lobby, GameUID: 77}}
	s, err := New(cfg, nil, rec.add)
	if err != nil {
		t.Fatal(err)
	}
	if err := s.Rejoin("", 1, 0, true); err == nil {
		t.Fatal("a game that never ran came back")
	}
	if err := s.Start(context.Background()); err != nil {
		t.Fatal(err)
	}
	defer s.Close()
	if err := s.Rejoin("", 1, 0, true); err != nil {
		t.Fatal(err)
	}
	var starts []map[string]any
	for _, r := range rec.all() {
		if r.Kind == journal.ProcExternal {
			starts = append(starts, r.Data.(map[string]any))
		}
	}
	if len(starts) != 2 {
		t.Fatalf("%d starts", len(starts))
	}
	first, second := starts[0]["args"].(string), starts[1]["args"].(string)
	matchFile := "SCFA_ONLINE_RUNNING_MATCH=" + filepath.Join(cfg.RunDir, "running-match-5.json")
	for i, start := range starts {
		if !slices.Contains(start["env"].([]string), matchFile) {
			t.Fatalf("start %d has no file for its match: %v", i+1, start["env"])
		}
	}
	if !strings.Contains(first, "/scfahandoff") || !strings.Contains(first, "game-5.log") {
		t.Fatalf("first start %s", first)
	}
	for _, not := range []string{"/scfahandoff", "/rejoin", "/rejoinkeyfile", "/gpgnet"} {
		if strings.Contains(second, not) {
			t.Fatalf("%s in the start after the crash: %s", not, second)
		}
	}
	if !strings.Contains(second, "game-5-rejoin.log") || !strings.Contains(second, "/title five") {
		t.Fatalf("second start %s", second)
	}
	if returnLog(5, 1) != "game-5-rejoin.log" || returnLog(5, 2) != "game-5-rejoin2.log" {
		t.Fatal("a second return writes over the first one's log")
	}
	env := starts[1]["env"].([]string)
	tokenFile := ""
	for _, kv := range env { // the last one wins
		if file, ok := strings.CutPrefix(kv, "SCFA_ONLINE_ACCESS_TOKEN_FILE="); ok {
			tokenFile = file
		}
	}
	if env[len(env)-1] != "SCFA_ONLINE_AUTOTEST=return" {
		t.Fatalf("environment %v", env)
	}
	token, err := os.ReadFile(tokenFile)
	if err != nil {
		t.Fatal(err)
	}
	e := handoff.NewFakeEngine(strings.TrimSpace(string(token)))
	defer e.Close()
	if err := e.SignIn(lobby.WebSocketURL()); err != nil || e.ID != 5 {
		t.Fatalf("the token signs in as %d: %v", e.ID, err)
	}
}

func waitUntil(t *testing.T, cond func() bool) {
	t.Helper()
	for deadline := time.Now().Add(5 * time.Second); time.Now().Before(deadline); time.Sleep(10 * time.Millisecond) {
		if cond() {
			return
		}
	}
	t.Fatal("timed out")
}

// thisProgram stands for the game: its width is read to check the seat's isolation, and nothing starts it.
func thisProgram(t *testing.T) string {
	t.Helper()
	self, err := os.Executable()
	if err != nil {
		t.Fatal(err)
	}
	return self
}
