#!/usr/bin/env python3
"""Charts and tables of docs/measurements/NETWORK_MEASUREMENTS.md: the four ways to connect on the bench, next to the model.

    fourway.py --model <scfa_netmodel check output>... --runs <bench.jsonl>... --images <folder> --tables <file.md>

The model files come from `scfa_netmodel check` (tools/netmodel) over the bench sets of tools/netbench/run.py; the runs
are the same JSON lines, read again for the timelines. Each setup keeps its colour in every chart.
"""

from __future__ import annotations

import argparse
import json
import math
import statistics
from collections import defaultdict
from pathlib import Path

import report
import svgchart

S = svgchart.SERIES
SETUPS = [
    ("retail", "FAF retail", S[2]),
    ("tuned", "Our engine + FAF's ICE adapter", S[6]),
    ("channel", "Native ICE", S[1]),
    ("server", "Client-server", S[0]),
    ("server-late", "Client-server, late game", "#9cc3ee"),
]
NAME = {k: n for k, n, _ in SETUPS}
COLOR = {k: c for k, _, c in SETUPS}
LOCKSTEP = ["retail", "tuned", "channel"]
PROFILES = ["lan", "good", "typical", "wifi", "bad", "worst"]
PROFILE_TEXT = {
    "lan": "LAN (1 ms)",
    "good": "good (20 ms, 0.1 % loss)",
    "typical": "typical (40 ms, 0.5 % loss)",
    "wifi": "Wi-Fi (30 ms ±25, 2 % loss in runs of 3)",
    "bad": "bad (80 ms ±30, 3 % loss in runs of 2)",
    "worst": "worst (150 ms ±50, 5 % loss)",
}
CLICK_EXTRA_MS = 50.0  # lockstep: an order waits for its beat to leave, U(0, 100): 50 ms on average
QS = [i / 100 for i in range(1, 100)] + [0.995, 0.999]


def load_cells(paths: list[Path]) -> dict:
    cells = {}
    for p in paths:
        for c in json.loads(p.read_text(encoding="utf-8"))["cells"]:
            cells[(c["profile"], c["config"])] = c
    return cells


def load_runs(paths: list[Path]) -> dict:
    runs = defaultdict(list)
    for p in paths:
        for line in p.read_text(encoding="utf-8").splitlines():
            if line.strip():
                r = json.loads(line)
                runs[(r["profile"], r["config"])].append(r)
    return runs


def num(x):
    return x if isinstance(x, (int, float)) and not (isinstance(x, float) and math.isnan(x)) else None


def clean(points):
    """The points whose both values are numbers."""
    return [(x, y) for x, y in points if num(x) is not None and num(y) is not None]


def fmt(x, digits=0):
    if x is None:
        return "-"
    return f"{x:,.{digits}f}"


# --- Charts ----------------------------------------------------------------------------------------------------


def click_vs_frozen(cells, profile, out: Path) -> str | None:
    series, colors, dashed = [], [], []
    for k in LOCKSTEP:
        c = cells.get((profile, k))
        if not c:
            continue
        rows = [r for r in c["by_lag"] if r["lag"] <= 1000]
        series.append((NAME[k], clean([(r["lag"] + CLICK_EXTRA_MS, r["measured"]) for r in rows])))
        colors.append(COLOR[k])
        series.append((NAME[k] + " (model)", clean([(r["lag"] + CLICK_EXTRA_MS, r["model"]) for r in rows])))
        colors.append(COLOR[k])
        dashed.append(len(series) - 1)
    for k in ("server", "server-late"):
        c = cells.get((profile, k))
        if not c:
            continue
        m, p = c["measured"], c["model"]
        series.append((NAME[k], clean([(m["order_p50"], m["stall_per_min"])])))
        colors.append(COLOR[k])
        series.append((NAME[k] + " (model)", clean([(p["order_p50"], p["stall_per_min"])])))
        colors.append(COLOR[k])
        dashed.append(len(series) - 1)
    keep = [i for i, (_, pts) in enumerate(series) if pts]
    series, colors = [series[i] for i in keep], [colors[i] for i in keep]
    dashed = [keep.index(i) for i in dashed if i in keep]
    if not series:
        return None
    name = f"click_vs_frozen_{profile}.svg"
    svgchart.line_chart(out / name, f"Delay after a click against time frozen: {PROFILE_TEXT[profile]}", series,
                        xlabel="delay after a click, median (ms): order delay + 50 for lockstep",
                        ylabel="time frozen (ms a minute)", subtitle="solid: bench; dashed and hollow: the model; "
                        "lockstep along its order delay, client-server at its defaults", ymax=600, xmax=1050, xmin=0,
                        refs=(("0.1 % of play", 60.0),), dashed=tuple(dashed), colors=colors, height=380)
    return name


