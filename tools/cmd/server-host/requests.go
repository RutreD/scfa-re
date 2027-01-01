package main

import (
	"crypto/subtle"
	"errors"
	"fmt"
	"log"
	"net"
	"net/http"
	"strconv"
	"strings"
	"time"
)

// Players' requests (public, no admin token): with player hosting on, a player asks for a game on the pool: the map,
// the seats (themselves first, friends, AIs), the settings over the pool's defaults. It starts at once when it fits,
// else waits in the pool's queue. The answer carries a key, the requester's credential for following and cancelling it.

// RequestBody is POST /api/v1/public/requests's body.
type RequestBody struct {
	Player  string         `json:"player"`
	Map     string         `json:"map"`
	Seats   []Seat         `json:"seats"`
	Options map[string]any `json:"options"`
	Code    string         `json:"code"` // the access code, when the pool asks for one
	// FAF's game version that the players have; a host with other game data refuses. 0: they don't say.
	GameVersion int `json:"game_version"`
	// LobbyOnly: only the lobby runs here. Whoever asked starts a game server with its launch and hands the players over
	// (launch.go, the ops handoff and handoff_failed).
	LobbyOnly bool `json:"lobby_only"`
	// Launch is such a lobby's launch, to be played here with no lobby: it says the map, the seats and the options, so
	// those are left out.
	Launch string `json:"launch"`

	// service: asked with the host's own token, by the control service for the players of many rooms.
	service bool
}

// PlayerRequest is one request as the host keeps it.
type PlayerRequest struct {
	ID      string
	Player  string
	key     string
	ip      string
	created time.Time
	ended   time.Time
	state   string // downloading, queued, started, ended, refused, cancelled
	reason  string
	queueID string
	lobbyID string
	// The lobby as it was when it ended, for a lobby the operator has since forgotten.
	last *ClaimLobby
	// While downloading: the map's download from FAF's vault; the request is placed when it ends.
	download *MapDownload
	mapID    string
}

// RequestView is a request as its player sees it.
type RequestView struct {
	ID       string `json:"id"`
	Key      string `json:"key"`
	Player   string `json:"player"`
	State    string `json:"state"` // downloading, queued, starting, lobby, game, ended, refused, cancelled
	Position *int   `json:"position"`
	// While downloading: the map's download from FAF's vault (bytes done and in all; total 0 while unknown).
	Download *DownloadView `json:"download,omitempty"`
	// While queued: what it waits for now (games, cores, memory, network or ports; "" when it fits and starts next).
	WaitingFor *string     `json:"waiting_for"`
	Reason     *string     `json:"reason"`
	Lobby      *ClaimLobby `json:"lobby"`
	Created    string      `json:"created"`
}

// ClaimLobby is a player's lobby as its host player sees it: every human seat's join line to hand out.
type ClaimLobby struct {
	ID      string         `json:"id"`
	Name    string         `json:"name"`
	State   string         `json:"state"`
	Phase   string         `json:"phase"`
	Beat    int            `json:"beat"`
	Tick    int            `json:"tick,omitempty"`
	Map     LobbyMap       `json:"map"`
	Seats   []Seat         `json:"seats"`
	Options map[string]any `json:"options"`
	Port    int            `json:"port"`
	// The placement's warnings, e.g. fewer cores than the game's worst moments need.
	Warnings []Warning `json:"warnings"`
}

const (
	// minPoolPlayers is the human players a player's game needs: our servers host players against players (AI seats
	// may fill the rest), not one player against the AI.
	minPoolPlayers    = 2
	requestsPerMinute = 6
	requestKeep       = 6 * time.Hour // ended requests are forgotten after this
)

// humanSeats counts the seats players take (named, or open for whoever gets the join line).
func humanSeats(seats []Seat) int {
	n := 0
	for _, s := range seats {
		if s.Kind == "human" {
			n++
		}
	}
	return n
}

func terminal(state string) bool {
	return state == "ended" || state == "refused" || state == "cancelled"
}

// setEnded ends a request that hasn't ended yet; the caller holds mu.
func (r *PlayerRequest) setEnded(state, reason string) {
	if terminal(r.state) {
		return
	}
	r.state, r.reason, r.ended = state, reason, time.Now()
}

func claimLobbyOf(l *Lobby) *ClaimLobby {
	return &ClaimLobby{ID: l.ID, Name: l.Name, State: l.State, Phase: l.Phase, Beat: l.Beat, Tick: l.Tick, Map: l.Map, Seats: l.Seats, Options: l.Options,
		Port: l.Port, Warnings: append([]Warning{}, l.Warnings...)}
}

