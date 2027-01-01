#!/usr/bin/env python3
"""Writes the plan of `headless --lua-bad-calls` and sums up what it found. See README.md.

badcalls.py plan --out <folder> [--state sim] [--beat 300] [--jobs 4] [--only <function>[:<from>-<to>]] > plan.txt
badcalls.py report <folder> [--exe <headless>]      crashes grouped by where they happen, and what was never reached
"""

import argparse
import collections
import csv
import json
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
API = os.path.join(HERE, "..", "..", "docs", "reference", "data", "lua-api.json")

# The class names of the reference and the tables that scripts find them in (`moho.<table>`).
TABLES = {
    "CAiAttackerImpl": "CAiAttackerImpl_methods",
    "CAiBrain": "aibrain_methods",
    "CAiNavigatorImpl": "navigator_methods",
    "CAiPersonality": "aipersonality_methods",
    "CAimManipulator": "AimManipulator",
    "CAnimationManipulator": "AnimationManipulator",
    "CBoneEntityManipulator": "BoneEntityManipulator",
    "CBuilderArmManipulator": "BuilderArmManipulator",
    "CCollisionManipulator": "CollisionManipulator",
    "CPlatoon": "platoon_methods",
    "CRotateManipulator": "RotateManipulator",
    "CSlaveManipulator": "SlaveManipulator",
    "CSlideManipulator": "SlideManipulator",
    "CThrustManipulator": "ThrustManipulator",
    "CUnitScriptTask": "ScriptTask_Methods",
    "Entity": "entity_methods",
    "IAniManipulator": "manipulator_methods",
    "Projectile": "projectile_methods",
    "Prop": "prop_methods",
    "ReconBlip": "blip_methods",
    "Unit": "unit_methods",
    "UnitWeapon": "weapon_methods",
}

# A type of the reference and the kind of value calls.lua makes for it; the first pattern that matches counts.
KINDS = [
    (r"^'([^']*)'", None),
    (r'^"([^"]*)"', None),
    (r"^(number|integer)\[\]", "numbers"),
    (r"^(number|integer|Task|Faction)", "num"),
    (r"^boolean", "bool"),
    (r"Vector", "vec"),
    (r"Quaternion", "quat"),
    (r"^ArmyPlans", "str"),
    (r"^Army", "army"),
    (r"^BoneObject", "boneobj"),
    (r"^Bone", "bone"),
    (r"^Unit\[\]", "units"),
    (r"^(UnitId|BlueprintId)", "unitid"),
    (r"^UnitState", "ustate"),
    (r"^UnitFormations", "form"),
    (r"^UnitUpgradeTemplates", "table"),
    (r"^UnitBlueprintDefenseShield", "table"),
    (r"^Unit", "unit"),
    (r"^EntityCategory\[\]", "cats"),
    (r"^(moho\.)?EntityCategory", "cat"),
    (r"^UnparsedCategory", "catstr"),
    (r"^(FileName|.*Blueprint$)", "path"),
    (r"^PlatoonSquadType", "squad"),
    (r"^(AllianceType|AllianceStatus)", "alliance"),
    (r"^BrainThreatType", "threat"),
    (r"^BrainArcType", "str"),
    (r"^IntelType", "intel"),
    (r"^DamageType", "dmg"),
    (r"^Layer", "layer"),
    (r"^VisionMode", "vision"),
    (r"^ToggleCap", "toggle"),
    (r"^CommandCap", "ccap"),
    (r"BlueprintStat", "stat"),
    (r"^Color", "color"),
    (r"^Rectangle", "rect"),
    (r"^SoundHandle", "sound"),
    (r"^(moho\.)?IEffect$", "effect"),
    (r"^(Platoon$|moho\.platoon)", "platoon"),
    (r"^Weapon", "weapon"),
    (r"^Shield", "shield"),
    (r"^EconomyEvent", "econ"),
    (r"^Prop", "prop"),
    (r"^(TargetObject|AITarget|GoalObject|FocusObject)", "target"),
    (r"^(Object|Entity|moho\.entity|Destroyable|ReclaimObject|Blip)", "entity"),
    (r"^EntityId", "str"),
    (r"Deposit", "deposit"),
    (r"^ComparatorString", "comparator"),
    (r"^DecalType", "decaltype"),
    (r"^TerrainType", "terrain"),
    (r"^CollisionBeamSpec", "beamspec"),
    (r"^CollisionShape", "shape"),
    (r"^thread", "thread"),
    (r"^(function|fun\()", "fn"),
    (r"^table|^\{|\[\]", "table"),
    (r"^string", "str"),
]

