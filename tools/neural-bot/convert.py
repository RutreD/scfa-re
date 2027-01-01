#!/usr/bin/env python3
"""Turns --bot-obs files into training recordings in faf-neural-ai's format (github.com/Juliansgith/faf-neural-ai,
ai/python/fa_env/record.py), so its encoder and trainers read human games.

    python tools/neural-bot/convert.py --obs DIR --manifest manifest.jsonl --maps DIR [--maps DIR ...] --out DIR
                                       [--every 20] [--blueprints blueprints.json.gz] [--only ID_ARMY,...]

One input file <id>_<army>.jsonl(.gz) (src/headless/BotObservation.cpp, formats 3 to 5) gives one output file
<id>_a<army+1>.jsonl.gz: a "hello" line (map, armies, the player's rating in "meta"), a "step" line every --every
beats with the army's view, and an "end" line. A step's "sent" holds the orders the player gave after that view and
up to the next step: a command tagged beat b ran in beat b, so the view of beat s < b doesn't show it yet.

What the player didn't see doesn't go in:
  - contact ids are replaced by anonymous numbers in order of first sight. A blip's own id carries its source army
    in bits 20+ (src/moho/sim/ReconBlip.cpp:136-140); the owner is given only where the file gives it (the UI shows
    the strategic icon in the owner's colour);
  - player names (the "info" rows' CustomName) and chat callbacks are dropped.

FAF's attack-move is a script order that holds the place, then the sim callback "AttackMove"; the two become one
attack_move. An order taken back (count -1, dequeue) in the step it was given is left out.

Format 4 adds an own unit's orders, queue and state, and an enhancement's name. The game has no "installed" field: with
--blueprints (its enhancements' slots) an enhancement counts as installed once its order leaves the front of the queue
with the work at 90 % or more. Format 3 files have none of these; their enhancement orders are skipped.

Format 5 adds what the team sees and shares (src/headless/BotTeamView.h). A step's "obs" then has, each only when there
is something to tell since the step before: "props" {"add": [{id, x, z, mass}], "gone": [id]} with anonymous ids (a
reclaim order names the same ones), "vision", "water", "radar", "sonar" and "omni" (what the team's sight and sensors
cover, 64 rows of 64 bits as hex), "launches" [{army, pos?}] of nukes, "pings" [{army, type, pos}] of allies; and in
"armies" an ally's "eco", and "out" for one that lost. A game without fog of war is refused: its player saw everything.

Not converted yet (counted in the summary): later cancellations, retargets, the repeat switch, and callbacks that give
orders of their own (RingWithStorages, DistributeOrders, Rebuild).

Armies are 0-based here and in the input; faf-neural-ai counts from 1 (ARMY_1), so "index" and "army" add 1.
Pure Python (runs in the batch container, which has no numpy).
"""

import argparse
import collections
import gzip
import json
import os
import re
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "scenarios", "water-levels"))
from scmap import ScMap  # noqa: E402  (tools/scenarios/water-levels/scmap.py)

FORMAT_VERSIONS = (3, 4, 5)
SCRIPT_ORDER = 28  # EUnitCommandType UNITCOMMAND_Script: an enhancement's order
ENHANCED_WORK = 0.9  # the last work progress seen (every second) of an enhancement that finished
FIRE_STATES = {"ReturnFire": 0, "HoldFire": 1, "HoldGround": 2}
HEIGHTMAP_N = 64          # faf-neural-ai's hello sends a 64x64 terrain and water surface
LOS_NOW, LOS_EVER, KNOWN_FAKE, MAP_WIDE = 0x08, 0x10, 0x20, 0x100
PICTURES = ("vision", "water", "radar", "sonar", "omni")  # what the team covers
# contact row: [id, bp|null, icon|null, generic, x, y, z, flags, health|null, maxHealth|null, army|null]
C_ID, C_BP, C_ICON, C_GENERIC, C_X, C_Y, C_Z, C_FLAGS, C_HEALTH, C_MAXHEALTH, C_ARMY = range(11)

