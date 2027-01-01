// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see PerformanceReading.h).

#include "moho/render/PerformanceReading.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <iterator>
#include <utility>

namespace moho::perfpanel
{
  namespace
  {
    /**
     * A megabyte as the systems' own monitors count it.
     */
    constexpr std::uint64_t kMegabyte = 1024U * 1024U;

    template <typename... Values>
    [[nodiscard]] std::string Text(
      const char* const format,
      const Values... values
    )
    {
      char text[64]{};
      std::snprintf(text, sizeof(text), format, values...);
      return text;
    }

    [[nodiscard]] std::string Whole(
      const double value
    )
    {
      return Text("%.0f", value);
    }

    [[nodiscard]] std::string Tenths(
      const double value
    )
    {
      return Text("%.1f", value);
    }

    /**
     * The column of what is `age` old, 0 now to 1 the graph's beginning.
     */
    [[nodiscard]] std::size_t ColumnOf(
      const double age
    ) noexcept
    {
      const auto back = static_cast<std::size_t>(std::clamp(age, 0.0, 1.0) * static_cast<double>(kColumns));
      return kColumns - 1 - std::min(back, kColumns - 1);
    }

    /**
     * How fast the game ran from one moment to another; empty: no game, a break in it, or no time between them.
     */
    [[nodiscard]] std::optional<double> SpeedBetween(
      const Usage& first,
      const Usage& last
    ) noexcept
    {
      constexpr double kTicksPerSecond = 10.0; // the simulation's step, the same on every computer
      const double seconds = last.at - first.at;
      if (first.gameTick < 0.0 || last.gameTick < 0.0 || last.paused || first.paused || !(seconds > 0.0)) {
        return std::nullopt;
      }
      return (last.gameTick - first.gameTick) / seconds / kTicksPerSecond;
    }

    /**
     * From which share of its target a time is late. A frame is a little longer than its limit now and then, and nobody
     * sees it; at twice the time a whole frame is missing. What a thread has to do has no such room: past its target it
     * is what holds the game back.
     */
    constexpr double kFrameLate = 1.25;
    constexpr double kFrameMissing = 2.0;
    constexpr double kWorkLate = 0.8;
    constexpr double kWorkTooLate = 1.0;

    /**
     * What a computer could hold above this is only "fast enough", unless even more was asked for.
     */
    constexpr double kMostSpeed = 10.0;

    /**
     * Drops what is older than `seconds` before `now`, but for the newest such entry: a span needs its beginning.
     */
    template <typename Entry>
    void Forget(
      std::deque<Entry>& entries,
      const double now,
      const double seconds
    )
    {
      while (entries.size() > 1 && entries[1].at <= now - seconds) {
        entries.pop_front();
      }
    }
  } // namespace

  void History::Add(
    const Frame& frame
  )
  {
    // The window was away, or the computer slept: that is no slow frame.
    if (static_cast<double>(frame.ms) > kLowSeconds * 1000.0) {
      mFrames.clear();
      return;
    }
    mFrames.push_back(frame);
    Forget(mFrames, frame.at, kLowSeconds);
  }

  void History::Add(
    Usage usage
  )
  {
    // A game that is let go stands a moment longer until its first tick comes: that is still the pause and no slow
    // game.
    if (usage.paused) {
      mLetGo.reset();
    } else if (!mUsage.empty() && mUsage.back().paused) {
      mLetGo = mLetGo.value_or(usage.at);
      usage.paused = usage.at - *mLetGo < kSeconds && std::floor(usage.gameTick) == std::floor(mUsage.back().gameTick);
    }
    // Another game, or a replay that went back: what was counted before it says nothing about this one.
    if (!mUsage.empty() && usage.gameTick < mUsage.back().gameTick) {
      for (Usage& earlier : mUsage) {
        earlier.gameTick = -1.0;
      }
      ForgetGame();
    }
    if (usage.paused && !mPausedAt) {
      mPausedAt = usage.at;
    } else if (!usage.paused && mPausedAt) {
      mStood += usage.at - *mPausedAt;
      mPausedAt.reset();
    }
    mUsage.push_back(usage);
    // The speed of the second before this entry, or of what the game has run since it began or went on.
    std::size_t begin = mUsage.size() - 1;
    while (begin > 0 && mUsage[begin].at > usage.at - kSeconds && !mUsage[begin - 1].paused &&
           mUsage[begin - 1].gameTick >= 0.0) {
      --begin;
    }
    if (const std::optional<double> speed = SpeedBetween(mUsage[begin], usage)) {
      mPaces.push_back({*speed, usage.speedTarget});
      if (mPaces.size() > static_cast<std::size_t>(kLowSeconds / kBeat)) {
        mPaces.pop_front();
      }
    }
    Forget(mUsage, usage.at, kSeconds);
  }

  double History::Played(
    const double at
  ) const noexcept
  {
    return (mPausedAt ? std::min(at, *mPausedAt) : at) - mStood;
  }

  void History::Add(
    const std::vector<Tick>& recent,
    const double now
  )
  {
    constexpr double kSame = 1e-4; // an age is a float: the same step comes back a few microseconds beside itself
    for (const Tick& tick : recent) {
      const double ended = now - static_cast<double>(tick.age);
      if (ended <= mLastStep + kSame) {
        continue;
      }
      mLastStep = ended;
      // A step that ended while the pause was not known yet stands at the pause, never before the step ahead of it.
      mSteps.push_back({std::max(Played(ended), mSteps.empty() ? 0.0 : mSteps.back().at), tick.ms});
    }
    std::erase_if(mSteps, [oldest = Played(now) - kLowSeconds](const Step& step) {
      return step.at < oldest;
    });
  }

  void History::ForgetGame()
  {
    mPaces.clear();
    mSteps.clear();
  }

