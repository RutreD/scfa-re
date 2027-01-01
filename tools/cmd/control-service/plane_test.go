package main

import (
	"context"
	"crypto/ed25519"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"faf-main/tools/opsig"
)

// memProvider is a cloud in memory.
type memProvider struct {
	mu         sync.Mutex
	next       int
	vms        map[string]VM
	tags       map[string]string
	data       map[string]string // user data per machine name
	deleted    []string
	dropTag    bool // a cloud that doesn't keep the tag: List never finds what was made
	missing    int  // deletes of machines it didn't have
	createNoIP bool // a cloud whose create answer has no address yet (List has it)
}

func newMemProvider() *memProvider {
	return &memProvider{vms: map[string]VM{}, tags: map[string]string{}, data: map[string]string{}}
}

func (m *memProvider) Create(_ context.Context, spec VMSpec) (VM, error) {
	m.mu.Lock()
	defer m.mu.Unlock()
	m.next++
	vm := VM{ID: strconv.Itoa(m.next), Name: spec.Name, IP: "127.0.0.1", Status: "running", Created: provNow}
	m.vms[vm.ID], m.tags[vm.ID], m.data[spec.Name] = vm, spec.Tag, spec.UserData
	if m.createNoIP {
		vm.IP = ""
	}
	return vm, nil
}

func (m *memProvider) List(_ context.Context, tag string) ([]VM, error) {
	m.mu.Lock()
	defer m.mu.Unlock()
	out := []VM{}
	for id, vm := range m.vms {
		if m.tags[id] == tag && !m.dropTag {
			out = append(out, vm)
		}
	}
	return out, nil
}

func (m *memProvider) Delete(_ context.Context, id string) error {
	m.mu.Lock()
	defer m.mu.Unlock()
	if vm, ok := m.vms[id]; ok {
		m.deleted = append(m.deleted, vm.Name)
		delete(m.vms, id)
		return nil
	}
	m.missing++
	return nil // as the real providers: a machine that is already gone is deleted
}

func (m *memProvider) names() []string {
	m.mu.Lock()
	defer m.mu.Unlock()
	out := []string{}
	for _, vm := range m.vms {
		out = append(out, vm.Name)
	}
	return out
}

var provNow = time.Date(2026, 12, 22, 12, 0, 0, 0, time.UTC)

const provisionYAML = "provision:\n  interval_seconds: 3600\n  providers:\n    - name: cloud\n      kind: script\n      command: [\"true\"]\n" +
	"  regions:\n    - region: eu\n      provider: cloud\n      server_type: cx22\n      image: scfa-host\n      max_hosts: 3\n" +
	"      warm_spare: 1\n      games_per_host: 2\n      idle_minutes: 1\n      register_minutes: 1\n      user_data_file: boot.tmpl\n"

// planeEnv is a control service with a provisioner on an in-memory cloud; its clock is the test's.
func planeEnv(t *testing.T, extra string, files map[string]string) (*env, *memProvider, *time.Time) {
	t.Helper()
	return planeEnvOf(t, nil, extra, files)
}

// planeEnvOf is planeEnv with configured hosts of its own.
func planeEnvOf(t *testing.T, hosts map[string]*fakeHost, extra string, files map[string]string) (*env, *memProvider, *time.Time) {
	t.Helper()
	f := map[string]string{"boot.tmpl": "#!/bin/sh\r\nNAME={{.Name}} REGION={{.Region}} TOKEN={{.Token}} CONTROL={{.Control}}\r\n"} // CRLF, as on Windows
	for k, v := range files {
		f[k] = v
	}
	e := newEnv(t, hosts, envOpts{store: testStore(t), files: f, extraYAML: "registration:\n  heartbeat_seconds: 60\n" + provisionYAML + extra})
	cfg := e.s.cfg.Load()
	pv, err := newProvisioner(e.s, cfg.Provision, "plane1")
	if err != nil {
		t.Fatal(err)
	}
	mem := newMemProvider()
	pv.provs["cloud"] = mem
	now := provNow
	pv.now = func() time.Time { return now }
	pv.started = provNow.Add(-time.Hour) // up long enough that a machine missing its registration is one that never had it
	e.s.prov = pv
	return e, mem, &now
}

func tokenOf(t *testing.T, userData string) string {
	t.Helper()
	i := strings.Index(userData, "TOKEN=")
	if i < 0 {
		t.Fatalf("no token in %q", userData)
	}
	return strings.Fields(userData[i+len("TOKEN="):])[0]
}

