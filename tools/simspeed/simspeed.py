"""simspeed.py: the sim-speed prediction model of issue #779, as functions.

Section numbers refer to the issue. Times are in milliseconds unless a name says otherwise.

- The engine's speed rules (4): tick_ms, speed_of, advertised_speeds, game_speed.
- Game time per real time under the network pacing (4.4): throughput, from the pacing recurrence beat by beat.
- Mean and p99 from regular beats and collections (5): mean_beat, mixture_p99, quantile.
- One PC's curve over load (6): isotonic, Curve, fit_line.
- A PC's prediction on a reference replay (7.2): predict_dispatch.
- Reading the series files scfa_replays shard --load-trace writes: Series.
"""
import bisect
import gzip
import json
import math

WINDOW = 24  # NetSpeeds keeps the last 24 dispatch times (src/moho/net/Common.cpp)
MIN_SPEED = -10
MAX_SPEED = 50  # CClientManagerImpl::GetSimRate clamps to -10..50
COLLECTION_PERIOD = 70  # the sim forces a full Lua collection every 70th tick (SimTick.cpp)


# ---------------------------------------------------------------------------------------------- engine rules (4)
def tick_ms(speed):
    """The beat length the issue thread aims for at a game speed: 100 * 10^(-s/10) ms (TickMs)."""
    return 100.0 * 10.0 ** (-speed / 10.0)


def speed_of(dispatch_ms):
    """The speed a client advertises for a median dispatch time: floor(10 log10(100 / D)), as
    ExecuteDispatchStepLocked and RATE_GameRateToSpeed compute it (rate = 1000 / D * 0.1)."""
    if dispatch_ms <= 0.0:
        return MAX_SPEED
    return math.floor(10.0 * math.log10(100.0 / dispatch_ms) + 1e-9)