  void History::Clear()
  {
    mFrames.clear();
    mUsage.clear();
    ForgetGame();
    mPausedAt.reset();
    mLetGo.reset();
    mStood = 0.0;
    mLastStep = -1.0;
  }

  Reading History::Read(
    const double now,
    const double frameLimit,
    const unsigned cores,
    Scene scene
  ) const
  {
    Reading reading;
    reading.scene = std::move(scene);
    reading.frameLimit = frameLimit;
    reading.cores = cores;

    // ---- frames ----
    std::vector<float> times;
    times.reserve(mFrames.size());
    Frame sum;
    std::size_t counted = 0;
    reading.waitsTold = mFrames.empty() || std::ranges::any_of(mFrames, [](const Frame& frame) {
      return frame.cardWaitMs >= 0.0f;
    });
    reading.longest.assign(kColumns, 0.0f);
    reading.longestWork.assign(kColumns, 0.0f);
    for (const Frame& frame : mFrames) {
      times.push_back(frame.ms);
      const double age = (now - frame.at) / kLowSeconds;
      if (age >= 0.0 && age < 1.0) {
        const std::size_t column = ColumnOf(age);
        const float waited =
          std::max(0.0f, frame.limitWaitMs) + std::max(0.0f, frame.cardWaitMs) + std::max(0.0f, frame.displayWaitMs);
        const float work = std::max(0.0f, frame.ms - waited);
        reading.longest[column] = std::max(reading.longest[column], frame.ms);
        reading.longestWork[column] = std::max(reading.longestWork[column], work);
        reading.longestMs = std::max(reading.longestMs, static_cast<double>(frame.ms));
        reading.longestWorkMs = std::max(reading.longestWorkMs, static_cast<double>(work));
      }
      if (frame.at > now - kSeconds) {
        ++counted;
        sum.ms += frame.ms;
        sum.limitWaitMs += std::max(0.0f, frame.limitWaitMs);
        sum.cardWaitMs += std::max(0.0f, frame.cardWaitMs);
        sum.displayWaitMs += std::max(0.0f, frame.displayWaitMs);
      }
    }
    if (counted != 0 && sum.ms > 0.0f) {
      const double frames = static_cast<double>(counted);
      reading.fps = frames * 1000.0 / static_cast<double>(sum.ms);
      reading.frameMs = sum.ms / frames;
      reading.limitWaitMs = sum.limitWaitMs / frames;
      reading.displayWaitMs = sum.displayWaitMs / frames;
      reading.cardWaitMs = sum.cardWaitMs / frames;
      reading.workMs =
        std::max(0.0, *reading.frameMs - reading.limitWaitMs - reading.displayWaitMs - reading.cardWaitMs);
      reading.limit = LimitOf(*reading.frameMs, reading.limitWaitMs, reading.displayWaitMs, reading.cardWaitMs);
      if (!reading.waitsTold && reading.limit != Limit::FrameLimit) {
        reading.limit = Limit::Unknown;
      }
    }
    reading.fpsLow = OnePercentLow(std::move(times));

    // ---- what the game uses ----
    if (mUsage.empty()) {
      return reading;
    }
    // Where the second before an entry begins: the newest one that is a whole second older, else the oldest.
    const auto before = [&](const std::size_t end) {
      std::size_t begin = end;
      while (begin > 0 && mUsage[begin].at > mUsage[end].at - kSeconds) {
        --begin;
      }
      return begin;
    };
    const Usage& first = mUsage[before(mUsage.size() - 1)];
    const Usage& last = mUsage.back();
    reading.speeds.assign(static_cast<std::size_t>(kLowSeconds / kBeat), 0.0f);
    for (std::size_t back = 0; back < reading.speeds.size() && back < mPaces.size(); ++back) {
      const Pace& pace = mPaces[mPaces.size() - 1 - back];
      if (pace.target > 0.0) {
        reading.speeds[reading.speeds.size() - 1 - back] = static_cast<float>(pace.speed / pace.target);
      }
    }
    if (!mPaces.empty()) {
      reading.speed = mPaces.back().speed;
    }
    for (const Step& step : mSteps) {
      reading.scene.ticks.push_back({static_cast<float>(Played(now) - step.at), step.ms});
    }
    reading.memory = last.memory;
    reading.memoryTotal = last.memoryTotal;
    reading.videoMemory = last.videoMemory;
    reading.videoMemoryTotal = last.videoMemoryTotal;
    reading.inGame = last.gameTick >= 0.0;
    reading.paused = last.paused;
    reading.over = last.over;
    reading.speedTarget = last.speedTarget;
    const double seconds = last.at - first.at;
    if (!(seconds > 0.0)) {
      return reading;
    }
    if (cores != 0 && last.cpuSeconds > 0.0) { // 0: the system does not tell
      reading.cpuCores = std::max(0.0, last.cpuSeconds - first.cpuSeconds) / seconds;
      reading.cpuShare = std::min(1.0, *reading.cpuCores / static_cast<double>(cores));
    }
    if (!last.processors.empty() && last.processors.size() == first.processors.size()) {
      // One count for all shares: the program may have been told of fewer processors than the times are of.
      reading.cores = static_cast<unsigned>(last.processors.size());
      double busy = 0.0;
      double all = 0.0;
      for (std::size_t index = 0; index < last.processors.size(); ++index) {
        const double worked = std::max(0.0, last.processors[index].busy - first.processors[index].busy);
        const double could = std::max(0.0, last.processors[index].all - first.processors[index].all);
        reading.processors.push_back(could > 0.0 ? std::min(1.0, worked / could) : 0.0);
        busy += worked;
        all += could;
      }
      if (all > 0.0) {
        reading.allShare = std::min(1.0, busy / all);
        if (reading.cpuShare) {
          reading.othersShare = std::max(0.0, *reading.allShare - *reading.cpuShare);
        }
      }
    }
    if (last.gpuFrames > first.gpuFrames) {
      reading.gpuMs = (last.gpuMs - first.gpuMs) / static_cast<double>(last.gpuFrames - first.gpuFrames);
      reading.gpuShare = std::min(1.0, (last.gpuMs - first.gpuMs) / (seconds * 1000.0));
      // A card that is busy for the whole frame is the limit, wherever the processor waited for it: a present waits for
      // the card and for the display alike.
      // Direct3D 11 tells no waits, and there the card's time holds the processor's too: it says nothing about the
      // limit.
      if (reading.limit == Limit::Display && reading.frameMs && *reading.gpuMs >= 0.97 * *reading.frameMs) {
        reading.limit = Limit::Gpu;
      }
    }
    if (last.displayedKnown && first.displayedKnown) {
      reading.displayedFps = static_cast<double>(last.displayed - first.displayed) / seconds;
    }
    return reading;
  }

