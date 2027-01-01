#!/usr/bin/env python3
"""The list of what differs between systems, processors, compilers and libraries, made from the marks in the code.

    platforms.py render [--check]    the tables and the map in docs/platforms/, and the count of what has no mark
    platforms.py check               that, and whether each mark is whole and each new branch or raw form has one

A mark is a comment at the one owner of a difference:

    GUARDED(sim-parity): <what is kept, in one sentence>
    - **Place:** <address of its section in docs/platforms/>
    - **Differs:** ...  **Right:** ...  **Use:** ...  **Never:** ...
    - **Test:** <Suite.Name, or the file of a check>, or **Gap:** <address of its issue>

`GUARDED(platform)` is for a difference that cannot reach the simulation. Two short forms stand at a branch elsewhere:

    GUARDED(sim-parity): <address of the owner's section>          it takes part in that difference
    GUARDED(sim-parity): equal results, shown by <Suite.Name>      a faster path

Behind an `#if` the first of them can be only `// <layer>/<class>#<key>`. A file that exists for one difference has
`GUARDED(sim-parity): all of this file: <address of the owner's section>` once.

No mark is needed where a branch only includes, sets warnings or checks a size, nor at a faster path of some processors
that names its switch, a console variable, at its start: `#if SCFA_ARCH_64BIT // sim_TaskSleep`.
docs/platforms/faster-paths.md lists those by switch.

The upper part of each page of docs/platforms/ is written by hand: the standard of its class. How and why:
docs/rules/every-platform-difference-has-one-owner-and-a-mark.md.
"""

from __future__ import annotations

import argparse
import fnmatch
import functools
import itertools
import json
import os
import re
import subprocess
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
FOLDER = "docs/platforms/"
MAP = FOLDER + "README.md"
FASTER = FOLDER + "faster-paths.md"
COUNTS = FOLDER + "branches.json"
BASE = "BASE_COMMIT"  # the variable with the commit before a change, whose counts nothing may raise
ADDRESS = "https://github.com/Draiget/scfa-re/blob/master/" + FOLDER
ISSUE = re.compile(r"https://github\.com/Draiget/scfa-re/issues/\d+")
RULE = "docs/rules/every-platform-difference-has-one-owner-and-a-mark.md"
SIM_PATHS = ".github/scripts/pr-sim-impact.js"
SIM_SOURCES = "src/sim_sources.cmake"
LOOKED_AT = ("src", "cmake", "tests", "docs/platforms", ".github/workflows", SIM_PATHS)
CODE = (".h", ".hpp", ".inl", ".c", ".cpp")
MADE = (
    "<!-- Below: made by tools/docs/platforms.py from the marks in the code. "
    "Change a mark and run `render`, don't edit. -->"
)
LAYERS = (
    ("math", "Math", ("rounding", "nan-and-zero", "math-library", "conversions", "simd")),
    ("data", "Data", ("types-and-layout", "text-and-numbers")),
    ("order", "Order", ("containers-and-sorting", "threads-and-memory")),
    ("system", "System", ("files-and-paths", "threads-and-programs", "network", "time", "window-and-input")),
)
CLASSES = tuple("%s/%s" % (layer, name) for layer, _, names in LAYERS for name in names)
STANDARD = ("Use", "Never", "Why", "Check")  # what the upper part of each page says
FIELDS = ("Place", "Differs", "Right", "Use", "Never", "Test", "Gap")
NEEDED = ("Differs", "Right", "Use", "Never")

