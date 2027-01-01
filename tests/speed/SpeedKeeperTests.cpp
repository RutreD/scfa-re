// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// While a match runs, the client asks the system for the speed of a game (platform/speed, issue #931): the rule, and
// the keeper with requests that stand in for a system's.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "moho/render/FrameLimitRule.h"
#include "platform/speed/SpeedKeeper.h"

namespace
{
  using namespace std::chrono_literals;
  using platform::speed::Keeper;
  using platform::speed::Moment;
  using platform::speed::Need;
  using platform::speed::NeedOf;
  using platform::speed::Request;

  constexpr Moment kPlaying{.playing = true, .here = true};
  constexpr Moment kAwayFromOthers{.playing = true, .others = true};

  /**
   * What happened, in its order, from any thread.
   */
  class Record
  {
  public:
    void Add(
      const std::string& what
    )
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      mAll += what + "\n";
      mChanged.notify_all();
    }

    /**
     * Waits until `text` was added, at most ten seconds.
     */
    [[nodiscard]] bool Has(
      const std::string& text,
      const std::chrono::milliseconds most = 10s
    )
    {
      std::unique_lock<std::mutex> lock(mMutex);
      return mChanged.wait_for(lock, most, [&] {
        return mAll.contains(text);
      });
    }

    [[nodiscard]] std::string All()
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      return mAll;
    }

  private:
    std::mutex mMutex;
    std::condition_variable mChanged;
    std::string mAll;
  };

  struct StandIn final : Request
  {
    StandIn(
      const char* const name,
      const std::shared_ptr<Record>& record,
      const bool gives = true
    )
      : name(name)
      , record(record)
      , gives(gives)
    {}

    const char* Name() const override
    {
      return name;
    }

    Answer Ask(
      const Need& need
    ) override
    {
      record->Add(std::string(name) + " asks" + (need.display ? " display" : "") + (need.others ? " others" : ""));
      return {gives, gives ? "yes" : "no such service"};
    }

    void GiveBack() override
    {
      record->Add(std::string(name) + " gives back");
    }

    void Over() override
    {
      record->Add(std::string(name) + " has no match");
    }

    Answer Look() override
    {
      return stays->load() ? Answer{true, "yes"} : Answer{false, "somebody took it"};
    }

    const char* name;
    std::shared_ptr<Record> record;
    bool gives;
    std::shared_ptr<std::atomic<bool>> stays = std::make_shared<std::atomic<bool>>(true);
  };

  /**
   * Hears the frame rate as well; the keeper never asks it with 0, as on Android.
   */
  struct RateStandIn final : Request
  {
    explicit RateStandIn(
      const std::shared_ptr<Record>& record
    )
      : record(record)
    {}

    const char* Name() const override
    {
      return "rate";
    }

    bool TakesFrameRate() const override
    {
      return true;
    }

    Answer Ask(
      const Need& need
    ) override
    {
      record->Add("rate asks " + std::to_string(static_cast<int>(need.frameRate)));
      mHeld = true;
      return {true, "yes"};
    }

    void GiveBack() override
    {
      record->Add("rate gives back");
      mHeld = false;
    }

    void Over() override
    {
      record->Add("rate has no match");
    }

    Answer Look() override
    {
      return mHeld ? Answer{true, "yes"} : Answer{false, "the game keeps to no rate of its own"};
    }

    std::shared_ptr<Record> record;
    bool mHeld = false;
  };

  /**
   * A request that takes no frame rate, and answers its first ask only when the test lets it.
   */
  struct GatedOther final : Request
  {
    explicit GatedOther(
      const std::shared_ptr<Record>& record
    )
      : record(record)
    {}

    const char* Name() const override
    {
      return "other";
    }

    Answer Ask(
      const Need& need
    ) override
    {
      record->Add("other asks " + std::to_string(static_cast<int>(need.frameRate)));
      (void)record->Has("let other go", 60s);
      record->Add("other answers");
      return {true, "yes"};
    }

    void GiveBack() override
    {
      record->Add("other gives back");
    }

    void Over() override
    {
      record->Add("other has no match");
    }

    Answer Look() override
    {
      record->Add("other looks");
      return {true, "yes"};
    }

    std::shared_ptr<Record> record;
  };

  /**
   * A service that does not answer until the test lets it.
   */
  struct Deaf final : Request
  {
    explicit Deaf(
      const std::shared_ptr<Record>& record
    )
      : record(record)
    {}

    const char* Name() const override
    {
      return "deaf";
    }

    Answer Ask(
      const Need&
    ) override
    {
      record->Add("deaf asks");
      (void)record->Has("let it go", 60s);
      record->Add("deaf answers");
      return {true, "late"};
    }

    void GiveBack() override
    {
      record->Add("deaf gives back");
    }

    Answer Look() override
    {
      return {true, "late"};
    }

    std::shared_ptr<Record> record;
  };

  template <class... Requests>
  [[nodiscard]] Keeper::Setup SetupOf(
    const std::shared_ptr<Record>& record,
    std::unique_ptr<Requests>... requests
  )
  {
    Keeper::Setup setup;
    (setup.requests.push_back(std::move(requests)), ...);
    setup.tell = [record](const std::string& line) {
      record->Add("log: " + line);
    };
    setup.look = 20ms;
    return setup;
  }
} // namespace

