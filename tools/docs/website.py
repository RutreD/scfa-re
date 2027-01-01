#!/usr/bin/env python3
"""The pages of docs/ as a website, for GitHub Pages or to open from a folder.

    python tools/docs/website.py build [--out DIR]     write the site (default: tmp/docs-site)

Every Markdown page of docs/ becomes an HTML page at the same place (README.md becomes index.html), with the list of
pages of docs/index.json on one side and the page's headings on the other. Pages that come from the data files are
made from the data, not from their Markdown: the changelog (badges, commit links), a card for each Lua function this
engine adds or changes (call, arguments, return values, example), every Lua function and every switch in a list that
filters as you type, and the graphics options. A link to a file outside docs/ leads to the repository on GitHub.
No page needs a server: what the scripts read is in script files, so the site also opens from a disk.
"""

from __future__ import annotations

import argparse
import base64
import html
import json
import os
import posixpath
import re
import shutil
import subprocess
import sys
import urllib.parse

import changelog
import graphics
import lua_api
import markdown

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
DOCS = os.path.join(ROOT, "docs")
PARTS = os.path.join(HERE, "website")
REPO = changelog.REPO
BRANCH = "master"
RAW = REPO.replace("github.com", "raw.githubusercontent.com") + "/" + BRANCH
NAME = "scfa-re docs"
IMAGES = (".png", ".jpg", ".jpeg", ".gif", ".svg", ".webp")
SCHEME_RE = re.compile(r"^(?:[A-Za-z][A-Za-z0-9+.-]*:|//|#)")
ROOT_PAGES = ("README.md", "CONTRIBUTING.md")
FENCE_RE = re.compile(r"^\s{0,3}(`{3,}|~{3,})")
CODE_RE = re.compile(r"`+[^`]*`+")
# A link to lines of a file: in Markdown, in HTML, or as a bare address of this repository.
LINE_LINK_RE = re.compile(
    r"""(?:\]\(\s*<?|\]:\s*<?|\b(?:href|src)\s*=\s*["']|(?=https://github\.com/Draiget/scfa-re/))"""
    r"""([^\s()<>"']+\#L\d[^\s()<>"']*)""",
    re.IGNORECASE,
)
# An address that stays right: behind a commit, or in another place than this repository.
FIXED_RE = re.compile(r"(?:https?:)?//(?!github\.com/Draiget/scfa-re/blob/(?![0-9a-f]{40}/))", re.IGNORECASE)
HOME = "README.md"
CHANGELOG = "changelog/README.md"
SWITCHES = "reference/switches-by-area.md"
GRAPHICS = "reference/graphics.md"
LUA_ALL = "reference/lua-all.html"
LUA_FOLDER = "reference/%s/" % lua_api.DETAILS
MENU = (
    ("Docs", "index.html"),
    ("Changelog", "changelog/index.html"),
    ("Lua API", LUA_ALL),
    ("Switches", "reference/switches-by-area.html"),
    ("Graphics", "reference/graphics.html"),
)
# The project's page: it has the steps to install for each system, and its look is the one of style.css.
PROJECT = "https://scfa.draiget.dev/"
INSTALL = PROJECT + "#install-it"
BANNER = "images/battle-clear-day.jpg"
STATE_PAGES = {"sim": "lua-sim.html", "user": "lua-interface.html", "core": "lua-both.html", "init": "lua-startup.html"}
MARK = (
    '<svg class="mark" viewBox="0 0 16 16" width="14" height="14" aria-hidden="true"><path d="M8 0c4.42 0 8 3.58 8 '
    "8a8.013 8.013 0 0 1-5.45 7.59c-.4.08-.55-.17-.55-.38 0-.27.01-1.13.01-2.2 0-.75-.25-1.23-.54-1.48 1.78-.2 "
    "3.65-.88 3.65-3.95 0-.88-.31-1.59-.82-2.15.08-.2.36-1.02-.08-2.12 0 0-.67-.22-2.2.82-.64-.18-1.32-.27-2-.27-.68 "
    "0-1.36.09-2 .27-1.53-1.03-2.2-.82-2.2-.82-.44 1.1-.16 1.92-.08 2.12-.51.56-.82 1.28-.82 2.15 0 3.06 1.86 3.75 "
    "3.64 3.95-.23.2-.44.55-.51 1.07-.46.21-1.61.55-2.33-.66-.15-.24-.6-.83-1.23-.82-.67.01-.27.38.01.53.34.19.73.9"
    ".82 1.13.16.45.68 1.31 2.69.94 0 .67.01 1.3.01 1.49 0 .21-.15.45-.55.38A7.995 7.995 0 0 1 0 8c0-4.42 3.58-8 "
    '8-8Z"/></svg>'
)
PAGE = """<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>%(tab)s</title>
<meta name="description" content="%(about)s">
<script>try{var t=localStorage.getItem("scfa-docs-theme");if(t)document.documentElement.dataset.theme=t}
catch(e){}</script>
<link rel="stylesheet" href="%(root)sassets/style.css">
<script src="%(root)sassets/search.js" defer></script>
%(scripts)s<script src="%(root)sassets/app.js" defer></script>
</head>
<body data-root="%(root)s"%(states)s>
<header class="top">
<button class="menu" type="button" aria-label="Pages">&#9776;</button>
<a class="brand" href="%(root)sindex.html">scfa-re <span>docs</span></a>
<nav class="sections">%(menu)s</nav>
<a class="get" href="%(install)s">Install</a>
<div class="find"><input type="search" placeholder="Search pages, Lua functions, switches   /" aria-label="Search">
<div class="found" hidden></div></div>
<button class="theme" type="button" aria-label="Light or dark">&#9680;</button>
<a class="repo" href="%(repo)s" title="The repository on GitHub">%(mark)s</a>
</header>
<div class="frame%(wide)s">
<nav class="pages">%(pages)s</nav>
<main>
%(trail)s<article class="%(kind)s">
%(body)s
</article>
<footer>%(foot)s</footer>
</main>
%(contents)s</div>
</body>
</html>
"""


