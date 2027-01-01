package launcher

import (
	"context"
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"faf-main/tools/handoff"
	"faf-main/tools/journal"
	"faf-main/tools/seat"
)

func ours(mode Mode, players ...PlayerConfig) Config {
	no := false
	return Config{Mode: mode, Map: "SCMP_009",
		Game:    GameConfig{Exe: thisProgram(), Init: "init_mpemu_localvault.lua", Launch: seat.LaunchHandoff, Spawn: &no},
		Players: players}
}

// Which runs can start games of ours, and why the others can't.
func TestHandoffRunsRefused(t *testing.T) {
	for _, tc := range []struct {
		name string
		cfg  Config
		want string
	}{
		{"mixed direct", func() Config {
			c := ours(ModeDirect, PlayerConfig{UID: 1}, PlayerConfig{UID: 2, Launch: seat.LaunchGpgNet})
			return c
		}(), "can't link"},
		{"ice adapter", func() Config {
			c := ours(ModeICE, PlayerConfig{UID: 1})
			c.ICE.Adapter = "faf-adapter.exe"
			c.ICE.NoTurn = true
			return c
		}(), "doesn't have"},
		{"jar adapter", func() Config {
			c := ours(ModeContract, PlayerConfig{UID: 1})
			c.Contract.Adapter = "jar"
			c.Contract.NoTurn = true
			return c
		}(), "can't sit behind an ICE adapter"},
		{"host not a player", func() Config {
			c := ours(ModeDirect, PlayerConfig{UID: 1})
			c.HostUID = 5
			return c
		}(), "not a player"},
	} {
		t.Run(tc.name, func(t *testing.T) {
			tc.cfg.RunDir = t.TempDir()
			j, _ := journal.New("", nil)
			l, err := New(tc.cfg, j)
			if err == nil {
				l.Close()
				t.Fatalf("accepted")
			}
			if !strings.Contains(err.Error(), tc.want) {
				t.Fatalf("error %q lacks %q", err, tc.want)
			}
		})
	}
}

// A game of ours gets /scfahandoff instead of /gpgnet, the rest of the command line as before, and the stand-in
// lobby in its environment; the planned host the host intent, the others the join of its game.
func TestHandoffSeatConfig(t *testing.T) {
	cfg := ours(ModeDirect, PlayerConfig{UID: 1, Name: "Host"}, PlayerConfig{UID: 2, Name: "Joiner"})
	cfg.Game.Window = seat.Window{Width: 1920, Height: 1080}
	cfg.GameID = 4242
	l := newTestLauncher(t, cfg)
	if !l.TakesHandoff(1) || !l.TakesHandoff(2) || l.PlannedHost() != 1 {
		t.Fatalf("handoff %v %v, host %d", l.TakesHandoff(1), l.TakesHandoff(2), l.PlannedHost())
	}
	p1, _ := l.Player(1)
	p2, _ := l.Player(2)
	h1, h2 := l.seatConfig(p1).Handoff, l.seatConfig(p2).Handoff
	if h1 == nil || h2 == nil || !h1.Host || h2.Host || h2.GameUID != 4242 || h1.Map != "SCMP_009" || h1.Lobby == nil {
		t.Fatalf("handoff configs %+v %+v", h1, h2)
	}
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	if err := l.Start(ctx, 2); err != nil {
		t.Fatal(err)
	}
	raw, err := os.ReadFile(filepath.Join(l.Config().RunDir, "debug-args-2.txt"))
	if err != nil {
		t.Fatal(err)
	}
	line := string(raw)
	for _, want := range []string{"/scfahandoff 127.0.0.1:", "/windowed 1920 1080", "/nativenet", "/init ",
		"/log ", "/prefs " + seat.PrefsName(2)} {
		if !strings.Contains(line, want) {
			t.Errorf("command line lacks %q: %s", want, line)
		}
	}
	if strings.Contains(line, "/gpgnet") {
		t.Errorf("a game of ours got /gpgnet: %s", line)
	}
	script, _ := os.ReadFile(filepath.Join(l.Config().RunDir, "start-game-2.cmd"))
	if !strings.Contains(string(script), "set \"SCFA_ONLINE_WS=ws://127.0.0.1:") || strings.Contains(string(script), "`n") {
		t.Errorf("start script: %q", script)
	}
}

// handoffOf reads a seat's handoff address and nonce from its command line, as the game gets them.
func handoffOf(t *testing.T, l *Launcher, uid int) (string, string) {
	t.Helper()
	recs := l.Journal().Query(func(r journal.Record) bool { return r.Kind == journal.ProcExternal && r.UID == uid })
	if len(recs) != 1 {
		t.Fatalf("player %d: %d proc.external records", uid, len(recs))
	}
	args := strings.Fields(recs[0].Data.(map[string]any)["args"].(string))
	for i, a := range args {
		if a == "/scfahandoff" && i+2 < len(args) {
			return args[i+1], args[i+2]
		}
	}
	t.Fatalf("player %d: no /scfahandoff in %v", uid, args)
	return "", ""
}

