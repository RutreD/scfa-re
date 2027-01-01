// The master server's control panel (master.html): what the control service (tools/cmd/control-service) holds now,
// read from its GET /api/v1/overview every few seconds. The servers it follows (configured and self-registered), their
// running lobbies, the games players host on their own PCs, counts since the service started and the last day's
// totals. Read only. The page is served next to the game host dashboard; its web server sends the overview request
// on with the service's read-only monitor token (docs/servers/CONTROL_SERVICE.md, "Control panel"), so the page holds no token.

import "./style.css";
import "./app.css";
import { LineChart, seriesColor, sparkline } from "./chart.ts";
import { byId, h, icon, isNumber, type Child } from "./dom.ts";

const STORE_THEME = "scfa-dashboard.theme";
const POLL_MS = 5000;
/**
 * Where the overview is read: the panel's own proxy unless a dev build names another.
 */
const OVERVIEW_URL = (import.meta.env.VITE_MASTER_OVERVIEW_URL ?? "").trim() || "/master-api/overview";

// ---------------------------------------------------------------- the document

interface HostLobby {
  id: string;
  name: string;
  state: string;
  phase: string;
  beat: number;
  kind: string;
  origin: string;
  map: unknown;
  players: number;
  ais: number;
  connected: number;
  observers: number;
  created: string;
  started_at: string;
  stale: boolean;
}

interface Host {
  name: string;
  region: string;
  reachable: boolean;
  error?: string;
  machine?: string;
  cpu_model?: string;
  cpus: number;
  load: number;
  memory_total_mb: number;
  memory_available_mb: number;
  lobbies: number;
  player_hosting: boolean;
  pool_queued: number;
  pool_games: number;
  pool_max_games: number;
  operator?: string;
  checked: string;
  kind: "configured" | "registered";
  url: string;
  seen_seconds?: number;
  lobby_list: HostLobby[];
  players: number;
  connected: number;
  ais: number;
  stale: boolean;
}

interface PlayerGame {
  id: string;
  name: string;
  map: string;
  address: string;
  region?: string;
  version?: string;
  players: number;
  max_players: number;
  password: boolean;
  open_seats: number;
  state: string;
  host_uid: number;
  host_name: string;
  created: string;
  claimed: number;
  age_seconds: number;
  seen_seconds: number;
}

interface Point {
  t: string;
  hosts: number;
  hosts_reachable: number;
  server_lobbies: number;
  server_players: number;
  server_connected: number;
  player_games: number;
  player_players: number;
}

interface Demand {
  region: string;
  rooms: number;
  seats: number;
}

interface MasterLinkState {
  url: string;
  name: string;
  status: string;
  level: string;
  error: string;
  demand: Demand[] | null;
}

interface ProvisionRegion {
  region: string;
  provider: string;
  machines: string[] | null;
  pending: number;
  max_hosts: number;
  warm_spare: number;
  error: string;
}

interface Overview {
  now: string;
  started: string;
  uptime_seconds: number;
  public_url: string;
  heartbeat_seconds: number;
  player_games_on: boolean;
  history_every_seconds: number;
  totals: Record<string, number>;
  counts: Record<string, number>;
  peaks: Record<string, number>;
  hosts: Host[];
  player_games: PlayerGame[];
  history: Point[];
  master?: MasterLinkState;
  provision?: ProvisionRegion[];
}

// ---------------------------------------------------------------- small parts

function duration(seconds: number): string {
  if (!isNumber(seconds) || seconds < 0) return "–";
  if (seconds < 60) return `${Math.round(seconds)} s`;
  if (seconds < 3600) return `${Math.floor(seconds / 60)} min`;
  if (seconds < 86400) return `${Math.floor(seconds / 3600)} h ${Math.floor((seconds % 3600) / 60)} min`;
  return `${Math.floor(seconds / 86400)} d ${Math.floor((seconds % 86400) / 3600)} h`;
}

function since(iso: string, now: number): string {
  const t = Date.parse(iso);
  return Number.isNaN(t) ? "–" : `${duration((now - t) / 1000)} ago`;
}

function mapName(map: unknown): string {
  if (typeof map === "string") return map;
  if (map !== null && typeof map === "object") {
    const m = map as { name?: unknown; id?: unknown };
    if (typeof m.name === "string" && m.name !== "") return m.name;
    if (typeof m.id === "string") return m.id;
  }
  return "–";
}

