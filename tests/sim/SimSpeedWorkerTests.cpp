// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The thread behind the lobby's sim-speed predictions (headless/SimSpeedWorker.h, issue #779): a quick answer first,
// its exact figures after it, and a newer question before those. The predictions are made up here.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "headless/SimProbe.h"
#include "headless/SimSpeedWorker.h"

namespace
{
  using scfa::headless::SimSpeedWorker;
  using scfa::headless::SSimSpeedAnswer;
  using scfa::headless::SSimSpeedGamePrediction;
  using scfa::headless::SSimSpeedMakers;
  using scfa::headless::SSimSpeedQuestion;

  SSimSpeedQuestion Question(
    const int players,
    std::vector<std::string> curves = {}
  )
  {
    SSimSpeedQuestion question;
    question.compact = true;
    question.game.players = players;
    question.curves = std::move(curves);
    return question;
  }

  template <typename TDone>
  [[nodiscard]] bool Until(
    const TDone& done
  )
  {
    for (int i = 0; i < 10000; ++i) {
      if (done()) {
        return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
  }

  /**
   * Makes predictions whose p99 is the player count: negative while an estimate.
   */
  struct SMade
  {
    std::atomic<int> quick{0};
    std::atomic<int> exact{0};
    std::atomic<int> stopped{0};
    std::atomic<bool> hold{false}; // the exact figures wait for `stop` or for this to end
    std::atomic<bool> holdQuick{false};
    std::atomic<bool> failQuick{false};
    std::atomic<bool> failExact{false};
    std::atomic<bool> refuse{false}; // the system gives no thread
    bool estimates = true;
    std::mutex lock;
    std::vector<std::string> warned;

    SSimSpeedMakers Makers()
    {
      SSimSpeedMakers makers;
      makers.predict = [this](const SSimSpeedQuestion& question, const SSimSpeedMakers::Curves& curves) {
        ++quick;
        (void)Until([this] {
          return !holdQuick;
        });
        if (failQuick) {
          throw std::runtime_error("quick");
        }
        SSimSpeedGamePrediction made;
        made.players.resize(curves.size());
        made.estimates = estimates;
        made.game.p99Ms = estimates ? -question.game.players : question.game.players;
        return made;
      };
      makers.finish = [this](
                        const SSimSpeedQuestion& question,
                        const SSimSpeedMakers::Curves&,
                        const SSimSpeedGamePrediction& first,
                        const std::function<bool()>& stop
                      ) -> std::optional<SSimSpeedGamePrediction> {
        while (hold) {
          if (stop()) {
            ++stopped;
            return std::nullopt;
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (failExact) {
          throw std::runtime_error("exact");
        }
        ++exact;
        SSimSpeedGamePrediction made = first;
        made.estimates = false;
        made.game.p99Ms = question.game.players;
        return made;
      };
      makers.warn = [this](const std::string& what) {
        const std::lock_guard<std::mutex> guard(lock);
        warned.push_back(what);
      };
      makers.beforeStart = [this] {
        if (refuse) {
          throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
        }
      };
      return makers;
    }
  };

  TEST(
    SimSpeedWorker,
    AQuickAnswerComesFirstAndItsExactFiguresLater
  )
  {
    SMade made;
    made.hold = true;
    SimSpeedWorker worker(made.Makers());
    EXPECT_FALSE(worker.Working());
    EXPECT_FALSE(worker.Ask(Question(4)).has_value());
    ASSERT_TRUE(Until([&] {
      return !worker.Answering();
    }));
    const std::optional<SSimSpeedAnswer> first = worker.Ask(Question(4));
    ASSERT_TRUE(first.has_value());
    EXPECT_TRUE(first->finishing);
    EXPECT_TRUE(first->prediction.estimates);
    EXPECT_EQ(first->prediction.game.p99Ms, -4.0);
    EXPECT_TRUE(worker.Working()) << "the exact figures are still to come";
    made.hold = false;
    ASSERT_TRUE(Until([&] {
      return !worker.Working();
    }));
    const std::optional<SSimSpeedAnswer> second = worker.Ask(Question(4));
    ASSERT_TRUE(second.has_value());
    EXPECT_FALSE(second->finishing);
    EXPECT_FALSE(second->prediction.estimates);
    EXPECT_EQ(second->prediction.game.p99Ms, 4.0);
    EXPECT_FALSE(worker.Working()) << "nothing is left to do";
    EXPECT_EQ(made.quick, 1);
    EXPECT_EQ(made.exact, 1);
  }

  TEST(
    SimSpeedWorker,
    ANewerQuestionComesBeforeTheExactFiguresOfAnOlderOne
  )
  {
    SMade made;
    made.hold = true;
    SimSpeedWorker worker(made.Makers());
    (void)worker.Ask(Question(4));
    ASSERT_TRUE(Until([&] {
      return worker.Ask(Question(4)).has_value();
    }));
    ASSERT_TRUE(
      Until([&] {
      return worker.Ask(Question(8)).has_value();
    })
    ) << "the older question's second part never ends by itself";
    EXPECT_EQ(made.stopped, 1);
    made.hold = false;
    ASSERT_TRUE(Until([&] {
      return !worker.Working();
    }));
    EXPECT_FALSE(worker.Ask(Question(8))->finishing);
    // The older one is finished once it is asked again, from the answer it has.
    const std::optional<SSimSpeedAnswer> older = worker.Ask(Question(4));
    ASSERT_TRUE(older.has_value());
    EXPECT_TRUE(older->finishing);
    ASSERT_TRUE(Until([&] {
      return !worker.Working();
    }));
    EXPECT_FALSE(worker.Ask(Question(4))->finishing);
    EXPECT_EQ(worker.Ask(Question(4))->prediction.game.p99Ms, 4.0);
    EXPECT_EQ(made.quick, 2);
    EXPECT_EQ(made.exact, 2);
  }

  TEST(
    SimSpeedWorker,
    OnlyTheNewestWaitingQuestionIsAnswered
  )
  {
    SMade made;
    made.holdQuick = true;
    SimSpeedWorker worker(made.Makers());
    EXPECT_FALSE(worker.Ask(Question(2)).has_value());
    ASSERT_TRUE(Until([&] {
      return made.quick == 1;
    }));
    for (const int players : {3, 4, 5, 5, 2}) {
      EXPECT_FALSE(worker.Ask(Question(players)).has_value()); // 2 is being answered already
    }
    EXPECT_TRUE(worker.Answering());
    made.holdQuick = false;
    ASSERT_TRUE(Until([&] {
      return !worker.Working();
    }));
    EXPECT_EQ(made.quick, 2);
    EXPECT_TRUE(worker.Ask(Question(2)).has_value());
    EXPECT_TRUE(worker.Ask(Question(5)).has_value());
  }

  TEST(
    SimSpeedWorker,
    ExactFiguresThatFailLeaveTheEstimatesAndAreNotTriedAgain
  )
  {
    SMade made;
    made.failExact = true;
    SimSpeedWorker worker(made.Makers());
    (void)worker.Ask(Question(4));
    ASSERT_TRUE(Until([&] {
      return !worker.Working();
    }));
    for (int i = 0; i < 3; ++i) {
      const std::optional<SSimSpeedAnswer> answer = worker.Ask(Question(4));
      ASSERT_TRUE(answer.has_value());
      EXPECT_FALSE(answer->finishing) << "the lobby would wait for good";
      EXPECT_TRUE(answer->prediction.estimates) << "nor may it show them as exact";
      EXPECT_FALSE(worker.Working());
    }
    ASSERT_EQ(made.warned.size(), 1u);
    EXPECT_EQ(made.warned[0], "the prediction keeps its estimates: exact");
  }

  TEST(
    SimSpeedWorker,
    AFailedAnswerIsTriedAgainWhenAsked
  )
  {
    SMade made;
    made.failQuick = true;
    SimSpeedWorker worker(made.Makers());
    (void)worker.Ask(Question(4));
    ASSERT_TRUE(Until([&] {
      return !worker.Working();
    }));
    EXPECT_FALSE(worker.Answering());
    ASSERT_EQ(made.warned.size(), 1u);
    EXPECT_EQ(made.warned[0], "no prediction: quick");
    made.failQuick = false;
    EXPECT_FALSE(worker.Ask(Question(4)).has_value());
    EXPECT_TRUE(Until([&] {
      return worker.Ask(Question(4)).has_value();
    }));
  }

  TEST(
    SimSpeedWorker,
    ARefusedThreadIsHeardOfAndTheNextAskTriesAgain
  )
  {
    SMade made;
    made.refuse = true;
    SimSpeedWorker worker(made.Makers());
    for (int i = 0; i < 3; ++i) {
      EXPECT_THROW((void)worker.Ask(Question(4)), std::system_error);
      EXPECT_FALSE(worker.Answering()) << "nothing is on its way, so nothing may be waited for";
      EXPECT_FALSE(worker.Working());
    }
    EXPECT_EQ(made.quick, 0);
    made.refuse = false;
    EXPECT_FALSE(worker.Ask(Question(4)).has_value());
    ASSERT_TRUE(Until([&] {
      const std::optional<SSimSpeedAnswer> answer = worker.Ask(Question(4));
      return answer && !answer->finishing;
    }));
    EXPECT_EQ(worker.Ask(Question(4))->prediction.game.p99Ms, 4.0);
  }

  TEST(
    SimSpeedWorker,
    ExactFiguresARefusedThreadLeavesOutComeWithALaterAsk
  )
  {
    SMade made;
    made.hold = true;
    SimSpeedWorker worker(made.Makers());
    (void)worker.Ask(Question(4));
    ASSERT_TRUE(Until([&] {
      return worker.Ask(Question(4)).has_value();
    }));
    ASSERT_TRUE(Until([&] {
      return worker.Ask(Question(8)).has_value(); // the first one's exact figures give way
    }));
    made.hold = false;
    ASSERT_TRUE(Until([&] {
      return !worker.Working();
    }));
    made.refuse = true;
    const std::optional<SSimSpeedAnswer> older = worker.Ask(Question(4));
    ASSERT_TRUE(older.has_value());
    EXPECT_TRUE(older->finishing);
    EXPECT_FALSE(older->refused.empty()) << "the lobby would wait for a thread that never started";
    EXPECT_FALSE(worker.Working());
    EXPECT_TRUE(older->prediction.estimates);
    EXPECT_EQ(older->prediction.game.p99Ms, -4.0);
    made.refuse = false;
    ASSERT_TRUE(Until([&] {
      const std::optional<SSimSpeedAnswer> answer = worker.Ask(Question(4));
      EXPECT_TRUE(answer->refused.empty());
      return !answer->finishing;
    }));
    EXPECT_EQ(worker.Ask(Question(4))->prediction.game.p99Ms, 4.0);
  }

  TEST(
    SimSpeedWorker,
    AnAnswerWithoutEstimatesHasNoSecondPart
  )
  {
    SMade made;
    made.estimates = false;
    SimSpeedWorker worker(made.Makers());
    (void)worker.Ask(Question(4, {"", "no curve"}));
    ASSERT_TRUE(Until([&] {
      return !worker.Working();
    }));
    const std::optional<SSimSpeedAnswer> answer = worker.Ask(Question(4, {"", "no curve"}));
    ASSERT_TRUE(answer.has_value());
    EXPECT_FALSE(answer->finishing);
    EXPECT_EQ(answer->known, (std::vector<bool>{false, false}));
    EXPECT_EQ(made.exact, 0);
  }

  TEST(
    SimSpeedWorker,
    TheEndDoesNotWaitForExactFigures
  )
  {
    SMade made;
    made.hold = true; // for good: only `stop` ends it
    SimSpeedWorker worker(made.Makers());
    (void)worker.Ask(Question(4));
    ASSERT_TRUE(Until([&] {
      return worker.Ask(Question(4)).has_value();
    }));
    worker.Stop();
    EXPECT_EQ(made.stopped, 1);
    EXPECT_FALSE(worker.Working());
    EXPECT_FALSE(worker.Ask(Question(9)).has_value()) << "nothing starts after the end";
    EXPECT_FALSE(worker.Working());
  }

  TEST(
    SimSpeedWorker,
    ManyLobbiesKeepTheirAnswersApart
  )
  {
    SMade made;
    SimSpeedWorker worker(made.Makers());
    for (int players = 1; players <= 40; ++players) { // more than are kept
      ASSERT_TRUE(
        Until([&] {
        const std::optional<SSimSpeedAnswer> answer = worker.Ask(Question(players));
        return answer && !answer->finishing;
      })
      ) << players;
      EXPECT_EQ(worker.Ask(Question(players))->prediction.game.p99Ms, players);
    }
  }
} // namespace