func gameArgsOf(t *testing.T, m map[string]any) []any {
	t.Helper()
	a, ok := m["args"].([]any)
	if !ok {
		t.Fatalf("no args in %v", m)
	}
	return a
}

func num(v any) int {
	n, _ := v.(json.Number).Int64()
	return int(n)
}

// Two games of ours (Go stand-ins, no exe) take their handoffs, sign in to the stand-in lobby, host and join the
// run's game, and the director's host and join steps reach them in the lobby server's form; their signalling goes
// between them by player id, and their states reach the director.
func TestHandoffRunHostJoinRelay(t *testing.T) {
	for _, mode := range []Mode{ModeDirect, ModeRelay} {
		t.Run(string(mode), func(t *testing.T) { handoffRun(t, mode) })
	}
}

func handoffRun(t *testing.T, mode Mode) {
	t.Setenv("SCFA_NETLINK_TEST_SHAPING", "")
	cfg := ours(mode, PlayerConfig{UID: 1, Name: "Host"}, PlayerConfig{UID: 2, Name: "Joiner"})
	cfg.GameID = 777
	l := newTestLauncher(t, cfg)
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	for _, uid := range l.Players() {
		if err := l.Start(ctx, uid); err != nil {
			t.Fatal(err)
		}
	}
	const wait = 5 * time.Second
	engines := map[int]*handoff.FakeEngine{}
	for _, uid := range l.Players() {
		addr, nonce := handoffOf(t, l, uid)
		e, err := handoff.ConnectHandoff(addr, nonce)
		if err != nil {
			t.Fatal(err)
		}
		t.Cleanup(e.Close)
		if err := e.SignIn(l.lobby.WebSocketURL()); err != nil {
			t.Fatal(err)
		}
		engines[uid] = e
	}
	host, joiner := engines[1], engines[2]
	if host.Intent.Kind != "host" || host.Intent.Map != "SCMP_009" || joiner.Intent.Kind != "join" || joiner.Intent.Game != "777" {
		t.Fatalf("intents %+v %+v", host.Intent, joiner.Intent)
	}
	if host.ID != 1 || host.Login != "Host" || joiner.ID != 2 || joiner.Login != "Joiner" {
		t.Fatalf("signed in as %d %q, %d %q", host.ID, host.Login, joiner.ID, joiner.Login)
	}

	// The engine's RunHandoff: game_host, then the joiner's game_join (it may come first; the lobby holds it).
	if err := joiner.Send(map[string]any{"command": "game_join", "uid": 777}); err != nil {
		t.Fatal(err)
	}
	if err := host.Send(map[string]any{"command": "game_host", "access": "public", "enforce_rating_range": false,
		"options": []any{}, "version": 0, "title": host.Intent.Title, "mod": "mpemu_localvault",
		"mapname": host.Intent.Map, "visibility": "public"}); err != nil {
		t.Fatal(err)
	}
	launch, err := host.Next(wait, func(m map[string]any) bool { return m["command"] == "game_launch" })
	if err != nil || num(launch["uid"]) != 777 || num(launch["init_mode"]) != 1 {
		t.Fatalf("host's game_launch %v %v", launch, err)
	}
	// GameLink: GameState Idle, then Lobby once CreateLobby ran.
	_ = host.SendGame("GameState", "Idle")
	_ = host.SendGame("GameState", "Lobby")
	if err := l.HostGame(ctx, 1); err != nil {
		t.Fatal(err)
	}
	hostGame, err := host.NextGame(wait, "HostGame")
	if err != nil || gameArgsOf(t, hostGame)[0] != "SCMP_009" {
		t.Fatalf("HostGame %v %v", hostGame, err)
	}
	if _, err := joiner.Next(wait, func(m map[string]any) bool { return m["command"] == "game_launch" }); err != nil {
		t.Fatalf("the joiner's game_launch after the host's lobby: %v", err)
	}
	_ = joiner.SendGame("GameState", "Idle")
	_ = joiner.SendGame("GameState", "Lobby")
	if err := l.JoinGame(ctx, 2); err != nil {
		t.Fatal(err)
	}
	join, err := joiner.NextGame(wait, "JoinGame")
	if err != nil {
		t.Fatal(err)
	}
	if a := gameArgsOf(t, join); len(a) != 2 || a[0] != "Host" || num(a[1]) != 1 {
		t.Fatalf("JoinGame in the server's form: %v", a)
	}
	connect, err := host.NextGame(wait, "ConnectToPeer")
	if err != nil {
		t.Fatal(err)
	}
	if a := gameArgsOf(t, connect); len(a) != 3 || a[0] != "Joiner" || num(a[1]) != 2 || num(a[2]) != 1 {
		t.Fatalf("ConnectToPeer in the server's form (the lower id offers): %v", a)
	}

	// Native signalling, by player id.
	_ = host.SendGame("IceMsg", 2, "offer from 1")
	ice, err := joiner.NextGame(wait, "IceMsg")
	if err != nil || num(gameArgsOf(t, ice)[0]) != 1 || gameArgsOf(t, ice)[1] != "offer from 1" {
		t.Fatalf("relayed IceMsg %v %v", ice, err)
	}
	_ = joiner.SendGame("IceMsg", 1, "answer from 2")
	if ice, err = host.NextGame(wait, "IceMsg"); err != nil || gameArgsOf(t, ice)[1] != "answer from 2" {
		t.Fatalf("relayed answer %v %v", ice, err)
	}

	for _, e := range engines {
		_ = e.SendGame("GameState", "Launching")
		_ = e.Report("game", "")
	}
	for _, uid := range l.Players() {
		if err := l.WaitState(ctx, uid, "Launching"); err != nil {
			t.Fatal(err)
		}
	}
	for _, uid := range l.Players() {
		if _, err := l.Journal().WaitFor(ctx, 0, func(r journal.Record) bool {
			return r.Kind == journal.Handoff && r.UID == uid && r.Text == "game"
		}); err != nil {
			t.Fatalf("player %d's handoff state: %v", uid, err)
		}
	}
	out := l.Journal().Query(func(r journal.Record) bool { return r.Kind == journal.GpgOut && r.UID == 2 && r.Command == "JoinGame" })
	if len(out) != 1 || out[0].Text != "" {
		t.Fatalf("journaled JoinGame %v", out)
	}
	if snap := p(l, 1).seat.Snapshot(); !snap.Handoff || !snap.Connected {
		t.Fatalf("snapshot %+v", snap)
	}

	// They come back by themselves only, and nobody else hosts.
	if err := l.Rejoin(2, 1, 1, true, false, []RejoinPeer{{UID: 1}}); !errors.Is(err, seat.ErrHandoffRejoin) {
		t.Fatalf("rejoin with another player's key: %v", err)
	}
	if err := l.Rejoin(2, 1, 0, true, true, []RejoinPeer{{UID: 1}}); !errors.Is(err, seat.ErrHandoffRejoin) {
		t.Fatalf("rejoin from another machine: %v", err)
	}
	if err := l.HostGame(ctx, 2); err == nil || !strings.Contains(err.Error(), "can't host") {
		t.Fatalf("a second host: %v", err)
	}

	// The joiner quits: its lobby connection's end is the director's "gpgnet.close" (after the launch, FAF tells the
	// others nothing, LeaveInLobby).
	joiner.Close()
	if _, err := l.Journal().WaitFor(ctx, 0, func(r journal.Record) bool {
		return r.Kind == journal.GpgClose && r.UID == 2
	}); err != nil {
		t.Fatalf("the joiner's close wasn't seen: %v", err)
	}
	if _, err := host.NextGame(500*time.Millisecond, "DisconnectFromPeer"); err == nil {
		t.Fatal("DisconnectFromPeer after the launch")
	}
}