def needed_chart(cells, out: Path) -> str:
    series = []
    for k in LOCKSTEP + ["server", "server-late"]:
        vals = []
        for prof in PROFILES:
            c = cells.get((prof, k))
            if not c:
                vals.append(None)
            elif k.startswith("server"):
                m = c["measured"]
                vals.append(m["order_p50"] if (num(m["stall_per_min"]) or 0) <= 60 else None)
            else:
                lag = c["measured"]["lag_needed"]
                vals.append(lag + CLICK_EXTRA_MS if lag is not None else None)
        series.append((NAME[k], vals))
    name = "needed_delay.svg"
    svgchart.bar_chart(out / name, "Delay after a click with the game frozen under 0.1 % of play", PROFILES, series,
                       ylabel="ms, median", colors=[COLOR[k] for k in LOCKSTEP + ["server", "server-late"]],
                       subtitle="lockstep: the shortest order delay that keeps it, + 50; client-server: its median at "
                       "its defaults; no bar: never under 0.1 % up to 1,500 ms", height=360, labels=False)
    return name


def scatter(cells, metric, out: Path, name, title, unit, band) -> tuple[str, list]:
    pts = defaultdict(list)
    for (prof, cfg), c in cells.items():
        base = cfg.split("@")[0]
        if base not in NAME or prof in ("order-burst", "slow-uplink", "outage"):
            continue
        p, m = metric(c)
        if num(p) is not None and num(m) is not None:
            pts[base].append((p, m))
    series = [(NAME[k], pts[k]) for k, _, _ in SETUPS if pts[k]]
    colors = [COLOR[k] for k, _, _ in SETUPS if pts[k]]
    svgchart.scatter_chart(out / name, f"Model against bench: {title}", series, xlabel=f"model ({unit})",
                           ylabel=f"bench ({unit})", colors=colors, band=band,
                           subtitle=f"every bench cell (networks, grid, settings); dashed: ±{int(band * 100)} %")
    return name, [x for k in pts for x in pts[k]]


FROZEN_FLOOR = 30.0  # ms a minute: below this a 3-minute bench cell holds one short freeze or none


def frozen_pairs(cells) -> dict:
    """(model, bench) frozen ms a minute per setup: lockstep at order delays 200 and 300 ms, client-server as shown;
    cells where either side reaches FROZEN_FLOOR, outside the one-off event networks."""
    pts = defaultdict(list)
    for (prof, cfg), c in cells.items():
        base = cfg.split("@")[0]
        if base not in NAME or prof in ("order-burst", "slow-uplink", "outage"):
            continue
        if c["kind"] == "lockstep":
            pairs = [(b.get("model"), b.get("measured")) for b in c.get("by_lag", []) if b.get("lag") in (200.0, 300.0)]
        else:
            pairs = [(c["model"].get("stall_per_min"), c["measured"].get("stall_per_min"))]
        for p, m in pairs:
            if num(p) is not None and num(m) is not None and max(p, m) >= FROZEN_FLOOR:
                pts[base].append((p, m))
    return pts