func TestProvisionerFollowsDemand(t *testing.T) {
	e, mem, now := planeEnv(t, "", nil)
	pv := e.s.prov
	ctx := context.Background()
	tick := func() {
		t.Helper()
		if err := pv.tick(ctx, pv.cfg.Regions[0]); err != nil {
			t.Fatal(err)
		}
	}

	// Nothing asked for: the warm spare only.
	tick()
	if names := mem.names(); len(names) != 1 || !strings.HasPrefix(names[0], "scfa-eu-") {
		t.Fatalf("warm spare: %v", names)
	}
	first := mem.names()[0]
	ud := mem.data[first]
	if !strings.Contains(ud, "NAME="+first) || !strings.Contains(ud, "REGION=eu") || !strings.Contains(ud, "CONTROL="+e.ts.URL) ||
		strings.Contains(ud, "\r") {
		t.Fatalf("user data: %q", ud)
	}
	tick() // still pending: nothing more
	if len(mem.names()) != 1 {
		t.Fatalf("a pending spare made another: %v", mem.names())
	}

	// The machine registers with its token, as itself only; its address is the one its provider gave it.
	host := newFakeHost(t, 10)
	host.poolEnabled = true
	token := tokenOf(t, ud)
	hostURL, _ := url.Parse(host.srv.URL)
	body := map[string]any{"name": first, "url": "http://203.0.113.99:" + hostURL.Port(), "token": host.token, "region": "us"}
	if code, out := e.do(nil, http.MethodPost, "/api/v1/register/host", map[string]any{"name": "other", "url": body["url"],
		"token": host.token, "region": "eu"}, operatorHdr(token)); code != 403 {
		t.Fatalf("another name with a machine token: %d %v", code, out)
	}
	if code, out := e.do(nil, http.MethodPost, "/api/v1/register/host", body, operatorHdr(token)); code != 200 {
		t.Fatalf("machine registration: %d %v", code, out)
	}
	eventually(t, "the made host polled", func() bool {
		m := hostNamed(e, first)
		return m != nil && m["reachable"] == true && m["region"] == "eu" && m["operator"] == provisionedOperator
	})
	if code, _ := e.do(nil, http.MethodDelete, "/api/v1/register/host/someone", nil, operatorHdr(token)); code != 403 {
		t.Fatalf("a machine token removed another host: %d", code)
	}
	// server-host's own cycle with it: renew (the same POST), leave, and register again.
	for _, step := range []struct{ method, path string }{{http.MethodPost, "/api/v1/register/host"},
		{http.MethodDelete, "/api/v1/register/host/" + first}, {http.MethodPost, "/api/v1/register/host"}} {
		var b any
		if step.method == http.MethodPost {
			b = body
		}
		if code, out := e.do(nil, step.method, step.path, b, operatorHdr(token)); code != 200 {
			t.Fatalf("%s %s with the machine token: %d %v", step.method, step.path, code, out)
		}
	}
	eventually(t, "the made host back after leaving", func() bool {
		m := hostNamed(e, first)
		return m != nil && m["reachable"] == true
	})

	// The master reserves 9 rooms here: 4 free games on the spare, so 5 short = 3 hosts, capped at 3 machines in all.
	e.s.master = &masterLink{demand: []Demand{{Region: "eu", Rooms: 9, Seats: 30}}, inFlight: map[string]bool{}, demandAt: time.Now()}
	tick()
	if n := len(mem.names()); n != 3 {
		t.Fatalf("after demand 9: %d machines %v", n, mem.names())
	}
	if got := pv.pendingByRegion()["eu"]; got != 2 {
		t.Fatalf("pending: %d", got)
	}

	// The two new ones never register: they go after register_minutes, with their tokens.
	e.s.master.demand = nil
	*now = now.Add(2 * time.Minute)
	tick()
	if names := mem.names(); len(names) != 1 || names[0] != first {
		t.Fatalf("unregistered machines kept: %v", names)
	}
	keys, _ := e.store.Keys(ctx, "vmtoken:")
	if len(keys) != 1 {
		t.Fatalf("tokens left: %v", keys)
	}

	// The registered spare gets a game for a while; with no spare asked for it goes once idle long enough after it.
	pv.cfg.Regions[0].WarmSpare = 0
	queued := func(n int) {
		t.Helper()
		host.mu.Lock()
		host.requests = make([]map[string]any, n)
		host.mu.Unlock()
		eventually(t, "the host's queue seen", func() bool { m := hostNamed(e, first); return m != nil && m["pool_queued"] == float64(n) })
	}
	queued(1)
	tick()
	*now = now.Add(5 * time.Minute)
	tick()
	if len(mem.names()) != 1 {
		t.Fatal("a busy host was removed")
	}
	queued(0)
	tick() // idle from now
	*now = now.Add(30 * time.Second)
	tick()
	if len(mem.names()) != 1 || e.s.draining(first) {
		t.Fatal("removed or taken out before idle_minutes")
	}
	// Idle long enough: first taken out of placement, then removed on a later tick after a fresh read of the host.
	*now = now.Add(time.Minute)
	tick()
	if len(mem.names()) != 1 || !e.s.draining(first) {
		t.Fatalf("not taken out first: machines %v, draining %v", mem.names(), e.s.draining(first))
	}
	tick() // too soon after the mark: the last poll may predate a game placed meanwhile
	if len(mem.names()) != 1 {
		t.Fatal("removed in the same breath as it was marked")
	}
	// A game arrives while it is being removed: it stays.
	host.mu.Lock()
	host.requests = make([]map[string]any, 1)
	host.mu.Unlock()
	time.Sleep(200 * time.Millisecond)
	tick()
	if len(mem.names()) != 1 || e.s.draining(first) {
		t.Fatalf("a host that got a game was removed or kept out: %v %v", mem.names(), e.s.draining(first))
	}
	queued(0)
	tick() // idle again from now
	*now = now.Add(2 * time.Minute)
	tick() // marked
	time.Sleep(200 * time.Millisecond)
	tick() // removed
	if len(mem.names()) != 0 {
		t.Fatalf("idle host kept: %v", mem.names())
	}
	if hostNamed(e, first) != nil {
		eventually(t, "the removed host's registration gone", func() bool { return hostNamed(e, first) == nil })
	}
	if keys, _ := e.store.Keys(ctx, "vmtoken:"); len(keys) != 0 {
		t.Fatalf("the removed machine's token kept: %v", keys)
	}
	// Its token doesn't register anything now.
	if code, _ := e.do(nil, http.MethodPost, "/api/v1/register/host", body, operatorHdr(token)); code != 401 {
		t.Fatalf("a removed machine's token registered: %d", code)
	}
}

