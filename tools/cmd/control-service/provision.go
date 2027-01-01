package main

// Provisioning (docs/servers/PROVISIONING.md): the plane makes and removes its hosts' machines at cloud providers as demand
// asks. A provider is a small API subset (Provider: create, list, delete by tag), so any cloud, or an operator's own
// script, fits behind it. Per region the plane keeps enough hosts for the rooms the master reserved here plus a warm
// spare, removes a machine it made once it has been idle long enough, and removes one that never registered.
//
// A machine registers its server-host with a one-time token made for it (registration.go accepts it in place of an
// operator key, for that machine's name only), so no machine holds the operator's key.

import (
	"bytes"
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"os"
	"sort"
	"strings"
	"sync"
	"text/template"
	"time"
)

// ProvisionConfig is the provisioner's part of the configuration.
type ProvisionConfig struct {
	Providers []ProviderConfig  `yaml:"providers"`
	Regions   []RegionProvision `yaml:"regions"`
	// ControlURL is where a new machine's server-host reaches this service to register; default public_url.
	ControlURL string `yaml:"control_url"`
	// Prefix starts every machine's name, so the plane finds its own machines among an account's others; default
	// "scfa-".
	Prefix          string  `yaml:"prefix"`
	IntervalSeconds float64 `yaml:"interval_seconds"` // default 20
}

// ProviderConfig is one cloud account.
type ProviderConfig struct {
	Name      string `yaml:"name"`
	Kind      string `yaml:"kind"`       // hetzner, timeweb, openstack (Selectel and other OpenStack clouds), script
	TokenFile string `yaml:"token_file"` // hetzner, timeweb: the API token
	API       string `yaml:"api"`        // the API root; default the provider's public one
	// OpenStack (Selectel): Keystone v3 password auth, then Nova from the catalog (or ComputeURL).
	AuthURL      string `yaml:"auth_url"`
	Username     string `yaml:"username"`
	PasswordFile string `yaml:"password_file"`
	UserDomain   string `yaml:"user_domain"`
	ProjectID    string `yaml:"project_id"`
	ComputeURL   string `yaml:"compute_url"`
	OSRegion     string `yaml:"os_region"` // the catalog's region for Nova
	// Script: a command given one JSON request on stdin, answering one JSON object on stdout.
	Command []string `yaml:"command"`

	token    string
	password string
}

// RegionProvision says how to make hosts in one region.
type RegionProvision struct {
	Region     string `yaml:"region"`
	Provider   string `yaml:"provider"`    // a provider's name
	Location   string `yaml:"location"`    // hetzner location, openstack availability zone, timeweb availability_zone
	ServerType string `yaml:"server_type"` // hetzner server type, openstack flavor id, timeweb preset id
	Image      string `yaml:"image"`       // the image (snapshot) with server-host and the game data on it
	// GameVersion is FAF's version of the game data on that image, such as 3841: a room of another version waits for no
	// machine here. 0: not said, and a room waits only while the region has no host yet.
	GameVersion int      `yaml:"game_version"`
	Network     string   `yaml:"network"`   // openstack network id
	VolumeGB    int      `yaml:"volume_gb"` // openstack: boot from a volume of this size (0: the flavor's disk)
	SSHKeys     []string `yaml:"ssh_keys"`
	MaxHosts    int      `yaml:"max_hosts"`  // the most machines the plane keeps here
	WarmSpare   int      `yaml:"warm_spare"` // idle hosts kept ready
	// GamesPerHost is how many games one new host takes (its pool's max_games); default 2.
	GamesPerHost    int     `yaml:"games_per_host"`
	IdleMinutes     float64 `yaml:"idle_minutes"`     // a made host idle this long goes; default 20
	RegisterMinutes float64 `yaml:"register_minutes"` // a made machine not registered after this goes; default 10
	// UserDataFile is the machine's first-boot script (cloud-init), a Go template of .Name .Region .Token .Control.
	UserDataFile string `yaml:"user_data_file"`

	userData *template.Template
}

