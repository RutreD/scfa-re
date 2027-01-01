package main

// The master link (docs/servers/MASTER_LINK.md): this service is one operator's control plane under a master server. It signs
// every call with the operator's Ed25519 key (tools/opsig) and only ever calls the master, so the master needs no
// address or credential of the plane's:
//
//   - PUT  /api/v1/planes/<name>                  its regions' capacity, every heartbeat;
//   - GET  /api/v1/planes/<name>/work?wait=<s>    the rooms to launch and the demand per region (long poll);
//   - POST /api/v1/planes/<name>/rooms/<room>     a launched room's join lines, or why it failed.
//
// A room is launched as a player's request on a host of its region with player hosting on, as players' own requests
// are (requests.go), and handed back once its lobby gives each seat a join line.

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"net/http"
	"net/url"
	"slices"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"

	"faf-main/tools/opsig"
)

// MasterConfig is the master server this plane works under.
type MasterConfig struct {
	URL     string   `yaml:"url"`      // the master's root URL; empty: no master
	Name    string   `yaml:"name"`     // this plane's name at the master (the operator's own naming)
	KeyFile string   `yaml:"key_file"` // the operator's Ed25519 private key (control-service keygen)
	Regions []string `yaml:"regions"`  // regions to serve; empty: its hosts' regions
	// HeartbeatSeconds is how often the capacity goes to the master; default 15.
	HeartbeatSeconds float64 `yaml:"heartbeat_seconds"`
	// Lobbies: rooms get a lobby of their own on a server as soon as they are made, and their game starts on a game
	// server when the lobby launches (roomlobby.go).
	Lobbies bool `yaml:"lobbies"`
	// LobbyHosts are the hosts that run those lobbies, and no games; empty: every host runs both.
	LobbyHosts []string `yaml:"lobby_hosts"`

	key ed25519.PrivateKey
}

func (m *MasterConfig) check(c *Config) error {
	if m.URL == "" {
		return nil
	}
	u, err := url.Parse(m.URL)
	if err != nil || (u.Scheme != "http" && u.Scheme != "https") || u.Host == "" {
		return fmt.Errorf("url %q isn't an http(s) URL", m.URL)
	}
	m.URL = strings.TrimRight(m.URL, "/")
	if !nameRe.MatchString(m.Name) {
		return fmt.Errorf("name %q: lowercase letters, digits and dashes, at most 32", m.Name)
	}
	if m.KeyFile == "" {
		return errors.New("key_file is needed (make one with control-service keygen)")
	}
	if m.key, err = opsig.LoadPrivate(c.file(m.KeyFile)); err != nil {
		return err
	}
	if len(m.LobbyHosts) > 0 && !m.Lobbies {
		return errors.New("lobby_hosts needs lobbies: true")
	}
	if m.HeartbeatSeconds <= 0 {
		m.HeartbeatSeconds = 15
	}
	return nil
}

// RegionCapacity is what a plane can take in one region now, as it tells the master.
type RegionCapacity struct {
	Region       string `json:"region"`
	Hosts        int    `json:"hosts"`         // reachable hosts
	FreeGames    int    `json:"free_games"`    // games its player-hosting hosts can start now
	Games        int    `json:"games"`         // games running on them
	Provisioning int    `json:"provisioning"`  // machines being made
	MaxHosts     int    `json:"max_hosts"`     // the most hosts it may run there (0: no provisioning)
	CanProvision bool   `json:"can_provision"` // it makes machines there as demand asks
	// What of Hosts and FreeGames has which of FAF's game versions; a host that doesn't say isn't in it.
	GameVersions []VersionCapacity `json:"game_versions,omitempty"`
	// ProvisionVersion is the game version of the machines it makes; 0: it doesn't say.
	ProvisionVersion int `json:"provision_version,omitempty"`
}

// VersionCapacity is the part of a region's capacity that has one game version.
type VersionCapacity struct {
	Version   int `json:"version"`
	Hosts     int `json:"hosts"`
	FreeGames int `json:"free_games"`
	// Lobbies: a room of this version can have a lobby of its own here.
	Lobbies bool `json:"lobbies,omitempty"`
}

