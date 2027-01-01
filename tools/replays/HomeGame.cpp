// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "HomeGame.h"

#include "HomePool.h"

#include "platform/Process.h"

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <iterator>

namespace scfa::replays
{
  namespace
  {
    /**
     * headless, without a window or a console.
     */
    class Hidden : public Program
    {
    public:
      Hidden(
        const fs::path& program,
        const Words& args,
        const fs::path& folder,
        const fs::path& output
      )
      {
        auto child = platform::process::Child::Spawn(TextOf(program), args, TextOf(folder), TextOf(output));
        if (!child) {
          throw Failure(child.error());
        }
        child_ = std::move(*child);
      }

      bool Running() override
      {
        return child_->Running();
      }

      int ExitCode() const override
      {
        return child_->ExitCode();
      }

      long long Id() const override
      {
        return child_->Id();
      }

      void Stop() override
      {
        child_->Stop(std::chrono::seconds(5));
      }

    private:
      std::unique_ptr<platform::process::Child> child_;
    };

    /**
     * Whether the game wrote that it can't go on. FATAL counts as a whole word in capitals: players are named so.
     */
    bool IsTrouble(
      std::string_view line
    )
    {
      const std::string lower = Lower(line);
      constexpr std::array kWords = {
        "access violation",
        "assertion failed",
        "unable to load game replay",
        "failed to setup initial search path",
        "could not set up the initial search path",
        "unhandled exception",
        "unhandled c++ error",
      };
      if (std::ranges::any_of(kWords, [&](const char* words) {
        return lower.contains(words);
      })) {
        return true;
      }
      const auto letter = [&](std::size_t at) {
        return at < line.size() && (std::isalnum(static_cast<unsigned char>(line[at])) != 0 || line[at] == '_');
      };
      constexpr std::string_view kFatal = "FATAL";
      for (std::size_t at = line.find(kFatal); at != std::string_view::npos; at = line.find(kFatal, at + 1)) {
        if ((at == 0 || !letter(at - 1)) && !letter(at + kFatal.size())) {
          return true;
        }
      }
      return false;
    }

    JsonNode OrNull(
      const std::optional<long long>& value
    )
    {
      return value ? Whole(*value) : JsonNode{};
    }
  } // namespace

  std::string WriteHomeInit(
    const Home& home,
    const HomeConfig& config,
    const fs::path& folder,
    std::optional<long long> m28
  )
  {
    constexpr std::string_view kVault = "if custom_vault_path then\n";
    constexpr std::string_view kLoad = "\tLoadVaultContent(custom_vault_path)\n";
    std::string init = Load(folder / "init_faf.lua");
    std::erase(init, '\r');
    const std::size_t vault = init.find(kVault);
    const std::size_t load = init.find(kLoad, vault);
    if (vault == std::string::npos || load == std::string::npos) {
      throw Failure("init_faf.lua has changed: the place where it loads the player's maps isn't found");
    }
    std::string more;
    for (const fs::path& maps : config.moreMaps) {
      if (fs::is_directory(maps)) {
        more += std::format("\tMountMapContent('{}')\n", TextOf(maps));
      }
    }
    if (m28) {
      const std::optional<fs::path> mod = M28At(home, *m28);
      if (!mod) {
        throw Failure(std::format("M28AI v{} is not in {}", *m28, TextOf(home / "mods")));
      }
      more += std::format("\tMountDirectory('{}', '/mods/m28ai')\n", TextOf(*mod));
    }
    init.insert(load + kLoad.size(), more);
    init.insert(vault, std::format("custom_vault_path = '{}'\n", TextOf(fs::absolute(home / "vault"))));
    init = "-- Written by scfa_replays from init_faf.lua, again at each start of a game.\n" + init +
      std::format(
             "\ntable.insert(hook, '/parityhook')\ntable.insert(path, {{ dir = '{}', mountpoint = '/parityhook' }})\n",
             TextOf(home.InTree("tools/replay-parity/hook"))
      );
    const std::string name = m28 ? std::format("init_parity_m28_v{:04}.lua", *m28) : "init_parity.lua";
    if (LoadIfThere(folder / PathOf(name)) != init) { // another game may be reading it
      Save(folder / PathOf(name), init);
    }
    return name;
  }