// requestView builds a request's view; the caller holds mu.
func (m *manager) requestView(r *PlayerRequest) *RequestView {
	v := &RequestView{ID: r.ID, Key: r.key, Player: r.Player, State: r.state, Created: r.created.UTC().Format(time.RFC3339)}
	if r.reason != "" {
		reason := r.reason
		v.Reason = &reason
	}
	if r.state == "downloading" && r.download != nil {
		d := r.download.view()
		v.Download = &d
	}
	if r.state == "queued" {
		for _, q := range m.queue {
			if q.requestID == r.ID {
				p := m.positionLocked(q.ID)
				v.Position = &p
			}
		}
	}
	if l, ok := m.lobbies[r.lobbyID]; ok && r.lobbyID != "" {
		v.Lobby = claimLobbyOf(m.snapshot(l))
		if r.state == "started" {
			v.State = "ended"
			if running(l.State) {
				v.State = l.State
			}
		}
	} else if r.last != nil {
		v.Lobby = r.last
	}
	if v.State == "started" { // its lobby is gone from the list
		v.State = "ended"
	}
	return v
}

// requestEnded runs when a request's lobby ends; the caller holds mu.
func (m *manager) requestEnded(l *Lobby) {
	if l.Request == nil {
		return
	}
	r := m.requests[*l.Request]
	if r == nil {
		return
	}
	r.last = claimLobbyOf(m.snapshot(l))
	reason := ""
	if l.State == "failed" {
		reason = "the game's server ended: " + l.Exit
		if l.GameVersion != 0 && m.settings != nil {
			go m.settings.refresh() // its server may have refused game data that changed since the last look
		}
	} else if l.LobbyOnly {
		reason = stoppedBy(l.outDir)
	}
	r.setEnded("ended", reason)
}

// lobbyEnded runs when a lobby's server ends: its request ends, and the queue may start what now fits. The caller
// holds mu.
func (m *manager) lobbyEnded(l *Lobby) {
	m.requestEnded(l)
	m.kick()
}

// allowAttempt counts a public request attempt from ip: at most requestsPerMinute a minute. The caller holds mu.
func (m *manager) allowAttempt(ip string, now time.Time) bool {
	for k, times := range m.rate {
		kept := times[:0]
		for _, t := range times {
			if now.Sub(t) < time.Minute {
				kept = append(kept, t)
			}
		}
		if len(kept) == 0 {
			delete(m.rate, k)
		} else {
			m.rate[k] = kept
		}
	}
	if len(m.rate[ip]) >= requestsPerMinute {
		return false
	}
	m.rate[ip] = append(m.rate[ip], now)
	return true
}