// add counts a host of a game version; games: it takes games, lobbies: it takes rooms' lobbies.
func (rc *RegionCapacity) add(version, free int, games, lobbies bool) {
	if version == 0 {
		return
	}
	at, found := slices.BinarySearchFunc(rc.GameVersions, version, func(v VersionCapacity, want int) int { return v.Version - want })
	if !found {
		rc.GameVersions = slices.Insert(rc.GameVersions, at, VersionCapacity{Version: version})
	}
	if games {
		rc.GameVersions[at].Hosts++
		rc.GameVersions[at].FreeGames += free
	}
	rc.GameVersions[at].Lobbies = rc.GameVersions[at].Lobbies || lobbies
}

// PlaneReport is the heartbeat's body.
type PlaneReport struct {
	Version string           `json:"version"`
	Regions []RegionCapacity `json:"regions"`
}

// Launch is a room the master gives a plane to start.
type Launch struct {
	Room    string         `json:"room"`
	Region  string         `json:"region"`
	Name    string         `json:"name"`
	Map     string         `json:"map"`
	Seats   []seatIn       `json:"seats"`
	Options map[string]any `json:"options"`
	// GameVersion is the players': only a host with that game data may take the room. 0: the master doesn't say.
	GameVersion int `json:"game_version"`
	// Lobby: start only the room's lobby, for the players there are and an open seat for each still to come.
	Lobby bool `json:"lobby"`
}

// Demand is how many rooms of a region and game version wait for a game, launched or not yet.
type Demand struct {
	Region      string `json:"region"`
	GameVersion int    `json:"game_version"` // 0: the master doesn't say
	Rooms       int    `json:"rooms"`        // rooms reserved on this plane in the region, open or launching
	Seats       int    `json:"seats"`
}

// Work is the master's answer to the long poll.
type Work struct {
	Launches []Launch `json:"launches"`
	Demand   []Demand `json:"demand"`
}

// launchRecord is a room this plane launched, kept so a launch the master sends again isn't made twice.
type launchRecord struct {
	Room      string     `json:"room"`
	Host      string     `json:"host"`
	RequestID string     `json:"request_id"`
	Key       string     `json:"key"`
	Reported  bool       `json:"reported"`
	Created   string     `json:"created"`
	Lobby     *roomLobby `json:"lobby,omitempty"` // the request is the room's lobby, not its game
}

type masterLink struct {
	s      *server
	cfg    MasterConfig
	client *http.Client
	poll   *http.Client

	mu       sync.Mutex
	demand   []Demand
	demandAt time.Time // when the master last gave the demand
	status   string    // what the master last said: active, suspended, banned, or refused (a key it no longer takes)
	level    string
	lastErr  string
	inFlight map[string]bool
	stop     context.CancelFunc
	kept     map[string]bool // rooms whose lobby is looked after now (roomlobby.go)
	// reported: rooms this plane answered for lately. A work answer the master computed just before it took the
	// answer may still list the room; launching it again would make a second lobby nobody joins.
	reported map[string]time.Time
	// reportedLobby: that answer was for the room's lobby, so its game may be launched right after it.
	reportedLobby map[string]bool
	// joined is closed by the first heartbeat the master took: the master knows a plane only after its heartbeat,
	// so the work poll waits for it.
	joined   chan struct{}
	joinOnce sync.Once
}

func newMasterLink(s *server, cfg MasterConfig) *masterLink {
	return &masterLink{s: s, cfg: cfg, client: &http.Client{Timeout: 15 * time.Second},
		poll: &http.Client{Timeout: 60 * time.Second}, inFlight: map[string]bool{}, kept: map[string]bool{}, reported: map[string]time.Time{},
		reportedLobby: map[string]bool{}, joined: make(chan struct{})}
}

