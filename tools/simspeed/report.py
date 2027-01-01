"""report.py: checks the sim-speed model of issue #779 on replay series and writes a report.

usage: report.py --out <dir> <results dir or series file>...

Reads every *.json.gz series file below the given paths (scfa_replays shard --perf --load-trace writes them
to <results>/series), or a local run's <base>.tt / <base>.lt / <base>.log triple (headless --tick-times,
--load-trace and SCFA_LUAGC_TIMING=1) given as <base>.lt.

Per replay, on the runner that played it (sections 4-5 of the issue): mean dispatch time against
E[R] + f E[G], the p99 dispatch time against the mix of regular and collection dispatches, dispatch minus beat time, the advertised speed under the
engine's 24-sample median rule, and the game time per real time at +0 under the pacing rules with net_Lag 500.

Across CPUs (section 7.3), for replays played on two or more CPU models: per game minute, the ratio of the median
regular dispatch times; the model assumes the ratio depends on the unit count only. The report fits that ratio per
unit bin over all replays of a CPU pair and gives how far each replay's minutes sit from it.

Writes <out>/simspeed.md and <out>/simspeed.json.
"""
import argparse
import glob
import json
import math
import os
import statistics as st
import sys

import probe
import simspeed as m

MINUTE = 600  # beats in one game minute


def local_series(base):
    """A Series from a local run: <base>.tt, <base>.lt and <base>.log."""
    data = {"id": os.path.basename(base), "cpu": "local", "beat_us": [], "collections": [], "dispatch": [],
            "load": [], "gc": []}
    with open(base + ".tt") as f:
        data["beat_us"] = [float(x) for x in f if x.strip()]
    with open(base + ".lt") as f:
        for line in f:
            p = line.split()
            if p and p[0] == "L":
                data["load"].append([int(v) for v in p[1:]])
            elif p and p[0] == "C":
                data["collections"].append([int(v) for v in p[1:]])
            elif p and p[0] == "D":
                data["dispatch"].append([int(p[1]), int(p[2]), float(p[3])] + ([int(p[4]), int(p[5])] if len(p) > 5 else []))
    import re
    gc_re = re.compile(r"\[LUAGC-T\] n=\d+ nblocks=(\d+) mark=([\d.]+) sweep=([\d.]+) final=([\d.]+) ")
    if os.path.isfile(base + ".log"):
        with open(base + ".log", encoding="latin1", errors="replace") as f:
            for line in f:
                g = gc_re.search(line)
                if g:
                    data["gc"].append([int(g.group(1))] + [float(v) for v in g.groups()[1:]])
    return m.Series(data)


def collect(paths):
    series = []
    for p in paths:
        if p.endswith(".lt"):
            series.append(local_series(p[:-3]))
        elif p.endswith(".json.gz"):
            series.append(m.Series.read(p))
        else:
            for f in sorted(glob.glob(os.path.join(p, "**", "*.json.gz"), recursive=True)):
                series.append(m.Series.read(f))
    return series


def distinct(series):
    """One series per replay and CPU model: with perf_base_run both runs may play a replay on the same
    model, and the summary would count that replay twice."""
    seen, out = set(), []
    for s in series:
        if (s.id, s.cpu) not in seen:
            seen.add((s.id, s.cpu))
            out.append(s)
    return out


def per_replay(s):
    """Section 4-5 checks on one replay; None when it has no dispatch records."""
    dispatch = s.dispatch_ms()
    if len(dispatch) < 2 * MINUTE:
        return None
    regular = s.regular_dispatch_ms()
    collections = s.collection_ms()
    share = (len(dispatch) - len(regular)) / len(dispatch)
    measured_mean = sum(dispatch) / len(dispatch)
    predicted_mean = m.mean_beat(sum(regular) / len(regular), st.mean(collections) if collections else 0.0, share)
    measured_p99 = m.quantile(dispatch, 0.99)
    predicted_p99 = m.mixture_p99_direct(regular, s.collection_dispatch_ms(), share)
    beats = s.beat_ms
    by_index = dict(s.dispatch)
    overhead = [by_index[i] - beats[i] for i in range(len(beats)) if i in by_index]
    speeds = m.advertised_speeds(dispatch)
    units = [row[3] for row in s.load]
    heap = [row[5] for row in s.load]
    return {
        "id": s.id, "cpu": s.cpu, "players": s.players, "map": s.map, "m28": s.m28, "game": s.game, "mass": s.mass,
        "beats": len(dispatch), "units_peak": max(units) if units else None,
        "heap_peak_mb": round(max(heap) / 1024.0, 1) if heap else None,
        "collection_share": share, "mean_ms": measured_mean, "mean_err": predicted_mean / measured_mean - 1.0,
        "p99_ms": measured_p99, "p99_err": predicted_p99 / measured_p99 - 1.0,
        "overhead_p50_ms": m.quantile(overhead, 0.5) if overhead else None,
        "min_speed": min(speeds), "below_zero_share": sum(1 for v in speeds if v < 0) / len(speeds),
        "throughput_0": m.throughput(dispatch, 0),
    }