// submitRequest takes a player's request: checks it, queues it on the pool and starts what fits; the answer is the
// request started, queued, or refused.
func (m *manager) submitRequest(body RequestBody, ip string) (*RequestView, int, error) {
	now := time.Now()
	m.mu.Lock()
	allowed := body.service || m.allowAttempt(ip, now)
	pool := m.pool.clone()
	m.mu.Unlock()
	if !allowed {
		return nil, http.StatusTooManyRequests, fmt.Errorf("at most %d requests a minute from one address", requestsPerMinute)
	}
	if !pool.Enabled {
		return nil, http.StatusForbidden, errors.New("player hosting is off on this host")
	}
	if pool.Access == "code" && subtle.ConstantTimeCompare([]byte(strings.TrimSpace(body.Code)), []byte(pool.Code)) != 1 {
		return nil, http.StatusForbidden, errors.New("wrong access code")
	}
	player := strings.TrimSpace(body.Player)
	if player == "" || len(player) > 40 {
		return nil, http.StatusBadRequest, errors.New("player is your name, 1..40 characters")
	}
	if err := validateOptions(body.Options); err != nil {
		return nil, http.StatusBadRequest, err
	}
	if body.GameVersion < 0 {
		return nil, http.StatusBadRequest, errors.New("game_version is FAF's game version, such as 3841")
	}
	if have := m.settings.gameVersion(); body.GameVersion != 0 && have != 0 && have != body.GameVersion {
		return nil, http.StatusConflict, fmt.Errorf("this host has game version %d, and the players have %d", have, body.GameVersion)
	}
	if body.Launch != "" {
		if body.LobbyOnly || body.Map != "" || len(body.Seats) > 0 || len(body.Options) > 0 {
			return nil, http.StatusBadRequest, errors.New("a launch says the map, the seats and the options, and has had its lobby")
		}
		config, err := readLaunch(body.Launch)
		if err != nil {
			return nil, http.StatusBadRequest, err
		}
		if body.Map, body.Seats, body.Options, err = launchGame(config); err != nil {
			return nil, http.StatusBadRequest, err
		}
		if len(body.Seats) == 0 {
			return nil, http.StatusBadRequest, errors.New("the launch has no players")
		}
	}
	seats := append([]Seat(nil), body.Seats...)
	if len(seats) == 0 {
		seats = []Seat{{Kind: "human"}, {Kind: "human"}} // the player and one open seat
	}
	if len(seats) > pool.MaxPlayers {
		return nil, http.StatusBadRequest, fmt.Errorf("player games take up to %d players here, not %d", pool.MaxPlayers, len(seats))
	}
	if seats[0].Kind != "human" {
		return nil, http.StatusBadRequest, errors.New("seat 1 is the requesting player's: a human")
	}
	if humans := humanSeats(seats); humans < minPoolPlayers && body.Launch == "" {
		return nil, http.StatusBadRequest, fmt.Errorf("a game on this server is for %d or more players (AI seats may fill the rest); this one has %d", minPoolPlayers, humans)
	}
	if seats[0].Name == "" {
		seats[0].Name = player
	}
	options := map[string]any{}
	for k, v := range pool.Options {
		if body.Launch == "" { // its lobby had them
			options[k] = v
		}
	}
	for k, v := range body.Options {
		options[k] = v
	}
	req := CreateRequest{Name: player + "'s game", Map: body.Map, Options: options, Seats: seats, Control: "player", Kind: "custom",
		LobbyMinutes: pool.LobbyMinutes, GameVersion: body.GameVersion, LobbyOnly: body.LobbyOnly, launch: body.Launch}
	check := req.clone()
	mp, err := m.validate(&check)
	// A map this host doesn't have may come from FAF's vault: the request waits for its download, then is placed.
	var fetch *MapDownload
	if errors.Is(err, errNoMap) && m.vault != nil {
		if ferr := m.vault.fetchable(body.Map); ferr == nil {
			err = nil
		} else if reVaultFolder.MatchString(strings.ToLower(strings.TrimSpace(body.Map))) {
			err = fmt.Errorf("no map %q on this host, and FAF's vault didn't give it: %v", body.Map, ferr)
		}
	}
	if err != nil {
		return nil, http.StatusBadRequest, err
	}
	if mp.ID != "" {
		if err := poolFits(pool, &req, mp); err != nil {
			return nil, http.StatusBadRequest, err
		}
	}

	m.pumpMu.Lock()
	m.mu.Lock()
	for _, r := range m.requests {
		if body.service || body.Launch != "" {
			break // the service keeps its rooms itself, and a launch's player may still be in their lobby here
		}
		if r.ip == ip && strings.EqualFold(r.Player, player) && !terminal(m.requestView(r).State) {
			m.mu.Unlock()
			m.pumpMu.Unlock()
			return nil, http.StatusConflict, fmt.Errorf("%s already has a request here (%s); cancel it or wait for its game to end", player, r.ID)
		}
	}
	r := &PlayerRequest{ID: "r" + strconv.Itoa(m.nextRequest), Player: player, key: randomHex(16), ip: ip, created: now, state: "queued",
		mapID: strings.ToLower(strings.TrimSpace(body.Map))}
	m.nextRequest++
	m.requests[r.ID] = r
	m.mu.Unlock()
	if mp.ID == "" {
		fetch, err = m.vault.fetch(body.Map)
		if err != nil {
			m.mu.Lock()
			delete(m.requests, r.ID)
			m.mu.Unlock()
			m.pumpMu.Unlock()
			return nil, http.StatusBadRequest, err
		}
		m.mu.Lock()
		r.state, r.download = "downloading", fetch
		v := m.requestView(r)
		m.mu.Unlock()
		m.pumpMu.Unlock()
		log.Printf("request %s from %s (%s): %s isn't here: downloading it from FAF's vault", r.ID, player, ip, r.mapID)
		go m.placeAfterDownload(r, req, fetch)
		return v, http.StatusOK, nil
	}
	v, status, err := m.placeRequestLocked(r, req, pool, true)
	m.pumpMu.Unlock()
	if err != nil {
		return nil, status, err
	}
	switch {
	case v.State == "refused":
		log.Printf("request %s from %s (%s): refused: %s", r.ID, player, ip, r.reason)
	case v.State == "queued" && v.Position != nil:
		log.Printf("request %s from %s (%s): %s queued at %d", r.ID, player, ip, mp.Name, *v.Position)
	default:
		log.Printf("request %s from %s (%s): %s started as lobby %s", r.ID, player, ip, mp.Name, r.lobbyID)
	}
	return v, status, nil
}