func TestProvisionerAfterARestart(t *testing.T) {
	e, mem, now := planeEnv(t, "", nil)
	pv := e.s.prov
	ctx := context.Background()
	if err := pv.tick(ctx, pv.cfg.Regions[0]); err != nil {
		t.Fatal(err)
	}
	if len(mem.names()) != 1 {
		t.Fatalf("spare: %v", mem.names())
	}
	// The plane restarts with the machine running and not registered yet (its next heartbeat is still to come).
	pv2, err := newProvisioner(e.s, pv.cfg, "plane1")
	if err != nil {
		t.Fatal(err)
	}
	pv2.provs["cloud"] = mem
	*now = now.Add(time.Hour)
	pv2.now = func() time.Time { return *now }
	pv2.started = *now
	e.s.prov = pv2
	if err := pv2.tick(ctx, pv2.cfg.Regions[0]); err != nil {
		t.Fatal(err)
	}
	if len(mem.names()) != 1 {
		t.Fatalf("a restart removed or added machines: %v", mem.names())
	}
	// Still unregistered a whole register window after the restart: now it goes.
	*now = now.Add(2 * time.Minute)
	if err := pv2.tick(ctx, pv2.cfg.Regions[0]); err != nil {
		t.Fatal(err)
	}
	if n := len(mem.deleted); n != 1 {
		t.Fatalf("deleted after the window: %d", n)
	}
	// The removed machine's token went with it; the one left is the new spare's (made in the same tick).
	if keys, _ := e.store.Keys(ctx, "vmtoken:"); len(keys) != len(mem.names()) {
		t.Fatalf("tokens %d for %d machines after a restart's removal", len(keys), len(mem.names()))
	}
	// Without Redis the plane won't provision at all.
	kept := e.s.store
	e.s.store = newMemStore()
	err = e.s.startPlane(e.s.cfg.Load())
	e.s.store = kept
	if err == nil || !strings.Contains(err.Error(), "--redis") {
		t.Fatalf("provisioning on the memory cache: %v", err)
	}
}

func TestProvisionerCountsMachinesItsCloudDoesntList(t *testing.T) {
	e, mem, _ := planeEnv(t, "", nil)
	mem.dropTag = true
	pv := e.s.prov
	e.s.master = &masterLink{demand: []Demand{{Region: "eu", Rooms: 4}}, inFlight: map[string]bool{}, demandAt: time.Now()}
	for i := 0; i < 5; i++ {
		if err := pv.tick(context.Background(), pv.cfg.Regions[0]); err != nil {
			t.Fatal(err)
		}
	}
	if n := len(mem.names()); n != 2 {
		t.Fatalf("a cloud that drops the tag got %d machines (want the 2 the demand needs, once)", n)
	}
}

