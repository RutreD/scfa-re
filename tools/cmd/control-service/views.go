package main

import (
	"encoding/json"
)

// Who may do what with a lobby. Organised lobbies (made through the service for a tournament or none): admins, the
// global organisers, the tournament's organisers and whoever made it run them. Hosted lobbies (a player's request):
// the requesting player sees them whole and may stop them; the game itself is theirs to run from their lobby screen.
// Lobbies the service didn't make (e.g. from the host's dashboard): admins only.

func canOperate(cfg *Config, who Principal, m *lobbyMeta) bool {
	if who.Admin {
		return true
	}
	if m == nil || m.Kind != "organised" {
		return false
	}
	return (who.UID != 0 && m.CreatedBy == who.UID) || cfg.canOrganise(who, m.Tournament)
}

func isOwner(who Principal, m *lobbyMeta) bool {
	return m != nil && who.UID != 0 && m.CreatedBy == who.UID
}

func canSeeAll(cfg *Config, who Principal, m *lobbyMeta) bool {
	return canOperate(cfg, who, m) || isOwner(who, m)
}

type seatView struct {
	Seat    int    `json:"seat"`
	Kind    string `json:"kind"`
	Name    string `json:"name"`
	UID     int    `json:"uid,omitempty"`
	Open    bool   `json:"open,omitempty"` // a human seat nobody has: in a player's hosted lobby, POST .../claim takes it
	AI      string `json:"ai,omitempty"`
	Faction int    `json:"faction"`
	Team    int    `json:"team"`
	Join    string `json:"join,omitempty"`
}

type observerView struct {
	Name    string `json:"name"`
	UID     int    `json:"uid,omitempty"`
	Referee bool   `json:"referee"`
	Watch   string `json:"watch,omitempty"`
}

type youView struct {
	Seat  int    `json:"seat,omitempty"`
	Join  string `json:"join,omitempty"`
	Watch string `json:"watch,omitempty"`

	// Of the viewer's own seat in a running game, for the way back after a crash: the server lost the player and keeps
	// the seat for ReturnSeconds more (left out when the server doesn't say), or gave it up.
	Lost          bool     `json:"lost,omitempty"`
	Gone          bool     `json:"gone,omitempty"`
	ReturnSeconds *float64 `json:"return_seconds,omitempty"`
}

// readSeat takes the viewer's own seat from the lobby server's status, which knows it as `uid`.
func (y *youView) readSeat(status json.RawMessage, uid int, stale bool) {
	var st struct {
		Seats []struct {
			UID           int      `json:"uid"`
			Lost          bool     `json:"lost"`
			Gone          bool     `json:"gone"`
			ReturnSeconds *float64 `json:"return_seconds"`
		} `json:"seats"`
	}
	if len(status) == 0 || json.Unmarshal(status, &st) != nil {
		return
	}
	for _, seat := range st.Seats {
		if seat.UID == uid {
			y.Lost, y.Gone = seat.Lost, seat.Gone
			if !stale { // the host's answer is old: its time has run on
				y.ReturnSeconds = seat.ReturnSeconds
			}
		}
	}
}

// lobbyView is a lobby as one viewer may see it. Join and watch lines are credentials: a viewer gets their own
// (`you`), and those who run the lobby get every one plus the host's whole record and the lobby server's status.
type lobbyView struct {
	Key           string          `json:"key"`
	Host          string          `json:"host"`
	ID            string          `json:"id"`
	Name          string          `json:"name"`
	State         string          `json:"state"`
	Phase         string          `json:"phase"`
	Beat          int             `json:"beat"`
	Tick          int             `json:"tick,omitempty"`
	Kind          string          `json:"kind"`    // tournament or custom, as the host has it
	Control       string          `json:"control"` // organiser or player
	Origin        string          `json:"origin"`  // organised, hosted, or host (made outside the service)
	Tournament    string          `json:"tournament,omitempty"`
	CreatedBy     *createdBy      `json:"created_by,omitempty"`
	Map           json.RawMessage `json:"map"`
	Options       map[string]any  `json:"options"`
	Seats         []seatView      `json:"seats"`
	Observers     []observerView  `json:"observers"`
	ObserverDelay float64         `json:"observer_delay_seconds"`
	DelayFixed    bool            `json:"observer_delay_fixed,omitempty"`
	Created       string          `json:"created"`
	StartedAt     string          `json:"started_at"`
	Exit          string          `json:"exit,omitempty"`
	Status        any             `json:"status,omitempty"`
	Stale         bool            `json:"stale"`
	Updated       string          `json:"updated"`
	You           *youView        `json:"you,omitempty"`
	CanOperate    bool            `json:"can_operate"`
	CanStop       bool            `json:"can_stop"`
	HostRecord    json.RawMessage `json:"host_record,omitempty"`

	// MinConnectionKBps is the download each player needs (the host's hint, also in the server's MatchRules),
	// left out when the host gave none. Every viewer sees it, so a player can tell before joining.
	MinConnectionKBps int `json:"min_connection_kbps,omitempty"`

	// The lobby's content policy as the host made it (plan WP17.8), for every viewer: a player can tell which UI mods
	// the match allows before joining. Left out when the lobby has none (the server's defaults).
	ContentCheck string    `json:"content_check,omitempty"`
	UIMods       *[]string `json:"ui_mods,omitempty"`
}

type createdBy struct {
	UID  int    `json:"uid"`
	Name string `json:"name"`
}

