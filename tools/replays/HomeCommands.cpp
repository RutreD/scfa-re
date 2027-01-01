// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Commands.h"
#include "HomePool.h"
#include "HomeRunner.h"
#include "HomeScreen.h"
#include "HomeSystem.h"
#include "Options.h"

#include "platform/Process.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <format>

namespace scfa::replays
{
  namespace
  {
    using namespace std::chrono_literals;

    constexpr auto kNothing = Option::Takes::Nothing;
    constexpr auto kWord = Option::Takes::Word;
    constexpr Option kInstances{"-n", kWord, false, "how many games run at once"};
    constexpr Option kMode{"--mode", kWord, false, "headless, or gui: the game itself"};

    std::unique_ptr<Faf> RealFaf(
      double pause
    )
    {
      return std::make_unique<Faf>(pause);
    }

    Home TheHome()
    {
      const char* const other = std::getenv("SCFA_PARITY_DATA");
      Home home(other != nullptr && *other != '\0' ? PathOf(other) : InCheckout("tmp/parity"), InCheckout("."));
      home.Make();
      return home;
    }

    /**
     * What the options change before the command does something.
     */
    void Obey(
      const Home& home,
      const Options& options
    )
    {
      if (const std::string mode = options.Get("--mode"); !mode.empty()) {
        if (mode != "gui" && mode != "headless") {
          options.Refuse("--mode is gui or headless");
        }
        home.SetHeadless(mode == "headless");
      }
      if (options.Has("-n")) {
        const long long count = options.Whole("-n");
        (void)home.Tell([&](Control& control) {
          control.instances = std::max(0LL, count);
        });
      }
    }

    /**
     * The words in front of the options.
     */
    Words TakeNames(
      Words& words
    )
    {
      const auto end = std::ranges::find_if(words, [](const std::string& word) {
        return word.starts_with('-');
      });
      Words names(words.begin(), end);
      words.erase(words.begin(), end);
      return names;
    }

    void Aloud(
      const std::string& line
    )
    {
      Say(line);
    }

    // ---- The pool ----

    int Init(
      const Words& words
    )
    {
      const Options options("runner init", "Makes the folder of the runner with its settings.", {}, words);
      Say(std::format("the settings are in {}", TextOf(TheHome() / "config.json")));
      return 0;
    }

    int Import(
      const Words& words
    )
    {
      Words rest = words;
      const Words folders = TakeNames(rest);
      const Options options(
        "runner import <folder>...", "Takes the <id>.fafreplay files of folders into the pool.", {}, rest
      );
      if (folders.empty()) {
        options.Refuse("it needs a folder with recordings");
      }
      Home home = TheHome();
      Faf faf(home.Config().pause);
      Filler filler(home, faf, Aloud);
      for (const std::string& folder : folders) {
        if (!fs::is_directory(PathOf(folder))) {
          options.Refuse(folder + " is no folder");
        }
        filler.Import(PathOf(folder));
      }
      return 0;
    }

    int Fetch(
      const Words& words
    )
    {
      constexpr std::array kOptions = {Option{"-n", kWord, false, "how many more shall be ready; 20"}};
      const Options options(
        "runner fetch", "Brings recordings of FAF's vault, taken by chance, into the pool.", kOptions, words
      );
      Home home = TheHome();
      if (home.Fetches()) {
        throw Failure("somebody fetches already");
      }
      Faf faf(home.Config().pause);
      Filler(home, faf, Aloud).Fetch(options.Whole("-n", 20), [] {
        return false;
      });
      return 0;
    }

    int Retry(
      const Words& words
    )
    {
      const Options options("runner retry", "Tries the recordings again that a download failed for.", {}, words);
      Home home = TheHome();
      Faf faf(home.Config().pause);
      Filler(home, faf, Aloud).Retry();
      return 0;
    }

    // ---- The runner ----

    int Run(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--quiet", kNothing, false, "leaves the console, and writes runner.log alone"}
      };
      const Options options(
        "runner run", "Plays the recordings of the pool until it is told to stop.", kOptions, words
      );
      const Home home = TheHome();
      if (const auto other = home.Runner()) {
        throw Failure(std::format("a runner is going already (process {})", *other));
      }
      const bool quiet = options.Has("--quiet");
      if (quiet) {
        LeaveConsole();
      }
      std::optional<Keys> keys;
      if (!quiet) {
        keys.emplace();
      }
      HomeRunner(home, !quiet, RealFaf).Run([&] {
        return keys && keys->Next() == Keys::kInterrupt;
      });
      return 0;
    }

