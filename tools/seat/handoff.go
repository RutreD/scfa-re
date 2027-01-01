package seat

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"

	"faf-main/tools/gpgnet"
	"faf-main/tools/handoff"
	"faf-main/tools/journal"
)

// Handoff starts a game of our engine, which has no GPGNet (docs/network/LAUNCHER_HANDOFF.md): the seat serves the
// handoff on 127.0.0.1, starts the game with `/scfahandoff 127.0.0.1:<port> <nonce>` and the run's stand-in lobby in
// its environment, and answers the game's hello with a token for this seat's player and what to do. The game signs
// in to the lobby, hosts or joins the run's game, and runs it as one its in-game launcher started: native peer links
// (Config.Native's ICE servers come from the lobby's ICE session), IceServers and CreateLobby made by the game
// itself. What the director sends the game goes as target-game messages on its lobby connection, in the lobby
// server's form (nativeOutgoing), and what the game sends arrives the same way.
type Handoff struct {
	// Lobby is the run's stand-in lobby; set by the launcher (local seats only).
	Lobby *handoff.Lobby `json:"-"`
	// Host hands over the host intent: a game titled Title on Map. Otherwise the game joins GameUID, the uid the
	// lobby gives the host's game; the lobby holds that game_join until the host's game is in its lobby.
	Host    bool   `json:"host"`
	GameUID int    `json:"gameUid"`
	Title   string `json:"title,omitempty"`
	Map     string `json:"map,omitempty"`
	// Files is the featured mod the game's files are, when its init file doesn't name it (init.lua): handed over
	// as the intent's files.
	Files string `json:"files,omitempty"`
}

// ErrHandoffRejoin refuses the rejoins a handed-over game can't do: it comes back by itself, from what its own
// launcher wrote down of the match (docs/network/LAUNCHER_NATIVE_NETWORK.md, "When the game crashes in a match"), so
// the rig can neither give it another player's key nor leave the start to another machine.
var ErrHandoffRejoin = errors.New("a game started by a handoff comes back to its match by itself, with its own key " +
	"and on this machine: no keyOf, no remote " +
	"(docs/network/LAUNCHER_NATIVE_NETWORK.md, \"When the game crashes in a match\")")

// IsHandoff reports whether this seat's game is started by a handoff.
func (s *Seat) IsHandoff() bool { return s.cfg.Handoff != nil }

// handoffTarget delivers IceMsg from a seat behind an ICE adapter (contract mode) to a handed-over game.
type handoffTarget struct{ s *Seat }

func (t handoffTarget) iceMsg(from int, msg any) bool {
	text, ok := msg.(string)
	if !ok {
		b, err := json.Marshal(msg)
		if err != nil {
			return false
		}
		text = string(b)
	}
	return t.s.cfg.Handoff.Lobby.DeliverIce(from, t.s.cfg.UID, text)
}

// startHandoff opens the seat's lobby account and handoff channel and starts the game on them.
func (s *Seat) startHandoff() error {
	c, h, uid := s.cfg, s.cfg.Handoff, s.cfg.UID
	if h.Lobby == nil {
		return fmt.Errorf("player %d: a handoff needs the run's stand-in lobby (local seats only)", uid)
	}
	if c.Native == nil {
		return fmt.Errorf("player %d: a handed-over game runs native peer links; the seat has no native settings", uid)
	}
	player := handoff.Player{ID: uid, Login: c.Name, IceServers: c.Native.IceServers, ForceRelay: c.Native.ForceRelay,
		Game: s.onHandoffGame,
		Sent: func(m gpgnet.Message, err error) {
			rec := journal.Record{Kind: journal.GpgOut, UID: uid, Command: m.Command, Args: recordArgs(m)}
			if err != nil {
				rec.Text = "send failed: " + err.Error()
			}
			s.emit(rec)
		},
		Event: func(text string) { s.emit(journal.Record{Kind: journal.LobbyEvent, UID: uid, Text: text}) },
		Connected: func(up bool) {
			if up {
				s.emit(journal.Record{Kind: journal.GpgConnect, UID: uid, Text: "lobby connection (handoff)"})
			} else {
				s.emit(journal.Record{Kind: journal.GpgClose, UID: uid, Text: "lobby connection closed"})
			}
		},
	}
	if c.AutoLobby {
		player.InitMode = 1
	}
	if c.SaveReplay {
		// The in-game launcher sends the replay to FAF's replay service in place of /savereplay
		// (LaunchArgs.cpp BuildLaunchArgs): the lobby's replay service keeps it here.
		player.ReplayFile = filepath.Join(c.RunDir, fmt.Sprintf("replay-%d.scfareplay", uid))
	}
	tokens, err := h.Lobby.AddPlayer(player)
	if err != nil {
		return err
	}
	intent := handoff.JoinIntent(h.GameUID)
	if h.Host {
		intent = handoff.HostIntent(h.Title, h.Map)
	}
	intent.Files = h.Files
	ch, err := handoff.Listen(handoff.Options{
		Intent: intent,
		Token:  tokens,
		Hello: func(version string) {
			s.emit(journal.Record{Kind: journal.Handoff, UID: uid, Text: "hello",
				Data: map[string]any{"version": version, "intent": intent}})
		},
		State: func(state, detail string) {
			s.emit(journal.Record{Kind: journal.Handoff, UID: uid, Text: state, Data: map[string]any{"detail": detail}})
		},
		Refused: func(remote, why string) {
			s.emit(journal.Record{Kind: journal.Warn, UID: uid, Text: "handoff refused " + remote + ": " + why})
		},
		Closed: func(err error) {
			text := "closed"
			if err != nil {
				text = "closed: " + err.Error()
			}
			s.emit(journal.Record{Kind: journal.Handoff, UID: uid, Text: text})
		},
	})
	if err != nil {
		return err
	}
	s.mu.Lock()
	s.channel = ch
	s.tokens = tokens
	s.mu.Unlock()
	if c.Native.Bus != nil {
		c.Native.Bus.add(uid, handoffTarget{s})
	}
	return s.startGame(c.launchArgs(ch.Args()), append(h.Lobby.Env(), s.matchFileEnv()))
}