  Graph TimesGraph(
    const std::vector<float>& longest,
    const double target,
    const double late,
    const double tooLate
  )
  {
    Graph graph;
    graph.target = target;
    std::vector<float> counted;
    for (const float ms : longest) {
      if (ms > 0.0f) {
        counted.push_back(ms);
      }
    }
    if (counted.empty()) {
      graph.columns.resize(longest.size());
      return graph;
    }
    graph.top = std::max(2.0 * target, static_cast<double>(*std::ranges::max_element(counted)));
    const auto middle = counted.begin() + static_cast<std::ptrdiff_t>(counted.size() / 2);
    std::ranges::nth_element(counted, middle);
    const double may = target > 0.0 ? target : static_cast<double>(*middle);
    for (const float ms : longest) {
      const State state = ms <= 0.0f ? State::Plain
        : ms >= may * tooLate        ? State::VeryLow
        : ms >= may * late           ? State::Low
                                     : State::Good;
      graph.columns.push_back({ms, state});
    }
    return graph;
  }

  State StateOf(
    const double reached,
    const double target
  ) noexcept
  {
    if (!(target > 0.0)) {
      return State::Plain;
    }
    // A frame more or less in the second that is counted is a few percent, and no sign of anything.
    constexpr double kLow = 0.95;
    constexpr double kVeryLow = 0.8;
    const double share = reached / target;
    return share >= kLow ? State::Good : share >= kVeryLow ? State::Low : State::VeryLow;
  }

  std::string Grouped(
    const std::uint64_t value
  )
  {
    std::string text = std::to_string(value);
    for (std::size_t end = text.size(); end > 3; end -= 3) {
      text.insert(end - 3, 1, ' ');
    }
    return text;
  }

  Shape ChooseShape(
    const float screen,
    const float base,
    const float bars,
    const float wholes
  ) noexcept
  {
    const float room = screen * 0.25f;
    if (base + bars + wholes <= room) {
      return {.bars = true, .wholes = true};
    }
    return {.bars = false, .wholes = base + wholes <= room};
  }

  Filled WhoFills(
    const Reading& reading
  ) noexcept
  {
    constexpr double kFull = 0.9;
    if (reading.othersShare && reading.cpuShare) {
      double full = *reading.othersShare + *reading.cpuShare;
      // A game's threads belong on the fast processors. When those are full, room on the slow ones is of little help.
      if (!reading.scene.kinds.empty()) {
        double fast = 0.0;
        for (const std::size_t index : reading.scene.kinds.front().members) {
          fast += index < reading.processors.size() ? reading.processors[index] : 0.0;
        }
        full = std::max(
          full, fast / static_cast<double>(std::max<std::size_t>(1, reading.scene.kinds.front().members.size()))
        );
      }
      if (full >= kFull) {
        return *reading.othersShare > *reading.cpuShare ? Filled::OtherPrograms : Filled::GameEverywhere;
      }
    }
    double ticks = 0.0;
    for (const Tick& tick : reading.scene.ticks) {
      ticks += tick.age <= History::kSeconds ? static_cast<double>(tick.ms) : 0.0;
    }
    const bool simulation = ticks >= kFull * History::kSeconds * 1000.0;
    return reading.limit == Limit::Cpu || simulation ? Filled::GameOneThread : Filled::Nothing;
  }

