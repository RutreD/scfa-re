# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
"""What convert.py makes of a player's orders and units (python -m unittest discover -s tools/neural-bot)."""

import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import obs
from convert import SCRIPT_ORDER, Converter, lua_markers, playable_area

GAME = {"id": 1, "map": "", "armies": [{"army": 0, "team": 2}, {"army": 1, "team": 3}]}
TABLE = {
    "slots": {"acu": {"Teleporter": "Back"}},
    "toggles": {"radar": [3]},
    "fuel_time": {"plane": 500},
}


def converter(version=4):
    return Converter({"army": 0, "version": version}, GAME, {"name": "map"}, {}, 20, TABLE)


def own(uid=1, bp="tank", x=10.0, busy=0, work=0.0, state=None):
    row = [uid, bp, x, 0.0, 20.0, 100.0, 100.0, 1.0, busy, work]
    return row if state is None else [*row, state]


def seen(conv, *rows, beat=20):
    return conv.observation({"beat": beat, "own": list(rows)})["units"]


class Maps(unittest.TestCase):
    def test_the_first_marker_keeps_its_name(self):
        marker = """['%s'] = {
                    ['type'] = STRING( '%s' ),
                    ['position'] = VECTOR3( %d.5, 20.0, 40.5 ),
                },
                """
        save = "['_MASTERCHAIN_'] = {\n Markers = {\n" + marker % ("ARMY_1", "Blank Marker", 30)
        save += marker % ("Mass 01", "Mass", 50) + "},\n},\n"
        expected = {"ARMY_1": ("Blank Marker", 30.5, 40.5), "Mass 01": ("Mass", 50.5, 40.5)}
        self.assertEqual(lua_markers(save), expected)

    def test_the_area_the_script_plays_on(self):
        area = "['%s'] = {\n ['rectangle'] = RECTANGLE( %s ),\n},\n"
        save = area % ("AREA_1", "4, 56, 252, 200") + area % ("AREA_2", "0.5, 8, 200, 250")
        save += area % ("AREA_3", "0, 0, 0, 0")
        play = "ScenarioFramework.SetPlayableArea(%s , false)\n"
        for script, expected in (
            (play % "'AREA_1'", [4, 56, 252, 200]),
            (play % "'AREA_1'" + play % "'AREA_2'", [0, 8, 252, 250]),
            ("--" + play % "'AREA_1'", None),
            (play % "'AREA_3'", None),
            (play % "'AREA_9'", None),
            ("", None),
        ):
            self.assertEqual(playable_area(save, script), expected, script)
        self.assertEqual(playable_area(area % ("AREA_1", "1, 2, 3, 4"), play % "area"), [1, 2, 3, 4])


class Orders(unittest.TestCase):
    def test_attack_move_is_one_order(self):
        place = {"ground": [30.0, 1.0, 40.0]}
        orders = converter().orders(
            [
                {"op": "issue", "cmd": 7, "b": 3, "units": [1], "type": "Script", "clear": True, "target": place},
                {"op": "callback", "name": "AttackMove", "b": 3, "units": [1], "args": {"Clear": True}},
            ]
        )
        self.assertEqual([o["type"] for o in orders if o["type"] != "clear"], ["attack_move"])
        self.assertEqual(orders[-1]["pos"], [30.0, 40.0])

    def test_an_order_taken_back_at_once_is_none(self):
        move = {"op": "issue", "cmd": 7, "b": 3, "units": [1], "type": "Stop"}
        self.assertEqual(converter().orders([move, {"op": "count", "cmd": 7, "delta": -1, "b": 4}]), [])
        self.assertEqual(len(converter().orders([move, {"op": "count", "cmd": 7, "delta": 1, "b": 4}])), 1)

    def test_an_enhancement_keeps_its_name(self):
        order = {"op": "issue", "cmd": 7, "b": 3, "units": [1], "type": "Script"}
        lua = {"TaskName": "EnhanceTask", "Enhancement": "Teleporter"}
        self.assertEqual([o.get("name") for o in converter().orders([dict(order, lua=lua)])], ["Teleporter"])
        self.assertEqual(converter(3).orders([order]), [])  # format 3 has no name

    def test_switches(self):
        conv = converter()
        info = {"op": "info", "b": 3, "unit": 1}
        pause = dict(info, key="SetPaused", value="true")
        orders = conv.orders([pause, pause, dict(info, key="ToggleScriptBit", value="3")])
        self.assertEqual([o["type"] for o in orders], ["pause", "toggle"])


