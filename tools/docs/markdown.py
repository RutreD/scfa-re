#!/usr/bin/env python3
"""Markdown to HTML for the pages of docs/: the part of GitHub's Markdown those pages use, with no package needed.

    html, headings = markdown.render(text, link=lambda target: target)

Blocks: headings (with GitHub's anchors), paragraphs, fenced code, tables, lists (nested, numbered, task items),
quotes (and GitHub's `[!NOTE]` kind), rules, raw HTML. In a line: code, links, images, bold, italic, strikethrough,
bare addresses, raw HTML tags. `link` rewrites the target of every link and image.
"""

from __future__ import annotations

import html
import re

FENCE_RE = re.compile(r"^(\s*)(`{3,}|~{3,})\s*([^`]*)$")
HEADING_RE = re.compile(r"^(#{1,6})\s+(.*?)\s*#*\s*$")
ITEM_RE = re.compile(r"^(\s*)([-*+]|\d{1,9}[.)])(\s+)(.*)$")
RULE_RE = re.compile(r"^\s{0,3}([-*_])\s*(\1\s*){2,}$")
DIVIDER_RE = re.compile(r"^\s*\|?\s*:?-+:?\s*(\|\s*:?-+:?\s*)*\|?\s*$")
HTML_BLOCK_RE = re.compile(
    r"^\s{0,3}</?(?:p|div|picture|source|details|summary|table|tr|td|th|center|h[1-6])\b", re.IGNORECASE
)
TAG_RE = re.compile(
    r"</?[A-Za-z][A-Za-z0-9]*(?:\s+[A-Za-z_:][\w:.-]*(?:\s*=\s*(?:\"[^\"]*\"|'[^']*'|[^\s\"'=<>`]+))?)*\s*/?>"
)
ATTRIBUTE_RE = re.compile(r"\b(href|src|srcset)\s*=\s*\"([^\"]*)\"")
ENTITY_RE = re.compile(r"&(?:[A-Za-z][A-Za-z0-9]*|#\d+|#x[0-9A-Fa-f]+);")
BARE_RE = re.compile(r"(?<![\w/\"'=(])(https?://[^\s<>`]*[^\s<>`.,;:!?)\]'\"])")
MARK = "\x00%d\x00"
MARK_RE = re.compile("\x00(\\d+)\x00")
ALERTS = ("NOTE", "TIP", "IMPORTANT", "WARNING", "CAUTION")


def slug(text, seen=None):
    """The anchor GitHub gives a heading; `seen` counts repeats, which get -1, -2 and so on."""
    made = re.sub(r"[^\w\- ]", "", text.strip().lower()).replace(" ", "-")
    if seen is None:
        return made
    count = seen.get(made, 0)
    seen[made] = count + 1
    return made if count == 0 else "%s-%d" % (made, count)


def plain(text):
    """A heading's text as GitHub reads it for the anchor: without links' targets, code marks and emphasis marks."""
    text = re.sub(r"!?\[([^\]]*)\]\([^)]*\)", r"\1", text)
    return re.sub(r"[`*]|<[^>]+>", "", text)


def html_block(line):
    """Whether a line opens raw HTML: a block tag at its start, or nothing but tags on it."""
    return bool(HTML_BLOCK_RE.match(line)) or (line.lstrip().startswith("<") and not TAG_RE.sub("", line).strip())


