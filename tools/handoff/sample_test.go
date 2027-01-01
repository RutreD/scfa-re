package handoff

import (
	"bufio"
	"encoding/json"
	"net"
	"os"
	"reflect"
	"strings"
	"testing"
	"time"
)

// sampleHandoff is the handoff that the engine's own test plays too (tests/samples/README.md).
func sampleHandoff(t *testing.T) (game, launcher []string) {
	t.Helper()
	data, err := os.ReadFile("../../tests/samples/launcher-handoff.txt")
	if err != nil {
		t.Fatal(err)
	}
	for _, line := range strings.Split(strings.ReplaceAll(string(data), "\r\n", "\n"), "\n") {
		if rest, ok := strings.CutPrefix(line, "> "); ok {
			game = append(game, rest)
		} else if rest, ok := strings.CutPrefix(line, "< "); ok {
			launcher = append(launcher, rest)
		}
	}
	if len(game) != 3 || len(launcher) != 2 {
		t.Fatalf("%d lines of the game and %d of the launcher", len(game), len(launcher))
	}
	return game, launcher
}

// sampleIntent is what the sample's launcher hands over.
var sampleIntent = Intent{Kind: "host", Title: "1v1 no rush", Map: "scmp_009", Mod: "faf", Visibility: "friends",
	Password: "secret", Files: "fafdevelop"}

func parseLine(t *testing.T, line string) map[string]any {
	t.Helper()
	var m map[string]any
	if err := json.Unmarshal([]byte(line), &m); err != nil {
		t.Fatalf("%q: %v", line, err)
	}
	return m
}

// The launcher's side takes the engine's lines and answers with the sample's.
func TestChannelPlaysTheEnginesSample(t *testing.T) {
	game, launcher := sampleHandoff(t)
	ev := newEvents()
	ch, err := Listen(ev.options(sampleIntent, "first-token", "second-token"))
	if err != nil {
		t.Fatal(err)
	}
	defer ch.Close()
	conn, err := net.Dial("tcp", ch.Address())
	if err != nil {
		t.Fatal(err)
	}
	defer conn.Close()
	_ = conn.SetDeadline(time.Now().Add(5 * time.Second))
	// The channel makes its own nonce.
	game[0] = strings.Replace(game[0], "0123456789abcdef0123456789abcdef", ch.Nonce(), 1)
	answers := bufio.NewScanner(conn)
	for i, line := range game {
		if _, err := conn.Write([]byte(line + "\n")); err != nil {
			t.Fatal(err)
		}
		if i == len(launcher) {
			break // the game's last line has no answer
		}
		if !answers.Scan() {
			t.Fatalf("no answer to %s: %v", line, answers.Err())
		}
		if got, want := parseLine(t, answers.Text()), parseLine(t, launcher[i]); !reflect.DeepEqual(got, want) {
			t.Fatalf("the answer to %s is %v, want %v", line, got, want)
		}
	}
	waitFor(t, "the state", func() bool { return len(ev.list(&ev.states)) == 1 })
	if got := ev.list(&ev.states)[0]; got != "signed_in:Alpha" {
		t.Fatalf("state %q", got)
	}
	if got := ev.list(&ev.hello); len(got) != 1 || got[0] != "2026.12.004" {
		t.Fatalf("hello %v", got)
	}
}

// The stand-in for the engine sends the engine's lines and takes the launcher's.
func TestFakeEnginePlaysTheEnginesSample(t *testing.T) {
	game, launcher := sampleHandoff(t)
	ln, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer ln.Close()
	lines := make(chan string, len(game))
	go func() {
		defer close(lines)
		conn, err := ln.Accept()
		if err != nil {
			return
		}
		defer conn.Close()
		sc := bufio.NewScanner(conn)
		for i := 0; i < len(game) && sc.Scan(); i++ {
			lines <- sc.Text()
			if i < len(launcher) {
				_, _ = conn.Write([]byte(launcher[i] + "\n"))
			}
		}
	}()

	nonce, _ := parseLine(t, game[0])["nonce"].(string)
	engine, err := ConnectHandoff(ln.Addr().String(), nonce)
	if err != nil {
		t.Fatal(err)
	}
	defer engine.Close()
	if engine.Token != "first-token" || engine.Intent != sampleIntent {
		t.Fatalf("token %q, intent %+v", engine.Token, engine.Intent)
	}
	if token, err := engine.FreshToken(); err != nil || token != "second-token" {
		t.Fatalf("fresh token %q, %v", token, err)
	}
	if err := engine.Report("signed_in", "Alpha"); err != nil {
		t.Fatal(err)
	}
	for _, line := range game {
		want := parseLine(t, line)
		select {
		case sent := <-lines:
			got := parseLine(t, sent)
			if _, ok := want["version"]; ok && got["version"] != nil {
				got["version"] = want["version"] // it names itself
			}
			if !reflect.DeepEqual(got, want) {
				t.Fatalf("sent %v, want %v", got, want)
			}
		case <-time.After(5 * time.Second):
			t.Fatalf("nothing sent for %s", line)
		}
	}
}
