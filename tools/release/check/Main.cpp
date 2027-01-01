// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * scfa_release_check: whether the files of a release are right, and the list and the notes that go with them. It reads
 * files that lie open: tools/release/Release.cmake builds it, unpacks the packages, asks Git for the commits, starts
 * it, and says what each word is for.
 */
#include "Bytes.h"
#include "EmbeddedData.h"
#include "FafNotes.h"
#include "GlibcVersions.h"
#include "Manifest.h"
#include "ParityGate.h"
#include "ProgramVersion.h"
#include "ReleaseNotes.h"
#include "online/Json.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <utility>

namespace
{
  namespace fs = std::filesystem;
  namespace release = scfa::release;
  namespace notes = scfa::release::notes;
  using release::Failure;
  using release::Words;

  constexpr int kRight = 0;
  constexpr int kWrong = 1;
  constexpr int kDoNotPublish = 3; ///< a verdict, where kWrong says that there is none

  /**
   * The words <name>=<value> of the command line; a name may come more than once.
   */
  class Options
  {
  public:
    Options(
      int count,
      char** words
    )
    {
      for (const std::string& word : std::vector<std::string>(words, words + count)) {
        const std::size_t at = word.find('=');
        if (at == std::string::npos) {
          throw Failure(std::format("'{}' is no <name>=<value>", word));
        }
        values_.emplace_back(word.substr(0, at), word.substr(at + 1));
      }
    }

    [[nodiscard]] Words All(
      std::string_view name
    ) const
    {
      Words found;
      for (const auto& [own, value] : values_) {
        if (own == name && !value.empty()) {
          found.push_back(value);
        }
      }
      return found;
    }

    [[nodiscard]] std::string GetOr(
      std::string_view name,
      const std::string& other
    ) const
    {
      const Words found = All(name);
      return found.empty() ? other : found.back();
    }

    [[nodiscard]] std::string Get(
      std::string_view name
    ) const
    {
      std::string value = GetOr(name, "");
      if (value.empty()) {
        throw Failure(std::format("it needs {}=<value>", name));
      }
      return value;
    }

  private:
    std::vector<std::pair<std::string, std::string>> values_;
  };

  std::string Load(
    const fs::path& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (!in.is_open() || in.bad()) {
      throw Failure(path.string() + " cannot be read");
    }
    return bytes;
  }