class Page:
    def __init__(self, link=None):
        self.link = link or (lambda target: target)
        self.headings = []
        self.seen = {}

    # --- in a line ---

    def keep(self, kept, text):
        kept.append(text)
        return MARK % (len(kept) - 1)

    def target(self, text):
        return html.escape(self.link(text.strip()), quote=True)

    def raw(self, tag):
        """A raw HTML tag with its link and picture addresses rewritten."""

        def moved(match):
            value = match.group(2)
            if match.group(1) == "srcset":
                value = ", ".join(
                    " ".join([self.link(part.split()[0]), *part.split()[1:]])
                    for part in value.split(",")
                    if part.strip()
                )
            else:
                value = self.link(value)
            return '%s="%s"' % (match.group(1), html.escape(value, quote=True))

        return ATTRIBUTE_RE.sub(moved, tag)

    def links(self, text, kept):
        """`text` with every `[words](target)` and `![words](target)` replaced by a mark for its HTML."""
        out, at = [], 0
        while at < len(text):
            start = text.find("[", at)
            if start < 0:
                break
            if start > 0 and text[start - 1] == "\\":
                out.append(text[at : start + 1])
                at = start + 1
                continue
            depth, close = 0, -1
            for index in range(start, len(text)):
                if text[index] == "[" and text[index - 1 : index] != "\\":
                    depth += 1
                elif text[index] == "]" and text[index - 1 : index] != "\\":
                    depth -= 1
                    if depth == 0:
                        close = index
                        break
            if close < 0 or text[close + 1 : close + 2] != "(":
                out.append(text[at : start + 1])
                at = start + 1
                continue
            depth, end = 0, -1
            for index in range(close + 1, len(text)):
                if text[index] == "(":
                    depth += 1
                elif text[index] == ")":
                    depth -= 1
                    if depth == 0:
                        end = index
                        break
            if end < 0:
                out.append(text[at : start + 1])
                at = start + 1
                continue
            words, inside = text[start + 1 : close], text[close + 2 : end].strip()
            title = re.search(r"\s+\"([^\"]*)\"$", inside)
            if title:
                inside = inside[: title.start()]
            inside = inside.strip("<>")
            picture = start > 0 and text[start - 1] == "!"
            before = text[at : start - 1] if picture else text[at:start]
            out.append(before)
            extra = ' title="%s"' % html.escape(title.group(1), quote=True) if title else ""
            if picture:
                made = '<img src="%s" alt="%s"%s>' % (self.target(inside), html.escape(plain(words), quote=True), extra)
            else:
                made = '<a href="%s"%s>%s</a>' % (self.target(inside), extra, self.spans(words, kept))
            out.append(self.keep(kept, made))
            at = end + 1
        out.append(text[at:])
        return "".join(out)

    def spans(self, text, kept):
        """The HTML of a line's text; `kept` holds the pieces that later steps must not touch."""

        def code(match):
            inner = match.group(2)
            if inner.startswith(" ") and inner.endswith(" ") and inner.strip():
                inner = inner[1:-1]
            return self.keep(kept, "<code>%s</code>" % html.escape(inner, quote=False))

        text = re.sub(r"(?<!`)(`+)(?!`)(.+?)(?<!`)\1(?!`)", code, text, flags=re.DOTALL)
        text = self.links(text, kept)
        text = re.sub(
            r"<(https?://[^\s<>]+)>", lambda m: self.keep(kept, '<a href="%s">%s</a>' % (m.group(1), m.group(1))), text
        )
        text = TAG_RE.sub(lambda m: self.keep(kept, self.raw(m.group(0))), text)
        text = re.sub(r"<!--.*?-->", "", text, flags=re.DOTALL)
        text = ENTITY_RE.sub(lambda m: self.keep(kept, m.group(0)), text)
        text = re.sub(r"\\([\\`*_{}\[\]()#+\-.!|<>~])", lambda m: self.keep(kept, html.escape(m.group(1))), text)
        text = html.escape(text, quote=False)
        text = BARE_RE.sub(lambda m: self.keep(kept, '<a href="%s">%s</a>' % (m.group(1), m.group(1))), text)
        text = re.sub(r"\*\*(?=\S)(.+?)(?<=\S)\*\*", r"<strong>\1</strong>", text, flags=re.DOTALL)
        text = re.sub(r"(?<![\w*])\*(?=[^\s*])(.+?)(?<=[^\s*])\*(?![\w*])", r"<em>\1</em>", text, flags=re.DOTALL)
        text = re.sub(r"(?<![\w_])__(?=\S)(.+?)(?<=\S)__(?![\w_])", r"<strong>\1</strong>", text, flags=re.DOTALL)
        text = re.sub(r"(?<![\w_])_(?=[^\s_])(.+?)(?<=[^\s_])_(?![\w_])", r"<em>\1</em>", text, flags=re.DOTALL)
        text = re.sub(r"~~(?=\S)(.+?)(?<=\S)~~", r"<del>\1</del>", text, flags=re.DOTALL)
        return re.sub(r"(?: {2,}|\\)\n", "<br>\n", text)

    def inline(self, text):
        kept = []
        made = self.spans(text, kept)
        while MARK_RE.search(made):
            made = MARK_RE.sub(lambda m: kept[int(m.group(1))], made)
        return made

    # --- blocks ---

    def starts_block(self, lines, at):
        line = lines[at]
        if FENCE_RE.match(line) or HEADING_RE.match(line) or RULE_RE.match(line) or line.lstrip().startswith(">"):
            return True
        if html_block(line) or line.lstrip().startswith("<!--"):
            return True
        item = ITEM_RE.match(line)
        if item and (item.group(2) in "-*+" or item.group(2)[:-1] == "1"):
            return True
        return "|" in line and at + 1 < len(lines) and bool(DIVIDER_RE.match(lines[at + 1])) and "-" in lines[at + 1]

    def blocks(self, lines):
        out, at = [], 0
        while at < len(lines):
            line = lines[at]
            if not line.strip():
                at += 1
                continue
            fence = FENCE_RE.match(line)
            if fence:
                at = self.fence(lines, at, fence, out)
                continue
            if line.lstrip().startswith("<!--"):
                while at < len(lines) and "-->" not in lines[at]:
                    at += 1
                at += 1
                continue
            heading = HEADING_RE.match(line)
            if heading:
                level, text = len(heading.group(1)), heading.group(2)
                anchor = slug(plain(text), self.seen)
                self.headings.append((level, re.sub(r"<[^>]+>", "", self.inline(text)), anchor))
                out.append('<h%d id="%s">%s</h%d>' % (level, anchor, self.inline(text), level))
                at += 1
                continue
            if RULE_RE.match(line):
                out.append("<hr>")
                at += 1
                continue
            if html_block(line):
                start = at
                while at < len(lines) and lines[at].strip():
                    at += 1
                out.append(self.raw("\n".join(lines[start:at])))
                continue
            if line.lstrip().startswith(">"):
                at = self.quote(lines, at, out)
                continue
            if "|" in line and at + 1 < len(lines) and DIVIDER_RE.match(lines[at + 1]) and "-" in lines[at + 1]:
                at = self.table(lines, at, out)
                continue
            if ITEM_RE.match(line):
                at = self.items(lines, at, out)
                continue
            start = at
            at += 1
            while at < len(lines) and lines[at].strip() and not self.starts_block(lines, at):
                at += 1
            out.append("<p>%s</p>" % self.inline("\n".join(part.strip() for part in lines[start:at])))
        return "\n".join(out)

    def fence(self, lines, at, fence, out):
        indent, marker, language = len(fence.group(1)), fence.group(2), fence.group(3).strip().split(" ")[0]
        body, at = [], at + 1
        end = re.compile(r"\s{0,%d}%s{%d,}\s*" % (indent + 3, re.escape(marker[0]), len(marker)))
        while at < len(lines) and not end.fullmatch(lines[at]):
            body.append(lines[at][min(indent, len(lines[at]) - len(lines[at].lstrip())) :])
            at += 1
        text = html.escape("\n".join(body), quote=False)
        if language == "mermaid":
            out.append('<pre class="mermaid">%s</pre>' % text)
        else:
            kind = ' class="language-%s"' % html.escape(language, quote=True) if language else ""
            out.append("<pre><code%s>%s</code></pre>" % (kind, text))
        return at + 1

    def quote(self, lines, at, out):
        body = []
        while (
            at < len(lines)
            and lines[at].strip()
            and (lines[at].lstrip().startswith(">") or not self.starts_block(lines, at))
        ):
            body.append(re.sub(r"^\s*>\s?", "", lines[at]))
            at += 1
        kind = re.match(r"^\[!(%s)\]\s*$" % "|".join(ALERTS), body[0]) if body else None
        if kind:
            name = kind.group(1).lower()
            inner = self.blocks(body[1:])
            out.append(
                '<blockquote class="alert %s"><p class="alert-title">%s</p>\n%s</blockquote>'
                % (name, name.capitalize(), inner)
            )
        else:
            out.append("<blockquote>\n%s\n</blockquote>" % self.blocks(body))
        return at

    @staticmethod
    def cells(line):
        """The cells of a table row; `\\|` is a bar inside a cell."""
        line = line.strip().removeprefix("|")
        if line.endswith("|") and not line.endswith("\\|"):
            line = line[:-1]
        return [cell.replace("\\|", "|").strip() for cell in re.split(r"(?<!\\)\|", line)]

    def table(self, lines, at, out):
        head = self.cells(lines[at])
        sides = []
        for mark in self.cells(lines[at + 1]):
            side = "center" if mark.startswith(":") and mark.endswith(":") else "right" if mark.endswith(":") else ""
            sides.append(' style="text-align:%s"' % side if side else "")
        sides += [""] * len(head)
        rows = ["<tr>%s</tr>" % "".join("<th%s>%s</th>" % (sides[i], self.inline(cell)) for i, cell in enumerate(head))]
        at += 2
        body = []
        while at < len(lines) and lines[at].strip() and "|" in lines[at]:
            row = (self.cells(lines[at]) + [""] * len(head))[: len(head)]
            body.append(
                "<tr>%s</tr>" % "".join("<td%s>%s</td>" % (sides[i], self.inline(cell)) for i, cell in enumerate(row))
            )
            at += 1
        out.append(
            '<div class="table"><table>\n<thead>%s</thead>\n<tbody>\n%s\n</tbody>\n</table></div>'
            % (rows[0], "\n".join(body))
        )
        return at

    def items(self, lines, at, out):
        first = ITEM_RE.match(lines[at])
        base, numbered = len(first.group(1)), first.group(2)[0].isdigit()
        made = []
        while at < len(lines):
            item = ITEM_RE.match(lines[at])
            if (
                not item
                or len(item.group(1)) > base + 1
                or len(item.group(1)) < base
                or item.group(2)[0].isdigit() != numbered
            ):
                break
            inside = len(item.group(1)) + len(item.group(2)) + min(len(item.group(3)), 4)
            body, at = [item.group(4)], at + 1
            while at < len(lines):
                line = lines[at]
                if not line.strip():
                    after = at
                    while after < len(lines) and not lines[after].strip():
                        after += 1
                    if after < len(lines) and len(lines[after]) - len(lines[after].lstrip()) > base + 1:
                        body.append("")
                        at += 1
                        continue
                    break
                indent = len(line) - len(line.lstrip())
                if indent > base + 1:
                    body.append(line[min(indent, inside) :])
                elif ITEM_RE.match(line) or self.starts_block(lines, at):
                    break
                else:
                    body.append(line.strip())
                at += 1
            made.append(body)
            after = at
            while after < len(lines) and not lines[after].strip():
                after += 1
            following = ITEM_RE.match(lines[after]) if after < len(lines) else None
            if following and len(following.group(1)) == base and following.group(2)[0].isdigit() == numbered:
                at = after
        tag = "ol" if numbered else "ul"
        start = ' start="%s"' % first.group(2)[:-1] if numbered and first.group(2)[:-1] != "1" else ""
        rows = []
        for body in made:
            task = re.match(r"^\[([ xX])\]\s+(.*)$", body[0])
            inner = self.blocks([task.group(2), *body[1:]] if task else body)
            if inner.startswith("<p>") and inner.count("<p>") == 1:
                inner = inner.replace("<p>", "", 1).replace("</p>", "", 1)
            if task:
                done = " checked" if task.group(1) != " " else ""
                inner = '<input type="checkbox" disabled%s> %s' % (done, inner)
            rows.append("<li>%s</li>" % inner)
        out.append("<%s%s>\n%s\n</%s>" % (tag, start, "\n".join(rows), tag))
        return at


def render(text, link=None):
    """(HTML, [(level, text, anchor)]) of a Markdown page."""
    page = Page(link)
    made = page.blocks(text.replace("\r\n", "\n").expandtabs(4).split("\n"))
    return made, page.headings


def inline(text, link=None):
    """The HTML of one line of Markdown, such as a changelog entry."""
    return Page(link).inline(text)
