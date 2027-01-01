package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"net/http"
	"net/url"
	"slices"
	"strconv"
	"strings"
	"time"
)

// Issue #854: a room's lobby is a server of its own (server-host's lobby_only), so players set the game up before a
// game server exists. This service looks after each such lobby. When it launches, the setup becomes a game's request on
// a game host of the room's region; once that game has a join line for every player, the lobby's server tells each of
// them where to go and ends. When no game server can be had, the lobby opens again and says why.

// roomLobby is what a room's record keeps while its lobby is up.
type roomLobby struct {
	Region      string `json:"region"`
	GameVersion int    `json:"game_version"`
	// Launch is the lobby's launch being served (it counts them from 1), Since when it was seen.
	Launch int       `json:"launch,omitempty"`
	Since  time.Time `json:"since,omitzero"`
	// Game is that launch's request on a game host, once one took it.
	Game *launchRecord `json:"game,omitempty"`
	// Failed: the launch came to nothing; the lobby may not have heard it yet.
	Failed string `json:"failed,omitempty"`
	// Told: the lobby is being given its players' places at Game. It may send them there without this service hearing so.
	Told bool `json:"told,omitempty"`
	// Handed: every player was told the way to Game; only the master may not know it yet.
	Handed bool `json:"handed,omitempty"`

	asked time.Time // when a host was last asked to take the game
	heard time.Time // when the lobby's host last answered
	said  time.Time // when the master last heard of the lobby
	// saidStarting: the master then heard that the lobby's launch waits for its game server
	saidStarting bool
}

// sentAway is why a lobby's server ended when its players are on their way to their game (src/server/ServerMain.cpp).
const sentAway = "handed over"

// Variables for the tests.
var (
	// lobbyEvery is how often a lobby is looked at.
	lobbyEvery = 2 * time.Second
	// gameWait is how long a launch may wait for a game server: a machine may have to be made for it. The lobby's
	// server gives up by itself after 10 minutes.
	gameWait = 8 * time.Minute
	// askEvery is how long to wait before the hosts are asked again after none took the game.
	askEvery = 5 * time.Second
	// lobbyLost is how long a lobby's host may not answer before the lobby counts as gone.
	lobbyLost = 2 * time.Minute
	// lobbySay is how often the master hears that a lobby still stands.
	lobbySay = 30 * time.Second
	// endSay is how long the master is told of a lobby's end until it answers.
	endSay = 10 * time.Minute
)

// takes says whether a host takes games and rooms' lobbies.
func (c *MasterConfig) takes(host string) (games, lobbies bool) {
	apart := slices.Contains(c.LobbyHosts, host)
	return !apart, c.Lobbies && (apart || len(c.LobbyHosts) == 0)
}

// takesGames: the host isn't one kept for rooms' lobbies.
func (s *server) takesGames(host string) bool {
	if s.master == nil {
		return true
	}
	games, _ := s.master.cfg.takes(host)
	return games
}

// lobbyUp gives the master the join line of every seat of a room's lobby.
func (m *masterLink) lobbyUp(ctx context.Context, rec *launchRecord, join map[string]string) error {
	state, err := m.reportState(ctx, rec.Room, map[string]any{"state": "lobby", "host": rec.Host, "request": rec.RequestID, "join": join})
	if err != nil {
		return err
	}
	if state != "" && state != "open" {
		return fmt.Errorf("the room is %s", state)
	}
	rec.Reported, rec.Lobby.said = true, time.Now()
	log.Printf("room %s: its lobby is up on %s (request %s, %d seats)", rec.Room, rec.Host, rec.RequestID, len(join))
	m.keepRecord(ctx, rec)
	return nil
}

// keepAll goes on with the lobbies that were up when this service stopped. One the master hasn't heard of is not among
// them: the master sends its launch again.
func (m *masterLink) keepAll(ctx context.Context) {
	keys, err := m.s.store.Keys(ctx, launchKey(""))
	if err != nil {
		log.Printf("rooms' lobbies: %v", err)
	}
	for _, key := range keys {
		v, ok, err := m.s.store.Get(ctx, key)
		var rec launchRecord
		if err == nil && ok && json.Unmarshal([]byte(v), &rec) == nil && rec.Lobby != nil && rec.Reported {
			go m.keep(ctx, &rec)
		}
	}
}

// keep looks after a room's lobby until its players are handed over or it is over.
func (m *masterLink) keep(ctx context.Context, rec *launchRecord) {
	m.mu.Lock()
	busy := m.kept[rec.Room]
	m.kept[rec.Room] = true
	m.mu.Unlock()
	if busy {
		return
	}
	defer func() {
		m.mu.Lock()
		delete(m.kept, rec.Room)
		m.mu.Unlock()
	}()
	rec.Lobby.heard = time.Now()
	var end map[string]any
	var ended time.Time
	for {
		if end == nil {
			end, ended = m.tend(ctx, rec), time.Now()
		}
		if ctx.Err() != nil {
			return
		}
		if end != nil && m.finish(ctx, rec, end, time.Since(ended) > endSay) {
			return
		}
		select {
		case <-ctx.Done():
			return
		case <-time.After(lobbyEvery):
		}
	}
}

