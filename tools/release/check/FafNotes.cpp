// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "FafNotes.h"

#include "JsonText.h"

#include <algorithm>
#include <array>
#include <functional>
#include <set>

namespace scfa::release::notes
{
  namespace
  {
    constexpr auto kCategories = std::to_array<std::string_view>(
      {"Bug Fixes", "Balance", "Features", "Graphics", "AI", "Performance", "Other Changes"}
    );

    constexpr auto kOtherScopes = std::to_array<std::string_view>(
      {"launcher",
       "lobby",
       "skirmish",
       "online",
       "client",
       "matchmaker",
       "server",
       "android",
       "linux",
       "macos",
       "posix",
       "platform",
       "update",
       "updates",
       "setup",
       "installer",
       "discord"}
    );
    constexpr auto kOtherWords = std::to_array<std::string_view>(
      {"launcher",     "our server",    "our servers",    "our own server",   "our own servers",   "server game",
       "server games", "game server",   "game servers",   "server-hosted",    "client-server",     "android",
       "linux",        "macos",         "discord",        "automatic update", "automatic updates", "phone",
       "phones",       "touch control", "touch controls", "co-op page",       "new lobby",         "lobby room",
       "faf room",     "skirmish"}
    );
    constexpr std::string_view kOurLuaFixes = "data/fa-lua/"; // scfa-lua.nx2; FAF's own Lua has the fixes themselves

    constexpr std::string_view kSummary = "Summary";
    constexpr std::string_view kDetails = "All changes";

    std::string ListOf(
      std::span<const std::string_view> names
    )
    {
      std::string list;
      for (const std::string_view name : names) {
        list += (list.empty() ? "" : ", ") + std::string(name);
      }
      return list;
    }

    void AddSection(
      Words& lines,
      std::string_view mark,
      const FafSection& section
    )
    {
      lines.push_back(std::format("{} {}", mark, section.title));
      lines.emplace_back();
      for (const std::string& note : section.notes) {
        lines.push_back("- " + note);
      }
      lines.emplace_back();
    }

    /**
     * The notes of each of <titles> that has some, by what <title_of> says of a note's commit.
     */
    void AddSections(
      Words& lines,
      const Words& titles,
      const std::vector<FafNote>& notes,
      const std::function<std::string_view(const std::string&)>& title_of
    )
    {
      for (const std::string& title : titles) {
        FafSection section{title, {}};
        for (const FafNote& note : notes) {
          if (title_of(note.subject) == title) {
            section.notes.push_back(note.text);
          }
        }
        if (!section.notes.empty()) {
          AddSection(lines, "##", section);
        }
      }
    }

    /**
     * <text> without its comments, `<!-- ... -->`.
     */
    std::string WithoutComments(
      std::string text
    )
    {
      constexpr std::string_view kEnd = "-->";
      for (std::size_t begin = 0; (begin = text.find("<!--", begin)) != std::string::npos;) {
        const std::size_t end = text.find(kEnd, begin + 4);
        if (end == std::string::npos) {
          break;
        }
        text.erase(begin, end + kEnd.size() - begin);
      }
      return text;
    }

    online::JsonNode JsonOf(
      const std::vector<FafSection>& sections,
      const std::string& title
    )
    {
      std::vector<online::JsonNode> all;
      for (const FafSection& section : sections) {
        std::vector<online::JsonNode> notes;
        for (const std::string& note : section.notes) {
          notes.push_back(online::JsonString(note));
        }
        all.push_back(
          online::JsonObject(
            {{title, online::JsonString(section.title)}, {"notes", online::JsonArray(std::move(notes))}}
          )
        );
      }
      return online::JsonArray(std::move(all));
    }
  } // namespace

  std::span<const std::string_view> FafCategories()
  {
    return kCategories;
  }

  std::string_view FafCategoryFor(
    const std::string& subject
  )
  {
    const Subject own = SubjectOf(subject);
    if (own.type == "perf") {
      return "Performance";
    }
    const std::span<const std::string_view> graphics =
      std::ranges::find(Headings(), "Graphics", &Heading::title)->scopes;
    if (std::ranges::find_first_of(own.scopes, graphics) != own.scopes.end()) {
      return "Graphics";
    }
    if (std::ranges::contains(own.scopes, "ai")) {
      return "AI";
    }
    return own.type == "fix" ? "Bug Fixes" : own.type == "feat" ? "Features" : "Other Changes";
  }

  std::vector<FafNote> NotesForFaf(
    const std::vector<Commit>& commits
  )
  {
    std::vector<FafNote> found;
    std::set<std::string> seen;
    for (const Commit& commit : commits) {
      const Words lines = Lines(Stripped(commit.message));
      if (lines.empty()) {
        continue;
      }
      const Words scopes = SubjectOf(lines.front()).scopes;
      const bool elsewhere = std::ranges::find_first_of(scopes, kOtherScopes) != scopes.end() ||
        (!commit.paths.empty() && std::ranges::all_of(commit.paths, [](const std::string& path) {
        return path.starts_with(kOurLuaFixes);
      }));
      for (const std::string& line : lines) {
        const std::string note = TypeAndText(NoteIn(line, "Player-Note:")).second;
        if (Tells(note) && seen.insert(note).second && !elsewhere && !HasWords(note, kOtherWords)) {
          found.push_back({lines.front(), note});
        }
      }
    }
    return found;
  }