  HomeGame::HomeGame(
    const Home& home,
    HomeConfig config,
    Pooled recording,
    Build build
  )
    : config_(std::move(config))
    , recording_(std::move(recording))
    , build_(std::move(build))
    , log_(fs::absolute(home / std::format("logs/{}/{}.log", build_.name, recording_.id)))
    , course_([stream = home.Recording(recording_.id, "scfareplay")] {
      return ChecksumsOf(Load(stream));
    })
    , profile_(home / std::format("profiles/{}/{}", build_.name, recording_.id))
  {
    fs::create_directories(log_.parent_path());
    fs::remove(log_);
    const fs::path folder = build_.exe.parent_path();
    const std::string init = WriteHomeInit(home, config_, folder, recording_.m28);
    const std::string stream = TextOf(fs::absolute(home.Recording(recording_.id, "scfareplay")));
    const std::string title = TitleOf(recording_.id);
    said_ = log_;
    if (build_.headless) {
      said_.replace_extension(".out");
      Words args = {
        "--replay",
        stream,
        "/init",
        TextOf(folder / PathOf(init)),
        "/nosound",
        "/log",
        TextOf(log_),
        "--label",
        title,
        "--timeout",
        std::to_string(static_cast<long long>(config_.mostMinutes) + 5)
      };
      args.append_range(config_.headlessArgs);
      profile_.Start(build_.exe, std::move(args), [&](const fs::path& program, const Words& words) {
        program_ = std::make_unique<Hidden>(program, words, build_.exe.parent_path(), said_);
      });
      return;
    }
    // Steam doesn't count it as time that the player played.
    Words args = {
      "/init",
      init,
      "/nobugreport",
      "/nosteam",
      "/replay",
      stream,
      "/replayid",
      std::to_string(recording_.id),
      "/nosound",
      "/nomovie",
      "/windowed",
      std::to_string(config_.width),
      std::to_string(config_.height),
      "/log",
      TextOf(log_),
      "/savereplay",
      TextOf(profile_.Replay()),
      "/title",
      title
    };
    args.append_range(config_.args);
    profile_.Start(build_.exe, std::move(args), [&](const fs::path& program, const Words& words) {
      program_ = StartWithWindow(program, words, config_.windowMode);
    });
  }

  std::string HomeGame::TitleOf(
    long long id
  )
  {
    return std::format("parity-{}", id);
  }

  // ---- What it says ----

  void HomeGame::Read(
    bool all
  )
  {
    std::ifstream in(said_, std::ios::binary);
    in.seekg(static_cast<std::streamoff>(read_));
    if (!in) {
      return;
    }
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (!all) {
      text.resize(text.rfind('\n') + 1); // the last line may not be whole yet
    }
    read_ += text.size();
    const long long before = course_.beat;
    for (const std::string_view line : Lines(text)) {
      if (!course_.Read(line) && !build_.headless) {
        ReadGame(line);
      }
    }
    course_.beat = std::max(course_.beat, course_.firstDifference.value_or(-1)); // headless tells its beat now and then
    if (course_.beat > before) {
      moved_ = seconds_;
    }
  }

  void HomeGame::ReadGame(
    std::string_view line
  )
  {
    if (const auto heart = Match(line, "PARITY heartbeat tick=%d time=%f over=%w")) { // the hook writes it
      course_.beat = std::max(course_.beat, WholeOf(heart->at(0)));
      gameSeconds_ = NumberOf(heart->at(1));
      course_.over = course_.over || heart->at(2) == "true";
    } else if (line.contains("GameEnded")) {
      course_.ended = true;
    } else if (IsTrouble(line)) {
      course_.notes.push_back(FromLatin1(Strip(line).substr(0, 200)));
    }
  }

  // ---- How it goes ----