// call sends a signed request to the master and decodes a JSON answer into out (nil: ignore).
func (m *masterLink) call(ctx context.Context, client *http.Client, method, path string, body any, out any) (int, error) {
	var b []byte
	if body != nil {
		b, _ = json.Marshal(body)
	}
	req, err := http.NewRequestWithContext(ctx, method, m.cfg.URL+path, bytes.NewReader(b))
	if err != nil {
		return 0, err
	}
	if body != nil {
		req.Header.Set("Content-Type", "application/json")
	}
	opsig.Sign(req, m.cfg.key, b, time.Now())
	resp, err := client.Do(req)
	if err != nil {
		return 0, err
	}
	defer resp.Body.Close()
	rb, _ := io.ReadAll(io.LimitReader(resp.Body, 1<<20))
	if resp.StatusCode != http.StatusOK {
		return resp.StatusCode, fmt.Errorf("master answered %d: %s", resp.StatusCode, hostError(rb))
	}
	if out != nil {
		if err := json.Unmarshal(rb, out); err != nil {
			return resp.StatusCode, fmt.Errorf("master's answer: %w", err)
		}
	}
	return resp.StatusCode, nil
}

// capacity is the plane's capacity per region: its reachable hosts, the games their pools can start now and what the
// provisioner is making.
func (m *masterLink) capacity() []RegionCapacity {
	by := map[string]*RegionCapacity{}
	get := func(region string) *RegionCapacity {
		if by[region] == nil {
			by[region] = &RegionCapacity{Region: region}
		}
		return by[region]
	}
	for _, r := range m.cfg.Regions {
		get(r)
	}
	for _, p := range m.s.reg.all() {
		h, _ := p.state()
		if len(m.cfg.Regions) > 0 && !slices.Contains(m.cfg.Regions, h.Region) {
			continue
		}
		rc := get(h.Region)
		if !h.Reachable || m.s.draining(h.Name) {
			continue
		}
		games, lobbies := m.cfg.takes(h.Name)
		if !games {
			if h.PlayerHosting {
				rc.add(h.GameVersion, 0, false, true)
			}
			continue
		}
		rc.Hosts++
		if h.PlayerHosting {
			free := max(h.PoolMaxGames-h.PoolGames-h.PoolQueued, 0)
			rc.Games += h.PoolGames
			rc.FreeGames += free
			rc.add(h.GameVersion, free, true, lobbies)
		}
	}
	if pv := m.s.prov; pv != nil {
		for region, n := range pv.pendingByRegion() {
			if len(m.cfg.Regions) == 0 || slices.Contains(m.cfg.Regions, region) {
				get(region).Provisioning = n
			}
		}
		for _, r := range pv.cfg.Regions {
			if rc := by[r.Region]; rc != nil || len(m.cfg.Regions) == 0 || slices.Contains(m.cfg.Regions, r.Region) {
				rc = get(r.Region)
				rc.MaxHosts, rc.CanProvision, rc.ProvisionVersion = r.MaxHosts, true, r.GameVersion
			}
		}
	}
	out := make([]RegionCapacity, 0, len(by))
	for _, rc := range by {
		out = append(out, *rc)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].Region < out[j].Region })
	return out
}

// mayGrow: the master last said this operator is active (or hasn't answered yet, so a plane starting cold keeps its
// warm spare); a suspended, banned or refused operator's plane makes no new machine.
func (m *masterLink) mayGrow() bool {
	m.mu.Lock()
	defer m.mu.Unlock()
	return m.status == "" || m.status == "active"
}

// Demand is the master's last demand per region; none once the master hasn't answered for demandHold, so a master
// that went away doesn't keep the plane's machines up.
func (m *masterLink) Demand() []Demand {
	m.mu.Lock()
	defer m.mu.Unlock()
	if time.Since(m.demandAt) > demandHold {
		return nil
	}
	return slices.Clone(m.demand)
}

// state is the link as the overview shows it.
func (m *masterLink) state() map[string]any {
	m.mu.Lock()
	defer m.mu.Unlock()
	return map[string]any{"url": m.cfg.URL, "name": m.cfg.Name, "status": m.status, "level": m.level,
		"error": m.lastErr, "demand": slices.Clone(m.demand)}
}

