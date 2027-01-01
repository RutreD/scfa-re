package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
)

// Issue #854: a lobby's server that runs only the lobby (--lobby-only) writes the launch down as launch.lua, and a game
// server, here or on another host, plays it. The text names a match file's MatchSeed and MatchConfig. A match file is
// Lua that the server runs, so a launch from outside is taken only when it is nothing but these two values: numbers,
// strings, true, false, nil and tables of them, with no names, calls or operators.

// maxLaunch is the largest launch text taken; one of 16 players is about 6 KB.
const maxLaunch = 256 << 10

// launchFile is the launch a lobby's server wrote, in its out folder.
const launchFile = "launch.lua"

type luaTable map[any]any // keys: string, float64 or bool; values: those, nil or luaTable

type launchReader struct {
	text string
	at   int
}

func (r *launchReader) space() {
	for r.at < len(r.text) && strings.IndexByte(" \t\r\n", r.text[r.at]) >= 0 {
		r.at++
	}
}

func (r *launchReader) take(b byte) bool {
	r.space()
	if r.at < len(r.text) && r.text[r.at] == b {
		r.at++
		return true
	}
	return false
}

func (r *launchReader) bad() error {
	return fmt.Errorf("the launch isn't plain values at byte %d", r.at)
}

func (r *launchReader) word() string {
	r.space()
	from := r.at
	for r.at < len(r.text) {
		c := r.text[r.at]
		if c != '_' && (c < 'a' || c > 'z') && (c < 'A' || c > 'Z') && (c < '0' || c > '9') {
			break
		}
		r.at++
	}
	return r.text[from:r.at]
}

func (r *launchReader) quoted() (string, error) {
	var b strings.Builder
	for quote := r.text[r.at]; ; {
		r.at++
		if r.at >= len(r.text) || r.text[r.at] == '\n' {
			return "", r.bad()
		}
		c := r.text[r.at]
		if c == quote {
			r.at++
			return b.String(), nil
		}
		if c != '\\' {
			b.WriteByte(c)
			continue
		}
		if r.at++; r.at >= len(r.text) {
			return "", r.bad()
		}
		switch c = r.text[r.at]; {
		case c == 'n':
			b.WriteByte('\n')
		case c == 'r':
			b.WriteByte('\r')
		case c == 't':
			b.WriteByte('\t')
		case c >= '0' && c <= '9':
			n, digits := 0, 0
			for ; digits < 3 && r.at < len(r.text) && r.text[r.at] >= '0' && r.text[r.at] <= '9'; digits++ {
				n = n*10 + int(r.text[r.at]-'0')
				r.at++
			}
			r.at--
			if n > 255 {
				return "", r.bad()
			}
			b.WriteByte(byte(n))
		case c == '\\' || c == '\'' || c == '"' || c == '\n':
			b.WriteByte(c)
		default:
			return "", r.bad()
		}
	}
}

func (r *launchReader) value(depth int) (any, error) {
	r.space()
	if r.at >= len(r.text) || depth > 24 {
		return nil, r.bad()
	}
	switch c := r.text[r.at]; {
	case c == '\'' || c == '"':
		return r.quoted()
	case c == '{':
		return r.table(depth)
	case c == '-' || c == '.' || (c >= '0' && c <= '9'):
		from := r.at
		for r.at < len(r.text) && strings.IndexByte("+-.eE0123456789", r.text[r.at]) >= 0 {
			r.at++
		}
		v, err := strconv.ParseFloat(r.text[from:r.at], 64)
		if err != nil {
			r.at = from
			return nil, r.bad()
		}
		return v, nil
	default:
		from := r.at
		switch r.word() {
		case "true":
			return true, nil
		case "false":
			return false, nil
		case "nil":
			return nil, nil
		}
		r.at = from
		return nil, r.bad()
	}
}

// table reads {[key]=value,...}: the form the engine writes, every key in brackets.
func (r *launchReader) table(depth int) (any, error) {
	t := luaTable{}
	r.at++
	for !r.take('}') {
		if !r.take('[') {
			return nil, r.bad()
		}
		key, err := r.value(depth + 1)
		if err != nil {
			return nil, err
		}
		if _, isTable := key.(luaTable); key == nil || isTable || !r.take(']') || !r.take('=') {
			return nil, r.bad()
		}
		if t[key], err = r.value(depth + 1); err != nil {
			return nil, err
		}
		if !r.take(',') {
			if !r.take('}') {
				return nil, r.bad()
			}
			break
		}
	}
	return t, nil
}