def minutes(s):
    """Per game minute: (median regular dispatch, median units)."""
    regular_by_index = {i: d for i, d in s.dispatch if i not in s.collection_index}
    units = s.units_by_index()
    out = []
    last = max(regular_by_index) if regular_by_index else 0
    for start in range(0, last + 1, MINUTE):
        ds = [regular_by_index[i] for i in range(start, start + MINUTE) if i in regular_by_index]
        us = [units[i] for i in range(start, min(start + MINUTE, len(units)))]
        if len(ds) >= MINUTE // 2 and us:
            out.append((st.median(ds), st.median(us)))
    return out


def unit_bin(units):
    return int(math.floor(math.log2(max(1.0, units))))


def cross_cpu(series):
    """Section 7.3 on every pair of CPU models that played the same replays."""
    by_id = {}
    for s in series:
        if s.cpu:
            by_id.setdefault(s.id, {}).setdefault(s.cpu, s)
    pairs = {}
    for replay_id, by_cpu in by_id.items():
        cpus = sorted(by_cpu)
        for a in range(len(cpus)):
            for b in range(a + 1, len(cpus)):
                ma, mb = minutes(by_cpu[cpus[a]]), minutes(by_cpu[cpus[b]])
                rows = [(math.log(x[0] / y[0]), x[1]) for x, y in zip(ma, mb) if x[0] > 0 and y[0] > 0]
                if rows:
                    pairs.setdefault((cpus[a], cpus[b]), []).append((replay_id, rows))
    out = []
    for (cpu_a, cpu_b), replays in sorted(pairs.items()):
        bins = {}
        for _, rows in replays:
            for log_ratio, units in rows:
                bins.setdefault(unit_bin(units), []).append(log_ratio)
        model = {k: st.median(v) for k, v in bins.items()}
        minute_res, replay_res = [], []
        for _, rows in replays:
            res = [lr - model[unit_bin(u)] for lr, u in rows]
            minute_res.extend(abs(r) for r in res)
            replay_res.append(abs(st.mean(res)))
        all_ratios = [lr for _, rows in replays for lr, _ in rows]
        out.append({
            "cpu_a": cpu_a, "cpu_b": cpu_b, "replays": len(replays), "minutes": len(minute_res),
            "games_ratio_p50": math.exp(st.median(all_ratios)),
            "games_ratio_p10": math.exp(m.quantile(all_ratios, 0.1)),
            "games_ratio_p90": math.exp(m.quantile(all_ratios, 0.9)),
            "ratio_by_units": {str(2 ** k): round(math.exp(v), 4) for k, v in sorted(model.items())},
            "minute_residual_p50": math.expm1(m.quantile(minute_res, 0.5)) if minute_res else None,
            "minute_residual_p90": math.expm1(m.quantile(minute_res, 0.9)) if minute_res else None,
            "replay_residual_p50": math.expm1(m.quantile(replay_res, 0.5)) if replay_res else None,
            "replay_residual_p90": math.expm1(m.quantile(replay_res, 0.9)) if replay_res else None,
        })
    return out


def probe_curves(paths):
    """The probe runs `shard --load-trace` plays before its replays (<results>/probe/<n>.lt and .log, cpu.txt):
    one merged curve per CPU model."""
    runs = {}
    for p in paths:
        if not os.path.isdir(p):
            continue
        for cpu_file in sorted(glob.glob(os.path.join(p, "**", "probe", "cpu.txt"), recursive=True)):
            with open(cpu_file, encoding="utf-8") as f:
                cpu = f.read().strip()
            for lt in sorted(glob.glob(os.path.join(os.path.dirname(cpu_file), "*.lt"))):
                dispatch, load, gc, steps = probe.read_run(lt[:-3])
                curve = probe.build_curve(dispatch, load, gc, steps, cpu) if steps else None
                if curve and all(s["mean_ms"] is not None for s in curve["steps"]):
                    runs.setdefault(cpu, []).append(curve)
    return {cpu: probe.merge_curves(curves) for cpu, curves in runs.items()}


def probe_ratio(a, b, units=None):
    """D_a / D_b of two probe curves: at one step's units (6.4 stores the 5,000-unit step), or with units None the
    geometric mean over every step."""
    pairs = list(zip(a["steps"], b["steps"]))
    if not pairs:
        return None
    if units is not None:  # the step nearest: a step logs the units it spawned, a few short of its target at times
        pairs = [min(pairs, key=lambda p: abs(p[0]["logged_units"] - units))]
    pairs = [(x["mean_ms"], y["mean_ms"]) for x, y in pairs]
    return math.exp(st.mean(math.log(x / y) for x, y in pairs))


def pct(v):
    return "-" if v is None else "%+.1f %%" % (100.0 * v)


def cpu_counts(series):
    """Series per CPU model, and how many carry none: an empty section 7.3 then says why."""
    counts = {}
    for s in series:
        counts[s.cpu or None] = counts.get(s.cpu or None, 0) + 1
    return counts