  Cause PictureCause(
    const Reading& reading,
    const Words& say
  )
  {
    Cause cause;
    if (!reading.frameMs || !(*reading.frameMs > 0.0)) {
      return cause;
    }
    const double frame = *reading.frameMs;
    const auto of = [&](const char* const words, const double ms) {
      return say.Filled(words, {Tenths(ms), Tenths(frame)});
    };

    // What each of the others would allow. The processor's is the most that it could do: its work is counted without
    // the waits. The card's is the least: while it has little to do, it runs slower to save power.
    struct Ceiling
    {
      double fps = 0.0;
      std::string words;
    };
    std::vector<Ceiling> others;
    if (reading.limit != Limit::FrameLimit && reading.frameLimit > 0.0) {
      others.push_back({reading.frameLimit, say.Filled("{1} FPS (frame rate limit)", {Whole(reading.frameLimit)})});
    }
    if (reading.limit != Limit::Gpu && reading.gpuMs && *reading.gpuMs > 0.0) {
      others.push_back({1000.0 / *reading.gpuMs, say.Filled("About {1} FPS (GPU)", {Whole(1000.0 / *reading.gpuMs)})});
    }
    if (reading.limit != Limit::Cpu && reading.waitsTold && reading.workMs > 0.0) {
      others.push_back({1000.0 / reading.workMs, say.Filled("About {1} FPS (CPU)", {Whole(1000.0 / reading.workMs)})});
    }

    switch (reading.limit) {
    case Limit::FrameLimit:
      cause.by = say("Frame rate limit");
      cause.reason = say.Filled("Set to {1} FPS", {Whole(reading.frameLimit)});
      break;
    case Limit::Display:
      cause.by =
        say(reading.scene.vsync ? "Vertical sync" : "The display"); // its queue of pictures can be full without it
      cause.reason = of("Waiting {1} of {2} ms", reading.displayWaitMs);
      break;
    case Limit::Gpu:
      cause.by = "GPU";
      cause.reason =
        reading.gpuMs ? of("Busy {1} of {2} ms", *reading.gpuMs) : of("CPU waits {1} of {2} ms", reading.cardWaitMs);
      cause.good = false;
      break;
    case Limit::Cpu:
      cause.by = say("CPU, main thread");
      cause.reason = WhoFills(reading) == Filled::OtherPrograms ? say("Other programs use all cores")
                                                                : of("Busy {1} of {2} ms", reading.workMs);
      cause.good = false;
      break;
    case Limit::Unknown:
      cause.by = say("Unknown");
      cause.reason = say("Vulkan and Direct3D 12 tell it");
      return cause;
    }
    // Held back at the rate that was asked for is as it should be.
    cause.good = cause.good ||
      (reading.fps && reading.frameLimit > 0.0 && StateOf(*reading.fps, reading.frameLimit) == State::Good);
    // Nothing that would allow less than there is now can come next: then the two work side by side, and the number of
    // the other says nothing about what would follow.
    std::erase_if(others, [&](const Ceiling& other) {
      return other.fps <= 1000.0 / frame;
    });
    if (const auto lowest = std::ranges::min_element(others, {}, &Ceiling::fps); lowest != others.end()) {
      cause.next = lowest->words;
    }
    return cause;
  }

  Cause SpeedCause(
    const Reading& reading,
    const Words& say
  )
  {
    Cause cause;
    if (!reading.speed) {
      return cause;
    }
    const auto times = [most = std::max(kMostSpeed, reading.speedTarget)](const double speed) {
      return Tenths(std::min(speed, most)) + "x";
    };
    std::vector<Player> slowest = reading.scene.players;
    std::ranges::stable_sort(slowest, {}, &Player::speed);
    const auto name = [&](const Player& player) {
      return player.here ? say("This computer") : player.name;
    };
    const auto reach = [&](const Player& player) {
      return say.Filled("Up to {1} ({2})", {times(player.speed), player.here ? say("this computer") : player.name});
    };

    if (StateOf(*reading.speed, reading.speedTarget) == State::Good) {
      cause.by = say("Chosen game speed");
      cause.reason = say.Filled("Set to {1}", {times(reading.speedTarget)});
      if (!slowest.empty()) {
        cause.next = reach(slowest.front());
      }
      return cause;
    }
    cause.good = false;

    // The game asks each computer what it can hold and takes the lowest answer (CClientManagerImpl).
    // Slower still than that computer could: then something else holds the game, which the next lines look for.
    if (
      !slowest.empty() && StateOf(slowest.front().speed, reading.speedTarget) != State::Good &&
      StateOf(*reading.speed, slowest.front().speed) == State::Good
    ) {
      cause.by = name(slowest.front());
      cause.reason = say.Filled("Reaches {1} at most", {times(slowest.front().speed)});
      if (slowest.size() > 1) {
        cause.next = reach(slowest[1]);
      }
      return cause;
    }
    double all = 0.0;
    std::size_t counted = 0;
    for (const Tick& tick : reading.scene.ticks) {
      if (tick.age <= History::kSeconds) {
        all += tick.ms;
        ++counted;
      }
    }
    const double room = 100.0 / reading.speedTarget;
    if (counted != 0 && all / static_cast<double>(counted) >= room * kWorkTooLate) {
      cause.by = say("This computer");
      cause.reason =
        say.Filled("A step takes {1} ms, {2} are allowed", {Whole(all / static_cast<double>(counted)), Whole(room)});
      return cause;
    }
    if (!reading.scene.net.waitsFor.empty()) {
      cause.by = say.Filled("Waits for {1}", {reading.scene.net.waitsFor});
      cause.reason = say(
        reading.scene.net.last.wait == Wait::Readiness ? "Not ready yet"
          : reading.scene.net.last.wait == Wait::Data  ? "Orders have not arrived"
                                                       : "No answer yet"
      );
      return cause;
    }
    cause.by = say("Unknown");
    return cause;
  }

  const char* NameOf(
    const Page page
  ) noexcept
  {
    switch (page) {
    case Page::Overview:
      return "Overview";
    case Page::Graphics:
      return "Graphics";
    case Page::Cpu:
      return "CPU";
    case Page::Simulation:
      return "Simulation";
    case Page::Network:
      return "Network";
    }
    return "";
  }

  namespace
  {
    constexpr const char* kNone = "-";

    void AddFrames(
      std::vector<Row>& rows,
      const Reading& reading,
      const Words& say
    )
    {
      Row fps{.label = "FPS", .number = reading.fps ? Whole(*reading.fps) : kNone};
      // While the display holds the frames back, the limit is not what they are to reach.
      if (reading.fps && reading.frameLimit > 0.0 && reading.limit != Limit::Display) {
        fps.whole = "/ " + Whole(reading.frameLimit);
        fps.share = std::min(1.0, *reading.fps / reading.frameLimit);
        fps.state = StateOf(*reading.fps, reading.frameLimit);
      }
      rows.push_back(std::move(fps));
      rows.push_back({.label = say("1% low"), .number = reading.fpsLow ? Whole(*reading.fpsLow) : kNone});
      if (reading.displayedFps) {
        rows.push_back({.label = say("Displayed FPS"), .number = Whole(*reading.displayedFps)});
      }
    }