// readLaunch reads a launch text whole: its MatchConfig, or why it isn't a launch.
func readLaunch(text string) (luaTable, error) {
	if len(text) > maxLaunch {
		return nil, fmt.Errorf("the launch is over %d KB", maxLaunch>>10)
	}
	r := &launchReader{text: text}
	names := map[string]any{}
	for r.space(); r.at < len(r.text); r.space() {
		from := r.at
		name := r.word()
		if _, twice := names[name]; twice || (name != "MatchSeed" && name != "MatchConfig") || !r.take('=') {
			r.at = from
			return nil, r.bad()
		}
		v, err := r.value(0)
		if err != nil {
			return nil, err
		}
		names[name] = v
	}
	if _, ok := names["MatchSeed"].(float64); !ok {
		return nil, errors.New("the launch has no MatchSeed")
	}
	config, ok := names["MatchConfig"].(luaTable)
	if !ok {
		return nil, errors.New("the launch has no MatchConfig")
	}
	return config, nil
}

// launchGame is what the host's records and its placement need of a launch: the map's folder, the seats (players
// first) and the plain game options.
func launchGame(config luaTable) (mapID string, seats []Seat, options map[string]any, err error) {
	game, _ := config["GameOptions"].(luaTable)
	scenario, _ := game["ScenarioFile"].(string)
	parts := strings.Split(strings.ToLower(path.Clean(scenario)), "/")
	if len(parts) != 4 || parts[0] != "" || parts[1] != "maps" {
		return "", nil, nil, fmt.Errorf("the launch has no map of its own: %q", scenario)
	}
	options = map[string]any{}
	for k, v := range game {
		if key, ok := k.(string); ok && !fixedOptions[key] && v != nil {
			if one := map[string]any{key: v}; validateOptions(one) == nil {
				options[key] = v
			}
		}
	}
	players, _ := config["PlayerOptions"].(luaTable)
	number := func(p luaTable, key string) int {
		v, _ := p[key].(float64)
		return int(v)
	}
	for _, v := range players {
		p, ok := v.(luaTable)
		if !ok {
			return "", nil, nil, errors.New("the launch has a player that isn't one")
		}
		name, _ := p["PlayerName"].(string)
		s := Seat{Seat: number(p, "StartSpot"), Kind: "ai", Name: name, Faction: number(p, "Faction"), Team: number(p, "Team")}
		if len(s.Name) > 40 {
			s.Name = strings.ToValidUTF8(s.Name[:40], "")
		}
		if human, _ := p["Human"].(bool); human {
			owner, _ := p["OwnerID"].(string)
			uid, nerr := strconv.Atoi(owner)
			if nerr != nil || uid < 1 {
				return "", nil, nil, fmt.Errorf("the launch's player %q has no id", name)
			}
			s.Kind, s.UID = "human", uid
		}
		seats = append(seats, s)
	}
	sort.Slice(seats, func(i, j int) bool {
		if human := seats[i].Kind == "human"; human != (seats[j].Kind == "human") {
			return human
		}
		return seats[i].Seat < seats[j].Seat
	})
	return parts[2], seats, options, nil
}

// stoppedBy is why a server ended, as it wrote it down in its out folder ("handed over" when a lobby's players went to
// their game), or "".
func stoppedBy(dir string) string {
	var result struct {
		StoppedBy string `json:"stoppedBy"`
	}
	if b, err := os.ReadFile(filepath.Join(dir, "result.json")); err != nil || json.Unmarshal(b, &result) != nil {
		return ""
	}
	return result.StoppedBy
}

// launchOf is the launch that a lobby's server wrote and that waits for a game server, or was handed to one.
func (m *manager) launchOf(id string) (string, error) {
	m.mu.Lock()
	l := m.lobbies[id]
	dir := ""
	if l != nil && l.LobbyOnly {
		dir = l.outDir
	}
	m.mu.Unlock()
	if l == nil {
		return "", errNoLobby
	}
	if dir == "" {
		return "", fmt.Errorf("lobby %s plays its game itself", id)
	}
	text, err := os.ReadFile(filepath.Join(dir, launchFile))
	if err != nil {
		return "", fmt.Errorf("lobby %s wasn't launched yet", id)
	}
	return string(text), nil
}
