package main

// Self-registration (docs/servers/CONTROL_SERVICE.md "Registration"): server hosts run by operators the configuration names
// register themselves with an operator key and keep their entry alive by registering again (a heartbeat); the service
// then follows them as it follows the configured hosts. Signed-in players list the games their own game hosts (a
// player-hosted server game) the same way. An entry nobody renewed for three heartbeats is dropped.

import (
	"context"
	"crypto/rand"
	"crypto/subtle"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"net"
	"net/http"
	"net/netip"
	"net/url"
	"slices"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

// RegisteredHost is a host that registered itself: its poller's settings and who runs it.
type registeredHost struct {
	cfg      HostConfig
	operator string
	seen     time.Time
}

// PlayerGame is a game a player's own game hosts, as the player's game lists it.
type PlayerGame struct {
	ID         string `json:"id"`
	Name       string `json:"name"`
	Map        string `json:"map"`
	Address    string `json:"address"` // host:port the players' games connect to
	Region     string `json:"region,omitempty"`
	Version    string `json:"version,omitempty"` // the game's version: players need the same
	Players    int    `json:"players"`
	MaxPlayers int    `json:"max_players"`
	Password   bool   `json:"password"`   // joining needs the code the host gives out
	OpenSeats  int    `json:"open_seats"` // join lines left to claim
	State      string `json:"state"`      // lobby or playing
	HostUID    int    `json:"host_uid"`
	HostName   string `json:"host_name"`
	Created    string `json:"created"`
	Seen       string `json:"seen"`

	seen   time.Time
	code   string         // the join code a claim must carry, when the host set one
	seats  []string       // the free seats' join lines the host offered, not claimed yet
	claims map[int]string // FAF id -> the join line it claimed

	// Issue #802: where the host's server and the players who claimed a seat can be reached from outside, handed only
	// to each other, so both sides can send at once and open their routers. Never listed.
	punch  []string         // the server's outside addresses
	lan    []string         // its address in its own network, for a player behind the same router
	from   string           // the address the host's listing came from
	peers  map[int]seatPeer // FAF id -> where that player's game is
	listed string           // the listing as last published, without its time
}

// seatPeer is where a player who claimed a seat waits for the host's server, as their game last said.
type seatPeer struct {
	at    []string
	seen  time.Time
	named map[string]bool // every address this player gave for the game, maxNamed at most
}

// A joining game repeats its claim every 2 s until it is connected; one that went quiet is no longer handed out.
const peerFresh = 10 * time.Second

// The host's server sends datagrams to the addresses a player names, and the player may name somebody else's. A player
// who joins again has new ones, two to four each time.
const maxNamed = 32

type registrations struct {
	mu    sync.Mutex
	hosts map[string]*registeredHost
	games map[string]*PlayerGame
}

func newRegistrations() *registrations {
	return &registrations{hosts: map[string]*registeredHost{}, games: map[string]*PlayerGame{}}
}

// hostConfigs is every host to follow: the configured ones, then the registered ones (a configured name wins).
func (s *server) hostConfigs(cfg *Config) []HostConfig {
	out := slices.Clone(cfg.Hosts)
	s.regs.mu.Lock()
	defer s.regs.mu.Unlock()
	names := make([]string, 0, len(s.regs.hosts))
	for name := range s.regs.hosts {
		names = append(names, name)
	}
	sort.Strings(names)
	for _, name := range names {
		if cfg.host(name) == nil {
			out = append(out, s.regs.hosts[name].cfg)
		}
	}
	return out
}

// applyHosts gives the registry the hosts to follow now.
func (s *server) applyHosts() {
	cfg := s.cfg.Load()
	s.reg.apply(s.ctx, s.hostConfigs(cfg), cfg.pollInterval())
}

// knownHost: a configured or registered host of that name.
func (s *server) knownHost(cfg *Config, name string) bool {
	if cfg.host(name) != nil {
		return true
	}
	s.regs.mu.Lock()
	defer s.regs.mu.Unlock()
	_, ok := s.regs.hosts[name]
	return ok
}

// hostCount is how many hosts the service follows.
func (s *server) hostCount(cfg *Config) int {
	return len(s.hostConfigs(cfg))
}

// operatorOf is the operator whose key the request carries, or nil.
func operatorOf(cfg *Config, r *http.Request) *OperatorConfig {
	h := r.Header.Get("Authorization")
	if !strings.HasPrefix(h, "Bearer ") {
		return nil
	}
	key := strings.TrimSpace(strings.TrimPrefix(h, "Bearer "))
	for i := range cfg.Registration.Operators {
		op := &cfg.Registration.Operators[i]
		if subtle.ConstantTimeCompare([]byte(op.key), []byte(key)) == 1 {
			return op
		}
	}
	return nil
}

// registerRoute serves /api/v1/register/host (POST: register or renew) and /api/v1/register/host/<name> (DELETE),
// with an operator key instead of a sign-in.
func (s *server) registerRoute(w http.ResponseWriter, r *http.Request, cfg *Config, rest string) {
	op := operatorOf(cfg, r)
	var machine *vmToken
	if op == nil {
		// A machine the provisioner made registers with its own token, as that machine only.
		bearer, _ := strings.CutPrefix(r.Header.Get("Authorization"), "Bearer ")
		t, err := s.vmTokenHost(r.Context(), strings.TrimSpace(bearer))
		if err != nil {
			fail(w, http.StatusServiceUnavailable, fmt.Errorf("store: %w", err))
			return
		}
		if t != nil {
			machine = t
			op = &OperatorConfig{Name: provisionedOperator, MaxHosts: 1 << 20, Regions: []string{t.Region}}
		}
	}
	if op == nil {
		fail(w, http.StatusUnauthorized, errors.New("an operator key from the service's registration section is needed"))
		return
	}
	if machine != nil {
		if rest == "host" && r.Method == http.MethodPost {
			s.registerHost(w, r, cfg, op, machine)
			return
		}
		if rest != "host/"+machine.Name {
			fail(w, http.StatusForbidden, fmt.Errorf("a machine token speaks for %s only", machine.Name))
			return
		}
	}
	switch {
	case rest == "host" && r.Method == http.MethodPost:
		s.registerHost(w, r, cfg, op, nil)
	case strings.HasPrefix(rest, "host/") && r.Method == http.MethodDelete:
		name := strings.TrimPrefix(rest, "host/")
		s.regs.mu.Lock()
		h, ok := s.regs.hosts[name]
		if ok && h.operator == op.Name {
			delete(s.regs.hosts, name)
		}
		s.regs.mu.Unlock()
		if !ok || h.operator != op.Name {
			fail(w, http.StatusNotFound, fmt.Errorf("no host %s registered by %s", name, op.Name))
			return
		}
		log.Printf("registration: host %s (operator %s) left", name, op.Name)
		s.stats.count("hosts_left")
		s.applyHosts()
		writeJSON(w, http.StatusOK, map[string]any{"ok": true})
	default:
		fail(w, http.StatusNotFound, fmt.Errorf("no %s /api/v1/register/%s", r.Method, rest))
	}
}

type registerHostBody struct {
	Name    string `json:"name"`
	URL     string `json:"url"`   // where the service reaches the host's REST API
	Token   string `json:"token"` // the host's admin token (its --token-file)
	Region  string `json:"region"`
	RTTEcho string `json:"rtt_echo"`
}

func (s *server) registerHost(w http.ResponseWriter, r *http.Request, cfg *Config, op *OperatorConfig, machine *vmToken) {
	var b registerHostBody
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 16<<10)).Decode(&b); err != nil {
		fail(w, http.StatusBadRequest, fmt.Errorf("body: %w", err))
		return
	}
	if machine != nil {
		// The machine's name and region are the ones it was made with, and its API is at the address its provider gave
		// it (or the one it called from), whatever the body says.
		if b.Name != machine.Name {
			fail(w, http.StatusForbidden, fmt.Errorf("this token registers %s, not %q", machine.Name, b.Name))
			return
		}
		b.Region = machine.Region
		if u, err := url.Parse(b.URL); err == nil && u.Port() != "" {
			ip := machine.IP
			if ip == "" && s.prov != nil {
				ip = s.prov.listedIP(machine.Region, machine.Name) // a cloud whose create answer had no address yet
			}
			if ip == "" {
				ip = callerIP(r)
			}
			b.URL = u.Scheme + "://" + net.JoinHostPort(ip, u.Port())
			if _, port, err := net.SplitHostPort(b.RTTEcho); err == nil && b.RTTEcho != "" {
				b.RTTEcho = net.JoinHostPort(ip, port)
			}
		}
	}
	hc := HostConfig{Name: b.Name, URL: strings.TrimRight(b.URL, "/"), Region: b.Region, RTTEcho: b.RTTEcho,
		token: b.Token, Operator: op.Name}
	if err := checkRegisteredHost(hc, op); err != nil {
		fail(w, http.StatusBadRequest, err)
		return
	}
	if cfg.host(hc.Name) != nil {
		fail(w, http.StatusConflict, fmt.Errorf("host name %s is a configured host's", hc.Name))
		return
	}
	now := time.Now()
	s.regs.mu.Lock()
	old, exists := s.regs.hosts[hc.Name]
	if exists && old.operator != op.Name {
		s.regs.mu.Unlock()
		fail(w, http.StatusConflict, fmt.Errorf("host name %s is taken by another operator", hc.Name))
		return
	}
	if !exists {
		count := 0
		for _, h := range s.regs.hosts {
			if h.operator == op.Name {
				count++
			}
		}
		if count >= op.MaxHosts {
			s.regs.mu.Unlock()
			fail(w, http.StatusConflict, fmt.Errorf("operator %s has its %d hosts registered", op.Name, op.MaxHosts))
			return
		}
	}
	changed := !exists || old.cfg != hc
	if !exists {
		s.stats.count("hosts_registered")
	}
	s.regs.hosts[hc.Name] = &registeredHost{cfg: hc, operator: op.Name, seen: now}
	s.regs.mu.Unlock()
	if changed {
		log.Printf("registration: host %s (operator %s, region %s) at %s", hc.Name, op.Name, hc.Region, hc.URL)
		s.applyHosts()
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "name": hc.Name,
		"heartbeat_seconds": cfg.Registration.HeartbeatSeconds})
}

