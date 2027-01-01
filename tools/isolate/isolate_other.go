// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

//go:build !windows

package isolate

import (
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"strings"
)

const caseless = false

// The folders src/platform/posix/Win32Shim.cpp gives the engine.
func (p *Profile) dir(kind string) string { return folder(p.Root, runtime.GOOS, kind) }

func folder(home, system, kind string) string {
	switch {
	case kind == "documents":
		return filepath.Join(home, "Documents")
	case kind == "temp":
		return filepath.Join(home, "tmp")
	case system == "darwin":
		return filepath.Join(home, "Library", "Application Support")
	case kind == "roaming":
		return filepath.Join(home, ".config")
	}
	return filepath.Join(home, ".local", "share")
}

// Env is what the game's process needs on top of this one's environment.
func (p *Profile) Env() []string {
	return []string{
		"HOME=" + p.Root, "XDG_DATA_HOME=" + p.dir("local"), "XDG_CONFIG_HOME=" + p.dir("roaming"),
		"XDG_CACHE_HOME=" + filepath.Join(p.Root, ".cache"), "XDG_DOCUMENTS_DIR=" + p.dir("documents"),
		"TMPDIR=" + p.dir("temp"),
	}
}

// A variable for the tests.
var playersFolders = func() []string {
	home, err := os.UserHomeDir()
	if err != nil {
		return nil
	}
	local, documents := folder(home, runtime.GOOS, "local"), folder(home, runtime.GOOS, "documents")
	if data := os.Getenv("XDG_DATA_HOME"); data != "" && runtime.GOOS != "darwin" {
		local = data
	}
	if own := os.Getenv("XDG_DOCUMENTS_DIR"); filepath.IsAbs(own) {
		documents = own
	}
	return []string{
		filepath.Join(local, "Gas Powered Games"), filepath.Join(local, "scfa-re"),
		filepath.Join(documents, "My Games", "Gas Powered Games"),
	}
}

func installations() []string { return nil }

func finalPath(path string) (string, error) { return filepath.EvalSymlinks(path) }

// Program returns exe itself: on these systems a game's folder can be an app
// bundle, and what a game keeps beside itself carries its process id.
func (p *Profile) Program(exe string) (string, error) { return exe, nil }

// Check refuses a profile whose folders can't be written; the engine reads the
// variables of Env itself here.
func (p *Profile) Check(string) error {
	for _, kv := range p.Env() {
		if _, dir, _ := strings.Cut(kv, "="); !inside(dir, p.Root) {
			return fmt.Errorf("the test profile is not used: %s", kv)
		}
	}
	probe := filepath.Join(p.PrefsDir(), ".probe")
	if err := os.WriteFile(probe, nil, 0o644); err != nil {
		return fmt.Errorf("the test profile can't be written: %w", err)
	}
	return os.Remove(probe)
}