func (m *masterLink) setErr(err error) {
	m.mu.Lock()
	defer m.mu.Unlock()
	if err == nil {
		m.lastErr = ""
	} else {
		m.lastErr = err.Error()
	}
}

// run keeps the heartbeat and the work poll going until ctx ends.
func (m *masterLink) run(ctx context.Context) {
	ctx, stop := context.WithCancel(ctx)
	defer stop()
	m.mu.Lock()
	m.stop = stop
	m.mu.Unlock()
	go m.heartbeats(ctx)
	select {
	case <-ctx.Done():
		return
	case <-m.joined:
	}
	m.keepAll(ctx)
	wait := 5 * time.Second
	for ctx.Err() == nil {
		err := m.workOnce(ctx)
		if err == nil {
			wait = 5 * time.Second
			continue
		}
		if ctx.Err() != nil {
			return
		}
		log.Printf("master %s: work: %v", m.cfg.URL, err)
		m.setErr(err)
		select {
		case <-ctx.Done():
		case <-time.After(wait):
		}
		wait = min(wait*2, time.Minute) // a master that refuses the plane is asked less and less often
	}
}

func (m *masterLink) heartbeats(ctx context.Context) {
	for {
		var ans struct {
			Status    string  `json:"status"`
			Level     string  `json:"level"`
			Heartbeat float64 `json:"heartbeat_seconds"`
		}
		beat := time.Duration(m.cfg.HeartbeatSeconds * float64(time.Second))
		cctx, cancel := context.WithTimeout(ctx, 15*time.Second)
		code, err := m.call(cctx, m.client, http.MethodPut, "/api/v1/planes/"+url.PathEscape(m.cfg.Name),
			PlaneReport{Version: "control-service", Regions: m.capacity()}, &ans)
		cancel()
		m.mu.Lock()
		if err != nil {
			m.lastErr = err.Error()
			switch {
			case strings.Contains(err.Error(), "banned"):
				m.status = "banned"
			case strings.Contains(err.Error(), "suspended"):
				m.status = "suspended"
			case code == http.StatusUnauthorized || code == http.StatusForbidden || code == http.StatusConflict:
				m.status = "refused" // a revoked or unknown key, or a plane name or count the master won't take
			}
		} else {
			if m.status != ans.Status || m.level != ans.Level {
				log.Printf("master %s: plane %s is %s, level %s", m.cfg.URL, m.cfg.Name, ans.Status, ans.Level)
			}
			m.status, m.level, m.lastErr = ans.Status, ans.Level, ""
			m.joinOnce.Do(func() { close(m.joined) })
			if ans.Heartbeat > 0 {
				beat = time.Duration(ans.Heartbeat * float64(time.Second))
			}
		}
		m.mu.Unlock()
		select {
		case <-ctx.Done():
			return
		case <-time.After(beat):
		}
	}
}

// workOnce waits for the master's work and starts every launch it hasn't started yet.
func (m *masterLink) workOnce(ctx context.Context) error {
	var w struct {
		Work
	}
	cctx, cancel := context.WithTimeout(ctx, 55*time.Second)
	defer cancel()
	if _, err := m.call(cctx, m.poll, http.MethodGet, "/api/v1/planes/"+url.PathEscape(m.cfg.Name)+"/work?wait=25", nil, &w); err != nil {
		return err
	}
	m.mu.Lock()
	m.demand, m.demandAt = w.Demand, time.Now()
	m.lastErr = ""
	m.mu.Unlock()
	if m.s.prov != nil {
		m.s.prov.kick()
	}
	for _, l := range w.Launches {
		m.mu.Lock()
		for room, at := range m.reported {
			if time.Since(at) > reportedHold {
				delete(m.reported, room)
				delete(m.reportedLobby, room)
			}
		}
		_, done := m.reported[l.Room]
		done = done && l.Lobby == m.reportedLobby[l.Room]
		busy := m.inFlight[l.Room] || m.kept[l.Room] || done
		if !busy { // marked only by who launches it, as only that takes the mark away
			m.inFlight[l.Room] = true
		}
		m.mu.Unlock()
		if !busy {
			go func(l Launch) {
				defer func() {
					m.mu.Lock()
					delete(m.inFlight, l.Room)
					m.reported[l.Room], m.reportedLobby[l.Room] = time.Now(), l.Lobby
					m.mu.Unlock()
				}()
				m.launch(ctx, l)
			}(l)
		}
	}
	return nil
}