MARK = re.compile(r"GUARDED\((sim-parity|platform)\):")
FIELD = re.compile(r"^- \*\*(\w+):\*\*\s*")
BEHIND = re.compile(r"^\s*#\s*if\b.*//\s*([a-z]+/[a-z-]+)#([\w-]+)\s*$")
COMMENT = re.compile(r"^\s*(?:/\*\*?|\*(?!/)|///?|#)(?:\s|$)")
TEST = re.compile(r"\b([A-Z]\w+)\.([A-Z]\w+)\b")
EQUAL = re.compile(r"^equal results, shown by `?([A-Z]\w+\.[A-Z]\w+)`?")
BRANCH = re.compile(
    r"^\s*#\s*(?:el)?if.*(?:SCFA_(?:PLATFORM|ARCH)_|SCFA_SOFT_X87|MOHO_USE_SSE2|_WIN32|_WIN64|__linux__|__APPLE__"
    r"|__ANDROID__|_M_(?:IX86|X64|AMD64|ARM64|ARM)|__x86_64__|__i386__|__aarch64__|__arm|__clang__|_MSC_VER|__GNUC__"
    r"|__GLIBC|_LIBCPP|__LP64__|INTPTR_MAX|__SIZEOF_|__SSE|__AVX|__FMA)"
)
WHOLE = "all of this file: "
PROCESSOR = re.compile(r"^\s*#\s*if\b(?!.*(?:PLATFORM|SOFT_X87)).*(?:SCFA_ARCH_|INTPTR_MAX|__SIZEOF_INT128__)")
IDLE = re.compile(r"\s*(?:$|//|#|static_assert\b|/\*(?!.*\*/\s*\S)|\*(?:\s|/|$))")  # a line that computes nothing
VARIABLE = re.compile(r"\bTConVar<\s*\w+\s*>\s+[\w:]+[({]\s*\"(\w+)\"\s*,\s*((?:\"(?:[^\"\\]|\\.)*\"\s*)*)")
BEGINNING = 8  # the lines behind an #if, a comment's /** and */ not counted, in which a faster path names its switch
# What a class forbids in the simulation's files and in those that read the same texts: {class: (the raw form, what to
# write, {file: (the one that it may have, why)})}.
READERS = ("src/moho/net/", "src/scfa/core/containers/", "src/scfa/core/reflection/")
RAW = {
    "math/rounding": (
        re.compile(r"\b(?:SetX87PrecisionControl|HoldCLocale|_controlfp(?:_s)?|_mm_setcsr|fesetround)\s*\("),
        "platform::SetUpSimulationThread at the start of a thread",
        {
            "src/moho/sim/CArmyStats.cpp": ("SetX87PrecisionControl", "a window that asks for a folder may change it"),
            "src/moho/net/LauncherLink.cpp": ("SetX87PrecisionControl", "Windows' shell may change it"),
            "src/moho/sim/CWldSessionLoaderImpl.cpp": (
                "SetX87PrecisionControl",
                "the main thread loads itself when the loading is interlocked",
            ),
        },
    ),
    "math/math-library": (
        re.compile(r"(?<![\w.>])(?:s?rand(?:_r)?|[dlm]rand48)\s*\("),
        "Random in a script and CRandomStream in the engine",
        {},
    ),
    "data/text-and-numbers": (
        re.compile(
            r"(?<![\w.>])_?(?:ato[fil]|strto(?:[dfl]|ld|ul)|wcsto(?:[dfl]|ld|ul)|_wto[fil]|v?[fs]?w?scanf(?:_s)?"
            r"|sto(?:[ifdl]|ul|ld)|setlocale|strcoll|strxfrm|wcscoll|localeconv)\s*\("
        ),
        "platform::ReadFloat, ReadInt, ReadUnsigned or ReadNumber of src/platform/NumberText.h, strcmp for an order",
        {"src/lua/LuaObjectIoLib.inl": ("fscanf", "only the start-up file has the library io")},
    ),
    "system/window-and-input": (
        re.compile(
            r"\b(?:SDL_[A-Z]\w+|GetAsyncKeyState|GetKey(?:board)?State|[GS]etCursorPos|CreateWindow(?:Ex)?[AW]?"
            r"|PeekMessage[AW]?|GetForegroundWindow|GetSystemMetrics)\s*\("
        ),
        "a command, which goes to every player",
        {},
    ),
}
# What a class allows where nothing of the simulation follows from it, which no program can see: {class: (the raw form,
# what to write)}. Each file has its count as for the branches: a new one needs a mark.
# In the programs around the simulation most texts are an option or a port, so what RAW refuses is counted there.
AROUND = {"data/text-and-numbers": ("src/headless/", "src/moho/app/", "src/remote/", "src/server/")}
COUNTED = {
    "data/types-and-layout": (
        re.compile(r"(?<!long )\blong\b(?! (?:long|double)\b)"),
        "a type with its size in the name",
    ),
    "data/text-and-numbers": (
        re.compile(r"(?<![\w.>])(?:std::)?(?:ato[fil]|strto(?:[dfl]|ld|ul)|v?s?scanf|sto(?:[ifdl]|ul|ld))\s*\("),
        "platform::ReadFloat, ReadInt, ReadUnsigned or ReadNumber",
    ),
    "math/math-library": (
        re.compile(
            r"\bstd::(?:random_device|mt19937(?:_64)?|minstd_rand0?|default_random_engine|\w+_distribution|shuffle)\b"
        ),
        "Random in a script and CRandomStream in the engine",
    ),
    "math/conversions": (
        re.compile(
            r"\bstatic_cast<\s*(?:std::)?"
            r"(?:u?int(?:8|16|32|64)_t|unsigned(?: (?:int|long|char))?|int|long|short|size_t)\s*>"
            r"\s*\(\s*(?:std::)?(?:floor|ceil|round|trunc|rint|nearbyint)f?\s*\("
        ),
        "fa::RoundToInt, FloorToIntX87, CeilToIntX87 or TruncateToInt of src/legacy/math/X87Math.h",
    ),
    "math/simd": (
        re.compile(r"\b_mm(?:256|512)?_\w+\s*\(|\bv(?:ld|st)[1-4]q?_\w+\s*\(|\bv\w+q?_[fsu](?:8|16|32|64)\s*\("),
        "moho::math::simd",
    ),
    "order/containers-and-sorting": (
        re.compile(r"\bstd::(?:ranges::)?(?:sort|partial_sort|partial_sort_copy|nth_element|hash)\b"),
        "fa::sort, or an order that leaves no two items equal",
    ),
    "system/network": (
        re.compile(
            r"(?<![\w.>])(?:socket|WSASocket[AW]?|WSAStartup|getaddrinfo|GetAddrInfoW|gethostbyname"
            r"|inet_(?:addr|ntoa|pton|ntop)|recvfrom|sendto|WSA(?:Recv|Send)(?:From|To)?)\s*\("
        ),
        "platform::net or platform::http",
    ),
    "system/files-and-paths": (
        re.compile(r"\b(?:FindFirstFile\w*|(?:recursive_)?directory_iterator|opendir|readdir|scandir)\b"),
        "the engine's own file functions",
    ),
    "system/time": (
        re.compile(
            r"\b(?:steady_clock|system_clock|high_resolution_clock|QueryPerformanceCounter|GetTickCount(?:64)?"
            r"|timeGetTime|GetSystemTime\w*|GetLocalTime|clock_gettime|gettimeofday|__rdtsc)\b|\bstd::time\s*\("
            r"|\btime::(?:Timer|GetCycle|GetSystemTimer)\b"
        ),
        "the number of the tick",
    ),
}
BRANCHES = "branches"


