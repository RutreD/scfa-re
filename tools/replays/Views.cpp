// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Views.h"

#include "Commands.h"
#include "Course.h"
#include "Options.h"
#include "Shard.h"

#include "platform/Process.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <iterator>
#include <list>
#include <memory>
#include <optional>
#include <ranges>
#include <thread>
#include <tuple>
#include <utility>

namespace scfa::replays
{
  namespace
  {
    constexpr long long kNobody = -1; // headless's --focus for one who only watches
    constexpr auto kLook = std::chrono::milliseconds(200);
    constexpr auto kProgress = std::chrono::seconds(30);
    constexpr std::size_t kMostRecords = 40;

    // What a game writes into its folder.
    constexpr const char* kSaid = "headless.out";
    constexpr const char* kChecksums = "checksums.txt";
    constexpr const char* kAnswers = "answers.txt";
    constexpr const char* kPackets = "packets.txt";
    constexpr const char* kRecords = "records.txt";

    /**
     * The parts of a packet in the order in which --view-packets has their sizes, and behind these their digests.
     */
    constexpr std::array kParts =
      {"creates", "unit creates", "entity updates", "unit updates", "deletes", "erases", "armies"};
    constexpr std::size_t kSized = 6; // the last one has a digest alone

    /**
     * The parts in --view-packets-entries.
     */
    constexpr std::array kLetters = {
      std::pair{"c", "create"},
      std::pair{"u", "unit create"},
      std::pair{"e", "entity update"},
      std::pair{"n", "unit update"},
      std::pair{"d", "delete"},
      std::pair{"x", "erase"}
    };

    /**
     * Takes the first word off <text>.
     */
    std::string_view Take(
      std::string_view& text
    )
    {
      const std::size_t end = std::min(text.find(' '), text.size());
      const std::string_view word = text.substr(0, end);
      text.remove_prefix(std::min(end + 1, text.size()));
      return word;
    }

    /**
     * "beat 7", or "31 beats from 7 on".
     */
    std::string Named(
      const std::vector<long long>& beats
    )
    {
      return beats.size() == 1 ? std::format("beat {}", beats[0])
                               : std::format("{} beats from {} on", beats.size(), beats[0]);
    }

    std::string TextIn(
      const fs::path& file
    )
    {
      return LoadIfThere(file).value_or("");
    }
  } // namespace

  // ---- What the games wrote ----

  BeatLines BeatsIn(
    std::string_view text
  )
  {
    BeatLines beats;
    for (std::string_view line : Lines(text)) {
      if (!line.empty()) {
        const long long beat = WholeOf(Take(line));
        beats.insert_or_assign(beat, std::string(line));
      }
    }
    return beats;
  }

  BeatLines BeatsOfArmy(
    std::string_view text,
    long long army
  )
  {
    BeatLines beats;
    for (std::string_view line : Lines(text)) {
      if (!line.empty()) {
        const long long beat = WholeOf(Take(line));
        if (WholeOf(Take(line)) == army) {
          beats.insert_or_assign(beat, std::string(line));
        }
      }
    }
    return beats;
  }

  std::vector<long long> DifferentBeats(
    const BeatLines& one,
    const BeatLines& other
  )
  {
    std::vector<long long> beats;
    if (one.empty() || other.empty()) {
      return beats;
    }
    const long long last = std::min(one.rbegin()->first, other.rbegin()->first);
    std::vector<BeatLines::value_type> lines; // each of one side that the other hasn't
    std::ranges::set_symmetric_difference(
      one | std::views::take_while([&](const auto& beat) {
      return beat.first <= last;
    }),
      other | std::views::take_while([&](const auto& beat) {
      return beat.first <= last;
    }),
      std::back_inserter(lines)
    );
    std::ranges::transform(lines, std::back_inserter(beats), &BeatLines::value_type::first);
    const auto twice = std::ranges::unique(beats);
    beats.erase(twice.begin(), twice.end());
    return beats;
  }