# Names and types that need a value of their own.
FIRST = [
    (r"^(IEffectBeamParameters)", "beamparam"),
    (r"^(IEffectParameters)", "emitterparam"),
    (r"^(IEffectCurveParameters)", "emittercurve"),
    (r"^PlatoonSquads", "squad"),
    (r"^TerrainType", "terraintype"),
    (r"^(SoundBlueprint|\{cue: string)", "soundspec"),
    (r"^(Prop|Projectile|Mesh|Emitter|Beam|Trail|Unit)Blueprint$", "blueprint"),
    (r"^FireState", "firestate"),
    (r"^SimCommand", "command"),
    (r"^PlatoonCommand", "platooncommand"),
]

# Arguments that the reference leaves out or describes too widely.
MATH_OF_ONE = [
    "abs",
    "acos",
    "asin",
    "atan",
    "ceil",
    "cos",
    "deg",
    "exp",
    "floor",
    "frexp",
    "log",
    "log10",
    "rad",
    "randomseed",
    "sin",
    "sqrt",
    "tan",
]

SIGNATURES = {
    "AttachBeamEntityToEntity": "boneobj bone boneobj bone army beampath",
    "AttachBeamToEntity": "effect boneobj bone army",
    "CreateBeamEmitter": "beampath army",
    "CreateBeamEmitterOnEntity": "boneobj bone army beampath",
    "CreateBeamEntityToEntity": "boneobj bone boneobj bone army beampath",
    "CreateProp": "vec proppath",
    "CreatePropHPR": "proppath num num num num num num",
    "CreateUnit": "unitid army num num num num num num num layer",
    "CreateUnit2": "unitid army layer num num num",
    "CreateStorageManip": "boneobj bone resource num num num num num num",
    "GenerateArmyStart": "armyname",
    "InitializeArmyAI": "armyname",
    "SetAlliedVictory": "armyname bool",
    "GetUnitBlueprintByName": "unitid",
    "IssueBuildAllMobile": "units vec unitid numbers",
    "IssueBuildFactory": "units unitid num",
    "IssueBuildMobile": "units vec unitid numbers",
    "IssueTeleportToBeacon": "units unit",
    "IssueUpgrade": "units unitid",
    "LUnitMove": "task aitarget",
    "LUnitMoveNear": "task aitarget num",
    "PlayLoop": "sound",
    "SplitProp": "prop proppath",
    "StopLoop": "loop",
    "coroutine.create": "fn",
    "coroutine.resume": "routine",
    "coroutine.status": "routine",
    "coroutine.wrap": "fn",
    "debug.getupvalue": "closure num",
    "debug.listcode": "closure",
    "debug.listk": "closure",
    "debug.listlocals": "closure num",
    "debug.setlocal": "num num any",
    "debug.setupvalue": "closure num any",
    "loadstring": "chunk str",
    "serialize.fromstring": "serialized",
    "setfenv": "closure table",
    "string.dump": "closure",
    "string.byte": "str num num",
    "string.char": "num num num",
    "string.find": "str pattern num bool",
    "string.format": "format any num str",
    "string.gfind": "str pattern",
    "string.gsub": "str pattern str num",
    "string.len": "str",
    "string.lower": "str",
    "string.rep": "str num",
    "string.sub": "str num num",
    "string.upper": "str",
    "table.concat": "numbers str num num",
    "table.foreach": "numbers fn",
    "table.foreachi": "numbers fn",
    "table.getn": "numbers",
    "table.insert": "numbers num any",
    "table.remove": "numbers num",
    "table.setn": "numbers num",
    "table.sort": "numbers less",
    "table.unpack": "numbers num num",
    "unpack": "numbers num num",
    "debug.getinfo": "closure infokinds",
    "debug.getlocal": "num num",
    "debug.sethook": "fn hookmask num",
    "getfenv": "closure",
    "ipairs": "numbers",
    "next": "numbers num",
    "pairs": "numbers",
    "rawequal": "any any",
    "rawget": "numbers any",
    "rawset": "numbers any any",
    "setmetatable": "table table",
    "tonumber": "str num",
    **{f"math.{name}": "num" for name in MATH_OF_ONE},
    **{f"math.{name}": "num num" for name in ("atan2", "ldexp", "max", "min", "mod", "pow")},
    "EntityCategory.__add": "cat cat",
    "EntityCategory.__mul": "cat cat",
    "EntityCategory.__sub": "cat cat",
    "aibrain_methods.CanBuildStructureAt": "unitid vec",
    "aibrain_methods.CreateResourceBuildingNearest": "unitid num num",
    "aibrain_methods.CreateUnitNearSpot": "unitid num num",
    "aibrain_methods.GetUnitBlueprint": "unitid",
    "aibrain_methods.PickBestAttackVector": "platoon squad alliance compare cat",
    "aibrain_methods.SetCurrentEnemy": "brain2",
    "entity_methods.AddShooter": "entity",
    "entity_methods.CreateProjectile": "projpath num num num num num num",
    "entity_methods.CreateProjectileAtBone": "projpath bone",
    "entity_methods.CreatePropAtBone": "bone proppath",
    "platoon_methods.CanConsiderFormingPlatoon": "strs str",
    "platoon_methods.FindClosestUnitToBase": "squad alliance bool cat",
    "platoon_methods.FindHighestValueUnit": "squad alliance bool cat",
    "platoon_methods.UseFerryBeacon": "cat unit",
    "platoon_methods.UseTeleporter": "unit squad",
    "projectile_methods.CreateChildProjectile": "projpath",
    "unit_methods.CanBuild": "unitid",
}

