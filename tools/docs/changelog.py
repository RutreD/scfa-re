"""The changelog: one data file per version, and the pages people read made from it.

usage: changelog.py draft [--tag TAG] [--sha REF] [--previous TAG] [--force]
       changelog.py render [--check]
       changelog.py next [--sha REF] [--note COMMIT TEXT] [--no-entry COMMIT ...] [--unanswered-ok]

docs/changelog/data/<tag>.json is the source: the version, its date and commit, and its entries by area, each with a
type (new, changed, faster, fixed, removed), and a `summary` line for the list of versions. `render` writes
docs/changelog/<tag>.md for every data file and the list of versions, docs/changelog/README.md; with --check it only
says which page is out of step. `draft` makes a version's
data file from the commits since the previous release: each `Player-Note:` line is an entry under its commit's area
(HEADINGS), typed by the commit (`feat` new, `fix` fixed, `perf` faster) or by a leading `[changed]`, `[removed]` and
so on in the note; each `Api-Note:` line is an entry under "Lua API and mods". `next` does the same for what master has
that no release has yet. The page of a release takes the same entries (tools/release/check/ReleaseNotes.h).

`next` also looks at every commit since the release for one that the page says nothing about: it has no note line at
all, or its note is missing from the data. It names each and ends with 1 until somebody has read it and answered, with
`--note` (the entry it gets) or `--no-entry` (players won't notice it; kept as `no_entry` in the data).
"""

import argparse
import datetime as dt
import json
import os
import re
import subprocess
import sys

import lua_api

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
REPO = "https://github.com/Draiget/scfa-re"
HASH_RE = re.compile(r"^[0-9a-f]{7,40}$")
CHANGELOG_DIR = os.path.join(ROOT, "docs", "changelog")
DATA_DIR = os.path.join(CHANGELOG_DIR, "data")

# The types in the order a page lists them, each with its badge's label and colour.
TYPES = {
    "new": ("New", "1a7f37"),
    "changed": ("Changed", "0969da"),
    "faster": ("Faster", "8250df"),
    "fixed": ("Fixed", "bc4c00"),
    "removed": ("Removed", "cf222e"),
}
# An entry that is a remark on its area, not a change: listed last, without a badge.
NOTE = "note"
COMMIT_TYPES = {"feat": "new", "fix": "fixed", "perf": "faster"}
API_AREA = "Lua API and mods"
# Commit types that never reach a player, unless the commit changes what the game is made of.
QUIET_TYPES = {"docs", "test", "ci", "style"}
GAME_FOLDERS = ("src/", "data/")

# Headings in the order players read them, each with the commit scopes it takes. `perf` commits go to Speed whatever
# their scope; a scope no heading names goes to Other changes. tools/release/check/Notes.cpp has the same ones for the
# notes of a release, and ReleaseHeadings.AreThoseOfTheChangelog of tests/launch compares the two.
HEADINGS = (
    ("Speed", ()),
    ("Gameplay", ("sim", "path", "ai", "unit", "units", "lua", "control")),
    ("Interface", ("ui", "input", "touch", "camera", "hotkeys")),
    ("Launcher", ("launcher", "lobby", "online", "client", "matchmaker", "chat")),
    ("Replays", ("replay", "replays", "rejoin")),
    ("Graphics", ("render", "renderer", "graphics", "visual", "water", "shadows", "particles", "text", "fonts")),
    ("Sound", ("audio", "sound")),
    ("Network", ("net", "ice", "network", "server")),
    ("Crash and desync reports", ("diagnostics", "crash", "desync")),
    ("Linux, macOS and Android", ("linux", "macos", "posix", "android", "platform")),
)
OTHER = "Other changes"

NO_NOTE = {"none", "-", "no", "n/a"}
SUBJECT_RE = re.compile(r"^(?P<type>[a-z]+)(?:\((?P<scope>[^)]*)\))?!?:")
TYPE_PREFIX_RE = re.compile(r"^\[(?P<type>%s)\][ \t]*" % "|".join(TYPES), re.IGNORECASE)
RELEASE_TAG_RE = re.compile(r"^\d{4}\.\d{2}\.\d{3,}$")
NOTE_LINE_RE = re.compile(r"^\s*(?P<kind>Player-Note|Api-Note):[ \t]*(?P<text>.*)$", re.IGNORECASE)
HIGHLIGHT_RE = re.compile(r"^\*\*(.+?)\*\*")
TAG_RE = re.compile(r"^\d{4}\.\d{2}\.\d{3,}(?:-nightly)?$")
NEXT = "next"  # the data of what master has that no release has yet: data/next.json, next.md
NUMBER_RE = re.compile(r"(?<![\w/#&])#(\d+)\b")
PULL_RE = re.compile(r"\(#(\d+)\)\s*$")  # a squash merge ends its title with the pull request's number
KEPT_RE = re.compile(r"(`[^`]*`|\[[^\]]*\]\([^)]*\)|<[^>]*>)")