# EUnitCommandType name (src/moho/command/SSTICommandIssueData.h) -> (order type, argument kind), as
# faf-neural-ai's fa_train/replay_orders.py maps the same commands from the replay stream.
ORDERS = {
    "Stop": ("stop", None), "Move": ("move", "pos"), "FormMove": ("move", "pos"), "Dive": ("dive", None),
    "BuildSiloTactical": ("silo_build", None), "BuildSiloNuke": ("silo_build_nuke", None),
    "BuildFactory": ("factory_build", "bp"), "BuildMobile": ("build", "pos+bp"),
    "BuildAssist": ("guard", "target"), "Guard": ("guard", "target"), "AssistCommander": ("guard", "target"),
    "Attack": ("attack", "target"), "FormAttack": ("attack", "target"), "Nuke": ("nuke", "pos"),
    "Tactical": ("tactical", "target"), "Patrol": ("patrol", "pos"), "FormPatrol": ("patrol", "pos"),
    "Reclaim": ("reclaim", "target"), "Repair": ("repair", "target"), "Capture": ("capture", "target"),
    "TransportLoadUnits": ("transport_load", "target"), "TransportUnloadUnits": ("transport_unload", "pos"),
    "TransportUnloadSpecificUnits": ("transport_unload", "pos"), "Upgrade": ("upgrade", "bp"),
    "OverCharge": ("overcharge", "target"), "AggressiveMove": ("attack_move", "pos"),
    "FormAggressiveMove": ("attack_move", "pos"),
}
FACTORY_RALLY = {"Move", "FormMove", "AggressiveMove", "FormAggressiveMove", "Patrol"}


# The header's format name; recordings made before 2026-12-08 say faf-bot-obs.
OBS_FORMATS = ("scfa-bot-obs", "faf-bot-obs")

def open_text(path):
    return gzip.open(path, "rt", encoding="utf-8") if path.endswith(".gz") else open(path, encoding="utf-8")


# ---------------------------------------------------------------------------------------------- map
def find_map_folder(roots, scmap_path):
    """The folder of '/maps/<folder>/<name>.scmap' under any of the roots (names compared lowercased)."""
    parts = [p for p in scmap_path.replace("\\", "/").split("/") if p]
    folder = parts[1].lower() if len(parts) >= 3 else None
    for root in roots:
        if folder and os.path.isdir(root):
            for name in os.listdir(root):
                if name.lower() == folder:
                    return os.path.join(root, name)
    return None


def lua_markers(save_text):
    """{marker name: (type, x, z)} from a _save.lua's markers."""
    out = {}
    # A marker's table holds no other table; the first one would otherwise go by the name of the table around it.
    for m in re.finditer(r"\['([^']+)'\]\s*=\s*\{([^{}]*)\}", save_text):
        body = m.group(2)
        kind = re.search(r"\['type'\]\s*=\s*STRING\(\s*'([^']*)'", body)
        pos = re.search(r"\['position'\]\s*=\s*VECTOR3\(\s*([-\d.eE]+)\s*,\s*([-\d.eE]+)\s*,\s*([-\d.eE]+)", body)
        if kind and pos:
            out[m.group(1)] = (kind.group(1), float(pos.group(1)), float(pos.group(3)))
    return out


def playable_area(save_text, script_text):
    """[x0, z0, x1, z1] around every area the map's script plays on, or None for the whole map. A map that grows
    during the game gets its largest area, so no order a player could give lies outside."""
    number = r"\s*([-\d.eE]+)\s*"
    rectangle = r"\['(AREA_\w+)'\]\s*=\s*\{[^{}]*?RECTANGLE\(" + ",".join([number] * 4)
    areas = {name: [float(v) for v in corners] for name, *corners in re.findall(rectangle, save_text)}
    code = re.sub(r"--\[\[.*?\]\]|--[^\n]*", "", script_text, flags=re.DOTALL)
    names = [n.strip(" '\"") for n in re.findall(r"SetPlayableArea\(([^,)]*)", code)]
    if any(not n.startswith("AREA_") for n in names):
        names = list(areas)  # chosen while the game runs
    used = [areas.get(n, [0, 0, 0, 0]) for n in names]
    if not used or any(x1 <= x0 or z1 <= z0 for x0, z0, x1, z1 in used):
        return None
    return [int(f(corner)) for f, corner in zip((min, min, max, max), zip(*used))]