TEST(
  SpeedRule,
  AMatchThatThePlayerOrOthersWaitForGetsSpeed
)
{
  EXPECT_EQ(NeedOf(kPlaying), (Need{.speed = true, .display = true, .match = true}));
  EXPECT_EQ(
    NeedOf({.loading = true, .here = true}), (Need{.speed = true, .display = true, .loading = true, .match = true})
  );
  EXPECT_EQ(NeedOf(kAwayFromOthers), (Need{.speed = true, .others = true, .match = true}));
}

TEST(
  SpeedRule,
  NothingIsAskedOtherwise
)
{
  EXPECT_EQ(NeedOf({.here = true}), Need{});
  EXPECT_EQ(NeedOf({.here = true, .others = true}), Need{}) << "a lobby";
  EXPECT_EQ(NeedOf({.playing = true}), Need{.match = true}) << "a replay behind another window";
  EXPECT_EQ(NeedOf({.playing = true, .here = true, .others = true, .saving = true}), Need{.match = true});
}

TEST(
  SpeedKeeper,
  AsksOnceAndGivesBackOnce
)
{
  const auto record = std::make_shared<Record>();
  Keeper keeper(SetupOf(record, std::make_unique<StandIn>("one", record)));
  keeper.Set({.here = true});
  EXPECT_EQ(record->All(), "");
  for (int frame = 0; frame < 100; ++frame) {
    keeper.Set(kPlaying);
  }
  EXPECT_TRUE(record->Has("log: one: held, yes"));
  std::this_thread::sleep_for(100ms); // some looks, which say nothing new
  for (int frame = 0; frame < 100; ++frame) {
    keeper.Set({.here = true});
  }
  EXPECT_TRUE(record->Has("log: one: given back"));
  keeper.Stop(10s);
  EXPECT_EQ(
    record->All(), "one asks display\nlog: one: held, yes\none gives back\none has no match\nlog: one: given back\n"
  );
}

TEST(
  SpeedKeeper,
  TellsARequestThatThePlayerLeftTheWindow
)
{
  const auto record = std::make_shared<Record>();
  Keeper keeper(SetupOf(record, std::make_unique<StandIn>("one", record)));
  keeper.Set({.playing = true, .here = true, .others = true});
  EXPECT_TRUE(record->Has("one asks display others"));
  keeper.Set(kAwayFromOthers);
  EXPECT_TRUE(record->Has("one asks others"));
  EXPECT_FALSE(record->All().contains("gives back"));
}

/**
 * A request keeps in mind what the player ended until the match is over, not until another window is in front.
 */
TEST(
  SpeedKeeper,
  AMatchIsNotOverWhenThePlayerLeavesTheWindow
)
{
  const auto record = std::make_shared<Record>();
  Keeper keeper(SetupOf(record, std::make_unique<StandIn>("one", record)));
  keeper.Set(kPlaying);
  EXPECT_TRUE(record->Has("log: one: held, yes"));
  keeper.Set({.playing = true});
  EXPECT_TRUE(record->Has("log: one: given back"));
  EXPECT_FALSE(record->All().contains("has no match"));
  keeper.Set({.here = true});
  EXPECT_TRUE(record->Has("one has no match"));
}