# For an argument whose type nobody wrote down, what its name says.
NAMES = [
    (r"^units", "units"),
    (r"^unit", "unit"),
    (r"formation", "form"),
    (r"bone", "bone"),
    (r"position|^target$", "vec"),
    (r"category", "cat"),
    (r"army", "army"),
    (r"stat", "stat"),
    (r"bool|flag|include", "bool"),
    (r"", "num"),
]


def kind_of(argument):
    text = argument.get("type")
    if text:
        for pattern, kind in FIRST + KINDS:
            found = re.search(pattern, text)
            if found:
                return kind or "lit:" + found.group(1)
        return "any"
    for pattern, kind in NAMES:
        if re.search(pattern, argument.get("name", ""), re.IGNORECASE):
            return kind
    return "any"


def api_functions(states):
    with open(API, encoding="utf-8") as file:
        for entry in json.load(file)["functions"]:
            if entry["state"] in states:
                name = entry["name"]
                if entry.get("class"):
                    name = TABLES.get(entry["class"], entry["class"]) + "." + name
                yield name, entry.get("arguments") or []


def write_plan(options):
    lines = [
        "# made by tools/lua-badcalls/badcalls.py",
        "script " + os.path.join(HERE, "calls.lua"),
        "out " + options.out,
    ]
    keys = ("beat", "jobs", "group", "ticks", "seconds", "megabytes", "most", "seed")
    lines.extend(f"{key} {getattr(options, key)}" for key in keys)
    if options.only:
        lines.append("only " + options.only)
    planned = {}
    for name, arguments in api_functions({"sim", "core"}):
        least = sum(1 for argument in arguments if not argument.get("optional"))
        planned[name] = (least, [kind_of(argument) for argument in arguments])
    for name, kinds in SIGNATURES.items():
        planned[name] = (len(kinds.split()), kinds.split())
    for name, (least, kinds) in planned.items():
        lines.append(f"function {name}\t{least}\t{';'.join(kinds)}")
    os.makedirs(options.out, exist_ok=True)
    print("\n".join(lines))


# Frames that say how a crash is reported, not where it happened.
NOISE = re.compile(
    r"asan|sanitizer|__interceptor|^\s*raise|abort|OnSignal|libc|luaD_|luaV_|lua_call|LuaCall|LuaExecute|LuaBadCalls"
    r"|libunwind|__cxa|operator new|operator delete|::RunCalls|malloc|memcpy|memmove|memset|strlen|_start"
    r"|BacktraceSymbolsFd|^\?\?|luaB_pcall|LeanTailCall|SaySignal"
)