def frozen_scatter(cells, out: Path) -> str:
    pts = frozen_pairs(cells)
    series = [(NAME[k], pts[k]) for k, _, _ in SETUPS if pts[k]]
    colors = [COLOR[k] for k, _, _ in SETUPS if pts[k]]
    name = "model_frozen.svg"
    svgchart.scatter_chart(out / name, "Model against bench: time frozen (ms a minute)", series,
                           xlabel="model (ms a minute)", ylabel="bench (ms a minute)", colors=colors, band=2.0,
                           log_floor=10.0, subtitle=f"lockstep at order delays 200 and 300 ms, client-server as shown; "
                           f"cells where either side reaches {FROZEN_FLOOR:g}; dashed: 2 times either way")
    return name


def frozen_summary(cells) -> str:
    pts = frozen_pairs(cells)
    rows = ["| Setup | Cells | Median model / bench | Within 2 times |", "|---|---|---|---|"]
    for k, n, _ in SETUPS:
        r = [(p + 1.0) / (m + 1.0) for p, m in pts[k]]
        if r:
            w = sum(1 for x in r if 0.5 <= x <= 2.0)
            rows.append(f"| {n} | {len(r)} | {statistics.median(r):.2f} | {w} ({100 * w / len(r):.0f} %) |")
    return "\n".join(rows)


# Each swept setting's default (the engine's console variables; the bench's server options), drawn from the setup's own
# cell so a sweep's line runs through it.
SWEEP_DEFAULTS = {
    "net_SendDelay": 25, "net_MinResendDelay": 100, "net_ResendDelayBias": 25, "net_AckDelay": 25,
    "net_FastResendPings": 1.15, "net_FastAckDelay": 5, "net_GameChannelRepeats": 5, "net_GameChannelRepeatMs": 30,
    "net_ClientInterpTicks": 1, "net_ClientInterpAdaptive": 1, "net_ClientExtrapolateBeats": 2, "net_ClientInterp": 1,
    "cc": 0, "ackdelay": 10, "minrto": 50, "view": 1000,
}


def sweep_chart(cells, base, var, out: Path) -> str | None:
    values = sorted({float(cfg.split("=", 1)[1]) for (_, cfg) in cells if cfg.startswith(f"{base}@{var}=")})
    if not values:
        return None
    default = SWEEP_DEFAULTS.get(var)
    if default is not None:
        values = sorted(set(values) | {float(default)})
    profs = ["typical", "wifi", "bad", "worst"]
    series, colors, dashed = [], [], []
    server = base.startswith("server")
    for i, prof in enumerate(profs):
        meas, model = [], []
        for v in values:
            c = (cells.get((prof, f"{base}@{var}={v:g}"))
                 or cells.get((prof, f"{base}@{var}={int(v)}" if v == int(v) else ""))
                 or cells.get((prof, f"{base}@{var}={v}")))
            if default is not None and v == float(default):
                c = cells.get((prof, base))
            if not c:
                continue
            if server:
                mv, pv = c["measured"]["order_p50"], c["model"]["order_p50"]
            else:
                mv = c["measured"]["lag_needed"]
                pv = c["model"]["lag_needed"]
                mv = mv + CLICK_EXTRA_MS if mv is not None else None
                pv = pv + CLICK_EXTRA_MS if pv is not None else None
            if mv is not None:
                meas.append((v, mv))
            if pv is not None:
                model.append((v, pv))
        if meas:
            series.append((prof, meas))
            colors.append(S[i])
        if model:
            series.append((prof + " (model)", model))
            colors.append(S[i])
            dashed.append(len(series) - 1)
    if not series:
        return None
    name = f"sweep_{base}_{var}.svg"
    what = "delay after a click, median" if server else "delay after a click needed (order delay + 50)"
    svgchart.line_chart(out / name, f"{NAME[base]}: {var}", series, xlabel=var, ylabel=f"{what} (ms)",
                        subtitle="solid: bench; dashed: the model; one line per network", dashed=tuple(dashed),
                        colors=colors, markers=tuple(range(len(series))))
    return name