// poolFits refuses a game larger than the whole pool, which would wait forever.
func poolFits(pool Pool, req *CreateRequest, mp Map) error {
	if req.LobbyOnly {
		return nil // one core, and a pool has that
	}
	cores := pool.Cores
	if cores == 0 {
		cores = estimateFor(len(req.Seats), mp.KM).SuggestedCores
	}
	if cores > len(pool.CPUs) {
		return fmt.Errorf("this game takes %d cores and the player pool has %d CPUs", cores, len(pool.CPUs))
	}
	return nil
}

// placeAfterDownload places a request once its map's download ends: refused when the map didn't come or doesn't fit
// the game, nothing when the player cancelled meanwhile.
func (m *manager) placeAfterDownload(r *PlayerRequest, req CreateRequest, d *MapDownload) {
	<-d.finished
	if m.mapsChanged != nil {
		m.mapsChanged()
	}
	m.pumpMu.Lock()
	defer m.pumpMu.Unlock()
	m.mu.Lock()
	pool := m.pool.clone()
	if r.state != "downloading" { // cancelled meanwhile
		r.download = nil
		m.mu.Unlock()
		return
	}
	// It stays "downloading" (the download's view at its end) until the queue takes it, so a poll never sees it queued
	// without its place.
	if d.err != nil {
		r.setEnded("refused", "the map didn't come from FAF's vault: "+d.err.Error())
		m.mu.Unlock()
		log.Printf("request %s from %s: refused: %s", r.ID, r.Player, r.reason)
		return
	}
	m.mu.Unlock()
	check := req.clone()
	mp, err := m.validate(&check)
	if err == nil {
		err = poolFits(pool, &req, mp)
	}
	if err == nil && !pool.Enabled {
		err = errors.New("player hosting is off on this host")
	}
	if err != nil {
		m.mu.Lock()
		r.setEnded("refused", err.Error())
		m.mu.Unlock()
		log.Printf("request %s from %s: refused after the map's download: %v", r.ID, r.Player, err)
		return
	}
	v, _, err := m.placeRequestLocked(r, req, pool, false)
	if err != nil {
		m.mu.Lock()
		r.setEnded("refused", err.Error())
		m.mu.Unlock()
		log.Printf("request %s from %s: refused: %v", r.ID, r.Player, err)
		return
	}
	log.Printf("request %s from %s: %s downloaded: %s", r.ID, r.Player, mp.Name, v.State)
}

// placeRequestLocked puts a request on the pool's queue and starts what fits; the caller holds pumpMu (not mu). A
// fresh request the queue can't take is forgotten (the error is the answer); one past the queue's limit ends refused.
func (m *manager) placeRequestLocked(r *PlayerRequest, req CreateRequest, pool Pool, fresh bool) (*RequestView, int, error) {
	q, code, err := m.enqueueLocked(req, "pool", r.ID, r.Player)
	if err != nil {
		if fresh {
			m.mu.Lock()
			delete(m.requests, r.ID)
			m.mu.Unlock()
		}
		return nil, code, err
	}
	r.queueID = q.ID
	m.pumpLocked()
	status := http.StatusOK
	m.mu.Lock()
	q.fresh = false // from now on it has waited
	if r.state == "queued" {
		if pos := m.positionLocked(q.ID); pos > pool.MaxQueue {
			m.removeLocked(q.ID)
			r.setEnded("refused", fmt.Sprintf("no room in the player pool now, and its queue is full (%d waiting)", pool.MaxQueue))
			status = http.StatusConflict
		}
	}
	v := m.requestView(r)
	m.mu.Unlock()
	if v.State == "refused" && status == http.StatusOK {
		status = http.StatusConflict
	}
	return v, status, nil
}