def git(*args):
    return subprocess.run(["git", *args], capture_output=True, text=True, encoding="utf-8", check=True, cwd=ROOT).stdout


def git_ok(*args):
    """Whether a git command succeeds, such as `merge-base --is-ancestor <commit> <commit>`."""
    return subprocess.run(["git", *args], capture_output=True, cwd=ROOT, check=False).returncode == 0


def previous_release(sha):
    """The newest YYYY.MM.NNN tag (not a nightly) that `sha` descends from, or None. A release made beside master counts
    too: only its changelog is not part of `sha`, so the commit before the tag's is."""
    merged = git("tag", "--merged", sha).split()
    for tag in git("tag", "--sort=-creatordate").split():
        if not RELEASE_TAG_RE.match(tag):
            continue
        beside = git_ok("merge-base", "--is-ancestor", tag + "~1", sha)
        if tag in merged or (beside and not git_ok("merge-base", "--is-ancestor", sha, tag)):
            return tag
    return None


def next_tag(tags, today=None):
    """This month's next number, counting its releases and nightlies alike, as the release workflow's plan job does."""
    month = (today or dt.datetime.now(dt.timezone.utc)).strftime("%Y.%m")
    found = [re.fullmatch(re.escape(month) + r"\.(\d+)(?:-nightly)?", tag) for tag in tags]
    return "%s.%03d" % (month, max((int(match.group(1)) for match in found if match), default=0) + 1)


def heading_for(subject):
    match = SUBJECT_RE.match(subject)
    if not match:
        return OTHER
    if match.group("type") == "perf":
        return "Speed"
    scopes = [scope.strip().lower() for scope in (match.group("scope") or "").split(",")]
    for title, names in HEADINGS:
        if any(scope in names for scope in scopes):
            return title
    return OTHER


def split_type(note, default):
    """(type, text) of a note: a leading `[removed]` names the type, otherwise it is `default`."""
    match = TYPE_PREFIX_RE.match(note)
    if match:
        return match.group("type").lower(), note[match.end() :]
    return default, note


def notes_in(message):
    """(kind, text) of each note line of a commit message, `none` included: ("player-note", "Shadows stay sharp.")."""
    matches = [NOTE_LINE_RE.match(line) for line in message.splitlines()]
    return [(match.group("kind").lower(), match.group("text").strip()) for match in matches if match]


def tells(note):
    """Whether a note's text is one for the page, neither empty nor a form of `none`."""
    return bool(note) and note.lower().rstrip(".") not in NO_NOTE


def entries_from_messages(commits):
    """Areas with entries from (short hash, full message) pairs, oldest first. A note can stand anywhere in a message,
    as a squash merge puts several messages one after another; the same note twice is listed once."""
    areas, seen = {}, set()
    for short, message in commits:
        lines = message.strip().splitlines()
        if not lines:
            continue
        subject = SUBJECT_RE.match(lines[0])
        default = COMMIT_TYPES.get(subject.group("type"), "changed") if subject else "changed"
        heading = heading_for(lines[0])
        pull = PULL_RE.search(lines[0])
        for mark, note in notes_in(message):
            if not tells(note) or note in seen:
                continue
            seen.add(note)
            kind, text = split_type(note, default)
            area = API_AREA if mark == "api-note" else heading
            entry = {"type": kind, "text": text, "commits": [short]}
            if pull:
                entry["pulls"] = [int(pull.group(1))]
            areas.setdefault(area, []).append(entry)
    order = [title for title, _ in HEADINGS] + [API_AREA, OTHER]
    return [{"name": name, "entries": areas[name]} for name in order if name in areas]


