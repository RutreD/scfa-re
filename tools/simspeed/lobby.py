"""lobby.py: the lobby's sim-speed prediction (issue #779, sections 2 and 7.2) and the reference file it reads.

usage: lobby.py mkref <results dir>... --out data/scfa/simspeed/reference.txt [--count N]
       lobby.py check <reference.txt> <curve.json>... [--players N] [--ai] [--size 1024]

A results dir is one Replay parity job's results (tools/replays with perf and load_trace): probe/<n>.lt
and .log, three runs of the probe on that job's runner, and series/<id>.json.gz, the replays it played, with
results.jsonl giving each one's verdict. mkref turns each passing replay into a reference: per dispatched beat the
regular part of its dispatch time (the dispatch time less the collection the log joined to it) over the runner's
probe curve at the beat's units, which beats ran a collection, and the units and Lua heap of every load sample.
`check` prints the prediction the game would show for the given curves.

The engine's copy of the prediction is src/headless/SimSpeedPredict.cpp; tests/sim/SimSpeedPredictTests.cpp holds
values this file computes, so the two stay the same model.
"""
import argparse
import glob
import gzip
import hashlib
import json
import math
import os
import statistics as st
import sys

import simspeed as m
from probe import PcCurve, build_curve, merge_curves, read_run

FIRST_DIGIT = 36  # '$': the ratio's two characters per beat, base 90
DIGITS = 90
RATIO_SCALE = 200.0  # steps per doubling of the ratio: 0.35 %, finer than one beat's noise
RATIO_OFFSET = DIGITS * DIGITS // 2
SLOW_BEATS = 100  # 10 game seconds below +0 make a reference one that slows down
SLACK = 1e-9  # distances this close are equal; rounding in sums of weights
LOAD_EVERY = 10


# ------------------------------------------------------------------------------------------------- reference file
class Reference:
    def __init__(self, rid, players, ai, map_size, unit_cap, ratio, collected, units, heap_kb, load_every=LOAD_EVERY):
        self.id = str(rid)
        self.players = int(players)
        self.ai = bool(ai)
        self.map_size = float(map_size)
        self.unit_cap = int(unit_cap)
        self.ratio = list(ratio)
        self.collected = list(collected)
        self.units = list(units)
        self.heap_kb = list(heap_kb)
        self.load_every = int(load_every)