func checkRegisteredHost(h HostConfig, op *OperatorConfig) error {
	if !nameRe.MatchString(h.Name) {
		return fmt.Errorf("host name %q: lowercase letters, digits and dashes, at most 32", h.Name)
	}
	u, err := url.Parse(h.URL)
	if err != nil || (u.Scheme != "http" && u.Scheme != "https") || u.Host == "" {
		return fmt.Errorf("url %q isn't an http(s) URL", h.URL)
	}
	if len(h.token) < 16 {
		return errors.New("token: the host's admin token, at least 16 characters")
	}
	if h.Region == "" {
		return errors.New("region is needed")
	}
	if len(op.Regions) > 0 && !slices.Contains(op.Regions, h.Region) {
		return fmt.Errorf("operator %s may register hosts in %s only", op.Name, strings.Join(op.Regions, ", "))
	}
	if h.RTTEcho != "" {
		if _, port, err := net.SplitHostPort(h.RTTEcho); err != nil || port == "" || port == "0" {
			return fmt.Errorf("rtt_echo %q isn't host:port", h.RTTEcho)
		}
	}
	return nil
}

// gamesRoute serves /api/v1/games (GET: list, POST: list a game this player's game hosts) and
// /api/v1/games/<id> (PUT: renew and update, DELETE: take it off).
func (s *server) gamesRoute(w http.ResponseWriter, r *http.Request, cfg *Config, who Principal, rest string) {
	switch {
	case rest == "" && r.Method == http.MethodGet:
		writeJSON(w, http.StatusOK, map[string]any{"ok": true, "games": s.playerGames()})
	case rest == "" && r.Method == http.MethodPost:
		s.listGame(w, r, cfg, who, "")
	case strings.HasSuffix(rest, "/claim") && r.Method == http.MethodPost:
		s.claimSeat(w, r, who, strings.TrimSuffix(rest, "/claim"))
	case rest != "" && r.Method == http.MethodPut:
		s.listGame(w, r, cfg, who, rest)
	case rest != "" && r.Method == http.MethodDelete:
		s.regs.mu.Lock()
		g, ok := s.regs.games[rest]
		allowed := ok && (g.HostUID == who.UID || who.Admin)
		if allowed {
			delete(s.regs.games, rest)
		}
		s.regs.mu.Unlock()
		if !allowed {
			fail(w, http.StatusNotFound, fmt.Errorf("no game %s of yours", rest))
			return
		}
		s.stats.count("games_ended")
		s.publishGame(event{Type: "game_removed", Key: rest})
		writeJSON(w, http.StatusOK, map[string]any{"ok": true})
	default:
		fail(w, http.StatusNotFound, fmt.Errorf("no %s /api/v1/games/%s", r.Method, rest))
	}
}

