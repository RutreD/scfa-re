"""Unit tests of simspeed.py against the propositions of issue #779: python -m unittest discover -s tools/simspeed"""
import math
import os
import random
import sys
import unittest

import simspeed as m


class EngineRules(unittest.TestCase):
    def test_speed_of_is_the_highest_speed_whose_tick_fits(self):
        for i in range(1, 20000):
            d = i * 0.1
            s = m.speed_of(d)
            self.assertGreaterEqual(m.tick_ms(s) + 1e-6, d)
            self.assertLess(m.tick_ms(s + 1), d + 1e-6)

    def test_one_collection_moves_the_median_one_rank_at_most(self):
        # Proposition 1: with equal regular beats a collection leaves the median where it was.
        self.assertEqual(m.advertised_speeds([95.0] * 24)[-1], m.advertised_speeds([95.0] * 23 + [515.0])[-1])
        # With 13 beats at 99 ms and 11 at 105 ms, a collection on a 99 ms beat lifts the median one rank, to -1.
        window = [99.0] * 13 + [105.0] * 11
        self.assertEqual(m.advertised_speeds(window)[-1], 0)
        self.assertEqual(m.advertised_speeds([99.0] * 12 + [105.0] * 11 + [500.0])[-1], -1)

    def test_window_drops_old_samples(self):
        speeds = m.advertised_speeds([200.0] * 30 + [20.0] * 30)
        self.assertEqual(speeds[29], m.speed_of(200.0))
        self.assertEqual(speeds[-1], m.speed_of(20.0))

    def test_game_speed_is_clamped_minimum(self):
        self.assertEqual(m.game_speed(0, [5, 3]), 0)
        self.assertEqual(m.game_speed(50, [60]), 50)
        self.assertEqual(m.game_speed(0, [-40]), -10)
        self.assertEqual(m.game_speed(10, [7, 12]), 7)


class Throughput(unittest.TestCase):
    def test_lag_absorbs_a_lone_collection(self):
        # 4.4: 95 ms beats and 515 ms every 70th at +0. With net_Lag 500 the beats in flight absorb the spike and the
        # mean decides (7000 / 7070); with no lag a late beat holds up the next issue.
        beats = ([95.0] * 69 + [515.0]) * 50
        self.assertAlmostEqual(m.throughput(beats, 0, lag_ms=500.0), 7000.0 / 7070.0, places=2)
        self.assertLess(m.throughput(beats, 0, lag_ms=0.0), 0.6)
        # Taking beats only at 60 Hz frame starts changes little.
        self.assertAlmostEqual(m.throughput(beats, 0, frame_ms=1000.0 / 60), 7000.0 / 7070.0, places=2)

    def test_delivery_shows_only_below_the_lag(self):
        # 5 ms beats whose commands arrive 20 ms after they are sent: at net_Lag 0 each beat is issued 100 ms after the
        # display took the one before, so a beat takes 100 + 20 + 5 ms; at 500 the beats in flight hide the delay.
        self.assertAlmostEqual(m.throughput([5.0] * 2000, 0, lag_ms=0.0, deliver_ms=20.0), 100.0 / 125.0, places=3)
        self.assertAlmostEqual(m.throughput([5.0] * 2000, 0, lag_ms=500.0, deliver_ms=20.0), 1.0, places=3)

    def test_slow_beats_set_the_rate(self):
        self.assertAlmostEqual(m.throughput([150.0] * 2000, 0), 100.0 / 150.0, places=3)

    def test_speed_follows_the_advertised_speed(self):
        # 150 ms beats advertise -2 (158.5 ms a beat), so with the feedback the beats run at -2, not as fast as they can.
        self.assertAlmostEqual(m.throughput([150.0] * 2000, 0, follow_speed=True), 100.0 / m.tick_ms(-2), places=2)

    def test_finished_beats_cap_the_lead_at_high_speed(self):
        # +10 asks for 10 ms beats; a lag of 500 ms is 50 beats, but at most 10 finished beats wait and the catch-up is
        # 2 s of beats, so 1 ms beats still run at the requested rate and no faster.
        self.assertAlmostEqual(m.throughput([1.0] * 3000, 10), 10.0, places=2)

    def test_fast_beats_run_at_the_target(self):
        self.assertAlmostEqual(m.throughput([10.0] * 100, 0), 1.0, places=6)
        # +10 is ten times real time: a beat is 100 ms of game time in 10 ms.
        self.assertAlmostEqual(m.throughput([1.0] * 1000, 10), 10.0, places=4)