// cancel takes a launched room's request back on its host (out of the queue, or its lobby stopped before the game).
func (m *masterLink) cancel(ctx context.Context, rec *launchRecord) {
	p := m.s.reg.get(rec.Host)
	if p == nil {
		return
	}
	path := "/api/v1/public/requests/" + url.PathEscape(rec.RequestID) + "?key=" + url.QueryEscape(rec.Key)
	if code, resp, err := p.h.call(ctx, http.MethodDelete, path, nil); err != nil || code != http.StatusOK {
		log.Printf("room %s: cancelling request %s on %s: %d %v %s", rec.Room, rec.RequestID, rec.Host, code, err, hostError(resp))
	}
}

// demandHold: how long the master's last demand counts without a new answer.
const demandHold = 2 * time.Minute

// reportedHold is how long a room this plane answered for is not launched again.
const reportedHold = 2 * time.Minute

// launchKey is the store key of a room this plane launched.
func launchKey(room string) string { return "launch:" + room }

// launch starts a room's game (or follows the one started before) and reports its join lines to the master.
func (m *masterLink) launch(ctx context.Context, l Launch) {
	rec, err := m.launchRecordOf(ctx, l)
	if err == nil {
		var join map[string]string
		join, err = m.follow(ctx, rec, l)
		if err == nil && l.Lobby {
			if err = m.lobbyUp(ctx, rec, join); err == nil {
				go m.keep(ctx, rec)
				return
			}
		} else if err == nil {
			err = m.report(ctx, l.Room, map[string]any{"state": "handed", "host": rec.Host, "request": rec.RequestID, "join": join})
			if err == nil {
				log.Printf("room %s: handed to the master on %s (request %s)", l.Room, rec.Host, rec.RequestID)
				return
			}
		}
	}
	log.Printf("room %s: %v", l.Room, err)
	if rec != nil {
		m.cancel(ctx, rec) // no lobby left waiting on the host for players who were told it failed
	}
	_ = m.s.store.Del(ctx, launchKey(l.Room)) // a later launch of this room starts afresh
	if rerr := m.report(ctx, l.Room, map[string]any{"state": "failed", "error": err.Error()}); rerr != nil {
		log.Printf("room %s: reporting the failure: %v", l.Room, rerr)
	}
}

func (m *masterLink) report(ctx context.Context, room string, body map[string]any) error {
	_, err := m.reportState(ctx, room, body)
	return err
}

// reportState reports and answers what the room is at the master now.
func (m *masterLink) reportState(ctx context.Context, room string, body map[string]any) (string, error) {
	cctx, cancel := context.WithTimeout(ctx, 15*time.Second)
	defer cancel()
	var ans struct {
		State string `json:"state"`
	}
	_, err := m.call(cctx, m.client, http.MethodPost, "/api/v1/planes/"+url.PathEscape(m.cfg.Name)+"/rooms/"+url.PathEscape(room), body, &ans)
	return ans.State, err
}