def encode_ratio(ratio):
    v = int(round(math.log2(max(ratio, 1e-9)) * RATIO_SCALE)) + RATIO_OFFSET
    v = max(0, min(DIGITS * DIGITS - 1, v))
    return chr(FIRST_DIGIT + v // DIGITS) + chr(FIRST_DIGIT + v % DIGITS)


def decode_ratio(two):
    v = (ord(two[0]) - FIRST_DIGIT) * DIGITS + (ord(two[1]) - FIRST_DIGIT)
    return 2.0 ** ((v - RATIO_OFFSET) / RATIO_SCALE)


def write_references(refs, path, note=""):
    lines = ["scfa-simspeed-reference 1"]
    if note:
        lines += ["# " + line for line in note.splitlines()]
    for r in refs:
        beats = len(r.ratio)
        lines.append("replay %s %d %d %g %d %d %d" % (r.id, r.players, 1 if r.ai else 0, r.map_size, r.unit_cap,
                                                      r.load_every, beats))
        lines.append("u " + ",".join(str(int(round(u))) for u in r.units))
        lines.append("h " + ",".join(str(int(round(h))) for h in r.heap_kb))
        beats_with = [i for i, c in enumerate(r.collected) if c]
        deltas, prev = [], -1
        for b in beats_with:
            deltas.append(b - prev)
            prev = b
        lines.append("c " + ",".join(str(d) for d in deltas))
        lines.append("r " + "".join(encode_ratio(x) for x in r.ratio))
    with open(path, "w", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def read_references(path):
    refs, cur = [], None
    with open(path) as f:
        header = f.readline().split()
        if header != ["scfa-simspeed-reference", "1"]:
            raise ValueError("not a reference file: %s" % path)
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            key, _, rest = line.partition(" ")
            if key == "replay":
                rid, players, ai, size, cap, every, beats = rest.split()
                cur = Reference(rid, players, ai == "1", size, cap, [], [0] * int(beats), [], [], every)
                refs.append(cur)
            elif key == "u":
                cur.units = [float(v) for v in rest.split(",") if v]
            elif key == "h":
                cur.heap_kb = [float(v) for v in rest.split(",") if v]
            elif key == "c":
                b = -1
                for d in (int(v) for v in rest.split(",") if v):
                    b += d
                    cur.collected[b] = 1
            elif key == "r":
                cur.ratio = [decode_ratio(rest[i:i + 2]) for i in range(0, len(rest), 2)]
    return refs


# --------------------------------------------------------------------------------------------------- prediction
class GameCurve:
    """A probe curve as the game stores it (SimProbeCurve): steps of (units, mean); G(H) on the heap in bytes."""

    def __init__(self, steps, gc_base, gc_per_byte):
        steps = list(steps)
        self.curve = m.Curve(steps[0][0], steps[0][1], steps[1:])
        self.c = gc_base
        self.k = gc_per_byte
        self.last_measured = self.curve.last_measured

    @classmethod
    def from_pc(cls, pc):
        """From probe.py's curve (its G fit is on the log's nblocks, which is also bytes)."""
        steps = [(s["units"], s["mean_ms"]) for s in pc.data["steps"] if s["mean_ms"] is not None]
        return cls(steps, pc.c, pc.k)

    def __call__(self, units):
        return self.curve(units)

    def collection(self, heap_bytes):
        return max(0.0, self.c + self.k * heap_bytes)


def predict_beats(ref, curve):
    n = len(ref.units)
    out = []
    for t, ratio in enumerate(ref.ratio):
        j = min(t // ref.load_every, n - 1)
        ms = ratio * curve(ref.units[j])
        if ref.collected[t]:
            ms += curve.collection(ref.heap_kb[j] * 1024.0)
        out.append(ms)
    return out


def pick(refs, players, ai, map_size, count=10):
    """The count references most like the game as (index, weight), nearest first. References as far away as the last one
    that fits share the places left, each with the same part of a weight: the weights sum to count (or to all there
    are) and the file's order decides nothing."""
    def distance(r):
        size = abs(math.log2(map_size / r.map_size)) if map_size > 0 and r.map_size > 0 else 1.0
        return size + 0.25 * abs(players - r.players) + (1.0 if ai != r.ai else 0.0)

    ranked = sorted((distance(r), i) for i, r in enumerate(refs))
    if not ranked or count <= 0:
        return []
    edge = ranked[min(count, len(ranked)) - 1][0]
    nearer = [i for d, i in ranked if d < edge - SLACK]
    at_edge = [i for d, i in ranked if abs(d - edge) <= SLACK]
    shared = min(1.0, (count - len(nearer)) / len(at_edge))
    return [(i, 1.0) for i in nearer] + [(i, shared) for i in at_edge]


def lowest_held(capped, window=SLOW_BEATS):
    """The lowest speed held for `window` beats in a row: the smallest maximum over any window of that many beats. A
    shorter series counts as one window, so it gives its maximum; None for one without beats."""
    if not capped:
        return None
    window = max(1, min(window, len(capped)))
    return min(max(capped[t:t + window]) for t in range(len(capped) - window + 1))


def lowest_carrying(pairs, weight):
    """The lowest value that at least `weight` of the (value, weight) pairs' weight lies at or below."""
    total = 0.0
    for value, w in sorted(pairs):
        total += w
        if total >= weight - SLACK:
            return value
    return max(v for v, _ in pairs)


def evaluate(dispatch, speeds, requested, lag):
    """One game's outcome from its beats and the speed it knows after each: a player's own, or for a whole game the
    slowest player's beats and the lowest advertised speed."""
    capped, run, slow = [], 0, -1.0
    for t, s in enumerate(speeds):
        s = m.game_speed(requested, [s])
        capped.append(s)
        run = run + 1 if s < 0 else 0
        if run == SLOW_BEATS and slow < 0:
            slow = (t + 1 - run) / 600.0
    speed = sorted(capped)[(len(capped) - 1) // 2] if capped else requested
    lowest = lowest_held(capped) if capped else requested
    return {
        "speed": speed,
        "throughput": m.throughput(dispatch, requested, lag_ms=lag, follow_speed=True, speeds=speeds),
        "p99": m.quantile(dispatch, 0.99),
        "slow": slow,
        "lowest": lowest,
        "below": sum(1 for s in capped if s < 0) / len(capped) if capped else 0.0,
        "minutes": len(capped) / 600.0,
    }


def aggregate(outcomes, beyond):
    """One prediction from the references' outcomes, each with its weight in the pick."""
    if not outcomes:
        return {"speed": 0, "throughput": 0.0, "p99": 0.0, "share": 0.0, "from": -1.0, "to": -1.0, "lowest": 0,
                "below": 0.0, "slow_at": -1.0, "beyond": beyond}
    slowed = [o for o in outcomes if o["slow"] >= 0]
    weight = sum(o["weight"] for o in outcomes)

    def pairs(of, value):
        return [(value(o), o["weight"]) for o in of]

    def median(of, value):
        return m.weighted_quantile(pairs(of, value), 0.5)

    minutes = pairs(slowed, lambda o: o["slow"])
    return {
        "speed": lowest_carrying(pairs(outcomes, lambda o: o["speed"]), 0.5 * weight),  # the lower median
        # half a game of the pick's weight: with whole weights the lowest of any game
        "lowest": lowest_carrying(pairs(outcomes, lambda o: o["lowest"]), 0.5),
        "below": median(slowed, lambda o: o["below"]) if slowed else 0.0,
        "slow_at": median(slowed, lambda o: o["slow"] / o["minutes"] if o["minutes"] > 0 else 0.0) if slowed else -1.0,
        "throughput": median(outcomes, lambda o: o["throughput"]),
        "p99": median(outcomes, lambda o: o["p99"]),
        "share": sum(o["weight"] for o in slowed) / weight,
        "from": m.weighted_quantile(minutes, 0.1) if minutes else -1.0,
        "to": m.weighted_quantile(minutes, 0.9) if minutes else -1.0,
        "beyond": beyond,
    }


def predict(refs, curves, players, ai, map_size, requested=0, lag=500.0, count=10):
    """What the lobby shows: per curve and for the game (the slowest player's beat, the lowest speed, per beat)."""
    picked = pick(refs, players, ai, map_size, count)
    per = [[] for _ in curves]
    beyond = [False for _ in curves]
    game = []
    for i, weight in picked:
        r = refs[i]
        slowest = [0.0] * len(r.ratio)
        lowest = [m.MAX_SPEED] * len(r.ratio)
        for k, curve in enumerate(curves):
            beats = predict_beats(r, curve)
            speeds = m.advertised_speeds(beats)
            per[k].append(dict(evaluate(beats, speeds, requested, lag), weight=weight))
            if max(r.units) > curve.last_measured:
                beyond[k] = True
            slowest = [max(a, b) for a, b in zip(slowest, beats)]
            lowest = [min(a, b) for a, b in zip(lowest, speeds)]
        if curves:
            # Every beat waits for the player slowest at it, but the game is paced by the lowest speed any player
            # advertises from their own beats: the median of the slowest beats would be a player nobody is.
            game.append(dict(evaluate(slowest, lowest, requested, lag), weight=weight))
    return {
        "players": [aggregate(per[k], beyond[k]) for k in range(len(curves))],
        "game": aggregate(game, any(beyond)),
        "references": min(count, len(refs)),
        "games": len(picked),
    }


# ------------------------------------------------------------------------------------------------------- mkref
def job_curve(results_dir):
    """The runner's probe curve: probe/<n>.lt and .log, merged as probe.py does. None without a usable run."""
    curves = []
    for lt in sorted(glob.glob(os.path.join(results_dir, "probe", "*.lt"))):
        base = lt[:-3]
        if not os.path.isfile(base + ".log"):
            continue
        dispatch, load, gc, steps = read_run(base)
        if len(steps) >= 2 and all(s[1] is not None for s in steps.values()):
            curves.append(build_curve(dispatch, load, gc, steps))
    if not curves:
        return None
    return PcCurve(merge_curves(curves) if len(curves) > 1 else curves[0])


def verdicts(results_dir):
    out = {}
    path = os.path.join(results_dir, "results.jsonl")
    if os.path.isfile(path):
        with open(path) as f:
            for line in f:
                try:
                    row = json.loads(line)
                except ValueError:
                    continue
                out[str(row.get("id"))] = row
    return out


def played_whole(row):
    """Whether the replay was played to its last beat. Without `ended`, the log's line for a decided game: one in seven
    ends with the last player leaving instead, and those are whole games too, long ones among them."""
    if row.get("ended", True) or row.get("length") is None:
        return True
    return row.get("last_beat", -1) >= row["length"] - 2


def reference_of(series, pc):
    """A Reference from a CI series and its runner's probe curve; None when the trace can't make one. A dispatch
    record can be missing for a beat taken outside the driver's loop; the reference holds the dispatched beats in
    order, with the units and heap the load samples had at each one's own beat, every LOAD_EVERY dispatched beats."""
    gref = series.beat_collection_ms()
    if gref is None or not series.dispatch or not series.load:
        return None
    load = sorted(series.load)
    units_at, heap_at = [], []
    j, units, heap = 0, load[0][3], load[0][5]
    last = series.dispatch[-1][0]
    for index in range(last + 1):
        while j < len(load) and load[j][0] <= index:
            units, heap = load[j][3], load[j][5]
            j += 1
        units_at.append(units)
        heap_at.append(heap)
    ratio, collected, units, heap = [], [], [], []
    for k, (index, d) in enumerate(series.dispatch):
        if k % LOAD_EVERY == 0:
            units.append(units_at[index])
            heap.append(heap_at[index])
        u = units_at[index]
        ref = pc.dispatch(u)
        part = max(0.0, d - gref[k])  # the log's collection time and the dispatch timer are separate clocks
        ratio.append(part / ref if ref > 0 else 1.0)
        collected.append(1 if gref[k] > 0 else 0)
    game = series.game or {}
    size = (game.get("map_size") or [0.0])[0]
    # The armies the lobby counts, from the replay's header: series.players is the vault's count, without AI armies, and
    # series.m28 knows one AI mod of many.
    return Reference(
        series.id, game["armies"], game["ai_armies"] > 0, size, game.get("unit_cap") or 0, ratio, collected, units, heap
    )


def sample(refs, count):
    """`count` of the references, by a hash of their id: a fixed draw that looks at nothing about the games. Keeping
    the games with the most units instead made the lobby promise slowdowns too often (issue #779)."""
    ranked = sorted(refs, key=lambda r: hashlib.sha256(r.id.encode()).hexdigest())
    return ranked[:count] if count else ranked


def mkref(args):
    refs, skipped = [], []
    for results_dir in args.results:
        pc = job_curve(results_dir)
        if pc is None:
            skipped.append((results_dir, "no probe curve"))
            continue
        rows = verdicts(results_dir)
        for path in sorted(glob.glob(os.path.join(results_dir, "series", "*.json.gz"))):
            s = m.Series.read(path)
            row = rows.get(str(s.id), {})
            if row.get("verdict") != "pass":
                skipped.append((s.id, "verdict %s" % row.get("verdict")))
                continue
            if not played_whole(row):
                skipped.append((s.id, "the replay stopped before its end"))
                continue
            if "armies" not in s.game:
                skipped.append((s.id, "no army counts"))
                continue
            r = reference_of(s, pc)
            if r is None:
                skipped.append((s.id, "trace"))
                continue
            refs.append(r)
    refs = sample(refs, args.count)
    refs.sort(key=lambda r: int(r.id) if r.id.isdigit() else r.id)
    write_references(refs, args.out, args.note or "")
    print("mkref: %d references, %d skipped" % (len(refs), len(skipped)))
    for what, why in skipped:
        print("  skipped %s: %s" % (what, why))
    return 0 if refs else 1


def curve_from_text(text):
    """A GameCurve from the game's SimProbeCurve preference text."""
    fields = text.strip().split("|")
    steps = [tuple(float(v) for v in item.split(":")[:2]) for item in fields[8].split(";")]
    return GameCurve([(int(u), d) for u, d in steps], float(fields[6]), float(fields[7]))


def scaled(curve, factor):
    """The same curve on a PC `factor` times slower: regular beats and collections."""
    steps = [(curve.curve.u0, curve.curve.b * factor)] + [
        (u, (curve.curve.b + e) * factor) for u, e in zip(curve.curve.units, curve.curve.extra)]
    return GameCurve(steps, curve.c * factor, curve.k * factor)


def calibration_bins(rows, count=5):
    """The rows by predicted share, in `count` bins of equal width: each holds its lower edge, the last one 1 too."""
    bins = [[] for _ in range(count)]
    for r in rows:
        # SLACK: a share of 3 in 5 must not fall below 0.6 for its rounding
        bins[max(0, min(count - 1, int(r["share"] * count + SLACK)))].append(r)
    if sum(len(b) for b in bins) != len(rows):
        raise ValueError("a prediction is in no bin, or in two")
    return bins


def validate(args):
    """Each reference game held out and predicted from the others for a PC's curve (and slower copies of it): the
    held-out game's own outcome is the model run on its own beats, so this measures what using similar games costs."""
    refs = read_references(args.reference)
    base = curve_from_text(open(args.curve_text).read()) if args.curve_text else GameCurve.from_pc(PcCurve.read(args.curve))
    rows = []
    for factor in args.factors:
        curve = scaled(base, factor)
        for i, held in enumerate(refs):
            others = refs[:i] + refs[i + 1:]
            beats = predict_beats(held, curve)
            truth = evaluate(beats, m.advertised_speeds(beats), 0, 500.0)
            truth["mean"] = st.mean(beats)
            pred = predict(others, [curve], held.players, held.ai, held.map_size, count=args.count)
            p = pred["players"][0]
            picked = pick(others, held.players, held.ai, held.map_size, args.count)
            p_mean = m.weighted_quantile([(st.mean(predict_beats(others[j], curve)), w) for j, w in picked], 0.5)
            rows.append({"factor": factor, "id": held.id, "slow": truth["slow"] >= 0, "share": p["share"],
                         "tp": truth["throughput"], "tp_pred": p["throughput"], "p99": truth["p99"],
                         "p99_pred": p["p99"], "mean": truth["mean"], "mean_pred": p_mean})
    lines = ["| PC | games | slow down | predicted share, mean | p99 error, median / 90th | game time per real "
             "time error, median / 90th | mean beat error, median / 90th |", "|---|---|---|---|---|---|---|"]
    for factor in args.factors:
        rs = [r for r in rows if r["factor"] == factor]
        p99e = sorted(abs(r["p99_pred"] / r["p99"] - 1) for r in rs)
        tpe = sorted(abs(r["tp_pred"] - r["tp"]) for r in rs)
        me = sorted(abs(r["mean_pred"] / r["mean"] - 1) for r in rs)
        lines.append("| x%g | %d | %d | %.0f %% | %.0f / %.0f %% | %.3f / %.3f | %.0f / %.0f %% |" % (
            factor, len(rs), sum(r["slow"] for r in rs), 100 * st.mean(r["share"] for r in rs),
            100 * st.median(p99e), 100 * m.quantile(p99e, 0.9), st.median(tpe), m.quantile(tpe, 0.9),
            100 * st.median(me), 100 * m.quantile(me, 0.9)))
    lines += ["", "Calibration of the share: games by predicted share, and how many of them slowed down", "",
              "| predicted share | games | slowed down |", "|---|---|---|"]
    for k, rs in enumerate(calibration_bins(rows)):
        if rs:
            lines.append(
                "| %d-%d %% | %d | %.0f %% |"
                % (20 * k, 20 * k + 20, len(rs), 100 * sum(r["slow"] for r in rs) / len(rs))
            )
    text = "\n".join(lines)
    print(text)
    if args.out:
        with open(args.out, "w") as f:
            f.write(text + "\n")
            json.dump(rows, open(args.out + ".json", "w"), indent=0)
    return 0


def check(args):
    refs = read_references(args.reference)
    curves = [GameCurve.from_pc(PcCurve.read(p)) for p in args.curves]
    out = predict(refs, curves, args.players, args.ai, args.size)
    print(json.dumps(out, indent=1))
    return 0


def main():
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("mkref")
    a.add_argument("results", nargs="+")
    a.add_argument("--out", required=True)
    a.add_argument("--count", type=int, default=65, help="this many games, drawn by a hash of the id; 0 for all")
    a.add_argument("--note")
    b = sub.add_parser("check")
    b.add_argument("reference")
    b.add_argument("curves", nargs="+")
    b.add_argument("--players", type=int, default=2)
    b.add_argument("--ai", action="store_true")
    b.add_argument("--size", type=float, default=1024.0)
    v = sub.add_parser("validate")
    v.add_argument("reference")
    v.add_argument("--curve", help="probe.py's curve file")
    v.add_argument("--curve-text", help="a file holding the game's SimProbeCurve text")
    v.add_argument("--factors", type=float, nargs="+", default=[1.0, 2.0, 3.0, 4.0])
    v.add_argument("--count", type=int, default=10)
    v.add_argument("--out")
    args = p.parse_args()
    return {"mkref": mkref, "check": check, "validate": validate}[args.cmd](args)


if __name__ == "__main__":
    sys.exit(main())
