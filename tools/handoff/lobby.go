package handoff

import (
	"bytes"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"slices"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"

	"faf-main/tools/gpgnet"
)

// Player is one seat's account in the stand-in lobby.
type Player struct {
	ID    int
	Login string
	// InitMode is game_launch's init_mode: 1 opens autolobby.lua (FAF's matchmaker games), 0 the custom lobby.
	InitMode int
	// IceServers and ForceRelay are what the API's ICE session for the game gives this player
	// (/ice/session/game/<uid>, OnlineLauncher.cpp BeginLaunch).
	IceServers []map[string]any
	ForceRelay bool
	// ReplayFile receives the replay the game streams to FAF's replay service; empty: none is kept. A second stream
	// (a game that came back to its match) goes to a file of its own beside it (replayFileOf).
	ReplayFile string

	// Game is every target-game message from this player's game (GameState, IceMsg, GameEnded, Desync, ...).
	Game func(m gpgnet.Message)
	// Sent is every target-game message to it, with the error of a send that failed.
	Sent func(m gpgnet.Message, err error)
	// Event is what the lobby saw this player do: sign in, host, join, close.
	Event func(text string)
	// Connected is the player's lobby connection coming (true, once signed in) and going (false).
	Connected func(up bool)
}

// LobbyOptions configure the stand-in lobby.
type LobbyOptions struct {
	// FirstGameUID is the uid of the first game hosted (the run's game id); later games count up from it.
	FirstGameUID int
	// IceElsewhere takes an IceMsg for a player who isn't in this lobby (a seat behind an ICE adapter).
	IceElsewhere func(from, to int, text string) bool
	// Log is everything else worth a line.
	Log func(text string)
}

// Lobby is a stand-in for FAF's lobby server, the API's ICE sessions and the replay service on 127.0.0.1, as
// src/online/FafServerSession.cpp, OnlineLauncher.cpp and ReplayRelay.cpp speak to them. It signs players in by the
// tokens it issued, hosts and joins games, routes IceMsg between its players by id as FAF's server does
// (gameconnection.py handle_ice_message), and passes every other target-game message to the player's seat. A running
// game keeps the seat of a player whose connection is lost, and restore_game_session gives it back, as FAF's game
// service does (faf-game-service GameMessageHandler.restoreConnectionToGame, GameHandler.removePlayerSession).
type Lobby struct {
	opts LobbyOptions
	ln   net.Listener
	srv  *http.Server

	mu      sync.Mutex
	players map[int]*lobbyPlayer
	tokens  map[string]int
	games   map[int]*lobbyGame
	waiting map[int][]int // game uid -> players whose game_join waits for the host's lobby
	nextUID int
	session int
	closed  bool
}

type lobbyPlayer struct {
	Player
	conn    *Conn
	game    int // the uid of the game it hosts or joined
	issued  int
	replays int // the replay streams it opened
}

type lobbyGame struct {
	uid       int
	title     string
	mod       string
	mapname   string
	host      int    // the hosting player; 0 for one hosted outside the lobby (OpenGame)
	hostLogin string // the outside host's name
	open      bool   // the host's game reached its lobby: joins are answered
	live      bool   // the host's game launched: it is listed as playing, and its players keep their seats
	launched  int64  // when it did, seconds since 1970
	members   []int
}

// NewLobby starts the stand-in lobby on a free port of 127.0.0.1.
func NewLobby(opts LobbyOptions) (*Lobby, error) {
	if opts.FirstGameUID <= 0 {
		opts.FirstGameUID = 100
	}
	ln, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		return nil, err
	}
	l := &Lobby{opts: opts, ln: ln, players: map[int]*lobbyPlayer{}, tokens: map[string]int{},
		games: map[int]*lobbyGame{}, waiting: map[int][]int{}, nextUID: opts.FirstGameUID, session: 1000}
	mux := http.NewServeMux()
	mux.HandleFunc("/lobby", l.serveLobby)
	mux.HandleFunc("/lobby/access", l.serveLobbyAccess)
	mux.HandleFunc("/ice/session/game/", l.serveIceSession)
	mux.HandleFunc("/replay/access", l.serveReplayAccess)
	mux.HandleFunc("/replay/", l.serveReplay)
	l.srv = &http.Server{Handler: mux, ReadHeaderTimeout: 10 * time.Second}
	go func() { _ = l.srv.Serve(ln) }()
	return l, nil
}

