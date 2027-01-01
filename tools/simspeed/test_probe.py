"""Unit tests of the probe (probe.py) and the cross-PC prediction (predict.py) of issue #779:
python -m unittest discover -s tools/simspeed"""
import os
import sys
import unittest

import predict
import probe
import report
import simspeed as m


def run(steps, regular, collections=()):
    """A synthetic probe run: dispatches at regular[j] ms through each step's ticks, a collection beat per item of
    collections (beat, heap, gc_ms, extra regular ms), one load sample per beat."""
    dispatch, load, gc, logged = [], [], [], {}
    coll = {c[0]: c for c in collections}
    for j, (begin, end, units) in enumerate(steps):
        logged[j] = [begin, end, units]
        for beat in range(begin, end + 1):
            load.append((beat, units, 1000))
            if beat in coll:
                _, heap, g, extra = coll[beat]
                dispatch.append((beat, g + extra, 1, len(gc)))
                gc.append((heap, g))
            else:
                dispatch.append((beat, regular[j], 0, len(gc)))
    return dispatch, load, gc, logged


class Curve(unittest.TestCase):
    def test_steps_take_regular_beats_and_collections_their_heap(self):
        steps = [(10, 40, 2), (60, 90, 1000)]
        d, l, g, s = run(steps, [1.0, 11.0], collections=[(70, 5e7, 30.0, 11.0), (80, 1e8, 60.0, 11.0)])
        curve = probe.build_curve(d, l, g, s)
        self.assertEqual(curve["steps"][1]["units"], 1000)
        self.assertAlmostEqual(curve["steps"][1]["mean_ms"], 11.0)
        # trim: [begin + 2, end - 2], collection beats left out
        self.assertEqual(len(curve["steps"][1]["regular_ms"]), (88 - 62 + 1) - 2)
        self.assertAlmostEqual(curve["gc_fit"]["k"], 30.0 / 5e7)
        self.assertAlmostEqual(curve["gc_fit"]["c"], 0.0, places=6)
        pc = probe.PcCurve(curve)
        self.assertAlmostEqual(pc.dispatch(500), 1.0 + 10.0 * (500 - 2) / (1000 - 2))  # baseline at 2 units
        self.assertAlmostEqual(pc.collection(1e8), 60.0)

    def test_interference_is_read_against_the_reference(self):
        steps = [(10, 40, 2), (60, 140, 1000)]
        ref = probe.build_curve(*run(steps, [1.0, 10.0]))
        # the workload's own trend: the same on both runs, so no flag
        trend = probe.build_curve(*run(steps, [1.0, 10.0]))
        for step, r in ((trend["steps"][1], 1.3), (ref["steps"][1], 1.0)):
            n = len(step["regular_ms"])
            step["regular_ms"] = [v * (1.0 if i < n // 2 else 1.5) * r for i, v in enumerate(step["regular_ms"])]
            step["mean_ms"] = sum(step["regular_ms"]) / n
        self.assertEqual(probe.interference(trend, ref), [])
        # another program on the core in the second half of this run only
        ref = probe.build_curve(*run(steps, [1.0, 10.0]))
        busy = probe.build_curve(*run(steps, [1.0, 10.0]))
        step = busy["steps"][1]
        n = len(step["regular_ms"])
        step["regular_ms"] = [v * (1.0 if i < n // 2 else 1.4) for i, v in enumerate(step["regular_ms"])]
        step["mean_ms"] = sum(step["regular_ms"]) / n
        self.assertEqual(probe.interference(busy, ref), [1])


class Halves(unittest.TestCase):
    """The step check, as tests/sim/SimProbeMeasureTests.cpp has it for the game's copy."""

    def test_the_workloads_own_change_is_no_disturbance(self):
        trend = probe.HALVES_TREND[2]
        self.assertAlmostEqual(probe.halves([10.0] * 40 + [10.0 * trend] * 40, trend), 0.0)
        self.assertAlmostEqual(probe.halves([10.0] * 80, trend), trend - 1.0)
        for a, b in ((10.0, 12.0), (12.0, 10.0)):
            self.assertAlmostEqual(probe.halves([a] * 40 + [b * 0.993] * 40, 0.993), 0.2)

    def test_the_trend_is_the_same_in_the_game(self):
        path = os.path.join(
            os.path.dirname(os.path.abspath(__file__)), "..", "..", "src", "headless", "SimProbeMeasure.cpp"
        )
        with open(path) as f:
            text = f.read()
        numbers = text.split("kHalvesTrend[] = {", 1)[1].split("}", 1)[0]
        self.assertEqual(tuple(float(v) for v in numbers.split(",")), probe.HALVES_TREND)

    def test_the_trend_of_runs(self):
        def curve(ratio):
            return {"steps": [{"regular_ms": [4.0] * 10 + [4.0 * ratio] * 10}]}

        self.assertAlmostEqual(probe.halves_trend([curve(1.1), curve(1.2), curve(1.9)])[0], 1.2)


def series(dispatch_ms, units, collections=None):
    """A Series of one run: dispatch_ms per beat, units per beat, collections {beat index: (heap, gc_ms)}."""
    collections = collections or {}
    rows, gc = [], []
    for i, ms in enumerate(dispatch_ms):
        if i in collections:
            rows.append([i + 1, i + 1, ms * 1000.0, 1, len(gc)])
            heap, g = collections[i]
            gc.append([heap, g, 0.0, 0.0])
        else:
            rows.append([i + 1, i + 1, ms * 1000.0, 0, len(gc)])
    load = [[i, i + 1, i + 1, units[i], 0, 0] for i in range(0, len(dispatch_ms), 10)]
    return m.Series({"id": "t", "dispatch": rows, "gc": gc, "load": load})


def flat_curve(base, per_unit, c=0.0, k=0.0):
    return probe.PcCurve({"steps": [{"units": 0, "mean_ms": base}, {"units": 1000, "mean_ms": base + 1000 * per_unit},
                                    {"units": 4000, "mean_ms": base + 4000 * per_unit}],
                          "gc_fit": {"c": c, "k": k}})


class Prediction(unittest.TestCase):
    def test_a_pc_twice_as_slow_doubles_regular_beats(self):
        s = series([10.0] * 50, [1000] * 50)
        ref, slow = flat_curve(1.0, 0.009), flat_curve(2.0, 0.018)
        out = predict.predict_series(s, ref, slow)
        self.assertEqual(len(out), 50)
        for v in out:
            self.assertAlmostEqual(v, 20.0)

    def test_collection_beats_get_the_pc_collection_at_their_heap(self):
        s = series([10.0] * 9 + [40.0], [1000] * 10, collections={9: (1e8, 30.0)})
        ref = flat_curve(1.0, 0.009, k=3e-7)
        other = flat_curve(2.0, 0.018, k=5e-7)
        out = predict.predict_series(s, ref, other)
        # regular part (40 - 30) doubled, plus 5e-7 * 1e8 = 50
        self.assertAlmostEqual(out[-1], 20.0 + 50.0)

    def test_continuous_speed_of_a_100_ms_median_is_zero(self):
        self.assertAlmostEqual(predict.continuous_speeds([100.0] * 24)[-1], 0.0)
        self.assertAlmostEqual(predict.continuous_speeds([10.0] * 24)[-1], 10.0)

    def test_compare_reports_relative_errors(self):
        meas = predict.summary([10.0] * 100, 500.0)
        pred = predict.summary([11.0] * 100, 500.0)
        row = predict.compare(pred, meas)
        self.assertAlmostEqual(row["mean_err"], 0.1)
        self.assertAlmostEqual(row["speed_within_1"], 1.0)


class CiReport(unittest.TestCase):
    def test_probe_ratio_takes_the_nearest_step_or_all_steps(self):
        def curve(means, units=(500, 4998, 8000)):
            return {"steps": [{"logged_units": u, "mean_ms": v} for u, v in zip(units, means)]}
        a, b = curve([4.0, 40.0, 60.0]), curve([2.0, 20.0, 15.0])
        self.assertAlmostEqual(report.probe_ratio(a, b, 5000), 2.0)
        self.assertAlmostEqual(report.probe_ratio(a, b), (2.0 * 2.0 * 4.0) ** (1 / 3))
        self.assertIsNone(report.probe_ratio({"steps": []}, b, 5000))


if __name__ == "__main__":
    unittest.main()