func TestShippedBootTemplate(t *testing.T) {
	b, err := os.ReadFile(filepath.Join("..", "..", "provision", "cloud-init.sh.tmpl"))
	if err != nil {
		t.Fatal(err)
	}
	dir := t.TempDir()
	writeFile(t, dir, "boot.tmpl", string(b))
	writeFile(t, dir, "c.yaml", "oidc:\n  issuer: http://idp\n  client_id: x\n"+strings.Replace(provisionYAML, "games_per_host: 2", "games_per_host: 3", 1))
	cfg, err := loadConfig(filepath.Join(dir, "c.yaml"))
	if err != nil {
		t.Fatal(err)
	}
	r := cfg.Provision.Regions[0]
	var out strings.Builder
	if err := r.userData.Execute(&out, userData("scfa-eu-abc123", r, "tok0123456789abcdef", "https://plane.example.org")); err != nil {
		t.Fatal(err)
	}
	text := out.String()
	for _, want := range []string{"#!/bin/sh", "'tok0123456789abcdef'", "SCFA_NAME=scfa-eu-abc123", "SCFA_REGION=eu",
		"SCFA_CONTROL=https://plane.example.org", `"max_games":3`, "--control-key-file /etc/scfa/register.token"} {
		if !strings.Contains(text, want) {
			t.Errorf("rendered template lacks %q", want)
		}
	}
	if strings.Contains(text, "\r") || strings.Contains(text, "{{") {
		t.Errorf("rendered template has CR or an unfilled field")
	}
}

func TestProvisionConfigRefusals(t *testing.T) {
	bad := map[string]string{
		"no max":       strings.Replace(provisionYAML, "max_hosts: 3", "max_hosts: 0", 1),
		"spare > max":  strings.Replace(provisionYAML, "warm_spare: 1", "warm_spare: 4", 1),
		"no provider":  strings.Replace(provisionYAML, "provider: cloud", "provider: nope", 1),
		"bad kind":     strings.Replace(provisionYAML, "kind: script", "kind: aws", 1),
		"no user data": strings.Replace(provisionYAML, "user_data_file: boot.tmpl", "user_data_file: missing.tmpl", 1),
	}
	for name, y := range bad {
		dir := t.TempDir()
		writeFile(t, dir, "boot.tmpl", "x")
		writeFile(t, dir, "c.yaml", "oidc:\n  issuer: http://idp\n  client_id: x\n"+y)
		if _, err := loadConfig(filepath.Join(dir, "c.yaml")); err == nil {
			t.Errorf("%s: accepted", name)
		}
	}
}

// fakeMaster is the master's side of the link: it checks every call's signature and hands out one launch.
type fakeMaster struct {
	t   *testing.T
	pub ed25519.PublicKey
	srv *httptest.Server

	mu       sync.Mutex
	beats    []PlaneReport
	launches []Launch
	reports  map[string]map[string]any
	said     []string // every report's room and state, in order
	state    string   // what the rooms are after a report; empty: the answer doesn't say
	nonces   map[string]bool
	early    int // work polls before the first heartbeat (the real master answers them 404)
}

func (f *fakeMaster) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	_, body, err := opsig.Verify(r, time.Now(), func(id string) (ed25519.PublicKey, error) {
		if id != opsig.KeyID(f.pub) {
			return nil, errors.New("unknown key")
		}
		return f.pub, nil
	}, func(n string) bool {
		f.mu.Lock()
		defer f.mu.Unlock()
		old := f.nonces[n]
		f.nonces[n] = true
		return old
	})
	if err != nil {
		w.WriteHeader(401)
		_, _ = io.WriteString(w, `{"ok":false,"error":"`+err.Error()+`"}`)
		return
	}
	f.mu.Lock()
	defer f.mu.Unlock()
	switch {
	case r.Method == http.MethodPut && r.URL.Path == "/api/v1/planes/plane1":
		var rep PlaneReport
		_ = json.Unmarshal(body, &rep)
		f.beats = append(f.beats, rep)
		_, _ = io.WriteString(w, `{"ok":true,"status":"active","level":"community","heartbeat_seconds":0.05}`)
	case r.Method == http.MethodGet && r.URL.Path == "/api/v1/planes/plane1/work":
		if len(f.beats) == 0 {
			f.early++
			w.WriteHeader(404)
			_, _ = io.WriteString(w, `{"ok":false,"error":"send a heartbeat first"}`)
			return
		}
		launches := []Launch{}
		for _, l := range f.launches {
			if f.reports[l.Room] == nil {
				launches = append(launches, l)
			}
		}
		b, _ := json.Marshal(map[string]any{"ok": true, "launches": launches, "demand": []Demand{{Region: "eu", Rooms: len(launches), Seats: 2}}})
		f.mu.Unlock()
		time.Sleep(20 * time.Millisecond) // a short long poll
		f.mu.Lock()
		_, _ = w.Write(b)
	case r.Method == http.MethodPost && strings.HasPrefix(r.URL.Path, "/api/v1/planes/plane1/rooms/"):
		var rep map[string]any
		_ = json.Unmarshal(body, &rep)
		room := strings.TrimPrefix(r.URL.Path, "/api/v1/planes/plane1/rooms/")
		f.reports[room] = rep
		f.said = append(f.said, fmt.Sprint(room, " ", rep["state"]))
		_, _ = io.WriteString(w, `{"ok":true,"state":"`+f.state+`"}`)
	default:
		w.WriteHeader(404)
	}
}

