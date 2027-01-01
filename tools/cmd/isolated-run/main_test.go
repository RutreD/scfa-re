// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

package main

import (
	"os"
	"path/filepath"
	"runtime"
	"testing"
	"time"
)

// Two games in one profile would share preferences, and the second would write over the first one's replay and log.
func TestAProfileServesOneGame(t *testing.T) {
	program := "/bin/true"
	if runtime.GOOS == "windows" {
		program = filepath.Join(os.Getenv("SystemRoot"), "System32", "where.exe")
	}
	bytes, err := os.ReadFile(program)
	if err != nil {
		t.Skip(err)
	}
	game := filepath.Join(t.TempDir(), filepath.Base(program)) // alone in its folder, all of which is copied
	if err := os.WriteFile(game, bytes, 0o755); err != nil {
		t.Fatal(err)
	}
	root := t.TempDir()
	start := func(check bool) (int, error) {
		return run(root, "", "", "", false, check, time.Minute, []string{game, "/windowed", "1920", "1080"})
	}
	if code, err := start(true); code != 0 || err != nil {
		t.Fatalf("the check alone: %d, %v", code, err)
	}
	if code, err := start(false); code == refused || err != nil {
		t.Fatalf("the first game: %d, %v", code, err)
	}
	if code, err := start(false); code != refused || err == nil {
		t.Fatalf("a second game started in the first one's profile: %d, %v", code, err)
	}
}
