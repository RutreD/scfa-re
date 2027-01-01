"""probe.py: turns one probe run into a PC's curve (issue #779, section 6).

usage: probe.py <base> [--cpu NAME] [--out curve.json]

<base>.tt, <base>.lt and <base>.log are a headless run of the probe replay (`scfa_replays probe`) with --tick-times,
--load-trace and SCFA_LUAGC_TIMING=1. The map script logs 'PROBE STEP j units=n begin=t', 'PROBE GC j tick=t' and
'PROBE END j tick=t'. Per step the curve keeps the units (median of the trace's samples in the step), the regular
dispatch times (beats without a collection) and the step-halves check; over all steps, every collection with its heap
(the log's nblocks) and its time, and the least-squares line G_m(H) = c + k H (6.3).

The curve's file is the input predict.py takes for a PC.
"""
import argparse
import json
import re
import statistics as st
import sys

import simspeed as m

STEP_RE = re.compile(r"PROBE STEP (\d+) units=(\d+) begin=(\d+)")
END_RE = re.compile(r"PROBE END (\d+) tick=(\d+)")
GC_RE = re.compile(r"\[LUAGC-T\] n=\d+ nblocks=(\d+) mark=([\d.]+) sweep=([\d.]+) final=([\d.]+) ")
HALVES_LIMIT = 0.15  # 9.2: a step whose halves differ by more than this is repeated (steps of 2 ms or more)
# Per step, the mean of the second half's regular beats over the first half's on an undisturbed PC: the workload itself
# changes through a step, by up to 18 % after the baseline. The median of 60 runs on CI's 20 machines; the game's copy
# is in src/headless/SimProbeMeasure.cpp. probe.py --trend prints it from runs of the current workload.
HALVES_TREND = (1.470, 0.993, 1.176, 0.840, 1.093, 0.959)


def read_run(base):
    """The run's dispatches as (beat, ms, collections, first), load samples (beat, units, lua_kb), collection log
    entries (nblocks, ms) and probe steps {j: [begin, end, units]}."""
    dispatch, load = [], []
    with open(base + ".lt") as f:
        for line in f:
            p = line.split()
            if not p:
                continue
            if p[0] == "D" and len(p) > 5:
                dispatch.append((int(p[2]), float(p[3]) / 1000.0, int(p[4]), int(p[5])))
            elif p[0] == "L":
                load.append((int(p[2]), int(p[4]), int(p[6])))
    gc, steps = [], {}
    with open(base + ".log", encoding="latin1", errors="replace") as f:
        for line in f:
            g = GC_RE.search(line)
            if g:
                gc.append((int(g.group(1)), float(g.group(2)) + float(g.group(3)) + float(g.group(4))))
                continue
            s = STEP_RE.search(line)
            if s:
                steps[int(s.group(1))] = [int(s.group(3)), None, int(s.group(2))]
                continue
            e = END_RE.search(line)
            if e and int(e.group(1)) in steps:
                steps[int(e.group(1))][1] = int(e.group(2))
    return dispatch, load, gc, steps


def halves(values, trend=1.0):
    """Relative difference of the two halves' means, the second one's taken over trend first."""
    if len(values) < 4:
        return 0.0
    h = len(values) // 2
    a, b = st.mean(values[:h]), st.mean(values[h:]) / trend
    return abs(a - b) / max(1e-9, min(a, b))


