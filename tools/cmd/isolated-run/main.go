// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Command isolated-run starts one game, ours or the original, in a user profile
// of its own (tools/isolate): preferences, replays, saved games, logs and the
// shader cache all land below -root, and it
// runs from a copy of its program folder. It refuses to start the game when the
// system would not give it those folders, and says at the end whether the
// player's own game folders changed.
//
//	isolated-run -root <dir> [-prefs <template>] [-steam] [-check] -- <game.exe> /init init_faf.lua ...
//	isolated-run -root <dir> -game <game.exe> -- <recorder or debugger> ... {game} /init init_faf.lua ...
//
// With -game another program starts the game; {game} in its command line becomes the copy to start.
// It adds /savereplay <root>\replay, /log <root>\game.log, /prefs and /nosteam where the
// command line has none, prints "pid <n>" once the game runs, and ends with the game's exit code.
package main

import (
	"flag"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"time"

	"faf-main/tools/isolate"
	"faf-main/tools/procs"
	"faf-main/tools/seat"
)

const refused = 97 // the exit code when no game was started

func main() {
	root := flag.String("root", "", "folder for the game's profile, log and replay; one per game")
	prefs := flag.String("prefs", "", "preferences file to copy into the profile")
	dir := flag.String("dir", "", "working folder (default: the game's)")
	steam := flag.Bool("steam", false, "leave Steam on (/nosteam is not added)")
	check := flag.Bool("check", false, "only prove the isolation, start nothing")
	game := flag.String("game", "", "the game, when the command after -- starts it through another program, where {game} stands for it")
	most := flag.Duration("timeout", 0, "end the game after this time, e.g. 5m")
	flag.Parse()
	if *root == "" || flag.NArg() == 0 {
		flag.Usage()
		os.Exit(refused)
	}
	code, err := run(*root, *prefs, *dir, *game, *steam, *check, *most, flag.Args())
	if err != nil {
		fmt.Fprintln(os.Stderr, "isolated-run: no game started:", err)
	}
	os.Exit(code)
}

func has(args []string, name string) bool {
	for _, a := range args {
		if strings.EqualFold(a, name) {
			return true
		}
	}
	return false
}

// placeholder stands for the game in the command line of the program that starts it.
const placeholder = "{game}"

func run(root, prefs, dir, exe string, steam, check bool, most time.Duration, args []string) (int, error) {
	through := exe != ""
	if !through {
		exe, args = args[0], append([]string{placeholder}, args[1:]...)
	} else if !has(args, placeholder) {
		return refused, fmt.Errorf("with -game the command line needs a %s, or the player's own game would start", placeholder)
	}
	root, err := filepath.Abs(root)
	if err != nil {
		return refused, err
	}
	if exe, err = filepath.Abs(exe); err != nil {
		return refused, err
	}
	if err := seat.CheckNoFullscreen("the command line", args); err != nil {
		return refused, err
	}
	if !has(args, "/windowed") {
		return refused, fmt.Errorf("the command line has no /windowed W H")
	}
	profile, err := isolate.New(filepath.Join(root, "profile"))
	if err != nil {
		return refused, err
	}
	for _, more := range [][]string{
		{"/savereplay", filepath.Join(root, "replay")}, {"/log", filepath.Join(root, "game.log")}, {"/prefs", "test.prefs"},
	} {
		if !has(args, more[0]) {
			args = append(args, more...)
		}
	}
	if !steam && !has(args, "/nosteam") {
		args = append(args, "/nosteam")
	}
	if err := isolate.CheckArgs(args); err != nil {
		return refused, err
	}
	if err := profile.Check(exe); err != nil {
		return refused, err
	}
	if prefs != "" {
		if err := copyPrefs(prefs, args, profile); err != nil {
			return refused, err
		}
	}
	fmt.Println("isolated in", profile.Root)
	if check {
		return 0, nil
	}
	job, err := procs.NewJob()
	if err != nil {
		return refused, err
	}
	defer job.Close()
	// A second game would start with the first one's preferences and write over its replay and log.
	started, err := os.OpenFile(filepath.Join(profile.Root, "started"), os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0o644)
	if err != nil {
		return refused, fmt.Errorf("%s has served a game already, give each game a -root of its own: %w", root, err)
	}
	_ = started.Close()
	// A bare init name is the one beside the game; the game itself runs from a copy.
	for i := 0; i+1 < len(args); i++ {
		if strings.EqualFold(args[i], "/init") && !filepath.IsAbs(args[i+1]) {
			args[i+1] = filepath.Join(filepath.Dir(exe), args[i+1])
		}
	}
	if exe, err = profile.Program(exe); err != nil {
		return refused, err
	}
	for i := range args {
		if args[i] == placeholder {
			args[i] = exe
		}
	}
	defer func() { _ = profile.Remove() }()
	if dir == "" {
		dir = filepath.Dir(exe)
	}
	before := isolate.Player()
	game := exec.Command(args[0], args[1:]...)
	game.Dir, game.Env = dir, append(os.Environ(), profile.Env()...)
	if err := game.Start(); err != nil {
		return refused, err
	}
	_ = job.Assign(game.Process.Pid)
	fmt.Println("pid", game.Process.Pid)
	done := make(chan struct{})
	go func() { _ = game.Wait(); close(done) }()
	if most > 0 {
		select {
		case <-done:
		case <-time.After(most):
			fmt.Println("ended after", most)
			_ = game.Process.Kill()
			<-done
		}
	} else {
		<-done
	}
	changed := isolate.Changes(before, isolate.Player())
	for _, line := range changed {
		fmt.Println("PLAYER'S FILES:", line)
	}
	fmt.Printf("game exit code %d, %d of the player's %d files changed\n", game.ProcessState.ExitCode(), len(changed), len(before))
	return game.ProcessState.ExitCode(), nil
}

func copyPrefs(from string, args []string, profile *isolate.Profile) error {
	name := ""
	for i := 0; i+1 < len(args); i++ {
		if strings.EqualFold(args[i], "/prefs") {
			name = args[i+1]
		}
	}
	in, err := os.Open(from)
	if err != nil {
		return err
	}
	defer in.Close()
	out, err := os.Create(filepath.Join(profile.PrefsDir(), name))
	if err != nil {
		return err
	}
	if _, err := io.Copy(out, in); err != nil {
		_ = out.Close()
		return err
	}
	return out.Close()
}