func (p *ProvisionConfig) check(c *Config) error {
	if len(p.Regions) == 0 && len(p.Providers) == 0 {
		return nil
	}
	if p.ControlURL == "" {
		p.ControlURL = c.PublicURL
	}
	if p.Prefix == "" {
		p.Prefix = "scfa-"
	}
	if p.IntervalSeconds <= 0 {
		p.IntervalSeconds = 20
	}
	names := map[string]*ProviderConfig{}
	for i := range p.Providers {
		pc := &p.Providers[i]
		if !nameRe.MatchString(pc.Name) || names[pc.Name] != nil {
			return fmt.Errorf("provider name %q: lowercase letters, digits and dashes, unique", pc.Name)
		}
		names[pc.Name] = pc
		var err error
		switch pc.Kind {
		case "hetzner", "timeweb":
			if pc.TokenFile == "" {
				return fmt.Errorf("provider %s needs token_file", pc.Name)
			}
			if pc.token, err = readSecret(c.file(pc.TokenFile), 8); err != nil {
				return fmt.Errorf("provider %s: %w", pc.Name, err)
			}
		case "openstack":
			if pc.AuthURL == "" || pc.Username == "" || pc.PasswordFile == "" || pc.ProjectID == "" {
				return fmt.Errorf("provider %s needs auth_url, username, password_file and project_id", pc.Name)
			}
			if pc.password, err = readSecret(c.file(pc.PasswordFile), 1); err != nil {
				return fmt.Errorf("provider %s: %w", pc.Name, err)
			}
		case "script":
			if len(pc.Command) == 0 {
				return fmt.Errorf("provider %s needs command", pc.Name)
			}
		default:
			return fmt.Errorf("provider %s: kind %q isn't hetzner, timeweb, openstack or script", pc.Name, pc.Kind)
		}
	}
	seen := map[string]bool{}
	for i := range p.Regions {
		r := &p.Regions[i]
		if r.Region == "" || seen[r.Region] {
			return fmt.Errorf("region %q: named once", r.Region)
		}
		seen[r.Region] = true
		if names[r.Provider] == nil {
			return fmt.Errorf("region %s: no provider %q", r.Region, r.Provider)
		}
		if r.MaxHosts <= 0 {
			return fmt.Errorf("region %s: max_hosts is needed (the most machines it may cost)", r.Region)
		}
		if r.WarmSpare < 0 || r.WarmSpare > r.MaxHosts {
			return fmt.Errorf("region %s: warm_spare is 0..max_hosts", r.Region)
		}
		if r.GamesPerHost <= 0 {
			r.GamesPerHost = 2
		}
		if r.IdleMinutes <= 0 {
			r.IdleMinutes = 20
		}
		if r.RegisterMinutes <= 0 {
			r.RegisterMinutes = 10
		}
		if r.Image == "" || r.ServerType == "" {
			return fmt.Errorf("region %s needs image and server_type", r.Region)
		}
		if r.UserDataFile == "" {
			return fmt.Errorf("region %s needs user_data_file (the machine's first-boot script)", r.Region)
		}
		b, err := os.ReadFile(c.file(r.UserDataFile))
		if err != nil {
			return fmt.Errorf("region %s: %w", r.Region, err)
		}
		// A script edited or checked out on Windows has CRLF lines, which a Linux shell reads as part of each command.
		text := strings.ReplaceAll(string(b), "\r\n", "\n")
		if r.userData, err = template.New(r.Region).Option("missingkey=error").Parse(text); err != nil {
			return fmt.Errorf("region %s: user_data_file: %w", r.Region, err)
		}
	}
	return nil
}

// VM is a machine as a provider reports it.
type VM struct {
	ID      string    `json:"id"`
	Name    string    `json:"name"`
	IP      string    `json:"ip"`
	Status  string    `json:"status"`
	Created time.Time `json:"created"`
}

// VMSpec is what a new machine is made from.
type VMSpec struct {
	Name     string
	Region   RegionProvision
	UserData string
	Tag      string // the plane's mark: a label, a metadata entry or a comment, as the provider has
}

// Provider is the API subset a cloud needs to give a plane.
type Provider interface {
	Create(ctx context.Context, spec VMSpec) (VM, error)
	// List gives the machines carrying tag.
	List(ctx context.Context, tag string) ([]VM, error)
	Delete(ctx context.Context, id string) error
}