def esc(text):
    return html.escape(str(text), quote=True)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def mermaid_source(versions):
    """Where a page gets the library that draws its diagrams, and the digest without which a browser does not run it:
    LIBRARY mermaid in the text of cmake/settings/tools.cmake."""
    row = re.search(r"^scfa_library\(mermaid RELEASE ([^\s)]+)\n(?:  .*\n)+", versions, re.MULTILINE)
    url = re.search(r"^  URL ([^\s)]+)", row[0], re.MULTILINE)[1]
    digest = bytes.fromhex(re.search(r"^  SHA256 any ([0-9a-f]{64})", row[0], re.MULTILINE)[1])
    return url.replace("<release>", row[1]), "sha256-" + base64.b64encode(digest).decode("ascii")


def head():
    """The commit of the checkout, None without git."""
    try:
        asked = subprocess.run(["git", "-C", ROOT, "rev-parse", "--verify", "HEAD"], capture_output=True, check=True)
    except (OSError, subprocess.CalledProcessError):
        return None
    return asked.stdout.decode("ascii").strip() or None


def tracked():
    """The files of the repository as git lists them, with the folders they are in: the same on every system, and
    without what is only on this disk. None without git."""
    try:
        listed = subprocess.run(["git", "-C", ROOT, "ls-files", "-z"], capture_output=True, check=True).stdout
    except (OSError, subprocess.CalledProcessError):
        return None
    found = set()
    for name in listed.decode("utf-8").split("\0"):
        path = name
        while path and path not in found:
            found.add(path)
            path = posixpath.dirname(path)
    return found or None


def out_name(page):
    """Where a Markdown page of docs/ is in the site."""
    folder, name = posixpath.split(page)
    return posixpath.join(folder, ("index" if name == "README.md" else name[: -len(".md")]) + ".html")


def relative(target, page):
    """The link from the site's page `page` to its file `target`."""
    return posixpath.relpath(target, posixpath.dirname(page) or ".")


def type_html(text):
    return '<span class="ty">%s</span>' % esc(text)


def value_html(item):
    """An argument or return value as a call shows it: the type, then the name."""
    if "fields" in item:
        made = "{ %s }" % ", ".join('<span class="an">%s</span>=' % esc(field) for field in item["fields"])
    else:
        made = " ".join(
            part
            for part in (
                type_html(item["type"]) if item.get("type") else "",
                '<span class="an">%s</span>' % esc(item["name"]) if item.get("name") else "",
            )
            if part
        )
    return '<span class="op">[%s]</span>' % made if item.get("optional") else made


def signature_html(entry):
    """A function's call with its types marked, as the head of its card."""
    returns = ", ".join(type_html(item.get("type") or item.get("name", "")) for item in entry.get("returns", []))
    name = '<span class="fn">%s</span>' % esc(entry["name"])
    if entry["class"]:
        name = '<span class="cl">%s</span>:%s' % (esc(entry["class"]), name)
    inside = ", ".join(
        value_html(item) if "fields" in item else '<span class="av">%s</span>' % value_html(item)
        for item in entry.get("arguments", [])
    )
    return "%s%s(%s)" % (returns + " " if returns else "", name, " %s " % inside if inside else "")


def breakable(made):
    """A page's HTML with its long pieces of code marked, so that a table cell may break them and still fit."""
    return re.sub(r"<code>([^<]{28,})</code>", r'<code class="long">\1</code>', made)


def since_text(since):
    """What a chip says about the release a function came in; one not released yet has words in place of a number."""
    return "Added in %s" % since if since[:1].isdigit() else "Added in the %s" % since


def version_name(version):
    """A version as a page names it: the data of what no release has yet has words in place of a number."""
    return "Not released yet" if version == changelog.NEXT else version


def badge(kind):
    return '<span class="badge %s">%s</span>' % (kind, changelog.TYPES[kind][0])


def line_links(text):
    """The links of a Markdown text to lines of a file that moves on: [(line of the text, link)]."""
    found, fence = [], ""
    for number, row in enumerate(text.split("\n"), 1):
        mark = FENCE_RE.match(row)
        if fence:
            if mark and mark[1].startswith(fence):  # the same sign, at least as often
                fence = ""
        elif mark:
            fence = mark[1]
        else:
            links = LINE_LINK_RE.findall(CODE_RE.sub("", row))
            found.extend((number, link) for link in dict.fromkeys(links) if not FIXED_RE.match(link))
    return found