def from_commits(tag, sha, previous):
    """A version's data from the commits in previous..sha."""
    log = git(
        "log", "--no-merges", "--reverse", "--format=%h%x01%B%x00", "%s..%s" % (previous, sha) if previous else sha
    )
    commits = [tuple(part.strip("\n").split("\x01", 1)) for part in log.split("\0") if "\x01" in part]
    return {
        "version": tag,
        "date": git("log", "-1", "--format=%cs", sha).strip(),
        "previous": previous,
        "commit": git("rev-parse", sha).strip(),
        "areas": entries_from_messages(commits),
    }


def commits_with_files(since, sha):
    """(short hash, full message, changed files) of each commit in since..sha, oldest first."""
    log = git("log", "--no-merges", "--reverse", "--name-only", "--format=%x02%h%x01%B%x01", "%s..%s" % (since, sha))
    parts = [part.split("\x01") for part in log.split("\x02")[1:]]
    return [(short, message.strip(), files.split("\n")) for short, message, files in parts]


def unanswered(data, commits):
    """The commits, of (short hash, message, files), that `data` says nothing about: [(short hash, title, why)]. A
    commit is answered by an entry with its hash, by the text of its notes in an entry, by `Player-Note: none`, or by
    its hash in the data's `no_entry`. One of a quiet type that leaves the game's own files alone needs no answer."""
    entries = [entry for area in data["areas"] for entry in area.get("entries", [])]
    known = [commit for entry in entries for commit in entry.get("commits", [])] + data.get("no_entry", [])
    texts = {entry["text"] for entry in entries}
    found = []
    for short, message, files in commits:
        if not message or any(same_commit(short, other) for other in known):
            continue
        title = message.splitlines()[0]
        notes = notes_in(message)
        if notes:
            if any(tells(note) and split_type(note, "")[1] not in texts for _, note in notes):
                found.append((short, title, "its note is not in the data"))
            continue
        subject = SUBJECT_RE.match(title)
        quiet = subject and subject.group("type") in QUIET_TYPES
        if not quiet or any(name.startswith(GAME_FOLDERS) for name in files):
            found.append((short, title, "no note"))
    return found


def answer(data, commits, notes, no_entry):
    """Puts the answers of `--note` (pairs of commit and text) and `--no-entry` into `data`. A text can open with its
    type in brackets, as in a commit; its area comes from the commit's title."""

    def named(commit):
        for short, message, _ in commits:
            if HASH_RE.match(commit) and same_commit(short, commit):
                return short, message.splitlines()[0]
        return sys.exit("changelog: %s is no commit since %s" % (commit, data["previous"] or "the start"))

    for commit, text in notes:
        short, title = named(commit)
        if not tells(text.strip()):
            sys.exit("changelog: the note of %s says nothing; --no-entry %s leaves it out" % (short, short))
        # As if the commit had carried it: the type, the area and the pull request come from its title.
        made = entries_from_messages([(short, "%s\n\nPlayer-Note: %s" % (title, " ".join(text.split())))])
        data["areas"] = merged(data["areas"], made)
    left_out = data.get("no_entry", []) + [named(commit)[0] for commit in no_entry]
    if left_out:
        data["no_entry"] = list(dict.fromkeys(left_out))


def report(waiting):
    """Says which commits wait for an answer, and how to give it; nothing when none does."""
    if not waiting:
        return
    print("%d commits that the changelog says nothing about:" % len(waiting))
    for short, title, why in waiting:
        print("  %s %s (%s)" % (short, title, why))
    print(
        "Read each (git show <commit>), then run `python tools/docs/build.py next` again with an answer for each:\n"
        '  --note <commit> "One plain sentence for players."   an entry; may open with [new], [fixed], ...\n'
        "  --no-entry <commit> [<commit> ...]                  players won't notice it"
    )


def linked(text):
    """An entry's text with each `#123` as a link to that pull request or issue. GitHub sends the address of an
    issue on to the pull request when the number is one. Code, links and tags stay as they are."""
    parts = KEPT_RE.split(text)
    made = [
        part if at % 2 else NUMBER_RE.sub(lambda m: "[#%s](%s/issues/%s)" % (m.group(1), REPO, m.group(1)), part)
        for at, part in enumerate(parts)
    ]
    return "".join(made)


def pull_links(entry):
    """Links to the pull requests an entry's commits came from, for the end of its line; none for a number the
    text already names."""
    named = {int(number) for number in NUMBER_RE.findall(entry.get("text", ""))}
    pulls = [number for number in entry.get("pulls", []) if number not in named]
    return "".join(" [#%d](%s/pull/%d)" % (number, REPO, number) for number in pulls)