func newProvider(pc ProviderConfig) (Provider, error) {
	switch pc.Kind {
	case "hetzner":
		return newHetzner(pc), nil
	case "timeweb":
		return newTimeweb(pc), nil
	case "openstack":
		return newOpenStack(pc), nil
	case "script":
		return &scriptProvider{cmd: pc.Command}, nil
	}
	return nil, fmt.Errorf("no provider kind %q", pc.Kind)
}

// vmToken is a machine's one-time registration credential as the store keeps it (under its hash).
type vmToken struct {
	Name     string `json:"name"`
	Region   string `json:"region"`
	Provider string `json:"provider"`
	VMID     string `json:"vm_id"`
	IP       string `json:"ip"`
	Created  string `json:"created"`
}

func vmTokenKey(token string) string {
	sum := sha256.Sum256([]byte(token))
	return "vmtoken:" + hex.EncodeToString(sum[:])
}

// provisioner runs the regions' scaling.
type provisioner struct {
	s     *server
	cfg   ProvisionConfig
	plane string
	provs map[string]Provider
	now   func() time.Time
	kickC chan struct{}

	// started is when the plane began: a machine made before it may simply not have registered again yet.
	started time.Time

	mu        sync.Mutex
	vms       map[string][]VM      // per region, from the last list
	recent    map[string]VM        // machines made and not yet listed back, by name (a provider that loses the tag)
	idleSince map[string]time.Time // host name -> when it was last seen with no game
	// draining: host name -> when (wall clock) it was marked as being removed; it is deleted on a later tick, once a
	// fresh read of the host still shows no game.
	draining map[string]time.Time
	tokens   map[string]string // VM name -> its token key (to drop with the machine)
	lastErr  map[string]string // per region
	restored bool              // recent and tokens were read back from the store after a start
}

func newProvisioner(s *server, cfg ProvisionConfig, plane string) (*provisioner, error) {
	pv := &provisioner{s: s, cfg: cfg, plane: plane, provs: map[string]Provider{}, now: time.Now, started: time.Now(),
		kickC: make(chan struct{}, 1), vms: map[string][]VM{}, recent: map[string]VM{}, idleSince: map[string]time.Time{},
		draining: map[string]time.Time{}, tokens: map[string]string{}, lastErr: map[string]string{}}
	for _, pc := range cfg.Providers {
		p, err := newProvider(pc)
		if err != nil {
			return nil, err
		}
		pv.provs[pc.Name] = p
	}
	return pv, nil
}

// tag marks the plane's machines of one region.
func (pv *provisioner) tag(region string) string {
	return "scfa-plane=" + pv.plane + ",region=" + region
}

func (pv *provisioner) kick() {
	select {
	case pv.kickC <- struct{}{}:
	default:
	}
}

func (pv *provisioner) run(ctx context.Context) {
	for {
		pv.tickAll(ctx)
		select {
		case <-ctx.Done():
			return
		case <-pv.kickC:
		case <-time.After(time.Duration(pv.cfg.IntervalSeconds * float64(time.Second))):
		}
	}
}

func (pv *provisioner) tickAll(ctx context.Context) {
	for _, r := range pv.cfg.Regions {
		err := pv.tick(ctx, r)
		pv.mu.Lock()
		if err != nil {
			if pv.lastErr[r.Region] != err.Error() {
				log.Printf("provision %s: %v", r.Region, err)
			}
			pv.lastErr[r.Region] = err.Error()
		} else {
			delete(pv.lastErr, r.Region)
		}
		pv.mu.Unlock()
	}
}

// regionHost is a registered host of the region as the provisioner sees it.
type regionHost struct {
	name      string
	made      bool // one of the plane's machines
	reachable bool
	games     int // pool games + queued + running lobbies
	free      int // games its pool can start now
	version   int // its game version; 0: it doesn't say
}