class BeatStatistics(unittest.TestCase):
    def test_mean_identity(self):
        rng = random.Random(1)
        regular = [rng.uniform(5, 15) for _ in range(69 * 50)]
        extras = [rng.uniform(30, 60) for _ in range(50)]
        beats = regular + [rng.choice(regular) + g for g in extras]
        share = 50 / len(beats)
        regular_mean = sum(regular) / len(regular)
        # E[R'] of the collection beats is close to, not equal to, E[R]; the identity holds to that difference.
        predicted = m.mean_beat(regular_mean, sum(extras) / len(extras), share)
        self.assertAlmostEqual(predicted / (sum(beats) / len(beats)), 1.0, delta=0.01)

    def test_mixture_equals_collection_quantile_when_separated(self):
        # Proposition 3: every collection beat slower than every regular beat, f = 1/70: p99 = Q_C(0.30).
        rng = random.Random(2)
        regular = [rng.uniform(5, 10) for _ in range(69 * 20)]
        extras = [rng.uniform(40, 80) for _ in range(20)]
        share = 1.0 / 70.0
        p99 = m.mixture_p99(regular, extras, share)
        collection_beats = [r + g for r in regular for g in extras]  # the distribution the mixture assumes
        self.assertAlmostEqual(p99, m.quantile(collection_beats, 1.0 - 0.01 / share), delta=0.2)

    def test_direct_mixture_matches_pooled_quantile(self):
        rng = random.Random(4)
        regular = [rng.uniform(5, 10) for _ in range(6900)]
        collections = [rng.uniform(40, 80) for _ in range(100)]
        pooled = m.quantile(regular + collections, 0.99)
        self.assertAlmostEqual(m.mixture_p99_direct(regular, collections, 100 / 7000), pooled, delta=1.0)
        self.assertAlmostEqual(m.mixture_p99_direct(regular, [], 0.0), m.quantile(regular, 0.99), delta=0.1)

    def test_mixture_without_collections_is_the_regular_quantile(self):
        regular = [float(i) for i in range(1, 1001)]
        self.assertAlmostEqual(m.mixture_p99(regular, [], 0.0), 990.0, delta=1.0)

    def test_quantile_interpolates(self):
        self.assertEqual(m.quantile([1.0, 2.0, 3.0, 4.0], 0.5), 2.5)


class Curves(unittest.TestCase):
    def test_isotonic_pools_violations(self):
        self.assertEqual(m.isotonic([1.0, 3.0, 2.0, 4.0]), [1.0, 2.5, 2.5, 4.0])
        self.assertEqual(m.isotonic([5.0, 4.0, 3.0]), [4.0, 4.0, 4.0])

    def test_curve_baseline_steps_and_extrapolation(self):
        c = m.Curve(10, 2.0, [(500, 7.0), (1500, 17.0), (3000, 32.0)])
        self.assertEqual(c(0), 2.0)
        self.assertAlmostEqual(c(1000), 12.0)
        self.assertAlmostEqual(c(4000), 42.0)  # the last segment's 0.01 ms per unit continued
        self.assertTrue(c.beyond(4000))
        self.assertFalse(c.beyond(2000))

    def test_curve_is_nondecreasing_after_noise(self):
        c = m.Curve(10, 2.0, [(500, 9.0), (1500, 8.0), (3000, 30.0)])
        values = [c(u) for u in range(0, 5000, 50)]
        self.assertEqual(values, sorted(values))

    def test_units_at_inverts_the_curve(self):
        c = m.Curve(10, 2.0, [(500, 7.0), (1500, 17.0), (3000, 32.0), (8000, 102.0)])
        u = c.units_at(100.0)
        self.assertAlmostEqual(c(u), 100.0, delta=1e-6)
        self.assertIsNone(m.Curve(10, 2.0, [(500, 2.0)]).units_at(100.0, limit=1e4))

    def test_fit_line(self):
        c, k = m.fit_line([1.0, 2.0, 3.0], [3.0, 5.0, 7.0])
        self.assertAlmostEqual(c, 1.0)
        self.assertAlmostEqual(k, 2.0)