def merged(areas, more):
    """`areas` with the entries of `more` added, each in its area and after the ones the area has; an entry whose
    text is already there is left out. Areas keep the order of the headings."""
    made = {area["name"]: dict(area, entries=list(area.get("entries", []))) for area in areas}
    for area in more:
        mine = made.setdefault(area["name"], {"name": area["name"], "entries": []})
        texts = {entry["text"] for entry in mine["entries"]}
        mine["entries"] += [entry for entry in area.get("entries", []) if entry["text"] not in texts]
    order = [title for title, _ in HEADINGS] + [API_AREA, OTHER]
    names = [name for name in order if name in made] + [name for name in made if name not in order]
    return [made[name] for name in names if made[name]["entries"] or made[name].get("intro")]


def without_lua_list(areas):
    """`areas` without the entry that lists the new Lua functions, which is written again from the source."""
    made = [dict(area, entries=[e for e in area.get("entries", []) if e.get("made") != "lua"]) for area in areas]
    return [area for area in made if area["entries"] or area.get("intro")]


def next_data(sha):
    """What `sha` has that its newest release doesn't. The entries data/next.json already holds are kept as they
    are written there, so an entry can be reworded by hand; each note of a commit that came after the file was
    written is added. When the file's commit is no longer part of the history (the branch was rebased), the list is
    made from the release again and the entries of commits that are still there keep their words. When a release
    was made since, the list starts again from the release."""
    sha = git("rev-parse", sha).strip()
    previous = previous_release(sha)
    there = git("log", "--no-merges", "--format=%h", "%s..%s" % (previous, sha) if previous else sha).split()
    path = os.path.join(DATA_DIR, NEXT + ".json")
    kept = load(path) if os.path.isfile(path) else None
    if kept and kept.get("previous") == previous and git_ok("merge-base", "--is-ancestor", kept["commit"], sha):
        data = from_commits(NEXT, sha, kept["commit"])
        data["previous"] = previous
        data["areas"] = merged(without_lua_list(kept["areas"]), data["areas"])
    elif kept and kept.get("previous") == previous:
        data = from_commits(NEXT, sha, previous)
        data["areas"] = carried(without_lua_list(kept["areas"]), data["areas"], there)
    else:
        data = from_commits(NEXT, sha, previous)
    new_functions = lua_entry(lua_api.unreleased(lua_api.commit_sources(sha)))
    if new_functions:
        add_entry(data, API_AREA, new_functions)
    left_out = [c for c in (kept or {}).get("no_entry", []) if any(same_commit(c, other) for other in there)]
    if left_out:
        data["no_entry"] = left_out
    return data


def same_commit(one, other):
    """Whether two short hashes name one commit: git shortens them to different lengths as a repository grows."""
    return one.startswith(other) or other.startswith(one)


def carried(kept, fresh, there):
    """`fresh`, the areas made from every commit since the release, with the words `kept` has for the same commits.
    An entry of `kept` stays when one of its commits is in `there`, the hashes of all commits since the release, or
    when it names none (written by hand); an entry of a commit that is gone is dropped. A fresh entry is added when
    `kept` has none of its commit."""
    stays = [
        dict(
            area,
            entries=[
                entry
                for entry in area.get("entries", [])
                if not entry.get("commits")
                or any(same_commit(commit, other) for commit in entry["commits"] for other in there)
            ],
        )
        for area in kept
    ]
    known = [commit for area in stays for entry in area["entries"] for commit in entry.get("commits", [])]
    added = [
        dict(
            area,
            entries=[
                entry
                for entry in area["entries"]
                if not any(same_commit(commit, other) for commit in entry.get("commits", []) for other in known)
            ],
        )
        for area in fresh
    ]
    return merged([area for area in stays if area["entries"]], [area for area in added if area["entries"]])


def lua_entry(functions):
    """The entry that lists a release's new Lua functions (tools/docs/lua_api.py), or None when there are none."""
    if not functions:
        return None
    names = sorted((lua_api.call(entry) for entry in functions), key=str.lower)
    shown = ", ".join(names[:8]) + (" and %d more" % (len(names) - 8) if len(names) > 8 else "")
    return {
        "type": "new",
        "text": "**%d new Lua function%s** for mods and interface scripts: %s. [What each one does](%s/blob/master/"
        "docs/reference/%s)." % (len(names), "" if len(names) == 1 else "s", shown, REPO, lua_api.ADDED_PAGE),
        "made": "lua",
    }