    void AddSpeed(
      std::vector<Row>& rows,
      const Reading& reading,
      const Words& say
    )
    {
      Row speed{.label = say("Sim speed"), .number = kNone, .unit = "%", .frozen = reading.paused};
      // A share of what the players have set: 100 % is "as asked", also in a game that is set to run faster.
      speed.whole = "/ " + Tenths(reading.speedTarget) + "x";
      if (reading.speed && reading.speedTarget > 0.0) {
        const double share = *reading.speed / reading.speedTarget;
        // The clock of a game that keeps up goes a hundredth or two to and fro, which is no news to anybody.
        speed.number = std::abs(share - 1.0) <= 0.02 ? "100" : Whole(share * 100.0);
        speed.whole = Tenths(*reading.speed) + " " + speed.whole;
        speed.share = std::clamp(share, 0.0, 1.0);
        speed.state = StateOf(*reading.speed, reading.speedTarget);
      }
      if (reading.paused) {
        speed.label = say(reading.over ? "Ended at" : "Paused at");
      }
      rows.push_back(std::move(speed));
    }

    void AddProcessor(
      std::vector<Row>& rows,
      const Reading& reading,
      const Words& say
    )
    {
      // The load of the whole processor, as the system's own monitor shows it. A game fills few of many cores, and its
      // share of them all alone reads as if the processor had nothing to do.
      const std::optional<double> share = reading.allShare ? reading.allShare : reading.cpuShare;
      if (!share) {
        return;
      }
      Row row{.label = "CPU", .number = Whole(*share * 100.0), .unit = "%", .share = share};
      if (reading.cpuCores) {
        row.whole = reading.allShare ? say.Filled("game {1} cores", {Tenths(*reading.cpuCores)})
                                     : say.Filled("{1} / {2} cores", {Tenths(*reading.cpuCores), Whole(reading.cores)});
      }
      rows.push_back(std::move(row));
    }

    void AddCard(
      std::vector<Row>& rows,
      const Reading& reading
    )
    {
      if (reading.gpuShare) {
        Row gpu{.label = "GPU", .number = Whole(*reading.gpuShare * 100.0), .unit = "%", .share = reading.gpuShare};
        gpu.whole =
          reading.frameMs ? Text("%.1f / %.1f ms", *reading.gpuMs, *reading.frameMs) : Text("%.1f ms", *reading.gpuMs);
        rows.push_back(std::move(gpu));
      }
    }

    void AddMemory(
      std::vector<Row>& rows,
      const char* const label,
      const std::uint64_t used,
      const std::uint64_t total,
      const Words& say
    )
    {
      Row row{.label = say(label), .number = Grouped(used / kMegabyte), .unit = "MB"};
      if (total != 0) {
        row.whole = "/ " + Grouped(total / kMegabyte);
        row.share = std::min(1.0, static_cast<double>(used) / static_cast<double>(total));
        // Nearly full memory is what makes a game stand still for a moment, again and again.
        row.state = *row.share >= 0.95 ? State::VeryLow : *row.share >= 0.9 ? State::Low : State::Plain;
      }
      rows.push_back(std::move(row));
    }

    void AddCause(
      std::vector<Row>& rows,
      const Cause& cause,
      const Words& say
    )
    {
      const State state = cause.good ? State::Plain : State::Low;
      rows.push_back({.label = say("Limited by"), .words = cause.by.empty() ? kNone : cause.by, .state = state});
      if (!cause.reason.empty()) {
        rows.push_back({.label = say("Reason"), .words = cause.reason});
      }
      if (!cause.next.empty()) {
        rows.push_back({.label = say("Without it"), .words = cause.next});
      }
    }

    /**
     * Calls `add`, and lets a line stand above the first row that it added.
     */
    template <typename Add>
    void Group(
      std::vector<Row>& rows,
      const Add& add
    )
    {
      const std::size_t first = rows.size();
      add();
      if (first != 0 && first < rows.size()) {
        rows[first].group = true;
      }
    }

    void Overview(
      std::vector<Row>& rows,
      const Reading& reading,
      const Words& say
    )
    {
      AddFrames(rows, reading, say);
      Group(rows, [&] {
        if (reading.inGame) {
          AddSpeed(rows, reading, say);
        }
      });
      Group(rows, [&] {
        AddProcessor(rows, reading, say);
        AddCard(rows, reading);
        if (reading.memory != 0) {
          AddMemory(rows, "RAM", reading.memory, reading.memoryTotal, say);
        }
        if (reading.videoMemory) {
          AddMemory(rows, "VRAM", *reading.videoMemory, reading.videoMemoryTotal, say);
        }
      });
      Group(rows, [&] {
        AddCause(rows, PictureCause(reading, say), say);
      });
    }

    void Graphics(
      std::vector<Row>& rows,
      const Reading& reading,
      const Words& say
    )
    {
      const Scene& scene = reading.scene;
      AddFrames(rows, reading, say);
      const double target = reading.frameLimit > 0.0 ? 1000.0 / reading.frameLimit : 0.0;
      rows.push_back(
        {.label = say("Frame time"),
         .number = Whole(reading.longestMs),
         .unit = "ms",
         .graph = TimesGraph(reading.longest, target, kFrameLate, kFrameMissing)}
      );
      Group(rows, [&] {
        AddCard(rows, reading);
        if (reading.videoMemory) {
          AddMemory(rows, "VRAM", *reading.videoMemory, reading.videoMemoryTotal, say);
        }
      });
      Group(rows, [&] {
        const auto size = [&](const double share) {
          return Text("%.0f \u00d7 %.0f", std::round(scene.width * share), std::round(scene.height * share));
        };
        rows.push_back({.label = say("Resolution"), .words = size(1.0)});
        rows.push_back(
          {.label = say("3D resolution"), .words = size(scene.worldShare) + Text(", %.0f %%", scene.worldShare * 100.0)}
        );
        rows.push_back({.label = say("Draw calls"), .number = Grouped(scene.drawCalls)});
        rows.push_back({.label = say("Triangles"), .number = Grouped(scene.triangles)});
      });
      Group(rows, [&] {
        rows.push_back({.label = say("Renderer"), .words = scene.renderer.empty() ? kNone : scene.renderer});
        rows.push_back({.label = say("Vertical sync"), .words = say(scene.vsync ? "On" : "Off")});
        AddCause(rows, PictureCause(reading, say), say);
      });
    }