class Mark:
    def __init__(self, kind, line, end, sentence, fields):
        self.kind = kind
        self.line = line
        self.end = end  # the last line of its comment
        self.sentence = sentence
        self.fields = fields

    @property
    def place(self):
        """`<layer>/<class>`, `<key>` of an owner's mark or of one that takes part, else None."""
        short = self.sentence.removeprefix(WHOLE)
        address = self.fields.get("Place") or (short if short.startswith("https:") else "")
        found = re.fullmatch(re.escape(ADDRESS) + r"([\w/-]+)\.md#([\w-]+)", address.rstrip("."))
        return (found[1], found[2]) if found else None

    @property
    def owns(self):
        return bool(self.fields)

    @property
    def equal(self):
        """The test of a faster path, or None."""
        found = EQUAL.match(self.sentence)
        return found[1] if found else None


def marks_of(text):
    """The marks of a file that speak of a platform: each in the form above. Others with the same word stay out."""
    lines = text.split("\n")
    marks = []
    for number, line in enumerate(lines):
        behind = BEHIND.match(line)
        if behind:
            marks.append(Mark("sim-parity", number + 1, number, "%s%s.md#%s" % (ADDRESS, *behind.groups()), {}))
            continue
        found = MARK.search(line)
        if not found or not COMMENT.match(line):
            continue
        words = [line[found.end() :].strip()]
        end = number
        for next_line in lines[number + 1 :]:
            if not COMMENT.match(next_line) or next_line.strip().startswith("/*") or MARK.search(next_line):
                break
            end += 1
            words.append(COMMENT.sub("", next_line, count=1).replace("*/", "").strip())
        sentence, fields, name = "", {}, None
        for word in words:
            field = FIELD.match(word)
            if field:
                name = field[1]
                fields[name] = word[field.end() :].strip()
            elif not word:
                if name:  # behind the last field the comment speaks of something else
                    break
            elif name:
                fields[name] = (fields[name] + " " + word).strip()
            else:
                sentence = (sentence + " " + word).strip()
        mark = Mark(found[1], number + 1, end + 1, sentence.replace("*/", "").strip(), fields)
        ours = found[1] == "platform" or "Place" in fields or any(field in fields for field in ("Differs", "Gap"))
        if ours or mark.place or mark.equal:
            if not mark.place and "Place" not in fields and not mark.equal:
                mark.fields.setdefault("Place", "")
            marks.append(mark)
        elif sentence.startswith(("https:", "equal results", WHOLE)):
            mark.fields["Place"] = ""  # a short form that is not right
            marks.append(mark)
    return marks


def spans(lines, marks):
    """The lines that each mark stands for: [(first, last)]."""
    return [(0, len(lines)) if mark.sentence.startswith(WHOLE) else (mark.line, reach(lines, mark)) for mark in marks]


def reach(lines, mark):
    """The last line that a mark stands for: the end of the `#if`, function or block that begins behind it."""
    first = next((at for at in range(mark.end, len(lines)) if lines[at].strip()), len(lines) - 1)
    if re.match(r"\s*#\s*if", lines[first]):
        depth = 0
        for at in range(first, len(lines)):
            word = re.match(r"\s*#\s*(if|endif)", lines[at])
            if word:
                depth += 1 if word[1] == "if" else -1
                if not depth:
                    return at + 1
        return len(lines)
    margin = len(lines[first]) - len(lines[first].lstrip())
    for at in range(first, len(lines)):
        line = lines[at]
        if line.strip().startswith("}") and len(line) - len(line.lstrip()) <= margin:
            return at + 1
    return len(lines)


def switches(texts):
    """The console variables that can turn a path of the simulation, with their help: {name: help}. What draws or
    belongs to the interface turns none."""
    return {
        found[1]: "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', found[2]))
        for name, text in texts.items()
        if name.startswith("src/") and "TConVar<" in text
        for found in VARIABLE.finditer(text)
        if not found[1].startswith(("ren_", "ui_", "cam_", "snd_"))
    }


def idle(lines, number):
    """Whether no side of the branch on this line computes anything: it includes, sets warnings or checks a size."""
    depth, check, some = 1, False, False
    for line in lines[number:]:
        word = re.match(r"\s*#\s*(if|endif|define)", line)
        depth += {"if": 1, "endif": -1}.get(word[1], 0) if word else 0
        if not depth:
            return some
        check = check or re.match(r"\s*static_assert\b", line) is not None
        some = some or check or re.match(r"\s*#\s*(?:include|pragma)\b", line) is not None
        if (not check and not IDLE.match(line)) or (word and word[1] == "define"):
            return False
        check = check and not line.split("//")[0].rstrip().endswith(";")
    return False