type gameBody struct {
	Name       string `json:"name"`
	Map        string `json:"map"`
	Address    string `json:"address"`
	Region     string `json:"region"`
	Version    string `json:"version"`
	Players    int    `json:"players"`
	MaxPlayers int    `json:"max_players"`
	Password   bool   `json:"password"`
	State      string `json:"state"`
	// Seats: the free seats' join lines (the server's `/connectserver ... /servertoken ... /serveruid ...`), handed one
	// to each player who claims; kept by the service, never listed. Code: the join code a claim must carry (empty:
	// anyone signed in may claim).
	Seats []string `json:"seats"`
	Code  string   `json:"code"`
	// Punch: the server's addresses as STUN servers see them; Lan: its address in the host's own network.
	Punch []string `json:"punch"`
	Lan   []string `json:"lan"`
}

func (s *server) listGame(w http.ResponseWriter, r *http.Request, cfg *Config, who Principal, id string) {
	if !cfg.Registration.PlayerGames {
		fail(w, http.StatusForbidden, errors.New("player-hosted games are off on this service"))
		return
	}
	if who.UID == 0 {
		fail(w, http.StatusForbidden, errors.New("a game is listed in a signed-in player's name"))
		return
	}
	var b gameBody
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 16<<10)).Decode(&b); err != nil {
		fail(w, http.StatusBadRequest, fmt.Errorf("body: %w", err))
		return
	}
	fillAddress(&b, r)
	if err := checkGame(b); err != nil {
		fail(w, http.StatusBadRequest, err)
		return
	}
	now := time.Now()
	s.regs.mu.Lock()
	var g *PlayerGame
	if id == "" {
		count := 0
		for _, other := range s.regs.games {
			if other.HostUID == who.UID {
				count++
			}
		}
		if count >= cfg.Registration.MaxPlayerGames {
			s.regs.mu.Unlock()
			fail(w, http.StatusConflict, fmt.Errorf("you list %d games already", count))
			return
		}
		g = &PlayerGame{ID: newGameID(), HostUID: who.UID, HostName: who.Name, Created: now.UTC().Format(time.RFC3339)}
		s.regs.games[g.ID] = g
	} else {
		var ok bool
		if g, ok = s.regs.games[id]; !ok || g.HostUID != who.UID {
			s.regs.mu.Unlock()
			fail(w, http.StatusNotFound, fmt.Errorf("no game %s of yours (gone after missed heartbeats?)", id))
			return
		}
	}
	g.Name, g.Map, g.Address, g.Region, g.Version = b.Name, b.Map, b.Address, b.Region, b.Version
	g.Players, g.MaxPlayers, g.State = b.Players, b.MaxPlayers, b.State
	g.code = b.Code
	g.Password = b.Password || b.Code != ""
	if g.claims == nil {
		g.claims = map[int]string{}
	}
	claimed := map[string]bool{}
	for _, line := range g.claims {
		claimed[line] = true
	}
	g.seats = g.seats[:0]
	for _, line := range b.Seats {
		if !claimed[line] {
			g.seats = append(g.seats, line)
		}
	}
	g.OpenSeats = len(g.seats)
	claims := map[string]string{}
	for uid, line := range g.claims {
		claims[strconv.Itoa(uid)] = line
	}
	g.punch, g.lan, g.from = outsideEndpoints(b.Punch), lanEndpoints(b.Lan), callerIP(r)
	peers := map[string][]string{}
	for uid, peer := range g.peers {
		if now.Sub(peer.seen) < peerFresh {
			peers[strconv.Itoa(uid)] = peer.at
		}
	}
	news := g.changed()
	g.seen = now
	g.Seen = now.UTC().Format(time.RFC3339)
	out := *g
	s.regs.mu.Unlock()
	if id == "" {
		log.Printf("registration: game %s by %s (%d) at %s", out.ID, out.HostName, out.HostUID, out.Address)
		s.stats.count("games_listed")
	}
	if news {
		s.publishGame(event{Type: "game", Key: out.ID, Game: &out})
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "game": out, "claims": claims, "peers": peers,
		"heartbeat_seconds": cfg.Registration.HeartbeatSeconds})
}