  Words PartsThatDiffer(
    const BeatLines& sent,
    const BeatLines& own,
    const std::vector<long long>& beats
  )
  {
    std::array<long long, kParts.size()> counts{};
    for (const long long beat : beats) {
      const auto one = sent.find(beat);
      const auto other = own.find(beat);
      if (one == sent.end() || other == own.end()) {
        continue;
      }
      const Words a = Split(one->second, ' ');
      const Words b = Split(other->second, ' ');
      const auto differs = [&](std::size_t at) {
        return at < a.size() && at < b.size() ? a[at] != b[at] : a.size() != b.size();
      };
      for (std::size_t part = 0; part < kParts.size(); ++part) {
        counts[part] += differs(kSized + part) || (part < kSized && differs(part)) ? 1 : 0;
      }
    }
    Words parts;
    for (std::size_t part = 0; part < kParts.size(); ++part) {
      if (counts[part] != 0) {
        parts.push_back(std::format("{} on {}", kParts[part], counts[part]));
      }
    }
    return parts;
  }

  Words RecordsThatDiffer(
    std::string_view sent,
    std::string_view own,
    const std::vector<long long>& beats,
    std::size_t most
  )
  {
    // `<beat> <letter> <id> <digest>`: each record by the first three. The id has eight hexadecimal digits.
    using Record = std::tuple<long long, std::string_view, std::string_view>;
    const auto read = [&](std::string_view text) {
      std::map<Record, std::string_view> records;
      for (std::string_view line : Lines(text)) {
        if (line.empty()) {
          continue;
        }
        const long long beat = WholeOf(Take(line));
        if (std::ranges::binary_search(beats, beat)) {
          const std::string_view letter = Take(line);
          const std::string_view id = Take(line);
          records.emplace(Record{beat, letter, id}, line);
        }
      }
      return records;
    };
    const auto one = read(sent);
    const auto other = read(own);
    Words said;
    std::size_t more = 0;
    const auto say = [&](const char* what, const Record& record) {
      if (said.size() == most) {
        ++more;
        return;
      }
      const auto& [beat, letter, id] = record;
      const auto part = std::ranges::find(kLetters, letter, &std::pair<const char*, const char*>::first);
      said.push_back(std::format("{}: beat {}, {} {}", what, beat, part == kLetters.end() ? letter : part->second, id));
    };
    for (const auto& [record, digest] : other) {
      const auto found = one.find(record);
      if (found == one.end()) {
        say("missing", record);
      } else if (found->second != digest) {
        say("changed", record);
      }
    }
    for (const auto& [record, digest] : one) {
      if (!other.contains(record)) {
        say("too many", record);
      }
    }
    if (more != 0) {
      said.push_back(std::format("and {} more", more));
    }
    return said;
  }

  // ---- The games ----

  namespace
  {
    using Watch = std::chrono::steady_clock;

    struct Game
    {
      long long focus = kNobody; ///< the army for which the simulation builds its packets
      long long army = kNobody;  ///< the one whose packets it writes
      fs::path folder;
      std::unique_ptr<platform::process::Child> program;
      Watch::time_point began;
      bool ended = false;
      std::string failure; ///< why it can't be compared
    };

    struct Replay
    {
      Prepared prepared;
      long long armies = 0;
      fs::path folder;
      std::vector<Game> games;
    };

    class Player
    {
    public:
      Player(
        const Viewing& how,
        const std::vector<long long>& replays,
        Preparer& preparer
      )
        : how_(how)
        , waiting_(replays)
        , preparer_(preparer)
        , total_(replays.size())
      {
        std::ranges::reverse(waiting_); // the next one stands at the end
      }

      bool Run()
      {
        while (!waiting_.empty() || !open_.empty()) {
          Fill();
          for (Replay& replay : open_) {
            for (Game& game : replay.games) {
              Look(replay, game);
            }
          }
          std::erase_if(open_, [&](const Replay& replay) {
            if (!std::ranges::all_of(replay.games, &Game::ended)) {
              return false;
            }
            Judge(replay);
            preparer_.Forget(replay.prepared);
            return true;
          });
          if (playing_ != 0) {
            Progress();
            std::this_thread::sleep_for(kLook);
          }
        }
        Say(
          std::format(
            "{} of {} replays are the same whoever watches, {} games in {}",
            same_,
            total_,
            played_,
            Clock(std::chrono::duration<double>(Watch::now() - began_).count())
          )
        );
        return total_ != 0 && same_ == total_;
      }

