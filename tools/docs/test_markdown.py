"""Tests for markdown.py: the part of GitHub's Markdown the pages of docs/ use."""

import unittest

import markdown


def html(text, link=None):
    return markdown.render(text, link)[0]


class Lines(unittest.TestCase):
    def test_code_keeps_its_marks_and_a_link_goes_through_the_rewriter(self):
        made = markdown.inline(
            "Run `a < b *c*` then [the **guide**](BUILDING.md#x).", lambda t: t.replace(".md", ".html")
        )
        self.assertEqual(
            made, 'Run <code>a &lt; b *c*</code> then <a href="BUILDING.html#x">the <strong>guide</strong></a>.'
        )

    def test_a_picture_inside_a_link_and_brackets_in_a_target(self):
        self.assertEqual(
            markdown.inline("[![logo](a.png)](https://x.org/a_(b))"),
            '<a href="https://x.org/a_(b)"><img src="a.png" alt="logo"></a>',
        )

    def test_emphasis_raw_tags_entities_and_bare_addresses(self):
        self.assertEqual(
            markdown.inline("*a* **b** ~~c~~ snake_case_name 2 * 3<br><sub>x &amp; y</sub> https://x.org/a."),
            '<em>a</em> <strong>b</strong> <del>c</del> snake_case_name 2 * 3<br><sub>x &amp; y</sub> '
            '<a href="https://x.org/a">https://x.org/a</a>.',
        )

    def test_text_that_looks_like_a_tag_is_shown_and_an_escaped_mark_is_plain(self):
        self.assertEqual(markdown.inline("a < b, <tag> and \\*no\\*"), "a &lt; b, <tag> and *no*")
        self.assertEqual(
            markdown.inline("use `<tag>` and 1 < 2 > 0"), "use <code>&lt;tag&gt;</code> and 1 &lt; 2 &gt; 0"
        )

    def test_a_raw_tag_s_addresses_are_rewritten_too(self):
        made = markdown.inline('<img src="images/a.png" alt="x">', lambda target: "../" + target)
        self.assertEqual(made, '<img src="../images/a.png" alt="x">')


class Blocks(unittest.TestCase):
    def test_headings_get_github_s_anchors_and_repeats_are_numbered(self):
        made, headings = markdown.render("# The `scfa` tool: what's new\n\n## Use\n\n## Use\n")
        self.assertIn('<h1 id="the-scfa-tool-whats-new">The <code>scfa</code> tool: what\'s new</h1>', made)
        self.assertEqual(
            [(level, anchor) for level, _, anchor in headings],
            [(1, "the-scfa-tool-whats-new"), (2, "use"), (2, "use-1")],
        )
        self.assertEqual(headings[0][1], "The scfa tool: what's new")

    def test_a_paragraph_joins_its_lines_and_a_fence_keeps_its_text(self):
        made = html("one\ntwo\n\n```sh\nscfa build <how> # *x*\n```\nafter")
        self.assertEqual(
            made,
            '<p>one\ntwo</p>\n<pre><code class="language-sh">scfa build &lt;how&gt; # *x*</code></pre>\n<p>after</p>',
        )
        self.assertIn('<pre class="mermaid">graph TD</pre>', html("```mermaid\ngraph TD\n```"))

    def test_a_fence_ends_at_a_mark_of_its_kind_at_least_as_long(self):
        made = html("~~~~\n~~~\n```\n<b>\n~~~~~\nafter")
        self.assertEqual(made, "<pre><code>~~~\n```\n&lt;b&gt;</code></pre>\n<p>after</p>")
        self.assertEqual(html("```\nx\n``` y\n```"), "<pre><code>x\n``` y</code></pre>")

    def test_a_table_has_its_sides_and_a_bar_inside_code_stays_in_its_cell(self):
        made = html("| Name | Cost |\n|---|--:|\n| `a\\|b` | 4 % |\n| only |\n")
        self.assertIn('<th>Name</th><th style="text-align:right">Cost</th>', made)
        self.assertIn('<tr><td><code>a|b</code></td><td style="text-align:right">4 %</td></tr>', made)
        self.assertIn('<tr><td>only</td><td style="text-align:right"></td></tr>', made)

    def test_lists_nest_number_and_tick(self):
        made = html("- one\n  - inner `x`\n  - more\n- two\n  goes on\n\n1. first\n2. second\n\n- [x] done\n- [ ] open")
        self.assertIn(
            "<ul>\n<li>one\n<ul>\n<li>inner <code>x</code></li>\n<li>more</li>\n</ul></li>\n"
            "<li>two\ngoes on</li>\n</ul>",
            made,
        )
        self.assertIn("<ol>\n<li>first</li>\n<li>second</li>\n</ol>", made)
        self.assertIn('<li><input type="checkbox" disabled checked> done</li>', made)

    def test_a_line_that_starts_with_a_picture_is_still_text(self):
        made = html('- <img src="new.svg" alt="New"> **Faster** links\n\n<img src="a.png">\n')
        self.assertIn('<li><img src="new.svg" alt="New"> <strong>Faster</strong> links</li>', made)
        self.assertTrue(made.endswith('<img src="a.png">'))

    def test_a_list_item_holds_a_paragraph_and_a_fence(self):
        made = html("1. step\n\n   ```\n   run\n   ```\n\n   then this\n2. next")
        self.assertIn("<li><p>step</p>\n<pre><code>run</code></pre>\n<p>then this</p></li>\n<li>next</li>", made)

    def test_a_quote_an_alert_a_comment_and_raw_html(self):
        made = html(
            "<!-- made\nby a tool -->\n> quoted\n> text\n\n> [!NOTE]\n> read this\n\n"
            "<details>\n<summary>More</summary>\n\ninside\n\n</details>"
        )
        self.assertNotIn("made", made)
        self.assertIn("<blockquote>\n<p>quoted\ntext</p>\n</blockquote>", made)
        self.assertIn(
            '<blockquote class="alert note"><p class="alert-title">Note</p>\n<p>read this</p></blockquote>', made
        )
        self.assertIn("<details>\n<summary>More</summary>\n<p>inside</p>\n</details>", made)


if __name__ == "__main__":
    unittest.main()