def symbols(exe, text):
    """The stack of a found_<id>.txt as `function file:line`, from AddressSanitizer's report or by addr2line."""
    frames = re.findall(r"^\s*#\d+ 0x[0-9a-f]+ in (.*)$", text.split("previously allocated")[0], re.MULTILINE)
    if frames:
        return frames
    addresses = re.findall(r"\(\+(0x[0-9a-f]+)\)", text)
    tool = shutil.which("llvm-symbolizer") or shutil.which("addr2line")
    if not exe or not addresses or not tool:
        return []
    command = [tool, "-e", exe, "-C", "-f"] + (["-p"] if "addr2line" in tool else ["--output-style=GNU", "-p"])
    out = subprocess.run(command + addresses, capture_output=True, text=True, check=False).stdout
    return [line.replace(" at ", " ") for line in out.splitlines()]


def report(options):
    def rows(name):
        with open(os.path.join(options.folder, name), encoding="utf-8", errors="replace") as file:
            return list(csv.DictReader(file, delimiter="\t", quoting=csv.QUOTE_NONE))

    findings, functions = rows("findings.tsv"), rows("functions.tsv")
    groups = collections.defaultdict(list)
    for finding in findings:
        path = os.path.join(options.folder, f"found_{finding['id']}.txt")
        text = ""
        if os.path.exists(path):
            with open(path, encoding="utf-8", errors="replace") as file:
                text = file.read()
        stack = [frame for frame in symbols(options.exe, text) if not NOISE.search(frame)]
        summary = re.search(r"ERROR: AddressSanitizer: (\S+)", text)
        summary = summary or re.search(r"(BADCALLS an exc.*|signal \d+)", text)
        finding["what"] = summary.group(1) if summary else finding["how"]
        finding["stack"] = stack[:8]
        key = (finding["what"], stack[0] if stack else finding["function"])
        groups[key].append(finding)
    for (what, where), found in sorted(groups.items(), key=lambda item: -len(item[1])):
        names = collections.Counter(finding["function"] for finding in found)
        print(f"\n== {len(found)} x {what} at {where}")
        print("   functions: " + ", ".join(f"{name} ({count})" for name, count in names.most_common(12)))
        for finding in found[:3]:
            call = f"{finding['function']}:{finding['from']}-{finding['to']}"
            arguments = finding["arguments"][:160]
            print(f"   {finding['id']} {finding['kind']} {call} alone={finding['alone']} [{arguments}]")
        for frame in found[0]["stack"][1:6]:
            print("      " + frame[:170])
    called = [row for row in functions if int(row["calls"]) > 0]
    silent = [row["function"] for row in functions if int(row["returned"]) == 0]
    total = sum(int(row["calls"]) for row in functions)
    print(f"\n{len(functions)} functions found, {len(called)} called, {total} calls, {len(findings)} findings")
    print(f"never returned without an error ({len(silent)}): " + ", ".join(silent))
    print("an error also with good values:")
    for row in functions:
        if row["first error"]:
            print(f"   {row['function']}: {row['first error'].split(' stack traceback')[0][:150]}")
    known = {name for name, _ in api_functions({"sim", "core"})}
    print("in the reference and not found: " + ", ".join(sorted(known - {row["function"] for row in functions})))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    plan = commands.add_parser("plan")
    plan.add_argument("--out", required=True)
    plan.add_argument("--only", default="")
    for key, value in (("beat", 300), ("jobs", 4), ("group", 48), ("ticks", 4), ("seconds", 10), ("megabytes", 3000)):
        plan.add_argument("--" + key, type=int, default=value)
    plan.add_argument("--most", type=int, default=25)
    plan.add_argument("--seed", type=int, default=0, help="another number gives the calls other values")
    summary = commands.add_parser("report")
    summary.add_argument("folder")
    summary.add_argument("--exe", default="")
    options = parser.parse_args()
    if options.command == "plan":
        write_plan(options)
    else:
        report(options)
    return 0


if __name__ == "__main__":
    sys.exit(main())
