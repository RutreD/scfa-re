#!/usr/bin/env python3
"""Every generated page of docs/ with one command.

    python tools/docs/build.py render                    write the pages that are out of step with the source or data
    python tools/docs/build.py check                     write nothing; fail when a page is out of step
    python tools/docs/build.py next [--sha C] [...]      the changes no release has yet, then every page
    python tools/docs/build.py release <tag> [--sha C]   what a release adds, then every page
    python tools/docs/build.py site [--out DIR]          the website (tools/docs/website.py)

`next` is what a change to master runs: it adds the Player-Note lines of the commits that came since its last run to
docs/changelog/data/next.json (changelog.py next), so that docs/changelog/next.md lists what master has that the
newest release doesn't, and writes every other page from the source of the day. It names every commit since that
release that the changelog says nothing about and ends with 1 until each is answered, with `--note <commit> "text"`
or `--no-entry <commit> ...`.

`release` makes the version's changelog data from the commits' Player-Note lines when none is committed
(changelog.py draft), writes that version into every Lua function that is new since the last release (lua_api.py
release), and renders the rest. It is what the Docs workflow runs after a release, and it can be run by hand before
one, to read and edit the changelog first.
"""

from __future__ import annotations

import argparse
import os
import sys

import changelog
import graphics
import index
import lua_api
import platforms
import switches
import website

# The Lua pages first: the changelog's draft reads which functions are new, and the index lists every page.
TOOLS = (lua_api, switches, graphics, platforms, changelog, index)


def render(check):
    """Each tool's pages in turn; the number of tools whose pages are out of step, when only checking."""
    return sum(tool.render(check) for tool in TOOLS)


def coming(args):
    """The notes of the commits master got since the last look into the changelog's data of what is not released
    yet (changelog.py next), then every page. 1 when a commit waits for an answer."""
    waiting = changelog.write_next(args)
    failed = render(False)
    changelog.report(waiting)
    return failed or int(bool(waiting) and not args.unanswered_ok)


def release(tag, sha):
    if not changelog.TAG_RE.match(tag):
        sys.exit("build: %s is not a version (YYYY.MM.NNN)" % tag)
    if os.path.isfile(os.path.join(changelog.DATA_DIR, tag + ".json")):
        print("docs/changelog/data/%s.json is committed: kept as it is" % tag)
    else:
        changelog.main(["draft", "--tag", tag, "--sha", sha])
    # The release's own commit says which functions it ships. The checkout may be newer, and a function added after
    # the release belongs to the next one: the second pass lists those as not released yet.
    failed = lua_api.render(False, release=tag, files=lua_api.commit_sources(sha))
    return failed or render(False)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("render", help="write the pages that are out of step")
    commands.add_parser("check", help="write nothing; fail when a page is out of step")
    changelog.next_arguments(commands.add_parser("next", help="the changes no release has yet, then every page"))
    releasing = commands.add_parser("release", help="what a release adds, then every page")
    releasing.add_argument("tag")
    releasing.add_argument("--sha", default="HEAD", help="the commit the release was built from (default HEAD)")
    building = commands.add_parser("site", help="the website")
    building.add_argument("--out")
    args = parser.parse_args(argv)
    if args.command == "site":
        return website.main(["build", *(["--out", args.out] if args.out else [])])
    if args.command == "release":
        return release(args.tag, args.sha)
    if args.command == "next":
        return coming(args)
    failed = render(args.command == "check")
    if failed:
        print("%d of the tools above have pages out of step: run `python tools/docs/build.py render`" % failed)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