def add_entry(data, area_name, entry):
    """Puts `entry` first in the area `area_name`, making the area (before "Other changes") when the data has none."""
    for area in data["areas"]:
        if area["name"] == area_name:
            area["entries"].insert(0, entry)
            return
    last = len(data["areas"])
    if last and data["areas"][-1]["name"] == OTHER:
        last -= 1
    data["areas"].insert(last, {"name": area_name, "entries": [entry]})


def problems(data):
    """What is wrong with a version's data, as a list of sentences; empty when it is sound."""
    found = ["no '%s'" % key for key in ("version", "date", "commit", "areas") if key not in data]
    if found:
        return found
    if data["version"] != NEXT and not TAG_RE.match(data["version"]):
        found.append("version '%s' is not YYYY.MM.NNN" % data["version"])
    for area in data["areas"]:
        if not area.get("name"):
            found.append("an area without a name")
        for entry in area.get("entries", []):
            if entry.get("type") not in TYPES and entry.get("type") != NOTE:
                found.append(
                    "type '%s' in %s: one of %s, %s" % (entry.get("type"), area.get("name"), ", ".join(TYPES), NOTE)
                )
            if not entry.get("text", "").strip():
                found.append("an entry without text in %s" % area.get("name"))
            found.extend(
                "commit '%s' in %s is not a hash" % (commit, area.get("name"))
                for commit in entry.get("commits", [])
                if not HASH_RE.match(str(commit))
            )
            found.extend(
                "pull request '%s' in %s is not a number" % (pull, area.get("name"))
                for pull in entry.get("pulls", [])
                if not isinstance(pull, int) or isinstance(pull, bool) or pull < 1
            )
    found.extend(
        "commit '%s' in no_entry is not a hash" % commit
        for commit in data.get("no_entry", [])
        if not HASH_RE.match(str(commit))
    )
    return found


def load(path):
    with open(path, encoding="utf-8") as f:
        data = json.load(f)
    found = problems(data)
    if found:
        sys.exit("changelog: %s: %s" % (os.path.relpath(path, ROOT), "; ".join(found)))
    return data


def versions():
    """Every version's data, newest first."""
    if not os.path.isdir(DATA_DIR):
        return []
    names = sorted((n for n in os.listdir(DATA_DIR) if n.endswith(".json")), reverse=True)
    return [load(os.path.join(DATA_DIR, name)) for name in names]


def counts(data):
    """{type: number of entries} of a version, in TYPES' order, without the types it has none of."""
    found = [entry["type"] for area in data["areas"] for entry in area.get("entries", [])]
    return {kind: found.count(kind) for kind in TYPES if kind in found}


def highlights(data):
    """What the list of versions says about one: its `summary`, or without one the first bold sentences its entries
    open with."""
    if data.get("summary"):
        return data["summary"]
    leads = []
    for area in data["areas"]:
        for entry in area.get("entries", []):
            match = HIGHLIGHT_RE.match(entry["text"])
            if match and match.group(1).endswith("."):
                leads.append(match.group(1))
    return " ".join(leads[:3])


def local_badge(kind):
    """A badge in a page of the repository. An HTML image, because a Markdown one sits on the text's baseline,
    above the middle of its line: align="absmiddle" centres it on the line, on GitHub and in an editor's preview."""
    return '<img src="badges/%s.svg" alt="%s" height="18" align="absmiddle">' % (kind, TYPES[kind][0])


def commit_links(commits):
    """An entry's commits as its page links them: the GitHub mark for one commit, the mark and each short hash for
    several, so a reader can tell them apart."""
    if not commits:
        return ""
    mark = '<img src="badges/commit.svg" alt="commit %s" height="14" align="absmiddle">'
    if len(commits) == 1:
        return ' <a href="%s/commit/%s" title="Commit %s">%s</a>' % (
            REPO,
            commits[0],
            commits[0][:7],
            mark % commits[0][:7],
        )
    hashes = ", ".join("[`%s`](%s/commit/%s)" % (commit[:7], REPO, commit) for commit in commits)
    return " %s %s" % (mark % "list", hashes)