TEST(
  SpeedKeeper,
  WhatWasNotGivenIsNotGivenBack
)
{
  const auto record = std::make_shared<Record>();
  Keeper keeper(SetupOf(record, std::make_unique<StandIn>("one", record, false)));
  keeper.Set(kPlaying);
  EXPECT_TRUE(record->Has("log: one: not held, no such service"));
  keeper.Set({});
  keeper.Stop(10s);
  EXPECT_FALSE(record->All().contains("gives back"));
}

TEST(
  SpeedKeeper,
  SaysThatSomebodyTookIt
)
{
  const auto record = std::make_shared<Record>();
  auto request = std::make_unique<StandIn>("one", record);
  const std::shared_ptr<std::atomic<bool>> stays = request->stays;
  Keeper keeper(SetupOf(record, std::move(request)));
  keeper.Set(kPlaying);
  EXPECT_TRUE(record->Has("held, yes"));
  stays->store(false);
  EXPECT_TRUE(record->Has("log: one: not held, somebody took it"));
  keeper.Stop(10s);
  EXPECT_FALSE(record->All().contains("gives back"));
}

TEST(
  SpeedKeeper,
  AServiceThatDoesNotAnswerHoldsUpNobody
)
{
  const auto record = std::make_shared<Record>();
  {
    Keeper keeper(SetupOf(record, std::make_unique<Deaf>(record), std::make_unique<StandIn>("one", record)));
    const auto start = std::chrono::steady_clock::now();
    keeper.Set(kPlaying);
    EXPECT_LT(std::chrono::steady_clock::now() - start, 5s);
    EXPECT_TRUE(record->Has("deaf asks"));
    EXPECT_TRUE(record->Has("log: one: held, yes"));
    keeper.Stop(200ms);
    EXPECT_LT(std::chrono::steady_clock::now() - start, 15s);
    EXPECT_TRUE(record->Has("one gives back"));
  }
  record->Add("let it go");
  EXPECT_TRUE(record->Has("deaf gives back")) << "the thread that was left behind ends in order";
  EXPECT_FALSE(record->All().contains("log: deaf")) << "and says nothing after the end of the log";
}

TEST(
  SpeedKeeper,
  NothingIsAskedAfterTheEnd
)
{
  const auto record = std::make_shared<Record>();
  Keeper keeper(SetupOf(record, std::make_unique<StandIn>("one", record)));
  keeper.Stop(10s);
  keeper.Set(kPlaying);
  EXPECT_FALSE(record->Has("asks", 100ms));
}

TEST(
  SpeedKeeper,
  AComputerThatSavesPowerIsAskedForNothing
)
{
  const auto record = std::make_shared<Record>();
  const auto saves = std::make_shared<std::atomic<bool>>(true);
  Keeper::Setup setup = SetupOf(record, std::make_unique<StandIn>("one", record));
  setup.saverWait = 60s;
  setup.savesPower = [saves, record] {
    record->Add("looks at the saver");
    return saves->load();
  };
  Keeper keeper(std::move(setup));
  keeper.Set({.here = true});
  EXPECT_FALSE(record->Has("looks", 100ms)) << "outside a match nobody asks";

  const auto frames = [&](const std::string& until) {
    for (int frame = 0; frame < 1000 && !record->All().contains(until); ++frame) {
      keeper.Set(kPlaying);
      std::this_thread::sleep_for(10ms);
    }
    return record->All().contains(until);
  };
  keeper.Set(kPlaying);
  EXPECT_TRUE(record->Has("looks at the saver"));
  for (int frame = 0; frame < 20; ++frame) {
    keeper.Set(kPlaying);
    std::this_thread::sleep_for(5ms);
  }
  EXPECT_FALSE(record->All().contains("one asks"));
  saves->store(false);
  EXPECT_TRUE(frames("log: one: held"));
  saves->store(true);
  EXPECT_TRUE(frames("log: one: given back"));
}

