package scenario

import (
	"context"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strings"
	"testing"
	"time"

	"faf-main/tools/journal"
	"faf-main/tools/launcher"
	"faf-main/tools/seat"
)

// Every shipped scenario must parse (unknown keys are errors) and normalise.
func TestShippedScenarios(t *testing.T) {
	files, err := filepath.Glob(filepath.Join("..", "scenarios", "*.yaml"))
	if err != nil || len(files) == 0 {
		t.Fatalf("no scenarios found: %v", err)
	}
	// Mode server scenarios name the server and the seats' tokens through the environment in real runs.
	t.Setenv("SCFA_TEST_SERVER", "192.0.2.1:27050")
	t.Setenv("SCFA_TEST_TOKEN_1001", "test-token-one")
	t.Setenv("SCFA_TEST_TOKEN_1002", "test-token-two")
	for _, f := range files {
		sc, err := Load(f)
		if err != nil {
			t.Errorf("%s: %v", f, err)
			continue
		}
		cfg := sc.Config
		if sc.Config.Mode == "ice" && cfg.ICE.Adapter == "" {
			cfg.ICE.Adapter = "faf-adapter.exe" // supplied by the command line in real runs
		}
		if err = cfg.Normalize(); err != nil {
			t.Errorf("%s: %v", f, err)
		}
		if len(sc.Steps) == 0 {
			t.Errorf("%s: no steps", f)
		}
		for i, s := range sc.Steps {
			if s.String() == "empty step" {
				t.Errorf("%s: step %d has no action", f, i+1)
			}
		}
	}
}

func TestDurationsAndSelectors(t *testing.T) {
	sc, err := Load(filepath.Join("..", "scenarios", "3p-relay-lag-and-drop.yaml"))
	if err != nil {
		t.Fatal(err)
	}
	var link *LinkStep
	for _, s := range sc.Steps {
		if s.Link != nil {
			link = s.Link
		}
	}
	if link == nil || link.Latency != 150*time.Millisecond || link.Jitter != 30*time.Millisecond || link.Loss != 0.03 {
		t.Fatalf("link step decoded as %+v", link)
	}
	if got := (UIDs{Others: true}).Resolve([]int{1, 2, 3}, 1); len(got) != 2 || got[0] != 2 {
		t.Fatalf("others = %v", got)
	}
}

// logMatches keeps capture groups only, so per-client text around them does
// not break agreement; a pattern without groups compares the whole match.
func TestLogMatches(t *testing.T) {
	path := filepath.Join(t.TempDir(), "game-1.log")
	log := "info: Command source Charlie terminated tick 1234\r\n" +
		"warning: unrelated\n" +
		"info: Command source Delta terminated tick 1300\n"
	if err := os.WriteFile(path, []byte(log), 0o644); err != nil {
		t.Fatal(err)
	}
	got, err := logMatches(path, regexp.MustCompile(`Command source (\S+) terminated tick (\d+)`))
	if err != nil {
		t.Fatal(err)
	}
	if want := []string{"Charlie 1234", "Delta 1300"}; !slices.Equal(got, want) {
		t.Fatalf("groups: got %q, want %q", got, want)
	}
	got, _ = logMatches(path, regexp.MustCompile(`tick \d+`))
	if want := []string{"tick 1234", "tick 1300"}; !slices.Equal(got, want) {
		t.Fatalf("whole match: got %q, want %q", got, want)
	}
}

// A game of ours, started by a handoff, comes back with its own key only: a scenario that gives it another player's
// is refused before any game starts.
func TestHandoffRejoinNotRunnable(t *testing.T) {
	no := false
	sc := &Scenario{Name: "rejoin-ours"}
	sc.Mode = launcher.ModeDirect
	sc.Game = launcher.GameConfig{Exe: "game.exe", Init: "init_mpemu_rejoin_orders.lua", Launch: seat.LaunchHandoff, Spawn: &no}
	sc.Players = []launcher.PlayerConfig{{UID: 1}, {UID: 2}}
	sc.Steps = []Step{{Start: &UIDs{All: true}}, {Host: 1}, {Kill: &UIDs{List: []int{2}}},
		{Rejoin: &RejoinStep{UID: 2, KeyOf: 1}}}
	var out strings.Builder
	res, err := Run(context.Background(), sc, Options{RunDir: t.TempDir(), Out: &out, Console: strings.NewReader("")})
	if err != nil {
		t.Fatal(err)
	}
	if res.Pass || !res.NotRunnable || len(res.Failures) != 1 || !strings.Contains(res.Failures[0], "with its own key") {
		t.Fatalf("result %+v", res)
	}
	if strings.Contains(out.String(), "start the game yourself") {
		t.Fatalf("a game was started:\n%s", out.String())
	}
	if !strings.Contains(out.String(), "NOT RUNNABLE") {
		t.Fatalf("output:\n%s", out.String())
	}
}

// The host a scenario's first host step names is the one games of ours are told at their handoff.
func TestPlannedHost(t *testing.T) {
	if h := plannedHost([]Step{{Start: &UIDs{All: true}}, {Host: 3}, {Host: 1}}); h != 3 {
		t.Fatalf("planned host %d", h)
	}
	if h := plannedHost([]Step{{Wait: time.Second}}); h != 0 {
		t.Fatalf("planned host %d without a host step", h)
	}
}

// Every shipped scenario with a rejoin step, its players all made games of ours, either can't hand them over at all (by
// its mode or init file), or runs unless a rejoin takes another player's key or another machine.
func TestShippedRejoinScenariosWithOurEngine(t *testing.T) {
	files, _ := filepath.Glob(filepath.Join("..", "scenarios", "*.yaml"))
	t.Setenv("SCFA_TEST_SERVER", "192.0.2.1:27050")
	t.Setenv("SCFA_TEST_TOKEN_1001", "test-token-one")
	t.Setenv("SCFA_TEST_TOKEN_1002", "test-token-two")
	t.Setenv("SCFA_NETLINK_TEST_SHAPING", "")
	checked := 0
	for _, f := range files {
		sc, err := Load(f)
		if err != nil {
			t.Fatal(err)
		}
		if !slices.ContainsFunc(sc.Steps, func(s Step) bool { return s.Rejoin != nil }) {
			continue
		}
		cfg := sc.Config
		cfg.Game.Launch = seat.LaunchHandoff
		for i := range cfg.Players {
			cfg.Players[i].Launch = ""
			cfg.Players[i].Agent = ""
		}
		cfg.Hub = ""
		cfg.Contract.NoTurn, cfg.ICE.NoTurn = true, true
		cfg.ICE.Adapter = "faf-adapter.exe"
		cfg.RunDir = t.TempDir()
		cfg.HostUID = plannedHost(sc.Steps)
		j, _ := journal.New("", nil)
		l, err := launcher.New(cfg, j)
		if err != nil {
			t.Logf("%s: refused: %v", filepath.Base(f), err)
			checked++
			continue
		}
		refused := notRunnable(sc.Steps, l)
		l.Close()
		foreign := slices.ContainsFunc(sc.Steps, func(s Step) bool {
			return s.Rejoin != nil && (s.Rejoin.KeyOf > 0 || s.Rejoin.Remote)
		})
		if (len(refused) > 0) != foreign {
			t.Errorf("%s: another player's key or machine %v, refused %v", filepath.Base(f), foreign, refused)
			continue
		}
		checked++
	}
	if checked == 0 {
		t.Fatal("no shipped rejoin scenario found")
	}
}