    private:
      /**
       * Starts games while there are slots: first those of the replays that are open.
       */
      void Fill()
      {
        while (playing_ < how_.slots) {
          const auto next = [&]() -> std::pair<Replay*, Game*> {
            for (Replay& replay : open_) {
              for (Game& game : replay.games) {
                if (!game.ended && !game.program) {
                  return {&replay, &game};
                }
              }
            }
            return {};
          }();
          if (next.first != nullptr) {
            Launch(*next.first, *next.second);
          } else if (!waiting_.empty()) {
            const long long id = waiting_.back();
            waiting_.pop_back();
            Open(id);
          } else {
            return;
          }
        }
      }

      void Open(
        long long id
      )
      {
        Replay replay;
        bool prepared = false;
        try {
          replay.prepared = preparer_.Prepare(id);
          prepared = true;
          if (replay.prepared.recorded.refused) {
            throw Failure(*replay.prepared.recorded.refused);
          }
          replay.armies = static_cast<long long>(ReadStart(replay.prepared.recorded.stream).armies.size());
          replay.folder = how_.out / std::to_string(id);
          RemoveTree(replay.folder);
          const auto add = [&](long long focus, long long army, const std::string& name) {
            Game game;
            game.focus = focus;
            game.army = army;
            game.folder = replay.folder / PathOf(name);
            fs::create_directories(game.folder);
            replay.games.push_back(std::move(game));
          };
          if (how_.compare != Viewing::Compare::Packets) {
            add(kNobody, kNobody, "nobody");
          }
          for (long long army = 0; army < replay.armies; ++army) {
            if (how_.compare == Viewing::Compare::Packets) { // headless writes those of one army in a game
              add(kNobody, army, std::format("nobody-for-{}", army));
            }
            add(army, army, std::format("army-{}", army));
          }
        } catch (const std::exception& why) {
          Say(std::format("{}: not compared: {}", id, why.what()));
          if (prepared) {
            preparer_.Forget(replay.prepared);
          }
          return;
        }
        open_.push_back(std::move(replay));
      }

      void Launch(
        const Replay& replay,
        Game& game
      )
      {
        const auto file = [&](const char* name) {
          return TextOf(game.folder / name);
        };
        Words words = HeadlessWords(
          replay.prepared,
          game.folder / "engine.log",
          static_cast<long long>(how_.minutes) + 1,
          how_.simWorkers,
          how_.engineArgs
        );
        words.append_range(
          Words{"--focus", std::to_string(game.focus), "--checksum-period", "1", "--digests", file(kChecksums)}
        );
        if (how_.compare == Viewing::Compare::Answers) {
          words.append_range(Words{"--oracle-digests", file(kAnswers)});
        } else if (how_.compare == Viewing::Compare::Packets) {
          words.append_range(Words{"--view-packets", std::to_string(game.army), file(kPackets)});
          if (how_.records != 0) {
            words.append_range(
              Words{"--view-packets-entries", file(kRecords), "--view-packets-entries-every", Digits(how_.records)}
            );
          }
        }
        auto program = platform::process::Child::Spawn(TextOf(how_.headless), words, TextOf(game.folder), file(kSaid));
        if (!program) {
          game.failure = program.error();
          game.ended = true;
          return;
        }
        game.program = std::move(*program);
        game.began = Watch::now();
        ++playing_;
        ++played_;
      }

      static std::string Digits(
        long long value
      )
      {
        return std::to_string(value);
      }

      /**
       * Takes note of a game that has ended, or ends one that takes too long.
       */
      void Look(
        const Replay& replay,
        Game& game
      )
      {
        if (!game.program) {
          return;
        }
        const bool late = std::chrono::duration<double>(Watch::now() - game.began).count() > how_.minutes * 60;
        if (game.program->Running() && !late) {
          return;
        }
        const bool stopped = game.program->Running();
        game.program->Stop(std::chrono::milliseconds(0));
        Course course([] {
          return Checksums{};
        });
        std::optional<long long> armies;
        const std::string said = TextIn(game.folder / kSaid);
        for (const std::string_view line : Lines(said)) {
          course.Read(line);
          if (const auto found = Match(line, "] loaded in %fs: %d armies")) {
            armies = WholeOf((*found)[1]);
          }
        }
        // The players had a checksum each 50 beats. With one each beat every checksum is another number, so what
        // headless says of theirs means nothing.
        if (stopped) {
          game.failure = std::format("stopped after {} minutes at beat {}", how_.minutes, course.beat);
        } else if (course.Crashed()) {
          game.failure = std::format("it ended with {} at beat {}", game.program->ExitCode(), course.beat);
        } else if (armies != replay.armies) {
          game.failure = std::format("it has {} armies, and its recording {}", armies.value_or(0), replay.armies);
        } else if (course.WholeGame(replay.prepared.recorded.beats) != "pass") {
          game.failure = course.notes.back();
        } else if (
          Says(&course.oracle) && WholeIn(course.oracle, "differ") + WholeIn(course.oracle, "spatial_differ") != 0
        ) {
          // Each game holds what a server would show against what the simulation says. Two that are wrong alike agree.
          game.failure = "a server would show it something else than the simulation: " + Written(course.oracle);
        }
        game.program.reset();
        game.ended = true;
        --playing_;
      }