func (pv *provisioner) regionHosts(region string) []regionHost {
	out := []regionHost{}
	for _, p := range pv.s.reg.all() {
		h, _ := p.state()
		if h.Region != region {
			continue
		}
		rh := regionHost{name: h.Name, made: strings.HasPrefix(h.Name, pv.cfg.Prefix) && p.h.cfg.Operator == provisionedOperator,
			reachable: h.Reachable, games: h.PoolGames + h.PoolQueued + h.Lobbies, version: h.GameVersion}
		if h.PlayerHosting && pv.s.takesGames(h.Name) {
			rh.free = max(h.PoolMaxGames-h.PoolGames-h.PoolQueued, 0)
		}
		out = append(out, rh)
	}
	return out
}

// demandRooms is the rooms the master reserved on this plane in the region that a host with the game version can take;
// 0 on either side: any.
func (pv *provisioner) demandRooms(region string, version int) int {
	if pv.s.master == nil {
		return 0
	}
	rooms := 0
	for _, d := range pv.s.master.Demand() {
		if d.Region == region && (version == 0 || d.GameVersion == 0 || d.GameVersion == version) {
			rooms += d.Rooms
		}
	}
	return rooms
}

// restore reads the machines this plane made back from their stored tokens after a start, so a machine its provider
// no longer lists by tag is still counted, and deleted by its id if it never registers.
func (pv *provisioner) restore(ctx context.Context) error {
	keys, err := pv.s.store.Keys(ctx, "vmtoken:")
	if err != nil {
		return err
	}
	pv.mu.Lock()
	defer pv.mu.Unlock()
	for _, k := range keys {
		v, ok, err := pv.s.store.Get(ctx, k)
		if err != nil {
			return err
		}
		var t vmToken
		if !ok || json.Unmarshal([]byte(v), &t) != nil || t.VMID == "" {
			continue
		}
		if _, known := pv.provs[t.Provider]; !known {
			continue
		}
		created, _ := time.Parse(time.RFC3339, t.Created)
		pv.tokens[t.Name] = k
		if _, had := pv.recent[t.Name]; !had {
			pv.recent[t.Name] = VM{ID: t.VMID, Name: t.Name, IP: t.IP, Created: created}
		}
	}
	pv.restored = true
	return nil
}