// launchRecordOf is the room's request on a host: the one made before, or a new one on the best host of its region.
func (m *masterLink) launchRecordOf(ctx context.Context, l Launch) (*launchRecord, error) {
	if v, ok, err := m.s.store.Get(ctx, launchKey(l.Room)); err != nil {
		return nil, fmt.Errorf("store: %w", err)
	} else if ok {
		var rec launchRecord
		if json.Unmarshal([]byte(v), &rec) == nil && (rec.Lobby != nil) == l.Lobby {
			return &rec, nil
		}
	}
	if len(l.Seats) == 0 || strings.TrimSpace(l.Map) == "" {
		return nil, errors.New("a room needs a map and players")
	}
	seats := make([]seatIn, len(l.Seats))
	for i, st := range l.Seats {
		st.Kind = cmpOr(st.Kind, "human")
		seats[i] = st
	}
	forward := map[string]any{"player": seats[0].Name, "map": l.Map, "seats": seats, "options": l.Options}
	if l.Lobby {
		forward["lobby_only"] = true
	}
	rec, err := m.place(ctx, l.Region, l.GameVersion, l.Lobby, forward)
	if err != nil {
		return nil, err
	}
	rec.Room = l.Room
	if l.Lobby {
		rec.Lobby = &roomLobby{Region: l.Region, GameVersion: l.GameVersion}
	}
	if err := m.save(ctx, rec); err != nil {
		return nil, err
	}
	log.Printf("room %s: request %s on %s (%s, %d seats, lobby alone: %v)", l.Room, rec.RequestID, rec.Host, l.Map, len(seats), l.Lobby)
	return rec, nil
}

// save keeps a room's record, so a start of this service goes on with it.
func (m *masterLink) save(ctx context.Context, rec *launchRecord) error {
	b, _ := json.Marshal(rec)
	if err := m.s.store.Set(ctx, launchKey(rec.Room), string(b), requestTTL); err != nil {
		return fmt.Errorf("store: %w", err)
	}
	return nil
}

// place sends a player's request to the best host of a region and game version that takes games, or rooms' lobbies.
func (m *masterLink) place(ctx context.Context, region string, version int, lobby bool, forward map[string]any) (*launchRecord, error) {
	type option struct {
		p *poller
		h HostState
	}
	opts := []option{}
	others := []string{}
	for _, p := range m.s.reg.all() {
		h, _ := p.state()
		if games, lobbies := m.cfg.takes(h.Name); (lobby && !lobbies) || (!lobby && !games) {
			continue
		}
		if h.Region != region || !h.Reachable || !h.PlayerHosting || m.s.draining(h.Name) {
			continue
		}
		if version != 0 && h.GameVersion != version {
			others = append(others, fmt.Sprintf("%s has %s", h.Name, versionText(h.GameVersion)))
			continue
		}
		opts = append(opts, option{p, h})
	}
	if len(opts) == 0 && len(others) > 0 {
		return nil, fmt.Errorf("no host of region %s has game version %d: %s", region, version, strings.Join(others, ", "))
	}
	if len(opts) == 0 {
		return nil, fmt.Errorf("no host of region %s takes games now", region)
	}
	sort.SliceStable(opts, func(i, j int) bool {
		a, b := opts[i].h, opts[j].h
		fa, fb := a.PoolMaxGames-a.PoolGames-a.PoolQueued, b.PoolMaxGames-b.PoolGames-b.PoolQueued
		if fa != fb {
			return fa > fb
		}
		return a.Load < b.Load
	})
	var lastErr error
	for _, o := range opts {
		var pool struct {
			Pool struct {
				Access string `json:"access"`
				Code   string `json:"code"`
			} `json:"pool"`
		}
		if err := o.p.h.getJSON(ctx, "/api/v1/pool", &pool); err != nil {
			lastErr = err
			continue
		}
		delete(forward, "code") // another host's
		if pool.Pool.Access == "code" {
			forward["code"] = pool.Pool.Code
		}
		if version != 0 { // the host refuses once more: its data may have changed since it was polled
			forward["game_version"] = version
		}
		body, _ := json.Marshal(forward)
		code, resp, err := o.p.h.call(ctx, http.MethodPost, "/api/v1/public/requests", body)
		if err != nil {
			lastErr = err
			continue
		}
		var doc struct {
			Request struct {
				ID  string `json:"id"`
				Key string `json:"key"`
			} `json:"request"`
		}
		if code != http.StatusOK || json.Unmarshal(resp, &doc) != nil || doc.Request.ID == "" || doc.Request.Key == "" {
			lastErr = fmt.Errorf("host %s: %s", o.p.h.cfg.Name, hostError(resp))
			continue
		}
		o.p.refreshSoon()
		return &launchRecord{Host: o.p.h.cfg.Name, RequestID: doc.Request.ID, Key: doc.Request.Key,
			Created: time.Now().UTC().Format(time.RFC3339)}, nil
	}
	return nil, fmt.Errorf("no host of region %s took the room: %v", region, lastErr)
}

