"""lobby_vectors.py: the expected values of tests/sim/SimSpeedPredictTests.cpp, from lobby.py on the synthetic games
that test builds. Run it after changing the model in either place and paste its output into the test.

usage: lobby_vectors.py
"""
import math
import struct

import lobby
import simspeed as m


def f32(x):
    return struct.unpack("f", struct.pack("f", x))[0]


def synthetic():
    """The test's two references, with the floats the C++ side stores."""
    a_beats, b_beats = 1200, 1500
    a = lobby.Reference(
        "1001", 2, False, 512.0, 1000,
        [f32(0.9 + 0.3 * math.sin(t * 0.05) + (2.5 if t % 311 == 0 else 0.0)) for t in range(a_beats)],
        [1 if t % 70 == 69 else 0 for t in range(a_beats)],
        [f32(50.0 + 8.0 * j) for j in range(a_beats // 10)],
        [f32(20000.0 + 300.0 * j) for j in range(a_beats // 10)])
    b = lobby.Reference(
        "1002", 6, True, 1024.0, 1500,
        [f32(1.1 + 0.2 * math.cos(t * 0.013)) for t in range(b_beats)],
        [1 if t % 68 == 30 else 0 for t in range(b_beats)],
        [f32(100.0 + 40.0 * j) for j in range(b_beats // 10)],
        [f32(40000.0 + 900.0 * j) for j in range(b_beats // 10)])
    return [a, b]


def tied():
    """The synthetic games and one as similar to a 6-army AI game as 1002, on which every beat takes 1.6 times as
    long."""
    a, b = synthetic()
    c = lobby.Reference("1003", 6, True, 1024.0, 1500, [f32(1.6 * r) for r in b.ratio], b.collected, b.units, b.heap_kb)
    return [a, b, c]


CURVES = [
    ([(12, 0.8), (510, 6.4), (1510, 10.6), (3010, 20.9), (5010, 44.9), (8010, 58.2)], 3.0, 4e-8),
    ([(12, 1.5), (510, 14.0), (1510, 13.0), (3010, 46.0), (5010, 99.0), (8010, 140.0)], 5.0, 9e-8),
]


def main():
    refs = synthetic()
    curves = [lobby.GameCurve(steps, c, k) for steps, c, k in CURVES]
    print("// curve values")
    for u in (0, 12, 300, 1000, 1510, 2000, 9000):
        print("  EXPECT_NEAR(slow(%d), %.9f, 1e-6);" % (u, curves[1](u)))
    beats = lobby.predict_beats(refs[1], curves[1])
    speeds = m.advertised_speeds(beats)
    print("// reference 1002 on the slow curve")
    print("  sum %.6f, beat 0 %.9f, beat 777 %.9f, beat 1499 %.9f" % (sum(beats), beats[0], beats[777], beats[1499]))
    print("  speeds sum %d, speed 30 %d, speed 1499 %d" % (sum(speeds), speeds[30], speeds[1499]))
    for req in (0, 5):
        print("  throughput(req %d) %.9f" % (req, m.throughput(beats, req, lag_ms=500.0, follow_speed=True)))
    print("  throughput(lag 0) %.9f" % m.throughput(beats, 0, lag_ms=0.0, follow_speed=True))
    print("  p99 %.9f" % m.quantile(beats, 0.99))
    for game in ((6, True, 1024.0, 0), (2, False, 512.0, 3)):
        out = lobby.predict(refs, curves, game[0], game[1], game[2], requested=game[3], lag=500.0, count=10)
        print("// predict", game)
        for name, p in [("player 0", out["players"][0]), ("player 1", out["players"][1]), ("game", out["game"])]:
            print("  %s: speed %d throughput %.9f p99 %.9f share %.6f from %.6f to %.6f lowest %d below %.9f "
                  "slow_at %.9f beyond %s" % (name, p["speed"], p["throughput"], p["p99"], p["share"], p["from"],
                                             p["to"], p["lowest"], p["below"], p["slow_at"], p["beyond"]))
    out = lobby.predict(tied(), curves, 6, True, 1024.0, count=1)["players"][1]
    print("// tied(), count 1, player 1:", " ".join("%s %.9g" % kv for kv in out.items()))
    print(
        "// slowest beats at 150 ms: paced by +0 %.9f, by their own speed %.9f"
        % (
            m.throughput([150.0] * 2000, 0, follow_speed=True, speeds=[0] * 2000),
            m.throughput([150.0] * 2000, 0, follow_speed=True),
        )
    )
    print(
        "// pick",
        lobby.pick(refs, 6, True, 1024.0, 1),
        lobby.pick(refs, 2, False, 512.0, 1),
        lobby.pick(refs, 4, False, 1024.0, 2),
    )
    print(
        "// encode",
        lobby.encode_ratio(1.0),
        lobby.encode_ratio(0.5),
        lobby.encode_ratio(2.0),
        "%.9f" % lobby.decode_ratio(lobby.encode_ratio(1.37)),
    )


if __name__ == "__main__":
    main()