def write(out_dir, rows, cross, cpus=None, probes=None):
    probes = probes or {}
    for c in cross:
        a, b = probes.get(c["cpu_a"]), probes.get(c["cpu_b"])
        if a and b:
            c["probe_ratio_5000"] = probe_ratio(a, b, 5000)
            c["probe_ratio_steps"] = probe_ratio(a, b)
    os.makedirs(out_dir, exist_ok=True)
    with open(os.path.join(out_dir, "simspeed.json"), "w", encoding="utf-8") as f:
        json.dump({"replays": rows, "cross_cpu": cross,
                   "probe": {cpu: {"runs": c["runs"] if "runs" in c else 1,
                                   "step_mean_ms": [s["mean_ms"] for s in c["steps"]],
                                   "step_units": [s["logged_units"] for s in c["steps"]]}
                             for cpu, c in probes.items()}}, f, indent=1)
    lines = ["# Sim-speed model check (issue #779)", ""]
    if rows:
        def summary(key):
            a = sorted(abs(r[key]) for r in rows)
            return "median %s, 90th percentile %s, largest %s" % (
                pct(m.quantile(a, 0.5)), pct(m.quantile(a, 0.9)), pct(a[-1]))
        lines += ["%d replays. Mean dispatch from E[R] + f E[G]: %s. p99 dispatch from the mix of regular and collection dispatches: %s." % (
            len(rows), summary("mean_err"), summary("p99_err")), ""]
        lines += ["| replay | CPU | players | map | cap | mass | beats | units peak | heap MB | f | mean ms | mean err | "
                  "p99 ms | p99 err | dispatch - beat ms | min speed | below 0 | game time per real time at +0 |",
                  "|" + "---|" * 18]
        for r in rows:
            lines.append("| %s | %s | %s | %s | %s | %s | %d | %s | %s | %.2f %% | %.2f | %s | %.1f | %s | %s | %d | %.1f %% | %.3f |" % (
                r["id"], (r["cpu"] or "-")[:28], r["players"], r["map"], (r["game"] or {}).get("unit_cap"), r["mass"],
                r["beats"], r["units_peak"], r["heap_peak_mb"], 100 * r["collection_share"], r["mean_ms"],
                pct(r["mean_err"]), r["p99_ms"], pct(r["p99_err"]),
                "-" if r["overhead_p50_ms"] is None else "%.3f" % r["overhead_p50_ms"], r["min_speed"],
                100 * r["below_zero_share"], r["throughput_0"]))
    lines += ["", "## Across CPUs (section 7.3)", ""]
    if not cross:
        lines.append("No replay was played on two CPU models.")
        if cpus:
            lines.append("Series by CPU: " + ", ".join("%s (%d)" % (c or "no CPU recorded", n)
                                                       for c, n in sorted(cpus.items(), key=lambda i: -i[1])) + ".")
    for c in cross:
        lines += ["**%s** against **%s**: %d replays, %d game minutes." % (c["cpu_a"], c["cpu_b"], c["replays"], c["minutes"]),
                  "",
                  "- Ratio of median regular dispatch by units (bin lower bound): %s" % ", ".join(
                      "%s: %.3f" % (k, v) for k, v in c["ratio_by_units"].items()),
                  "- A minute's distance from the ratio of its unit bin: median %s, 90th percentile %s" % (
                      pct(c["minute_residual_p50"]), pct(c["minute_residual_p90"])),
                  "- A replay's mean distance: median %s, 90th percentile %s" % (
                      pct(c["replay_residual_p50"]), pct(c["replay_residual_p90"])),
                  "- Games' ratio of regular dispatch, all minutes: median %.3f (10th to 90th percentile %.3f to %.3f)" % (
                      c["games_ratio_p50"], c["games_ratio_p10"], c["games_ratio_p90"])]
        if "probe_ratio_5000" in c:
            lines.append("- Probe's ratio (section 9.3): %s at 5,000 units, %s over all steps" % (
                "-" if c["probe_ratio_5000"] is None else "%.3f" % c["probe_ratio_5000"],
                "-" if c["probe_ratio_steps"] is None else "%.3f" % c["probe_ratio_steps"]))
        lines.append("")
    if probes:
        lines += ["## Probe per CPU (section 9.3)", "", "| CPU | runs | " + " | ".join(
            "%d units ms" % s["logged_units"] for s in next(iter(probes.values()))["steps"]) + " |",
                  "|" + "---|" * (2 + len(next(iter(probes.values()))["steps"]))]
        for cpu, c in sorted(probes.items()):
            lines.append("| %s | %d | %s |" % (cpu[:40], c.get("runs", 1), " | ".join(
                "%.2f" % s["mean_ms"] for s in c["steps"])))
        lines.append("")
    with open(os.path.join(out_dir, "simspeed.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--out", required=True)
    parser.add_argument("paths", nargs="+")
    args = parser.parse_args()
    series = collect(args.paths)
    rows = [r for r in (per_replay(s) for s in distinct(series)) if r]
    text = write(args.out, rows, cross_cpu(series), cpu_counts(series), probe_curves(args.paths))
    print(text)
    return 0 if rows else 1


if __name__ == "__main__":
    sys.exit(main())