// URL is the lobby's HTTP root (the API and the user service).
func (l *Lobby) URL() string { return "http://" + l.ln.Addr().String() }

// WebSocketURL is the lobby connection's address.
func (l *Lobby) WebSocketURL() string { return "ws://" + l.ln.Addr().String() + "/lobby" }

// Env points a game's in-game launcher at this lobby (OnlineLauncher.cpp GameEndpoints, GameLobbySettings; SCFA_
// names win over the FAF_ ones the engine also reads). Every FAF address the engine reads for a handed-over match
// comes from here; the test unique_id stands in for faf-uid, which FafServerSession never sends to faforever.com.
func (l *Lobby) Env() []string {
	root := l.URL()
	ws := "ws://" + l.ln.Addr().String()
	return []string{
		"SCFA_ONLINE_WS=" + l.WebSocketURL(),
		"SCFA_ONLINE_API=" + root,
		"SCFA_ONLINE_USER_SERVICE=" + root,
		"SCFA_ONLINE_OAUTH=" + root + "/oauth",
		"SCFA_ONLINE_CHAT=" + ws + "/chat",
		"SCFA_ONLINE_TEST_UNIQUE_ID=mpemu-test-unique-id",
		// A token file or an autotest in the operator's environment would take the handoff's place.
		"SCFA_ONLINE_ACCESS_TOKEN_FILE=",
		"SCFA_ONLINE_AUTOTEST=",
	}
}

// AddPlayer opens an account. The token source it returns gives a new token on each call, every one signing in
// as this player: the handoff's first and each fresh one the game asks for.
func (l *Lobby) AddPlayer(p Player) (func() string, error) {
	if p.ID <= 0 || p.Login == "" {
		return nil, errors.New("a lobby player needs an id and a login")
	}
	l.mu.Lock()
	defer l.mu.Unlock()
	if _, dup := l.players[p.ID]; dup {
		return nil, fmt.Errorf("player %d is already in the lobby", p.ID)
	}
	l.players[p.ID] = &lobbyPlayer{Player: p}
	id := p.ID
	return func() string {
		raw := make([]byte, 8)
		_, _ = rand.Read(raw)
		l.mu.Lock()
		defer l.mu.Unlock()
		lp := l.players[id]
		lp.issued++
		token := fmt.Sprintf("mpemu-%d-%d-%s", id, lp.issued, hex.EncodeToString(raw))
		l.tokens[token] = id
		return token
	}, nil
}

// OpenGame lists a game hosted outside the lobby (a seat behind FAF's ICE adapter, which speaks GPGNet), open for
// joins at once: the director links the players once each is in its lobby.
func (l *Lobby) OpenGame(uid int, title, mod, mapname, hostLogin string) {
	l.mu.Lock()
	g := &lobbyGame{uid: uid, title: title, mod: mod, mapname: mapname, hostLogin: hostLogin, open: true}
	l.games[uid] = g
	if uid >= l.nextUID {
		l.nextUID = uid + 1
	}
	l.mu.Unlock()
	l.broadcastGames(g)
}

// SignedIn reports whether the player's game holds a lobby connection.
func (l *Lobby) SignedIn(id int) bool {
	l.mu.Lock()
	defer l.mu.Unlock()
	p := l.players[id]
	return p != nil && p.conn != nil
}

// SendGame sends one target-game message to the player's game, as FAF's server sends JoinGame, ConnectToPeer,
// HostGame, DisconnectFromPeer and IceMsg.
func (l *Lobby) SendGame(id int, m gpgnet.Message) error {
	l.mu.Lock()
	p := l.players[id]
	var conn *Conn
	var sent func(gpgnet.Message, error)
	if p != nil {
		conn, sent = p.conn, p.Sent
	}
	l.mu.Unlock()
	if p == nil {
		return fmt.Errorf("no player %d in the lobby", id)
	}
	var err error
	if conn == nil {
		err = fmt.Errorf("player %d's game isn't signed in to the lobby", id)
	} else {
		err = writeJSON(conn, map[string]any{"command": m.Command, "target": "game", "args": wireArgs(m.Args)})
	}
	if sent != nil {
		sent(m, err)
	}
	return err
}

// DeliverIce hands player to the signalling of player from: IceMsg [from, text].
func (l *Lobby) DeliverIce(from, to int, text string) bool {
	return l.SendGame(to, gpgnet.New("IceMsg", from, text)) == nil
}