func TestMasterLinkLaunchesARoom(t *testing.T) {
	priv, pemBytes, err := opsig.Generate()
	if err != nil {
		t.Fatal(err)
	}
	fm := &fakeMaster{t: t, pub: priv.Public().(ed25519.PublicKey), reports: map[string]map[string]any{}, nonces: map[string]bool{},
		launches: []Launch{{Room: "room1", Region: "eu", Map: "scmp_009", Name: "Friday",
			Seats: []seatIn{{UID: uidPlayerA, Name: "PlayerA"}, {UID: uidPlayerB, Name: "PlayerB"}}}}}
	fm.srv = httptest.NewServer(fm)
	t.Cleanup(fm.srv.Close)

	h := newFakeHost(t, 10)
	h.poolEnabled, h.autoLobby = true, true
	e := newEnv(t, map[string]*fakeHost{"eu-1": h}, envOpts{store: testStore(t), files: map[string]string{"op.key": string(pemBytes)},
		extraYAML: "master:\n  url: " + fm.srv.URL + "\n  name: plane1\n  key_file: op.key\n  heartbeat_seconds: 0.05\n"})
	eventually(t, "the host polled", func() bool { m := hostNamed(e, "eu-1"); return m != nil && m["reachable"] == true })
	if err := e.s.startPlane(e.s.cfg.Load()); err != nil {
		t.Fatal(err)
	}
	eventually(t, "the room handed back", func() bool {
		fm.mu.Lock()
		defer fm.mu.Unlock()
		return fm.reports["room1"] != nil
	})
	fm.mu.Lock()
	rep := fm.reports["room1"]
	beats := len(fm.beats)
	var lastBeat PlaneReport
	if beats > 0 {
		lastBeat = fm.beats[beats-1]
	}
	fm.mu.Unlock()
	if rep["state"] != "handed" || rep["host"] != "eu-1" {
		t.Fatalf("report: %v", rep)
	}
	join, _ := rep["join"].(map[string]any)
	if !strings.Contains(join[strconv.Itoa(uidPlayerA)].(string), "/serveruid 10") || join[strconv.Itoa(uidPlayerB)] == nil {
		t.Fatalf("join lines: %v", join)
	}
	if beats == 0 || len(lastBeat.Regions) != 1 || lastBeat.Regions[0].Region != "eu" || lastBeat.Regions[0].Hosts != 1 {
		t.Fatalf("heartbeat: %d %+v", beats, lastBeat)
	}
	fm.mu.Lock()
	early := fm.early
	fm.mu.Unlock()
	if early != 0 {
		t.Fatalf("%d work polls before the first heartbeat", early)
	}
	// The request went to the host once, with both players.
	h.mu.Lock()
	reqs := len(h.requests)
	seats, _ := h.requests[0]["seats"].([]any)
	h.mu.Unlock()
	if reqs != 1 || len(seats) != 2 {
		t.Fatalf("host requests: %d, seats %v", reqs, seats)
	}
	// A launch the master sends again is followed, not made again.
	rec, err := e.s.master.launchRecordOf(context.Background(), fm.launches[0])
	if err != nil || rec.Host != "eu-1" {
		t.Fatalf("again: %v %v", rec, err)
	}
	h.mu.Lock()
	reqs = len(h.requests)
	h.mu.Unlock()
	if reqs != 1 {
		t.Fatalf("made twice: %d", reqs)
	}
	if st := e.s.master.state(); st["status"] != "active" || st["level"] != "community" {
		t.Fatalf("link state: %v", st)
	}
}