def map_info(folder):
    """faf-neural-ai's hello "map": size, playable rect, a 64x64 terrain and water surface, deposits; plus the
    start markers {ARMY_n: (x, z)}."""
    files = {n.lower(): os.path.join(folder, n) for n in os.listdir(folder)}
    scenario = open(next(p for n, p in files.items() if n.endswith("_scenario.lua")), encoding="latin1").read()
    size = re.search(r"size\s*=\s*\{\s*(\d+)\s*,\s*(\d+)", scenario)
    width, height = (int(size.group(1)), int(size.group(2))) if size else (None, None)
    name = re.search(r"name\s*=\s*['\"]([^'\"]*)", scenario)
    save = open(next(p for n, p in files.items() if n.endswith("_save.lua")), encoding="latin1").read()
    markers = lua_markers(save)
    deposits = [{"type": "mass" if kind == "Mass" else "hydrocarbon", "x": x, "z": z}
                for kind, x, z in markers.values() if kind in ("Mass", "Hydrocarbon")]
    starts = {name_: (x, z) for name_, (kind, x, z) in markers.items() if re.fullmatch(r"ARMY_\d+", name_)}
    script_file = next((p for n, p in files.items() if n.endswith("_script.lua")), None)
    playable = None
    if script_file:
        with open(script_file, encoding="latin1") as f:
            playable = playable_area(save, f.read())
    heightmap = None
    scmap_file = next((p for n, p in files.items() if n.endswith(".scmap")), None)
    if scmap_file:
        m = ScMap(bytearray(open(scmap_file, "rb").read()))
        w1, h1 = m.width + 1, m.height + 1
        words = m.heights()
        enabled, levels = m.water()
        level = levels[0]                                # surface elevation (then deep, abyss)
        terrain, surface = [], []
        for gz in range(HEIGHTMAP_N):
            z = min(h1 - 1, int((gz + 0.5) * h1 / HEIGHTMAP_N))
            for gx in range(HEIGHTMAP_N):
                x = min(w1 - 1, int((gx + 0.5) * w1 / HEIGHTMAP_N))
                t = round(words[z * w1 + x] * m.height_scale, 2)
                terrain.append(t)
                surface.append(max(t, round(level, 2)) if enabled else t)
        heightmap = {"n": HEIGHTMAP_N, "terrain": terrain, "surface": surface}
        width, height = width or m.width, height or m.height
    return {"name": name.group(1) if name else os.path.basename(folder), "width": width, "height": height,
            "playable": playable or [0, 0, width, height], "deposits": deposits, "heightmap": heightmap}, starts


