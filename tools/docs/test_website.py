"""Tests for website.py: where pages go, how links are rewritten, the card of a Lua function, the dead-link check."""

import contextlib
import importlib
import io
import os
import re
import tempfile
import unittest
import unittest.mock

import website

ENTRY = {
    "state": "sim",
    "class": None,
    "name": "CreateLight",
    "help": "id = CreateLight(entity|nil, radius) - a light on an entity",
    "origin": "scfa-re",
    "since": "2026.12.001",
    "file": "src/moho/effects/Lights.cpp",
    "arguments": [
        {"name": "entity", "type": "Entity | nil", "text": "what carries the `light`"},
        {"name": "radius", "type": "number", "optional": True},
    ],
    "returns": [{"name": "id", "type": "number", "text": "the handle"}],
    "example": "local id = CreateLight(unit, 12)\nif id < 1 then return end",
    "warning": "Drawing only.",
}


def site(pages=(), files=()):
    """A Site that knows the given pages and files of docs/ and reads nothing from the disk."""
    made = website.Site.__new__(website.Site)
    made.files = [*pages, *files]
    made.pages = {name: website.out_name(name) for name in pages}
    made.repository = None
    made.commit = "a8f1" * 10
    made.copied = set()
    made.missing = []
    made.search = []
    made.abouts = {}
    return made


class Names(unittest.TestCase):
    def test_a_page_keeps_its_place_and_a_readme_becomes_the_index(self):
        self.assertEqual(website.out_name("SWITCHES.md"), "SWITCHES.html")
        self.assertEqual(website.out_name("README.md"), "index.html")
        self.assertEqual(website.out_name("reference/lua/ScfaSave.md"), "reference/lua/ScfaSave.html")
        self.assertEqual(website.out_name("changelog/README.md"), "changelog/index.html")

    def test_a_link_between_pages_is_relative_to_the_page_it_is_on(self):
        self.assertEqual(website.relative("SWITCHES.html", "reference/lua/ScfaSave.html"), "../../SWITCHES.html")
        self.assertEqual(website.relative("reference/index.html", "index.html"), "reference/index.html")


class Links(unittest.TestCase):
    def setUp(self):
        self.site = site(
            pages=["README.md", "SWITCHES.md", "reference/README.md", "reference/switches.md"],
            files=["images/net/sweep.svg", "reference/data/lua-api.json"],
        )

    def test_a_link_to_a_page_of_docs_leads_to_its_html_page_and_keeps_the_heading(self):
        link = self.site.linker("reference/switches.md", "reference/switches.html")
        self.assertEqual(link("../SWITCHES.md#server-mode"), "../SWITCHES.html#server-mode")
        self.assertEqual(link("README.md"), "index.html")

    def test_a_link_to_a_folder_leads_to_the_page_of_its_readme(self):
        self.assertEqual(self.site.linker("README.md", "index.html")("reference/"), "reference/index.html")

    def test_a_file_of_docs_is_copied_and_linked_beside_the_pages(self):
        link = self.site.linker("SWITCHES.md", "SWITCHES.html")
        self.assertEqual(link("images/net/sweep.svg"), "images/net/sweep.svg")
        self.assertEqual(link("reference/data/lua-api.json"), "reference/data/lua-api.json")
        self.assertEqual(self.site.copied, {"images/net/sweep.svg", "reference/data/lua-api.json"})

    def test_a_file_outside_docs_leads_to_the_repository(self):
        link = self.site.linker("reference/switches.md", "reference/switches.html")
        self.assertEqual(link("../../src/moho/sim/Sim.cpp#L10"), website.REPO + "/blob/master/src/moho/sim/Sim.cpp#L10")
        self.assertEqual(link("../../CONTRIBUTING.md"), website.REPO + "/blob/master/CONTRIBUTING.md")
        self.assertEqual(link("../../tools/docs"), website.REPO + "/tree/master/tools/docs")

    def test_a_picture_outside_docs_is_read_from_the_repository_as_a_file(self):
        link = self.site.linker("README.md", "index.html")
        self.assertEqual(link("../data/logo.png"), website.RAW + "/data/logo.png")

    def test_an_address_a_heading_of_the_same_page_and_a_path_above_the_repository_stay(self):
        link = self.site.linker("README.md", "index.html")
        for target in ("https://example.org/a.md", "mailto:a@example.org", "#heading", "../../outside.md"):
            self.assertEqual(link(target), target)

    def test_a_page_of_docs_that_is_not_in_the_repository_is_not_copied(self):
        link = self.site.linker("README.md", "index.html")
        self.assertEqual(link("DRAFT.md"), website.REPO + "/blob/master/docs/DRAFT.md")
        self.assertEqual(self.site.copied, set())

    def test_a_link_to_a_file_the_repository_lacks_is_kept_for_the_report(self):
        link = self.site.linker("SWITCHES.md", "SWITCHES.html")
        link("../CONTRIBUTING.md")
        link("../src/no/such/File.cpp")
        self.assertEqual(self.site.missing, [("SWITCHES.md", "../src/no/such/File.cpp")])