def switched(lines, number, known_ones):
    """The switches that the branch on this line names at its start, when only some processors have it."""
    if not PROCESSOR.match(lines[number - 1]):
        return []
    named, depth = re.findall(r"\w+", lines[number - 1].partition("//")[2]), 0
    behind = (line for line in lines[number:] if line.strip() not in ("/**", "*/"))
    for line in itertools.islice(behind, BEGINNING):
        word = re.match(r"\s*#\s*(if|else|elif|endif)", line)
        if word and not depth and word[1] != "if":
            break
        depth += {"if": 1, "endif": -1}.get(word[1], 0) if word else 0
        named += re.findall(r"\w+", line)
    return sorted(set(named) & set(known_ones))


def unmarked(text, marks, known_ones=()):
    """The lines of the branches that no mark stands for: it stands inside of the branch, or before it. An #elif
    belongs to its #if. One that computes nothing needs none, nor a faster path that names its switch."""
    lines, found, open_ones = text.split("\n"), [], []
    reaches = spans(lines, marks)
    for number, line in enumerate(lines, 1):
        word = re.match(r"\s*#\s*(ifdef|ifndef|if|elif|endif)\b", line)
        if not word:
            continue
        if word[1] == "endif":
            if open_ones:
                open_ones.pop()
            continue
        if word[1] != "elif":
            # Straight behind the #if, a mark speaks of the branch it stands in.
            open_ones.append(any(from_line <= number <= to or from_line == number + 1 for from_line, to in reaches))
        if not BRANCH.match(line) or (open_ones and open_ones[-1]):
            continue
        if not idle(lines, number) and not switched(lines, number, known_ones):
            found.append(number)
    return found


SYSTEMS = (
    "Linux x64",
    "Android x64",
    "ARM64 with Android's C library",
    "Windows x64",
    "Windows x64 on demand",
    "Windows x86 on demand",
    "macOS ARM64",
)


class Tests:
    """Where a test stands, and on which systems GitHub runs it."""

    def __init__(self, texts):
        self.texts = texts
        self.files = {}
        for name, text in texts.items():
            if name.startswith("tests/") and name.endswith(".cpp"):
                for suite, test in re.findall(r"\bTEST(?:_F|_P)?\(\s*(\w+)\s*,\s*(\w+)\s*\)", text):
                    self.files[suite + "." + test] = name
        self.targets = [  # (program, its files, the CMake file); a comment in a list of files can have a bracket
            (program, sources, name)
            for name, text in texts.items()
            if name.endswith(("CMakeLists.txt", ".cmake")) and "add_executable" in text
            for program, sources in re.findall(
                r"\badd_executable\(([\w-]+)([^)]*)\)", re.sub(r"(?m)(^|\s)#.*", "", text)
            )
        ]
        self.systems = functools.lru_cache(maxsize=None)(self.systems)

    def programs(self, file):
        """The programs that a CMake file makes of this one, with those files."""
        found = {}
        for program, sources, name in self.targets:
            if re.search(r"[\s/\"]" + re.escape(os.path.basename(file)) + r"\b", sources):
                found.setdefault(program, set()).add(name)
        return found

    def systems(self, test):
        android = self.texts.get(".github/workflows/android-sim.yml", "")
        replays = self.texts.get(".github/workflows/replay-check.yml", "")
        windows = self.texts.get(".github/workflows/windows-commands.yml", "")
        macos = self.texts.get(".github/workflows/macos-vulkan.yml", "")
        memory = self.texts.get(".github/workflows/asan.yml", "")  # each test that the Windows build has
        found = set()

        def starts(place, program):
            """Whether a line of the Android workflow starts this test of the program: a filter can leave it out."""
            for rest in re.findall(place + re.escape(program) + r"(?![\w-])([^\n]*)", android):
                chosen = re.search(r"--gtest_filter='?([^'\s-]*)", rest)
                if not chosen or any(fnmatch.fnmatchcase(test, each) for each in chosen[1].split(":")):
                    return True
            return False

        for program, where in self.programs(self.files[test]).items():
            word = re.escape(program) + r"(?![\w-])"
            if any(name != "tests/CMakeLists.txt" for name in where):  # that one is the Windows build's
                found.add("Linux x64")
            if starts("android-x64-release/", program):
                found.add("Android x64")
            if starts(r"\bbin/", program):
                found.add("ARM64 with Android's C library")
            if re.search(r"--target[^\n]* " + word, windows) or (
                any(name.startswith("tests/") for name in where) and "scfa.cmd test memory" in memory
            ):
                found.add("Windows x64")
            if re.search(r"--target[^\n]* " + word, macos):
                found.add("macOS ARM64")
            for system in re.findall(r"platform: windows-(x64|x86)[^\n]*tests: " + word, replays):
                found.add("Windows %s on demand" % system)
        return [system for system in SYSTEMS if system in found]


def read(name):
    with open(os.path.join(ROOT, name), encoding="utf-8", errors="replace", newline="") as handle:
        return handle.read().replace("\r\n", "\n")


def write(name, text):
    with open(os.path.join(ROOT, name), "w", encoding="utf-8", newline="\n") as handle:
        handle.write(text)


def checkout():
    """Every text that this program looks at, by its path."""
    listed = subprocess.run(
        ["git", "-C", ROOT, "ls-files", "-z", "--cached", "--others", "--exclude-standard", "--", *LOOKED_AT],
        capture_output=True,
        encoding="utf-8",
        check=True,
    ).stdout.split("\0")
    kinds = (".h", ".hpp", ".inl", ".c", ".cpp", ".cmake", ".txt", ".md", ".json", ".yml", ".js")
    return {
        name: read(name)
        for name in sorted(set(listed))
        if name.endswith(kinds) and os.path.isfile(os.path.join(ROOT, name))
    }