func TestARoomGoesOnlyToAHostWithItsGameVersion(t *testing.T) {
	priv, pemBytes, err := opsig.Generate()
	if err != nil {
		t.Fatal(err)
	}
	seats := []seatIn{{UID: uidPlayerA, Name: "PlayerA"}, {UID: uidPlayerB, Name: "PlayerB"}}
	fm := &fakeMaster{t: t, pub: priv.Public().(ed25519.PublicKey), reports: map[string]map[string]any{}, nonces: map[string]bool{},
		launches: []Launch{{Room: "new", Region: "eu", Map: "scmp_009", Seats: seats, GameVersion: 3841},
			{Room: "none", Region: "eu", Map: "scmp_009", Seats: seats, GameVersion: 3839}}}
	fm.srv = httptest.NewServer(fm)
	t.Cleanup(fm.srv.Close)
	// The idle host has older game data, one says nothing of its data, and the busy one is the one that fits.
	older, silent, fits := newFakeHost(t, 10), newFakeHost(t, 20), newFakeHost(t, 90)
	older.gameVersion, fits.gameVersion = 3840, 3841
	hosts := map[string]*fakeHost{"eu-old": older, "eu-silent": silent, "eu-new": fits}
	for _, h := range hosts {
		h.poolEnabled, h.autoLobby = true, true
	}
	e := newEnv(t, hosts, envOpts{store: testStore(t), files: map[string]string{"op.key": string(pemBytes)},
		extraYAML: "master:\n  url: " + fm.srv.URL + "\n  name: plane1\n  key_file: op.key\n  heartbeat_seconds: 0.05\n"})
	eventually(t, "the hosts polled", func() bool {
		for name := range hosts {
			if m := hostNamed(e, name); m == nil || m["reachable"] != true {
				return false
			}
		}
		return true
	})
	if err := e.s.startPlane(e.s.cfg.Load()); err != nil {
		t.Fatal(err)
	}
	eventually(t, "both rooms answered", func() bool {
		fm.mu.Lock()
		defer fm.mu.Unlock()
		return fm.reports["new"] != nil && fm.reports["none"] != nil
	})
	fm.mu.Lock()
	taken, refused, beat := fm.reports["new"], fm.reports["none"], fm.beats[len(fm.beats)-1]
	fm.mu.Unlock()
	if taken["state"] != "handed" || taken["host"] != "eu-new" {
		t.Fatalf("a room of 3841: %v", taken)
	}
	if why := fmt.Sprint(refused["error"]); refused["state"] != "failed" || !strings.Contains(why, "game version 3839") || !strings.Contains(why, "eu-old has 3840") {
		t.Fatalf("a room that no host fits: %v", refused)
	}
	fits.mu.Lock()
	asked := fmt.Sprint(fits.requests[0]["game_version"])
	fits.mu.Unlock()
	if asked != "3841" {
		t.Fatalf("the host was asked for game version %s", asked)
	}
	for name, h := range map[string]*fakeHost{"eu-old": older, "eu-silent": silent} {
		h.mu.Lock()
		if len(h.requests) != 0 {
			t.Errorf("%s was asked for a game", name)
		}
		h.mu.Unlock()
	}
	want := []VersionCapacity{{Version: 3840, Hosts: 1, FreeGames: 4}, {Version: 3841, Hosts: 1, FreeGames: 4}}
	got := beat.Regions[0]
	got.GameVersions[1].FreeGames = 4 // a request that was seen meanwhile takes one
	if got.Hosts != 3 || !slices.Equal(got.GameVersions, want) {
		t.Fatalf("heartbeat: %+v", got)
	}
}

func TestProvisionerCountsOnlyHostsOfTheImagesGameVersion(t *testing.T) {
	for _, c := range []struct{ host, machines int }{{3840, 1}, {3841, 0}, {0, 0}} {
		h := newFakeHost(t, 10)
		h.poolEnabled, h.gameVersion = true, c.host
		e, mem, _ := planeEnvOf(t, map[string]*fakeHost{"eu-1": h}, "", nil)
		eventually(t, "the host polled", func() bool { m := hostNamed(e, "eu-1"); return m != nil && m["reachable"] == true })
		r := e.s.prov.cfg.Regions[0]
		r.WarmSpare, r.GameVersion = 0, 3841
		e.s.master = &masterLink{status: "active", demand: []Demand{{Region: "eu", Rooms: 1}}, inFlight: map[string]bool{}, demandAt: time.Now()}
		if err := e.s.prov.tick(context.Background(), r); err != nil {
			t.Fatal(err)
		}
		if n := len(mem.names()); n != c.machines {
			t.Errorf("a room of 3841 and a host with %d: %d machines, want %d", c.host, n, c.machines)
		}
	}
}

// A new image has newer game data: the machine with the old data makes room for one that can take the rooms.
func TestProvisionerReplacesAMachineWithOldGameData(t *testing.T) {
	e, mem, _ := planeEnv(t, "", nil)
	pv := e.s.prov
	r := pv.cfg.Regions[0]
	r.MaxHosts, r.GameVersion = 1, 3840
	tick := func() {
		t.Helper()
		if err := pv.tick(context.Background(), r); err != nil {
			t.Fatal(err)
		}
	}
	tick()
	first := mem.names()[0]
	host := newFakeHost(t, 10)
	host.poolEnabled, host.gameVersion = true, 3840
	hostURL, _ := url.Parse(host.srv.URL)
	body := map[string]any{"name": first, "url": "http://203.0.113.99:" + hostURL.Port(), "token": host.token, "region": "eu"}
	if code, out := e.do(nil, http.MethodPost, "/api/v1/register/host", body, operatorHdr(tokenOf(t, mem.data[first]))); code != 200 {
		t.Fatalf("registration: %d %v", code, out)
	}
	eventually(t, "the made host polled", func() bool { m := hostNamed(e, first); return m != nil && m["reachable"] == true })

	r.GameVersion = 3841
	// A room of the old version is still reserved here: its machine stays, although a new one is wanted too.
	e.s.master = &masterLink{status: "active", inFlight: map[string]bool{}, demandAt: time.Now(),
		demand: []Demand{{Region: "eu", GameVersion: 3840, Rooms: 1}, {Region: "eu", GameVersion: 3841, Rooms: 1}}}
	tick()
	if e.s.draining(first) || len(mem.names()) != 1 {
		t.Fatalf("a machine whose rooms wait was taken out: %v", mem.names())
	}
	// Only the new version's room is left: the idle machine goes at once, since max_hosts leaves no other place.
	e.s.master.demand = e.s.master.demand[1:]
	tick()
	if !e.s.draining(first) {
		t.Fatal("the machine with old game data kept the only place")
	}
	time.Sleep(200 * time.Millisecond)
	tick() // removed after a fresh read
	tick() // its place is free
	if names := mem.names(); len(names) != 1 || names[0] == first {
		t.Fatalf("no machine with the new game data: %v", names)
	}
}