// claimSeat gives the signed-in player one of the game's free seats' join lines, the same one again when asked twice.
func (s *server) claimSeat(w http.ResponseWriter, r *http.Request, who Principal, id string) {
	var b struct {
		Code  string   `json:"code"`
		Punch []string `json:"punch"`
	}
	if r.ContentLength != 0 {
		if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 4<<10)).Decode(&b); err != nil {
			fail(w, http.StatusBadRequest, fmt.Errorf("body: %w", err))
			return
		}
	}
	if who.UID == 0 {
		fail(w, http.StatusForbidden, errors.New("a seat is claimed in a signed-in player's name"))
		return
	}
	s.regs.mu.Lock()
	g, ok := s.regs.games[id]
	if !ok {
		s.regs.mu.Unlock()
		fail(w, http.StatusNotFound, fmt.Errorf("no game %s", id))
		return
	}
	if line, again := g.claims[who.UID]; again {
		punch := g.meet(who.UID, b.Punch, callerIP(r))
		s.regs.mu.Unlock()
		writeJSON(w, http.StatusOK, map[string]any{"ok": true, "join": line, "punch": punch})
		return
	}
	if g.HostUID == who.UID {
		s.regs.mu.Unlock()
		fail(w, http.StatusConflict, errors.New("the host is in its own game already"))
		return
	}
	if g.code != "" && subtle.ConstantTimeCompare([]byte(g.code), []byte(b.Code)) != 1 {
		s.regs.mu.Unlock()
		s.stats.count("claims_refused")
		fail(w, http.StatusForbidden, errors.New("wrong join code"))
		return
	}
	if len(g.seats) == 0 {
		s.regs.mu.Unlock()
		s.stats.count("claims_refused")
		fail(w, http.StatusConflict, errors.New("no free seat"))
		return
	}
	line := g.seats[0]
	g.seats = g.seats[1:]
	g.OpenSeats = len(g.seats)
	if g.claims == nil {
		g.claims = map[int]string{}
	}
	g.claims[who.UID] = line
	punch := g.meet(who.UID, b.Punch, callerIP(r))
	out := *g
	s.regs.mu.Unlock()
	log.Printf("registration: game %s: %s (%d) claimed a seat", id, who.Name, who.UID)
	s.stats.count("seats_claimed")
	s.publishGame(event{Type: "game", Key: id, Game: &out})
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "join": line, "punch": punch})
}

