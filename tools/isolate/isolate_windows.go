// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

package isolate

import (
	"debug/pe"
	"encoding/base64"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"unicode/utf16"

	"golang.org/x/sys/windows"
)

const caseless = true

func (p *Profile) dir(kind string) string {
	switch kind {
	case "local":
		return filepath.Join(p.Root, "AppData", "Local")
	case "roaming":
		return filepath.Join(p.Root, "AppData", "Roaming")
	case "documents":
		return filepath.Join(p.Root, "Documents")
	}
	return filepath.Join(p.Root, "AppData", "Local", "Temp")
}

// Env is what the game's process needs on top of this one's environment.
func (p *Profile) Env() []string {
	drive := filepath.VolumeName(p.Root)
	return []string{
		"USERPROFILE=" + p.Root, "HOMEDRIVE=" + drive, "HOMEPATH=" + strings.TrimPrefix(p.Root, drive),
		"LOCALAPPDATA=" + p.dir("local"), "APPDATA=" + p.dir("roaming"),
		"TEMP=" + p.dir("temp"), "TMP=" + p.dir("temp"),
	}
}

// A variable for the tests.
var playersFolders = func() []string {
	var out []string
	add := func(id *windows.KNOWNFOLDERID, below string) {
		if dir, err := windows.KnownFolderPath(id, 0); err == nil {
			out = append(out, filepath.Join(dir, below))
		}
	}
	add(windows.FOLDERID_LocalAppData, "Gas Powered Games")
	add(windows.FOLDERID_LocalAppData, "scfa-re")
	add(windows.FOLDERID_Documents, filepath.Join("My Games", "Gas Powered Games"))
	return out
}

// installations are where FAF's client keeps the games it starts.
func installations() []string {
	if data := os.Getenv("ProgramData"); data != "" {
		return []string{filepath.Join(data, "FAForever")}
	}
	return nil
}

// finalPath asks the system where path leads: filepath.EvalSymlinks doesn't follow a junction.
func finalPath(path string) (string, error) {
	name, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return "", err
	}
	const share = windows.FILE_SHARE_READ | windows.FILE_SHARE_WRITE | windows.FILE_SHARE_DELETE
	h, err := windows.CreateFile(name, 0, share, nil, windows.OPEN_EXISTING, windows.FILE_FLAG_BACKUP_SEMANTICS, 0)
	if err != nil {
		return "", err
	}
	defer func() { _ = windows.CloseHandle(h) }()
	buf := make([]uint16, windows.MAX_LONG_PATH)
	n, err := windows.GetFinalPathNameByHandle(h, &buf[0], uint32(len(buf)), 0)
	if err != nil {
		return "", err
	}
	if int(n) >= len(buf) {
		return "", fmt.Errorf("the path has %d characters", n)
	}
	real := windows.UTF16ToString(buf[:n])
	if share, ok := strings.CutPrefix(real, `\\?\UNC\`); ok {
		return `\\` + share, nil
	}
	return strings.TrimPrefix(real, `\\?\`), nil
}

// Program copies the game with its libraries and packages into the profile and
// returns the copy to start: a game writes replay keyframes, crash dumps and its
// diagnostics beside itself. Init files aren't copied, as they find FAF's files
// from their own folder; name them with a full path.
func (p *Profile) Program(exe string) (string, error) {
	from := filepath.Dir(exe)
	to := filepath.Join(p.Root, "program", filepath.Base(from))
	entries, err := os.ReadDir(from)
	if err != nil {
		return "", err
	}
	if err := os.MkdirAll(to, 0o755); err != nil {
		return "", err
	}
	for _, e := range entries {
		name := e.Name()
		source, target := filepath.Join(from, name), filepath.Join(to, name)
		switch ext := strings.ToLower(filepath.Ext(name)); {
		case e.IsDir() && (strings.EqualFold(name, "fafengine") || strings.EqualFold(name, "scfa")):
			if err := os.CopyFS(target, os.DirFS(source)); err != nil && !os.IsExist(err) {
				return "", err
			}
		case !e.IsDir() && (strings.EqualFold(name, filepath.Base(exe)) || ext == ".dll" || ext == ".nx2"):
			if err := copyOnce(source, target); err != nil {
				return "", err
			}
		}
	}
	return filepath.Join(to, filepath.Base(exe)), nil
}

// copyOnce leaves a copy that a running game of the same profile already uses.
func copyOnce(source, target string) error {
	in, err := os.Open(source)
	if err != nil {
		return err
	}
	defer in.Close()
	if is, err := in.Stat(); err != nil {
		return err
	} else if was, err := os.Stat(target); err == nil && was.Size() == is.Size() && !was.ModTime().Before(is.ModTime()) {
		return nil
	}
	out, err := os.Create(target)
	if err != nil {
		return err
	}
	if _, err := io.Copy(out, in); err != nil {
		_ = out.Close()
		return err
	}
	return out.Close()
}

// askFolders asks for the player's folders by the system call the game itself makes (SHGetFolderPath).
const askFolders = `$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
foreach($f in 'MyDocuments','ApplicationData','LocalApplicationData'){"$([IntPtr]::Size*8) $f $([Environment]::GetFolderPath($f))"}`

// Check starts a program as wide as exe (32 or 64 bits) with the profile's
// environment and refuses unless the system gives it the profile's folders.
func (p *Profile) Check(exe string) error {
	bits, folder := "64", "System32"
	if file, err := pe.Open(exe); err != nil {
		return fmt.Errorf("isolation of %s can't be checked: %w", exe, err)
	} else {
		if file.Machine == pe.IMAGE_FILE_MACHINE_I386 {
			bits, folder = "32", "SysWOW64"
		}
		_ = file.Close()
	}
	var raw []byte
	for _, u := range utf16.Encode([]rune(askFolders)) {
		raw = append(raw, byte(u), byte(u>>8))
	}
	shell := filepath.Join(os.Getenv("SystemRoot"), folder, "WindowsPowerShell", "v1.0", "powershell.exe")
	cmd := exec.Command(shell, "-NoProfile", "-NonInteractive", "-EncodedCommand", base64.StdEncoding.EncodeToString(raw))
	cmd.Env = append(os.Environ(), p.Env()...)
	text, err := cmd.Output()
	if err != nil {
		return fmt.Errorf("isolation can't be checked: %w", err)
	}
	want := map[string]string{"MyDocuments": p.dir("documents"), "ApplicationData": p.dir("roaming"), "LocalApplicationData": p.dir("local")}
	for _, line := range strings.Split(strings.ReplaceAll(string(text), "\r", ""), "\n") {
		f := strings.SplitN(line, " ", 3)
		if len(f) != 3 || want[f[1]] == "" {
			continue
		}
		if f[0] != bits || !strings.EqualFold(filepath.Clean(f[2]), want[f[1]]) {
			return fmt.Errorf("the test profile is not used: the system answers %q for a %s-bit program, not %s", f[2], f[0], want[f[1]])
		}
		delete(want, f[1])
	}
	if len(want) != 0 {
		return fmt.Errorf("isolation can't be checked: no answer for the folders %v in %q", want, text)
	}
	return nil
}