def timeline(runs, profile, out: Path) -> str | None:
    series, colors = [], []
    for k in ["retail", "tuned", "channel", "server"]:
        rs = [r for r in runs.get((profile, k), []) if r.get("seed") == 1]
        if not rs:
            continue
        r = rs[0]
        per_s = defaultdict(float)
        if k == "server":
            shown = [t for t in r["shown"] if t >= 0]
            for a, b in zip(shown, shown[1:]):
                gap = (b - a) - 100.0 - 200.0  # what two made-up beats don't cover
                if gap > 25.0:
                    per_s[int(a // 1000)] += gap
        else:
            _, _, stalls = report.pace(report.slowest_per_beat(r), 500.0)
            for i, s in enumerate(stalls):
                per_s[int(i * 100 // 1000)] += s
        n = int(r["seconds"])
        series.append((NAME[k], [(float(s), per_s.get(s, 0.0)) for s in range(n)]))
        colors.append(COLOR[k])
    if not series:
        return None
    name = f"timeline_{profile}.svg"
    what = {"order-burst": "a 44,891-byte order at 20 s", "slow-uplink": "the same order on a 256 kbit/s uplink",
            "outage": "3 s with no connection at 30 s"}[profile]
    svgchart.line_chart(out / name, f"Time frozen each second: {what}", series, xlabel="seconds",
                        ylabel="ms frozen in that second", subtitle="lockstep at the shipped 500 ms order delay; "
                        "client-server at its defaults; one run each", colors=colors)
    return name


def outage_catchup(runs, out: Path) -> str | None:
    """Client-server: each order's delay after a click through the outage run, and the model's catch-up line."""
    series, colors, dashed = [], [], []
    for k in ("server", "server-late"):
        rs = [r for r in runs.get(("outage", k), []) if r.get("seed") == 1]
        if not rs:
            continue
        r = rs[0]
        pts = sorted((g / 1000.0, o) for g, o in zip(r["orderGiven"], r["orderToScreen"]) if o >= 0)
        series.append((NAME[k], pts))
        colors.append(COLOR[k])
    if not series:
        return None
    # Before the outage: the run's own median. An order given during it waits for the line (33 - t s) and then for the
    # display, 3 s behind; after the outage the display gains at most 150 ms a second.
    base = statistics.median(o for t, o in series[0][1] if t < 30.0)

    def extra(t):
        if t < 30.0:
            return 0.0
        if t < 33.0:
            return (33.0 - t) * 1000.0 + 3000.0
        return max(0.0, 3000.0 - 150.0 * (t - 33.0))

    model = [(t / 10.0, base + extra(t / 10.0)) for t in range(0, 600)]
    series.append(("Client-server (model)", model))
    colors.append(COLOR["server"])
    dashed.append(len(series) - 1)
    name = "outage_catchup.svg"
    svgchart.line_chart(out / name, "Client-server: delay after a click through a 3 s outage at 30 s", series,
                        xlabel="seconds", ylabel="delay after a click (ms)", dashed=tuple(dashed), colors=colors,
                        subtitle="each order of one run; the display then runs up to 15 % faster until it has caught up",
                        refs=(("lockstep at the shipped 500 ms order delay", 550.0),))
    return name


def delivery_cdf(cells, profile, out: Path) -> str | None:
    series, colors, dashed = [], [], []
    for k in LOCKSTEP:
        c = cells.get((profile, k))
        if not c:
            continue
        series.append((NAME[k], [(x, q * 100) for x, q in zip(c["measured"]["q"], QS) if x is not None]))
        colors.append(COLOR[k])
        series.append((NAME[k] + " (model)", [(x, q * 100) for x, q in zip(c["model"]["q"], QS) if x is not None]))
        colors.append(COLOR[k])
        dashed.append(len(series) - 1)
    for k in ("server", "server-late"):
        c = cells.get((profile, k))
        if not c:
            continue
        series.append((NAME[k] + ": order on screen", [(x, q * 100) for x, q in zip(c["measured"]["q"], QS) if x is not None]))
        colors.append(COLOR[k])
        series.append((NAME[k] + " (model)", [(x, q * 100) for x, q in zip(c["model"]["q"], QS) if x is not None]))
        colors.append(COLOR[k])
        dashed.append(len(series) - 1)
    if not series:
        return None
    name = f"delivery_{profile}.svg"
    svgchart.line_chart(out / name, f"How long messages take: {PROFILE_TEXT[profile]}", series,
                        xlabel="ms", ylabel="share delivered by then (%)", ymin=90, ymax=100, xmax=800, xmin=0,
                        subtitle="lockstep: a beat from one player to another; client-server: an order from the click "
                        "to the screen; solid: bench, dashed: the model", dashed=tuple(dashed), colors=colors,
                        height=380)
    return name


def bytes_chart(cells, out: Path) -> str:
    cats = PROFILES
    series = []
    for k in LOCKSTEP:
        series.append((NAME[k] + ": sent (and received)",
                       [3 * c["measured"]["bytes_per_s"] / 1000 if (c := cells.get((p, k))) else None for p in cats]))
    for k in ("server", "server-late"):
        series.append((NAME[k] + ": received",
                       [c["measured"]["down_kbs"] if (c := cells.get((p, k))) else None for p in cats]))
    series.append(("Client-server: sent", [c["measured"]["up_kbs"] if (c := cells.get((p, "server"))) else None for p in cats]))
    colors = [COLOR[k] for k in LOCKSTEP] + [COLOR["server"], COLOR["server-late"], S[3]]
    name = "bytes.svg"
    svgchart.bar_chart(out / name, "What one player sends and receives in a 4-player game", cats, series,
                       ylabel="KB/s on the wire", colors=colors, labels=False, height=360,
                       subtitle="lockstep: three links' worth (each player sends every beat to the other three); "
                       "client-server: one link to the server")
    return name


# --- Tables ----------------------------------------------------------------------------------------------------


def m_p(c, key, digits=0, add=0.0):
    p, m = c["model"].get(key), c["measured"].get(key)
    p = p + add if num(p) is not None else p
    m = m + add if num(m) is not None else m
    return f"{fmt(num(p), digits)} / {fmt(num(m), digits)}"


def tables(cells, long_cells) -> str:
    out = []
    out.append("| Network | Setup | Delivery median, model / bench (ms) | 99 % | Order delay needed | Frozen at 500 ms (ms a minute) | Datagrams a second per link |")
    out.append("|---|---|---|---|---|---|---|")
    for prof in PROFILES:
        for k in LOCKSTEP:
            c = cells.get((prof, k))
            if not c:
                continue
            out.append(f"| {prof} | {NAME[k]} | {m_p(c, 'p50')} | {m_p(c, 'p99')} | {m_p(c, 'lag_needed')} | "
                       f"{m_p(c, 'stall500', 1)} | {m_p(c, 'datagrams_per_s', 1)} |")
    out.append("")
    out.append("| Network | Setup | Delay after a click, median, model / bench (ms) | 99 % | Display depth (beats) | Frozen, with made-up beats (ms a minute) | Received (KB/s) |")
    out.append("|---|---|---|---|---|---|---|")
    for prof in PROFILES:
        for k in ("server", "server-late"):
            c = cells.get((prof, k))
            if not c:
                continue
            out.append(f"| {prof} | {NAME[k]} | {m_p(c, 'order_p50')} | {m_p(c, 'order_p99')} | "
                       f"{fmt(c['model']['depth'], 1)} / {fmt(c['measured']['mean_target'], 1)} | "
                       f"{m_p(c, 'stall_per_min', 1)} | {m_p(c, 'down_kbs', 1)} |")
    if long_cells:
        out.append("")
        out.append("| Network (10-minute runs) | Setup | Order delay needed, model / bench | Frozen at 500 ms, model / bench |")
        out.append("|---|---|---|---|")
        for (prof, k), c in sorted(long_cells.items()):
            if k in LOCKSTEP:
                out.append(f"| {prof} | {NAME[k]} | {m_p(c, 'lag_needed')} | {m_p(c, 'stall500', 1)} |")
    return "\n".join(out) + "\n"


def error_summary(pairs, name) -> str:
    errs = [abs(p - m) for p, m in pairs]
    rel = [abs(p - m) / m for p, m in pairs if m > 0]
    within = sum(1 for p, m in pairs if abs(p - m) <= max(25.0, 0.1 * m)) / len(pairs) if pairs else float("nan")
    return (f"| {name} | {len(pairs)} | {statistics.median(errs):.1f} | {100 * statistics.median(rel):.1f} % | "
            f"{100 * within:.0f} % |")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--model", nargs="+", type=Path, required=True)
    ap.add_argument("--long", nargs="*", type=Path, default=[])
    ap.add_argument("--runs", nargs="+", type=Path, required=True)
    ap.add_argument("--images", type=Path, required=True)
    ap.add_argument("--tables", type=Path, required=True)
    a = ap.parse_args()
    cells = load_cells(a.model)
    long_cells = load_cells(a.long) if a.long else {}
    runs = load_runs(a.runs)
    a.images.mkdir(parents=True, exist_ok=True)
    made = []
    for prof in ("typical", "wifi", "bad", "worst"):
        made.append(click_vs_frozen(cells, prof, a.images))
    made.append(needed_chart(cells, a.images))
    for prof in ("typical", "bad", "worst"):
        made.append(delivery_cdf(cells, prof, a.images))
    for prof in ("order-burst", "slow-uplink", "outage"):
        made.append(timeline(runs, prof, a.images))
    made.append(bytes_chart(cells, a.images))
    made.append(outage_catchup(runs, a.images))
    summary = ["| Quantity | Cells | Median error (ms) | Median error (%) | Within 25 ms or 10 % |", "|---|---|---|---|---|"]
    lock = lambda key: lambda c: (c["model"].get(key), c["measured"].get(key)) if c["kind"] == "lockstep" else (None, None)
    serv = lambda key: lambda c: (c["model"].get(key), c["measured"].get(key)) if c["kind"] == "server" else (None, None)
    for metric, fname, title, unit, band in (
        (lambda c: lock("p50")(c) if c["kind"] == "lockstep" else serv("order_p50")(c), "model_p50.svg", "medians (beat delivery; an order to the screen for client-server)", "ms", 0.1),
        (lambda c: lock("p99")(c) if c["kind"] == "lockstep" else serv("order_p99")(c), "model_p99.svg", "99th percentiles (the same)", "ms", 0.1),
        (lock("lag_needed"), "model_lag_needed.svg", "order delay needed for under 0.1 % frozen", "ms", 0.25),
        (lambda c: lock("datagrams_per_s")(c) if c["kind"] == "lockstep" else serv("down_kbs")(c), "model_traffic.svg", "traffic (datagrams a second per link; KB/s received for client-server)", "per s", 0.1),
    ):
        name, pairs = scatter(cells, metric, a.images, fname, title, unit, band)
        made.append(name)
        summary.append(error_summary(pairs, title.split(":")[0]))
    made.append(frozen_scatter(cells, a.images))
    for base, var, _ in __import__("run").SWEEPS:
        made.append(sweep_chart(cells, base, var, a.images))
    text = tables(cells, long_cells) + "\n" + "\n".join(summary) + "\n\n" + frozen_summary(cells) + "\n"
    a.tables.write_text(text, encoding="utf-8")
    print("\n".join(m for m in made if m))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