      /**
       * Compares the games of a replay and says what came of it.
       */
      void Judge(
        const Replay& replay
      )
      {
        const long long id = replay.prepared.id;
        Words said;
        long long beats = 0;
        for (const Game& own : replay.games) {
          if (own.focus == kNobody) {
            continue;
          }
          const Game& nobody = *std::ranges::find_if(replay.games, [&](const Game& game) {
            return game.focus == kNobody && (game.army == kNobody || game.army == own.army);
          });
          const auto wrong = [&](const std::string& what) {
            said.push_back(std::format("army {}: {}", own.army, what));
          };
          if (const Game* const failed = !nobody.failure.empty() ? &nobody : !own.failure.empty() ? &own : nullptr) {
            wrong(
              std::format(
                "not compared, as the game for {} failed: {}", failed == &own ? "it" : "nobody", failed->failure
              )
            );
            continue;
          }
          const auto compare = [&](const char* file, const char* what, const auto& read) {
            const BeatLines one = read(TextIn(nobody.folder / file));
            const BeatLines other = read(TextIn(own.folder / file));
            if (one.empty() || other.empty()) {
              wrong(std::format("not compared, as a game wrote no {}", what));
              return;
            }
            beats = std::max(beats, static_cast<long long>(std::min(one.size(), other.size())));
            const std::vector<long long> different = DifferentBeats(one, other);
            if (different.empty()) {
              return;
            }
            std::string text = std::format("other {} on {}", what, Named(different));
            if (file == kPackets) {
              text += std::format(" ({})", Join(PartsThatDiffer(one, other, different), ", "));
            }
            wrong(text);
            if (file == kPackets && how_.records != 0) {
              const std::string sent = TextIn(nobody.folder / kRecords);
              const std::string its = TextIn(own.folder / kRecords);
              for (const std::string& record : RecordsThatDiffer(sent, its, different, kMostRecords)) {
                said.push_back("  " + record);
              }
            }
          };
          compare(kChecksums, "checksums", [](const std::string& text) {
            return BeatsIn(text);
          });
          if (how_.compare == Viewing::Compare::Answers) {
            compare(kAnswers, "answers", [&](const std::string& text) {
              return BeatsOfArmy(text, own.army);
            });
          } else if (how_.compare == Viewing::Compare::Packets) {
            compare(kPackets, "packets", [](const std::string& text) {
              return BeatsIn(text);
            });
          }
        }
        if (replay.armies == 0) {
          said.emplace_back("its recording has no army");
        }
        if (said.empty()) {
          ++same_;
          Say(std::format("{}: the same for each of {} armies, on {} beats", id, replay.armies, beats));
          RemoveTree(replay.folder);
          return;
        }
        Say(std::format("{}: DIFFERS or was not compared; what its games wrote is in {}", id, TextOf(replay.folder)));
        for (const std::string& line : said) {
          Say("  " + line);
        }
      }

      void Progress()
      {
        if (Watch::now() - shown_ < kProgress) {
          return;
        }
        shown_ = Watch::now();
        Say(
          std::format(
            "[{}] {} games play, of {}; {} replays wait",
            Clock(std::chrono::duration<double>(shown_ - began_).count()),
            playing_,
            Join(
              [&] {
          Words ids;
          std::ranges::transform(open_, std::back_inserter(ids), [](const Replay& replay) {
            return std::to_string(replay.prepared.id);
          });
          return ids;
        }(), ", "
            ),
            waiting_.size()
          )
        );
      }