def halves_trend(runs):
    """HALVES_TREND from curve dicts of undisturbed runs: per step the median of second half over first half."""

    def ratio(ms):
        return st.mean(ms[len(ms) // 2 :]) / st.mean(ms[: len(ms) // 2])

    return [st.median(ratio(s["regular_ms"]) for s in parts) for parts in zip(*[c["steps"] for c in runs])]


def build_curve(dispatch, load, gc, steps, cpu=None, workers=None, trim=2):
    """The curve file's dict. Regular beats are the dispatches in [begin + trim, end - trim] that ran no collection."""
    out_steps = []
    for j in sorted(steps):
        begin, end, logged_units = steps[j]
        if end is None:
            continue
        lo, hi = begin + trim, end - trim
        beats = [(beat, ms) for beat, ms, n, _ in dispatch if lo <= beat <= hi and n == 0]
        regular = [ms for _, ms in beats]
        units = [u for beat, u, _ in load if begin <= beat <= end]
        out_steps.append(
            {
                "step": j,
                "units": int(st.median(units)) if units else logged_units,
                "logged_units": logged_units,
                "begin": begin,
                "end": end,
                "regular_ms": [round(v, 4) for v in regular],
                "regular_beats": [b for b, _ in beats],
                "mean_ms": st.mean(regular) if regular else None,
                "median_ms": st.median(regular) if regular else None,
                "halves": halves(regular, HALVES_TREND[j] if 0 <= j < len(HALVES_TREND) else 1.0),
            }
        )
    collections = []
    for beat, ms, n, first in dispatch:
        if n <= 0:
            continue
        entries = gc[first:first + n]
        if len(entries) != n:
            continue
        collections.append({"beat": beat, "heap": max(h for h, _ in entries), "gc_ms": sum(t for _, t in entries),
                            "dispatch_ms": ms})
    c, k = m.fit_line([x["heap"] for x in collections], [x["gc_ms"] for x in collections])
    return {
        "format": 1,
        "cpu": cpu,
        "workers": workers,
        "steps": out_steps,
        "collections": collections,
        "gc_fit": {"c": c, "k": k},
        "repeat": [s["step"] for s in out_steps if s["halves"] > HALVES_LIMIT and (s["mean_ms"] or 0) >= 2.0],
    }


def interference(curve, reference, limit=HALVES_LIMIT):
    """9.2's step check against a reference run of the probe: the workload is the same on every PC, so the ratio of
    this run's beat to the reference's same beat stays level through a step unless something else took the core. The
    steps (of 2 ms or more) whose ratio differs between the two halves by more than limit."""
    out = []
    for step, ref in zip(curve["steps"], reference["steps"]):
        ref_ms = dict(zip(ref.get("regular_beats", []), ref["regular_ms"]))
        ratios = [ms / ref_ms[b] for b, ms in zip(step.get("regular_beats", []), step["regular_ms"])
                  if ref_ms.get(b, 0) > 0]
        if (step["mean_ms"] or 0) >= 2.0 and halves(ratios) > limit:
            out.append(step["step"])
    return out


def merge_curves(curves):
    """One curve from several runs of the probe on the same PC: each step's mean and median averaged over the runs,
    the collections of all runs pooled and G_m refitted."""
    out = dict(curves[0])
    steps = []
    for parts in zip(*[c["steps"] for c in curves]):
        means = [s["mean_ms"] for s in parts if s["mean_ms"] is not None]
        medians = [s["median_ms"] for s in parts if s["median_ms"] is not None]
        merged = dict(parts[0])
        merged["mean_ms"] = st.mean(means) if means else None
        merged["median_ms"] = st.mean(medians) if medians else None
        merged["runs_mean_ms"] = means
        steps.append(merged)
    out["steps"] = steps
    out["collections"] = [x for c in curves for x in c["collections"]]
    cc, kk = m.fit_line([x["heap"] for x in out["collections"]], [x["gc_ms"] for x in out["collections"]])
    out["gc_fit"] = {"c": cc, "k": kk}
    out["runs"] = len(curves)
    out["repeat"] = sorted({j for c in curves for j in c.get("repeat", [])})
    return out


class PcCurve:
    """A curve file as the model's functions: D_m(U) (simspeed.Curve over the step means) and G_m(H)."""

    def __init__(self, data):
        self.data = data
        steps = [s for s in data["steps"] if s["mean_ms"] is not None]
        base = steps[0]
        self.curve = m.Curve(base["units"], base["mean_ms"], [(s["units"], s["mean_ms"]) for s in steps[1:]])
        self.c = data["gc_fit"]["c"]
        self.k = data["gc_fit"]["k"]

    @classmethod
    def read(cls, path):
        with open(path) as f:
            return cls(json.load(f))

    def dispatch(self, units):
        return self.curve(units)

    def collection(self, heap):
        return max(0.0, self.c + self.k * heap)

    def raw_value(self):
        """U*: the units at which this PC's regular beat passes 100 ms on the probe (6.4)."""
        return self.curve.units_at(100.0)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("base", nargs="+", help="one or more runs of the probe on this PC; several are merged")
    p.add_argument("--cpu")
    p.add_argument("--workers", type=int)
    p.add_argument("--out")
    p.add_argument("--trend", action="store_true", help="print HALVES_TREND from the runs given")
    p.add_argument("--reference", help="a curve of the same probe on another run, for the interference check")
    args = p.parse_args()
    curves = []
    for base in args.base:
        dispatch, load, gc, steps = read_run(base)
        if not steps:
            print("probe.py: no PROBE STEP lines in %s.log" % base, file=sys.stderr)
            return 1
        curves.append(build_curve(dispatch, load, gc, steps, args.cpu, args.workers))
    if args.trend:
        print("HALVES_TREND = (%s)" % ", ".join("%.3f" % v for v in halves_trend(curves)))
    if args.reference:
        with open(args.reference) as f:
            reference = json.load(f)
        for c in curves:
            c["repeat"] = interference(c, reference)
    curve = merge_curves(curves) if len(curves) > 1 else curves[0]
    pc = PcCurve(curve)
    for s in curve["steps"]:
        print("step %d units %5d regular %3d beats mean %8.3f ms median %8.3f ms halves %5.1f %%" % (
            s["step"], s["units"], len(s["regular_ms"]), s["mean_ms"] or 0, s["median_ms"] or 0, 100 * s["halves"]))
    print("collections %d, G(H) = %.3f + %.6f H ms; U* = %s" % (
        len(curve["collections"]), pc.c, pc.k, pc.raw_value()))
    if args.reference:
        print("steps whose ratio to the reference differs between halves by more than 15 %%: %s" % curve["repeat"])
    elif curve["repeat"]:
        print("steps whose halves differ by more than 15 %% beyond the workload's own change: %s" % curve["repeat"])
    if args.out:
        with open(args.out, "w") as f:
            json.dump(curve, f)
    return 0


if __name__ == "__main__":
    sys.exit(main())