  std::optional<std::string> HomeGame::Look()
  {
    const Watch::time_point now = Watch::now();
    if (!suspended_) {
      seconds_ += std::chrono::duration<double>(now - looked_).count();
    }
    looked_ = now;
    if (suspended_) {
      return std::nullopt;
    }
    Read(false);
    if (course_.firstDifference) {
      return "desync";
    }
    if (const std::optional<std::string> verdict = build_.headless ? LookAtHeadless() : LookAtGame()) {
      return verdict;
    }
    if (seconds_ > config_.mostMinutes * 60) {
      return "timeout";
    }
    if (!Loaded() && seconds_ > config_.startupSeconds) {
      course_.notes.push_back(std::format("not loaded after {:.0f} s", seconds_));
      return "crash";
    }
    return std::nullopt;
  }

  std::optional<std::string> HomeGame::LookAtHeadless()
  {
    if (program_->Running()) {
      return std::nullopt;
    }
    Read(true);
    const std::optional<std::string> verdict = course_.Verdict({}, false, std::to_string(program_->ExitCode()));
    return verdict ? verdict : course_.WholeGame(recording_.beats);
  }

  std::optional<std::string> HomeGame::LookAtGame()
  {
    for (const std::string& box : program_->Tend()) {
      course_.notes.push_back("Ack: " + Left(box, 300));
    }
    if (!program_->Running()) {
      Read(true);
      course_.notes.push_back(std::format("exit code {}", program_->ExitCode()));
      return course_.firstDifference ? "desync" : "crash";
    }
    if (!course_.notes.empty()) {
      return "crash";
    }
    if (!Loaded()) {
      return std::nullopt;
    }
    // The sim stops when somebody has won, some beats before the recording ends, or a beat behind the last one. The
    // hook says so at each heartbeat from then on. A game that never does ends when no beat comes any more.
    const double still = seconds_ - moved_;
    if (course_.over && still >= 5) {
      return "pass";
    }
    if (still < config_.stallSeconds) {
      return std::nullopt;
    }
    if (!recording_.beats && recording_.minutes && gameSeconds_ / 60 >= 0.6 * *recording_.minutes) {
      return "pass"; // the length isn't known, and the time by the clock has the lobby and the pauses in it
    }
    return course_.WholeGame(recording_.beats);
  }

  void HomeGame::Suspend(
    bool suspended
  )
  {
    if (suspended != suspended_ && SetSuspended(program_->Id(), suspended)) {
      suspended_ = suspended;
    }
  }

  void HomeGame::Stop()
  {
    Suspend(false); // one that is suspended may not hear that it shall end
    program_->Stop();
    Read(true);
  }

  // ---- For who asks ----

  double HomeGame::GameSeconds() const
  {
    return build_.headless ? static_cast<double>(std::max(0LL, course_.beat)) / 10 : gameSeconds_;
  }

  std::string HomeGame::Notes() const
  {
    Words notes = course_.notes;
    for (const auto& [client, beat] : course_.split) {
      notes.push_back(std::format("{} disagreed at beat {}", FromLatin1(client), beat));
    }
    return Left(Join(notes, "; "), 1000);
  }

  Ran HomeGame::Result(
    const std::string& verdict
  ) const
  {
    return {
      .replay = recording_.id,
      .build = build_.name,
      .finished = LocalTime(),
      .verdict = verdict,
      .firstBeat = course_.firstDifference,
      .gameSeconds = GameSeconds(),
      .wallSeconds = seconds_,
      .note = Notes(),
    };
  }

  JsonNode HomeGame::More() const
  {
    return Object({
      {"started", online::JsonString(started_)},
      {"last_beat", Whole(course_.beat)},
      {"mismatches", Whole(course_.differences)},
      {"beats", OrNull(recording_.beats)},
      {"log", online::JsonString(TextOf(log_))},
    });
  }

  JsonNode HomeGame::State() const
  {
    return Object({
      {"id", Whole(recording_.id)},
      {"pid", Whole(program_->Id())},
      {"state",
       online::JsonString(
         suspended_   ? "parked"
           : Loaded() ? "running"
                      : "starting"
       )},
      {"beat", Whole(course_.beat)},
      {"game_s", Rounded(GameSeconds(), 1)},
      {"beats", OrNull(recording_.beats)},
      {"wall_s", Rounded(seconds_, 1)},
    });
  }
} // namespace scfa::replays