    int Start(
      const Words& words
    )
    {
      constexpr std::array kOptions = {kInstances, kMode};
      const Options options("runner start", "Starts the runner behind the console.", kOptions, words);
      const Home home = TheHome();
      Obey(home, options);
      const Control control = home.Tell([](Control& told) {
        told.stop = told.stopNow = false;
      });
      if (const auto other = home.Runner()) {
        Say(std::format("a runner is going already (process {}); it was told the new settings", *other));
        return 0;
      }
      const auto program = platform::process::CurrentProgram();
      const auto started =
        program ? platform::process::Start(*program, {"runner", "run", "--quiet"}) : std::unexpected(program.error());
      if (!started) {
        throw Failure(started.error());
      }
      for (int second = 0; second < 20 && !home.Runner(); ++second) {
        std::this_thread::sleep_for(500ms);
      }
      if (!home.Runner()) {
        throw Failure(std::format("the runner doesn't answer; {} says why", TextOf(home / "runner.log")));
      }
      Say(
        std::format(
          "the runner is going (process {}), {} instances; its log is {}",
          *home.Runner(),
          control.instances,
          TextOf(home / "runner.log")
        )
      );
      return 0;
    }

    int Instances(
      const Words& words
    )
    {
      Words rest = words;
      const Words names = TakeNames(rest);
      const Options options("runner instances <count>", "Changes how many games run at once.", {}, rest);
      if (names.size() != 1) {
        options.Refuse("it needs a number");
      }
      const long long count = std::max(0LL, WholeOf(names[0]));
      (void)TheHome().Tell([&](Control& control) {
        control.instances = count;
      });
      Say(std::format("instances: {}", count));
      return 0;
    }

    int Pause(
      const Words& words
    )
    {
      const Options options("runner pause", "Suspends the running games; none starts.", {}, words);
      (void)TheHome().Tell([](Control& control) {
        control.paused = true;
      });
      Say("paused: the running games are suspended, and none starts");
      return 0;
    }

    int Resume(
      const Words& words
    )
    {
      const Options options("runner resume", "Lets the games go on.", {}, words);
      (void)TheHome().Tell([](Control& control) {
        control.paused = control.stop = false;
      });
      Say("the games go on");
      return 0;
    }