class Site:
    def __init__(self, out):
        self.out = out
        self.repository = tracked()
        self.commit = head()
        self.files = sorted(
            name[len("docs/") :] for name in self.repository or self.walked() if self.is_page_file(name)
        )
        self.pages = {name: out_name(name) for name in self.files if name.endswith(".md")}
        self.copied = set()
        self.missing = []
        self.search = []
        self.written = 0
        self.made = set()  # what this build put into `out`, which may hold an older site
        self.index = json.loads(read(os.path.join(DOCS, "index.json")))
        self.versions = changelog.versions()
        self.lua = json.loads(read(lua_api.API))
        self.switches = json.loads(read(os.path.join(DOCS, "reference", "data", "switches.json")))
        self.graphics = json.loads(read(graphics.DATA))
        self.abouts = {
            page["file"]: page for group in self.index["groups"] for page in group["pages"] if "file" in page
        }

    @staticmethod
    def walked():
        """Every file under docs/, for a copy of the repository that git does not know."""
        return [
            os.path.relpath(os.path.join(folder, name), ROOT).replace(os.sep, "/")
            for folder, _, names in os.walk(DOCS)
            for name in names
        ]

    @staticmethod
    def is_page_file(name):
        return name.startswith("docs/") and os.path.isfile(os.path.join(ROOT, name))

    def has(self, path):
        """Whether the repository has this file or folder, spelled exactly so."""
        return path in self.repository if self.repository else os.path.exists(os.path.join(ROOT, path))

    def is_folder(self, path):
        if self.repository:
            return path in self.repository and not os.path.isfile(os.path.join(ROOT, path))
        return os.path.isdir(os.path.join(ROOT, path))

    # --- links -------------------------------------------------------------------------------------------------

    def linker(self, source, page):
        """What rewrites the links of text written at `source`, a path under docs/, for the site's page `page`."""

        def link(target):
            if SCHEME_RE.match(target):
                return target
            path, mark, anchor = target.partition("#")
            full = posixpath.normpath(posixpath.join("docs", posixpath.dirname(source), urllib.parse.unquote(path)))
            if full.startswith(".."):
                return target
            inside = "" if full == "docs" else full[len("docs/") :] if full.startswith("docs/") else None
            if inside is not None:
                if inside not in self.pages and posixpath.join(inside, "README.md") in self.pages:
                    inside = posixpath.join(inside, "README.md")
                if inside in self.pages:
                    return relative(self.pages[inside], page) + mark + anchor
                if inside in self.files:
                    self.copied.add(inside)
                    return relative(inside, page) + mark + anchor
            if not self.has(full):
                self.missing.append((source, target))
            if full.lower().endswith(IMAGES):
                return "%s/%s" % (RAW, full)
            kind = "tree" if self.is_folder(full) else "blob"
            return "%s/%s/%s/%s%s%s" % (REPO, kind, BRANCH, full, mark, anchor)

        return link

    def inline(self, text, source, page):
        return markdown.inline(text, self.linker(source, page))

    # --- the frame every page has ------------------------------------------------------------------------------

    def page_list(self, page):
        """The pages of docs/index.json by group, with the group of the page shown open."""
        link = self.linker(HOME, page)
        made = []
        for group in self.index["groups"]:
            rows, here = [], False
            for entry in group["pages"]:
                mine = self.pages.get(entry["file"]) == page
                here = here or mine
                rows.append(
                    '<li><a%s href="%s">%s</a></li>'
                    % (' class="here"' if mine else "", esc(link(entry["file"])), esc(entry["title"]))
                )
            made.append(
                "<details%s><summary>%s</summary><ul>%s</ul></details>"
                % (" open" if here or page == "index.html" else "", esc(group["title"]), "".join(rows))
            )
        return "\n".join(made)

    def trail(self, page, title):
        """The folders above a page that have a page of their own, as links."""
        parts = posixpath.dirname(page).split("/") if posixpath.dirname(page) else []
        steps, folder = [("Docs", "index.html")], ""
        for part in parts:
            folder = posixpath.join(folder, part)
            if posixpath.join(folder, "index.html") in self.pages.values():
                steps.append((part.capitalize(), posixpath.join(folder, "index.html")))
        steps = [step for step in steps if step[1] != page]
        if not steps:
            return ""
        links = " / ".join('<a href="%s">%s</a>' % (esc(relative(to, page)), esc(name)) for name, to in steps)
        return '<p class="trail">%s / <span>%s</span></p>\n' % (links, esc(title))

    def write(self, page, title, body, headings=(), source=None, kind="text", wide=False, scripts=(), about=""):
        """One page of the site inside the frame: the top bar, the list of pages, the body, its headings."""
        root = relative(".", page)
        root = "" if root == "." else root + "/"
        listed = [(level, text, anchor) for level, text, anchor in headings if level in (2, 3)]
        contents = ""
        if len(listed) > 1:
            contents = '<aside class="contents"><p>On this page</p><ul>%s</ul></aside>\n' % "".join(
                '<li class="l%d"><a href="#%s">%s</a></li>' % (level, esc(anchor), esc(text))
                for level, text, anchor in listed
            )
        foot = "Made from the repository's docs/ folder by tools/docs/website.py."
        if source:
            foot = '<a href="%s/blob/%s/docs/%s">This page on GitHub</a> · %s' % (REPO, BRANCH, esc(source), foot)
        made = PAGE % {
            "tab": esc(title if title == NAME else "%s · %s" % (title, NAME)),
            "about": esc(about or title),
            "root": root,
            "scripts": "".join('<script src="%sassets/%s" defer></script>\n' % (root, name) for name in scripts),
            "menu": "".join(
                '<a%s href="%s%s">%s</a>' % (' class="here"' if self.under(page, to) else "", root, to, esc(name))
                for name, to in MENU
            ),
            "states": " data-states='%s'" % esc(json.dumps({k: v[0] for k, v in lua_api.STATE_TITLES.items()}))
            if scripts
            else "",
            "install": INSTALL,
            "repo": REPO,
            "mark": MARK,
            "wide": " wide" if wide else "",
            "pages": self.page_list(page),
            "trail": self.trail(page, title),
            "kind": kind,
            "body": body,
            "foot": foot,
            "contents": contents,
        }
        with open(self.place(page), "w", encoding="utf-8", newline="\n") as f:
            f.write(made)
        self.written += 1

    @staticmethod
    def under(page, section):
        """Whether a page belongs to a section of the top bar."""
        if section == "index.html":
            return False
        if section == LUA_ALL:
            return posixpath.basename(page).startswith("lua-") or page.startswith(LUA_FOLDER)
        folder = posixpath.dirname(section)
        return page == section or (posixpath.basename(section) == "index.html" and page.startswith(folder + "/"))

    def find(self, title, to, kind, about=""):
        """One line the search box can show."""
        self.search.append({"t": title, "u": to, "k": kind, "d": markdown.plain(about)[:140]})

    # --- pages written as Markdown -----------------------------------------------------------------------------

    def text_page(self, name):
        page = self.pages[name]
        body, headings = markdown.render(read(os.path.join(DOCS, name)), self.linker(name, page))
        body = breakable(body)
        title = next((text for level, text, _ in headings if level == 1), posixpath.basename(name)[: -len(".md")])
        entry = self.abouts.get(name, {})
        self.write(page, title, body, headings, source=name, about=entry.get("about", ""))
        if not page.startswith(LUA_FOLDER):
            self.find(title, page, "Page", entry.get("about", ""))
            for level, text, anchor in headings:
                if level == 2:
                    self.find(text, "%s#%s" % (page, anchor), title)

    # --- the home page -----------------------------------------------------------------------------------------

    def home(self):
        page = self.pages[HOME]
        link = self.linker(HOME, page)
        added = [entry for entry in self.lua["functions"] if entry["origin"] == "scfa-re"]
        rows = sum(len(group["rows"]) for group in self.graphics["groups"])
        tiles = [
            (len(added), "Lua functions the engine adds", LUA_ALL + "?from=added"),
            (len(self.lua["functions"]), "Lua functions in all", LUA_ALL),
            (len(self.switches["switches"]), "switches", "reference/switches-by-area.html"),
            (rows, "graphics options added", "reference/graphics.html"),
        ]
        body = [
            '<section class="hero"><img class="banner" src="%s" alt=""><h1>scfa-re documentation</h1>'
            % esc(link(BANNER)),
            (
                "<p>Forged Alliance's engine rebuilt as C++ and maintained as a normal engine. These pages say what it "
                "adds, how to use it, and how its parts work.</p>"
            ),
            (
                '<p class="start"><a class="big" href="%s"><b>How to install</b>'
                "<span>Windows, Linux, macOS and Android</span></a>"
                '<a href="%s">The project\'s page</a><a href="%s">The steps on GitHub</a>'
                '<a href="%s">In Russian</a></p>'
            )
            % (INSTALL, PROJECT, esc(link("../README.md#install-a-release")), esc(link("../README.ru.md"))),
            '<div class="tiles">%s</div></section>'
            % "".join(
                '<a class="tile" href="%s"><b>%d</b><span>%s</span></a>' % (to, number, esc(text))
                for number, text, to in tiles
            ),
        ]
        if self.versions:
            latest = next((data for data in self.versions if data["version"] != changelog.NEXT), self.versions[0])
            body.append(
                '<section class="latest"><h2 id="latest">Latest release</h2>%s</section>'
                % self.version_card(latest, page)
            )
        headings = [(2, "Latest release", "latest")] if self.versions else []
        seen = {}
        for group in self.index["groups"]:
            anchor = markdown.slug(group["title"], seen)
            headings.append((2, group["title"], anchor))
            cards = "".join(
                '<a class="card" href="%s"><span class="kind %s">%s</span><b>%s</b><p>%s</p></a>'
                % (
                    esc(link(entry["file"])),
                    esc(entry["kind"]),
                    esc(entry["kind"]),
                    esc(entry["title"]),
                    esc(markdown.plain(entry["about"])),
                )
                for entry in group["pages"]
            )
            body.append(
                '<section class="group"><h2 id="%s">%s</h2><p>%s</p><div class="cards">%s</div></section>'
                % (anchor, esc(group["title"]), self.inline(group.get("about", ""), HOME, page), cards)
            )
        self.write(page, NAME, "\n".join(body), headings, source=HOME, kind="home", about=self.index["about"])

    # --- the changelog -----------------------------------------------------------------------------------------

    def counts_html(self, data):
        return " ".join("%s <b>%d</b>" % (badge(kind), number) for kind, number in changelog.counts(data).items())

    def version_card(self, data, page):
        to = relative("changelog/%s.html" % data["version"], page)
        return (
            '<a class="version" href="%s"><span class="number">%s</span><span class="date">%s</span>'
            '<span class="counts">%s</span><p>%s</p></a>'
            % (
                esc(to),
                esc(version_name(data["version"])),
                esc(data.get("date", "")),
                self.counts_html(data),
                esc(markdown.plain(changelog.highlights(data))),
            )
        )

    def changelog_pages(self):
        page = self.pages[CHANGELOG]
        legend = " ".join(badge(kind) for kind in changelog.TYPES)
        body = [
            "<h1>Changelog</h1>",
            "<p>What each release changes for players and for mods, by area. Every entry says what kind of change "
            "it is: %s. The mark after an entry leads to its commit.</p>" % legend,
            '<div class="versions">%s</div>' % "".join(self.version_card(data, page) for data in self.versions),
        ]
        self.write(page, "Changelog", "\n".join(body), source=CHANGELOG, kind="changelog")
        self.find("Changelog", page, "Page", "What each release changes, by area")
        order = [*changelog.TYPES, changelog.NOTE]
        for at, data in enumerate(self.versions):
            name = "changelog/%s.md" % data["version"]
            page = out_name(name)
            headings = []
            seen = {}
            newer = self.versions[at - 1]["version"] if at else None
            older = self.versions[at + 1]["version"] if at + 1 < len(self.versions) else None
            steps = "".join(
                '<a href="%s.html">%s %s</a>' % (esc(version), word, esc(version_name(version)))
                for word, version in (("&larr; Older:", older), ("Newer: ", newer))
                if version
            )
            coming = data["version"] == changelog.NEXT
            where = (
                '<a href="%s/compare/%s...master">every commit since %s</a>'
                % (REPO, esc(data.get("previous") or ""), esc(data.get("previous") or "the start"))
                if coming
                else '<a href="%s/releases/tag/%s">release page</a>' % (REPO, esc(data["version"]))
            )
            body = [
                "<h1>%s</h1>" % esc(version_name(data["version"])),
                '<p class="released">%s · %s · %s</p>' % (esc(data.get("date", "")), where, self.counts_html(data)),
            ]
            if data.get("summary"):
                body.append('<p class="summary">%s</p>' % self.inline(data["summary"], name, page))
            for area in data["areas"]:
                anchor = markdown.slug(area["name"], seen)
                headings.append((2, area["name"], anchor))
                body.append('<h2 id="%s">%s</h2>' % (anchor, esc(area["name"])))
                if area.get("intro"):
                    body.append("<p>%s</p>" % self.inline(area["intro"], name, page))
                rows = []
                for entry in sorted(area.get("entries", []), key=lambda e: order.index(e["type"])):
                    commits = "".join(
                        '<a class="commit" href="%s/commit/%s" title="Commit %s">%s<code>%s</code></a>'
                        % (REPO, esc(commit), esc(commit[:7]), MARK, esc(commit[:7]))
                        for commit in entry.get("commits", [])
                    )
                    mark = "" if entry["type"] == changelog.NOTE else badge(entry["type"])
                    rows.append(
                        '<li class="%s">%s<div>%s%s</div></li>'
                        % (
                            esc(entry["type"]),
                            mark,
                            self.inline(changelog.linked(entry["text"]) + changelog.pull_links(entry), name, page),
                            commits,
                        )
                    )
                body.append('<ul class="entries">%s</ul>' % "\n".join(rows))
            if not data["areas"]:
                body.append("<p>No player-facing changes.</p>")
            body.append('<p class="steps">%s</p>' % steps)
            title = version_name(data["version"])
            self.write(page, title, "\n".join(body), headings, source=name, kind="changelog")
            self.find(title, page, "Release", changelog.highlights(data))

    # --- Lua ---------------------------------------------------------------------------------------------------

    def lines(self):
        """{key: line} of where the source registers each Lua function, for links that open at the line."""
        try:
            found, _ = lua_api.extract(lua_api.checkout_sources(ROOT))
        except (OSError, ValueError):
            return {}
        return {lua_api.key(entry): entry["line"] for entry in found}

    def values_html(self, items, name, page):
        rows = []
        for item in items:
            if "fields" in item:
                head = '%s <span class="an">%s</span> with the fields %s' % (
                    type_html("table"),
                    esc(item.get("name", "")),
                    ", ".join("<code>%s</code>" % esc(field) for field in item["fields"]),
                )
            else:
                head = value_html({key: value for key, value in item.items() if key != "optional"})
            for word, on in (("optional", item.get("optional")), ("or nil", item.get("or_nil"))):
                if on:
                    head += ' <span class="note">%s</span>' % word
            text = '<div class="about">%s</div>' % self.inline(item["text"], name, page) if item.get("text") else ""
            rows.append("<li>%s%s</li>" % (head, text))
        return '<ol class="values">%s</ol>' % "".join(rows)

    def function_html(self, entry, anchor, name, page, line):
        """One function's card: its call as the head, then what it does, arguments, return values and example."""
        state = lua_api.STATE_TITLES[entry["state"]][0]
        # The line was read from the checkout, so the link names its commit; without one, the file alone.
        lined = line and self.commit
        source = "%s/blob/%s/%s%s" % (
            REPO,
            self.commit if lined else BRANCH,
            entry["file"],
            "#L%d" % line if lined else "",
        )
        uses = "https://github.com/search?q=%s&type=code" % urllib.parse.quote_plus(
            'repo:Draiget/scfa-re "%s"' % entry["name"]
        )
        chips = ['<span class="chip state-%s">%s</span>' % (entry["state"], esc(state))]
        if entry.get("since"):
            chips.append('<span class="chip added">%s</span>' % esc(since_text(entry["since"])))
        elif entry["origin"] != "scfa-re":
            chips.append('<span class="chip">The original game</span>')
        if entry.get("changed"):
            chips.append('<span class="chip changed">Changed</span>')
        made = [
            '<section class="function state-%s" id="%s">' % (entry["state"], esc(anchor)),
            '<header><h2><a href="#%s"><code>%s</code></a></h2>' % (esc(anchor), signature_html(entry)),
            '<span class="tools"><a href="%s">View source</a><a href="%s">Search GitHub</a></span></header>'
            % (esc(source), esc(uses)),
            '<div class="inside"><p class="chips">%s</p>' % "".join(chips),
            "<h3>Description</h3>",
        ]
        texts = [part for part in (lua_api.described(entry), entry.get("text")) if part]
        made += ["<p>%s</p>" % self.inline(part, name, page) for part in texts] or [
            '<p class="none">Not described.</p>'
        ]
        made += [
            '<p class="change">%s <b>%s:</b> %s</p>'
            % (badge("changed"), esc(change["since"]), self.inline(change["text"], name, page))
            for change in entry.get("changed", [])
        ]
        if entry.get("warning"):
            made.append(
                '<blockquote class="alert warning"><p class="alert-title">Warning</p><p>%s</p></blockquote>'
                % self.inline(entry["warning"], name, page)
            )
        if entry.get("arguments"):
            made += ["<h3>Arguments</h3>", self.values_html(entry["arguments"], name, page)]
        if entry.get("returns"):
            made += ["<h3>Returns</h3>", self.values_html(entry["returns"], name, page)]
        if entry.get("example"):
            made.append("<h3>Example</h3>")
            if entry.get("example_text"):
                made.append("<p>%s</p>" % self.inline(entry["example_text"], name, page))
            made.append('<pre><code class="language-lua">%s</code></pre>' % html.escape(entry["example"].rstrip("\n")))
        made.append("</div></section>")
        return "\n".join(made)

    def lua_pages(self):
        functions = self.lua["functions"]
        anchors = lua_api.anchors(functions)
        lines = self.lines()
        groups = {}
        for entry in functions:
            if lua_api.detailed(entry):
                groups.setdefault(lua_api.detail_file(entry), []).append(entry)
        for file, entries in sorted(groups.items()):
            name = "%s%s" % (LUA_FOLDER, file)
            page = out_name(name)
            first = entries[0]
            heading = (
                lua_api.family_title(lua_api.family(first)).replace("`", "")
                if lua_api.family(first)
                else "Global functions (%s)" % lua_api.STATE_TITLES[first["state"]][0].lower()
            )
            ordered = sorted(entries, key=lambda e: (e["name"].lower(), e["state"]))
            body = [
                "<h1>Lua: %s</h1>" % esc(heading),
                '<p>%d function%s this engine adds or changes. <a href="../lua-all.html?from=added">All of them</a>'
                ' · <a href="../index.html">the reference</a></p>' % (len(entries), "" if len(entries) == 1 else "s"),
            ]
            headings = []
            for entry in ordered:
                anchor = anchors[lua_api.key(entry)].split("#")[1]
                headings.append((2, lua_api.title(entry), anchor))
                body.append(self.function_html(entry, anchor, name, page, lines.get(lua_api.key(entry))))
            self.write(page, "Lua: %s" % heading, "\n".join(body), headings, source=name, kind="functions")
        rows = []
        for entry in sorted(functions, key=lambda e: (lua_api.title(e).lower(), e["state"])):
            to = anchors.get(lua_api.key(entry))
            text = lua_api.described(entry)
            rows.append(
                {
                    "n": lua_api.title(entry),
                    "s": entry["state"],
                    "o": 1 if entry["origin"] == "scfa-re" else 0,
                    "c": 1 if entry.get("changed") else 0,
                    "v": since_text(entry["since"]) if entry.get("since") else "",
                    "a": ", ".join(lua_api.typed(item) for item in entry.get("arguments", [])),
                    "r": ", ".join(item.get("type") or item.get("name", "") for item in entry.get("returns", [])),
                    "d": text,
                    "h": "%s/%s" % (lua_api.DETAILS, to.replace(".md#", ".html#")) if to else "",
                }
            )
            state = lua_api.STATE_TITLES[entry["state"]][0]
            where = (
                "%s%s" % (LUA_FOLDER, to.replace(".md#", ".html#"))
                if to
                else "%s?q=%s" % (LUA_ALL, urllib.parse.quote(lua_api.title(entry)))
            )
            self.find(lua_api.title(entry), where, "Lua · %s" % state, text)
        self.data("lua.js", "SCFA_LUA", rows)
        states = "".join(
            '<button type="button" data-state="%s">%s</button>' % (state, esc(lua_api.STATE_TITLES[state][0]))
            for state in STATE_PAGES
        )
        added = sum(row["o"] for row in rows)
        body = [
            "<h1>Lua functions</h1>",
            "<p>Every function the engine gives to Lua: %d, of which this engine adds %d. A name that is a link "
            "has a section of its own with its arguments, return values and an example.</p>" % (len(rows), added),
            '<div class="filter" id="lua-filter"><input type="search" placeholder="Filter by name or text" '
            'aria-label="Filter"><div class="chips" data-group="state"><button type="button" data-state="" '
            'class="on">Every state</button>%s</div><div class="chips" data-group="from"><button type="button" '
            'data-from="" class="on">All</button><button type="button" data-from="added">Added by scfa-re</button>'
            '<button type="button" data-from="game">The original game</button></div><p class="shown"></p></div>'
            % states,
            (
                '<div class="table"><table class="list" id="lua-list"><thead><tr><th>Function</th><th>State</th>'
                "<th>What it does</th></tr></thead><tbody></tbody></table></div>"
            ),
            '<p class="more"><button type="button" id="lua-more" hidden>Show all</button></p>',
            "<noscript><p>This list needs scripts. The same functions as plain pages: %s.</p></noscript>"
            % ", ".join(
                '<a href="%s">%s</a>' % (to, esc(lua_api.STATE_TITLES[state][0])) for state, to in STATE_PAGES.items()
            ),
        ]
        self.write(LUA_ALL, "Lua functions", "\n".join(body), kind="list", wide=True, scripts=("lua.js",))
        self.find("Lua functions", LUA_ALL, "Page", "Every function the engine gives to Lua, in a list that filters")

    # --- switches ----------------------------------------------------------------------------------------------

    def switch_page(self):
        page = self.pages[SWITCHES]
        source = "reference/SWITCHES.md"

        def made(text):
            return self.inline(text, source, page) if text else ""

        rows, areas = [], []
        for entry in self.switches["switches"]:
            if entry["area"] not in areas:
                areas.append(entry["area"])
            rows.append(
                {
                    "n": entry["names"],
                    "k": entry["kind"],
                    "a": entry["area"],
                    "g": entry.get("group", ""),
                    "d": made(entry.get("default")),
                    "s": made(entry.get("startup")),
                    "p": made(entry.get("applies")),
                    "t": made(entry["text"]),
                }
            )
            for name in entry["names"]:
                self.find(
                    name,
                    "%s?q=%s" % (page, urllib.parse.quote(name)),
                    "Switch · %s" % entry["area"],
                    entry["text"],
                )
        self.data("switches.js", "SCFA_SWITCHES", rows)
        link = self.linker(SWITCHES, page)
        body = [
            "<h1>Switches</h1>",
            "<p>Every console variable, startup option and environment variable the engine reads: %d. The full "
            'text of each, with measurements, is in <a href="%s">SWITCHES.md</a>.</p>'
            % (len(rows), esc(link("SWITCHES.md"))),
            '<div class="filter" id="switch-filter"><input type="search" placeholder="Filter by name or text" '
            'aria-label="Filter"><div class="chips" data-group="area"><button type="button" data-area="" class="on">'
            "Every area</button>%s</div><p class=\"shown\"></p></div>"
            % "".join('<button type="button" data-area="%s">%s</button>' % (esc(area), esc(area)) for area in areas),
            (
                '<div class="table"><table class="list" id="switch-list"><thead><tr><th>Switch</th>'
                "<th>What it does</th></tr></thead><tbody></tbody></table></div>"
            ),
            '<p class="more"><button type="button" id="switch-more" hidden>Show all</button></p>',
            "<noscript><p>This list needs scripts. The same switches as plain pages: %s.</p></noscript>"
            % ", ".join(
                '<a href="%s">%s</a>' % (esc(posixpath.basename(to)), esc(posixpath.basename(to)[: -len(".html")]))
                for name, to in sorted(self.pages.items())
                if name.startswith("reference/switches-")
            ),
        ]
        self.write(page, "Switches", "\n".join(body), source=SWITCHES, kind="list", wide=True, scripts=("switches.js",))
        self.find("Switches", page, "Page", "Every console variable, startup option and environment variable")

    # --- graphics ----------------------------------------------------------------------------------------------

    def graphics_row(self, row, page):
        chips = "".join(
            '<span class="chip%s">%s</span>'
            % (" default" if state["key"] == row.get("default") else "", esc(state["text"]))
            for state in row.get("states", [])
        )
        facts = []
        if row.get("console"):
            names = row.get("consoles", [row["console"]])
            facts.append("Switch: %s" % ", ".join("<code>%s</code>" % esc(name) for name in names))
        if row.get("renderers"):
            facts.append("On: %s" % ", ".join(esc(dict(graphics.RENDERERS)[api]) for api in row["renderers"]))
        for api, key in row.get("defaults", {}).items():
            facts.append(
                "Starts at %s on %s" % (esc(graphics.state_text(row, key)), esc(dict(graphics.RENDERERS).get(api, api)))
            )
        if row.get("ray_tracing"):
            facts.append("Needs a card that traces rays")
        if row.get("restart"):
            facts.append("Needs a restart")
        if row.get("more"):
            to = self.linker(GRAPHICS, page)("../" + row["more"])
            name = row["more"].split("#")[0].split("/")[-1]
            facts.append('More: <a href="%s">%s</a>' % (esc(to), esc(self.abouts.get(name, {}).get("title", name))))
        text = row.get("help") or row.get("tip") or ""
        return (
            '<section class="option" id="%s"><h3>%s <code>%s</code></h3><p>%s</p>%s<p class="facts">%s</p></section>'
            % (
                esc(row["key"]),
                esc(row["title"]),
                esc(row["key"]),
                esc(markdown.plain(text)),
                '<p class="chips">%s</p>' % chips if chips else "",
                " · ".join(facts),
            )
        )

    def graphics_page(self):
        page = self.pages[GRAPHICS]
        body = [
            "<h1>Graphics options</h1>",
            (
                "<p>The rows this engine adds to Options &gt; Video, in the groups the options screen shows them in. "
                "A row's choices are listed with the one a new profile starts with marked; the Graphics preset row "
                "sets many of them at once.</p>"
            ),
        ]
        headings = []
        for group in self.graphics["groups"]:
            headings.append((2, group["title"], group["name"]))
            body.append('<h2 id="%s">%s</h2>' % (esc(group["name"]), esc(group["title"])))
            for row in group["rows"]:
                body.append(self.graphics_row(row, page))
                self.find(
                    row["title"], "%s#%s" % (page, row["key"]), "Graphics option", row.get("help") or row.get("tip", "")
                )
        preset_rows = [row for group in self.graphics["groups"] for row in group["rows"] if row.get("presets")]
        if preset_rows:
            headings.append((2, "What each preset sets", "presets"))
            head = "".join("<th>%s</th>" % esc(title) for _, title in graphics.PRESET_NAMES)
            lines = "".join(
                '<tr><td><a href="#%s">%s</a></td>%s</tr>'
                % (
                    esc(row["key"]),
                    esc(row["title"]),
                    "".join(
                        "<td>%s</td>"
                        % esc(graphics.state_text(row, row["presets"][key]) if key in row["presets"] else "")
                        for key, _ in graphics.PRESET_NAMES
                    ),
                )
                for row in preset_rows
            )
            body.append(
                '<h2 id="presets">What each preset sets</h2><div class="table"><table><thead><tr><th>Row</th>%s</tr>'
                "</thead><tbody>%s</tbody></table></div>" % (head, lines)
            )
        if self.graphics.get("game"):
            headings.append((2, "The game's own rows", "game"))
            body.append(
                '<h2 id="game">The game\'s own rows</h2><p>The original game\'s Video rows are still there: %s.</p>'
                % ", ".join("<code>%s</code>" % esc(key) for key in self.graphics["game"])
            )
        self.write(page, "Graphics options", "\n".join(body), headings, source=GRAPHICS, kind="options")
        self.find("Graphics options", page, "Page", "The rows this engine adds to Options > Video")

    # --- files -------------------------------------------------------------------------------------------------

    def place(self, name):
        """Where the site's file `name` is written, in a folder that is there."""
        path = os.path.join(self.out, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        self.made.add(name)
        return path

    def data(self, name, variable, value):
        """A script file that gives a page its data, so the page needs no request the browser may refuse."""
        with open(self.place("assets/" + name), "w", encoding="utf-8", newline="\n") as f:
            f.write("window.%s = %s;\n" % (variable, json.dumps(value, ensure_ascii=False, separators=(",", ":"))))

    def build(self):
        rich = {HOME, CHANGELOG, SWITCHES, GRAPHICS}
        versions = {"changelog/%s.md" % data["version"] for data in self.versions}
        for name in self.pages:
            if name in rich or name in versions or name.startswith(LUA_FOLDER):
                continue
            self.text_page(name)
        self.home()
        self.changelog_pages()
        self.lua_pages()
        self.switch_page()
        self.graphics_page()
        self.data("search.js", "SCFA_SEARCH", self.search)
        address, digest = mermaid_source(read(os.path.join(ROOT, "cmake", "settings", "tools.cmake")))
        for name in sorted(os.listdir(PARTS)):
            with open(self.place("assets/" + name), "w", encoding="utf-8", newline="\n") as f:
                f.write(
                    read(os.path.join(PARTS, name)).replace("<mermaid>", address).replace("<mermaid digest>", digest)
                )
        for name in sorted(self.copied):
            shutil.copyfile(os.path.join(DOCS, name), self.place(name))
        open(os.path.join(self.out, ".nojekyll"), "w", encoding="utf-8").close()
        return self.written


def moving(files):
    """The links to lines in the pages `files` of docs/ and in the two root pages: [(page, line of the page, link)]."""
    pages = ["docs/" + name for name in files if name.endswith(".md")]
    return [
        (page, number, link)
        for page in [*pages, *ROOT_PAGES]
        for number, link in line_links(read(os.path.join(ROOT, page)))
    ]


def broken(out, files):
    """Links between `files`, the site's own in the folder `out`, that lead nowhere: [(page, link)]. A name is
    compared letter for letter, capitals too: Windows and macOS open reference/switches.html when the file is
    SWITCHES.html, the web server does not."""
    anchors, links = {}, {}
    for page in files:
        if page.endswith(".html"):
            text = read(os.path.join(out, page))
            anchors[page] = set(re.findall(r'\bid="([^"]+)"', text))
            links[page] = re.findall(r'\b(?:href|src)="([^"]+)"', text)
    found = []
    for page, targets in sorted(links.items()):
        for target in map(html.unescape, targets):
            if SCHEME_RE.match(target) and not target.startswith("#"):
                continue
            path, _, anchor = target.partition("#")
            path = urllib.parse.unquote(path.partition("?")[0])
            to = posixpath.normpath(posixpath.join(posixpath.dirname(page), path)) if path else page
            if to not in files or (anchor and to in anchors and urllib.parse.unquote(anchor) not in anchors[to]):
                found.append((page, target))
    return found


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    commands = parser.add_subparsers(dest="command", required=True)
    building = commands.add_parser("build", help="write the site")
    building.add_argument("--out", default=os.path.join(ROOT, "tmp", "docs-site"))
    args = parser.parse_args(argv)
    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    site = Site(out)
    written = site.build()
    found = broken(out, site.made)
    for page, target in found:
        print("%s: no page or heading for %s" % (page, target))
    lines = moving(site.files)
    for page, number, link in lines:
        print(
            "%s:%d: %s names lines, which move. Name the function and link the file, or link a commit"
            % (page, number, link)
        )
    missing = sorted(set(site.missing))
    for source, target in missing:
        print("docs/%s: the repository has no file for %s" % (source, target))
    nowhere = len(found) + len(missing)
    print("%d pages written to %s, %d links lead nowhere, %d name lines" % (written, out, nowhere, len(lines)))
    return 1 if found or missing or lines else 0


if __name__ == "__main__":
    sys.exit(main())