// finish tells the master how the lobby ended and forgets it. False: the master didn't answer, so it is told again,
// unless this is the last try.
func (m *masterLink) finish(ctx context.Context, rec *launchRecord, end map[string]any, last bool) bool {
	if err := m.report(ctx, rec.Room, end); err != nil {
		if !last {
			return false
		}
		log.Printf("room %s: reporting its end: %v", rec.Room, err)
	}
	if err := m.s.store.Del(ctx, launchKey(rec.Room)); err != nil {
		log.Printf("room %s: store: %v", rec.Room, err)
	}
	log.Printf("room %s: its lobby on %s is over: %v %v", rec.Room, rec.Host, end["state"], end["error"])
	return true
}

// lobbyStatus is what a lobby's server says of itself.
type lobbyStatus struct {
	Handoff struct {
		State  string `json:"state"` // none, waiting (a launch waits for its game server) or sent
		Launch int    `json:"launch"`
	} `json:"handoff"`
	Seats []struct {
		Joined bool `json:"joined"`
		Gone   bool `json:"gone"`
	} `json:"seats"`
}

// lobbyCall calls the lobby's own API through its host.
func (m *masterLink) lobbyCall(ctx context.Context, rec *launchRecord, lobby, method, sub string, body, out any) error {
	p := m.s.reg.get(rec.Host)
	if p == nil {
		return fmt.Errorf("host %s is gone", rec.Host)
	}
	var b []byte
	if body != nil {
		b, _ = json.Marshal(body)
	}
	code, resp, err := p.h.call(ctx, method, "/api/v1/lobbies/"+url.PathEscape(lobby)+sub, b)
	if err != nil {
		return err
	}
	if code != http.StatusOK {
		return errors.New(hostError(resp))
	}
	if out == nil {
		return nil
	}
	return json.Unmarshal(resp, out)
}

// tend looks at a lobby once and does what is due. Not nil: it is over, and this is what the master hears.
func (m *masterLink) tend(ctx context.Context, rec *launchRecord) map[string]any {
	lobby := rec.Lobby
	over := func(why string, maybeSent bool) map[string]any {
		if maybeSent && lobby.Told && lobby.Game != nil { // the game's own server ends when none of its players comes
			lobby.Handed = true
			m.keepRecord(ctx, rec)
			return nil
		}
		m.dropGame(ctx, rec)
		return map[string]any{"state": "ended", "error": why}
	}
	if lobby.Handed {
		if game, err := m.requestOf(ctx, lobby.Game); err == nil && len(game.join(false)) > 0 {
			return lobby.handed(game.join(false))
		} else if err == nil && game.over() != "" || time.Since(lobby.heard) > lobbyLost {
			return map[string]any{"state": "ended", "error": "its game is over"}
		}
		return nil
	}
	req, err := m.requestOf(ctx, rec)
	if err != nil {
		if time.Since(lobby.heard) > lobbyLost {
			return over(err.Error(), true)
		}
		return nil
	}
	lobby.heard = time.Now()
	if why := req.over(); why != "" {
		return over("the lobby "+why, strings.Contains(why, sentAway))
	}
	if req.Lobby == nil {
		return nil
	}
	var st lobbyStatus
	if err := m.lobbyCall(ctx, rec, req.Lobby.ID, http.MethodGet, "/api/v1/status", nil, &st); err != nil {
		return nil // it is starting or ending: its request says which
	}
	if st.Handoff.State == "sent" && st.Handoff.Launch == lobby.Launch && lobby.Game != nil {
		lobby.Handed = true // the answer that said so was lost
		m.keepRecord(ctx, rec)
		return nil
	}
	starting := st.Handoff.State == "waiting"
	if starting != lobby.saidStarting || time.Since(lobby.said) > lobbySay {
		lobby.said, lobby.saidStarting = time.Now(), starting
		if state, err := m.reportState(ctx, rec.Room, map[string]any{"state": "lobby", "host": rec.Host, "request": rec.RequestID, "starting": starting}); err == nil {
			inside := false
			for _, seat := range st.Seats {
				inside = inside || (seat.Joined && !seat.Gone)
			}
			if state != "" && state != "open" && !inside {
				m.cancel(ctx, rec)
				return over("the room is "+state, false)
			}
		}
	}
	if !starting {
		if lobby.Launch != 0 { // called off: a player left, or it was told that no game server came
			m.dropGame(ctx, rec)
			lobby.Launch, lobby.Failed, lobby.Told = 0, "", false
			m.keepRecord(ctx, rec)
		}
		return nil
	}
	if st.Handoff.Launch != lobby.Launch {
		m.dropGame(ctx, rec)
		lobby.Launch, lobby.Since, lobby.Failed, lobby.Told, lobby.asked = st.Handoff.Launch, time.Now(), "", false, time.Time{}
		m.keepRecord(ctx, rec)
	}
	return m.serveLaunch(ctx, rec, req.Lobby.ID)
}