func viewLobby(cfg *Config, who Principal, s *LobbyState) lobbyView {
	l := s.parsed()
	all := canSeeAll(cfg, who, s.Meta)
	v := lobbyView{Key: s.Key, Host: s.Host, ID: l.ID, Name: l.Name, State: l.State, Phase: l.Phase, Beat: l.Beat, Tick: l.Tick,
		Kind: l.Kind, Control: l.Control, Origin: "host", Map: l.Map, Options: l.Options, ObserverDelay: l.ObserverDelay, DelayFixed: l.DelayFixed,
		Created: l.Created, StartedAt: l.StartedAt, Exit: l.Exit, Stale: s.Stale, Updated: s.Updated,
		CanOperate: canOperate(cfg, who, s.Meta), Seats: []seatView{}, Observers: []observerView{}}
	v.CanStop = v.CanOperate || isOwner(who, s.Meta)
	v.MinConnectionKBps = l.Hint.MinConnectionKBps
	v.ContentCheck = l.ContentCheck
	v.UIMods = l.UIMods
	if v.Options == nil {
		v.Options = map[string]any{}
	}
	if s.Meta != nil {
		v.Origin, v.Tournament = s.Meta.Kind, s.Meta.Tournament
		v.CreatedBy = &createdBy{UID: s.Meta.CreatedBy, Name: s.Meta.CreatedByName}
	}
	you := &youView{}
	for _, seat := range l.Seats {
		sv := seatView{Seat: seat.Seat, Kind: seat.Kind, Name: seat.Name, UID: seat.UID, AI: seat.AI, Faction: seat.Faction, Team: seat.Team}
		if all {
			sv.Join = seat.Join
		}
		// An open seat's uid is the host's stand-in (1001 and up), never a FAF id: it is nobody's until a player
		// claims it, and a FAF account with the same number doesn't get it.
		player := seat.UID
		if seat.Open {
			player, sv.UID, sv.Open = 0, 0, true
			if c := claimOf(s.Meta, seat.Seat); c != nil {
				player, sv.UID, sv.Name, sv.Open = c.UID, c.UID, c.Name, false
			}
		}
		if who.UID != 0 && player == who.UID && seat.Kind == "human" {
			you.Seat, you.Join = seat.Seat, seat.Join
			you.readSeat(s.Status, seat.UID, s.Stale)
		}
		v.Seats = append(v.Seats, sv)
	}
	for i, o := range l.Observers {
		ov := observerView{Name: o.Name, Referee: o.Referee}
		if s.Meta != nil && i < len(s.Meta.Observers) {
			ov.UID = s.Meta.Observers[i].UID
		}
		if all {
			ov.Watch = o.Watch
		}
		if who.UID != 0 && ov.UID == who.UID {
			you.Watch = o.Watch
		}
		v.Observers = append(v.Observers, ov)
	}
	if you.Join != "" || you.Watch != "" || you.Seat != 0 {
		v.You = you
	}
	if all {
		v.HostRecord = s.Lobby
		if len(s.Status) > 0 {
			var st any
			_ = json.Unmarshal(s.Status, &st)
			v.Status = st
		}
	} else if len(s.Status) > 0 {
		v.Status = publicStatus(s.Status)
	}
	return v
}

// claimOf is the claim on a hosted lobby's open seat, if a player took it.
func claimOf(m *lobbyMeta, seat int) *seatClaim {
	if m == nil || m.Kind != "hosted" {
		return nil
	}
	for i := range m.Claims {
		if m.Claims[i].Seat == seat {
			return &m.Claims[i]
		}
	}
	return nil
}

// publicStatus keeps what every viewer may see of a lobby server's status: the phase and each seat's presence,
// readiness and ping (not its mods, load or network details).
func publicStatus(raw json.RawMessage) map[string]any {
	var st map[string]any
	if json.Unmarshal(raw, &st) != nil {
		return nil
	}
	out := map[string]any{}
	for _, k := range []string{"phase", "host", "beat", "tick", "paused", "started", "countdown_seconds"} {
		if v, ok := st[k]; ok {
			out[k] = v
		}
	}
	seats := []any{}
	if list, ok := st["seats"].([]any); ok {
		for _, x := range list {
			seat, ok := x.(map[string]any)
			if !ok {
				continue
			}
			s := map[string]any{}
			// "country" (the flag) is public as in FAF's lobby; "address" stays with those who run the lobby.
			for _, k := range []string{"uid", "name", "joined", "loaded", "lost", "gone", "away", "ping_ms", "ready", "slot", "country"} {
				if v, ok := seat[k]; ok {
					s[k] = v
				}
			}
			seats = append(seats, s)
		}
	}
	out["seats"] = seats
	return out
}

// hostView: organisers and admins see a host's machine and load; players its name, region, reachability, lobby
// count, whether it takes players' requests and where to probe its ping.
func hostView(cfg *Config, who Principal, h HostState) any {
	if who.Admin || cfg.canOrganiseAny(who) {
		return h
	}
	return map[string]any{"name": h.Name, "region": h.Region, "reachable": h.Reachable, "lobbies": h.Lobbies,
		"player_hosting": h.PlayerHosting && cfg.PlayerHosting, "rtt_echo": h.RTTEcho, "operator": h.Operator}
}

// canOrganiseAny: an admin, a global organiser, or an organiser of some tournament.
func (cfg *Config) canOrganiseAny(who Principal) bool {
	for _, r := range cfg.roles(who) {
		if r == "organiser" {
			return true
		}
	}
	return false
}