// Close ends every connection and stops the lobby.
func (l *Lobby) Close() {
	l.mu.Lock()
	l.closed = true
	var conns []*Conn
	for _, p := range l.players {
		if p.conn != nil {
			conns = append(conns, p.conn)
		}
	}
	l.mu.Unlock()
	for _, c := range conns {
		_ = c.Close()
	}
	_ = l.srv.Close()
}

func (l *Lobby) log(text string) {
	if l.opts.Log != nil {
		l.opts.Log(text)
	}
}

func event(p *lobbyPlayer, text string) {
	if p != nil && p.Event != nil {
		p.Event(text)
	}
}

func writeJSON(c *Conn, message any) error {
	b, err := json.Marshal(message)
	if err != nil {
		return err
	}
	return c.WriteText(string(b) + "\n")
}

// wireArgs is a game message's arguments as the lobby's JSON carries them (GameLink.cpp LobbyToLink reads numbers,
// booleans and strings).
func wireArgs(args []any) []any {
	out := make([]any, 0, len(args))
	for _, a := range args {
		switch v := a.(type) {
		case int32, int, int64, string, bool:
			out = append(out, v)
		case gpgnet.Data:
			out = append(out, string(v))
		case []byte:
			out = append(out, string(v))
		default:
			out = append(out, fmt.Sprint(v))
		}
	}
	return out
}

// gameArgs reads target-game arguments back: numbers as int32, as the launcher link has them (GameLink.cpp
// LinkToLobby writes ints and strings).
func gameArgs(raw []any) []any {
	out := make([]any, 0, len(raw))
	for _, a := range raw {
		switch v := a.(type) {
		case json.Number:
			if n, err := v.Int64(); err == nil {
				out = append(out, int32(n))
			} else if f, err := v.Float64(); err == nil {
				out = append(out, int32(f))
			} else {
				out = append(out, v.String())
			}
		case string:
			out = append(out, v)
		case bool:
			if v {
				out = append(out, int32(1))
			} else {
				out = append(out, int32(0))
			}
		default:
			b, _ := json.Marshal(v)
			out = append(out, string(b))
		}
	}
	return out
}

// digits reads a uid the engine writes as a number or as a string of digits.
func digits(v any) (int, bool) {
	switch x := v.(type) {
	case json.Number:
		n, err := x.Int64()
		return int(n), err == nil
	case string:
		n, err := strconv.Atoi(x)
		return n, err == nil
	}
	return 0, false
}

func (l *Lobby) serveLobbyAccess(w http.ResponseWriter, r *http.Request) {
	if _, ok := l.bearer(r); !ok {
		http.Error(w, "unknown token", http.StatusUnauthorized)
		return
	}
	writeHTTPJSON(w, map[string]any{"accessUrl": l.WebSocketURL()})
}

// serveIceSession is the API's ICE session for a game (FAF's CoturnService; OnlineLauncher.cpp BeginLaunch): the
// player's ICE servers, under "servers", and whether only relayed candidates may be used.
func (l *Lobby) serveIceSession(w http.ResponseWriter, r *http.Request) {
	id, ok := l.bearer(r)
	if !ok {
		http.Error(w, "unknown token", http.StatusUnauthorized)
		return
	}
	uid := strings.TrimPrefix(r.URL.Path, "/ice/session/game/")
	l.mu.Lock()
	p := l.players[id]
	servers := p.IceServers
	force := p.ForceRelay
	l.mu.Unlock()
	if servers == nil {
		servers = []map[string]any{}
	}
	event(p, "ICE session for game "+uid)
	writeHTTPJSON(w, map[string]any{"id": "mpemu-" + uid + "-" + strconv.Itoa(id), "forceRelay": force, "servers": servers})
}

// serveReplayAccess is the user service's address of the replay service, for a player whose replay is kept.
func (l *Lobby) serveReplayAccess(w http.ResponseWriter, r *http.Request) {
	id, ok := l.bearer(r)
	if !ok {
		http.Error(w, "unknown token", http.StatusUnauthorized)
		return
	}
	l.mu.Lock()
	keep := l.players[id].ReplayFile != ""
	l.mu.Unlock()
	if !keep {
		http.NotFound(w, r)
		return
	}
	writeHTTPJSON(w, map[string]any{"accessUrl": "ws://" + l.ln.Addr().String() + "/replay/" + strconv.Itoa(id)})
}