function chip(text: string, tone: string): HTMLElement {
  return h("span", { class: `chip tiny tone-${tone}` }, text);
}

function kpi(label: string, value: Child, sub: Child, spark: SVGElement | null, tone = ""): HTMLElement {
  return h("div", { class: `kpi${tone === "" ? "" : ` tone-${tone}`}` }, h("span", { class: "kpi-label" }, label), h("span", { class: "kpi-value" }, value), h("span", { class: "kpi-sub" }, sub), spark);
}

function card(title: string, meta: Child, ...body: Child[]): HTMLElement {
  return h("section", { class: "card" }, h("div", { class: "card-head" }, h("h2", {}, title), meta === null || meta === "" ? null : h("span", { class: "card-meta" }, meta)), ...body);
}

function table(head: string[], rows: HTMLTableRowElement[], empty: string): HTMLElement {
  if (rows.length === 0) return h("p", { class: "empty" }, empty);
  return h("div", { class: "table-scroll" }, h("table", { class: "grid-table" }, h("thead", {}, h("tr", {}, ...head.map((cell) => h("th", {}, cell)))), h("tbody", {}, ...rows)));
}

function row(...cells: Child[]): HTMLTableRowElement {
  return h("tr", {}, ...cells.map((cell) => h("td", {}, cell)));
}

function dim(text: string): HTMLElement {
  return h("span", { class: "dim" }, text);
}

function lines(...parts: Child[]): HTMLElement {
  return h("div", { class: "master-cell" }, ...parts);
}

// ---------------------------------------------------------------- theme (shared with the dashboard)

type Theme = "auto" | "light" | "dark";
const THEME_NEXT: Record<Theme, Theme> = { auto: "light", light: "dark", dark: "auto" };
const themeButton = byId<HTMLButtonElement>("theme");

function readTheme(): string {
  try {
    return localStorage.getItem(STORE_THEME) ?? "";
  } catch {
    return "";
  }
}

function applyTheme(theme: Theme): void {
  if (theme === "auto") delete document.documentElement.dataset.theme;
  else document.documentElement.dataset.theme = theme;
  themeButton.replaceChildren(icon(theme === "auto" ? "auto" : theme === "light" ? "sun" : "moon"));
  themeButton.dataset.theme = theme;
  themeButton.title = `Theme: ${theme === "auto" ? "automatic" : theme}`;
  themeButton.setAttribute("aria-label", themeButton.title);
}
{
  const stored = readTheme();
  applyTheme(stored === "light" || stored === "dark" ? stored : "auto");
}
themeButton.addEventListener("click", () => {
  const next = THEME_NEXT[(themeButton.dataset.theme as Theme | undefined) ?? "auto"];
  applyTheme(next);
  try {
    localStorage.setItem(STORE_THEME, next);
  } catch {
    // private window or blocked storage
  }
});

// ---------------------------------------------------------------- the page

const main = byId<HTMLElement>("main");
const masterLine = byId<HTMLElement>("master-line");
const statePill = byId<HTMLElement>("state-pill");
const stateText = byId<HTMLElement>("state-text");

const kpis = h("div", { class: "kpis" });
const serverChart = new LineChart({ label: "Servers, their lobbies and players over the last day", format: (v) => String(Math.round(v)) });
const playerChart = new LineChart({ label: "Games players host and their players over the last day", format: (v) => String(Math.round(v)) });
const hostsBox = h("div", {});
const lobbiesBox = h("div", {});
const gamesBox = h("div", {});
const countsBox = h("div", {});
const planeBox = h("div", {});
const planeMeta = h("span", {});
const hostsMeta = h("span", {});
const lobbiesMeta = h("span", {});
const gamesMeta = h("span", {});
const countsMeta = h("span", {});

main.append(
  h("div", { class: "master-stack" },
    kpis,
    h("div", { class: "grid-halves" }, card("Servers", "last day, sampled every 30 s", serverChart.root), card("Games on players' PCs", "last day, sampled every 30 s", playerChart.root)),
    card("Master server and machines", planeMeta, planeBox),
    card("Servers", hostsMeta, hostsBox),
    card("Lobbies on the servers", lobbiesMeta, lobbiesBox),
    card("Games on players' PCs", gamesMeta, gamesBox),
    card("Since the service started", countsMeta, countsBox),
  ),
);

function setState(tone: "ok" | "bad" | "idle", text: string): void {
  statePill.className = `pill pill-${tone}`;
  stateText.textContent = text;
}