// tick brings one region to what it needs now.
func (pv *provisioner) tick(ctx context.Context, r RegionProvision) error {
	pv.mu.Lock()
	restored := pv.restored
	pv.mu.Unlock()
	if !restored {
		if err := pv.restore(ctx); err != nil {
			return fmt.Errorf("read the made machines back: %w", err)
		}
	}
	prov := pv.provs[r.Provider]
	vms, err := prov.List(ctx, pv.tag(r.Region))
	if err != nil {
		return fmt.Errorf("list: %w", err)
	}
	now := pv.now()
	registerWindow := time.Duration(r.RegisterMinutes * float64(time.Minute))
	pv.mu.Lock()
	// A machine made here and not listed back still counts (and still costs): a provider that drops the tag would
	// otherwise make machines up to max_hosts on every tick.
	listed := map[string]bool{}
	for _, vm := range vms {
		listed[vm.Name] = true
		delete(pv.recent, vm.Name)
	}
	for name, vm := range pv.recent {
		if strings.HasPrefix(name, pv.cfg.Prefix+r.Region+"-") && !listed[name] {
			vms = append(vms, vm)
		}
	}
	pv.vms[r.Region] = vms
	pv.mu.Unlock()
	hosts := pv.regionHosts(r.Region)
	byName := map[string]regionHost{}
	for _, h := range hosts {
		byName[h.name] = h
	}
	// After a restart the registrations are gone until each host's next heartbeat: no machine is taken for
	// unregistered before the plane has been up a whole register window.
	settled := now.Sub(pv.started) > registerWindow

	// Machines that never registered go: a boot that failed would cost money forever.
	pending := 0
	live := []VM{}
	for _, vm := range vms {
		h, registered := byName[vm.Name]
		switch {
		case registered && h.reachable:
			live = append(live, vm)
		case settled && now.Sub(vm.Created) > registerWindow && !registered:
			log.Printf("provision %s: %s didn't register in %.0f min, removing it", r.Region, vm.Name, r.RegisterMinutes)
			if err := pv.remove(ctx, prov, vm); err != nil {
				return err
			}
		default:
			pending++
			live = append(live, vm)
		}
	}

	// Capacity: what ready hosts can start now (any host of the region) and what the pending machines will add.
	free, idleMade, idleOld := 0, []string{}, []regionHost{}
	since := map[string]time.Time{}
	pv.mu.Lock()
	for _, h := range hosts {
		if !h.reachable {
			continue
		}
		if _, ok := pv.draining[h.name]; ok && h.games > 0 {
			delete(pv.draining, h.name) // it got a game after all: it stays
		}
		// A host whose game version isn't the image's takes none of the rooms a new machine is made for.
		old := r.GameVersion != 0 && h.version != 0 && h.version != r.GameVersion
		if _, ok := pv.draining[h.name]; !ok && !old {
			free += h.free
		}
		if !h.made {
			continue
		}
		if h.games == 0 {
			if _, ok := pv.idleSince[h.name]; !ok {
				pv.idleSince[h.name] = now
			}
			if old {
				idleOld = append(idleOld, h)
			} else {
				idleMade = append(idleMade, h.name)
			}
			since[h.name] = pv.idleSince[h.name]
		} else {
			delete(pv.idleSince, h.name)
		}
	}
	pv.mu.Unlock()
	need := pv.demandRooms(r.Region, r.GameVersion)
	short := need - free - pending*r.GamesPerHost
	want := 0
	if short > 0 {
		want = (short + r.GamesPerHost - 1) / r.GamesPerHost
	}
	if spare := r.WarmSpare - len(idleMade) - pending; spare > want {
		want = spare
	}
	full := want > r.MaxHosts-len(live)
	want = min(want, r.MaxHosts-len(live))
	if pv.s.master != nil && !pv.s.master.mayGrow() {
		want = 0 // a suspended or banned operator's plane makes no machine (removal still runs)
	}
	for i := 0; i < want; i++ {
		if err := pv.create(ctx, prov, r); err != nil {
			return err
		}
	}
	idle := func(name string) bool {
		return now.Sub(since[name]) >= time.Duration(r.IdleMinutes*float64(time.Minute))
	}
	// An idle machine with older game data goes also while rooms wait, since it takes none of them, and at once when it
	// holds a place that a new machine needs. It stays while a room of its own version is reserved here.
	for _, h := range idleOld {
		if pv.demandRooms(r.Region, h.version) > 0 {
			pv.undrain([]string{h.name})
		} else if full || idle(h.name) {
			if err := pv.takeOut(ctx, prov, r, h.name, live, now.Sub(since[h.name])); err != nil {
				return err
			}
		}
	}
	if want > 0 || short > 0 {
		pv.undrain(idleMade) // short again: whatever was being removed stays
		return nil
	}

	// Idle made hosts beyond the warm spare go, the longest idle first, when nothing waits.
	sort.Slice(idleMade, func(i, j int) bool { return since[idleMade[i]].Before(since[idleMade[j]]) })
	extra := len(idleMade) + pending - r.WarmSpare
	for _, name := range idleMade {
		if extra <= 0 {
			break
		}
		if !idle(name) {
			continue
		}
		extra--
		if err := pv.takeOut(ctx, prov, r, name, live, now.Sub(since[name])); err != nil {
			return err
		}
	}
	return nil
}

// takeOut removes an idle machine in two steps. The host is first marked as being removed (no new game goes to it), and
// its machine is deleted on a later tick, once a fresh read of it still shows no game: a game placed from a poll older
// than the mark shows up by then.
func (pv *provisioner) takeOut(ctx context.Context, prov Provider, r RegionProvision, name string, live []VM, idle time.Duration) error {
	settle := 3 * pv.s.cfg.Load().pollInterval()
	pv.mu.Lock()
	marked, isDraining := pv.draining[name]
	if !isDraining {
		pv.draining[name] = time.Now()
	}
	pv.mu.Unlock()
	if !isDraining {
		log.Printf("provision %s: %s idle for %s, taking it out of placement", r.Region, name, idle.Round(time.Second))
		return nil
	}
	if time.Since(marked) < settle {
		return nil
	}
	if busy, err := pv.hostBusy(ctx, name); err != nil || busy {
		pv.mu.Lock()
		delete(pv.draining, name)
		delete(pv.idleSince, name)
		pv.mu.Unlock()
		if err != nil {
			log.Printf("provision %s: %s not removed, its state can't be read: %v", r.Region, name, err)
		}
		return nil
	}
	for _, vm := range live {
		if vm.Name == name {
			log.Printf("provision %s: removing %s", r.Region, name)
			if err := pv.remove(ctx, prov, vm); err != nil {
				return err
			}
		}
	}
	return nil
}