    void Processor(
      std::vector<Row>& rows,
      const Reading& reading,
      const Words& say
    )
    {
      const auto share = [&](const char* const label, const double of, const State state) {
        rows.push_back(
          {.label = say(label),
           .number = Whole(of * 100.0),
           .unit = "%",
           .whole =
             say.Filled("{1} / {2} cores", {Tenths(of * static_cast<double>(reading.cores)), Whole(reading.cores)}),
           .share = of,
           .state = state}
        );
      };
      const Filled filled = WhoFills(reading);
      // A row whose number the system does not tell is left out, and none is called by another one's name.
      if (reading.cpuShare) {
        share("This game", *reading.cpuShare, filled == Filled::GameEverywhere ? State::VeryLow : State::Plain);
      }
      if (reading.othersShare) {
        share("Other programs", *reading.othersShare, filled == Filled::OtherPrograms ? State::VeryLow : State::Plain);
      } else if (reading.allShare && !reading.cpuShare) {
        share("All programs", *reading.allShare, State::Plain);
      }
      for (const platform::processors::Kind& kind : reading.scene.kinds) {
        Row row{.label = say(kind.name)};
        for (const std::size_t index : kind.members) {
          row.cells.push_back(index < reading.processors.size() ? reading.processors[index] : 0.0);
        }
        if (!reading.processors.empty()) {
          rows.push_back(std::move(row));
        }
      }
      {
        Row row{.label = say("Filled by"), .words = say("Nothing")};
        if (filled == Filled::OtherPrograms) {
          row.words = say("Other programs");
          row.state = State::VeryLow;
        } else if (filled == Filled::GameEverywhere) {
          row.words = say("This game, all cores");
          row.state = State::Low;
        } else if (filled == Filled::GameOneThread) {
          row.words = say("This game, one thread");
          row.state = State::Low;
        }
        rows.push_back(std::move(row));
      }
      const double frame = reading.frameMs.value_or(0.0);
      const auto part = [&](const char* const label, const double ms) {
        Row row{.label = say(label), .number = Tenths(ms), .unit = "ms"};
        if (frame > 0.0) {
          row.share = std::clamp(ms / frame, 0.0, 1.0);
          row.whole = Whole(*row.share * 100.0) + " %";
        }
        rows.push_back(std::move(row));
      };
      Group(rows, [&] {
        rows.push_back({.label = say("Frame time"), .number = reading.frameMs ? Tenths(frame) : kNone, .unit = "ms"});
        rows.push_back(
          {.label = say("Longest"), .number = Tenths(reading.longestMs), .unit = "ms", .whole = say("in 10 s")}
        );
      });
      // Without the waits the rest of a frame is not the work.
      if (reading.waitsTold) {
        Group(rows, [&] {
          // Without a limit there is nothing that the work may take, so a peak is held against the usual work.
          const bool limited = reading.frameLimit > 0.0;
          rows.push_back(
            {.label = say("Work, longest"),
             .number = Tenths(reading.longestWorkMs),
             .unit = "ms",
             .graph = TimesGraph(
               reading.longestWork,
               limited ? 1000.0 / reading.frameLimit : 0.0,
               limited ? kWorkLate : kFrameLate,
               limited ? kWorkTooLate : kFrameMissing
             )}
          );
        });
        Group(rows, [&] {
          part("Work", reading.workMs);
          part("Wait for limit", reading.limitWaitMs);
          part("Wait for display", reading.displayWaitMs);
          part("Wait for GPU", reading.cardWaitMs);
        });
      }
      Group(rows, [&] {
        AddCause(rows, PictureCause(reading, say), say);
      });
    }

    void Simulation(
      std::vector<Row>& rows,
      const Reading& reading,
      const Words& say
    )
    {
      if (!reading.inGame) {
        rows.push_back({.label = say("Sim speed"), .words = say("The game has not begun")});
        return;
      }
      AddSpeed(rows, reading, say);
      const std::size_t cause = rows.size();
      AddCause(rows, SpeedCause(reading, say), say);
      for (std::size_t index = cause; index < rows.size(); ++index) {
        rows[index].frozen = reading.paused;
      }
      Graph speeds{.target = 1.0, .top = 1.25};
      for (const float share : reading.speeds) {
        speeds.columns.push_back({share, share > 0.0f ? StateOf(share, 1.0) : State::Plain});
      }
      rows.push_back({.label = say("Last 10 s"), .graph = std::move(speeds), .frozen = reading.paused});
      const std::vector<Tick>& ticks = reading.scene.ticks;
      if (!ticks.empty()) {
        // The time that a step may take before the game falls behind the speed that the players asked for.
        const double room = 100.0 / reading.speedTarget;
        const auto tick = [&](const char* const label, const double ms) {
          rows.push_back(
            {.label = say(label),
             .number = Tenths(ms),
             .unit = "ms",
             .whole = "/ " + Whole(room) + " ms",
             .share = std::clamp(ms / room, 0.0, 1.0),
             .state = ms >= room * kWorkTooLate ? State::VeryLow
               : ms >= room * kWorkLate         ? State::Low
                                                : State::Plain,
             .frozen = reading.paused}
          );
        };
        Group(rows, [&] {
          double all = 0.0;
          float most = 0.0f;
          std::vector<float> longest(kColumns, 0.0f);
          for (const Tick& one : ticks) {
            all += one.ms;
            most = std::max(most, one.ms);
            float& column = longest[ColumnOf(one.age / History::kLowSeconds)];
            column = std::max(column, one.ms);
          }
          tick("Tick", all / static_cast<double>(ticks.size()));
          tick("Longest", most);
          rows.push_back(
            {.label = say("Last 10 s"),
             .graph = TimesGraph(longest, room, kWorkLate, kWorkTooLate),
             .frozen = reading.paused}
          );
        });
      }
      std::vector<Player> players = reading.scene.players;
      // Whoever is first here holds the game back, when somebody does.
      std::ranges::stable_sort(players, {}, &Player::speed);
      constexpr std::size_t kMost = 8;
      players.resize(std::min(players.size(), kMost));
      Group(rows, [&] {
        for (const Player& player : players) {
          rows.push_back(
            {.label = player.name,
             .number = Tenths(std::min(player.speed, kMostSpeed)) + "x",
             .whole = "/ " + Tenths(reading.speedTarget) + "x",
             .state = StateOf(player.speed, reading.speedTarget),
             .longName = true}
          );
        }
      });
    }