// serveReplay takes the replay a game streams (ReplayRelay.cpp: binary frames, opening with "P/<uid>/<name>\0", the
// replay file's bytes after it) into the player's ReplayFile, from its start on every new connection.
func (l *Lobby) serveReplay(w http.ResponseWriter, r *http.Request) {
	id, err := strconv.Atoi(strings.TrimPrefix(r.URL.Path, "/replay/"))
	l.mu.Lock()
	p := l.players[id]
	l.mu.Unlock()
	if err != nil || p == nil || p.ReplayFile == "" {
		http.NotFound(w, r)
		return
	}
	c, err := Upgrade(w, r)
	if err != nil {
		return
	}
	defer c.Close()
	l.mu.Lock()
	p.replays++
	file := replayFileOf(p.ReplayFile, p.replays)
	l.mu.Unlock()
	f, err := os.Create(file)
	if err != nil {
		event(p, "replay file: "+err.Error())
		return
	}
	defer f.Close()
	var head []byte
	inHead := true
	total := 0
	for {
		_, data, err := c.ReadMessage()
		if err != nil {
			break
		}
		if inHead {
			head = append(head, data...)
			if head[0] != 'P' {
				data, inHead = head, false
			} else if end := bytes.IndexByte(head, 0); end >= 0 {
				data, inHead = head[end+1:], false
			} else if len(head) > 4096 {
				data, inHead = head, false // no header after all
			} else {
				continue
			}
		}
		n, _ := f.Write(data)
		total += n
	}
	event(p, fmt.Sprintf("replay kept: %d bytes in %s", total, file))
}

// replayFileOf is the file of a player's nth replay stream: file itself, then <name>-2, <name>-3 and so on.
func replayFileOf(file string, n int) string {
	if n <= 1 {
		return file
	}
	ext := filepath.Ext(file)
	return strings.TrimSuffix(file, ext) + "-" + strconv.Itoa(n) + ext
}

func writeHTTPJSON(w http.ResponseWriter, v any) {
	w.Header().Set("Content-Type", "application/json")
	_ = json.NewEncoder(w).Encode(v)
}

// bearer is the player a request's access token signs in as.
func (l *Lobby) bearer(r *http.Request) (int, bool) {
	token, ok := strings.CutPrefix(r.Header.Get("Authorization"), "Bearer ")
	if !ok {
		return 0, false
	}
	l.mu.Lock()
	defer l.mu.Unlock()
	id, ok := l.tokens[token]
	return id, ok
}

// serveLobby is one game's lobby connection: newline-terminated JSON in text frames, both ways.
func (l *Lobby) serveLobby(w http.ResponseWriter, r *http.Request) {
	c, err := Upgrade(w, r)
	if err != nil {
		return
	}
	var me *lobbyPlayer
	var buffer []byte
	for {
		_, data, err := c.ReadMessage()
		if err != nil {
			break
		}
		buffer = append(buffer, data...)
		for {
			end := bytes.IndexByte(buffer, '\n')
			if end < 0 {
				break
			}
			line := bytes.TrimSpace(buffer[:end])
			buffer = buffer[end+1:]
			if len(line) == 0 {
				continue
			}
			d := json.NewDecoder(bytes.NewReader(line))
			d.UseNumber()
			var msg map[string]any
			if d.Decode(&msg) != nil {
				l.log("lobby: a line that isn't a JSON object")
				continue
			}
			me = l.handle(c, me, msg)
		}
	}
	_ = c.Close()
	if me != nil {
		l.left(me, c)
	}
}

// left is a lobby connection that ended: its player leaves its game, and the game closes when it was the host. A
// running game keeps the player's seat (restore).
func (l *Lobby) left(p *lobbyPlayer, c *Conn) {
	l.mu.Lock()
	if p.conn != c {
		l.mu.Unlock()
		return // signed in again on another connection
	}
	p.conn = nil
	var closing *lobbyGame
	text := "lobby connection closed"
	if g := l.games[p.game]; g != nil && g.live {
		text += fmt.Sprintf("; running game %d keeps the player's seat", g.uid)
	} else {
		closing = l.leaveGame(p)
	}
	l.mu.Unlock()
	l.broadcastGames(closing)
	event(p, text)
	if p.Connected != nil {
		p.Connected(false)
	}
}