// undrain puts hosts that are being removed back into placement.
func (pv *provisioner) undrain(names []string) {
	pv.mu.Lock()
	defer pv.mu.Unlock()
	for _, name := range names {
		delete(pv.draining, name)
	}
}

// hostBusy reads the host now (not from the last poll): any pool game, queued request or running lobby.
func (pv *provisioner) hostBusy(ctx context.Context, name string) (bool, error) {
	p := pv.s.reg.get(name)
	if p == nil {
		return false, errors.New("not followed")
	}
	var pool struct {
		Usage struct {
			Games  int `json:"games"`
			Queued int `json:"queued"`
		} `json:"usage"`
	}
	if err := p.h.getJSON(ctx, "/api/v1/pool", &pool); err != nil {
		return false, err
	}
	var host struct {
		Host struct {
			Lobbies int `json:"lobbies"`
		} `json:"host"`
	}
	if err := p.h.getJSON(ctx, "/api/v1/host", &host); err != nil {
		return false, err
	}
	return pool.Usage.Games+pool.Usage.Queued+host.Host.Lobbies > 0, nil
}

// userData is what a region's first-boot template is given: the machine's name, region, registration token, where
// it registers, and how many games its pool takes (the region's games_per_host, which the provisioner counts on).
func userData(name string, r RegionProvision, token, control string) map[string]any {
	return map[string]any{"Name": name, "Region": r.Region, "Token": token, "Control": control, "Games": r.GamesPerHost}
}

func randomHexN(n int) string {
	b := make([]byte, n)
	_, _ = rand.Read(b)
	return hex.EncodeToString(b)
}

// create makes one machine with its own registration token.
func (pv *provisioner) create(ctx context.Context, prov Provider, r RegionProvision) error {
	name := pv.cfg.Prefix + r.Region + "-" + randomHexN(3)
	if len(name) > 32 {
		name = name[:25] + "-" + randomHexN(3)
	}
	token := randomHexN(24)
	var ud bytes.Buffer
	if err := r.userData.Execute(&ud, userData(name, r, token, pv.cfg.ControlURL)); err != nil {
		return fmt.Errorf("user data: %w", err)
	}
	rec := vmToken{Name: name, Region: r.Region, Provider: r.Provider, Created: pv.now().UTC().Format(time.RFC3339)}
	b, _ := json.Marshal(rec)
	if err := pv.s.store.Set(ctx, vmTokenKey(token), string(b), 0); err != nil {
		return fmt.Errorf("store: %w", err)
	}
	vm, err := prov.Create(ctx, VMSpec{Name: name, Region: r, UserData: ud.String(), Tag: pv.tag(r.Region)})
	if err != nil {
		_ = pv.s.store.Del(ctx, vmTokenKey(token))
		return fmt.Errorf("create %s: %w", name, err)
	}
	rec.VMID, rec.IP = vm.ID, vm.IP
	b, _ = json.Marshal(rec)
	_ = pv.s.store.Set(ctx, vmTokenKey(token), string(b), 0)
	pv.mu.Lock()
	pv.tokens[name] = vmTokenKey(token)
	pv.vms[r.Region] = append(pv.vms[r.Region], vm)
	pv.recent[name] = VM{ID: vm.ID, Name: name, IP: vm.IP, Status: vm.Status, Created: pv.now()}
	pv.mu.Unlock()
	pv.s.stats.count("machines_made")
	log.Printf("provision %s: made %s (%s, id %s)", r.Region, name, r.ServerType, vm.ID)
	return nil
}