# ---------------------------------------------------------------------------------------------- one game
class Converter:
    def __init__(self, header, game, hello_map, starts, every, table=None):
        table = table or {}
        self.slots = table.get("slots", {})  # {unit blueprint: {enhancement: slot}}
        self.fuel_time = table.get("fuel_time", {})  # {unit blueprint: flight time in seconds}
        self.toggles = table.get("toggles", {})  # {unit blueprint: [script bits its player can switch]}
        self.installed = {}  # own unit id -> {slot: enhancement}
        self.enhancing = {}  # own unit id -> [enhancements ordered, not started or done]
        self.last_state = {}  # own unit id -> (front order, work)
        self.last_place = {}  # own unit id -> where the last observation saw it
        self.paused = set()  # own units the player's orders paused
        self.team = {}  # what the lines since the last step told of the team, by format 5's names
        self.army = header["army"]  # 0-based
        self.version = header["version"]
        self.me = self.army + 1
        self.every = every
        self.counts = collections.Counter()
        self.anon = {}                                   # contact id -> anonymous number
        players = {a["army"]: a for a in game["armies"]}
        mine = players.get(self.army, {})
        armies = []
        for a in game["armies"]:
            if a["army"] == self.army:
                relation = "self"
            elif mine.get("team") not in (None, 1) and a.get("team") == mine.get("team"):
                relation = "ally"                        # FAF's team 1 is "no team"
            else:
                relation = "enemy"
            start = starts.get("ARMY_%d" % int(a["start"])) if a.get("start") else None
            armies.append({"index": a["army"] + 1, "relation": relation, "civilian": False,
                           "name": "ARMY_%d" % (a["army"] + 1), "faction": a.get("faction"),
                           "start": list(start) if start else None, "brainType": "Human"})
        self.relation = {a["index"]: a["relation"] for a in armies}
        # The ratings the lobby showed (displayed rating = MEAN - 3 DEV, and the rated-game count): the skill a
        # rating-conditioned policy is asked to play at. faf-neural-ai itself ignores the key.
        enemies = [players[a["index"] - 1].get("rating") for a in armies if a["relation"] == "enemy"]
        enemies = [r for r in enemies if r is not None]
        self.hello = {"map": hello_map, "armies": armies, "config": {"omniscient": False, "armies": [self.me]},
                      "skill": {"rating": mine.get("rating"), "games": mine.get("games"),
                                "enemy_rating": round(sum(enemies) / len(enemies), 1) if enemies else None}}
        self.meta = {"source": "faf-replay", "replay": game["id"], "me": self.me, "decision_ticks": every,
                     # no "label_source": to faf-neural-ai's encoder (tools_bc.encode_game) that key means a teacher
                     # labelled the steps; without it the labels come from the player's own orders in "sent"
                     "map": hello_map.get("name"),
                     "rating": mine.get("rating"), "mean": mine.get("mean"), "dev": mine.get("dev"),
                     "games": mine.get("games"), "faction": mine.get("faction"),
                     "ratings": {str(a["army"] + 1): a.get("rating") for a in game["armies"]}}

    def anon_id(self, raw):
        if raw not in self.anon:
            self.anon[raw] = 0x7000000 + len(self.anon)   # never an own unit's id (own ids carry the army bits)
        return str(self.anon[raw])

    def unit_ref(self, raw):
        """An entity a command names: an own unit by its id, anything else by its anonymous contact id."""
        return str(raw) if ((raw >> 20) & 0xFF) == self.army and raw >> 28 == 0 else self.anon_id(raw)

    def watch_team(self, sample):
        """Every recorded line, also between two steps: what it tells of the team (format 5)."""
        props = sample.get("props", {})
        if props:
            changed = self.team.setdefault("props", {})  # prop id -> its row, or None once gone
            changed.update((row[0], row) for row in props.get("add", []))
            for raw in props.get("gone", []):
                changed[raw] = None
        self.team.update((key, sample[key]) for key in PICTURES if key in sample)
        for key in ("nuke", "pings"):
            self.team.setdefault(key, []).extend(sample.get(key, []))

    def team_view(self):
        """What the team learnt since the last step, under the names of a step's "obs"."""
        out, team, self.team = {}, self.team, {}
        if team.get("props"):
            rows = team["props"].items()
            out["props"] = {
                "add": [{"id": self.anon_id(r), "x": p[1], "z": p[2], "mass": p[3]} for r, p in rows if p],
                "gone": [self.anon_id(r) for r, p in rows if not p],
            }
        out.update((key, team[key]) for key in PICTURES if key in team)
        if team.get("nuke"):
            out["launches"] = [
                {"army": n[0] + 1, "pos": n[1:]} if len(n) > 1 else {"army": n[0] + 1} for n in team["nuke"]
            ]
        if team.get("pings"):
            out["pings"] = [{"army": p[0] + 1, "type": p[1], "pos": p[2:]} for p in team["pings"]]
        return out

    def observation(self, sample):
        units, places = [], {}
        for r in sample.get("own", []):
            uid, bp, x, y, z, hp, maxhp, frac, busy, work = r[:10]
            unit = {
                "id": uid,
                "army": self.me,
                "bp": bp,
                "x": x,
                "y": y,
                "z": z,
                "hp": hp,
                "maxhp": maxhp,
                "frac": frac,
                "work": work,
            }
            if self.version >= 4:
                state = r[10] if len(r) > 10 else {}
                unit["idle"] = not (busy or "order" in state)
                self.own_state(unit, state)
            else:  # "busy" is a script's mark, not "has an order"
                unit["idle"] = not (busy or work or self.last_place.get(uid, (x, z)) != (x, z))
            places[uid] = (x, z)
            units.append(unit)
        self.last_place = places
        for r in sample.get("contacts", []):
            flags = r[C_FLAGS]
            army = r[C_ARMY] + 1 if r[C_ARMY] is not None else None
            d = {"id": int(self.anon_id(r[C_ID])), "army": army, "x": r[C_X], "y": r[C_Y], "z": r[C_Z]}
            if r[C_BP] is None:
                d["radar"] = True                        # type unknown: a radar, sonar or omni contact
            else:
                d["bp"] = r[C_BP]
                if r[C_HEALTH] is not None:
                    d["hp"], d["maxhp"] = r[C_HEALTH], r[C_MAXHEALTH]
                elif not (flags & (LOS_NOW | MAP_WIDE)):
                    d["ghost"] = True                    # remembered from an earlier sighting
            units.append(d)

        def resource(eco, i):
            pick = lambda key: (eco.get(key) or [0.0, 0.0])[i]  # noqa: E731
            return {"stored": pick("stored"), "max": pick("max") or None, "income": pick("income") * 10.0,
                    "requested": pick("requested") * 10.0, "usage": pick("spent") * 10.0}

        armies = [{"index": i, "relation": rel} for i, rel in self.relation.items()]
        for a in armies:
            eco = sample.get("eco") if a["index"] == self.me else sample.get("allies", {}).get(str(a["index"] - 1))
            if eco or a["index"] == self.me:
                a["eco"] = {"mass": resource(eco or {}, 0), "energy": resource(eco or {}, 1)}
            if a["index"] - 1 in sample.get("out", []):
                a["out"] = True
        return {
            "tick": sample["beat"],
            "time": sample["beat"] / 10.0,
            "me": self.me,
            "armies": armies,
            "units": units,
            **self.team_view(),
        }

    def own_state(self, unit, state):
        """An own unit's orders and switches (format 4), under faf-neural-ai's names."""
        unit["queue"] = state.get("queue", 0)
        for key in ("order", "dest", "shield", "fuel", "tml", "nukes", "fire", "cargo", "heading"):
            if key in state:
                unit[key] = state[key]
        if "made" in state:
            unit["pm"], unit["pe"] = state["made"]
        if "used" in state:
            unit["cm"], unit["ce"] = state["used"]
        if "fuel" in state and self.fuel_time.get(unit["bp"]):
            unit["fuel_use_time"] = self.fuel_time[unit["bp"]]
        if unit["id"] in self.installed:
            unit["enh"] = sorted(self.installed[unit["id"]].values())
        if state.get("focus"):
            unit["focus"] = 1  # that it works on something; what isn't given
        if state.get("paused"):
            unit["paused"] = True
        toggles = self.toggles.get(unit["bp"])
        if toggles:
            unit["toggles"] = toggles
            on = [b for b in toggles if state.get("bits", 0) >> b & 1]
            if on:
                unit["toggles_on"] = on

    def watch_enhancements(self, sample):
        """Every recorded line, also between two steps: which ordered enhancement finished."""
        seen = {}
        for r in sample.get("own", []):
            uid = r[0]
            order = (r[10] if len(r) > 10 else {}).get("order")
            waiting = self.enhancing.get(uid)
            if waiting:
                before = self.last_state.get(uid)
                if (
                    before
                    and before[0] == SCRIPT_ORDER
                    and before[1] >= ENHANCED_WORK
                    and (order != SCRIPT_ORDER or r[9] < before[1])
                ):
                    name = waiting.pop(0)
                    slot = self.slots.get(r[1], {}).get(name)
                    if name.endswith("Remove"):
                        slots = self.installed.get(uid, {})
                        for s in [s for s, n in slots.items() if n == name[: -len("Remove")]]:
                            del slots[s]
                    elif slot is not None:
                        self.installed.setdefault(uid, {})[slot] = name
                    self.counts["enhancements finished"] += 1
                seen[uid] = (order, r[9])
        self.last_state = seen

    def control(self, c):
        """A switch the player set on one unit (an "info" row), or None."""
        units, key, value = [str(c["unit"])], c["key"], c.get("value")
        if key == "SetPaused":
            if (value == "true") == (c["unit"] in self.paused):
                return None  # already so: the UI sends it to every selected unit
            self.paused ^= {c["unit"]}
            return {"type": "pause", "units": units, "on": value == "true", "tick": c["b"]}
        if key == "SetFireState" and value in FIRE_STATES:
            return {"type": "fire_state", "units": units, "state": FIRE_STATES[value], "tick": c["b"]}
        if key == "ToggleScriptBit" and str(value).isdigit():
            return {"type": "toggle", "units": units, "bit": int(value), "tick": c["b"]}
        if key in ("SiloBuildTactical", "SiloBuildNuke") and value == "add":
            return {"type": "silo_build", "units": units, "nuke": key == "SiloBuildNuke", "tick": c["b"]}
        return None

    def taken_back(self, commands):
        """Indices of orders cancelled in the same step they were given. The game reuses ids, so a cancellation
        names the latest order with its id."""
        given, back = {}, set()
        for i, c in enumerate(commands):
            if c["op"] in ("issue", "factory"):
                given[c["cmd"]] = i
                continue
            at = given.get(c["cmd"]) if c["op"] in ("count", "dequeue") else None
            if at is None:
                continue
            if c.get("delta", 0) < 0 if c["op"] == "count" else commands[at].get("units") == [c["unit"]]:
                back.add(at)
        self.counts["taken back"] += len(back)
        return back

    def orders(self, commands):
        out = []
        script = {}  # units -> the place of their last script order
        back = self.taken_back(commands)
        for i, c in enumerate(commands):
            op = c["op"]
            if i in back:
                continue
            if op == "info":
                order = self.control(c)
                if order is None:
                    self.counts["skipped info:" + c["key"]] += 1
                    continue
                last = out[-1] if out else None
                same = {k: v for k, v in order.items() if k != "units"}
                if last and same == {k: v for k, v in last.items() if k != "units"} and order["type"] == "fire_state":
                    last["units"] = last["units"] + order["units"]  # one click on a group: a row per unit
                else:
                    out.append(order)
                    self.counts["order " + order["type"]] += 1
                continue
            if op == "callback" and c["name"] in ("AttackMove", "ClearCommands") and c.get("units"):
                units = [str(u) for u in c["units"]]
                place = script.get(tuple(units))
                if c["name"] == "ClearCommands" or (c.get("args") or {}).get("Clear"):
                    out.append({"type": "clear", "units": units, "tick": c["b"]})
                if c["name"] == "AttackMove" and place is not None:
                    out.append({"type": "attack_move", "units": units, "pos": place, "tick": c["b"]})
                    self.counts["order attack_move"] += 1
                elif c["name"] == "AttackMove":
                    self.counts["skipped attack-move without a place"] += 1
                continue
            if op not in ("issue", "factory"):
                self.counts["skipped " + op + (":" + c["name"] if "name" in c else "")] += 1
                continue
            units = [str(u) for u in c.get("units") or []]
            if not units:
                continue
            ctype = c.get("type")
            if ctype == "Script":
                task = c.get("lua") or {}
                ground = (c.get("target") or {}).get("ground")
                if ground:
                    script[tuple(units)] = [ground[0], ground[2]]
                if c.get("clear"):
                    out.append({"type": "clear", "units": units, "tick": c["b"]})
                if task.get("TaskName") == "EnhanceTask" and task.get("Enhancement"):
                    for u in c["units"]:
                        self.enhancing.setdefault(u, []).append(task["Enhancement"])
                    out.append({"type": "enhance", "units": units, "name": task["Enhancement"], "tick": c["b"]})
                    self.counts["order enhance"] += 1
                elif not ground:
                    self.counts["skipped script " + str(task.get("TaskName", "(format 3: no name)"))] += 1
                continue
            if c.get("clear"):
                out.append({"type": "clear", "units": units, "tick": c["b"]})
            if op == "factory" and ctype in FACTORY_RALLY:
                kind, arg = "rally", "pos"
            elif ctype in ORDERS:
                kind, arg = ORDERS[ctype]
            else:
                self.counts["skipped type " + str(ctype)] += 1
                continue
            order = {"type": kind, "units": units, "tick": c["b"]}
            if kind == "silo_build_nuke":
                order.update(type="silo_build", nuke=True)
            target = c.get("target") or {}
            pos = [target["ground"][0], target["ground"][2]] if "ground" in target else None
            ent = self.unit_ref(target["entity"]) if "entity" in target else None
            if arg in ("pos", "pos+bp"):
                if pos is None:
                    self.counts["skipped no position: " + ctype] += 1
                    continue
                order["pos"] = pos
            if arg in ("bp", "pos+bp"):
                if not c.get("bp"):
                    self.counts["skipped no blueprint: " + ctype] += 1
                    continue
                order["bp"] = c["bp"].lower()
            if arg == "target":
                if ent is not None:
                    order["target"] = ent
                    if kind == "reclaim" and "at" in c:
                        order["pos"] = c["at"]  # the lesson is where to reclaim
                elif pos is not None and kind == "attack":
                    order.update(type="attack_ground", pos=pos)
                elif pos is not None and kind in ("reclaim", "tactical"):
                    order["pos"] = pos
                else:
                    self.counts["skipped no target: " + ctype] += 1
                    continue
            if kind == "factory_build":
                order["count"] = 1
                last = out[-1] if out else None
                if (last and last["type"] == "factory_build" and last["tick"] == order["tick"]
                        and last["units"] == units and last["bp"] == order["bp"]):
                    last["count"] += 1                   # the copies of one queued factory order
                    continue
            out.append(order)
            self.counts["order " + order["type"]] += 1
        return out


