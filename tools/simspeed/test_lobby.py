"""Unit tests of lobby.py: the reference file and the lobby's prediction (issue #779). The engine's copy of the
prediction is pinned to lobby_vectors.py's values by tests/sim/SimSpeedPredictTests.cpp."""

import itertools
import os
import tempfile
import unittest

import lobby
import lobby_vectors
import simspeed as m


class Encoding(unittest.TestCase):
    def test_known_ratios(self):
        self.assertEqual(lobby.encode_ratio(1.0), "Q$")
        self.assertEqual(lobby.encode_ratio(0.5), "Nj")
        self.assertEqual(lobby.encode_ratio(2.0), "S8")

    def test_round_trip_within_half_a_step(self):
        for ratio in (0.07, 0.31, 0.999, 1.0, 1.37, 4.2, 15.0):
            back = lobby.decode_ratio(lobby.encode_ratio(ratio))
            self.assertAlmostEqual(back / ratio, 1.0, delta=0.0018)

    def test_clamped_outside_the_range(self):
        self.assertAlmostEqual(lobby.decode_ratio(lobby.encode_ratio(1e-9)), 2.0 ** -20.25, places=12)
        self.assertAlmostEqual(lobby.decode_ratio(lobby.encode_ratio(1e9)) / 2.0 ** (4049 / 200.0), 1.0, places=9)


class File(unittest.TestCase):
    def test_write_then_read(self):
        refs = lobby_vectors.synthetic()
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "reference.txt")
            lobby.write_references(refs, path, "two synthetic games")
            back = lobby.read_references(path)
        self.assertEqual([r.id for r in back], ["1001", "1002"])
        for a, b in zip(refs, back):
            self.assertEqual((a.players, a.ai, a.map_size, a.unit_cap), (b.players, b.ai, b.map_size, b.unit_cap))
            self.assertEqual(a.collected, b.collected)
            self.assertEqual([round(u) for u in a.units], b.units)
            self.assertEqual(len(a.ratio), len(b.ratio))
            for x, y in zip(a.ratio, b.ratio):
                self.assertAlmostEqual(y / x, 1.0, delta=0.0018)


class Prediction(unittest.TestCase):
    def setUp(self):
        self.refs = lobby_vectors.synthetic()
        self.curves = [lobby.GameCurve(steps, c, k) for steps, c, k in lobby_vectors.CURVES]

    def test_pick_prefers_the_same_size_players_and_ai(self):
        self.assertEqual(lobby.pick(self.refs, 6, True, 1024.0, 1), [(1, 1.0)])
        self.assertEqual(lobby.pick(self.refs, 2, False, 512.0, 1), [(0, 1.0)])

    def test_equally_similar_games_share_the_last_places(self):
        refs = lobby_vectors.tied()
        self.assertEqual(lobby.pick(refs, 6, True, 1024.0, 1), [(1, 0.5), (2, 0.5)])
        self.assertEqual(lobby.pick(refs, 6, True, 1024.0, 2), [(1, 1.0), (2, 1.0)])
        self.assertEqual(lobby.pick(refs, 2, False, 512.0, 2), [(0, 1.0), (1, 0.5), (2, 0.5)])
        for count in range(6):
            total = sum(w for _, w in lobby.pick(refs, 2, False, 512.0, count))
            self.assertAlmostEqual(total, min(count, len(refs)))

    def test_the_order_of_the_file_decides_nothing(self):
        refs = lobby_vectors.tied()
        for count in (1, 2):
            first = lobby.predict(refs, self.curves, 6, True, 1024.0, count=count)
            for order in itertools.permutations(refs):
                self.assertEqual(lobby.predict(list(order), self.curves, 6, True, 1024.0, count=count), first)

    def test_a_whole_game_is_paced_by_its_lowest_advertised_speed(self):
        # beats that take 150 ms advertise -2, but where they are different players' no player may advertise that
        beats = [150.0] * 2000
        own = lobby.evaluate(beats, m.advertised_speeds(beats), 0, 500.0)["throughput"]
        paced = lobby.evaluate(beats, [0] * len(beats), 0, 500.0)["throughput"]
        self.assertAlmostEqual(paced, 2 / 3, delta=0.002)
        self.assertAlmostEqual(own, 0.631, delta=0.002)

    def test_one_queue_of_the_slowest_beats_agrees_with_every_client_run_separately(self):
        for ref in self.refs:
            beats = [lobby.predict_beats(ref, c) for c in self.curves]
            speeds = [m.advertised_speeds(b) for b in beats]
            one = m.throughput(
                [max(b) for b in zip(*beats)], 0, follow_speed=True, speeds=[min(s) for s in zip(*speeds)]
            )
            self.assertAlmostEqual(one, m.game_throughput(beats, 0), delta=0.001)

    def test_game_is_its_slowest_player(self):
        out = lobby.predict(self.refs, self.curves, 6, True, 1024.0)
        self.assertEqual(out["references"], 2)
        fast, slow = out["players"]
        self.assertLessEqual(fast["p99"], slow["p99"])
        self.assertEqual(out["game"]["share"], max(fast["share"], slow["share"]))
        self.assertLessEqual(out["game"]["throughput"], min(fast["throughput"], slow["throughput"]) + 1e-9)

    def test_requested_speed_caps_the_middle_speed(self):
        out = lobby.predict(self.refs, self.curves[:1], 2, False, 512.0, requested=3)
        self.assertEqual(out["players"][0]["speed"], 3)

    def test_lowest_held_needs_a_whole_window(self):
        # -5 lasts 20 beats, less than the window, so the lowest speed held is the -2 around it
        self.assertEqual(lobby.lowest_held([0] * 50 + [-2] * 150 + [-5] * 20 + [0] * 100), -2)
        # shorter than the window, the series is one window
        self.assertEqual(lobby.lowest_held([-3] * 50 + [-1] + [-3] * 40), -1)
        self.assertIsNone(lobby.lowest_held([]))

    def test_the_median_speed_is_not_one_the_game_held(self):
        # -3 on every other beat: the median, but never for two beats in a row
        speeds = [-3, 0] * 500
        out = lobby.evaluate([100.0] * len(speeds), speeds, 0, 500.0)
        self.assertEqual((out["speed"], out["lowest"], out["slow"]), (-3, 0, -1.0))

    def test_one_game_slowing_down(self):
        speeds = [5] * 300 + [-3] * 200 + [5] * 500
        out = lobby.evaluate([50.0] * len(speeds), speeds, 0, 500.0)
        self.assertEqual((out["speed"], out["lowest"]), (0, -3))
        self.assertAlmostEqual(out["below"], 0.2)
        self.assertAlmostEqual(out["slow"], 0.5)
        self.assertAlmostEqual(out["slow"] / out["minutes"], 0.3)
        short = lobby.evaluate([50.0] * 50, [-3] * 50, 0, 500.0)
        self.assertEqual((short["speed"], short["lowest"], short["slow"]), (-3, -3, -1.0))

    def test_slowed_games_take_the_middle_of_two(self):
        def outcome(below, slow):
            return {
                "speed": 0,
                "lowest": -1,
                "below": below,
                "slow": slow,
                "minutes": 10.0,
                "throughput": 1.0,
                "p99": 50.0,
                "weight": 1.0,
            }

        out = lobby.aggregate([outcome(0.2, 2.0), outcome(0.4, 6.0), outcome(0.0, -1.0)], False)
        self.assertAlmostEqual(out["below"], 0.3)
        self.assertAlmostEqual(out["slow_at"], 0.4)
        self.assertEqual(out["lowest"], -1)

    def test_a_curve_measured_to_fewer_units_is_marked(self):
        short = lobby.GameCurve(lobby_vectors.CURVES[0][0][:3], 3.0, 4e-8)
        out = lobby.predict(self.refs, [short], 6, True, 1024.0, count=1)
        self.assertTrue(out["players"][0]["beyond"])