  std::string FafDraft(
    const std::string& tag,
    const std::string& previous,
    const std::vector<FafNote>& notes
  )
  {
    Words lines{
      std::format(
        "<!-- Notes for FAF, {}. Cut the summary down to the few lines FAF's players should read, under FAF's "
        "categories "
        "({}); the list below can stay as drafted. tools/release/README.md -->",
        tag,
        ListOf(kCategories)
      ),
      "",
      std::format("# {}", kSummary),
      "",
    };
    AddSections(lines, Words(kCategories.begin(), kCategories.end()), notes, FafCategoryFor);
    lines.push_back(std::format("# {}{}", kDetails, previous.empty() ? "" : " since " + previous));
    lines.emplace_back();
    Words headings;
    for (const Heading& heading : Headings()) {
      headings.emplace_back(heading.title);
    }
    headings.emplace_back(kOther);
    AddSections(lines, headings, notes, HeadingFor);
    return Joined(lines);
  }

  FafFile ReadFafFile(
    std::string_view text
  )
  {
    FafFile file;
    std::vector<FafSection>* part = nullptr;
    bool open = false; // a section of <part> takes the next note
    std::size_t number = 0;
    for (const std::string& line : Lines(WithoutComments(WithPlainLines(text)))) {
      ++number;
      const auto refuse = [&](const std::string& why) {
        throw Failure(std::format("line {}: {}", number, why));
      };
      if (line.starts_with("# ")) {
        const std::string title = Stripped(line.substr(2));
        const std::string since = std::format("{} since ", kDetails);
        if (title == kSummary) {
          part = &file.summary;
        } else if (title.starts_with(kDetails)) {
          part = &file.details;
          const std::string rest = title.starts_with(since) ? title.substr(since.size()) : "";
          const bool one =
            std::ranges::none_of(std::string_view(rest), [](char letter) { // a tag, and nothing behind it
            return letter == ' ' || letter == '\t';
          });
          file.previous = one ? rest : "";
        } else {
          refuse(std::format("'{}' is neither '# {}' nor '# {} ...'", line, kSummary, kDetails));
        }
        open = false;
      } else if (line.starts_with("## ")) {
        if (part == nullptr) {
          refuse(std::format("'{}' comes before '# {}'", line, kSummary));
        }
        const std::string title = Stripped(line.substr(3));
        if (part == &file.summary && !std::ranges::contains(kCategories, title)) {
          refuse(std::format("'{}' is not one of FAF's categories ({})", title, ListOf(kCategories)));
        }
        part->push_back({title, {}});
        open = true;
      } else if (line.starts_with("- ")) {
        if (!open) {
          refuse("a note outside a section");
        }
        part->back().notes.push_back(Stripped(line.substr(2)));
      } else if (const std::string more = Stripped(line); !more.empty()) {
        if (!open || part->back().notes.empty()) {
          refuse(std::format("'{}' is not a heading or a '- ' note", line));
        }
        part->back().notes.back() += " " + more; // a note wrapped over lines
      }
    }
    for (std::vector<FafSection>* const sections : {&file.summary, &file.details}) {
      std::erase_if(*sections, [](const FafSection& section) {
        return section.notes.empty();
      });
    }
    return file;
  }

  std::size_t CountOf(
    const std::vector<FafSection>& sections
  )
  {
    std::size_t count = 0;
    for (const FafSection& section : sections) {
      count += section.notes.size();
    }
    return count;
  }

  std::string FafJson(
    const std::string& tag,
    const std::string& page,
    const FafFile& file
  )
  {
    const online::JsonNode list = online::JsonObject({
      {"schema", online::JsonDigits("1")},
      {"tag", online::JsonString(tag)},
      {"previous", file.previous.empty() ? online::JsonNode{} : online::JsonString(file.previous)},
      {"release_url", online::JsonString(page)},
      {"summary", JsonOf(file.summary, "category")},
      {"details", JsonOf(file.details, "heading")},
    });
    return Indented(list, 2, Order::AsGiven) + "\n";
  }

  std::string FafPage(
    const std::string& tag,
    const std::string& page,
    const FafFile& file
  )
  {
    Words lines{"## Engine " + tag, ""};
    if (file.summary.empty() && file.details.empty()) {
      lines.emplace_back("No changes for FAF's players.");
      lines.emplace_back();
      return Joined(lines);
    }
    for (const FafSection& section : file.summary) {
      AddSection(lines, "###", section);
    }
    if (!file.details.empty()) {
      lines.push_back(
        std::format(
          "<details><summary>{}{}</summary>", kDetails, file.previous.empty() ? "" : " since " + file.previous
        )
      );
      lines.emplace_back();
      for (const FafSection& section : file.details) {
        AddSection(lines, "####", section);
      }
      lines.emplace_back("</details>");
      lines.emplace_back();
    }
    lines.push_back("Release: " + page);
    lines.emplace_back();
    return Joined(lines);
  }
} // namespace scfa::release::notes