def unit_table(path):
    """What the converter needs of a blueprints.json.gz: each unit's enhancement slots, switches and flight time."""
    if not path:
        return {}
    with open_text(path) as f:
        units = json.load(f)
    return {
        "slots": {
            b["id"]: {e["name"]: e.get("slot") for e in b["enhancements"]} for b in units if b.get("enhancements")
        },
        "toggles": {b["id"]: b["toggles"] for b in units if b.get("toggles")},
        "fuel_time": {b["id"]: b["fuelUseTime"] for b in units if b.get("fuelUseTime")},
    }


def convert(obs_path, game, map_roots, out_dir, every, table=None):
    with open_text(obs_path) as f:
        header = json.loads(f.readline())
        if header.get("format") not in OBS_FORMATS or header.get("version") not in FORMAT_VERSIONS:
            raise ValueError("not a --bot-obs file of format %s" % " or ".join(map(str, FORMAT_VERSIONS)))
        folder = find_map_folder(map_roots, game["map"])
        if folder is None:
            raise ValueError("map %s not found" % game["map"])
        hello_map, starts = map_info(folder)
        conv = Converter(header, game, hello_map, starts, every, table)
        name = "%d_a%d.jsonl.gz" % (game["id"], conv.me)
        tmp = os.path.join(out_dir, name + ".tmp")
        steps = 0
        with gzip.open(tmp, "wt", encoding="utf-8", compresslevel=5) as out:
            out.write(json.dumps({"hello": conv.hello, "meta": conv.meta}, separators=(",", ":")) + "\n")
            pending, pending_cmds, ended = None, [], False
            for line in f:
                record = json.loads(line)
                if record.get("end"):
                    ended = True
                    pending_cmds += record.get("cmds", [])
                    break
                pending_cmds += record.get("cmds", [])
                if record.get("fog") is False:
                    raise ValueError("played without fog of war: its player saw the whole map")
                conv.watch_enhancements(record)
                conv.watch_team(record)
                if record["beat"] % every:
                    continue
                if pending is not None:
                    # the view of the last step, with the orders that ran after it, up to and including this beat
                    sent = conv.orders([c for c in pending_cmds if pending["tick"] < c["b"] <= record["beat"]])
                    pending_cmds = [c for c in pending_cmds if c["b"] > record["beat"]]
                    out.write(json.dumps({"step": {"tick": pending["tick"], "sent": sent},
                                          "msg": {"type": "obs", "tick": pending["tick"], "obs": pending}},
                                         separators=(",", ":")) + "\n")
                    steps += 1
                else:
                    pending_cmds = [c for c in pending_cmds if c["b"] > record["beat"]]
                pending = conv.observation(record)
            if not ended:
                raise ValueError("no end line: the recording was cut short")
            if pending is not None:
                sent = conv.orders([c for c in pending_cmds if c["b"] > pending["tick"]])
                out.write(json.dumps({"step": {"tick": pending["tick"], "sent": sent},
                                      "msg": {"type": "obs", "tick": pending["tick"], "obs": pending}},
                                     separators=(",", ":")) + "\n")
                steps += 1
            out.write(json.dumps({"end": {"source": "faf-replay", "steps": steps}}) + "\n")
        os.replace(tmp, os.path.join(out_dir, name))
    return name, steps, conv.counts


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--obs", required=True)
    parser.add_argument("--manifest", required=True)
    parser.add_argument("--maps", action="append", required=True, help="a folder of map folders (repeatable)")
    parser.add_argument("--out", required=True)
    parser.add_argument("--every", type=int, default=20, help="beats between steps (faf-neural-ai decides every 20)")
    parser.add_argument("--blueprints", help="blueprints.json.gz: each unit's enhancements, switches and flight time")
    parser.add_argument("--only", help="comma-separated <id>_<army> names to convert")
    args = parser.parse_args()

    games = {}
    with open(args.manifest, encoding="utf-8") as f:
        for line in f:
            g = json.loads(line)
            games[g["id"]] = g
    os.makedirs(args.out, exist_ok=True)
    only = set(args.only.split(",")) if args.only else None
    table = unit_table(args.blueprints)
    totals = collections.Counter()
    written = failed = 0
    for name in sorted(os.listdir(args.obs)):
        m = re.fullmatch(r"(\d+)_(\d+)\.jsonl(\.gz)?", name)
        if not m or (only and "%s_%s" % (m.group(1), m.group(2)) not in only):
            continue
        game = games.get(int(m.group(1)))
        if game is None:
            print("%s: not in the manifest" % name, file=sys.stderr)
            failed += 1
            continue
        try:
            source = os.path.join(args.obs, name)
            out_name, steps, counts = convert(source, game, args.maps, args.out, args.every, table)
        except Exception as error:  # one bad file is reported, not fatal
            print("%s: %s" % (name, error), file=sys.stderr)
            failed += 1
            continue
        totals.update(counts)
        written += 1
        print("%s -> %s: %d steps" % (name, out_name, steps))
    print("%d files written, %d failed -> %s" % (written, failed, args.out))
    for key, n in sorted(totals.items()):
        print("  %s: %d" % (key, n))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