function render(o: Overview): void {
  const now = Date.parse(o.now) || Date.now();
  const t = o.totals;
  const hist = o.history ?? [];
  masterLine.textContent = `${o.public_url || "control service"} · up ${duration(o.uptime_seconds)}`;
  const series = (key: keyof Point): number[] => hist.map((p) => p[key] as number);

  kpis.replaceChildren(
    kpi("Servers", `${t.hosts_reachable} / ${t.hosts}`, t.hosts_reachable === t.hosts ? `${t.hosts_registered} registered themselves` : `${t.hosts - t.hosts_reachable} not answering`, sparkline(series("hosts_reachable"), seriesColor(0)), t.hosts_reachable < t.hosts ? "bad" : ""),
    kpi("Server lobbies", String(t.server_lobbies), `${t.server_games} in game · ${t.pool_queued} queued`, sparkline(series("server_lobbies"), seriesColor(1))),
    kpi("Players on servers", String(t.server_connected), `connected of ${t.server_players} seats · peak ${o.peaks.server_players ?? 0}`, sparkline(series("server_connected"), seriesColor(2))),
    kpi("Games on players' PCs", String(t.player_games), o.player_games_on ? `${t.player_games_playing} playing · peak ${o.peaks.player_games ?? 0}` : "off on this service", sparkline(series("player_games"), seriesColor(3))),
    kpi("Players in those", String(t.player_players), `${t.player_open_seats} seats open`, sparkline(series("player_players"), seriesColor(4))),
    kpi("CPUs", String(t.cpus), `${t.pool_games} player-requested games running`, null),
  );

  const times = hist.map((p) => Date.parse(p.t) / 1000);
  serverChart.update({ t: times, series: [
    { name: "servers answering", values: series("hosts_reachable"), color: seriesColor(0) },
    { name: "lobbies", values: series("server_lobbies"), color: seriesColor(1) },
    { name: "players connected", values: series("server_connected"), color: seriesColor(2) },
  ] });
  playerChart.update({ t: times, series: [
    { name: "games", values: series("player_games"), color: seriesColor(3) },
    { name: "players", values: series("player_players"), color: seriesColor(4) },
  ] });

  hostsMeta.textContent = `${o.hosts.length} followed · registered servers renew every ${o.heartbeat_seconds} s`;
  hostsBox.replaceChildren(table(
    ["Server", "State", "Machine", "Lobbies", "Players", "Player requests", "Address"],
    o.hosts.map((host) => row(
      lines(h("strong", {}, host.name), " ", host.region ? chip(host.region, "neutral") : null, h("br"), dim(host.kind === "registered" ? `registered by ${host.operator ?? "?"} · heartbeat ${duration(host.seen_seconds ?? -1)} ago` : "configured")),
      lines(host.reachable ? chip(host.stale ? "answering (stale lobbies)" : "answering", "ok") : chip("not answering", "bad"), host.error ? h("br") : null, host.error ? dim(host.error) : null, h("br"), dim(`checked ${since(host.checked, now)}`)),
      lines(host.machine ?? "–", h("br"), dim(host.cpus > 0 ? `${host.cpus} CPUs · ${Math.round(host.load)}% busy · ${(host.memory_available_mb / 1024).toFixed(1)} of ${(host.memory_total_mb / 1024).toFixed(1)} GB free` : "–")),
      String(host.lobby_list.length),
      lines(`${host.connected} / ${host.players}`, host.ais > 0 ? dim(` + ${host.ais} AI`) : null),
      host.player_hosting ? `${host.pool_games} / ${host.pool_max_games}${host.pool_queued > 0 ? ` · ${host.pool_queued} queued` : ""}` : dim("off"),
      dim(host.url),
    )),
    "No server is followed: none is configured and none registered itself.",
  ));

  const link = o.master;
  const regions = o.provision ?? [];
  planeMeta.textContent = link ? `under ${link.url} as ${link.name}` : "no master server: this plane works on its own";
  const demandOf = (region: string): Demand | undefined => (link?.demand ?? []).find((d) => d.region === region);
  planeBox.replaceChildren(
    link
      ? h("p", {}, chip(link.status || "not heard yet", link.status === "active" ? "ok" : link.status ? "bad" : "neutral"), " ",
        link.level ? chip(`level ${link.level}`, "neutral") : null, link.error ? h("br") : null, link.error ? dim(link.error) : null)
      : "",
    table(
      ["Region", "Provider", "Machines", "Booting", "Rooms waiting", "Limits"],
      regions.map((r) => row(
        h("strong", {}, r.region),
        r.provider,
        lines(String((r.machines ?? []).length), (r.machines ?? []).length > 0 ? h("br") : null, dim((r.machines ?? []).join(", "))),
        String(r.pending),
        String(demandOf(r.region)?.rooms ?? 0),
        lines(`at most ${r.max_hosts}`, h("br"), dim(`${r.warm_spare} kept ready`), r.error ? h("br") : null, r.error ? chip(r.error, "bad") : null),
      )),
      "This plane makes no machines (no provision regions configured).",
    ),
  );

  const lobbies = o.hosts.flatMap((host) => host.lobby_list.map((lobby) => ({ host, lobby })));
  lobbiesMeta.textContent = `${lobbies.length} running`;
  lobbiesBox.replaceChildren(table(
    ["Lobby", "Server", "State", "Map", "Players", "Started"],
    lobbies.map(({ host, lobby }) => row(
      lines(h("strong", {}, lobby.name || lobby.id), h("br"), dim(`${lobby.kind || "lobby"} · ${lobby.origin}`)),
      host.name,
      lines(chip(lobby.state, lobby.state === "game" ? "ok" : "neutral"), lobby.stale ? chip("stale", "warn") : null, lobby.beat > 0 ? dim(` beat ${lobby.beat}`) : null),
      mapName(lobby.map),
      lines(`${lobby.connected} / ${lobby.players}`, lobby.ais > 0 ? dim(` + ${lobby.ais} AI`) : null, lobby.observers > 0 ? dim(` + ${lobby.observers} watching`) : null),
      dim(lobby.started_at ? since(lobby.started_at, now) : `made ${since(lobby.created, now)}`),
    )),
    "No lobby runs on the servers.",
  ));

  gamesMeta.textContent = o.player_games_on ? `${o.player_games.length} listed · dropped after 3 missed heartbeats` : "off on this service";
  gamesBox.replaceChildren(table(
    ["Game", "Host player", "State", "Map", "Players", "Seats", "Address", "Listed"],
    o.player_games.map((game) => row(
      lines(h("strong", {}, game.name), game.password ? chip("code", "neutral") : null, h("br"), dim(`${game.region ? `${game.region} · ` : ""}${game.version ? `version ${game.version}` : ""}`)),
      `${game.host_name} (${game.host_uid})`,
      chip(game.state, game.state === "playing" ? "ok" : "neutral"),
      game.map,
      `${game.players} / ${game.max_players}`,
      lines(`${game.open_seats} open`, h("br"), dim(`${game.claimed} claimed`)),
      dim(game.address),
      lines(`${duration(game.age_seconds)} ago`, h("br"), dim(`heartbeat ${duration(game.seen_seconds)} ago`)),
    )),
    "No player hosts a game on their own PC now.",
  ));

  const labels: [string, string][] = [
    ["hosts_registered", "servers registered"], ["hosts_left", "servers left"], ["hosts_expired", "servers dropped (no heartbeat)"],
    ["games_listed", "games listed by players"], ["games_ended", "games taken off by their host"], ["games_expired", "games dropped (no heartbeat)"],
    ["seats_claimed", "seats claimed"], ["claims_refused", "claims refused (code or full)"],
    ["machines_made", "machines made"], ["machines_removed", "machines removed"],
  ];
  countsMeta.textContent = `started ${new Date(o.started).toLocaleString()}`;
  countsBox.replaceChildren(h("dl", { class: "master-counts" }, ...labels.map(([key, label]) => h("div", {}, h("dt", {}, label), h("dd", {}, String(o.counts[key] ?? 0))))));
}

let failures = 0;
async function poll(): Promise<void> {
  try {
    const response = await fetch(OVERVIEW_URL, { cache: "no-store" });
    if (!response.ok) throw new Error(`${response.status} ${response.statusText}`);
    const doc = (await response.json()) as Overview;
    render(doc);
    failures = 0;
    setState("ok", "Live");
  } catch (err) {
    failures++;
    setState("bad", failures > 1 ? "Unreachable" : "Retrying…");
    if (failures === 1) masterLine.textContent = `control service: ${err instanceof Error ? err.message : String(err)}`;
  } finally {
    setTimeout(() => void poll(), POLL_MS);
  }
}

void poll();
