// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "ReleaseNotes.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <ranges>
#include <regex>
#include <set>

namespace scfa::release::notes
{
  namespace
  {
    constexpr std::string_view kProject = "https://github.com/Draiget/scfa-re";

    constexpr std::string_view kLuaApi = "Lua API and mods";
    constexpr std::string_view kRemark = "note";

    /**
     * The types in the order in which an area lists them, each with its badge.
     */
    struct Badge
    {
      std::string_view type;
      std::string_view label;
      std::string_view colour;
    };
    constexpr std::array<Badge, 5> kBadges{{
      {"new", "New", "1a7f37"},
      {"changed", "Changed", "0969da"},
      {"faster", "Faster", "8250df"},
      {"fixed", "Fixed", "bc4c00"},
      {"removed", "Removed", "cf222e"},
    }};

    /**
     * The place of <type> among them; that of a remark is behind them all.
     */
    std::size_t PlaceOf(
      const Entry& entry
    )
    {
      return static_cast<std::size_t>(std::ranges::find(kBadges, entry.type, &Badge::type) - kBadges.begin());
    }

    void Add(
      Words& lines,
      const Words& more
    )
    {
      lines.insert(lines.end(), more.begin(), more.end());
    }

    std::string TextOf(
      const online::JsonNode& items
    )
    {
      std::string text;
      for (const online::JsonNode& item : items.items) {
        text += (text.empty() ? "" : ", ") + item.text;
      }
      return text;
    }

    const online::JsonNode& Part(
      const online::JsonNode& node,
      const std::string& name,
      std::string_view file
    )
    {
      const online::JsonNode* const part = node.Get(name);
      if (part == nullptr) {
        throw Failure(std::format("{} has no '{}'", file, name));
      }
      return *part;
    }

    std::string ReplayChecks(
      const Release& release
    )
    {
      if (release.run.empty()) {
        return "Built by hand: no parity run is tied to this build.";
      }
      const online::JsonNode* const failures = release.report ? release.report->Get("regressions") : nullptr;
      const bool failed = failures != nullptr && !failures->items.empty();
      std::string text = std::format(
        "{} the [replay parity run]({})", failed ? "**Built despite new failures in**" : "Passed", release.runPage
      );
      if (release.report) {
        const online::JsonNode& counts = Part(*release.report, "counts", "report.json");
        if (!counts.members.empty()) {
          std::string shown;
          for (const char* const verdict :
               {"pass", "desync", "crash", "expected-desync", "expected-crash", "not-run"}) {
            if (counts.Number(verdict) != 0) {
              const std::string words = std::regex_replace(verdict, std::regex("^expected-"), "expected ");
              shown += std::format("{}{} {}", shown.empty() ? "" : ", ", counts.String(verdict), words);
            }
          }
          text += " on Linux x64: " + shown;
          if (failed) {
            text += ". New failures: " + TextOf(*failures);
          }
          text += std::format(
            ". What is expected is [listed with why]({}/tree/{}/tools/parity-data/expected), one file per game version",
            kProject,
            release.commit
          );
        }
      }
      return text + ".";
    }

    /**
     * Where each change and each commit is: the page itself lists no commits.
     */
    std::string Links(
      const Release& release
    )
    {
      // GitHub's comparison shows 250 commits at most; the list up to the tag goes on, the newest first.
      const bool compared = release.commits.size() <= 250;
      const std::string commits = std::format(
        "[All commits since {} ({})]({}/{})",
        release.previous,
        release.commits.size(),
        kProject,
        compared ? std::format("compare/{}...{}", release.previous, release.tag) : "commits/" + release.tag
      );
      if (!release.isRelease) { // only a release has a page in the changelog
        return commits;
      }
      return std::format(
        "[Each change with its commit]({}/blob/master/docs/changelog/{}.md) · {}", kProject, release.tag, commits
      );
    }

    std::string TestedVersions(
      const online::JsonNode& list
    )
    {
      constexpr std::string_view kFile = "release.json";
      const online::JsonNode& versions = Part(list, "faf_game_versions", kFile);
      const std::string tested = TextOf(Part(versions, "tested", kFile));
      return (tested.empty()
                ? "No parity run tested this build on a FAF game version. "
                : std::format("**Tested on FAF game version {}** (the replay parity run above). ", tested)) +
        std::format(
               "This build's replay checks cover game versions {}, and it carries the engine patches of {} to {}.",
               TextOf(Part(versions, "replay_checked", kFile)),
               Part(versions, "oldest", kFile).text,
               Part(versions, "latest", kFile).text
        );
    }