def advertised_speeds(dispatch_ms):
    """The speed a client advertises after each dispatched beat: the median of the last 24 dispatch times,
    taken as NetSpeeds::Median does (sort, element count / 2)."""
    window, ordered, out = [], [], []
    for value in dispatch_ms:
        window.append(value)
        bisect.insort(ordered, value)
        if len(window) > WINDOW:
            old = window.pop(0)
            del ordered[bisect.bisect_left(ordered, old)]
        out.append(speed_of(ordered[len(ordered) // 2]))
    return out


def game_speed(requested, client_speeds):
    """The game's speed in lockstep: clamp(min(requested, every client's), -10, 50) (GetSimRate)."""
    return max(MIN_SPEED, min(MAX_SPEED, min([requested] + list(client_speeds))))


# -------------------------------------------------------------------------------------------- throughput (4.4)
def throughput(
    dispatch_ms, speed, lag_ms=500.0, queue_cap=10, follow_speed=False, frame_ms=0.0, deliver_ms=0.0, speeds=None
):
    """Game time per real time (a beat is 100 ms of game time at any speed) for one client whose beats take
    dispatch_ms, from the pacing rules of 4.4 run beat by beat:

    - the issue thread issues beat n once now >= take(m) + (n - m) T - lag, m the last beat the display took, while
      fewer than queue_cap finished beats wait for the display, and a catch-up issues at most min(2000 ms / T, 99)
      beats past m (CSimDriver's issue loop; lag is net_Lag, or the auto or adaptive lag);
    - the sim runs issued beats in order, back to back;
    - the display clock gains a beat every T, takes each finished beat when it is due, and keeps at most one beat of
      credit after waiting (CWldSession::SessionFrame).

    speed is the requested speed. With follow_speed, T follows the speed the client advertises from the last 24
    beats it had finished when it issued the previous beat (4.2, 4.3), as the only client of the game; otherwise it
    stays at speed. speeds, with follow_speed, is the speed the game knows after each beat instead: for a game of
    several clients the lowest any of them advertises, dispatch_ms then being the slowest client's time on each beat.
    With frame_ms the display takes beats only at frame starts, every frame_ms; otherwise frames are
    instantaneous. With deliver_ms a beat's commands reach the sim that long after the issue thread sent them (the
    slowest client's, through the network and the frame loop); otherwise every other client's commands are taken as
    already there. While lag_ms covers it the delay is hidden; at lag 0 every beat waits for it."""
    if not dispatch_ms:
        return 10.0 ** (speed / 10.0)
    n_beats = len(dispatch_ms)
    take = [0.0] * (n_beats + 1)
    finish = [0.0] * (n_beats + 1)
    issue = [0.0] * (n_beats + 1)
    if follow_speed and speeds is None:
        speeds = advertised_speeds(dispatch_ms)
    t_beat = tick_ms(speed)
    due = t_beat
    last = 0
    measured = 0  # beats whose speed the issue thread knows
    for n in range(1, n_beats + 1):
        if follow_speed:
            while measured < n - 1 and finish[measured + 1] <= issue[n - 1]:
                measured += 1
            if measured:
                t_beat = tick_ms(game_speed(speed, [speeds[measured - 1]]))
        ahead = min(int(2000.0 / t_beat), 99)
        t = issue[n - 1]
        while True:
            while last + 1 < n and take[last + 1] <= t:
                last += 1
            next_take = take[last + 1] if last + 1 < n else float("inf")
            done = bisect.bisect_right(finish, t, 1, n) - 1  # beats 1 .. n-1 finished by t
            if n - last > ahead or done - last >= queue_cap:
                t = next_take
                continue
            when = take[last] + (n - last) * t_beat - lag_ms
            if when <= t:
                break
            k = bisect.bisect_right(finish, t, 1, n)
            next_finish = finish[k] if k < n else float("inf")
            step = min(when, next_take, next_finish)
            if step == when:
                t = when
                break
            t = step
        issue[n] = t
        finish[n] = max(finish[n - 1], t + deliver_ms) + dispatch_ms[n - 1]
        take[n] = max(due, finish[n])
        if frame_ms > 0.0:
            take[n] = math.ceil(take[n] / frame_ms - 1e-9) * frame_ms
        credit = min(1.0, (take[n] - due) / t_beat) if take[n] > due else 0.0
        due = take[n] + t_beat * (1.0 - credit)
    return 100.0 * n_beats / take[n_beats]


def game_throughput(dispatch_ms, speed, lag_ms=500.0, queue_cap=10, deliver_ms=0.0):
    """throughput with follow_speed for a game of several clients, dispatch_ms holding each one's beats (all of one
    length). Every client has its own issue thread, sim and display, as in throughput, and two things join them (4.3,
    4.4): each paces with the lowest speed any client advertises, from the beats it knows finished when it issued the
    previous beat, and a beat starts only once every client's commands for it are in, deliver_ms after another client
    sent them. The game time per real time of the client whose display ends last.

    What throughput with speeds is checked against: the lobby uses that one, which costs one client's run instead of
    all of theirs and differed by 0.0005 on average on three PCs' beats (issue #779)."""
    beats = len(dispatch_ms[0]) if dispatch_ms else 0
    if not beats:
        return 10.0 ** (speed / 10.0)
    count = len(dispatch_ms)
    speeds = [advertised_speeds(d) for d in dispatch_ms]
    issue, finish, take = ([[0.0] * (beats + 1) for _ in range(count)] for _ in range(3))
    seen = [[0] * count for _ in range(count)]  # per client: whose finished beats' speed it knows
    pace = [tick_ms(speed)] * count
    due, last, done = list(pace), [0] * count, [0] * count
    for n in range(1, beats + 1):
        for k in range(count):
            known = [speed]
            for j in range(count):
                by = issue[k][n - 1] - (0.0 if j == k else deliver_ms)
                while seen[k][j] < n - 1 and finish[j][seen[k][j] + 1] <= by:
                    seen[k][j] += 1
                if seen[k][j]:
                    known.append(speeds[j][seen[k][j] - 1])
            pace[k] = tick_ms(game_speed(speed, known))
            ahead = min(int(2000.0 / pace[k]), 99)
            t = issue[k][n - 1]
            while True:
                while last[k] + 1 < n and take[k][last[k] + 1] <= t:
                    last[k] += 1
                while done[k] + 1 < n and finish[k][done[k] + 1] <= t:
                    done[k] += 1
                next_take = take[k][last[k] + 1] if last[k] + 1 < n else math.inf
                if n - last[k] > ahead or done[k] - last[k] >= queue_cap:
                    t = next_take
                    continue
                when = take[k][last[k]] + (n - last[k]) * pace[k] - lag_ms
                if when <= t:
                    break
                t = min(when, next_take, finish[k][done[k] + 1] if done[k] + 1 < n else math.inf)
                if t == when:
                    break
            issue[k][n] = t
        for k in range(count):
            arrived = max(issue[j][n] + (0.0 if j == k else deliver_ms) for j in range(count))
            finish[k][n] = max(finish[k][n - 1], arrived) + dispatch_ms[k][n - 1]
            take[k][n] = max(due[k], finish[k][n])
            credit = min(1.0, (take[k][n] - due[k]) / pace[k]) if take[k][n] > due[k] else 0.0
            due[k] = take[k][n] + pace[k] * (1.0 - credit)
    return 100.0 * beats / max(t[beats] for t in take)


# ------------------------------------------------------------------------------------------ beat statistics (5)
def quantile(values, q):
    """The q-quantile with linear interpolation between order statistics."""
    s = sorted(values)
    if not s:
        return float("nan")
    pos = q * (len(s) - 1)
    lo = int(math.floor(pos))
    hi = min(lo + 1, len(s) - 1)
    return s[lo] + (s[hi] - s[lo]) * (pos - lo)


def weighted_quantile(pairs, q):
    """The q-quantile of (value, weight) pairs: each value sits at the middle of its weight, linear between them. The
    same as quantile when all weights are equal."""
    s = sorted(pairs)
    if not s:
        return float("nan")
    first = 0.5 * s[0][1]
    target = first + q * (sum(w for _, w in s) - first - 0.5 * s[-1][1])
    before, up_to = first, s[0][1]
    for (v0, _), (v1, w1) in zip(s, s[1:]):
        at = up_to + 0.5 * w1
        if at >= target:
            part = max(0.0, min(1.0, (target - before) / (at - before))) if at > before else 1.0
            return v0 + (v1 - v0) * part
        before = at
        up_to += w1
    return s[-1][0]


def mean_beat(regular_mean, collection_mean, share):
    """Proposition 2: E[D] = E[R] + f E[G]."""
    return regular_mean + share * collection_mean


def mixture_p99(regular, extras, share, q=0.99):
    """The q-quantile of (1 - f) R + f (R' + G), R' an independent regular beat (5.2). regular: regular beat
    times; extras: measured collection times; share: f. Adding a whole regular distribution to each collection
    overstates the p99 (9 fw0 replays: median +4.6 %, up to +11.3 %): the regular work in a collection beat varies
    less. mixture_p99_direct, on measured collection beats, is the form the model uses."""
    if not regular:
        return float("nan")
    rs = sorted(regular)
    n = len(rs)

    def f_r(x):
        return bisect.bisect_right(rs, x) / n

    def f_d(x):
        mixed = sum(f_r(x - g) for g in extras) / len(extras) if extras else f_r(x)
        return (1.0 - share) * f_r(x) + share * mixed

    lo, hi = rs[0], rs[-1] + (max(extras) if extras else 0.0) + 1.0
    for _ in range(60):
        mid = (lo + hi) / 2.0
        if f_d(mid) < q:
            lo = mid
        else:
            hi = mid
    return hi


def mixture_p99_direct(regular, collection_beats, share, q=0.99):
    """The q-quantile of the mix of two measured distributions: regular beats with weight 1 - f and collection beats
    (their whole dispatch time) with weight f (5.2). 9 fw0 replays, all collection beats of the game: median 0.4 %,
    up to 4.4 %; 10 collection beats a game: median 9.2 %, up to 17 %."""
    if not regular:
        return float("nan")
    rs = sorted(regular)
    cs = sorted(collection_beats)

    def f_d(x):
        value = (1.0 - share) * bisect.bisect_right(rs, x) / len(rs)
        if cs:
            value += share * bisect.bisect_right(cs, x) / len(cs)
        return value

    lo = min(rs[0], cs[0]) if cs else rs[0]
    hi = max(rs[-1], cs[-1]) + 1.0 if cs else rs[-1] + 1.0
    for _ in range(60):
        mid = (lo + hi) / 2.0
        if f_d(mid) < q:
            lo = mid
        else:
            hi = mid
    return hi


# ------------------------------------------------------------------------------------------- one PC's curve (6)
def isotonic(values, weights=None):
    """Pool-adjacent-violators: the nondecreasing sequence closest to values in weighted least squares."""
    weights = list(weights) if weights is not None else [1.0] * len(values)
    blocks = []  # [mean, weight, count]
    for v, w in zip(values, weights):
        blocks.append([float(v), float(w), 1])
        while len(blocks) > 1 and blocks[-2][0] > blocks[-1][0]:
            v2, w2, c2 = blocks.pop()
            v1, w1, c1 = blocks.pop()
            blocks.append([(v1 * w1 + v2 * w2) / (w1 + w2), w1 + w2, c1 + c2])
    out = []
    for v, _, c in blocks:
        out.extend([v] * c)
    return out


class Curve:
    """D_m(U) = b_m + g_m(U) (6.2): b_m the baseline step's time at the starting units, g_m piecewise linear through
    the load steps after an isotonic fit, linear from 0 at the starting units below the first step, and the last
    segment continued above the last step (marked: `beyond`)."""

    def __init__(self, baseline_units, baseline_ms, points):
        points = sorted(points)
        self.u0 = float(baseline_units)
        self.b = float(baseline_ms)
        self.units = [float(u) for u, _ in points]
        self.extra = isotonic([max(0.0, t - self.b) for _, t in points])
        self.last_measured = self.units[-1] if self.units else self.u0

    def beyond(self, units):
        return units > self.last_measured

    def __call__(self, units):
        u = float(units)
        xs = [self.u0] + self.units
        ys = [0.0] + self.extra
        if u <= xs[0]:
            return self.b
        if u >= xs[-1]:
            if len(xs) < 2 or xs[-1] == xs[-2]:
                return self.b + ys[-1]
            slope = (ys[-1] - ys[-2]) / (xs[-1] - xs[-2])
            return self.b + ys[-1] + slope * (u - xs[-1])
        i = bisect.bisect_right(xs, u) - 1
        t = (u - xs[i]) / (xs[i + 1] - xs[i])
        return self.b + ys[i] + t * (ys[i + 1] - ys[i])

    def units_at(self, dispatch_ms, limit=1e6):
        """The smallest unit count at which the curve exceeds dispatch_ms (the raw value U* for 100 ms), by
        bisection; the curve is nondecreasing. None when it never does below limit."""
        if self(self.u0) > dispatch_ms:
            return self.u0
        if self(limit) <= dispatch_ms:
            return None
        lo, hi = self.u0, limit
        for _ in range(80):
            mid = (lo + hi) / 2.0
            if self(mid) > dispatch_ms:
                hi = mid
            else:
                lo = mid
        return hi


def fit_line(xs, ys):
    """Least squares y = c + k x (6.3); returns (c, k)."""
    n = len(xs)
    if n == 0:
        return 0.0, 0.0
    mx, my = sum(xs) / n, sum(ys) / n
    sxx = sum((x - mx) ** 2 for x in xs)
    k = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sxx if sxx > 0 else 0.0
    return my - k * mx, k


# ----------------------------------------------------------------------------------------------- prediction (7)
def predict_dispatch(ref_dispatch_ms, ref_units, curve_m, curve_ref, ref_collection_ms=None, collection_m=None):
    """7.2: a PC's dispatch times on a reference replay. The reference beat's regular part, its dispatch time less the
    collection it ran (ref_collection_ms, required, 0 on regular beats, Series.beat_collection_ms), is scaled by the ratio of the
    two probe curves at the beat's unit count; a collection beat then gets this PC's collection time instead
    (collection_m, per beat: G_m at the beat's heap from the probe's fit). With collections and no collection_m it
    raises, so a missing G_m can't quietly become the reference's."""
    if ref_collection_ms is None:
        raise ValueError("predict_dispatch: give the reference's collection time per beat (0 on regular beats); "
                         "a trace without them would scale its collections by the CPU ratio")
    if any(g > 0 for g in ref_collection_ms) and collection_m is None:
        raise ValueError("predict_dispatch: the reference has collection beats; give this PC's collection_m")
    out = []
    for i, (d, u) in enumerate(zip(ref_dispatch_ms, ref_units)):
        g_ref = ref_collection_ms[i]
        ref = curve_ref(u)
        part = max(0.0, d - g_ref)  # the log's collection time and the dispatch timer are separate clocks
        regular = part * (curve_m(u) / ref) if ref > 0 else part
        g_m = collection_m[i] if g_ref > 0 else 0.0
        out.append(regular + g_m)
    return out


# --------------------------------------------------------------------------------------------------- series files
class Series:
    """One replay's series file (scfa_replays shard --load-trace): beat and dispatch times, load and collections."""

    def __init__(self, data):
        self.id = data["id"]
        self.cpu = data.get("cpu")
        self.players = data.get("players")
        self.map = data.get("map")
        self.m28 = data.get("m28")
        self.game = data.get("game") or {}
        self.mass = data.get("mass")
        self.beat_ms = [v / 1000.0 for v in data.get("beat_us", [])]
        self.load = data.get("load", [])  # [index, beat, tick, units, entities, lua_kb]
        self.gc = data.get("gc", [])  # [heap blocks, mark, sweep, final], every sim-thread collection in order
        # A dispatch record is made after its beat: its index is the beat's + 1 (SimBeatTimes.h). Trace format 2 gives
        # each dispatch the number of collections the sim thread ran in it; format 1 only marks 70-tick collections.
        rows = data.get("dispatch", [])
        self.dispatch = [(row[0] - 1, row[2] / 1000.0) for row in rows]
        counted = bool(rows) and all(len(row) > 4 for row in rows)
        if counted:
            # row[3]: collections in the dispatch, row[4]: the sim thread's collections before it, which is where its
            # own start in the SCFA_LUAGC_TIMING log (every sim-thread collection, in order)
            self.collection_index = {row[0] - 1 for row in rows if row[3] > 0}
            gc_ms = [mark + sweep + final for _, mark, sweep, final in self.gc]
            self.dispatch_collection_ms = {row[0] - 1: sum(gc_ms[row[4]:row[4] + row[3]]) for row in rows if row[3] > 0}
            heaps = [blocks for blocks, _, _, _ in self.gc]
            self.dispatch_collection_heap = {row[0] - 1: max(heaps[row[4]:row[4] + row[3]] or [0])
                                             for row in rows if row[3] > 0}
        else:
            self.collection_index = {c[0] for c in data.get("collections", [])}
            self.dispatch_collection_ms = None
            self.dispatch_collection_heap = None

    @classmethod
    def read(cls, path):
        with gzip.open(path, "rt", encoding="utf-8") as f:
            return cls(json.load(f))

    def dispatch_ms(self):
        return [d for _, d in self.dispatch]

    def regular_dispatch_ms(self):
        return [d for i, d in self.dispatch if i not in self.collection_index]

    def collection_dispatch_ms(self):
        """The whole dispatch time of each dispatch that ran a collection."""
        by_index = dict(self.dispatch)
        return [by_index[i] for i in sorted(self.collection_index) if i in by_index]

    def collection_ms(self):
        """The collection time of each dispatch that ran collections (trace format 2); format 1 has no join, so all
        logged collections, map load included."""
        if self.dispatch_collection_ms is not None:
            return list(self.dispatch_collection_ms.values())
        return [mark + sweep + final for _, mark, sweep, final in self.gc]

    def beat_collection_ms(self):
        """Per dispatch, in order, the collection time it ran and 0 on regular beats: predict_dispatch's
        ref_collection_ms. None for a format-1 trace, which has no per-dispatch join to take it from."""
        if self.dispatch_collection_ms is None:
            return None
        return [self.dispatch_collection_ms.get(i, 0.0) for i, _ in self.dispatch]

    def beat_collection_heap(self):
        """Per dispatch, in order, the heap (the log's nblocks) of the largest collection it ran and 0 on regular
        beats: where the predicted PC's G_m(H) is read. None for a format-1 trace."""
        if self.dispatch_collection_heap is None:
            return None
        return [self.dispatch_collection_heap.get(i, 0) for i, _ in self.dispatch]

    def units_by_index(self):
        """Units for every beat index, held from the last load sample (every 10 beats)."""
        out, j, units = [], 0, 0
        load = sorted(self.load)
        last = max([i for i, _ in self.dispatch] + [len(self.beat_ms)]) + 1
        for index in range(last):
            while j < len(load) and load[j][0] <= index:
                units = load[j][3]
                j += 1
            out.append(units)
        return out