// remove deletes a machine, its token and its registration.
func (pv *provisioner) remove(ctx context.Context, prov Provider, vm VM) error {
	if err := prov.Delete(ctx, vm.ID); err != nil {
		return fmt.Errorf("delete %s: %w", vm.Name, err)
	}
	pv.mu.Lock()
	key := pv.tokens[vm.Name]
	delete(pv.tokens, vm.Name)
	delete(pv.idleSince, vm.Name)
	delete(pv.draining, vm.Name)
	delete(pv.recent, vm.Name)
	pv.mu.Unlock()
	if key == "" {
		key = pv.findTokenKey(ctx, vm.Name)
	}
	if key != "" {
		_ = pv.s.store.Del(ctx, key)
	}
	pv.s.regs.mu.Lock()
	_, had := pv.s.regs.hosts[vm.Name]
	delete(pv.s.regs.hosts, vm.Name)
	pv.s.regs.mu.Unlock()
	if had {
		pv.s.applyHosts()
	}
	pv.s.stats.count("machines_removed")
	return nil
}

// findTokenKey finds a machine's token by its name (after a restart the plane's memory is empty).
func (pv *provisioner) findTokenKey(ctx context.Context, name string) string {
	keys, err := pv.s.store.Keys(ctx, "vmtoken:")
	if err != nil {
		return ""
	}
	for _, k := range keys {
		v, ok, _ := pv.s.store.Get(ctx, k)
		var t vmToken
		if ok && json.Unmarshal([]byte(v), &t) == nil && t.Name == name {
			return k
		}
	}
	return ""
}

// listedIP is a machine's address as its provider's last list gave it ("" when unknown).
func (pv *provisioner) listedIP(region, name string) string {
	pv.mu.Lock()
	defer pv.mu.Unlock()
	for _, vm := range pv.vms[region] {
		if vm.Name == name {
			return vm.IP
		}
	}
	return ""
}

// pendingByRegion counts the machines listed that haven't registered yet.
func (pv *provisioner) pendingByRegion() map[string]int {
	reg := map[string]bool{}
	for _, p := range pv.s.reg.all() {
		if h, _ := p.state(); h.Reachable {
			reg[h.Name] = true
		}
	}
	pv.mu.Lock()
	defer pv.mu.Unlock()
	out := map[string]int{}
	for region, vms := range pv.vms {
		for _, vm := range vms {
			if !reg[vm.Name] {
				out[region]++
			}
		}
	}
	return out
}

func (pv *provisioner) isDraining(name string) bool {
	pv.mu.Lock()
	defer pv.mu.Unlock()
	_, ok := pv.draining[name]
	return ok
}

// view is the provisioner as the overview shows it.
func (pv *provisioner) view() []map[string]any {
	pending := pv.pendingByRegion()
	pv.mu.Lock()
	defer pv.mu.Unlock()
	out := []map[string]any{}
	for _, r := range pv.cfg.Regions {
		names := []string{}
		for _, vm := range pv.vms[r.Region] {
			names = append(names, vm.Name)
		}
		out = append(out, map[string]any{"region": r.Region, "provider": r.Provider, "machines": names,
			"pending": pending[r.Region], "max_hosts": r.MaxHosts, "warm_spare": r.WarmSpare, "error": pv.lastErr[r.Region]})
	}
	return out
}

// provisionedOperator is the operator name hosts registered with a machine token get.
const provisionedOperator = "provisioned"

// vmTokenHost finds the machine a registration token was made for.
func (s *server) vmTokenHost(ctx context.Context, token string) (*vmToken, error) {
	if s.prov == nil || len(token) < 16 {
		return nil, nil
	}
	v, ok, err := s.store.Get(ctx, vmTokenKey(token))
	if err != nil || !ok {
		return nil, err
	}
	var t vmToken
	if err := json.Unmarshal([]byte(v), &t); err != nil {
		return nil, errors.New("a damaged machine token")
	}
	return &t, nil
}

// draining: a host the provisioner is taking away gets no new game.
func (s *server) draining(name string) bool {
	return s.prov != nil && s.prov.isDraining(name)
}