  void Save(
    const fs::path& path,
    std::string_view bytes
  )
  {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out) {
      throw Failure(path.string() + " cannot be written");
    }
  }

  release::data::Files FilesIn(
    const fs::path& folder
  )
  {
    release::data::Files files;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(folder)) {
      if (entry.is_regular_file()) {
        files[entry.path().lexically_relative(folder).generic_string()] = Load(entry.path());
      }
    }
    return files;
  }

  scfa::online::JsonNode LoadJson(
    const fs::path& path
  )
  {
    auto json = scfa::online::ParseJson(Load(path));
    if (!json) {
      throw Failure(path.string() + ": " + json.error());
    }
    return std::move(*json);
  }

  /**
   * Prints each line about <what> so that it is seen, at GitHub beside the job too.
   */
  int Refuse(
    const std::string& what,
    const Words& lines
  )
  {
    const char* const actions = std::getenv("GITHUB_ACTIONS");
    for (const std::string& line : lines) {
      std::cerr << (actions != nullptr ? "::error::" : "FAILED ") << what << ' ' << line << '\n';
    }
    return lines.empty() ? kRight : kWrong;
  }

  int Version(
    const Options& options
  )
  {
    const std::string tag = options.Get("tag");
    if (!release::version::IsTag(tag)) {
      throw Failure(std::format("'{}' is not a release tag", tag));
    }
    const std::string name = options.Get("name");
    const std::string bytes = Load(options.Get("program"));
    Words wrong = release::version::Problems(bytes, tag);
    if (name.ends_with(".exe")) {
      std::ranges::move(release::version::ResourceProblems(bytes, tag), std::back_inserter(wrong));
    }
    if (wrong.empty()) {
      std::cout << name << " reports " << tag << '\n';
    }
    return Refuse(name, wrong);
  }

  int Resource(
    const Options& options
  )
  {
    const std::string name = options.Get("name");
    const std::string bytes = Load(options.Get("program"));
    std::optional<std::string_view> found;
    try {
      found = release::data::Resource(bytes, release::data::kResource);
    } catch (const Failure& failure) {
      return Refuse(name, {failure.what()});
    }
    if (!found) {
      return Refuse(name, {std::format("has no {} resource", release::data::kResource)});
    }
    Save(options.Get("out"), *found);
    return kRight;
  }

  int Data(
    const Options& options
  )
  {
    const std::string name = options.Get("name");
    const release::data::Files own = FilesIn(options.Get("data"));
    if (own.empty()) {
      throw Failure(options.Get("data") + " holds no file");
    }
    const Words wrong = release::data::Problems(FilesIn(options.Get("carried")), own);
    if (wrong.empty()) {
      std::cout << name << " carries the engine's data\n";
    }
    return Refuse(name, wrong);
  }

  int Glibc(
    const Options& options
  )
  {
    const bool weaken = options.Get("how") == "weaken";
    int status = kRight;
    for (const std::string& path : options.All("file")) {
      std::string bytes = Load(path);
      const release::glibc::Answer answer = release::glibc::Look(bytes, options.Get("newest"), weaken);
      if (!answer.weakened.empty()) {
        Save(path, bytes);
        std::cout << path << ": weakened";
        for (std::size_t index = 0; index < answer.weakened.size(); ++index) {
          std::cout << (index == 0 ? " " : ", ") << answer.weakened[index];
        }
        std::cout << '\n';
      }
      std::cout << path
                << ": newest required (non-weak) glibc version: " << (answer.newest.empty() ? "none" : answer.newest)
                << '\n';
      status = std::max(status, Refuse(path, answer.refused));
    }
    return status;
  }

  int ParityGate(
    const Options& options
  )
  {
    const release::parity::Verdict verdict = release::parity::Decide(LoadJson(options.Get("report")));
    std::cout << verdict.line << '\n';
    return verdict.publish ? kRight : kDoNotPublish;
  }

  int Unproved(
    const Options& options
  )
  {
    Words lines;
    for (const std::string& name : release::manifest::Unproved(options.All("file"))) {
      lines.push_back(
        name +
        " is not published, as no three recorded games came out equal with it yet: play the core replays of "
        "docs/development/PR_REPLAY_CHECK.md with it, then name it in cmake/settings/released.cmake"
      );
    }
    return Refuse("unproved:", lines);
  }

  int Manifest(
    const Options& options
  )
  {
    const fs::path root = options.Get("root");
    const fs::path sums = options.Get("sums");
    release::manifest::Release list;
    list.tag = options.Get("tag");
    list.commit = options.Get("commit");
    list.mark = options.GetOr("mark", "");
    list.written = options.Get("written");
    list.run = options.GetOr("run", "");
    list.digests = release::manifest::DigestsIn(Load(sums));
    for (const auto& [name, digest] : list.digests) {
      const fs::path file = sums.parent_path() / name;
      if (fs::is_regular_file(file)) {
        list.sizes[name] = fs::file_size(file);
      }
    }
    constexpr std::string_view kEnd = ".tsv.gz"; // tools/parity-data/corpus/3841.tsv.gz
    for (const fs::directory_entry& entry : fs::directory_iterator(root / "tools/parity-data/corpus")) {
      const std::string name = entry.path().filename().string();
      const std::string version = name.substr(0, name.find_first_not_of("0123456789"));
      if (!version.empty() && name == version + std::string(kEnd)) {
        list.compared.push_back(std::stoi(version));
      }
    }
    std::ranges::sort(list.compared);
    release::manifest::ReadRange(Load(root / "src/moho/sim/FafGameVersionNumber.h"), list);
    if (const std::string report = options.GetOr("report", ""); !report.empty()) {
      list.report = LoadJson(report);
    }
    Save(options.Get("out"), release::manifest::Write(list));
    std::cout << release::manifest::Summary(list) << '\n';
    return kRight;
  }

  /**
   * A word that the job of the release sets, "" without; a note of a person may have any sign in it.
   */
  std::string Set(
    const char* name
  )
  {
    const char* const value = std::getenv(name);
    return value != nullptr ? value : "";
  }

  std::string LoadText(
    const fs::path& path
  )
  {
    return notes::WithPlainLines(Load(path));
  }

  int Notes(
    const Options& options
  )
  {
    const fs::path packages = options.Get("packages");
    notes::Release own;
    own.tag = options.Get("tag");
    own.commit = options.Get("commit");
    own.previous = Set("PREVIOUS");
    own.isRelease = Set("RELEASE") == "true";
    own.note = Set("NOTE");
    own.run = Set("PARITY_RUN");
    own.runPage = Set("PARITY_URL");
    own.notarized = Set("MACOS_NOTARIZED") == "true";
    own.digests = notes::Stripped(LoadText(packages / "SHA256SUMS.txt"));
    if (const std::string report = options.GetOr("report", ""); !own.run.empty() && !report.empty()) {
      own.report = LoadJson(report);
    }
    if (const fs::path list = packages / "release.json"; fs::is_regular_file(list)) {
      own.list = LoadJson(list);
    }
    own.commits = notes::ReadLog(Load(options.Get("log")));

    const Words players = notes::PlayerNotes(own.commits);
    Save(options.Get("players"), notes::PlayerPage(own.tag, own.previous, players));
    std::cout << players.size() << " player notes since " << own.previous << '\n';

    // What a person has read through goes first, docs/changelog/README.md; without it the commits speak.
    const fs::path read = fs::path(options.Get("root")) / "docs/changelog/data" / (own.tag + ".json");
    const notes::Changes changes = fs::is_regular_file(read)
      ? notes::ChangesIn(LoadJson(read))
      : notes::ChangesOf(own.tag, options.GetOr("since", ""), notes::ReadLog(Load(options.Get("changes"))));
    own.changed = notes::WhatChanged(changes, notes::kMostOfChanges);
    Save(options.Get("out"), notes::ReleasePage(own));
    std::cout << own.commits.size() << " commits since " << own.previous << '\n';
    return kRight;
  }

  int FafDraft(
    const Options& options
  )
  {
    const std::string tag = options.Get("tag");
    const std::string previous = options.GetOr("previous", "");
    const std::vector<notes::FafNote> own = notes::NotesForFaf(notes::ReadLog(Load(options.Get("log"))));
    const std::string text = notes::FafDraft(tag, previous, own);
    const std::string out = options.GetOr("out", "");
    if (out.empty()) {
      std::cout << text;
      return kRight;
    }
    Save(out, text);
    std::cout << out << ": " << own.size() << " notes for FAF since " << (previous.empty() ? "the start" : previous)
              << "; cut the summary down, then commit it before starting the release\n";
    return kRight;
  }

  int FafNotes(
    const Options& options
  )
  {
    const std::string tag = options.Get("tag");
    const std::string source = options.Get("in");
    const std::string out = options.Get("out");
    notes::FafFile file;
    try {
      file = notes::ReadFafFile(Load(source));
    } catch (const Failure& failure) {
      throw Failure(source + ": " + failure.what());
    }
    const std::string page = options.GetOr("page", "https://github.com/Draiget/scfa-re/releases/tag/" + tag);
    Save(out, notes::FafJson(tag, page, file));
    if (const std::string markdown = options.GetOr("markdown", ""); !markdown.empty()) {
      Save(markdown, notes::FafPage(tag, page, file));
    }
    std::cout << out << ": " << notes::CountOf(file.summary) << " summary and " << notes::CountOf(file.details)
              << " listed notes for FAF\n";
    return kRight;
  }
} // namespace

int main(
  int count,
  char** words
)
{
  const std::string check = count > 1 ? words[1] : "";
  constexpr std::pair<std::string_view, int (*)(const Options&)> kChecks[] = {
    {"version", Version},
    {"resource", Resource},
    {"data", Data},
    {"glibc", Glibc},
    {"parity-gate", ParityGate},
    {"unproved", Unproved},
    {"manifest", Manifest},
    {"notes", Notes},
    {"faf-draft", FafDraft},
    {"faf-notes", FafNotes},
  };
  try {
    const Options options(std::max(count - 2, 0), words + std::min(count, 2));
    for (const auto& [name, run] : kChecks) {
      if (name == check) {
        return run(options);
      }
    }
    throw Failure("there is no such check");
  } catch (const std::exception& error) {
    return Refuse(check + ":", {error.what()});
  }
}