TEST(
  SpeedKeeper,
  APowerSaverThatDoesNotAnswerIsNone
)
{
  const auto record = std::make_shared<Record>();
  Keeper::Setup setup = SetupOf(record, std::make_unique<StandIn>("one", record));
  setup.saverWait = 50ms;
  setup.savesPower = [record] {
    (void)record->Has("let it go", 60s);
    return true;
  };
  {
    Keeper keeper(std::move(setup));
    keeper.Set(kPlaying);
    EXPECT_EQ(record->All(), "");
    std::this_thread::sleep_for(100ms);
    keeper.Set(kPlaying);
    EXPECT_TRUE(record->Has("log: one: held, yes"));
  }
  record->Add("let it go");
}

TEST(
  SpeedRule,
  TheFrameRateCountsWhileThePlayerIsHere
)
{
  EXPECT_EQ(NeedOf({.playing = true, .here = true, .others = true, .frameRate = 60.0f}).frameRate, 60.0f);
  EXPECT_EQ(NeedOf({.playing = true, .others = true, .frameRate = 60.0f}).frameRate, 0.0f);
  EXPECT_EQ(NeedOf({.playing = true, .here = true, .saving = true, .frameRate = 60.0f}).frameRate, 0.0f);
  EXPECT_EQ(NeedOf({.here = true, .frameRate = 60.0f}), Need{}) << "a menu";
  EXPECT_EQ(NeedOf({.loading = true, .here = true, .frameRate = 60.0f}).frameRate, 0.0f)
    << "a match that loads, or the battle behind the launcher";
}

TEST(
  SpeedRule,
  OnlyAFixedLimitIsTold
)
{
  using moho::framelimit::FixedLimitOf;
  EXPECT_FLOAT_EQ(FixedLimitOf(1, 0.0f), 30.0f) << "the player's own 30";
  EXPECT_FLOAT_EQ(FixedLimitOf(2, 0.0f), 60.0f);
  EXPECT_FLOAT_EQ(FixedLimitOf(3, 0.0f), 90.0f);
  EXPECT_FLOAT_EQ(FixedLimitOf(13, 0.0f), 100.0f);
  for (const int displayLevel : {9, 10, 11, 12}) {
    EXPECT_FLOAT_EQ(FixedLimitOf(displayLevel, 0.0f), 0.0f) << displayLevel;
  }
  EXPECT_FLOAT_EQ(FixedLimitOf(-1, 0.0f), 0.0f) << "no limit";
  EXPECT_FLOAT_EQ(FixedLimitOf(0, 0.0f), 0.0f) << "no limit set yet";
  EXPECT_FLOAT_EQ(FixedLimitOf(9, 45.0f), 45.0f) << "an exact limit wins over a display level";
  EXPECT_FLOAT_EQ(FixedLimitOf(2, 20000.0f), 10000.0f);
  EXPECT_FLOAT_EQ(FixedLimitOf(9, std::numeric_limits<float>::quiet_NaN()), 0.0f);
  EXPECT_FLOAT_EQ(FixedLimitOf(2, std::numeric_limits<float>::infinity()), 60.0f);
  EXPECT_FLOAT_EQ(FixedLimitOf(2, -5.0f), 60.0f);
}

TEST(
  SpeedRule,
  NoFixedLimitIsToldWhileSavingOrBenchmarking
)
{
  using moho::framelimit::FixedLimitOf;
  EXPECT_FLOAT_EQ(FixedLimitOf(2, 0.0f, false, false), 60.0f) << "neither gate";
  EXPECT_FLOAT_EQ(FixedLimitOf(2, 0.0f, true, false), 0.0f) << "saving power alone";
  EXPECT_FLOAT_EQ(FixedLimitOf(2, 0.0f, false, true), 0.0f) << "a benchmark alone";
  EXPECT_FLOAT_EQ(FixedLimitOf(2, 0.0f, true, true), 0.0f) << "both gates";
}