// matchFileEnv gives the seat's game a file of its own for the match it is in (PeerReturn.cpp PEERRETURN_MatchFile):
// one computer's games share the player's, and here every seat is another player.
func (s *Seat) matchFileEnv() string {
	return "SCFA_ONLINE_RUNNING_MATCH=" + filepath.Join(s.cfg.RunDir, fmt.Sprintf("running-match-%d.json", s.cfg.UID))
}

// returnLog names the log of a player's nth return to the match: game-2-rejoin.log, game-2-rejoin2.log.
func returnLog(uid, n int) string {
	if n > 1 {
		return fmt.Sprintf("game-%d-rejoin%d.log", uid, n)
	}
	return fmt.Sprintf("game-%d-rejoin.log", uid)
}

// rejoinHandoff starts the game again as a player does after a crash: from its icon, with nothing about the match on
// the command line. It signs in to the lobby (with a token in a file, in place of the kept sign-in), finds its match
// in the file its first start wrote, and takes the way back as the launcher's button does (SCFA_ONLINE_AUTOTEST).
func (s *Seat) rejoinHandoff() error {
	c, uid := s.cfg, s.cfg.UID
	s.mu.Lock()
	tokens := s.tokens
	if tokens != nil {
		s.returns++
	}
	log := returnLog(uid, s.returns)
	s.mu.Unlock()
	if tokens == nil {
		return fmt.Errorf("player %d was never started", uid)
	}
	tokenFile := filepath.Join(c.RunDir, fmt.Sprintf("token-%d.txt", uid))
	if err := os.WriteFile(tokenFile, []byte(tokens()+"\n"), 0o600); err != nil {
		return err
	}
	args := c.launchArgs(nil)
	for i := range args {
		if args[i] == "/log" && i+1 < len(args) {
			args[i+1] = filepath.Join(c.RunDir, log)
		}
	}
	env := append(c.Handoff.Lobby.Env(), s.matchFileEnv(),
		"SCFA_ONLINE_ACCESS_TOKEN_FILE="+tokenFile, "SCFA_ONLINE_AUTOTEST=return")
	return s.startGame(args, env)
}

// onHandoffGame is one target-game message from the game. The lobby already routed its IceMsg; IceServers and
// CreateLobby the game's own launcher made from game_launch and the ICE session (GameLink.cpp).
func (s *Seat) onHandoffGame(m gpgnet.Message) {
	s.emit(journal.Record{Kind: journal.GpgIn, UID: s.cfg.UID, Command: m.Command, Args: m.Args})
	s.noteFeatures(m)
}

// sendHandoff is Send for a handed-over game: the lobby server's form, on the game's lobby connection.
func (s *Seat) sendHandoff(m gpgnet.Message) error {
	m = s.nativeOutgoing(m)
	s.mu.Lock()
	started := s.channel != nil
	s.mu.Unlock()
	if !started {
		err := fmt.Errorf("player %d was never started", s.cfg.UID)
		s.emit(journal.Record{Kind: journal.GpgOut, UID: s.cfg.UID, Command: m.Command, Args: recordArgs(m),
			Text: "send failed: " + err.Error()})
		return err
	}
	return s.cfg.Handoff.Lobby.SendGame(s.cfg.UID, m) // journaled by the player's Sent
}