// meet notes where the game of a player with a seat is and answers where the host's server is: its outside addresses,
// and its own network's when both come from the same one. The caller holds the lock.
func (g *PlayerGame) meet(uid int, at []string, from string) []string {
	if at = outsideEndpoints(at); len(at) > 0 {
		if g.peers == nil {
			g.peers = map[int]seatPeer{}
		}
		named := g.peers[uid].named
		if named == nil {
			named = map[string]bool{}
		}
		at = slices.DeleteFunc(at, func(a string) bool {
			if !named[a] && len(named) < maxNamed {
				named[a] = true
			}
			return !named[a]
		})
		g.peers[uid] = seatPeer{at: at, seen: time.Now(), named: named}
	}
	out := append([]string{}, g.punch...)
	if from != "" && from == g.from {
		out = append(out, g.lan...)
	}
	return out
}

// changed says whether the listing differs from the one last published (its time aside) and notes it as published. The
// caller holds the lock.
func (g *PlayerGame) changed() bool {
	now := *g
	now.Seen = ""
	b, _ := json.Marshal(now)
	if string(b) == g.listed {
		return false
	}
	g.listed = string(b)
	return true
}

const maxEndpoints = 4

// carrierGrade is the range of addresses inside a provider's network (RFC 6598).
var carrierGrade = netip.PrefixFrom(netip.AddrFrom4([4]byte{100, 64}), 10)