func TestKeyFileMustBeEd25519(t *testing.T) {
	dir := t.TempDir()
	writeFile(t, dir, "op.key", "just-a-shared-secret-0123456789")
	writeFile(t, dir, "c.yaml", "oidc:\n  issuer: http://idp\n  client_id: x\nmaster:\n  url: http://m\n  name: p\n  key_file: op.key\n")
	if _, err := loadConfig(filepath.Join(dir, "c.yaml")); err == nil {
		t.Fatal("a plain secret was taken as the operator key")
	}
	_ = os.Remove(filepath.Join(dir, "op.key"))
}

func TestMasterLinkWaitsForEveryPlayersLine(t *testing.T) {
	priv, pemBytes, err := opsig.Generate()
	if err != nil {
		t.Fatal(err)
	}
	fm := &fakeMaster{t: t, pub: priv.Public().(ed25519.PublicKey), reports: map[string]map[string]any{}, nonces: map[string]bool{},
		launches: []Launch{{Room: "room2", Region: "eu", Map: "scmp_009",
			Seats: []seatIn{{UID: uidPlayerA, Name: "PlayerA"}, {UID: uidPlayerB, Name: "PlayerB"}, {UID: uidCaster, Name: "Caster"}}}}}
	fm.srv = httptest.NewServer(fm)
	t.Cleanup(fm.srv.Close)
	h := newFakeHost(t, 10)
	h.poolEnabled, h.autoLobby, h.noJoinFor = true, true, uidCaster
	old := launchWait
	launchWait = 300 * time.Millisecond
	t.Cleanup(func() { launchWait = old })
	e := newEnv(t, map[string]*fakeHost{"eu-1": h}, envOpts{store: testStore(t), files: map[string]string{"op.key": string(pemBytes)},
		extraYAML: "master:\n  url: " + fm.srv.URL + "\n  name: plane1\n  key_file: op.key\n  heartbeat_seconds: 0.05\n"})
	eventually(t, "the host polled", func() bool { m := hostNamed(e, "eu-1"); return m != nil && m["reachable"] == true })
	if err := e.s.startPlane(e.s.cfg.Load()); err != nil {
		t.Fatal(err)
	}
	eventually(t, "the room reported", func() bool {
		fm.mu.Lock()
		defer fm.mu.Unlock()
		return fm.reports["room2"] != nil
	})
	fm.mu.Lock()
	rep := fm.reports["room2"]
	fm.mu.Unlock()
	if rep["state"] != "failed" || !strings.Contains(fmt.Sprint(rep["error"]), "join lines") {
		t.Fatalf("a room short of a player's line was handed: %v", rep)
	}
	// The failed launch leaves nothing behind: its request is cancelled on the host and its record is gone, so the
	// master may send the room here again.
	eventually(t, "the record gone and the request cancelled", func() bool {
		_, kept, _ := e.store.Get(context.Background(), launchKey("room2"))
		h.mu.Lock()
		defer h.mu.Unlock()
		return !kept && len(h.requests) == 1 && h.requests[0]["state"] == "cancelled"
	})
}

func TestProvisionerStopsGrowingForASuspendedOperator(t *testing.T) {
	e, mem, _ := planeEnv(t, "", nil)
	e.s.master = &masterLink{status: "suspended", demand: []Demand{{Region: "eu", Rooms: 4}}, inFlight: map[string]bool{}, demandAt: time.Now()}
	if err := e.s.prov.tick(context.Background(), e.s.prov.cfg.Regions[0]); err != nil {
		t.Fatal(err)
	}
	if n := len(mem.names()); n != 0 {
		t.Fatalf("a suspended operator's plane made %d machines", n)
	}
	e.s.master.status = "active"
	if err := e.s.prov.tick(context.Background(), e.s.prov.cfg.Regions[0]); err != nil {
		t.Fatal(err)
	}
	if n := len(mem.names()); n != 2 {
		t.Fatalf("active again: %d machines, want 2", n)
	}
}