// requestByKey finds a request by id and key; the caller holds mu.
func (m *manager) requestByKey(id, key string) *PlayerRequest {
	r := m.requests[id]
	if r == nil || len(key) == 0 || subtle.ConstantTimeCompare([]byte(r.key), []byte(key)) != 1 {
		return nil
	}
	return r
}

var errNoRequest = errors.New("no request with this id and key")

func (m *manager) getRequest(id, key string) (*RequestView, error) {
	m.mu.Lock()
	r := m.requestByKey(id, key)
	if r == nil {
		m.mu.Unlock()
		return nil, errNoRequest
	}
	v, queueID := m.requestView(r), r.queueID
	m.mu.Unlock()
	if v.State == "queued" {
		if q, ok := m.queueItem(queueID); ok { // the fit check takes mu itself
			waiting := q.WaitingFor
			v.WaitingFor = &waiting
		}
	}
	return v, nil
}

// cancelRequest is the player's cancel: out of the queue, or its lobby stopped before the game starts.
func (m *manager) cancelRequest(id, key string) (*RequestView, int, error) {
	m.pumpMu.Lock()
	m.mu.Lock()
	r := m.requestByKey(id, key)
	if r == nil {
		m.mu.Unlock()
		m.pumpMu.Unlock()
		return nil, http.StatusNotFound, errNoRequest
	}
	view := m.requestView(r)
	switch view.State {
	case "downloading": // the download goes on (the map stays cached); the request ends
		r.setEnded("cancelled", "cancelled by the player")
		v := m.requestView(r)
		m.mu.Unlock()
		m.pumpMu.Unlock()
		log.Printf("request %s cancelled by its player while its map downloaded", r.ID)
		return v, http.StatusOK, nil
	case "queued":
		m.removeLocked(r.queueID)
		r.setEnded("cancelled", "cancelled by the player")
		v := m.requestView(r)
		m.mu.Unlock()
		m.pumpMu.Unlock()
		m.kick()
		log.Printf("request %s cancelled by its player while queued", r.ID)
		return v, http.StatusOK, nil
	case "starting", "lobby":
		lobby := r.lobbyID
		r.setEnded("cancelled", "cancelled by the player")
		m.mu.Unlock()
		m.pumpMu.Unlock()
		log.Printf("request %s cancelled by its player: stopping lobby %s", r.ID, lobby)
		if _, err := m.stop(lobby); err != nil && !errors.Is(err, errNoLobby) {
			return nil, http.StatusInternalServerError, err
		}
		v, _ := m.getRequest(id, key)
		return v, http.StatusOK, nil
	case "game":
		m.mu.Unlock()
		m.pumpMu.Unlock()
		return view, http.StatusConflict, errors.New("the game has started: it ends in the game")
	default:
		m.mu.Unlock()
		m.pumpMu.Unlock()
		return view, http.StatusConflict, fmt.Errorf("this request has already ended (%s)", view.State)
	}
}

// pruneRequests forgets requests that ended long ago.
func (m *manager) pruneRequests(now time.Time) {
	m.mu.Lock()
	defer m.mu.Unlock()
	for id, r := range m.requests {
		if terminal(r.state) && !r.ended.IsZero() && now.Sub(r.ended) > requestKeep {
			delete(m.requests, id)
		}
	}
}

// clientIP is the address a public request came from: the connection's, or behind a proxy on this machine the one
// the proxy saw (the last X-Forwarded-For entry, which the proxy appends).
func clientIP(r *http.Request) string {
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err != nil {
		host = r.RemoteAddr
	}
	if ip := net.ParseIP(host); ip != nil && ip.IsLoopback() {
		if xff := r.Header.Get("X-Forwarded-For"); xff != "" {
			parts := strings.Split(xff, ",")
			if last := strings.TrimSpace(parts[len(parts)-1]); net.ParseIP(last) != nil {
				return last
			}
		}
	}
	return host
}

// mapsInUse is every map id a running lobby, a queued game or a request waiting for its download names: the map cache
// never removes those.
func (m *manager) mapsInUse() map[string]bool {
	m.mu.Lock()
	defer m.mu.Unlock()
	out := map[string]bool{}
	for _, l := range m.lobbies {
		if running(l.State) {
			out[strings.ToLower(l.Map.ID)] = true
		}
	}
	for _, q := range m.queue {
		out[strings.ToLower(q.req.Map)] = true
	}
	for _, r := range m.requests {
		if r.state == "downloading" {
			out[r.mapID] = true
		}
	}
	return out
}