def area_lines(data):
    lines = []
    order = [*TYPES, NOTE]
    for area in data["areas"]:
        lines += ["### " + area["name"], ""]
        if area.get("intro"):
            lines += [area["intro"], ""]
        for entry in sorted(area.get("entries", []), key=lambda e: order.index(e["type"])):
            text = linked(entry["text"]) + pull_links(entry) + commit_links(entry.get("commits", []))
            lines.append("- %s" % text if entry["type"] == NOTE else "- %s %s" % (local_badge(entry["type"]), text))
        lines.append("")
    if not data["areas"]:
        lines += ["No player-facing changes.", ""]
    return lines


def summary_line(data, badge):
    return " &nbsp; ".join("%s %d" % (badge(kind), number) for kind, number in counts(data).items())


def render_page(data):
    """docs/changelog/<tag>.md."""
    tag, previous = data["version"], data.get("previous")
    coming = tag == NEXT
    facts = [
        ("On master, in no release yet. Last change %s" if coming else "Released %s") % data["date"],
        ("up to [`%s`](%s/commit/%s)" if coming else "built from [`%s`](%s/commit/%s)")
        % (data["commit"][:7], REPO, data["commit"]),
    ]
    if previous:
        known = os.path.isfile(os.path.join(DATA_DIR, previous + ".json"))
        facts.append("changes since " + ("[%s](%s.md)" % (previous, previous) if known else previous))
        facts.append("[every commit](%s/compare/%s...%s)" % (REPO, previous, "master" if coming else tag))
    if not coming:
        facts.append("[downloads](%s/releases/tag/%s)" % (REPO, tag))
    lines = [
        "<!-- Made by tools/docs/changelog.py from data/%s.json: change that file, then run `changelog.py render`. -->"
        % tag,
        "",
        "# scfa-re: not released yet" if coming else "# scfa-re %s" % tag,
        "",
        " · ".join(facts),
        "",
    ]
    if counts(data):
        lines += [summary_line(data, local_badge), ""]
    lines += [line.replace("### ", "## ", 1) if line.startswith("### ") else line for line in area_lines(data)]
    lines += ["[All versions](README.md)", ""]
    return "\n".join(lines)


def render_index(all_versions):
    """docs/changelog/README.md: every version, newest first."""
    lines = [
        "<!-- Made by tools/docs/changelog.py from the files in data/: run its `render` after changing one. -->",
        "",
        "# Changelog",
        "",
        (
            "What changed in each release, newest first. The first row is what master has that no release has yet: "
            "`python tools/docs/changelog.py next` adds the notes of the commits that came since. Every entry has a "
            "type:"
        ),
        "",
        "| | |",
        "|---|---|",
        "| %s | something the game didn't have before |" % local_badge("new"),
        "| %s | something that works differently now |" % local_badge("changed"),
        "| %s | the same result in less time |" % local_badge("faster"),
        "| %s | something that was broken and works now |" % local_badge("fixed"),
        "| %s | something the game no longer has |" % local_badge("removed"),
        "",
        (
            'The mark <img src="badges/commit.svg" alt="commit" height="14" align="absmiddle"> after an entry '
            "opens the commit that made the change. An entry that sums up several commits lists their hashes "
            "instead, and one without a mark is in the release's list of every commit, linked at the top of its "
            "page."
        ),
        "",
        "The data behind each page is in [data/](data/), one JSON file per version: programs and agents read those.",
        "",
        "| Version | Date | %s | Highlights |" % " | ".join(label for label, _ in TYPES.values()),
        "|---|---|%s---|" % ("---:|" * len(TYPES)),
    ]
    for data in all_versions:
        found = counts(data)
        cells = " | ".join(str(found[kind]) if kind in found else "" for kind in TYPES)
        name = "Not released yet" if data["version"] == NEXT else data["version"]
        lines.append(
            "| [**%s**](%s.md) | %s | %s | %s |" % (name, data["version"], data["date"], cells, highlights(data))
        )
    lines.append("")
    return "\n".join(lines)