class Views(unittest.TestCase):
    def test_idle_with_the_orders_known(self):
        conv = converter()
        idle = [u["idle"] for u in seen(conv, own(1), own(2, state={"order": 2}), own(3, state={"fire": 2}))]
        self.assertEqual(idle, [True, False, True])

    def test_idle_from_what_moves_in_format_3(self):
        conv = converter(3)
        seen(conv, own(1), own(2))
        idle = [u["idle"] for u in seen(conv, own(1), own(2, x=12.0), own(3, work=0.4))]
        self.assertEqual(idle, [True, False, False])

    def test_state_fields(self):
        state = {"cargo": 3, "heading": 1.57, "made": [2.0, 0.0], "used": [0.0, 25.0], "bits": 8, "fuel": 0.5}
        radar, plane = seen(converter(), own(1, "radar", state=state), own(2, "plane", state=state))
        self.assertEqual((radar["cargo"], radar["heading"]), (3, 1.57))
        self.assertEqual((radar["pm"], radar["pe"], radar["cm"], radar["ce"]), (2.0, 0.0, 0.0, 25.0))
        self.assertEqual((radar["toggles"], radar["toggles_on"]), ([3], [3]))
        self.assertEqual(plane["fuel_use_time"], 500)

    def test_an_enhancement_counts_once_it_is_finished(self):
        conv = converter()
        lua = {"TaskName": "EnhanceTask", "Enhancement": "Teleporter"}
        conv.orders([{"op": "issue", "cmd": 7, "b": 3, "units": [1], "type": "Script", "lua": lua}])
        for work in (0.5, 0.95):
            conv.watch_enhancements({"own": [own(1, "acu", work=work, state={"order": SCRIPT_ORDER})]})
        self.assertNotIn("enh", seen(conv, own(1, "acu", state={}))[0])
        conv.watch_enhancements({"own": [own(1, "acu", state={})]})
        self.assertEqual(seen(conv, own(1, "acu", state={}))[0]["enh"], ["Teleporter"])


WRECK = 0x2FF00007  # a prop's id, and what a reclaim order names


class Team(unittest.TestCase):
    def step(self, conv, *lines):
        for line in lines:
            conv.watch_team(line)
        return conv.observation(dict(lines[-1], beat=20))

    def test_a_wreck_keeps_the_id_a_reclaim_order_names(self):
        conv = converter(5)
        view = self.step(conv, {"props": {"add": [[WRECK, 10.0, 20.0, 81.0]]}})
        order = {"op": "issue", "cmd": 7, "b": 21, "units": [1], "type": "Reclaim", "target": {"entity": WRECK}}
        self.assertEqual(view["props"]["add"][0]["mass"], 81.0)
        self.assertEqual(conv.orders([order])[0]["target"], view["props"]["add"][0]["id"])
        self.assertEqual(conv.orders([dict(order, at=[10.0, 20.0])])[0]["pos"], [10.0, 20.0])
        self.assertEqual(self.step(conv, {"props": {"gone": [WRECK]}})["props"], {"add": [], "gone": [order_id(conv)]})
        self.assertNotIn("props", self.step(conv, {}))

    def test_lines_between_two_steps_count(self):
        lines = {"nuke": [[1]], "vision": "0", "radar": "8"}, {"nuke": [[0, 5.0, 6.0]], "vision": "f"}
        view = self.step(converter(5), *lines)
        self.assertEqual(view["launches"], [{"army": 2}, {"army": 1, "pos": [5.0, 6.0]}])
        self.assertEqual((view["vision"], view["radar"]), ("f", "8"))

    def test_an_allys_economy(self):
        eco = {"stored": [100.0, 2000.0], "income": [1.0, 20.0]}
        mine, ally = self.step(converter(5), {"eco": eco, "allies": {"1": eco}, "out": [1]})["armies"]
        self.assertEqual((ally["eco"]["mass"]["stored"], ally["eco"]["energy"]["income"]), (100.0, 200.0))
        self.assertEqual((mine.get("out"), ally.get("out")), (None, True))


def order_id(conv):
    return conv.unit_ref(WRECK)


class Check(unittest.TestCase):
    def problems(self, *samples, started=True):
        header = {"version": 5, "army": 0}
        corner = "8" + "0" * (obs.VISION_CELLS**2 // 4 - 1)  # the map's top left cell
        first = {"beat": 0, "size": [640, 640], "vision": corner, "water": "0" * len(corner), "team": [0, 2]}
        first["props"] = {"add": [[1, 600.0, 600.0, 20.0]]}
        between = [{"beat": 10}] if started else []
        return obs.check(header, [first, *between, *samples], {"end": True}, None)

    def test_a_recording_cut_short(self):
        self.assertEqual(len(obs.check({"version": 5, "army": 0}, [], None, None)), 1)

    def test_a_wreck_out_of_sight(self):
        self.assertEqual(self.problems({"beat": 20, "props": {"add": [[2, 5.0, 5.0, 20.0]]}}), [])
        self.assertEqual(len(self.problems({"beat": 20, "props": {"add": [[2, 300.0, 5.0, 20.0]]}})), 1)
        self.assertEqual(len(self.problems({"beat": 20, "props": {"gone": [1]}})), 1)
        self.assertEqual(len(self.problems({"beat": 20, "props": {"gone": [3]}})), 1)

    def test_a_wreck_under_water_needs_the_sight_there(self):
        self.assertEqual(len(self.problems({"beat": 20, "props": {"add": [[2, 5.0, 5.0, 20.0, 1]]}})), 1)

    def test_the_first_sample_past_the_start_still_has_the_maps_props(self):
        later = {"beat": 50, "props": {"add": [[2, 300.0, 5.0, 20.0]]}}
        self.assertEqual(self.problems(later, started=False), [])

    def test_only_the_team_tells(self):
        for allowed in ({"allies": {"2": {}}}, {"pings": [[2, "move", 1.0, 1.0]]}, {"nuke": [[2, 5.0, 6.0], [1]]}):
            self.assertEqual(self.problems({"beat": 20, **allowed}), [], allowed)
        for leak in (
            {"allies": {"1": {}}},
            {"allies": {"0": {}}},
            {"pings": [[1, "move", 1.0, 1.0]]},
            {"nuke": [[1, 5.0, 6.0]]},
            {"fog": False},
        ):
            self.assertEqual(len(self.problems({"beat": 20, **leak})), 1, leak)


if __name__ == "__main__":
    unittest.main()