    /**
     * The bounds that the game's other network windows have (connglass.lua).
     */
    constexpr double kPingLate = 150.0;
    constexpr double kPingTooLate = 300.0;
    constexpr double kLossSome = 1.0;
    constexpr double kLossMuch = 3.0;

    [[nodiscard]] State PingState(
      const double ms
    ) noexcept
    {
      return ms < 0.0 ? State::Plain : ms < kPingLate ? State::Good : ms < kPingTooLate ? State::Low : State::VeryLow;
    }

    [[nodiscard]] State LossState(
      const double percent
    ) noexcept
    {
      return percent < 0.0    ? State::Plain
        : percent < kLossSome ? State::Good
        : percent < kLossMuch ? State::Low
                              : State::VeryLow;
    }

    void AddServer(
      std::vector<Row>& rows,
      const ServerLink& server,
      const Words& say
    )
    {
      const auto count = [&](const char* const label, const std::uint64_t number, std::string whole = {}) {
        rows.push_back({.label = say(label), .number = Grouped(number), .whole = std::move(whole)});
      };
      Group(rows, [&] {
        count("Late steps", server.lateViews, say.Filled("95 % in {1} ms", {Whole(server.late95Ms)}));
        count("Guessed steps", server.madeUp);
        count("Missing steps", server.missing, say.Filled("{1} s waited", {Tenths(server.waitedSeconds)}));
        count("Catch-ups", server.catchUps);
      });
      Group(rows, [&] {
        rows.push_back({.label = say("Prediction"), .words = say(server.predicts ? "On" : "Off")});
        if (server.predicts) {
          count("Corrections", server.corrections, say.Filled("mean {1}", {Text("%.2f", server.correctionMean)}));
        }
      });
      double all = 0.0;
      for (const ServerLink::Lane& lane : server.lanes) {
        all += lane.bytesPerSecond;
      }
      Group(rows, [&] {
        for (const ServerLink::Lane& lane : server.lanes) {
          rows.push_back(
            {.label = say(lane.name),
             .number = Tenths(lane.bytesPerSecond / 1000.0),
             .unit = "kB/s",
             .share = all > 0.0 ? lane.bytesPerSecond / all : 0.0}
          );
        }
      });
    }