class Repository(unittest.TestCase):
    def test_a_site_of_this_repository_links_a_file_of_docs_beside_its_pages(self):
        made = website.Site("")
        link = made.linker("SWITCHES.md", "SWITCHES.html")
        self.assertEqual(link("reference/data/lua-api.json"), "reference/data/lua-api.json")
        self.assertEqual(made.copied, {"reference/data/lua-api.json"})


class Written(unittest.TestCase):
    def test_a_browser_gets_the_digest_of_what_draws_the_diagrams(self):
        digest = "00" * 31 + "ff"
        lines = ["  URL https://a.org/m@<release>/m.js", "  SHA256 any " + digest, '  LICENSE "MIT"']
        for order in (lines, lines[::-1], lines[1:] + lines[:1]):  # the last line of a row ends in a bracket
            row = (
                "scfa_library(mermaid RELEASE 1.2.3\n" + "\n".join(order) + ")\n\nscfa_library(b RELEASE 4\n  URL c)\n"
            )
            address, integrity = website.mermaid_source(row)
            self.assertEqual(address, "https://a.org/m@1.2.3/m.js")
            self.assertEqual(integrity, "sha256-" + "A" * 41 + "P8=")

    def test_a_file_the_site_writes_is_remembered_under_its_name(self):
        with tempfile.TemporaryDirectory() as folder:
            made = site()
            made.out, made.made = folder, set()
            made.data("search.js", "SCFA_SEARCH", [])
            path = made.place("reference/data/a.json")
            self.assertTrue(os.path.isdir(os.path.dirname(path)))
            self.assertTrue(os.path.isfile(os.path.join(folder, "assets", "search.js")))
            self.assertEqual(made.made, {"assets/search.js", "reference/data/a.json"})


HERE = "https://github.com/Draiget/scfa-re/blob/"


class LineLinks(unittest.TestCase):
    """A file moves on, so a link names lines of it only behind a commit."""

    def test_each_way_to_name_lines_is_found_with_its_own_line(self):
        for link in (
            "[f](../src/a.cpp#L10)",
            "[f](<a.cpp#L1-L2>)",
            "[f]: a.cpp#L7",
            '<a href="a.cpp#L3C1">f</a>',
            "[f](%smaster/a.cpp?plain=1#L3)" % HERE,
            "see %smaster/a.cpp#L3" % HERE.replace("github", "GitHub").replace("github", "GitHub"),
        ):
            self.assertEqual([number for number, _ in website.line_links("text\n" + link)], [2], link)

    def test_a_commit_another_repository_a_heading_and_code_are_no_faults(self):
        for text in (
            "[f](%s%s/a.cpp#L10)" % (HERE, "a8f1" * 10),
            "[f](https://github.com/llvm/x/blob/main/a.cpp#L1)",
            "[f](../README.md#Linux) [g](#L)",
            "`[f](a.cpp#L1)`",
            "```\n[f](a.cpp#L1)\n```",
            "~~~~\n~~~\n[f](a.cpp#L1)\n~~~~",
        ):
            self.assertEqual(website.line_links(text), [], text)

    def test_the_build_fails_for_one_in_a_page_and_one_in_a_root_page(self):
        read, printed = website.read, io.StringIO()
        planted = {name: "\n[f](%s#L10)\n" % name for name in ("SWITCHES.md", *website.ROOT_PAGES)}
        with (
            tempfile.TemporaryDirectory() as out,
            contextlib.redirect_stdout(printed),
            unittest.mock.patch.object(
                website, "read", lambda path: read(path) + planted.get(os.path.basename(path), "")
            ),
        ):
            self.assertEqual(importlib.import_module("build").main(["site", "--out", out]), 1)
        for page in ("docs/reference/SWITCHES.md", *website.ROOT_PAGES):
            self.assertRegex(printed.getvalue(), r"(?m)^%s:\d+: \S+#L10 names lines" % re.escape(page))