func p(l *Launcher, uid int) *Player {
	pl, _ := l.Player(uid)
	return pl
}

// In relay mode games of ours link without a relay between them: isolate (and link) steps shape the links' own
// sends.
func TestHandoffRelayModeShapes(t *testing.T) {
	t.Setenv("SCFA_NETLINK_TEST_SHAPING", "")
	l := newTestLauncher(t, ours(ModeRelay, PlayerConfig{UID: 1}, PlayerConfig{UID: 2}))
	if l.relay != nil || l.shapingFile == "" {
		t.Fatalf("relay %v, shaping %q", l.relay, l.shapingFile)
	}
	if err := l.Isolate(2, true); err != nil {
		t.Fatal(err)
	}
	b, _ := os.ReadFile(l.shapingFile)
	if fields := strings.Fields(string(b)); len(fields) != 6 || fields[3] != "1" || fields[5] != "2" {
		t.Fatalf("isolate wrote %q", b)
	}
	if err := l.Isolate(2, false); err != nil {
		t.Fatal(err)
	}
	b, _ = os.ReadFile(l.shapingFile)
	if fields := strings.Fields(string(b)); fields[3] != "0" || fields[5] != "0" {
		t.Fatalf("restore wrote %q", b)
	}
}

// An init file that names no featured mod (init.lua, FAF's own) is handed over as files faf, as FAF's client does.
func TestHandoffInitLuaHandsOverFilesFaf(t *testing.T) {
	c := ours(ModeDirect, PlayerConfig{UID: 1})
	c.Game.Init = "init.lua"
	c.RunDir = t.TempDir()
	j, _ := journal.New("", nil)
	l, err := New(c, j)
	if err != nil {
		t.Fatalf("refused: %v", err)
	}
	defer l.Close()
	if l.handoffFiles != "faf" {
		t.Fatalf("files %q, want faf", l.handoffFiles)
	}
	c2 := ours(ModeDirect, PlayerConfig{UID: 1})
	c2.Game.Init = "init_fafbeta.lua"
	c2.RunDir = t.TempDir()
	l2, err := New(c2, j)
	if err != nil {
		t.Fatalf("refused: %v", err)
	}
	defer l2.Close()
	if l2.handoffFiles != "" {
		t.Fatalf("files %q for an init file that names its mod, want none", l2.handoffFiles)
	}
}

// thisProgram stands for the game: its width is read to check the isolation, and nothing starts it.
func thisProgram() string {
	self, err := os.Executable()
	if err != nil {
		panic(err)
	}
	return self
}