    void Network(
      std::vector<Row>& rows,
      const Reading& reading,
      const Words& say
    )
    {
      std::vector<Player> players;
      for (const Player& player : reading.scene.players) {
        if (!player.here) {
          players.push_back(player);
        }
      }
      const std::optional<ServerLink>& server = reading.scene.server;
      const NetReading& net = reading.scene.net;
      if (!server && players.empty()) {
        rows.push_back({.label = say("Connection"), .words = say("None: nobody else is in this game")});
        return;
      }
      rows.push_back({.label = say("Connection"), .words = say(server ? "Server" : "Player to player")});

      // ---- the way there and back ----
      double longest = server ? server->pingMs : -1.0;
      double lost = server ? server->lossPercent : -1.0;
      for (const Player& player : players) {
        longest = std::max(longest, server ? longest : player.pingMs);
        lost = std::max(lost, server ? lost : player.lossPercent);
      }
      rows.push_back(
        {.label = say(server ? "Ping" : "Longest ping"),
         .number = longest < 0.0 ? kNone : Whole(longest),
         .unit = "ms",
         .whole = longest < 0.0 ? std::string() : say.Filled("jitter {1} ms", {Whole(net.jitterMs)}),
         .state = PingState(longest)}
      );
      Graph pings;
      pings.top = kPingLate;
      for (const NetReading::Column& column : net.columns) {
        pings.columns.push_back({column.pingMs, column.pingMs > 0.0f ? PingState(column.pingMs) : State::Plain});
        pings.top = std::max(pings.top, static_cast<double>(column.pingMs));
      }
      rows.push_back({.label = say("Last 10 s"), .graph = std::move(pings)});
      rows.push_back(
        {.label = say(server ? "Packet loss" : "Largest loss"),
         .number = lost < 0.0 ? kNone : Tenths(lost),
         .unit = "%",
         .state = LossState(lost)}
      );
      if (server) {
        rows.push_back({.label = say("Data"), .number = Tenths(net.bytesPerSecond / 1000.0), .unit = "kB/s"});
        if (server->reconnects != 0) {
          rows.push_back({.label = say("Reconnects"), .number = Whole(server->reconnects)});
        }
      } else {
        rows.push_back(
          net.last.counted
            ? Row{.label = say("Packets"), .number = Whole(net.receivedPerSecond), .unit = "/s", .whole = say.Filled("out {1} /s", {Whole(net.sentPerSecond)})}
            : Row{.label = say("Packets"), .words = kNone}
        );
        rows.push_back(
          net.last.counted ? Row{.label = say("Resends"),
                                 .number = Whole(net.resendsPerSecond),
                                 .unit = "/s",
                                 .whole = say.Filled("copies {1} /s", {Whole(net.copiesPerSecond)})}
                           : Row{.label = say("Resends"), .words = kNone}
        );
      }

      // ---- the steps in hand ----
      Group(rows, [&] {
        if (server) {
          rows.push_back(
            {.label = say("Steps in hand"),
             .number = Tenths(std::max(0.0, net.last.depth)),
             .whole = "/ " + Whole(net.last.target)}
          );
        } else {
          rows.push_back(
            {.label = say("Steps in hand"),
             .number = Whole(net.last.ready),
             .whole = say.Filled("{1} on the way", {Whole(net.last.coming)})}
          );
        }
        Graph steps;
        steps.top = 4.0;
        steps.target = server ? static_cast<double>(net.last.target) : 0.0;
        for (const NetReading::Column& column : net.columns) {
          steps.top = std::max(steps.top, static_cast<double>(column.steps));
        }
        for (const NetReading::Column& column : net.columns) {
          if (column.steps < 0.0f) {
            steps.columns.push_back({});
          } else if (column.waited) {
            // A gap cannot be seen, so the wait stands there as a full red column.
            steps.columns.push_back({static_cast<float>(steps.top), State::VeryLow});
          } else {
            steps.columns.push_back({column.steps, column.steps >= 2.0f ? State::Good : State::Low});
          }
        }
        rows.push_back({.label = say("Last 10 s"), .graph = std::move(steps)});
        Row waits{
          .label = say("Waits"),
          .number = Whole(net.waits),
          .whole = say.Filled("{1} s in all", {Tenths(net.waitedSeconds)})
        };
        if (net.waitsSince > 0.0) {
          waits.number.clear();
          waits.words = net.waitsFor.empty() ? say.Filled("Now, {1} s", {Tenths(net.waitsSince)})
                                             : say.Filled("Now for {1}, {2} s", {net.waitsFor, Tenths(net.waitsSince)});
          waits.state = State::VeryLow;
        }
        rows.push_back(std::move(waits));
      });
      if (server) {
        AddServer(rows, *server, say);
      }

      // ---- the players, the worst link first ----
      std::ranges::stable_sort(players, std::greater{}, &Player::pingMs);
      constexpr std::size_t kMost = 8;
      players.resize(std::min(players.size(), kMost));
      Group(rows, [&] {
        for (const Player& player : players) {
          if (server) {
            continue; // each of them has a link to the server alone, and only the server knows it
          }
          Row row{
            .label = player.name,
            .number = player.pingMs < 0.0 ? kNone : Whole(player.pingMs),
            .unit = "ms",
            .state = PingState(player.pingMs),
            .longName = true
          };
          // One colour for the row: the worse of the two.
          if (player.lossPercent >= 0.0) {
            row.whole = say.Filled("{1} % lost", {Tenths(player.lossPercent)});
            row.state = std::max(row.state, LossState(player.lossPercent));
          }
          if (player.steam) {
            row.whole = row.whole.empty() ? "Steam" : say.Filled("Steam, {1}", {row.whole});
          } else if (player.relayed) {
            row.whole = say.Filled("relay, {1}", {row.whole});
          }
          rows.push_back(std::move(row));
          if (player.behind > 0 || player.resends > 0) {
            rows.push_back(
              {.label = "",
               .whole = say.Filled("{1} behind, {2} resends", {Whole(player.behind), Grouped(player.resends)})}
            );
          }
        }
      });
    }
  } // namespace

  std::vector<Pair> BuildCompact(
    const Reading& reading,
    const Words& say
  )
  {
    std::vector<Row> runs;
    AddFrames(runs, reading, say);
    std::erase_if(runs, [&](const Row& row) {
      return row.label == say("Displayed FPS");
    });
    if (reading.inGame) {
      AddSpeed(runs, reading, say);
    }
    Row limit{
      .label = say("Limited by"), .number = kNone, .state = PictureCause(reading).good ? State::Plain : State::Low
    };
    switch (reading.limit) {
    case Limit::FrameLimit:
      limit.number = say("FPS limit");
      break;
    case Limit::Display:
      limit.number = say("V-Sync");
      break;
    case Limit::Gpu:
      limit.number = "GPU";
      break;
    case Limit::Cpu:
      limit.number = "CPU";
      break;
    case Limit::Unknown:
      break;
    }
    runs.push_back(std::move(limit));

    std::vector<Row> uses;
    AddProcessor(uses, reading, say);
    AddCard(uses, reading);
    if (reading.memory != 0) {
      AddMemory(uses, "RAM", reading.memory, reading.memoryTotal, say);
    }
    if (reading.videoMemory) {
      AddMemory(uses, "VRAM", *reading.videoMemory, reading.videoMemoryTotal, say);
    }

    std::vector<Pair> pairs(std::max(runs.size(), uses.size()));
    for (std::size_t index = 0; index < runs.size(); ++index) {
      pairs[index].left = std::move(runs[index]);
    }
    for (std::size_t index = 0; index < uses.size(); ++index) {
      pairs[index].right = std::move(uses[index]);
    }
    return pairs;
  }

  std::vector<Row> BuildRows(
    const Reading& reading,
    const Page page,
    const Words& say
  )
  {
    std::vector<Row> rows;
    switch (page) {
    case Page::Overview:
      Overview(rows, reading, say);
      break;
    case Page::Graphics:
      Graphics(rows, reading, say);
      break;
    case Page::Cpu:
      Processor(rows, reading, say);
      break;
    case Page::Simulation:
      Simulation(rows, reading, say);
      break;
    case Page::Network:
      Network(rows, reading, say);
      break;
    }
    return rows;
  }
} // namespace moho::perfpanel