// outsideEndpoints keeps the "ip:port" texts that name a public address, at most maxEndpoints: a game sends datagrams
// to what others wrote here, so nothing inside a network, no multicast and no low port.
func outsideEndpoints(texts []string) []string {
	return endpoints(texts, func(a netip.Addr) bool {
		return a.IsGlobalUnicast() && !a.IsPrivate() && !carrierGrade.Contains(a)
	})
}

// lanEndpoints keeps those that name a private address.
func lanEndpoints(texts []string) []string {
	return endpoints(texts, netip.Addr.IsPrivate)
}

func endpoints(texts []string, wanted func(netip.Addr) bool) []string {
	out := []string{}
	for _, text := range texts {
		at, err := netip.ParseAddrPort(text)
		if err != nil || at.Port() < 1024 || at.Addr().Zone() != "" {
			continue
		}
		at = netip.AddrPortFrom(at.Addr().Unmap(), at.Port())
		if !wanted(at.Addr()) || slices.Contains(out, at.String()) {
			continue
		}
		if out = append(out, at.String()); len(out) == maxEndpoints {
			break
		}
	}
	return out
}

// callerIP is the address a request came from: CF-Connecting-IP when Cloudflare is in front, else the first
// X-Forwarded-For entry (an ingress alone), else the connection's; "" when none is an address.
func callerIP(r *http.Request) string {
	host := strings.TrimSpace(r.Header.Get("CF-Connecting-IP"))
	if forwarded := r.Header.Get("X-Forwarded-For"); net.ParseIP(host) == nil && forwarded != "" {
		host = strings.TrimSpace(strings.Split(forwarded, ",")[0])
	}
	if net.ParseIP(host) == nil {
		host, _, _ = net.SplitHostPort(r.RemoteAddr)
	}
	if net.ParseIP(host) == nil {
		return ""
	}
	return host
}

// fillAddress gives a game listed at ":<port>" (a player's game that doesn't know the address others reach it at) the
// address its listing came from: CF-Connecting-IP when Cloudflare is in front (the ingress then sees Cloudflare's
// address, and its X-Forwarded-For holds that), else the first X-Forwarded-For entry (an ingress alone), else the
// connection's. Its join lines' "/connectserver :<port>" get the same address. A host could list any address anyway,
// so a forwarded one claims nothing more.
func fillAddress(b *gameBody, r *http.Request) {
	if !strings.HasPrefix(b.Address, ":") {
		return
	}
	host := callerIP(r)
	if host == "" {
		return
	}
	port := b.Address[1:]
	full := net.JoinHostPort(host, port)
	for i, line := range b.Seats {
		b.Seats[i] = strings.Replace(line, "/connectserver "+b.Address+" ", "/connectserver "+full+" ", 1)
	}
	b.Address = full
}