class Function(unittest.TestCase):
    def test_the_call_marks_types_names_and_optional_arguments(self):
        made = website.signature_html(ENTRY)
        self.assertTrue(made.startswith('<span class="ty">number</span> <span class="fn">CreateLight</span>('))
        self.assertIn('<span class="ty">Entity | nil</span> <span class="an">entity</span>', made)
        self.assertIn('<span class="op">[<span class="ty">number</span> <span class="an">radius</span>]</span>', made)

    def test_a_method_shows_its_class_and_a_function_without_arguments_empty_brackets(self):
        made = website.signature_html({"class": "UserUnit", "name": "Clear", "arguments": [], "returns": []})
        self.assertEqual(made, '<span class="cl">UserUnit</span>:<span class="fn">Clear</span>()')

    def test_a_card_has_the_call_the_source_line_each_part_and_escaped_code(self):
        made = site(pages=["reference/lua/globals-simulation.md"]).function_html(
            ENTRY, "createlight", "reference/lua/globals-simulation.md", "reference/lua/globals-simulation.html", 2799
        )
        self.assertIn('<section class="function state-sim" id="createlight">', made)
        self.assertIn(
            website.REPO + "/blob/%s/src/moho/effects/Lights.cpp#L2799\">View source</a>" % ("a8f1" * 10), made
        )
        self.assertIn('<span class="chip added">Added in 2026.12.001</span>', made)
        self.assertIn("<p>A light on an entity</p>", made)
        self.assertIn('<blockquote class="alert warning">', made)
        self.assertIn('<div class="about">what carries the <code>light</code></div>', made)
        self.assertIn('<span class="note">optional</span>', made)
        self.assertIn("<h3>Returns</h3>", made)
        self.assertIn("if id &lt; 1 then return end</code></pre>", made)

    def test_without_a_commit_a_card_links_the_file_and_no_line(self):
        made = site()
        made.commit = None
        card = made.function_html(ENTRY, "createlight", "reference/lua/a.md", "reference/lua/a.html", 2799)
        self.assertIn('/blob/master/src/moho/effects/Lights.cpp">View source</a>', card)
        self.assertNotIn("#L2799", card)

    def test_only_long_code_may_break_inside_a_table_cell(self):
        made = website.breakable("<td><code>sim_Workers</code> <code>/con name=value;name2=value2;name3=3</code></td>")
        self.assertIn("<code>sim_Workers</code>", made)
        self.assertIn('<code class="long">/con name=value;name2=value2;name3=3</code>', made)

    def test_a_function_not_released_yet_says_so_in_words(self):
        self.assertEqual(website.since_text("2026.12.004"), "Added in 2026.12.004")
        self.assertEqual(website.since_text("next release"), "Added in the next release")


class Home(unittest.TestCase):
    def setUp(self):
        made = website.Site("")
        with unittest.mock.patch.object(made, "write") as write:
            made.home()
        self.site, self.body = made, write.call_args.args[2]

    def test_it_leads_to_the_steps_to_install_and_brings_its_picture(self):
        self.assertIn('<a class="big" href="%s"><b>How to install</b>' % website.INSTALL, self.body)
        self.assertIn('href="%s/blob/master/README.md#install-a-release"' % website.REPO, self.body)
        self.assertEqual(self.site.missing, [])
        self.assertIn(website.BANNER, self.site.copied)

    def test_a_card_is_headed_by_the_title_of_its_page_and_marked_with_its_kind(self):
        self.assertIn('<span class="kind guide">guide</span><b>Contributing</b>', self.body)


class Broken(unittest.TestCase):
    def write(self, folder, name, text):
        path = os.path.join(folder, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as handle:
            handle.write(text)

    def test_a_missing_page_and_a_missing_heading_are_found_and_the_rest_is_not(self):
        with tempfile.TemporaryDirectory() as folder:
            self.write(
                folder,
                "index.html",
                '<a href="a/b.html#here">1</a><a href="a/b.html#gone">2</a><a href="none.html">3</a>'
                '<a href="https://example.org/x">4</a><a href="#top">5</a><a href="a/b.html?q=sim_">6</a>'
                '<a href="older.html">7</a>',
            )
            self.write(folder, "older.html", "")  # of an earlier build into the same folder
            self.write(folder, "a/b.html", '<h2 id="here">x</h2><a href="../index.html">up</a>')
            self.assertEqual(
                website.broken(folder, {"index.html", "a/b.html"}),
                [
                    ("index.html", "a/b.html#gone"),
                    ("index.html", "none.html"),
                    ("index.html", "#top"),
                    ("index.html", "older.html"),
                ],
            )

    def test_a_link_that_differs_only_in_capitals_leads_nowhere(self):
        with tempfile.TemporaryDirectory() as folder:
            self.write(folder, "index.html", '<a href="a/switches.html">1</a><a href="a/SWITCHES.html#x">2</a>')
            self.write(folder, "a/SWITCHES.html", '<h2 id="x">x</h2>')
            found = website.broken(folder, {"index.html", "a/SWITCHES.html"})
            self.assertEqual(found, [("index.html", "a/switches.html")])


if __name__ == "__main__":
    unittest.main()