// leaveGame takes p out of its game; with l.mu held. It returns the game when it closed.
func (l *Lobby) leaveGame(p *lobbyPlayer) *lobbyGame {
	g := l.games[p.game]
	p.game = 0
	if g == nil {
		return nil
	}
	kept := g.members[:0]
	for _, id := range g.members {
		if id != p.ID {
			kept = append(kept, id)
		}
	}
	g.members = kept
	if g.live {
		if len(kept) > 0 {
			return nil // a running game doesn't need its host
		}
	} else if g.host != p.ID {
		return nil
	}
	delete(l.games, g.uid)
	return g
}

func (l *Lobby) handle(c *Conn, me *lobbyPlayer, msg map[string]any) *lobbyPlayer {
	command, _ := msg["command"].(string)
	if target, _ := msg["target"].(string); target == "game" {
		if me != nil {
			raw, _ := msg["args"].([]any)
			l.fromGame(me, gpgnet.New(command, gameArgs(raw)...))
		}
		return me
	}
	switch command {
	case "ask_session":
		l.mu.Lock()
		l.session++
		n := l.session
		l.mu.Unlock()
		_ = writeJSON(c, map[string]any{"command": "session", "session": n})
	case "auth":
		token, _ := msg["token"].(string)
		return l.signIn(c, token, msg["unique_id"])
	case "ping":
		_ = writeJSON(c, map[string]any{"command": "pong"})
	case "pong":
	default:
		if me == nil {
			l.log("lobby: " + command + " before the sign-in")
			return me
		}
		l.command(c, me, command, msg)
	}
	return me
}

func (l *Lobby) signIn(c *Conn, token string, uniqueID any) *lobbyPlayer {
	l.mu.Lock()
	id, ok := l.tokens[token]
	p := l.players[id]
	var old *Conn
	if ok && p != nil {
		old, p.conn = p.conn, c
	}
	var games []map[string]any
	for _, g := range l.sortedGames() {
		games = append(games, l.gameInfo(g, g.state()))
	}
	l.mu.Unlock()
	if !ok || p == nil {
		_ = writeJSON(c, map[string]any{"command": "authentication_failed", "text": "this test lobby issued no such token"})
		_ = c.Close()
		return nil
	}
	if old != nil {
		// FAF keeps one connection per account and signs the older one out.
		_ = writeJSON(old, map[string]any{"command": "notice", "style": "kick", "text": "signed in elsewhere"})
		_ = old.Close()
	}
	me := map[string]any{"id": p.ID, "login": p.Login, "country": "",
		"ratings": map[string]any{"global": map[string]any{"rating": []float64{1500, 500}, "number_of_games": 0}}}
	_ = writeJSON(c, map[string]any{"command": "welcome", "id": p.ID, "login": p.Login, "me": me})
	_ = writeJSON(c, map[string]any{"command": "player_info", "players": []any{me}})
	if games == nil {
		games = []map[string]any{}
	}
	_ = writeJSON(c, map[string]any{"command": "game_info", "games": games})
	event(p, fmt.Sprintf("signed in as %s (unique_id %v)", p.Login, uniqueID))
	if p.Connected != nil && old == nil {
		p.Connected(true)
	}
	return p
}