// launchWait is how long a room's request may take to give join lines (a map download or a queue included).
var launchWait = 3 * time.Minute

// hostRequest is a host's answer about a request (server-host's RequestView), as far as a room needs it.
type hostRequest struct {
	State  string  `json:"state"`
	Reason *string `json:"reason"`
	Lobby  *struct {
		ID    string `json:"id"`
		Seats []struct {
			UID  int    `json:"uid"`
			Kind string `json:"kind"`
			Open bool   `json:"open"`
			Join string `json:"join"`
		} `json:"seats"`
	} `json:"lobby"`
}

// over says why a request came to nothing or is done; "" while it goes on.
func (r *hostRequest) over() string {
	switch r.State {
	case "refused", "cancelled", "ended":
		if r.Reason != nil {
			return r.State + ": " + *r.Reason
		}
		return r.State
	}
	return ""
}

// join is the join line of every human seat by its FAF id, once the lobby is up; open: of the open seats too.
func (r *hostRequest) join(open bool) map[string]string {
	out := map[string]string{}
	if r.Lobby == nil || (r.State != "lobby" && r.State != "starting" && r.State != "game") {
		return out
	}
	for _, st := range r.Lobby.Seats {
		if st.Kind == "human" && (open || !st.Open) && st.Join != "" {
			out[strconv.Itoa(st.UID)] = st.Join
		}
	}
	return out
}

// requestOf asks a request's host about it.
func (m *masterLink) requestOf(ctx context.Context, rec *launchRecord) (*hostRequest, error) {
	p := m.s.reg.get(rec.Host)
	if p == nil {
		return nil, fmt.Errorf("host %s is gone", rec.Host)
	}
	var doc struct {
		Request hostRequest `json:"request"`
	}
	path := "/api/v1/public/requests/" + url.PathEscape(rec.RequestID) + "?key=" + url.QueryEscape(rec.Key)
	if err := p.h.getJSON(ctx, path, &doc); err != nil {
		return nil, err
	}
	return &doc.Request, nil
}

// follow waits for the request's lobby and answers each seat's join line by FAF id, once every player of the launch
// has one, and with a lobby alone every open seat too (a room handed back short of a line would leave a player out).
func (m *masterLink) follow(ctx context.Context, rec *launchRecord, l Launch) (map[string]string, error) {
	deadline := time.Now().Add(launchWait)
	want, humans := []string{}, 0
	for _, st := range l.Seats {
		if cmpOr(st.Kind, "human") == "human" {
			humans++
			if st.UID > 0 {
				want = append(want, strconv.Itoa(st.UID))
			}
		}
	}
	for {
		if m.s.reg.get(rec.Host) == nil {
			return nil, fmt.Errorf("host %s is gone", rec.Host)
		}
		state := ""
		r, err := m.requestOf(ctx, rec)
		if err == nil {
			state = r.State
			if why := r.over(); why != "" {
				return nil, fmt.Errorf("the host's request %s", why)
			}
			join := r.join(l.Lobby)
			missing := slices.ContainsFunc(want, func(uid string) bool { return join[uid] == "" })
			if len(join) > 0 && !missing && (!l.Lobby || len(join) >= humans) {
				return join, nil
			}
		}
		if time.Now().After(deadline) {
			if err == nil {
				err = fmt.Errorf("no join lines after %s (state %s)", launchWait, state)
			}
			return nil, err
		}
		select {
		case <-ctx.Done():
			return nil, ctx.Err()
		case <-time.After(2 * time.Second):
		}
	}
}

func versionText(version int) string {
	if version == 0 {
		return "one it doesn't say"
	}
	return strconv.Itoa(version)
}

func cmpOr(a, b string) string {
	if a != "" {
		return a
	}
	return b
}