def pages(all_versions):
    """{path: text} of every page the data makes."""
    made = {os.path.join(CHANGELOG_DIR, data["version"] + ".md"): render_page(data) for data in all_versions}
    made[os.path.join(CHANGELOG_DIR, "README.md")] = render_index(all_versions)
    return made


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def render(check):
    stale = []
    for path, text in pages(versions()).items():
        current = None
        if os.path.isfile(path):
            # Read as text: a Windows checkout may hold the page with its own line ends.
            with open(path, encoding="utf-8") as f:
                current = f.read()
        if current == text:
            continue
        stale.append(os.path.relpath(path, ROOT))
        if not check:
            write(path, text)
    if check and stale:
        print(
            "out of step with docs/changelog/data: %s; run `python tools/docs/changelog.py render`" % ", ".join(stale)
        )
        return 1
    print("%d changelog pages %s" % (len(stale), "to write" if check else "written"))
    return 0


def next_arguments(parser):
    """The arguments of `next`, here and in build.py."""
    parser.add_argument("--sha", default="HEAD", help="the commit to list changes up to (default HEAD)")
    parser.add_argument(
        "--note",
        nargs=2,
        action="append",
        default=[],
        metavar=("COMMIT", "TEXT"),
        help="the entry of a commit that carries no note; can be given several times",
    )
    parser.add_argument(
        "--no-entry", nargs="+", action="extend", default=[], metavar="COMMIT", help="players won't notice these"
    )
    parser.add_argument(
        "--unanswered-ok", action="store_true", help="end with 0 although commits wait for an answer (the workflow)"
    )


def write_next(args):
    """Writes the data of `next` with the answers given; the commits that wait for one (see unanswered)."""
    data = next_data(args.sha)
    commits = commits_with_files(data["previous"], args.sha) if data["previous"] else []
    answer(data, commits, args.note, args.no_entry)
    path = os.path.join(DATA_DIR, NEXT + ".json")
    kept = load(path) if os.path.isfile(path) else None
    if kept and all(kept.get(key) == data.get(key) for key in ("previous", "areas", "no_entry")):
        data = kept  # nothing new: the file keeps its commit and date, so commits without a note change nothing
    write(path, json.dumps(data, indent=2, ensure_ascii=False) + "\n")
    print("docs/changelog/data/next.json: %d entries since %s" % (sum(counts(data).values()), data["previous"]))
    return unanswered(data, commits)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    draft = commands.add_parser("draft", help="make a version's data file from the commits since the previous release")
    draft.add_argument("--tag", help="the version (default: this month's next number)")
    draft.add_argument("--sha", default="origin/master", help="the commit the release builds (default origin/master)")
    draft.add_argument("--previous", help="the release to list changes since (default: the newest one --sha has)")
    draft.add_argument("--force", action="store_true", help="replace an existing data file")
    next_arguments(
        commands.add_parser(
            "next", help="add the notes of the commits since data/next.json was written; write the pages"
        )
    )
    commands.add_parser("render", help="write the pages from the data files").add_argument(
        "--check", action="store_true", help="write nothing; fail when a page is out of step"
    )
    args = parser.parse_args(argv)

    if args.command == "render":
        return render(args.check)
    if args.command == NEXT:
        waiting = write_next(args)
        failed = render(check=False)
        report(waiting)
        return failed or int(bool(waiting) and not args.unanswered_ok)
    tag = args.tag or next_tag(git("tag", "--list").split())
    path = os.path.join(DATA_DIR, tag + ".json")
    if os.path.exists(path) and not args.force:
        sys.exit("changelog: %s exists; edit it, or pass --force to draft it again" % os.path.relpath(path, ROOT))
    sha = git("rev-parse", args.sha).strip()
    if args.previous:
        data = from_commits(tag, sha, args.previous)
        new_functions = lua_entry(lua_api.unreleased(lua_api.commit_sources(sha)))
        if new_functions:
            add_entry(data, API_AREA, new_functions)
    else:
        # What data/next.json collected, with the wording it was given there, and the commits that came after it.
        data = dict(next_data(sha), version=tag)
        waiting = unanswered(data, commits_with_files(data["previous"], sha)) if data["previous"] else []
        report(waiting)
        data.pop("no_entry", None)  # answers about commits that this release now has
        write(
            os.path.join(DATA_DIR, NEXT + ".json"),
            json.dumps(dict(data, version=NEXT, previous=tag, areas=[]), indent=2, ensure_ascii=False) + "\n",
        )
    write(path, json.dumps(data, indent=2, ensure_ascii=False) + "\n")
    print(
        "%s: %d entries since %s"
        % (os.path.relpath(path, ROOT), sum(counts(data).values()), data["previous"] or "the start")
    )
    return render(check=False)


if __name__ == "__main__":
    sys.exit(main())