class Calibration(unittest.TestCase):
    def test_every_prediction_is_in_one_bin(self):
        rows = [{"share": k / 10} for k in range(11)]
        bins = lobby.calibration_bins(rows)
        self.assertEqual(
            [[round(10 * r["share"]) for r in b] for b in bins], [[0, 1], [2, 3], [4, 5], [6, 7], [8, 9, 10]]
        )

    def test_a_share_with_rounding_stays_in_its_bin(self):
        self.assertEqual(len(lobby.calibration_bins([{"share": 0.6 - 1e-16}, {"share": 0.1 + 0.5}])[3]), 2)


class Making(unittest.TestCase):
    def test_a_replay_without_a_winner_is_whole_when_its_last_beat_was_played(self):
        self.assertTrue(lobby.played_whole({"ended": True, "last_beat": 10, "length": 5000}))
        self.assertTrue(lobby.played_whole({"ended": False, "last_beat": 38942, "length": 38940}))
        self.assertFalse(lobby.played_whole({"ended": False, "last_beat": 20000, "length": 38940}))

    def test_the_armies_are_the_replay_headers(self):
        # the vault counts two players and names no AI mod; the header has four armies, two of them AI
        series = m.Series(
            {
                "id": 1,
                "players": 2,
                "m28": None,
                "game": {"armies": 4, "ai_armies": 2, "map_size": [512.0, 512.0]},
                "load": [[0, 1, 1, 10, 20, 1000.0]],
                "gc": [[1000000, 4.0, 1.0, 0.0]],
                "dispatch": [[1, 1, 3000.0, 0, 0], [2, 2, 9000.0, 1, 0]],
            }
        )
        ref = lobby.reference_of(series, self.CurvePc())
        self.assertEqual((ref.players, ref.ai, ref.map_size, ref.collected), (4, True, 512.0, [0, 1]))
        self.assertEqual(ref.ratio, [1.5, 2.0])

    class CurvePc:
        @staticmethod
        def dispatch(_units):
            return 2.0

    def test_the_sample_is_fixed_and_looks_at_no_game(self):
        refs = [lobby.Reference(27000000 + k, 2, False, 512.0, 1000, [1.0], [0], [k], [1.0]) for k in range(40)]
        ids = [r.id for r in lobby.sample(refs, 10)]
        self.assertEqual(len(set(ids)), 10)
        self.assertEqual([r.id for r in lobby.sample(refs[::-1], 10)], ids)
        for k, ref in enumerate(refs):
            ref.units = [40 - k]
        self.assertEqual([r.id for r in lobby.sample(refs, 10)], ids)
        self.assertEqual(len(lobby.sample(refs, 0)), 40)


if __name__ == "__main__":
    unittest.main()
