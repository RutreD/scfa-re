#!/usr/bin/env python3
"""The engine's Lua functions, read from the source: every function the engine gives to the game's Lua, with the state
it lives in, its class, its help text and whether the original game has it or this engine added it.

    lua_api.py extract [--root <checkout> | --ref <tag>] [--out <file>]   the functions as JSON
    lua_api.py render [--check]                docs/reference/data/lua-api.json and the pages made from it
    lua_api.py release <tag>                   the same, and <tag> becomes the "since" of each unreleased function
    lua_api.py signatures --engine <fa checkout>   docs/reference/data/lua-signatures.json from FAF's annotations
    lua_api.py check                           added functions without types or notes, and notes for no function

The engine registers a function with one `CScrLuaBinder name(set, "Name", &function, class, "group", "help")`. This
reads those six values, following a named constant to its text. Which functions the original game has is the list
docs/reference/data/lua-original.json: a function that is not on it was added by this engine.

A function's arguments and return values come from docs/reference/data/lua-signatures.json (FAF's annotated engine
Lua, which has the names and types of the game's functions) and otherwise from the call form its help line starts
with, such as `bool, why ScfaSave_Arm(path [, replacements]) - text`.

docs/reference/data/lua-notes.json is kept by hand and adds what the source doesn't say: for a function, by its key
`state|class|name`, any of `text` (a longer description), `arguments` and `returns` (each a list of {name, type,
text, optional}), `example` (Lua) with `example_text`, `warning`, and `changed` (a list of {since, text}, for a
function of the game this engine changed). Every added or changed function gets a section of its own under
docs/reference/lua/.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import tarfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
DATA = os.path.join(ROOT, "docs", "reference", "data")
ORIGINAL = os.path.join(DATA, "lua-original.json")
API = os.path.join(DATA, "lua-api.json")
SIGNATURES = os.path.join(DATA, "lua-signatures.json")
NOTES = os.path.join(DATA, "lua-notes.json")
DETAILS = "lua"  # the folder of the pages with a section for each added or changed function

BINDER_RE = re.compile(r"\bCScrLuaBinder\s+\w+\s*[({]")
STRING_RE = re.compile(r'"((?:[^"\\\n]|\\.)*)"')
# `kName = "text" "more";`, with any type before the name and `[]` after it
CONSTANT_RE = re.compile(r'\b(k\w+)\s*(?:\[\s*\])?\s*=\s*((?:"(?:[^"\\\n]|\\.)*"\s*)+);')
ESCAPES = {"n": "\n", "t": "\t", '"': '"', "\\": "\\", "'": "'", "r": ""}
# The three sets a function is registered in, by the state that gets it.
STATES = (("Sim", "sim"), ("User", "user"), ("Core", "core"), ("Unsafe", "init"))
GLOBAL = "<global>"


def unescape(text):
    return re.sub(r"\\(.)", lambda m: ESCAPES.get(m.group(1), m.group(1)), text)


def literal(text):
    """The text of one or more adjacent C string literals, or None when `text` is something else."""
    parts = STRING_RE.findall(text)
    if not parts or STRING_RE.sub("", text).strip():
        return None
    return unescape("".join(parts))


def skip_string(text, at):
    """The index just past the string literal that opens at `at`."""
    at += 1
    while text[at] != '"':
        at += 2 if text[at] == "\\" else 1
    return at + 1


def arguments(text, at):
    """The top-level arguments of the call whose opening bracket is just before `at`."""
    found, current, depth = [], [], 1
    while at < len(text):
        char = text[at]
        if char == '"':
            end = skip_string(text, at)
            current.append(text[at:end])
            at = end
            continue
        if char in "({[<":
            depth += 1
        elif char in ")}]>":
            depth -= 1
            if depth == 0:
                break
        if char == "," and depth == 1:
            found.append("".join(current).strip())
            current = []
        else:
            current.append(char)
        at += 1
    found.append("".join(current).strip())
    return found


SOURCE_ENDS = (".cpp", ".h", ".hpp", ".inl", ".mm")


def checkout_sources(root):
    """(path from the checkout's root, text) of every source file under its src/, in the same order on every system."""
    for folder, folders, names in os.walk(os.path.join(root, "src")):
        folders.sort()  # os.walk goes on in this order
        for name in sorted(names):
            if name.endswith(SOURCE_ENDS):
                path = os.path.join(folder, name)
                with open(path, encoding="utf-8", errors="replace") as handle:
                    yield os.path.relpath(path, root).replace("\\", "/"), handle.read()


def commit_sources(ref):
    """The same for a commit or tag, read from git without a checkout."""
    archive = subprocess.Popen(["git", "-C", ROOT, "archive", "--format=tar", ref, "src"], stdout=subprocess.PIPE)
    with tarfile.open(fileobj=archive.stdout, mode="r|") as tar:
        for member in tar:
            if member.isfile() and member.name.endswith(SOURCE_ENDS):
                yield member.name, tar.extractfile(member).read().decode("utf-8", errors="replace")
        # tarfile stops at the end marker; git may still be writing the padding after it
        archive.stdout.read()
    archive.wait()


def state_of(expression):
    for word, state in STATES:
        if word + "LuaInitSet" in expression:
            return state
    return expression


READ_RE = re.compile(
    r"\blua(?:L)?_(?:is|to|check|opt)(\w+)\(\s*\w+\s*,\s*(\d+)\s*[,)]"
    r"|\blua_type\(\s*\w+\s*,\s*(\d+)\s*\)\s*[!=]=\s*LUA_T(\w+)"
)
READ_TYPES = {
    "string": "string",
    "lstring": "string",
    "number": "number",
    "integer": "number",
    "int": "number",
    "boolean": "boolean",
    "table": "table",
    "function": "function",
    "cfunction": "function",
    "userdata": "userdata",
    "lightuserdata": "userdata",
}


def body_of(text, name):
    """The body of the function `name` in `text`: the last place the name is followed by arguments and a brace."""
    found = None
    # The pattern starts with the name, not with a word boundary, so that the search can jump from one to the next.
    for match in re.finditer(r"%s\s*\(" % re.escape(name), text):
        before = text[match.start() - 1 : match.start()]
        if before.isalnum() or before == "_":
            continue
        close = close_of(text, match.end() - 1)
        if close < 0:
            continue
        brace = re.match(r"\s*(?:const\s*)?(?:noexcept\s*)?\{", text[close + 1 : close + 80])
        if brace:
            start = close + brace.end()
            end = close_of(text, start)
            if end > start:
                found = text[start : end + 1]
    return found


def read_types(body):
    """{place on the Lua stack: type} of what a function's body reads there: `lua_isstring(L, 1)` says the first
    value is a string. A place read as two types has both, and a number test beside a string read is a string."""
    seen = {}
    for match in READ_RE.finditer(body or ""):
        word, place = (match.group(1), match.group(2)) if match.group(1) else (match.group(4), match.group(3))
        kind = READ_TYPES.get(word.lower())
        if kind:
            seen.setdefault(int(place), []).append(kind)
    made = {}
    for place, kinds in seen.items():
        made[place] = " | ".join(dict.fromkeys(kinds))
    return made


def extract(files):
    """Every function registered in `files`, (path, text) pairs: {state, class, name, help, function, file, line,
    reads}, and the registrations whose name or class could not be read. `reads` is what the function's body reads
    from the Lua stack (read_types), for a function whose help line gives names without types.

    Several files can have a constant of one name, each with its own text: the one of the file that registers the
    function counts, and only without one there that of another file, the first by path."""
    calls, constants, own, texts = [], {}, {}, {}
    for path, text in sorted(files):
        if '= "' in text or '=\n' in text:
            for name, value in CONSTANT_RE.findall(text):
                constants.setdefault(name, literal(value))
                own.setdefault((path, name), literal(value))
        if "CScrLuaBinder" not in text:
            continue
        texts[path] = text
        for match in BINDER_RE.finditer(text):
            values = arguments(text, match.end())
            if len(values) == 6:
                calls.append((path, values, text.count("\n", 0, match.start()) + 1))

    def text_of(path, value):
        found = literal(value)
        if found is None:
            name = value.split("::")[-1].strip()
            found = own.get((path, name), constants.get(name))
        return found

    functions, unread = [], []
    for path, (init_set, name, function, _, group, doc), line in calls:
        entry = {
            "state": state_of(init_set),
            "class": text_of(path, group),
            "name": text_of(path, name),
            "help": text_of(path, doc),
            "function": re.sub(r"[&\s]", "", function).split("::")[-1],
            "file": path,
            "line": line,
        }
        if entry["name"] is None or entry["class"] is None:
            unread.append((path, name, group))
            continue
        if entry["class"] == GLOBAL:
            entry["class"] = None
        entry["help"] = (entry["help"] or "").strip()
        entry["reads"] = read_types(body_of(texts[path], re.sub(r"^.*<|>.*$", "", entry["function"])))
        functions.append(entry)
    functions.sort(key=lambda e: (e["state"], e["class"] or "", e["name"]))
    # A function registered once per platform, each behind its own guard, is one function.
    seen, once = set(), []
    for entry in functions:
        if key(entry) not in seen:
            seen.add(key(entry))
            once.append(entry)
    return once, unread


def key(entry):
    return "%s|%s|%s" % (entry["state"], entry["class"] or "", entry["name"])


# Words a help line uses for a type; any other word before a function's name is the name of what it returns.
TYPE_WORDS = frozenset(
    (
        "bool", "boolean", "number", "int", "integer", "float", "string", "str", "table", "nil", "function",
        "thread", "userdata", "any", "vector", "vector2", "vector3", "quaternion", "rect", "unit", "entity", "blip",
    )
)  # fmt: skip
# A lone word of these in a help line's brackets is the argument's type; any other lone word is its name.
PLAIN_TYPES = frozenset(("bool", "boolean", "number", "int", "string", "table", "function"))
FENCES = {"(": ")", "{": "}", "[": "]", "<": ">"}
ANNOTATED_RE = re.compile(r"^function\s+([A-Za-z_]\w*)(?:[.:]([A-Za-z_]\w*))?\s*\(([^)]*)\)")
PARAM_RE = re.compile(r"^---@param\s+([\w.]+)(\?)?\s+(.*)$")
RETURN_RE = re.compile(r"^---@returns?\s+(.*)$")
# FAF's annotation files by the state their functions belong to.
ANNOTATED = (
    ("Sim.lua", "sim"),
    ("User.lua", "user"),
    ("Core.lua", "core"),
    ("Unsafe.lua", "init"),
    ("Sim", "sim"),
    ("User", "user"),
    ("Core", "core"),
)


def close_of(text, at):
    """The index of the bracket that closes the one at `at`, or -1."""
    stack = []
    for index in range(at, len(text)):
        char = text[index]
        if char in FENCES:
            stack.append(FENCES[char])
        elif stack and char == stack[-1]:
            stack.pop()
            if not stack:
                return index
    return -1


def split_top(text, separator=","):
    """`text` cut at each separator that is outside brackets."""
    parts, current, depth = [], [], 0
    for char in text:
        if char in "({<":
            depth += 1
        elif char in ")}>":
            depth -= 1
        if char == separator and depth <= 0:
            parts.append("".join(current))
            current = []
        else:
            current.append(char)
    parts.append("".join(current))
    return parts


def is_type(word):
    return all(part.strip("?[]").lower() in TYPE_WORDS for part in word.split("|"))


def help_arguments(text):
    """The arguments a help line names between its brackets: [{name, type?, optional?}]. An argument is `name`,
    `type name` or `name: type`; square brackets or a `?` mark it optional, `|nil` one that may be nil."""
    found, depth = [], 0
    for part in split_top(text.replace("[", " [ ").replace("]", " ] ")):
        words, optional = [], depth > 0
        for word in part.split():
            if word == "[":
                depth += 1
                optional = optional or not words
            elif word == "]":
                depth -= 1
            else:
                words.append(word)
        if not words or words == ["self"]:
            continue
        made = {"name": " ".join(words)}
        if len(words) >= 2 and words[0].endswith(":"):
            made = {"name": words[0][:-1], "type": " ".join(words[1:])}
        elif len(words) == 1 and ":" in words[0]:
            made = dict(zip(("name", "type"), words[0].split(":", 1)))
        elif len(words) == 2 and is_type(words[0]):
            made = {"name": words[1], "type": words[0]}
        elif len(words) == 1 and words[0].lower() in PLAIN_TYPES:
            made = {"type": words[0]}
        if made.get("name", "").endswith("|nil"):
            made["name"], made["or_nil"] = made["name"][:-4], True
        for part_name in ("name", "type"):
            if made.get(part_name, "").endswith(("?", "=")):
                optional = optional or made[part_name].endswith("?")
                made[part_name] = made[part_name][:-1]
        if optional:
            made["optional"] = True
        found.append(made)
    return found


def help_returns(text):
    """What a help line names before the function: [{type} or {name}], or None when that text is not such a list."""
    found = []
    for part in split_top(text.strip().rstrip("=")):
        words = part.split()
        if not words:
            continue
        if len(words) > 2 or not all(re.fullmatch(r"[\w|.?\[\]<>]+", word) for word in words):
            return None
        if is_type(words[0]):
            found.append({"type": words[0], **({"name": words[1]} if len(words) == 2 else {})})
        elif len(words) == 1:
            found.append({"name": words[0]})
        else:
            return None
    return found


def help_signature(entry):
    """What a function's help line says about its call, when it starts with one: {arguments, returns, text}.
    `text` is the help without the call."""
    text = entry["help"]
    match = re.match(r"^([^(){}]*?)(?:\b[A-Za-z_]\w*[:.])?\b%s\s*([({])" % re.escape(entry["name"]), text)
    if not match or len(match.group(1)) > 60:
        return None
    returns = help_returns(match.group(1))
    close = close_of(text, match.end() - 1)
    if returns is None or close < 0:
        return None
    rest = re.sub(r"^\s*(?:--?|:|\u2013|\u2014)\s*", "", text[close + 1 :]).strip()
    arguments = help_arguments(text[match.end() : close])
    if match.group(2) == "{":  # Name{field=, field=}: one table with these fields
        arguments = [{"name": "options", "type": "table", "fields": [each.get("name", "") for each in arguments]}]
    return {"arguments": arguments, "returns": returns, "text": rest}


def read_type(text):
    """(type, rest) of an annotation's text: the type runs to the first space outside brackets that no `|` or `:`
    carries on."""
    text, depth, at = text.strip(), 0, 0
    while at < len(text):
        char = text[at]
        if char in "({<[":
            depth += 1
        elif char in ")}>]":
            depth -= 1
        elif char == " " and depth <= 0:
            before, after = text[:at].rstrip(), text[at:].lstrip()
            if not (before.endswith(("|", ":", ",")) or after.startswith(("|", ":"))):
                break
        at += 1
    return re.sub(r"\s*\|\s*", " | ", text[:at].strip()), text[at:].strip()


def annotated(text, state, owner=None):
    """{key: {arguments, returns}} of the functions one of FAF's annotation files declares."""
    found, block = {}, []
    for raw in text.splitlines():
        line = raw.rstrip()
        if line.startswith("---"):
            block.append(line)
            continue
        match = ANNOTATED_RE.match(line)
        if match:
            head, method, listed = match.groups()
            types, returns = {}, []
            for item in block:
                param, result = PARAM_RE.match(item), RETURN_RE.match(item)
                if param:
                    types[param.group(1)] = (read_type(param.group(3))[0], bool(param.group(2)))
                elif result:
                    kind, rest = read_type(result.group(1))
                    name = re.match(r"[A-Za-z_]\w*", rest)
                    returns.append({"type": kind, **({"name": name.group(0)} if name else {})})
            arguments = []
            for name in [part.strip() for part in listed.split(",") if part.strip()]:
                made = {"name": name}
                kind, optional = types.get(name, ("", False))
                if kind.endswith("?"):
                    kind, optional = kind[:-1], True
                if kind:
                    made["type"] = kind
                if optional:
                    made["optional"] = True
                if name != "self":
                    arguments.append(made)
            entry = {"state": state, "class": owner if method else None, "name": method or head}
            found.setdefault(key(entry), {"arguments": arguments, "returns": returns})
        block = []
    return found


def read_annotations(engine):
    """Every signature FAF's annotated engine Lua has, from the folder that holds its Sim.lua, User.lua and so on."""
    found = {}
    for name, state in ANNOTATED:
        path = os.path.join(engine, name)
        files = [path] if name.endswith(".lua") else [os.path.join(path, each) for each in sorted(os.listdir(path))]
        for file in files:
            if file.endswith(".lua") and os.path.isfile(file):
                with open(file, encoding="utf-8", errors="replace") as handle:
                    owner = None if name.endswith(".lua") else os.path.basename(file)[:-4]
                    for each, value in annotated(handle.read(), state, owner).items():
                        found.setdefault(each, value)
    return found


def signature_of(entry, signatures):
    """A function's arguments and return values with where they come from, or None: FAF's annotation of the function
    in its own state, else in the state both share, else the call its help line starts with."""
    for state in (entry["state"], "core"):
        found = signatures.get(key({**entry, "state": state}))
        if found:
            return {**found, "from": "faf"}
    found = help_signature(entry)
    if found:
        return {"arguments": found["arguments"], "returns": found["returns"], "from": "help"}
    return None


STATE_TITLES = {
    "sim": ("Simulation", "the game's rules: units, armies, AI. Mods that change gameplay call these."),
    "user": ("Interface", "the player's side: the screen, the launcher, the lobby, replays. UI mods call these."),
    "core": ("Both", "available in the simulation and in the interface."),
    "init": ("Start-up", "the script that mounts the game's files before anything else runs."),
}
UNRELEASED = "next release"
PAGES = {"sim": "lua-sim.md", "user": "lua-interface.md", "core": "lua-both.md", "init": "lua-startup.md"}
ADDED_PAGE = "lua-added.md"
REFERENCE = os.path.dirname(DATA)
LEGEND = (
    "The text beside a function is the engine's own help line, the one the console command `LUADOC` prints, without "
    "the call it starts with. The small line under it has the arguments and what the function returns, with types "
    "where they are known: for the game's functions from FAF's annotated engine Lua, for the others from the help "
    "line's call or the notes kept for them. A method is called on its object (`unit:GetArmy()`), which is not "
    "listed as an argument. The name of a function this engine added or changed leads to its own section: its call "
    "with types, each argument and return value, and an example where one is written."
)
MADE = "<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->"


def load(path, default):
    if not os.path.isfile(path):
        return default
    with open(path, encoding="utf-8") as handle:
        return json.load(handle)


def with_notes(made, note):
    """A function's data with what the hand-kept notes say about it."""
    for name in ("arguments", "returns"):
        if name in note:
            made[name] = note[name]
            made["signature"] = "notes"
    made.setdefault("arguments", [])
    made.setdefault("returns", [])
    for name in ("text", "example", "example_text", "warning", "changed"):
        if note.get(name):
            made[name] = note[name]
    return made


def build(functions, original, known, release=None, signatures=None, notes=None):
    """The reference data: each function with where it comes from. `original` is the set of keys the game had before
    this engine, `known` the {key: since} of the data written last time; a function new since then is unreleased,
    and `release` names the version that ships everything unreleased. `signatures` is FAF's {key: signature}."""
    listed = []
    for entry in functions:
        made = {"state": entry["state"], "class": entry["class"], "name": entry["name"], "help": entry["help"]}
        if key(entry) in original:
            made["origin"] = "game"
        else:
            made["origin"] = "scfa-re"
            since = known.get(key(entry)) or UNRELEASED
            made["since"] = release if release and since == UNRELEASED else since
        signature = signature_of(entry, signatures or {})
        if signature:
            made["arguments"], made["returns"], made["signature"] = (
                signature["arguments"],
                signature["returns"],
                signature["from"],
            )
        if made["origin"] == "scfa-re" and entry.get("reads") and made.get("signature") == "help":
            # A method's own object is the first value on the stack, before its arguments.
            first = 2 if entry["class"] else 1
            for at, item in enumerate(made["arguments"]):
                if "type" not in item and "fields" not in item and entry["reads"].get(first + at):
                    item["type"] = entry["reads"][first + at]
        if notes and key(entry) in notes:
            made = with_notes(made, notes[key(entry)])
        made["file"] = entry["file"]
        listed.append(made)
    return {
        "about": "Every Lua function the engine registers. origin: 'game' = the 2007 game or FAF's patches to it, "
        "'scfa-re' = added by this engine, with the release it first shipped in. arguments and returns: names and "
        "types where known; signature says where from, 'faf' = FAF's annotated engine Lua (lua-signatures.json), "
        "'help' = the call the help line starts with, 'notes' = lua-notes.json, which also gives text, example, "
        "warning and changed. Made by tools/docs/lua_api.py.",
        "functions": listed,
    }


def unreleased(files):
    """The functions of `files` that this engine added and no release has yet, by the data written last time."""
    functions, _ = extract(files)
    original = set(load(ORIGINAL, {"functions": []})["functions"])
    released = {
        key(entry)
        for entry in load(API, {"functions": []})["functions"]
        if entry.get("since") not in (None, UNRELEASED)
    }
    return [entry for entry in functions if key(entry) not in original and key(entry) not in released]


def cell(text):
    """Text as one cell of a Markdown table."""
    text = re.sub(r"\s+", " ", text).strip()
    return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace("|", "\\|")


def family(entry):
    """The heading a function is listed under: its class, or for a global function its name up to the underscore."""
    if entry["class"]:
        return entry["class"]
    return entry["name"].split("_")[0] + "_" if "_" in entry["name"] else ""


def family_title(name):
    return "`%s` functions" % name if name.endswith("_") else (name or "Global functions")


def call(entry, links=None):
    """A function's name for a table, linked to its own section when it has one."""
    name = "`%s`" % title(entry)
    return "[%s](%s/%s)" % (name, DETAILS, links[key(entry)]) if links and key(entry) in links else name


def code(text):
    """Text as a code span inside a table cell."""
    return "`%s`" % text.replace("`", "'").replace("|", "\\|")


# What follows an argument's name on a page, by (optional, may be nil).
NOTES_AFTER = {
    (False, False): "",
    (True, False): " (optional)",
    (False, True): " (or nil)",
    (True, True): " (optional)",
}


def named(item):
    """One argument or return value the way a page shows it."""
    if "fields" in item:
        return "a table with " + ", ".join(code(field) for field in item["fields"])
    if "name" in item and "type" in item:
        return code("%s: %s" % (item["name"], item["type"]))
    return code(item.get("name") or item["type"])


def facts(entry):
    """The arguments and return values of a function as one line, empty when nothing is known about either."""
    if "signature" not in entry:
        return ""
    parts = []
    if entry["arguments"]:
        parts.append(
            "Arguments: "
            + ", ".join(
                named(item) + NOTES_AFTER[bool(item.get("optional")), bool(item.get("or_nil"))]
                for item in entry["arguments"]
            )
        )
    if entry["returns"]:
        parts.append("Returns: " + ", ".join(named(item) for item in entry["returns"]))
    return " · ".join(parts)


def what(entry):
    """The cell that says what a function does: its help without the call form, then the arguments and return
    values on a small line."""
    found = help_signature(entry)
    text = cell(found["text"] if found else entry["help"])
    if re.match(r"[a-z]+(?![\w(.])", text):
        text = text[0].upper() + text[1:]
    line = facts(entry)
    if text and line:
        return "%s<br><sub>%s</sub>" % (text, line)
    return text or line or ("Takes no arguments" if found else "")


def detailed(entry):
    """Whether a function has a section of its own: one this engine added, or one of the game's that it changed."""
    return entry["origin"] == "scfa-re" or bool(entry.get("changed"))


def detail_file(entry):
    """The page under docs/reference/lua/ that holds a function's section."""
    name = family(entry).rstrip("_") or "globals-%s" % STATE_TITLES[entry["state"]][0].lower()
    return name + ".md"


def title(entry):
    return "%s%s" % (entry["class"] + ":" if entry["class"] else "", entry["name"])


def anchors(entries):
    """{key: `file#anchor`} of every function with a section, as GitHub names the headings."""
    found, seen = {}, {}
    for entry in sorted(entries, key=lambda e: (detail_file(e), e["name"].lower(), e["state"])):
        if detailed(entry):
            page = detail_file(entry)
            anchor = re.sub(r"[^\w\- ]", "", title(entry).lower()).replace(" ", "-")
            count = seen.get((page, anchor), 0)
            seen[page, anchor] = count + 1
            found[key(entry)] = "%s#%s" % (page, anchor if count == 0 else "%s-%d" % (anchor, count))
    return found


def typed(item):
    """An argument or return value as a signature shows it: the type, then the name."""
    if "fields" in item:
        return "{%s}" % ", ".join("%s=" % field for field in item["fields"])
    words = " ".join(word for word in (item.get("type"), item.get("name")) if word)
    return "[%s]" % words if item.get("optional") else words


def signature(entry):
    """A function's call: what it returns, its name, and each argument with its type; a long one on several lines."""
    returns = ", ".join(item.get("type") or item.get("name", "") for item in entry.get("returns", []))
    parts = [typed(item) for item in entry.get("arguments", [])]
    head = "%s%s(" % (returns + " " if returns else "", title(entry))
    made = "%s%s)" % (head, " %s " % ", ".join(parts) if parts else "")
    if len(made) > 100:  # one argument on a line
        made = "%s\n%s\n)" % (head, ",\n".join("    " + part for part in parts))
    return made


def listed(items):
    """Arguments or return values as a numbered list, each with its type, name and what the notes say."""
    lines = []
    for at, item in enumerate(items, 1):
        if "fields" in item:
            head = "`table` **%s** with the fields %s" % (item["name"], ", ".join("`%s`" % f for f in item["fields"]))
        else:
            head = " ".join(
                part
                for part in (
                    "`%s`" % item["type"] if item.get("type") else "",
                    "**%s**" % item["name"] if item.get("name") else "",
                )
                if part
            )
        head += NOTES_AFTER[bool(item.get("optional")), bool(item.get("or_nil"))]
        lines.append("%d. %s%s" % (at, head, ": " + item["text"] if item.get("text") else ""))
    return lines


def described(entry):
    """What a function's help line says it does, without the call it may start with."""
    found = help_signature(entry)
    text = (found["text"] if found else entry["help"]).strip()
    if re.match(r"[a-z]+(?![\w(.])", text):
        text = text[0].upper() + text[1:]
    return text


def detail(entry):
    """The section of one function: its call, where it is from, what it does, arguments, return values, example."""
    text = described(entry)
    state = STATE_TITLES[entry["state"]][0]
    since = "since %s" % entry["since"] if entry.get("since") else "in the original game"
    lines = [
        "## %s" % title(entry),
        "",
        "```lua",
        signature(entry),
        "```",
        "",
        "*%s · %s · [source](../../../%s)*" % (state, since, entry["file"]),
        "",
    ]
    for part in (text, entry.get("text")):
        if part:
            lines += [part, ""]
    for change in entry.get("changed", []):
        lines += ["**Changed in %s:** %s" % (change["since"], change["text"]), ""]
    if entry.get("warning"):
        lines += ["> [!WARNING]", "> " + entry["warning"], ""]
    if entry.get("arguments"):
        lines += ["**Arguments**", "", *listed(entry["arguments"]), ""]
    if entry.get("returns"):
        lines += ["**Returns**", "", *listed(entry["returns"]), ""]
    if entry.get("example"):
        lines += ["**Example**", ""]
        if entry.get("example_text"):
            lines += [entry["example_text"], ""]
        lines += ["```lua", entry["example"].rstrip("\n"), "```", ""]
    return lines


def render_details(data):
    """{file name: text} of the pages under docs/reference/lua/, one for each family of functions with a section."""
    groups = {}
    for entry in data["functions"]:
        if detailed(entry):
            groups.setdefault(detail_file(entry), []).append(entry)
    made = {}
    for name, entries in sorted(groups.items()):
        first = entries[0]
        heading = (
            family_title(family(first))
            if family(first)
            else "Global functions (%s)" % STATE_TITLES[first["state"]][0].lower()
        )
        lines = [
            MADE,
            "",
            "# Lua: %s" % heading,
            "",
            "%d function%s this engine adds or changes. [All of them](../%s) · [the reference](../README.md)"
            % (len(entries), "" if len(entries) == 1 else "s", ADDED_PAGE),
            "",
        ]
        for entry in sorted(entries, key=lambda e: (e["name"].lower(), e["state"])):
            lines += detail(entry)
        made[name] = "\n".join(lines)
    return made


def grouped(entries):
    """[(family, entries)], global functions first, then families by name."""
    groups = {}
    for entry in entries:
        groups.setdefault(family(entry), []).append(entry)
    return sorted(groups.items(), key=lambda item: (item[0] != "", item[0].lower()))


def render_added(data):
    added = [entry for entry in data["functions"] if entry["origin"] == "scfa-re"]
    links = anchors(data["functions"])
    changed = [entry for entry in data["functions"] if entry["origin"] != "scfa-re" and entry.get("changed")]
    lines = [
        MADE,
        "",
        "# Lua functions this engine adds",
        "",
        "%d of the engine's %d Lua functions are not in the original game or in FAF's patches to it: mods and FAF's "
        "Lua can call them only on scfa-re. A script that must also run on FAF's game checks first, for example "
        "`if rawget(_G, 'GetRenderFeatures') then ... end`, or for a method "
        "`if unit.SetSelectionBracketPositionOverride then ... end`." % (len(added), len(data["functions"])),
        "",
        "*Since* is the first release that has the function; *%s* means it is on master and not in a release yet. "
        "The full lists, with the game's own functions: %s."
        % (
            UNRELEASED,
            ", ".join("[%s](%s)" % (STATE_TITLES[state][0].lower(), PAGES[state]) for state in PAGES),
        ),
        "",
        LEGEND,
        "",
    ]
    for state in PAGES:
        mine = [entry for entry in added if entry["state"] == state]
        if not mine:
            continue
        lines += [
            "## %s (%d)" % (STATE_TITLES[state][0], len(mine)),
            "",
            STATE_TITLES[state][1][0].upper() + STATE_TITLES[state][1][1:],
            "",
        ]
        for name, entries in grouped(mine):
            lines += ["### " + family_title(name), "", "| Function | What it does | Since |", "|---|---|---|"]
            lines += [
                "| %s | %s | %s |" % (call(entry, links), what(entry), entry["since"])
                for entry in sorted(entries, key=lambda e: e["name"].lower())
            ]
            lines.append("")
    if changed:
        lines += [
            "## Functions of the game that this engine changed (%d)" % len(changed),
            "",
            "| Function | What changed | Since |",
            "|---|---|---|",
        ]
        for entry in sorted(changed, key=lambda e: title(e).lower()):
            for change in entry["changed"]:
                lines.append("| %s | %s | %s |" % (call(entry, links), cell(change["text"]), change["since"]))
        lines.append("")
    return "\n".join(lines)


def render_state(data, state):
    mine = [entry for entry in data["functions"] if entry["state"] == state]
    links = anchors(data["functions"])
    added = sum(1 for entry in mine if entry["origin"] == "scfa-re")
    name_of_state, about = STATE_TITLES[state]
    lines = [
        MADE,
        "",
        "# Lua functions: %s" % name_of_state.lower(),
        "",
        "%s: %s %d functions, %d of them added by this engine ([only those](%s)). %s"
        % (name_of_state, about, len(mine), added, ADDED_PAGE, LEGEND),
        "",
    ]
    for name, entries in grouped(mine):
        lines += ["## " + family_title(name), "", "| Function | Help | Added |", "|---|---|---|"]
        lines += [
            "| %s | %s | %s |" % (call(entry, links), what(entry), entry.get("since", ""))
            for entry in sorted(entries, key=lambda e: e["name"].lower())
        ]
        lines.append("")
    return "\n".join(lines)


def pages(data):
    """{path: text} of every page the data makes, the data file among them."""
    made = {API: json.dumps(data, indent=1, ensure_ascii=False) + "\n"}
    made[os.path.join(REFERENCE, ADDED_PAGE)] = render_added(data)
    for name, text in render_details(data).items():
        made[os.path.join(REFERENCE, DETAILS, name)] = text
    for state, name in PAGES.items():
        if any(entry["state"] == state for entry in data["functions"]):
            made[os.path.join(REFERENCE, name)] = render_state(data, state)
    return made


def render(check, release=None, files=None):
    functions, unread = extract(files if files is not None else checkout_sources(ROOT))
    if unread:
        print("not read: %s" % ", ".join("%s %s" % (path, name) for path, name, _ in unread))
        return 1
    original = set(load(ORIGINAL, {"functions": []})["functions"])
    known = {key(entry): entry["since"] for entry in load(API, {"functions": []})["functions"] if "since" in entry}
    signatures = load(SIGNATURES, {"signatures": {}})["signatures"]
    notes = load(NOTES, {"functions": {}})["functions"]
    stale = []
    made = pages(build(functions, original, known, release, signatures, notes))
    folder = os.path.join(REFERENCE, DETAILS)
    for name in sorted(os.listdir(folder)) if os.path.isdir(folder) else []:
        path = os.path.join(folder, name)
        if name.endswith(".md") and path not in made:  # a page of functions that are gone
            stale.append(os.path.relpath(path, ROOT).replace("\\", "/"))
            if not check:
                os.remove(path)
    for path, text in made.items():
        current = None
        if os.path.isfile(path):
            with open(path, encoding="utf-8") as handle:  # as text: a Windows checkout may hold its own line ends
                current = handle.read()
        if current == text:
            continue
        stale.append(os.path.relpath(path, ROOT).replace("\\", "/"))
        if not check:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w", encoding="utf-8", newline="\n") as handle:
                handle.write(text)
    if check and stale:
        print("out of step with the source: %s; run `python tools/docs/lua_api.py render`" % ", ".join(stale))
        return 1
    print("%d Lua reference files %s" % (len(stale), "to write" if check else "written"))
    return 0


def check():
    """What the reference still lacks: added functions with an argument of unknown type, and notes for no function."""
    functions, _ = extract(checkout_sources(ROOT))
    notes = load(NOTES, {"functions": {}})["functions"]
    data = build(
        functions,
        set(load(ORIGINAL, {"functions": []})["functions"]),
        {},
        None,
        load(SIGNATURES, {"signatures": {}})["signatures"],
        notes,
    )
    keys = {key(entry) for entry in data["functions"]}
    stale = sorted(name for name in notes if name not in keys)
    for name in stale:
        print("lua-notes.json has %s, which the engine does not register" % name)
    added = [entry for entry in data["functions"] if entry["origin"] == "scfa-re"]
    untyped = [e for e in added if any("type" not in item and "fields" not in item for item in e.get("arguments", []))]
    plain = [e for e in added if any("text" not in item for item in [*e.get("arguments", []), *e.get("returns", [])])]
    for entry in untyped:
        names = ", ".join(item.get("name", "?") for item in entry["arguments"] if "type" not in item)
        print("%s (%s): no type for %s" % (title(entry), entry["file"], names))
    print(
        "%d added functions: %d with an argument of unknown type, %d with an argument or return value not described, "
        "%d with an example" % (len(added), len(untyped), len(plain), sum(1 for e in added if e.get("example")))
    )
    return 1 if stale else 0


def write_signatures(folder):
    """Writes lua-signatures.json: FAF's annotation of every function the engine registers."""
    engine = folder if os.path.isfile(os.path.join(folder, "Sim.lua")) else os.path.join(folder, "engine")
    found = read_annotations(engine)
    functions, _ = extract(checkout_sources(ROOT))
    wanted = set()
    for entry in functions:
        wanted.update(key({**entry, "state": state}) for state in (entry["state"], "core"))
    commit = subprocess.run(
        ["git", "-C", engine, "rev-parse", "HEAD"], capture_output=True, text=True, check=False
    ).stdout.strip()
    data = {
        "about": "Arguments and return values of the game's Lua functions, from the annotated engine Lua of "
        "FAForever/fa (engine/Sim.lua, User.lua, Core.lua, Unsafe.lua and the class files beside them)%s. Only "
        "functions this engine registers are kept. Made by `tools/docs/lua_api.py signatures`."
        % (" at commit " + commit if commit else ""),
        "signatures": {each: found[each] for each in sorted(found) if each in wanted},
    }
    with open(SIGNATURES, "w", encoding="utf-8", newline="\n") as handle:
        json.dump(data, handle, indent=1, ensure_ascii=False)
        handle.write("\n")
    print("%d signatures of %d annotated functions kept" % (len(data["signatures"]), len(found)))
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)
    extracting = commands.add_parser("extract")
    extracting.add_argument("--root", default=ROOT)
    extracting.add_argument("--ref", help="a commit or tag to read instead of the checkout")
    extracting.add_argument("--out")
    rendering = commands.add_parser("render")
    rendering.add_argument("--check", action="store_true")
    releasing = commands.add_parser("release")
    releasing.add_argument("tag")
    signing = commands.add_parser("signatures")
    signing.add_argument("--engine", required=True, help="a checkout of FAForever/fa, or its engine folder")
    commands.add_parser("check")
    options = parser.parse_args(argv)
    if options.command == "check":
        return check()
    if options.command == "signatures":
        return write_signatures(options.engine)
    if options.command == "render":
        return render(options.check)
    if options.command == "release":
        return render(False, release=options.tag)
    if options.command == "extract":
        functions, unread = extract(commit_sources(options.ref) if options.ref else checkout_sources(options.root))
        for path, name, group in unread:
            print("not read: %s %s %s" % (path, name, group), file=sys.stderr)
        if options.out:
            with open(options.out, "w", encoding="utf-8", newline="\n") as handle:
                json.dump(functions, handle, indent=1, ensure_ascii=False)
                handle.write("\n")
        print("%d functions, %d not read" % (len(functions), len(unread)))
        return 1 if unread else 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
