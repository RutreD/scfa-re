// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

package isolate

import (
	"os"
	"os/exec"
	"path/filepath"
	"reflect"
	"strings"
	"testing"
)

func TestTheSystemGivesTheProfilesFolders(t *testing.T) {
	p, err := New(filepath.Join(t.TempDir(), "a profile"))
	if err != nil {
		t.Fatal(err)
	}
	self, _ := os.Executable()
	if err := p.Check(self); err != nil {
		t.Fatal(err)
	}
	for _, kv := range p.Env() {
		name, value, _ := strings.Cut(kv, "=")
		if name != "HOMEDRIVE" && name != "HOMEPATH" && !inside(value, p.Root) {
			t.Errorf("%s is outside the profile", kv)
		}
	}
	if b, err := os.ReadFile(filepath.Join(p.onlineDir(), "control-services.txt")); err != nil || len(b) != 0 {
		t.Errorf("an isolated game would follow the public control service: %q %v", b, err)
	}
}

func TestAProgramThatCantBeCheckedIsRefused(t *testing.T) {
	if !caseless {
		t.Skip("only Windows asks a program of the game's width")
	}
	p, err := New(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	if err := p.Check(filepath.Join(t.TempDir(), "missing.exe")); err == nil {
		t.Fatal("a missing game passed the check")
	}
}

func TestThePlayersFoldersAreRefused(t *testing.T) {
	roots := playersFolders()
	if len(roots) != 3 {
		t.Fatalf("the player's folders: %v", roots)
	}
	for _, root := range roots {
		if _, err := New(filepath.Join(root, "x")); err == nil {
			t.Errorf("a profile inside %s was made", root)
		}
		for _, option := range []string{"/savereplay", "/log", "/cachedir"} {
			if CheckArgs([]string{option, filepath.Join(root, "replays", "LastGame")}) == nil {
				t.Errorf("%s into %s passed", option, root)
			}
		}
	}
	for _, root := range installations() {
		if _, err := New(filepath.Join(root, "x")); err == nil {
			t.Errorf("a profile inside %s was made", root)
		}
	}
	for _, args := range [][]string{{"/savereplay", "LastGame"}, {"/prefs", filepath.Join("a", "b.prefs")}} {
		if CheckArgs(args) == nil {
			t.Errorf("%v passed", args)
		}
	}
	if err := CheckArgs([]string{"/savereplay", "gpgnet://127.0.0.1:1/2/a.SCFAreplay", "/log", filepath.Join(t.TempDir(), "g.log")}); err != nil {
		t.Error(err)
	}
}

// link makes a folder link as a player has them: a junction on Windows, which needs no rights, else a symbolic link.
func link(t *testing.T, at, to string) {
	t.Helper()
	if !caseless {
		if err := os.Symlink(to, at); err != nil {
			t.Fatal(err)
		}
	} else if out, err := exec.Command("cmd", "/c", "mklink", "/J", at, to).CombinedOutput(); err != nil {
		t.Fatalf("%v: %s", err, out)
	}
}

func TestALinkIntoThePlayersFoldersIsRefused(t *testing.T) {
	home := t.TempDir()
	own, saved := filepath.Join(home, "own"), playersFolders
	playersFolders = func() []string { return []string{own} }
	defer func() { playersFolders = saved }()
	if err := os.MkdirAll(filepath.Join(own, "replays"), 0o755); err != nil {
		t.Fatal(err)
	}
	at := filepath.Join(home, "test")
	link(t, at, filepath.Join(own, "replays"))
	for _, path := range []string{filepath.Join(at, "LastGame"), filepath.Join(at, "new", "a.log")} {
		if CheckArgs([]string{"/savereplay", path}) == nil {
			t.Errorf("%s leads into the player's folder and passed", path)
		}
	}
	if _, err := New(filepath.Join(at, "profile")); err == nil {
		t.Error("a profile behind the link was made")
	}
	if left, _ := os.ReadDir(filepath.Join(own, "replays")); len(left) != 0 {
		t.Errorf("the refused profile left %v in the player's folder", left)
	}
	// Also a link further down, to any other place, and one that leads nowhere.
	other := filepath.Join(home, "other")
	_ = os.MkdirAll(other, 0o755)
	root := filepath.Join(home, "root")
	first, err := New(root)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.RemoveAll(first.dir("documents")); err != nil {
		t.Fatal(err)
	}
	link(t, first.dir("documents"), other)
	if _, err := New(root); err == nil {
		t.Error("a profile whose documents lead out of it was made")
	}
	_ = os.RemoveAll(other)
	if _, err := New(root); err == nil {
		t.Error("a profile whose documents lead nowhere was made")
	}
}

// The player's home as the root has their own folders where the profile's would be.
func TestThePlayersHomeIsRefused(t *testing.T) {
	home := t.TempDir()
	p, saved := &Profile{Root: home}, playersFolders
	playersFolders = func() []string { return []string{p.PrefsDir()} }
	defer func() { playersFolders = saved }()
	if _, err := New(home); err == nil {
		t.Error("the player's home was taken for a test profile")
	}
	if _, err := os.Stat(p.PrefsDir()); err == nil {
		t.Error("the refused profile made folders")
	}
}

func TestChangesNamesEachFile(t *testing.T) {
	got := Changes(Snapshot{"a": "1", "b": "1", "c": "1"}, Snapshot{"a": "1", "b": "2", "d": "1"})
	if want := []string{"changed b: 1 -> 2", "new d", "removed c"}; !reflect.DeepEqual(got, want) {
		t.Fatal(got)
	}
}

// The game runs from a copy, with what it loads beside itself and nothing else, and a second start keeps that copy.
func TestTheGameRunsFromACopy(t *testing.T) {
	if !caseless {
		t.Skip("only Windows games run from a copy")
	}
	bin := filepath.Join(t.TempDir(), "bin_x64")
	files := map[string]string{"game.exe": "g", "a.dll": "a", "scfa-ui.nx2": "u", "init_faf.lua": "i", "other.exe": "o",
		filepath.Join("fafengine", "lua", "x.lua"): "x"}
	for name, text := range files {
		_ = os.MkdirAll(filepath.Dir(filepath.Join(bin, name)), 0o755)
		if err := os.WriteFile(filepath.Join(bin, name), []byte(text), 0o644); err != nil {
			t.Fatal(err)
		}
	}
	p, err := New(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	for start := 1; start <= 2; start++ {
		exe, err := p.Program(filepath.Join(bin, "game.exe"))
		if err != nil || !inside(exe, p.Root) {
			t.Fatalf("start %d: %s, %v", start, exe, err)
		}
		for name, text := range files {
			b, err := os.ReadFile(filepath.Join(filepath.Dir(exe), name))
			if left := name == "init_faf.lua" || name == "other.exe"; left != (err != nil) || !left && string(b) != text {
				t.Errorf("start %d, %s: %q %v", start, name, b, err)
			}
		}
	}
	if err := p.Remove(); err != nil || !exists(filepath.Join(bin, "game.exe")) || exists(filepath.Join(p.Root, "program")) {
		t.Errorf("after Remove: %v", err)
	}
}

func exists(path string) bool { _, err := os.Stat(path); return err == nil }