def simulation(texts):
    """What tells whether a file belongs to the simulation: a folder of the list that labels pull requests, or a source
    of the programs without a window. A header goes with the source of its name."""
    script = texts[SIM_PATHS]
    rows = re.search(r"const SIM_PATHS = \[(.*?)\];", script, re.DOTALL)
    paths = [re.compile(row.replace(r"\/", "/")) for row in re.findall(r"^\s*/(.+)/,$", rows[1], re.MULTILINE)]
    lists = {}
    for name in ("_scfa_client_only_patterns", "_scfa_sim_patterns"):
        row = re.search(r"set\(%s\n(.*?)\)\n(?:\n|$)" % name, texts[SIM_SOURCES], re.DOTALL)[1]
        row = re.sub(r"(?m)^\s*#.*", "", row)
        lists[name] = [re.compile(each.replace("\\\\", "\\")) for each in re.findall(r'"([^"]+)"', row)]

    def belongs(name):
        if any(path.search(name) for path in paths):
            return True
        if not name.startswith(("src/moho/", "src/legacy/", "src/lua/")):  # what else is linked computes no game
            return False
        source = os.path.splitext(name[len("src/") :])[0] + ".cpp"
        client, sim = lists["_scfa_client_only_patterns"], lists["_scfa_sim_patterns"]
        return any(each.search(source) for each in sim) or not any(each.search(source) for each in client)

    return belongs


def owners(texts):
    """The marks of src/ and cmake/: {file: [mark]}."""
    return {
        name: marks
        for name, text in texts.items()
        if name.startswith(("src/", "cmake/")) and ("GUARDED(" in text or re.search(r"//\s*[a-z]+/[a-z-]+#", text))
        for marks in [marks_of(text)]
        if marks
    }


def uncounted(text, marks, kind, known_ones):
    """The lines of a kind that no mark stands for: the branches, or the raw forms of a class."""
    if kind == BRANCHES:
        return unmarked(text, marks, known_ones)
    form = COUNTED[kind][0]
    if not form.search(text):
        return []
    lines = text.split("\n")
    reaches = spans(lines, [mark for mark in marks if mark.equal or (mark.place or [""])[0] == kind])
    return [
        number
        for number, line in enumerate(lines, 1)
        if not COMMENT.match(line)
        and form.search(line.split("//")[0])
        and not any(from_line <= number <= to for from_line, to in reaches)
    ]


def files_of_the_simulation(texts):
    belongs = simulation(texts)
    return [name for name in texts if name.startswith("src/") and name.endswith(CODE) and belongs(name)]


def counted(texts, marks):
    """What has no mark in the simulation's files: {kind: {file: [line]}}."""
    files, known_ones = files_of_the_simulation(texts), switches(texts)
    found = {kind: {} for kind in (BRANCHES, *COUNTED)}
    for kind, places in found.items():
        for name in [name for name in texts if name.startswith(AROUND[kind])] if kind in AROUND else files:
            lines = uncounted(texts[name], marks.get(name, []), kind, known_ones)
            if lines:
                places[name] = lines
    return found


def stored(text, kind):
    """The counts of a kind in a text of COUNTS, or None when it has none yet."""
    table = json.loads(text)
    return table[BRANCHES] if kind == BRANCHES else table.get("raw", {}).get(kind)


def what(kind, count):
    """The name of what is counted, and what to do about a new one."""
    if kind == BRANCHES:
        return "%d branches for a platform have" % count, "Give the new one a mark"
    return "%d raw forms of %s have" % (count, kind), "Write %s, or give the new one a mark" % COUNTED[kind][1]


def raw_forms(texts):
    """The raw forms of a class in the simulation's files, outside of comments: [text]."""
    of_the_simulation = simulation(texts)
    found = []
    for page, (form, instead, allowed) in RAW.items():
        used = set()
        for name, text in texts.items():
            if not (name.startswith("src/") and name.endswith(CODE) and form.search(text)):
                continue
            if not (name.startswith(READERS) or of_the_simulation(name)):
                continue
            for number, line in enumerate(text.split("\n"), 1):
                word = None if COMMENT.match(line) else form.search(line.split("//")[0])
                if word and name in allowed and allowed[name][0] == word[0].rstrip("( "):
                    used.add(name)
                elif word:
                    found.append(
                        "%s:%d: `%s` gives another result on another system. Write %s: %s%s.md"
                        % (name, number, word[0].rstrip("( "), instead, FOLDER, page)
                    )
        found += [
            "%s: it has no raw form of %s any more. Take it out of RAW in tools/docs/platforms.py" % (name, page)
            for name in sorted(set(allowed) - used)
            if name in texts
        ]
    return found


def known(texts, kind, found):
    """The count that each file may have. A file that moved keeps that of its old place."""
    counts = stored(texts[COUNTS], kind) if COUNTS in texts else None
    if counts is None:  # the first time, or it was deleted: `raised` compares with the commit before
        return {name: len(lines) for name, lines in found.items()}
    gone = {os.path.basename(name): count for name, count in counts.items() if name not in texts}
    return {name: counts.get(name, gone.get(os.path.basename(name), 0)) for name in found}