class Prediction(unittest.TestCase):
    def test_ratio_scaling(self):
        ref = m.Curve(0, 1.0, [(1000, 11.0)])
        fast = m.Curve(0, 0.5, [(1000, 5.5)])
        out = m.predict_dispatch([10.0, 20.0], [1000, 1000], fast, ref, [0.0, 0.0])
        self.assertAlmostEqual(out[0], 5.0)
        self.assertAlmostEqual(out[1], 10.0)

    def test_collection_is_replaced_not_scaled(self):
        ref = m.Curve(0, 1.0, [(1000, 11.0)])
        fast = m.Curve(0, 0.5, [(1000, 5.5)])
        # The reference predicting itself gets its own times back, collection beat included.
        self.assertEqual(m.predict_dispatch([10.0, 50.0], [1000, 1000], ref, ref, [0.0, 40.0], [0.0, 40.0]), [10.0, 50.0])
        with self.assertRaises(ValueError):  # no per-beat collections for the reference (a format-1 trace)
            m.predict_dispatch([10.0, 50.0], [1000, 1000], fast, ref)
        with self.assertRaises(ValueError):  # no G_m for this PC
            m.predict_dispatch([10.0, 50.0], [1000, 1000], fast, ref, [0.0, 40.0])
        # A faster PC: the regular 10 ms halves; the collection beat keeps half its regular part plus its own 30 ms.
        out = m.predict_dispatch([10.0, 50.0], [1000, 1000], fast, ref, [0.0, 40.0], [0.0, 30.0])
        self.assertAlmostEqual(out[0], 5.0)
        self.assertAlmostEqual(out[1], 35.0)
        # A logged collection a little longer than its dispatch leaves no negative regular part.
        self.assertEqual(m.predict_dispatch([10.0], [1000], ref, ref, [10.5], [10.5]), [10.5])


class SeriesFile(unittest.TestCase):
    def test_counted_collections_join_the_log_in_order(self):
        # Two collections before the recording (map load), one in dispatch 2, two in dispatch 3.
        data = {"id": 2, "collections": [[2, 3, 70]],
                "dispatch": [[1, 1, 1.0e3, 0, 2], [2, 2, 40.0e3, 1, 2], [3, 3, 90.0e3, 2, 3]],
                "gc": [[1, 500.0, 0, 0], [1, 400.0, 0, 0], [1, 30.0, 5.0, 0.0], [1, 20.0, 1.0, 0.0], [1, 50.0, 4.0, 0.0]]}
        s = m.Series(data)
        self.assertEqual(s.collection_index, {1, 2})
        self.assertEqual(s.regular_dispatch_ms(), [1.0])
        self.assertEqual(sorted(s.collection_ms()), [35.0, 75.0])
        # Two collections in one dispatch add up; the reference's collections line up with its dispatch times.
        self.assertEqual(s.beat_collection_ms(), [0.0, 35.0, 75.0])
        g = s.beat_collection_ms()
        self.assertEqual(m.predict_dispatch(s.dispatch_ms(), [1, 1, 1], m.Curve(0, 1.0, []), m.Curve(0, 1.0, []), g, g),
                         s.dispatch_ms())

    def test_reads_and_joins(self):
        data = {"id": 1, "beat_us": [1000.0, 2000.0, 30000.0], "collections": [[2, 3, 3]],
                "dispatch": [[1, 1, 1100.0], [2, 2, 2100.0], [3, 3, 30500.0]],
                "load": [[0, 1, 1, 5, 9, 100], [2, 3, 3, 6, 10, 110]], "gc": [[10, 20.0, 8.0, 0.5]]}
        s = m.Series(data)
        self.assertIsNone(s.beat_collection_ms())  # format 1: no per-dispatch join
        self.assertEqual(s.regular_dispatch_ms(), [1.1, 2.1])
        self.assertEqual(s.collection_ms(), [28.5])
        self.assertEqual(s.units_by_index()[:4], [5, 5, 6, 6])


class Report(unittest.TestCase):
    def test_one_row_per_replay_and_cpu(self):
        import report

        class S:
            def __init__(self, id, cpu):
                self.id, self.cpu = id, cpu
        series = [S(1, "a"), S(1, "a"), S(1, "b"), S(2, "a"), S(2, None), S(2, None)]
        self.assertEqual([(s.id, s.cpu) for s in report.distinct(series)], [(1, "a"), (1, "b"), (2, "a"), (2, None)])


if __name__ == "__main__":
    unittest.main()