      const Viewing& how_;
      std::vector<long long> waiting_;
      Preparer& preparer_;
      std::size_t total_;
      std::list<Replay> open_;
      std::size_t playing_ = 0;
      std::size_t played_ = 0;
      std::size_t same_ = 0;
      Watch::time_point began_ = Watch::now();
      Watch::time_point shown_ = began_;
    };
  } // namespace

  bool PlayViews(
    const Viewing& how,
    const std::vector<long long>& replays,
    Preparer& preparer
  )
  {
    return Player(how, replays, preparer).Run();
  }

  // ---- The command ----

  namespace
  {
    constexpr std::string_view kAbout =
      R"(Plays each replay of a shard for nobody, as a game server does, and once for each army, as the players' own games do.
A server builds what each player gets from one simulation, so the simulation must compute the same whoever watches.

--compare says what is compared on each beat: checksum, the simulation's; oracle, that and what a server would let each
army see; packets, that and what a server would send each army. The last one plays two games for each army.

Beats that only one of two games has behind the end of the recording don't count: how many there are depends on how long
the threads take. Of a replay that differs, what its games wrote stays in the folder --out.)";

    constexpr auto kWord = Option::Takes::Word;
    constexpr std::array kOptions = {
      Option{"--plan", kWord, true, "the run's plan"},
      Option{"--shard", kWord, true, "the number of the shard"},
      Option{"--headless", kWord, true, "the program that plays"},
      Option{"--pack", kWord, true, "the game's files (bin/init_ci.lua, gamedata, fa)"},
      Option{"--replays", kWord, true, "the cached recordings"},
      Option{"--maps", kWord, true, "the cached maps"},
      Option{"--m28", kWord, true, "the cached versions of M28AI"},
      Option{"--work", kWord, true, "a folder for the replays that play, and for what is fetched"},
      Option{"--out", kWord, true, "the folder for what the games of a replay wrote that differs"},
      Option{"--compare", kWord, false, "checksum, oracle or packets; checksum"},
      Option{"--records", kWord, false, "with packets: names what differs on each beat that this number divides"},
      Option{"--minutes", kWord, false, "how long one game may take; 180"},
      Option{"--slots", kWord, false, "how many play at once; without it one for each processor"},
      Option{"--simworkers", kWord, false, "threads that help the sim; 2, as in a server"},
      Option{"--engine-args", kWord, false, "more switches for each game (docs/reference/SWITCHES.md); {id} is its id"},
      Option{"--game-version", kWord, false, "3841"},
      Option{"--delay", kWord, false, "seconds between two requests to FAF; 1"},
    };
  } // namespace

  int ViewsCommand(
    const Words& words
  )
  {
    const Options options("views", kAbout, kOptions, words);
    const auto folder = [&](const char* name) {
      return fs::absolute(PathOf(options.Get(name)));
    };
    Viewing how;
    how.headless = folder("--headless");
    how.out = folder("--out");
    const std::string compare = options.Get("--compare", "checksum");
    if (compare == "oracle") {
      how.compare = Viewing::Compare::Answers;
    } else if (compare == "packets") {
      how.compare = Viewing::Compare::Packets;
    } else if (compare != "checksum") {
      options.Refuse("--compare wants checksum, oracle or packets");
    }
    how.records = options.Whole("--records");
    if (how.records < 0 || (how.records != 0 && how.compare != Viewing::Compare::Packets)) {
      options.Refuse("--records wants a number, and goes with --compare packets");
    }
    how.minutes = options.Number("--minutes", 180);
    how.slots = static_cast<std::size_t>(std::max(1LL, options.Whole("--slots", std::thread::hardware_concurrency())));
    how.simWorkers = options.Whole("--simworkers", 2);
    how.engineArgs = options.Get("--engine-args");

    std::vector<long long> replays;
    std::ranges::transform(
      ItemsOf(LoadJson(PathOf(options.Get("--plan"))), options.Whole("--shard")),
      std::back_inserter(replays),
      &Shard::Item::id
    );
    Faf faf(options.Number("--delay", 1));
    Preparer preparer(
      {folder("--pack"),
       folder("--replays"),
       folder("--maps"),
       folder("--m28"),
       folder("--work"),
       options.Whole("--game-version", 3841)},
      faf
    );
    return PlayViews(how, replays, preparer) ? 0 : 1;
  }
} // namespace scfa::replays
