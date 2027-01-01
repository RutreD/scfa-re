// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Package isolate gives a test game a user profile of its own, so nothing it
// writes (preferences, replays, saved games, screenshots, the shader cache FAF's
// init script empties at each start) reaches the player's files.
//
// /prefs and /savereplay alone don't do that: a game without a replay path
// records over the player's LastGame, and folders come from the system, not from
// LOCALAPPDATA. The system derives them from the profile variable, for 32-bit and
// 64-bit programs alike, so the original game follows it as ours does. Check asks
// the system for the folders with that environment and refuses when one of them
// is not inside the profile. Program then gives it a program folder of its own.
package isolate

import (
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strings"
)

// GameFolder is the game's folder inside the local application data and "My Games".
var GameFolder = filepath.Join("Gas Powered Games", "Supreme Commander Forged Alliance")

// Profile is one test game's private user profile.
type Profile struct{ Root string }

// New makes the profile's folders below root. A root inside the player's own game
// folders is refused.
func New(root string) (*Profile, error) {
	root, err := filepath.Abs(root)
	if err != nil {
		return nil, err
	}
	p := &Profile{Root: root}
	// The folders below as well as the root: a link inside it, or the player's home as the root, leads to their files.
	for _, dir := range append([]string{root}, p.folders()...) {
		if err := notPlayers(dir); err != nil {
			return nil, fmt.Errorf("the test profile: %w", err)
		}
	}
	for _, dir := range p.folders() {
		if err := os.MkdirAll(dir, 0o755); err != nil {
			return nil, err
		}
	}
	real, err := resolved(root)
	if err != nil {
		return nil, err
	}
	for _, dir := range p.folders() {
		if at, err := resolved(dir); err != nil {
			return nil, err
		} else if !inside(at, real) {
			return nil, fmt.Errorf("the test profile's %s leads out of it, to %s", dir, at)
		}
	}
	// Without this file a game of ours follows the public control service. An empty one lists none.
	services := filepath.Join(p.onlineDir(), "control-services.txt")
	if _, err := os.Stat(services); err != nil {
		if err := os.WriteFile(services, nil, 0o644); err != nil {
			return nil, err
		}
	}
	return p, nil
}

func (p *Profile) folders() []string {
	return []string{p.PrefsDir(), p.DocumentsDir(), p.dir("roaming"), p.dir("temp"), p.onlineDir()}
}

// PrefsDir is the folder the game looks for a /prefs name in.
func (p *Profile) PrefsDir() string { return filepath.Join(p.dir("local"), GameFolder) }

// DocumentsDir is the folder of the game's replays, saves and screenshots.
func (p *Profile) DocumentsDir() string {
	return filepath.Join(p.dir("documents"), "My Games", GameFolder)
}

func (p *Profile) onlineDir() string { return filepath.Join(p.dir("local"), "scfa-re", "online") }

// CheckArgs refuses a command line that names a file inside the player's own game
// folders for the game to write.
func CheckArgs(args []string) error {
	for i := 0; i+1 < len(args); i++ {
		switch strings.ToLower(args[i]) {
		case "/savereplay", "/log", "/cachedir", "/rejoinkeyfile":
			if strings.Contains(args[i+1], "://") {
				continue
			}
			if !filepath.IsAbs(args[i+1]) {
				return fmt.Errorf("%s %q is not a full path", args[i], args[i+1])
			}
			if err := notPlayers(args[i+1]); err != nil {
				return fmt.Errorf("%s: %w", args[i], err)
			}
		case "/prefs":
			if strings.ContainsAny(args[i+1], `/\:`) {
				return fmt.Errorf("/prefs %q must be a bare file name: the game ignores a path", args[i+1])
			}
		}
	}
	return nil
}

// HasReplayPath reports whether args name where the game's replay goes.
func HasReplayPath(args []string) bool {
	for i := 0; i+1 < len(args); i++ {
		if strings.EqualFold(args[i], "/savereplay") {
			return true
		}
	}
	return false
}

// Snapshot is what the player's own game folders hold: size and time by path.
type Snapshot map[string]string

// Player lists the player's own game folders.
func Player() Snapshot {
	s := Snapshot{}
	for _, root := range playersFolders() {
		_ = filepath.WalkDir(root, func(path string, d os.DirEntry, err error) error {
			if err != nil || d.IsDir() {
				return nil
			}
			if info, err := d.Info(); err == nil {
				s[path] = fmt.Sprintf("%d bytes, %s", info.Size(), info.ModTime().Format("2006-01-02 15:04:05.000"))
			}
			return nil
		})
	}
	return s
}

// Changes says what differs from before to after, one line a file.
func Changes(before, after Snapshot) []string {
	var out []string
	for path, was := range before {
		if now, ok := after[path]; !ok {
			out = append(out, "removed "+path)
		} else if now != was {
			out = append(out, "changed "+path+": "+was+" -> "+now)
		}
	}
	for path := range after {
		if _, ok := before[path]; !ok {
			out = append(out, "new "+path)
		}
	}
	sort.Strings(out)
	return out
}

// Remove deletes the copied program; what the game wrote stays.
func (p *Profile) Remove() error { return os.RemoveAll(filepath.Join(p.Root, "program")) }

// notPlayers refuses a path in one of the player's own folders, as written or where its links lead.
func notPlayers(path string) error {
	real, err := resolved(path)
	if err != nil {
		return err
	}
	for _, root := range append(playersFolders(), installations()...) {
		at, err := resolved(root)
		if err != nil {
			return err
		}
		if inside(path, root) || inside(real, at) {
			return fmt.Errorf("%s is inside the player's own %s", path, root)
		}
	}
	return nil
}

// resolved is path with every link of the part that exists followed. A link that can't be followed is an error: a
// file made through it would land in a place nobody checked.
func resolved(path string) (string, error) {
	below := ""
	for at := filepath.Clean(path); ; at = filepath.Dir(at) {
		if _, err := os.Lstat(at); err == nil {
			real, err := finalPath(at)
			if err != nil {
				return "", fmt.Errorf("where %s leads can't be checked: %w", at, err)
			}
			return filepath.Join(real, below), nil
		} else if at == filepath.Dir(at) {
			return filepath.Clean(path), nil
		}
		below = filepath.Join(filepath.Base(at), below)
	}
}

// inside reports whether path is root or below it.
func inside(path, root string) bool {
	path, root = filepath.Clean(path), filepath.Clean(root)
	if caseless {
		path, root = strings.ToLower(path), strings.ToLower(root)
	}
	rel, err := filepath.Rel(root, path)
	return err == nil && rel != ".." && !strings.HasPrefix(rel, ".."+string(filepath.Separator))
}