def raised(texts, before):
    """The files with more that has no mark than the commit before had: [text]. `before(path)` is a text of it."""
    counts = before(COUNTS)
    if counts is None:
        return []
    now = counted(texts, owners(texts))
    return [text for kind, found in now.items() for text in raised_of(texts, before, kind, found, counts)]


def raised_of(texts, before, kind, now, counts):
    """`raised` for one kind."""
    old, found, known_ones = stored(counts, kind) or {}, [], switches(texts)
    for name, lines in now.items():
        if len(lines) <= old.get(name, 0):
            continue
        places = (
            [name]
            if before(name) is not None
            else [other for other in old if other not in texts and os.path.basename(other) == os.path.basename(name)]
        )
        about, instead = what(kind, len(lines))
        # What this program did not count yet, such as a folder that became the simulation's, is not new either.
        had = [
            max(old.get(place, 0), len(uncounted(before(place) or "", marks_of(before(place) or ""), kind, known_ones)))
            for place in places
        ]
        if len(lines) > max(had, default=0):
            found.append(
                "%s: %s no mark, and the commit before has %d. %s, and leave %s to `platforms.py render`: %s"
                % (name, about, max(had, default=0), instead, COUNTS, RULE)
            )
    return found


# --- the pages ----------------------------------------------------------------------------------------------------


def written(text):
    """A comment's text as Markdown shows it: what stands outside of backticks means nothing there."""
    parts = text.split("`")
    parts[::2] = [re.sub(r"([\\*_\[\]])", r"\\\1", part).replace("<", "&lt;") for part in parts[::2]]
    return "`".join(parts).replace("|", "\\|")


def link(name, up):
    return "[`%s`](%s%s)" % (os.path.basename(name), up, name)


def shown(text, tests, up):
    """A field Test: each test and file in it with a link, and the systems on which GitHub runs each test."""
    runs = {}

    def test(found):
        name = found[0]
        if name not in tests.files:
            return name
        runs[name] = ", ".join(tests.systems(name)) or "no system"
        return "[`%s`](%s%s)" % (name, up, tests.files[name])

    text = TEST.sub(test, written(text.replace("`", "")).replace("\\_", "_"))
    text = re.sub(r"(?<![\w/(])((?:cmake|tests|tools|\.github)/[\w./-]+\.\w+)", lambda found: link(found[1], up), text)
    if len(set(runs.values())) > 1:
        return text + ". GitHub runs " + "; ".join("`%s` on %s" % run for run in runs.items())
    return text + (". GitHub runs %s on %s" % ("it" if len(runs) == 1 else "each", *set(runs.values())) if runs else "")


def sections(name, marks, tests):
    """The lower part of the page of a class."""
    up = "../" * (FOLDER.count("/") + name.count("/"))
    own, others = [], {}
    for file, listed in marks.items():
        for mark in listed:
            if mark.place and mark.place[0] == name:
                if mark.owns:
                    own.append((mark.place[1], file, mark))
                else:
                    others.setdefault(mark.place[1], set()).add(file)
    out = [MADE, ""]
    for title, gaps, none in (
        ("Places", False, "None yet."),
        ("Gaps", True, "None known."),
    ):
        out += ["## " + title, ""]
        rows = sorted((row for row in own if ("Gap" in row[2].fields) == gaps), key=lambda row: row[0])
        if not rows:
            out += [none, ""]
        for key, file, mark in rows:
            where = ", ".join(link(each, up) for each in [file, *sorted(others.get(key, set()) - {file})])
            heading = "### " + key[0].upper() + key[1:].replace("-", " ")
            sentence = mark.sentence.removeprefix(WHOLE)
            sentence = written(sentence[0].upper() + sentence[1:])
            out += [heading, "", sentence, "", "| | |", "|---|---|", "| **Place** | %s |" % where]
            if mark.kind == "platform":
                out[-1] += "\n| **Simulation** | it cannot reach it |"
            for field in ("Differs", "Right", "Use", "Never"):
                out.append("| **%s** | %s |" % (field, written(mark.fields.get(field, ""))))
            if "Test" in mark.fields:
                out.append("| **Test** | %s |" % shown(mark.fields["Test"], tests, up))
            if gaps:
                number = mark.fields["Gap"].rstrip(".").rsplit("/", 1)[-1]
                out.append("| **Gap** | [#%s](%s) |" % (number, mark.fields["Gap"].rstrip(".")))
            out.append("")
    return "\n".join(out).rstrip("\n") + "\n"