func TestMachineAddressFromTheProvidersList(t *testing.T) {
	e, mem, _ := planeEnv(t, "", nil)
	mem.createNoIP = true // like OpenStack: the create answer has no address yet
	pv := e.s.prov
	if err := pv.tick(context.Background(), pv.cfg.Regions[0]); err != nil {
		t.Fatal(err)
	}
	if err := pv.tick(context.Background(), pv.cfg.Regions[0]); err != nil { // the list now gives the address
		t.Fatal(err)
	}
	name := mem.names()[0]
	host := newFakeHost(t, 10)
	hostURL, _ := url.Parse(host.srv.URL)
	body := map[string]any{"name": name, "url": "http://203.0.113.99:" + hostURL.Port(), "token": host.token}
	hdr := operatorHdr(tokenOf(t, mem.data[name]))
	hdr["X-Forwarded-For"] = "198.51.100.200"
	if code, out := e.do(nil, http.MethodPost, "/api/v1/register/host", body, hdr); code != 200 {
		t.Fatalf("register: %d %v", code, out)
	}
	eventually(t, "the machine polled at its listed address", func() bool {
		m := hostNamed(e, name)
		return m != nil && m["reachable"] == true
	})
}

func TestProvisionerAfterARestartWithACloudThatDropsTheTag(t *testing.T) {
	e, mem, now := planeEnv(t, "", nil)
	mem.dropTag = true
	pv := e.s.prov
	ctx := context.Background()
	if err := pv.tick(ctx, pv.cfg.Regions[0]); err != nil {
		t.Fatal(err)
	}
	if len(mem.names()) != 1 {
		t.Fatalf("spare: %v", mem.names())
	}
	// A restart loses the plane's memory of the machine; its stored token still names it.
	pv2, err := newProvisioner(e.s, pv.cfg, "plane1")
	if err != nil {
		t.Fatal(err)
	}
	pv2.provs["cloud"] = mem
	*now = now.Add(time.Hour)
	pv2.now = func() time.Time { return *now }
	pv2.started = *now
	e.s.prov = pv2
	if err := pv2.tick(ctx, pv2.cfg.Regions[0]); err != nil {
		t.Fatal(err)
	}
	if len(mem.names()) != 1 {
		t.Fatalf("after a restart the unlisted machine wasn't counted: %v", mem.names())
	}
	// It never registers: it is deleted by its id, and a new spare takes its place.
	*now = now.Add(2 * time.Minute)
	if err := pv2.tick(ctx, pv2.cfg.Regions[0]); err != nil {
		t.Fatal(err)
	}
	if len(mem.deleted) != 1 || len(mem.names()) != 1 {
		t.Fatalf("deleted %v, left %v", mem.deleted, mem.names())
	}
	// A machine deleted by hand at the cloud: its token goes on the next window without an error.
	for id := range mem.vms {
		delete(mem.vms, id)
	}
	*now = now.Add(3 * time.Minute)
	if err := pv2.tick(ctx, pv2.cfg.Regions[0]); err != nil {
		t.Fatal(err)
	}
	if mem.missing != 1 {
		t.Fatalf("the hand-deleted machine: %d deletes of missing machines", mem.missing)
	}
}

func TestMasterLinkStopsGrowingWhenItsKeyIsRefused(t *testing.T) {
	e, _, _ := planeEnv(t, "", nil)
	_, priv, _ := ed25519.GenerateKey(nil)
	answer := atomic.Int32{}
	answer.Store(200)
	ms := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		code := int(answer.Load())
		w.WriteHeader(code)
		if code == 200 {
			_, _ = w.Write([]byte(`{"status":"active","level":"trusted","heartbeat_seconds":0.02}`))
		} else {
			_, _ = w.Write([]byte(`{"error":"this key was revoked"}`))
		}
	}))
	defer ms.Close()
	m := newMasterLink(e.s, MasterConfig{URL: ms.URL, Name: "p1", HeartbeatSeconds: 0.02, key: priv})
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	go m.heartbeats(ctx)
	waitFor := func(want bool) {
		deadline := time.Now().Add(5 * time.Second)
		for m.mayGrow() != want {
			if time.Now().After(deadline) {
				t.Fatalf("mayGrow stayed %v (status %q)", !want, m.state()["status"])
			}
			time.Sleep(10 * time.Millisecond)
		}
	}
	waitFor(true)
	answer.Store(401)
	waitFor(false)
	answer.Store(200)
	waitFor(true)
	// Demand the master gave long ago doesn't count.
	m.mu.Lock()
	m.demand, m.demandAt = []Demand{{Region: "eu", Rooms: 5}}, time.Now().Add(-demandHold-time.Second)
	m.mu.Unlock()
	if d := m.Demand(); d != nil {
		t.Fatalf("stale demand: %v", d)
	}
}
