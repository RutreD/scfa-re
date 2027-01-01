// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "ServerGame.h"

#include "Commands.h"
#include "Course.h"
#include "Faf.h"
#include "Options.h"
#include "Recording.h"
#include "Shard.h"

#include "platform/Process.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <ranges>
#include <thread>
#include <utility>

namespace scfa::replays
{
  namespace
  {
    using platform::process::Child;
    using Watch = std::chrono::steady_clock;

    constexpr auto kLook = std::chrono::milliseconds(500);
    constexpr auto kConnect = std::chrono::seconds(15);
    constexpr auto kLastEvents = std::chrono::seconds(2);

    std::unique_ptr<Child> Started(
      const std::string& program,
      const Words& words,
      const fs::path& folder,
      const fs::path& output
    )
    {
      auto child = Child::Spawn(program, words, TextOf(folder), TextOf(output));
      if (!child) {
        throw Failure(std::format("{} did not start: {}", program, child.error()));
      }
      return std::move(*child);
    }

    /**
     * What was added to a file that another program writes.
     */
    class Growing
    {
    public:
      explicit Growing(
        fs::path path
      )
        : path_(std::move(path))
      {}

      std::string More()
      {
        std::ifstream file(path_, std::ios::binary);
        file.seekg(read_);
        std::string bytes{std::istreambuf_iterator<char>(file), {}};
        read_ += static_cast<std::streamoff>(bytes.size());
        return bytes;
      }

    private:
      fs::path path_;
      std::streamoff read_ = 0;
    };
  } // namespace

  // ---- A finished game ----

  Held HoldAgainst(
    std::string what,
    const BeatLines& server,
    const BeatLines& other,
    bool whole
  )
  {
    Held held;
    held.what = std::move(what);
    std::size_t missing = 0;
    std::optional<long long> firstMissing;
    for (const auto& [beat, value] : server) {
      const auto found = other.find(beat);
      if (found == other.end()) {
        ++missing;
        firstMissing = firstMissing.value_or(beat);
        continue;
      }
      ++held.common;
      if (found->second != value) {
        ++held.different;
        held.first = held.first.value_or(beat);
      }
    }
    if (held.common == 0) {
      held.failure = "no beat is in both";
    } else if (whole && missing != 0) {
      held.failure = std::format("{} of the server's beats are missing, from {} on", missing, *firstMissing);
    }
    return held;
  }

  BeatLines BeatsOfSyncLogs(
    fs::path folder
  )
  {
    const auto isLog = [](const std::string& name) {
      return name.starts_with("beat") && name.ends_with(".log");
    };
    Words names = NamesIn(folder);
    if (std::ranges::none_of(names, isLog)) {
      const auto newest = std::ranges::find_last_if(names, [&](const std::string& name) {
        return fs::is_directory(folder / PathOf(name));
      });
      if (!newest.empty()) {
        folder /= PathOf(newest.front());
        names = NamesIn(folder);
      }
    }
    BeatLines beats;
    for (const std::string& name : names | std::views::filter(isLog)) {
      const std::string log = Load(folder / PathOf(name));
      for (const std::string_view line : Lines(log)) {
        const auto found = Match(line, "beat %d final checksum: %x");
        if (found && (*found)[1] != std::string(32, '0')) {
          beats.insert_or_assign(WholeOf((*found)[0]), std::string((*found)[1]));
        }
      }
    }
    return beats;
  }

  void WriteVerification(
    const fs::path& result,
    const std::vector<Held>& held,
    long long period
  )
  {
    JsonNode comparisons = online::JsonArray({});
    for (const Held& one : held) {
      comparisons.items.push_back(Object({
        {"what", online::JsonString(one.what)},
        {"pass", online::JsonBool(one.Same())},
        {"common_beats", Whole(static_cast<long long>(one.common))},
        {"differ", Whole(static_cast<long long>(one.different))},
        {"first_difference", one.first ? Whole(*one.first) : JsonNode{}},
        {"error", TextOrNull(one.failure.empty() ? std::nullopt : std::optional(one.failure))},
      }));
    }
    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    JsonNode game = LoadJson(result);
    Set(
      game,
      "verification",
      Object({
        {"verdict", online::JsonString(std::ranges::all_of(held, &Held::Same) ? "pass" : "fail")},
        {"checksum_period", Whole(period)},
        {"checked_at", online::JsonString(std::format("{:%FT%TZ}", now))},
        {"comparisons", std::move(comparisons)},
      })
    );
    fs::path next = result;
    next += ".tmp";
    Save(next, Written(game) + "\n");
    Replace(next, result);
  }