def the_map(texts, marks, tests, counts, raw):
    """The lower part of the README."""
    out = [MADE, "", "## Classes", "", "| Layer | Class | Places | Gaps |", "|---|---|---:|---:|"]
    for layer, title, names in LAYERS:
        for name in names:
            own = [
                mark
                for listed in marks.values()
                for mark in listed
                if mark.owns and mark.place and mark.place[0] == layer + "/" + name
            ]
            gaps = sum("Gap" in mark.fields for mark in own)
            heading = re.search(r"^# (.+)$", texts.get(FOLDER + layer + "/" + name + ".md", ""), re.MULTILINE)
            out.append(
                "| %s | [%s](%s/%s.md) | %d | %d |"
                % (title, heading[1] if heading else name, layer, name, len(own) - gaps, gaps)
            )
    out.append("| Build | [The compiler's options](../../cmake/settings/exact.cmake) | | |")
    named = {
        found[0]
        for listed in marks.values()
        for mark in listed
        for found in TEST.finditer(mark.fields.get("Test", "") + " " + (mark.equal or ""))
        if found[0] in tests.files
    }
    out += [
        "",
        "## Where GitHub runs the tests",
        "",
        "The marks name %d tests." % len(named),
        "",
        "| System | Tests |",
        "|---|---:|",
    ]
    out += ["| %s | %d |" % (system, sum(system in tests.systems(test) for test in named)) for system in SYSTEMS]
    out += [
        "",
        "## Branches without a mark",
        "",
        (
            "`#if` and `#elif` in the simulation's code that ask for the system, processor, compiler or library. A new "
            "one needs a mark, and [the count of each file](branches.json) only falls."
        ),
        "",
        "| Folder | Branches |",
        "|---|---:|",
    ]
    folders = {}
    for name, count in counts.items():
        parts = name.split("/")
        folder = "/".join(parts[: 3 if parts[1] in ("moho", "legacy") else 2])
        folders[folder] = folders.get(folder, 0) + count
    out += ["| `%s` | %d |" % (folder, count) for folder, count in sorted(folders.items())]
    out += [
        "| **all** | **%d** |" % sum(counts.values()),
        "",
        "## Raw forms without a mark",
        "",
        (
            "What a class forbids in a decision, in the simulation's files: a clock for a measurement is no fault, and "
            "no program can tell. So each file has [its count](branches.json) here, too, and a new one needs a mark. "
            "For texts and numbers it counts the programs around the simulation: its own files may have none."
        ),
        "",
        "| Class | Places |",
        "|---|---:|",
    ]
    out += ["| [`%s`](%s.md) | %d |" % (kind, kind, sum(files.values())) for kind, files in sorted(raw.items())]
    out += [""]
    return "\n".join(out)


def faster_paths(texts):
    """The lower part of the page of the faster paths: each switch with its places and the tests that turn it."""
    help_of, places = switches(texts), {}
    for name in files_of_the_simulation(texts):
        lines = texts[name].split("\n")
        for number, line in enumerate(lines, 1):
            for switch in switched(lines, number, help_of) if PROCESSOR.match(line) else []:
                places.setdefault(switch, {}).setdefault(name, []).append(number)
    turned = {}
    for name, text in texts.items():
        if name.startswith("tests/") and name.endswith(".cpp"):
            for word in set(re.findall(r"\w+", text)) & set(places):
                turned.setdefault(word, []).append(name)
    out = [MADE, "", "%d switches, %d of them named by a test." % (len(places), len(turned)), ""]
    out += ["| Switch | Files, with the number of branches | Tests |", "|---|---|---|"]
    for switch in sorted(places):
        where = ", ".join("%s %d" % (link(name, "../../"), len(at)) for name, at in sorted(places[switch].items()))
        tests = ", ".join(link(name, "../../") for name in sorted(turned.get(switch, [])))
        out.append("| `%s` | %s | %s |" % (switch, where, tests or "games only"))
    return "\n".join(out) + "\n"


def pages(texts):
    """Every file of docs/platforms/ as it has to be: {path: text}."""
    marks, tests = owners(texts), Tests(texts)
    counts = {}
    for kind, found in counted(texts, marks).items():
        may = known(texts, kind, found)
        counts[kind] = {name: min(len(lines), may[name]) for name, lines in sorted(found.items()) if may[name]}
    unmarked_branches = counts.pop(BRANCHES)
    made = {
        COUNTS: json.dumps(
            {
                "about": "The branches and the raw forms without a mark in each file of the simulation: "
                "tools/docs/platforms.py render lowers a count, and nothing raises one.",
                BRANCHES: unmarked_branches,
                "raw": counts,
            },
            indent=1,
        )
        + "\n"
    }
    for name in CLASSES:
        page = FOLDER + name + ".md"
        upper = texts.get(page, "").split(MADE)[0].rstrip("\n")
        made[page] = upper + "\n\n" + sections(name, marks, tests)
    made[FASTER] = texts.get(FASTER, "").split(MADE)[0].rstrip("\n") + "\n\n" + faster_paths(texts)
    upper = texts.get(MAP, "").split(MADE)[0].rstrip("\n")
    made[MAP] = upper + "\n\n" + the_map(texts, marks, tests, unmarked_branches, counts)
    return made


# --- the check ----------------------------------------------------------------------------------------------------