// serveLaunch brings the lobby's waiting launch one step further: a host for its game, that game's join lines, and
// each player's way there.
func (m *masterLink) serveLaunch(ctx context.Context, rec *launchRecord, id string) map[string]any {
	lobby := rec.Lobby
	if lobby.Failed != "" {
		err := m.lobbyCall(ctx, rec, id, http.MethodPost, "/api/v1/ops/handoff_failed", map[string]any{"count": lobby.Launch, "reason": lobby.Failed}, nil)
		if err != nil {
			log.Printf("room %s: launch %d: telling the lobby: %v", rec.Room, lobby.Launch, err)
		}
		return nil
	}
	fail := func(why string) map[string]any {
		log.Printf("room %s: launch %d has no game server: %s", rec.Room, lobby.Launch, why)
		m.dropGame(ctx, rec)
		lobby.Failed, lobby.Told = "no game server: "+clip(why, 160), false
		m.keepRecord(ctx, rec)
		return nil
	}
	if lobby.Game == nil {
		if time.Since(lobby.asked) < askEvery {
			return nil
		}
		lobby.asked = time.Now()
		var doc struct {
			Launch string `json:"launch"`
		}
		err := m.lobbyCall(ctx, rec, id, http.MethodGet, "/launch", nil, &doc)
		if err == nil {
			lobby.Game, err = m.place(ctx, lobby.Region, lobby.GameVersion, false, map[string]any{"player": "Room " + rec.Room, "launch": doc.Launch})
		}
		if err != nil {
			if time.Since(lobby.Since) > gameWait {
				return fail(err.Error())
			}
			return nil // a machine may be on its way: the room is still in the demand
		}
		lobby.Game.Room = rec.Room
		m.keepRecord(ctx, rec)
		log.Printf("room %s: launch %d plays on %s (request %s)", rec.Room, lobby.Launch, lobby.Game.Host, lobby.Game.RequestID)
	}
	game, err := m.requestOf(ctx, lobby.Game)
	if err == nil && game.over() != "" {
		return fail(game.over())
	}
	join := map[string]string{}
	if err == nil {
		join = game.join(false)
	}
	if len(join) == 0 {
		if time.Since(lobby.Since) > gameWait {
			return fail("its game didn't start in time")
		}
		return nil
	}
	if !lobby.Told {
		lobby.Told = true
		m.keepRecord(ctx, rec)
	}
	for uid, line := range join {
		n, _ := strconv.Atoi(uid)
		address, token := placeOf(line)
		err := m.lobbyCall(ctx, rec, id, http.MethodPost, "/api/v1/ops/handoff",
			map[string]any{"uid": n, "count": lobby.Launch, "address": address, "token": token}, nil)
		if err != nil { // the next look says whether the launch was called off
			log.Printf("room %s: launch %d: player %s: %v", rec.Room, lobby.Launch, uid, err)
			return nil
		}
	}
	lobby.Handed = true
	m.keepRecord(ctx, rec)
	return lobby.handed(join)
}

// handed is what the master hears when the players went to their game.
func (l *roomLobby) handed(join map[string]string) map[string]any {
	return map[string]any{"state": "handed", "host": l.Game.Host, "request": l.Game.RequestID, "join": join}
}

// dropGame takes back the game asked for a launch that isn't served any more.
func (m *masterLink) dropGame(ctx context.Context, rec *launchRecord) {
	if rec.Lobby.Game != nil {
		m.cancel(ctx, rec.Lobby.Game)
		rec.Lobby.Game = nil
	}
}

func (m *masterLink) keepRecord(ctx context.Context, rec *launchRecord) {
	if err := m.save(ctx, rec); err != nil {
		log.Printf("room %s: %v", rec.Room, err)
	}
}

// placeOf reads the server's address and the player's token out of a join line.
func placeOf(line string) (address, token string) {
	words := strings.Fields(line)
	for i := 0; i+1 < len(words); i++ {
		switch words[i] {
		case "/connectserver":
			address = words[i+1]
		case "/servertoken":
			token = words[i+1]
		}
	}
	return address, token
}

// clip shortens a text to at most n bytes at a character's start.
func clip(s string, n int) string {
	for len(s) > n {
		s = strings.ToValidUTF8(s[:n], "")
	}
	return s
}