  namespace
  {
    void Tell(
      const Held& held
    )
    {
      std::string text = std::format(
        "{}: {}, {} beats in both, {} differ",
        held.what,
        held.Same() ? "the same" : "FAILED",
        held.common,
        held.different
      );
      if (held.first) {
        text += std::format(", the first is {}", *held.first);
      }
      Say(held.failure.empty() ? text : text + "; " + held.failure);
    }

    constexpr std::string_view kAboutGame =
      R"(Plays the recording of a server's game again, with other builds of headless or with the original game, and compares
each beat with what the server computed.

The server has to write its beats down: server ... --out <folder> --checksum-period 1 --digests <folder>/digests.txt
--state-digests <folder>/state-digests.txt. The first file has the checksums of the simulation, the second a digest of
all that it published. What came of it is added to the result.json of that folder, as "verification".

The original game has no headless. Let it play the recording in its window with /synclog <folder>. It computes a checksum
every 50 beats, so the server needs --checksum-period 50. It keeps the logs of its latest beats alone, and deletes them
when it ends well: copy them out while it plays, and end its process.)";

    constexpr auto kWord = Option::Takes::Word;
    constexpr std::array kGameOptions = {
      Option{"--folder", kWord, true, "the server's --out"},
      Option{"--headless", Option::Takes::Words, false, "one or more builds of headless"},
      Option{"--init", kWord, false, "the init file for them"},
      Option{"--synclog", kWord, false, "the logs of the original game"},
      Option{"--period", kWord, false, "the server's --checksum-period; 1"},
      Option{"--minutes", kWord, false, "how long one game may take; 60"},
      Option{"--engine-args", kWord, false, "more switches for headless (docs/reference/SWITCHES.md)"},
    };
  } // namespace

  int ServerGameCommand(
    const Words& words
  )
  {
    const Options options("server-game", kAboutGame, kGameOptions, words);
    if (options.Has("--headless") == options.Has("--synclog") || options.Has("--headless") != options.Has("--init")) {
      options.Refuse("give --headless and --init, or --synclog");
    }
    const fs::path folder = fs::absolute(PathOf(options.Get("--folder")));
    const long long period = options.Whole("--period", 1);
    const long long minutes = options.Whole("--minutes", 60);
    const auto beatsIn = [&](const fs::path& file) {
      const std::string text = LoadIfThere(file).value_or("");
      return BeatsIn(text);
    };
    const BeatLines sums = beatsIn(folder / "digests.txt");
    const BeatLines states = beatsIn(folder / "state-digests.txt");
    if (sums.empty()) {
      throw Failure(TextOf(folder / "digests.txt") + " has no beat: did the server run with --digests?");
    }
    std::vector<Held> held;
    if (options.Has("--synclog")) {
      held.push_back(HoldAgainst(
        "checksums of the original game", sums, BeatsOfSyncLogs(fs::absolute(PathOf(options.Get("--synclog")))), true
      ));
    }
    long long number = 0;
    for (const std::string& build : options.All("--headless")) {
      const fs::path recording = folder / "game.scfareplay";
      const fs::path program = fs::absolute(PathOf(build));
      const std::string name = std::format("{}-{}", ++number, TextOf(program.stem()));
      const fs::path work = folder / "again" / PathOf(name);
      RemoveTree(work);
      fs::create_directories(work);
      Words asked = {
        "--label",
        name,
        "--replay",
        TextOf(recording),
        "/init",
        TextOf(fs::absolute(PathOf(options.Get("--init")))),
        "/nobugreport",
        "/nosound",
        "/log",
        TextOf(work / "engine.log"),
        "--timeout",
        std::to_string(minutes),
        "--checksum-period",
        std::to_string(period),
        "--digests",
        TextOf(work / "digests.txt"),
        "--state-digests",
        TextOf(work / "state-digests.txt")
      };
      asked.append_range(ShellWords(options.Get("--engine-args")));
      Say(std::format("{} plays the game again", name));
      const auto child = Started(TextOf(program), asked, work, work / "headless.out");
      const auto began = Watch::now();
      while (child->Running() && Watch::now() - began < std::chrono::minutes(minutes + 1)) {
        std::this_thread::sleep_for(kLook);
      }
      child->Stop(std::chrono::milliseconds(0));
      Course course([] {
        return Checksums{};
      });
      const std::string said = LoadIfThere(work / "headless.out").value_or("");
      for (const std::string_view line : Lines(said)) {
        course.Read(line);
      }
      // A game that stops early agrees on the beats that it has.
      std::string failure;
      if (course.Crashed()) {
        failure = std::format("headless ended with {} at beat {}", child->ExitCode(), course.beat);
      } else if (course.WholeGame(BeatsOf(StreamOf(Load(recording)))) != "pass") {
        failure = course.notes.back();
      }
      const auto hold = [&](const char* what, const BeatLines& server, const char* file) {
        held.push_back(HoldAgainst(name + ", " + what, server, beatsIn(work / file)));
        if (!failure.empty()) {
          held.back().failure = failure;
        }
      };
      hold("checksums", sums, "digests.txt");
      if (!states.empty()) {
        hold("published state", states, "state-digests.txt");
      }
    }
    std::ranges::for_each(held, Tell);
    if (const fs::path result = folder / "result.json"; fs::exists(result)) {
      WriteVerification(result, held, period);
    }
    return std::ranges::all_of(held, &Held::Same) ? 0 : 1;
  }

  // ---- A game that still runs ----

  void ServerEvents::Read(
    std::string_view piece
  )
  {
    rest_ += piece;
    const std::size_t end = rest_.rfind('\n') + 1; // 0 without a whole line
    for (const std::string_view line : Lines(std::string_view(rest_).substr(0, end))) {
      if (line.starts_with("event:")) {
        name_ = Strip(line.substr(6));
      } else if (line.starts_with("data:") && name_ == "checksum") {
        const auto event = online::ParseJson(std::string(line.substr(5)));
        if (!event) {
          throw Failure("the server's events can't be read: " + event.error());
        }
        checksums.insert_or_assign(WholeIn(*event, "beat"), event->String("md5"));
      } else if (line.starts_with("data:") && name_ == "game_ended") {
        ended = true;
      } else if (line.empty()) {
        name_.clear();
      }
    }
    rest_.erase(0, end);
  }

  std::vector<LiveComparison::Word> LiveComparison::Look(
    const BeatLines& server,
    const BeatLines& own
  )
  {
    std::vector<Word> words;
    for (auto beat = own.upper_bound(last_); beat != own.end(); ++beat) {
      const auto sent = server.find(beat->first);
      if (sent == server.end()) {
        continue;
      }
      last_ = beat->first;
      ++compared_;
      if (sent->second != beat->second) {
        if (!mismatch_) {
          mismatch_ = last_;
          words.push_back({"mismatch", last_, std::format("server {}, here {}", sent->second, beat->second)});
        }
      } else if (++since_ >= every_ && !mismatch_) {
        since_ = 0;
        words.push_back({"ok", last_, std::format("{} checksums equal", compared_)});
      }
    }
    return words;
  }

  std::optional<LiveComparison::Word> LiveComparison::End(
    int exitCode
  ) const
  {
    if (mismatch_) {
      return std::nullopt;
    }
    if (exitCode != 0 || compared_ == 0) {
      return Word{"stopped", last_, std::format("headless ended with {}, {} checksums compared", exitCode, compared_)};
    }
    return Word{"ok", last_, std::format("{} checksums equal, the whole game", compared_)};
  }

  namespace
  {
    constexpr std::string_view kAboutWatch =
      R"(Plays a server's game while it runs, on another computer, and compares the checksums as they come. So a simulation that
computes something else on the server is found during the game.

The server needs --checksum-events, --observe, --rest, and a token of a referee in the MatchReferees of its match file:
a referee sees the game without delay. headless is started as that referee. The server is told ok now and then, mismatch
at the first difference, which is the alert of its administrator, and stopped when headless ends early.

Ends with 0 without a difference, with 1 after one, and with 2 when nothing was compared or headless stopped.)";

    constexpr std::array kWatchOptions = {
      Option{
        "--api",
        kWord,
        true,
        "http://<server>:<port of --rest>, or a lobby of server-host: .../api/v1/lobbies/<id>"
      },
      Option{"--token-file", kWord, true, "the file with the administrator's token for it"},
      Option{"--watch", kWord, true, "gpgnet://<server>:<port of --observe>/<the referee's token>"},
      Option{"--headless", kWord, true, "the program that plays"},
      Option{"--init", kWord, true, "its init file"},
      Option{"--work", kWord, true, "a folder for what it writes"},
      Option{"--name", kWord, false, "how the server calls this one in its log and events; shadow"},
      Option{"--every", kWord, false, "tells the server ok after so many equal checksums; 20"},
      Option{"--engine-args", kWord, false, "more switches for headless (docs/reference/SWITCHES.md)"},
    };
  } // namespace

  int ServerWatchCommand(
    const Words& words
  )
  {
    const Options options("server-watch", kAboutWatch, kWatchOptions, words);
    std::string api = options.Get("--api");
    while (api.ends_with('/')) {
      api.pop_back();
    }
    std::string game = options.Get("--watch");
    if (constexpr std::string_view kReplay = "/replay "; game.starts_with(kReplay)) {
      game.erase(0, kReplay.size()); // as the server prints it
    }
    const std::string name = options.Get("--name", "shadow");
    const fs::path work = fs::absolute(PathOf(options.Get("--work")));
    const fs::path own = work / "digests.txt";
    const fs::path stream = work / "events.txt";
    fs::create_directories(work);
    fs::remove(own);
    fs::remove(stream);

    // In a file, as other users of a computer can read the words of a program.
    TemporaryFolder secrets("server-watch");
    const fs::path headers = secrets / "headers.txt";
    SaveSecret(
      headers,
      std::format(
        "Authorization: Bearer {}\nContent-Type: application/json\n", Strip(Load(PathOf(options.Get("--token-file"))))
      )
    );
    const auto events = Started(
      ProgramNamed("curl"),
      {"--silent",
       "--show-error",
       "--fail",
       "--no-buffer",
       "--header",
       "@" + TextOf(headers),
       "--output",
       TextOf(stream),
       api + "/api/v1/events"},
      work,
      work / "curl.log"
    );
    const auto asked = Watch::now();
    while (!fs::exists(stream) && events->Running() && Watch::now() - asked < kConnect) {
      std::this_thread::sleep_for(kLook);
    }
    if (!fs::exists(stream)) {
      throw Failure("the server's events don't come: " + LoadIfThere(work / "curl.log").value_or(""));
    }

    Words played = {
      "--label",
      name,
      "--replay",
      game,
      "--digests",
      TextOf(own),
      "/init",
      TextOf(fs::absolute(PathOf(options.Get("--init")))),
      "/nobugreport",
      "/nosound"
    };
    played.append_range(ShellWords(options.Get("--engine-args")));
    const auto headless =
      Started(TextOf(fs::absolute(PathOf(options.Get("--headless")))), played, work, work / "headless.out");

    Growing news(stream);
    Growing beats(own);
    ServerEvents server;
    std::string text; // of our own beats
    LiveComparison comparison(static_cast<std::size_t>(std::max(1LL, options.Whole("--every", 20))));
    const auto tell = [&](const LiveComparison::Word& word) {
      Say(std::format("{} at beat {}: {}", word.verdict, word.beat, word.reason));
      if (server.ended || !events->Running()) {
        return; // nobody is there to hear it
      }
      const JsonNode body = Object({
        {"name", online::JsonString(name)},
        {"results", online::JsonString(word.verdict)},
        {"count", Whole(word.beat)},
        {"reason", online::JsonString(word.reason)},
      });
      std::string why;
      const int status = AskCurl(
        api + "/api/v1/ops/verifier",
        {"--max-time", "10", "--header", "@" + TextOf(headers), "--data-raw", Written(body)},
        work / "answer.json",
        why
      );
      if (status != 200) {
        Say(std::format("the server didn't take it: {} {}", status, why));
      }
    };
    const auto look = [&] {
      server.Read(news.More());
      text += beats.More();
      const std::size_t end = text.rfind('\n') + 1;
      std::ranges::for_each(comparison.Look(server.checksums, BeatsIn(std::string_view(text).substr(0, end))), tell);
    };
    while (headless->Running()) {
      std::this_thread::sleep_for(kLook);
      look();
    }
    std::this_thread::sleep_for(kLastEvents);
    look();
    if (const auto last = comparison.End(headless->ExitCode())) {
      tell(*last);
    }
    events->Stop(std::chrono::milliseconds(0));
    if (comparison.Differs()) {
      return 1;
    }
    return headless->ExitCode() != 0 || comparison.Compared() == 0 ? 2 : 0;
  }
} // namespace scfa::replays