func checkGame(b gameBody) error {
	if strings.TrimSpace(b.Name) == "" || len(b.Name) > 64 {
		return errors.New("name: 1 to 64 characters")
	}
	if b.Map == "" || len(b.Map) > 128 {
		return errors.New("map: 1 to 128 characters")
	}
	host, port, err := net.SplitHostPort(b.Address)
	if err != nil || host == "" || port == "" || port == "0" {
		return fmt.Errorf("address %q isn't host:port", b.Address)
	}
	if b.MaxPlayers < 1 || b.MaxPlayers > 16 || b.Players < 0 || b.Players > b.MaxPlayers {
		return errors.New("players: 0 to max_players, max_players 1 to 16")
	}
	if b.State != "lobby" && b.State != "playing" {
		return errors.New(`state: "lobby" or "playing"`)
	}
	if len(b.Region) > 16 || len(b.Version) > 32 || len(b.Code) > 64 {
		return errors.New("region at most 16 characters, version at most 32, code at most 64")
	}
	if len(b.Seats) > 15 {
		return errors.New("seats: at most 15 join lines")
	}
	for _, line := range b.Seats {
		if !strings.HasPrefix(line, "/connectserver ") || len(line) > 256 {
			return errors.New("seats: join lines start with /connectserver and hold at most 256 characters")
		}
	}
	return nil
}

func newGameID() string {
	var b [8]byte
	_, _ = rand.Read(b[:])
	return "g" + hex.EncodeToString(b[:])
}

// playerGames is every listed game, oldest first.
func (s *server) playerGames() []PlayerGame {
	s.regs.mu.Lock()
	defer s.regs.mu.Unlock()
	out := make([]PlayerGame, 0, len(s.regs.games))
	for _, g := range s.regs.games {
		out = append(out, *g)
	}
	sort.Slice(out, func(i, j int) bool {
		if out[i].Created != out[j].Created {
			return out[i].Created < out[j].Created
		}
		return out[i].ID < out[j].ID
	})
	return out
}

func (s *server) publishGame(e event) {
	b, _ := json.Marshal(e)
	_ = s.store.Publish(s.ctx, eventsChannel, string(b))
}

// expireRegistrations drops what nobody renewed for three heartbeats, every half heartbeat until ctx ends.
func (s *server) expireRegistrations(ctx context.Context) {
	for {
		cfg := s.cfg.Load()
		beat := time.Duration(cfg.Registration.HeartbeatSeconds * float64(time.Second))
		select {
		case <-ctx.Done():
			return
		case <-time.After(beat / 2):
		}
		s.expireOnce(time.Now().Add(-3 * beat))
	}
}

// expireOnce drops hosts and games last renewed before cutoff.
func (s *server) expireOnce(cutoff time.Time) {
	var hostsGone, gamesGone []string
	s.regs.mu.Lock()
	for name, h := range s.regs.hosts {
		if h.seen.Before(cutoff) {
			delete(s.regs.hosts, name)
			hostsGone = append(hostsGone, name)
		}
	}
	for id, g := range s.regs.games {
		if g.seen.Before(cutoff) {
			delete(s.regs.games, id)
			gamesGone = append(gamesGone, id)
		}
	}
	s.regs.mu.Unlock()
	for _, name := range hostsGone {
		log.Printf("registration: host %s missed its heartbeats, dropped", name)
		s.stats.count("hosts_expired")
	}
	if len(hostsGone) > 0 {
		s.applyHosts()
	}
	for _, id := range gamesGone {
		log.Printf("registration: game %s missed its heartbeats, dropped", id)
		s.stats.count("games_expired")
		s.publishGame(event{Type: "game_removed", Key: id})
	}
}