    Words InstallLines(
      const Release& release
    )
    {
      const std::string& tag = release.tag;
      Words lines{
        "## Install",
        "",
        "**The easy way:** download `scfa-re-setup.exe` (Windows) or `scfa-re-setup-linux` (Linux, `chmod +x` it "
        "first) "
        "and run it. It checks that FAF's client and Forged Alliance are installed and that the game isn't running, "
        "downloads this release's package for your system, checks it against the SHA-256 below, installs it and adds a "
        "shortcut. `--check` only runs the checks; `--help` lists the rest. It updates an earlier install the same "
        "way, "
        "and `--uninstall` removes it.",
        "",
        "By hand:",
        "",
        std::format(
          "- **x64:** extract `scfa-engine-{}-x64.zip` into the folder you run the x64 engine from. `INSTALL.txt` "
          "inside "
          "lists the steps.",
          tag
        ),
        std::format("- **x86:** extract `scfa-engine-{}-x86.zip` into FAF's `bin` folder.", tag),
        std::format(
          "- **Linux x64 (native, Vulkan; Ubuntu 22.04, Debian 12, Mint 21, RHEL 9 and newer):** extract "
          "`scfa-engine-{}-linux-x64.tar.gz` into a folder of its own and start `./scfa-launch`, which finds Forged "
          "Alliance and FAF's game data. `INSTALL.txt` inside lists the steps; it plays with the rebuilt engine on "
          "Windows or Linux, not with the original exe.",
          tag
        ),
      };
      // It is there only when the key that signs it is set.
      if (const std::string app = std::format("scfa-engine-{}-android-arm64.apk", tag); release.digests.contains(app)) {
        lines.push_back(
          std::format(
            "- **Android (arm64, Android 13 or newer):** install `{}` on the phone. Its first start asks for Forged "
            "Alliance's folder, which it copies onto the phone, and downloads FAF's game files (about 700 MB). A later "
            "release's APK installs over it. FAF's lobby can't be joined from a phone yet.",
            app
          )
        );
      }
      Add(lines, MacLines(tag, release.digests, release.notarized));
      for (const auto& [name, processors] : ForNewerProcessors(tag, release.digests)) {
        lines.push_back(
          std::format(
            "- **For newer processors only ({}):** `{}` is the same game with instructions that older processors do "
            "not "
            "have. It does not start on those.",
            processors,
            name
          )
        );
      }
      Add(
        lines,
        {"- `main_x64.exe` and `main.exe` are the same exes on their own, for updating an install that already has the "
         "rest of the zip.",
         "- The `.pdb` files are optional, but crash reports are much more useful with them. Crash reports are written "
         "next to the exe as `scfa_crash_<date>.txt`; please attach them with your log.",
         "",
         "SHA-256:",
         "",
         "```",
         release.digests,
         "```",
         ""}
      );
      return lines;
    }
  } // namespace

  Changes ChangesOf(
    const std::string& version,
    const std::string& previous,
    const std::vector<Commit>& commits
  )
  {
    Changes changes{version, previous, {}};
    for (const Heading& heading : Headings()) {
      changes.areas.push_back({std::string(heading.title), "", {}});
    }
    changes.areas.push_back({std::string(kLuaApi), "", {}});
    changes.areas.push_back({std::string(kOther), "", {}});
    std::set<std::string> seen;
    for (const Commit& commit : commits) {
      const Words lines = Lines(Stripped(commit.message));
      if (lines.empty()) {
        continue;
      }
      const std::string kind = SubjectOf(lines.front()).type;
      const std::string own = kind == "feat" ? "new" : kind == "fix" ? "fixed" : kind == "perf" ? "faster" : "changed";
      const std::string_view heading = HeadingFor(lines.front());
      for (const std::string& line : lines) {
        const std::string api = NoteIn(line, "Api-Note:");
        const std::string note = api.empty() ? NoteIn(line, "Player-Note:") : api;
        if (!Tells(note) || !seen.insert(note).second) {
          continue;
        }
        auto [type, text] = TypeAndText(note);
        std::ranges::find(changes.areas, api.empty() ? heading : kLuaApi, &Area::name)
          ->entries.push_back({type.empty() ? own : std::move(type), std::move(text)});
      }
    }
    std::erase_if(changes.areas, [](const Area& area) {
      return area.entries.empty();
    });
    return changes;
  }

  Changes ChangesIn(
    const online::JsonNode& data
  )
  {
    Changes changes{data.String("version"), data.String("previous"), {}};
    const std::string file = std::format("docs/changelog/data/{}.json", changes.version);
    for (const online::JsonNode& own : Part(data, "areas", file).items) {
      Area area{own.String("name"), own.String("intro"), {}};
      if (const online::JsonNode* const entries = own.Get("entries")) {
        for (const online::JsonNode& entry : entries->items) {
          area.entries.push_back({entry.String("type"), entry.String("text")});
          if (PlaceOf(area.entries.back()) == kBadges.size() && area.entries.back().type != kRemark) {
            throw Failure(std::format("{}: '{}' in {} is no type", file, area.entries.back().type, area.name));
          }
          if (Stripped(area.entries.back().text).empty()) {
            throw Failure(std::format("{}: an entry without text in {}", file, area.name));
          }
        }
      }
      changes.areas.push_back(std::move(area));
    }
    return changes;
  }