func (l *Lobby) command(c *Conn, me *lobbyPlayer, command string, msg map[string]any) {
	switch command {
	case "matchmaker_info":
		_ = writeJSON(c, map[string]any{"command": "matchmaker_info", "queues": []any{}})
	case "game_host":
		// FAF's message broker refuses a request that lacks one of these, and its game service such a title.
		for _, member := range []string{"title", "access", "visibility", "enforce_rating_range", "options", "version"} {
			if _, ok := msg[member]; !ok {
				_ = writeJSON(c, map[string]any{"command": "failed_message", "request_id": msg["request_id"],
					"message": "Invalid message received", "message_key": "message.invalid"})
				event(me, "is refused a game: no "+member)
				return
			}
		}
		title, _ := msg["title"].(string)
		if strings.ContainsFunc(title, func(r rune) bool { return r > 127 }) {
			_ = writeJSON(c, map[string]any{"command": "game_host_failed", "request_id": msg["request_id"],
				"reason": "title_not_ascii"})
			event(me, "is refused a game: its title isn't ASCII")
			return
		}
		mod, _ := msg["mod"].(string)
		mapname, _ := msg["mapname"].(string)
		l.mu.Lock()
		closing := l.leaveGame(me)
		g := &lobbyGame{uid: l.nextUID, title: title, mod: mod, mapname: mapname, host: me.ID, members: []int{me.ID}}
		l.nextUID++
		l.games[g.uid] = g
		me.game = g.uid
		launch := l.gameLaunch(g, me)
		l.mu.Unlock()
		l.broadcastGames(closing)
		event(me, fmt.Sprintf("hosts game %d %q on %s (%s)", g.uid, title, mapname, mod))
		l.broadcastGames(g)
		_ = writeJSON(c, launch)
	case "game_join":
		uid, ok := digits(msg["uid"])
		if !ok {
			_ = writeJSON(c, map[string]any{"command": "notice", "style": "error", "text": "game_join without a uid"})
			return
		}
		l.mu.Lock()
		closing := l.leaveGame(me)
		g := l.games[uid]
		var launch map[string]any
		if g != nil && g.open {
			g.members = append(g.members, me.ID)
			me.game = uid
			launch = l.gameLaunch(g, me)
		} else {
			l.waiting[uid] = append(l.waiting[uid], me.ID)
		}
		l.mu.Unlock()
		l.broadcastGames(closing)
		if launch == nil {
			event(me, fmt.Sprintf("asks to join game %d; waits for its host's lobby", uid))
			return
		}
		event(me, fmt.Sprintf("joins game %d", uid))
		_ = writeJSON(c, launch)
	case "restore_game_session":
		l.restore(c, me, msg)
	case "game_matchmaking":
		_ = writeJSON(c, map[string]any{"command": "notice", "style": "error", "text": "this test lobby has no matchmaker"})
	default:
		event(me, "lobby command not handled: "+command)
	}
}

// restore gives a player whose connection was lost their seat in a running game back (restore_game_session): the
// game's messages reach this connection from now on. FAF says nothing when it did, and why when it didn't.
func (l *Lobby) restore(c *Conn, me *lobbyPlayer, msg map[string]any) {
	uid, ok := digits(msg["game_id"])
	l.mu.Lock()
	g := l.games[uid]
	reason := ""
	switch {
	case !ok || g == nil:
		reason = "game_not_found"
	case !slices.Contains(g.members, me.ID):
		reason = "not_in_game"
	default:
		me.game = uid
	}
	l.mu.Unlock()
	if reason != "" {
		event(me, fmt.Sprintf("isn't given game %d back: %s", uid, reason))
		_ = writeJSON(c, map[string]any{"command": "game_restore_failed", "request_id": msg["request_id"],
			"game_id": uid, "reason": reason})
		return
	}
	event(me, fmt.Sprintf("has its seat in game %d back", uid))
}

// launch is the host's game leaving its lobby: the game runs, and is listed so.
func (l *Lobby) launch(me *lobbyPlayer) {
	l.mu.Lock()
	g := l.games[me.game]
	if g == nil || g.host != me.ID || g.live {
		l.mu.Unlock()
		return
	}
	g.live, g.launched = true, time.Now().Unix()
	l.mu.Unlock()
	l.broadcastGames(g)
}

// ended is a player whose game told FAF that it ended: the player leaves the running game for good, and the others
// are told to drop their link to it.
func (l *Lobby) ended(me *lobbyPlayer) {
	l.mu.Lock()
	var others []int
	if g := l.games[me.game]; g != nil && g.live {
		for _, id := range g.members {
			if p := l.players[id]; id != me.ID && p != nil && p.conn != nil {
				others = append(others, id)
			}
		}
	}
	closing := l.leaveGame(me)
	l.mu.Unlock()
	for _, id := range others {
		_ = l.SendGame(id, gpgnet.New("DisconnectFromPeer", me.ID))
	}
	l.broadcastGames(closing)
}

// fromGame is a target-game message from a player's game: the lobby acts on the game's states and on IceMsg, and the
// seat gets every message.
func (l *Lobby) fromGame(me *lobbyPlayer, m gpgnet.Message) {
	switch m.Command {
	case "GameState":
		switch m.Str(0) {
		case "Lobby":
			l.hostInLobby(me)
		case "Launching":
			l.launch(me)
		case "Ended":
			l.ended(me)
		}
	case "IceMsg":
		l.routeIce(me, m)
	}
	if me.Game != nil {
		me.Game(m)
	}
}