    int Stop(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--now", kNothing, false, "ends the running games; they are played again later"}
      };
      const Options options("runner stop", "Ends the runner when the running games are over.", kOptions, words);
      const bool now = options.Has("--now");
      const Home home = TheHome();
      if (!home.Runner()) {
        Say("no runner is going");
        return 0;
      }
      (void)home.Tell([&](Control& control) {
        (now ? control.stopNow : control.stop) = true;
      });
      Say(
        now ? "the running games are ended, and are played again later"
            : "the runner ends when the running games are over (stop --now ends them)"
      );
      return 0;
    }

    int Mode(
      const Words& words
    )
    {
      Words rest = words;
      const Words names = TakeNames(rest);
      const Options options("runner mode [headless|gui]", "Shows or changes what plays the recordings.", {}, rest);
      const Home home = TheHome();
      if (!names.empty()) {
        if (names.size() != 1 || (names[0] != "headless" && names[0] != "gui")) {
          options.Refuse("the mode is headless or gui");
        }
        home.SetHeadless(names[0] == "headless");
      }
      const HomeConfig config = home.Config();
      Say(
        std::format(
          "mode {}: {}{}",
          config.headless ? "headless" : "gui",
          TextOf(config.Tested()),
          fs::exists(config.Tested()) ? "" : " (not there)"
        )
      );
      return 0;
    }

    int Status(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"-v", kNothing, false, "older builds too, and why recordings are left out"}
      };
      const Options options(
        "runner status", "Prints the pool, the results of the last builds, and the running games.", kOptions, words
      );
      const bool more = options.Has("-v");
      Home home = TheHome();
      home.Refresh();
      const Control control = home.Told();
      const std::optional<long long> runner = home.Runner();
      const JsonNode state = home.Read("state.json");
      Say(
        std::format(
          "runner: {} | mode {} | instances {}{}{}",
          runner ? std::format("process {}", *runner) : "not running",
          home.Config().headless ? "headless" : "gui",
          control.instances,
          control.paused ? " | PAUSED" : "",
          control.stop ? " | stopping" : ""
        )
      );
      Say(std::format("pool: {} ready, {} can't be played", home.Ready(), home.Pool().size() - home.Ready()));
      const std::vector<Build>& builds = home.Builds();
      for (std::size_t n = 0; n < std::min<std::size_t>(more ? 5 : 2, builds.size()); ++n) {
        const Build& build = builds[builds.size() - 1 - n];
        Words counts;
        for (const auto& [verdict, count] : home.Verdicts(build.name)) {
          counts.push_back(std::format("{} {}", verdict, count));
        }
        Say(
          std::format(
            "build {}{}  {}  {}  [{}]",
            build.name,
            build.name == state.String("build") ? " (current)" : "",
            build.headless ? "headless" : "gui",
            build.commit,
            build.made
          )
        );
        Say(
          std::format(
            "   {}/{} done: {}",
            home.Ready() - home.Waiting(build.name).size(),
            home.Ready(),
            counts.empty() ? "nothing yet" : Join(counts, ", ")
          )
        );
        for (const Ran& game : home.Games()) {
          if (game.build == build.name && game.verdict != "pass" && game.verdict != "aborted") {
            Say(
              std::format(
                "   {:<10} {} beat={} game={} {}",
                game.verdict,
                game.replay,
                game.firstBeat ? std::to_string(*game.firstBeat) : "-",
                Clock(game.gameSeconds),
                Left(game.note, 120)
              )
            );
          }
        }
      }
      if (runner) {
        for (const JsonNode& game : Need(state, "games").items) {
          Say(
            std::format(
              "   game {} process {} {} beat {} of {}, wall {}",
              game.String("id"),
              game.String("pid"),
              game.String("state"),
              game.String("beat"),
              game.String("beats").empty() ? "?" : game.String("beats"),
              Clock(game.Number("wall_s"))
            )
          );
        }
      }
      if (more) {
        std::map<std::string, std::size_t> reasons;
        for (const auto& [id, one] : home.Pool()) {
          reasons[one.reason] += one.reason.empty() ? 0 : 1;
        }
        std::vector<std::pair<std::size_t, std::string>> most;
        for (const auto& [reason, count] : reasons) {
          if (count != 0) {
            most.emplace_back(count, reason);
          }
        }
        std::ranges::sort(most, std::greater{});
        most.resize(std::min<std::size_t>(15, most.size()));
        for (const auto& [count, reason] : most) {
          Say(std::format("   left out: {:>4} {}", count, reason));
        }
      }
      return 0;
    }

    // ---- The console ----

    /**
     * The runner of the console, in a thread of its own.
     */
    class OwnRunner
    {
    public:
      void Start(
        const Home& home
      )
      {
        Wait();
        (void)home.Tell([](Control& control) {
          control.stop = control.stopNow = false;
        });
        going_ = true;
        thread_ = std::thread([this, home] {
          try {
            HomeRunner(home, false, RealFaf).Run([] {
              return false;
            });
          } catch (const std::exception& why) {
            home.Log(std::format("the runner has ended: {}", why.what()));
          }
          going_ = false;
        });
      }

      ~OwnRunner()
      {
        Wait();
      }

      void Wait()
      {
        if (thread_.joinable()) {
          thread_.join();
        }
      }

      [[nodiscard]] bool Going() const
      {
        return going_;
      }

    private:
      std::atomic<bool> going_ = false;
      std::thread thread_;
    };

    void Write(
      const std::string& text
    )
    {
      std::fwrite(text.data(), 1, text.size(), stdout);
      std::fflush(stdout);
    }

    /**
     * What the key does, in words for the screen.
     */
    std::string Press(
      char key,
      const Home& home,
      OwnRunner& own,
      Fetching& fetching
    )
    {
      const auto instances = [&](long long more) {
        return std::format(
          "instances: {}",
          home
            .Tell([&](Control& control) {
          control.instances = std::max(0LL, control.instances + more);
        }).instances
        );
      };
      switch (key) {
      case '+':
      case '=':
        return instances(1);
      case '-':
      case '_':
        return instances(-1);
      case 'p':
        return home
                 .Tell([](Control& control) {
          control.paused = !control.paused;
        }).paused
          ? "paused"
          : "the games go on";
      case 'r':
        (void)home.Tell([](Control& control) {
          control.paused = control.stop = false;
        });
        if (!own.Going() && !home.Runner()) {
          own.Start(home);
          return "the runner starts";
        }
        return "the games go on";
      case 'a':
        return home
                 .Tell([](Control& control) {
          control.autoFetch = !control.autoFetch;
        }).autoFetch
          ? "more are fetched when all were played"
          : "none are fetched by themselves";
      case 'm':
        home.SetHeadless(!home.Config().headless);
        return std::format("the next games are played by {}", TextOf(home.Config().Tested()));
      case 's':
        return home
                 .Tell([](Control& control) {
          control.stop = !control.stop;
        }).stop
          ? "the runner stops after the running games"
          : "the runner goes on";
      case 'k':
        (void)home.Tell([](Control& control) {
          control.stopNow = true;
        });
        return "the running games are ended";
      case 'f':
        if (fetching.Going() || home.Fetches()) {
          return "somebody fetches already";
        }
        fetching.Start(10);
        return "10 recordings are fetched";
      default:
        return "";
      }
    }

    int Console(
      const Words& words
    )
    {
      constexpr std::array kOptions = {kInstances, kMode};
      const Options options(
        "runner console", "Shows the runner live; it is the runner when none is going.", kOptions, words
      );
      Home home = TheHome();
      Obey(home, options);
      const bool attached = home.Runner().has_value();
      Fetching fetching(home, RealFaf);
      OwnRunner own;
      if (!attached) {
        own.Start(home);
      }

      using Watch = std::chrono::steady_clock;
      std::optional<Keys> keys(std::in_place);
      Write("\x1b[?25l\x1b[2J"); // no cursor, an empty screen
      std::string message;
      Watch::time_point said = Watch::now();
      for (bool quits = false; !quits;) {
        const char* const where = own.Going() ? "in this console: q ends the games"
          : home.Runner()                     ? "attached: q leaves it running"
                                              : "stopped: r starts it, q quits";
        const auto [width, height] = ScreenSize();
        Write(Screen(home, where, Watch::now() - said < 6s ? message : "", width, height));
        std::optional<char> key;
        for (int wait = 0; wait < 20 && !key; ++wait) {
          key = keys->Next();
          if (!key) {
            std::this_thread::sleep_for(50ms);
          }
        }
        if (!key) {
          continue;
        }
        const char small = Lower(std::string_view(&*key, 1))[0];
        quits = small == 'q' || small == '\x1b' || small == Keys::kInterrupt;
        if (!quits) {
          message = Press(small, home, own, fetching);
          said = Watch::now();
        }
      }

      fetching.Stop();
      if (own.Going()) {
        (void)home.Tell([](Control& control) {
          control.stopNow = true;
        });
        Write("\x1b[H\x1b[2Jthe games are ended... (q again: at once)\n");
      }
      while (own.Going() || fetching.Going()) {
        if (const std::optional<char> key = keys->Next(); key == 'q' || key == 'Q' || key == Keys::kInterrupt) {
          (void)home.Tell([](Control& control) {
            control.stopNow = false;
          });
          keys.reset();
          Write("\x1b[?25h\n");
          std::_Exit(0); // the system ends the games with this program
        }
        std::this_thread::sleep_for(50ms);
      }
      keys.reset();
      Write("\x1b[?25h\n");
      return 0;
    }

    struct Command
    {
      std::string_view name;
      int (*run)(const Words& words);
      std::string_view about;
    };

    constexpr std::array kCommands = {
      Command{"console", Console, "shows the runner live, with keys; it is the runner when none is going"},
      Command{"start", Start, "starts the runner behind the console"},
      Command{"stop", Stop, "ends it after the running games, or --now"},
      Command{"pause", Pause, "suspends the games"},
      Command{"resume", Resume, "lets them go on"},
      Command{"instances", Instances, "changes how many games run at once"},
      Command{"mode", Mode, "headless, or gui: the game itself"},
      Command{"status", Status, "prints the pool, the results and the running games"},
      Command{"fetch", Fetch, "brings recordings of FAF's vault"},
      Command{"import", Import, "takes recordings from a folder"},
      Command{"retry", Retry, "tries those again that a download failed for"},
      Command{"init", Init, "makes the folder with the settings"},
      Command{"run", Run, "is the runner, in this console"},
    };
  } // namespace

  int RunnerCommand(
    const Words& words
  )
  {
    if (words.empty()) {
      return Console({});
    }
    const auto command = std::ranges::find(kCommands, words[0], &Command::name);
    if (command != kCommands.end()) {
      return command->run({words.begin() + 1, words.end()});
    }
    std::string usage = "usage: scfa_replays runner [<command>] [options]; console is the one without a name\n\n";
    for (const Command& one : kCommands) {
      usage += std::format("  {:<10} {}\n", one.name, one.about);
    }
    throw Usage(usage, words[0] == "--help" ? 0 : 2);
  }
} // namespace scfa::replays