def wrong_marks(texts, marks, tests):
    """What is wrong with the marks: [text]."""
    found, owner = [], {}

    def tell(file, mark, what):
        found.append("%s:%d: %s" % (file, mark.line, what))

    for file, listed in marks.items():
        for mark in listed:
            if mark.owns:
                if not mark.place or mark.place[0] not in CLASSES:
                    tell(file, mark, "Place is not %s<layer>/<class>.md#<key> of a class there" % ADDRESS)
                    continue
                if mark.place in owner:
                    tell(
                        file,
                        mark,
                        "%s#%s has its owner in %s. A difference is cured once: call that one, or keep only the "
                        "address here" % (*mark.place, owner[mark.place]),
                    )
                owner.setdefault(mark.place, "%s:%d" % (file, mark.line))
                for field in NEEDED:
                    if not mark.fields.get(field):
                        tell(file, mark, "the mark has no **%s:**" % field)
                for field in mark.fields:
                    if field not in FIELDS:
                        tell(file, mark, "a mark has no field **%s:**, but %s" % (field, ", ".join(FIELDS)))
                if ("Test" in mark.fields) == ("Gap" in mark.fields):
                    tell(file, mark, "the mark needs a **Test:**, or a **Gap:** with the address of its issue")
                elif "Gap" in mark.fields and not ISSUE.fullmatch(mark.fields["Gap"].rstrip(".")):
                    tell(file, mark, "**Gap:** is not the address of an issue")
                elif "Test" in mark.fields:
                    named = [found_test[0] for found_test in TEST.finditer(mark.fields["Test"])]
                    files = re.findall(r"(?:cmake|tests|tools|\.github)/[\w./-]+\.\w+", mark.fields["Test"])
                    if not named and not files:
                        tell(file, mark, "**Test:** names no test and no file of a check")
                    for name in named:
                        if name not in tests.files:
                            tell(file, mark, "there is no test %s" % name)
                    for name in files:
                        if name not in texts and not os.path.isfile(os.path.join(ROOT, name)):
                            tell(file, mark, "there is no file %s" % name)
            elif mark.equal and mark.equal not in tests.files:
                tell(file, mark, "there is no test %s" % mark.equal)
    for file, listed in marks.items():
        for mark in listed:
            if not mark.owns and mark.place and mark.place not in owner:
                tell(file, mark, "no mark owns %s#%s" % mark.place)
    return found


def problems(texts):
    """What is wrong with the marks, the standards and the branches: [text]."""
    marks, tests = owners(texts), Tests(texts)
    found = wrong_marks(texts, marks, tests)
    for name in CLASSES:
        page = FOLDER + name + ".md"
        upper = texts.get(page, "").split(MADE)[0]
        missing = [word for word in STANDARD if "\n- **%s:** " % word not in upper]
        if missing:
            found.append("%s: its standard does not say %s" % (page, ", ".join("**%s:**" % word for word in missing)))
    for kind, now in counted(texts, marks).items():
        may = known(texts, kind, now)
        for name, lines in now.items():
            if len(lines) > may[name]:
                about, instead = what(kind, len(lines))
                found.append(
                    "%s: %s no mark, and %d are known. Lines %s. %s: %s"
                    % (name, about, may[name], ", ".join(map(str, lines)), instead, RULE)
                )
    return found + raw_forms(texts)


class NoCommitBefore(Exception):
    """A comparison was asked for, and there is no commit to compare with."""


def git(*words):
    return subprocess.run(
        ["git", "-C", ROOT, *words], capture_output=True, encoding="utf-8", errors="replace", check=False
    )


def commit_before(asked):
    """The commit before this change. `asked` is what BASE_COMMIT says, or None when nobody set it.

    Without it, here on a computer, it is where the branch left origin/master, and None when that is not here either.
    With it the comparison is a part of the check: a commit that cannot be had is an error, never a check less.
    """
    if asked is None:
        return git("merge-base", "HEAD", "origin/master").stdout.strip() or None
    if not re.fullmatch(r"[0-9a-f]{40}", asked) or not asked.strip("0"):
        raise NoCommitBefore("%s is %r, which names no commit" % (BASE, asked))
    if git("cat-file", "-e", asked + "^{commit}").returncode:  # a checkout of GitHub has one commit alone
        got = git("fetch", "--quiet", "--no-tags", "--depth=1", "origin", asked)
        if got.returncode:
            raise NoCommitBefore("%s is %s, which origin does not give: %s" % (BASE, asked, got.stderr.strip()))
    return asked


def texts_of(commit):
    """A function that gives a text as it was in that commit, and None for a file that it does not have."""

    def text(name):
        shown_file = git("show", "%s:%s" % (commit, name))
        return None if shown_file.returncode else shown_file.stdout.replace("\r\n", "\n")

    return functools.lru_cache(maxsize=None)(text)


def render(check):
    """Writes the pages. When only checking: 1 when a page is out of step or something is wrong, else 0."""
    texts = checkout()
    made = pages(texts)
    old = [name for name, text in made.items() if texts.get(name) != text]
    if check:
        found = problems(texts)
        try:
            before = commit_before(os.environ.get(BASE))
            if before:
                print("The counts of what has no mark are compared with those of %s." % before)
                found += raised(texts, texts_of(before))
            else:
                print("There is no origin/master here to compare the counts of what has no mark with.")
        except NoCommitBefore as error:
            found.append("The counts of what has no mark were compared with nothing: %s." % error)
        # A branch that went is no fault of a change: the next `render` lowers its count, in both files.
        old = [name for name in old if name != COUNTS and without_counts(texts.get(name)) != without_counts(made[name])]
        found += ["%s is out of step with the marks: run `platforms.py render`" % name for name in old]
        for text in found:
            print(text)
        return int(bool(found))
    for name in old:
        write(name, made[name])
    print("%d platform pages written" % len(old))
    return 0


def without_counts(page):
    return (page or "").split("## Branches without a mark")[0]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("what", choices=("render", "check"))
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)
    if render(args.check or args.what == "check"):
        sys.exit(1)
    if args.what == "check" or args.check:
        print("Each mark of a platform's difference is whole, and docs/platforms has them.")


if __name__ == "__main__":
    main()