TEST(
  SpeedKeeper,
  ANewFrameRateIsOnlyForTheRequestThatTakesIt
)
{
  const auto record = std::make_shared<Record>();
  // The request that takes the rate first: the dispatch decides, not the order. The other request is held in its
  // first ask while the rate changes, so its worker must process that change before it next looks.
  Keeper keeper(SetupOf(record, std::make_unique<RateStandIn>(record), std::make_unique<GatedOther>(record)));
  EXPECT_TRUE(keeper.TakesFrameRate());
  Moment moment = kPlaying;
  moment.frameRate = 60.0f;
  keeper.Set(moment);
  EXPECT_TRUE(record->Has("other asks 0")) << record->All();
  EXPECT_TRUE(record->Has("rate asks 60"));
  moment.frameRate = 30.0f;
  keeper.Set(moment);
  EXPECT_TRUE(record->Has("rate asks 30"));
  record->Add("let other go");
  EXPECT_TRUE(record->Has("other looks")) << record->All();
  keeper.Stop(10s);
  const std::string all = record->All();
  EXPECT_FALSE(all.contains("other asks 60")) << all;
  EXPECT_FALSE(all.contains("other asks 30")) << all;
  EXPECT_EQ(all.find("other asks"), all.rfind("other asks")) << all;
}

TEST(
  SpeedKeeper,
  NoFrameRateIsTakenWhenNoRequestTakesIt
)
{
  const auto record = std::make_shared<Record>();
  Keeper keeper(SetupOf(record, std::make_unique<StandIn>("one", record)));
  EXPECT_FALSE(keeper.TakesFrameRate());
}

TEST(
  SpeedKeeper,
  PowerSavingEndsTheFrameRate
)
{
  const auto record = std::make_shared<Record>();
  const auto saves = std::make_shared<std::atomic<bool>>(false);
  Keeper::Setup setup = SetupOf(record, std::make_unique<RateStandIn>(record));
  setup.saverWait = 60s;
  setup.savesPower = [saves, record] {
    record->Add("looks at the saver");
    return saves->load();
  };
  Keeper keeper(std::move(setup));
  Moment moment = kPlaying;
  moment.frameRate = 60.0f;
  const auto frames = [&](const std::string& until) {
    for (int frame = 0; frame < 1000 && !record->All().contains(until); ++frame) {
      keeper.Set(moment);
      std::this_thread::sleep_for(10ms);
    }
    return record->All().contains(until);
  };
  EXPECT_TRUE(frames("rate asks 60"));
  saves->store(true);
  EXPECT_TRUE(frames("rate gives back")) << record->All();
  keeper.Stop(10s);
  EXPECT_FALSE(record->All().contains("rate asks 0")) << record->All();
}

TEST(
  SpeedKeeper,
  NoFixedLimitTellsNoFrameRate
)
{
  const auto record = std::make_shared<Record>();
  Keeper keeper(SetupOf(record, std::make_unique<RateStandIn>(record)));
  Moment moment = kPlaying;
  keeper.Set(moment);
  EXPECT_TRUE(record->Has("log: rate: not held, the game keeps to no rate of its own")) << record->All();
  EXPECT_FALSE(record->All().contains("rate asks 0")) << record->All();
  moment.frameRate = 60.0f;
  keeper.Set(moment);
  EXPECT_TRUE(record->Has("rate asks 60"));
  EXPECT_TRUE(record->Has("log: rate: held, yes"));
  moment.frameRate = 0.0f;
  keeper.Set(moment);
  EXPECT_TRUE(record->Has("rate gives back")) << record->All();
  const auto notHeldCount = [&] {
    const std::string all = record->All();
    const std::string text = "log: rate: not held";
    int count = 0;
    for (std::size_t at = all.find(text); at != std::string::npos; at = all.find(text, at + text.size())) {
      ++count;
    }
    return count;
  };
  for (int frame = 0; frame < 1000 && notHeldCount() < 2; ++frame) {
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_GE(notHeldCount(), 2) << record->All();
  keeper.Stop(10s);
  EXPECT_FALSE(record->All().contains("rate asks 0")) << record->All();
}

TEST(
  SpeedKeeper,
  TheEndOfAMatchGivesBackTheFrameRate
)
{
  const auto record = std::make_shared<Record>();
  Keeper keeper(SetupOf(record, std::make_unique<RateStandIn>(record)));
  Moment moment = kPlaying;
  moment.frameRate = 60.0f;
  keeper.Set(moment);
  EXPECT_TRUE(record->Has("rate asks 60"));
  EXPECT_TRUE(record->Has("log: rate: held, yes"));
  keeper.Set({.here = true});
  EXPECT_TRUE(record->Has("rate gives back"));
  EXPECT_TRUE(record->Has("rate has no match"));
  keeper.Stop(10s);
}