// hostInLobby opens a host's game for joins and answers the joins that waited for it.
func (l *Lobby) hostInLobby(me *lobbyPlayer) {
	type out struct {
		p      *lobbyPlayer
		conn   *Conn
		launch map[string]any
	}
	var sends []out
	l.mu.Lock()
	g := l.games[me.game]
	if g == nil || g.host != me.ID || g.open {
		l.mu.Unlock()
		return
	}
	g.open = true
	for _, id := range l.waiting[g.uid] {
		p := l.players[id]
		if p == nil || p.conn == nil {
			continue
		}
		l.leaveGame(p)
		g.members = append(g.members, id)
		p.game = g.uid
		sends = append(sends, out{p, p.conn, l.gameLaunch(g, p)})
	}
	delete(l.waiting, g.uid)
	l.mu.Unlock()
	for _, s := range sends {
		event(s.p, fmt.Sprintf("joins game %d (its host is in its lobby)", g.uid))
		_ = writeJSON(s.conn, s.launch)
	}
}

// routeIce delivers IceMsg [receiver, text] to the receiver's game as IceMsg [sender, text].
func (l *Lobby) routeIce(me *lobbyPlayer, m gpgnet.Message) {
	to, ok := m.Int(0)
	if !ok || len(m.Args) != 2 {
		event(me, "an IceMsg without a receiver and a text")
		return
	}
	text := m.Str(1)
	l.mu.Lock()
	_, here := l.players[int(to)]
	l.mu.Unlock()
	delivered := false
	if here {
		delivered = l.DeliverIce(me.ID, int(to), text)
	} else if l.opts.IceElsewhere != nil {
		delivered = l.opts.IceElsewhere(me.ID, int(to), text)
	}
	if !delivered {
		event(me, fmt.Sprintf("IceMsg for player %d not delivered", to))
	}
}

// gameLaunch is game_launch for p in g, as FAF's server sends it (FafServerSession / LaunchArgs.cpp ReadGameLaunch);
// with l.mu held.
func (l *Lobby) gameLaunch(g *lobbyGame, p *lobbyPlayer) map[string]any {
	return map[string]any{"command": "game_launch", "uid": g.uid, "mod": g.mod, "name": g.title,
		"args": []string{"/numgames", "0"}, "init_mode": p.InitMode, "game_type": "custom", "rating_type": "global"}
}

// state is a listed game's, as game_info gives it.
func (g *lobbyGame) state() string {
	if g.live {
		return "playing"
	}
	return "open"
}

// gameInfo is one game of game_info; with l.mu held.
func (l *Lobby) gameInfo(g *lobbyGame, state string) map[string]any {
	host := g.hostLogin
	if p := l.players[g.host]; p != nil {
		host = p.Login
	}
	var logins []string
	for _, id := range g.members {
		if p := l.players[id]; p != nil {
			logins = append(logins, p.Login)
		}
	}
	if logins == nil {
		logins = []string{}
	}
	info := map[string]any{"command": "game_info", "uid": g.uid, "title": g.title, "host": host, "mapname": g.mapname,
		"featured_mod": g.mod, "state": state, "visibility": "public", "num_players": len(g.members),
		"max_players": 16, "game_type": "custom", "rating_type": "global", "password_protected": false,
		"sim_mods": map[string]any{}, "teams": map[string]any{"1": logins}}
	if g.live {
		info["launched_at"] = g.launched
	}
	return info
}

func (l *Lobby) sortedGames() []*lobbyGame {
	out := make([]*lobbyGame, 0, len(l.games))
	for _, g := range l.games {
		out = append(out, g)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].uid < out[j].uid })
	return out
}

// broadcastGames tells every signed-in player about g: open or playing while it is listed, closed once it is gone.
func (l *Lobby) broadcastGames(g *lobbyGame) {
	if g == nil {
		return
	}
	l.mu.Lock()
	state := g.state()
	if l.games[g.uid] != g {
		state = "closed"
	}
	info := l.gameInfo(g, state)
	var conns []*Conn
	for _, p := range l.players {
		if p.conn != nil {
			conns = append(conns, p.conn)
		}
	}
	l.mu.Unlock()
	for _, c := range conns {
		_ = writeJSON(c, info)
	}
}