  std::string WhatChanged(
    const Changes& changes,
    std::size_t most
  )
  {
    Words lines{"## What changed" + (changes.previous.empty() ? "" : " since " + changes.previous), ""};
    for (const Area& area : changes.areas) {
      Add(lines, {"### " + area.name, ""});
      if (!area.intro.empty()) {
        Add(lines, {area.intro, ""});
      }
      std::vector<Entry> entries = area.entries;
      std::ranges::stable_sort(entries, {}, PlaceOf);
      for (const Entry& entry : entries) {
        // Markdown and no HTML: the launchers that are installed would show a tag of that as it is.
        const std::size_t place = PlaceOf(entry);
        lines.push_back(
          place == kBadges.size() ? "- " + entry.text
                                  : std::format(
                                      "- ![{0}](https://img.shields.io/badge/{0}-{1}) {2}",
                                      kBadges[place].label,
                                      kBadges[place].colour,
                                      entry.text
                                    )
        );
      }
      lines.emplace_back();
    }
    if (changes.areas.empty()) {
      Add(lines, {"No player-facing changes.", ""});
    }
    if (std::string text = Joined(lines); Letters(text) <= most) {
      return text;
    }
    std::size_t letters = 0;
    const auto cut = std::ranges::find_if(lines, [&](const std::string& line) {
      letters += Letters(line) + 1;
      return letters > most;
    });
    const auto left = std::count_if(cut, lines.end(), [](const std::string& line) {
      return line.starts_with("- ");
    });
    lines.erase(cut, lines.end());
    Add(
      lines,
      {"",
       std::format("{} more in [the changelog]({}/blob/master/docs/changelog/{}.md).", left, kProject, changes.version),
       ""}
    );
    return Joined(lines);
  }

  std::vector<std::pair<std::string, std::string>> ForNewerProcessors(
    const std::string& tag,
    const std::string& digests
  )
  {
    const std::string own = std::regex_replace(tag, std::regex("[.]"), "[.]");
    const std::regex form(
      "\\bscfa-engine-" + own + R"((?:-linux|-android|-macos)?-(?:x64|x86|arm64)-(\S+?)\.(?:zip|tar\.gz|apk)$)"
    );
    std::vector<std::pair<std::string, std::string>> found;
    for (const std::string& line : Lines(digests)) {
      if (std::smatch match; std::regex_search(line, match, form)) {
        found.emplace_back(match[0], match[1]);
      }
    }
    return found;
  }

  Words MacLines(
    const std::string& tag,
    const std::string& digests,
    bool notarized
  )
  {
    const std::string app = std::format("scfa-engine-{}-macos-arm64.zip", tag);
    if (!digests.contains(app)) { // its job failed, and the release went out without it
      return {"- **macOS:** this release has no Mac app, as its build failed. The one of an earlier release stays."};
    }
    Words lines{std::format(
      "- **macOS 14 or newer (every Mac with an Apple processor):** open `{}` in Finder, which unpacks it, and move "
      "**Forged Alliance (scfa-re)** into Applications. Its first start asks for Forged Alliance's folder and "
      "downloads "
      "FAF's game files. [The guide]({}/blob/{}/docs/playing/MACOS.md) has each step.",
      app,
      kProject,
      tag
    )};
    if (!notarized) {
      lines.emplace_back(
        "  Apple has not checked this app, so macOS does not open it at once. Try to open it, then go to **System "
        "Settings > Privacy & Security**, scroll down and click **Open Anyway**. Apple explains this and its risks: "
        "[Safely open apps on your Mac](https://support.apple.com/en-us/102445)."
      );
    }
    return lines;
  }

  Words PlayerNotes(
    const std::vector<Commit>& commits
  )
  {
    Words notes;
    for (const Commit& commit : commits) {
      // Anywhere in the message: a squash merge puts those of several commits one after another.
      for (const std::string& line : Lines(commit.message)) {
        if (const std::string note = NoteIn(line, "Player-Note:"); Tells(note)) {
          notes.push_back("- " + TypeAndText(note).second);
        }
      }
    }
    return notes;
  }

  std::string PlayerPage(
    const std::string& tag,
    const std::string& previous,
    const Words& notes
  )
  {
    Words lines{"## scfa-re " + tag, ""};
    Add(lines, notes.empty() ? Words{std::format("No player-facing changes since {}.", previous)} : notes);
    lines.emplace_back();
    return Joined(lines);
  }

  std::string ReleasePage(
    const Release& release
  )
  {
    const std::string from = std::format("[`{}`]({}/commit/{})", release.commit.substr(0, 7), kProject, release.commit);
    Words lines{
      release.isRelease
        ? std::format("Release {}, built from master at {}.", release.tag, from)
        : std::format("A nightly build of master at {}. It has had no testing beyond the checks below.", from),
      "",
      Stripped(release.changed),
      "",
      Links(release),
      "",
      "## Checks",
      "",
      ReplayChecks(release),
      "",
    };
    if (release.list) {
      Add(lines, {TestedVersions(*release.list), ""});
    }
    if (!release.note.empty()) {
      Add(lines, {release.note, ""});
    }
    Add(lines, InstallLines(release));
    return Joined(lines);
  }
} // namespace scfa::release::notes
