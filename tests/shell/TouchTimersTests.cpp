// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The touch layer's timers (src/moho/ui/TouchTimers.h) while SDL's queue refuses their events: each time stays due, and
// comes once (issue #1433). With SDL's real timers and queue, without a window.
#include "moho/ui/TouchTimers.h"

#include <atomic>
#include <memory>
#include <vector>
#include <gtest/gtest.h>

namespace
{
  enum Name : int
  {
    kTouch,
    kPage,
    kLeave,
    kPoll,
    kNames,
  };

  using Timers = moho::touch::Timers<kNames>;

  std::atomic<bool> gRefuse{false};
  std::atomic<int> gRefused{0};

  bool SDLCALL Filter(
    void*,
    SDL_Event* const event
  )
  {
    if (event->type != Timers::EventType() || !gRefuse) {
      return true;
    }
    ++gRefused;
    return false;
  }

  class TouchTimers : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_EVENTS)) << SDL_GetError();
      SDL_FlushEvent(Timers::EventType());
      gRefuse = false;
      gRefused = 0;
      SDL_SetEventFilter(&Filter, nullptr);
    }

    void TearDown() override
    {
      SDL_SetEventFilter(nullptr, nullptr);
      SDL_QuitSubSystem(SDL_INIT_EVENTS);
    }

    void Start(
      const int name,
      const int milliseconds
    )
    {
      ASSERT_TRUE(mTimers->Start(name, milliseconds)) << SDL_GetError();
    }

    /**
     * Until SDL's queue has refused `times` events. False when that takes more than five seconds.
     */
    static bool Refused(
      const int times
    )
    {
      const Uint64 until = SDL_GetTicks() + 5000;
      while (gRefused < times && SDL_GetTicks() < until) {
        SDL_Delay(1);
      }
      return gRefused >= times;
    }

    /**
     * What came to the layer within `milliseconds`, or until `count` did.
     */
    std::vector<int> Came(
      const std::size_t count,
      const Sint32 milliseconds
    )
    {
      std::vector<int> came;
      const Uint64 until = SDL_GetTicks() + static_cast<Uint64>(milliseconds);
      while (came.size() < count && SDL_GetTicks() < until) {
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, 5) && event.type == Timers::EventType()) {
          if (const int name = mTimers->Came(event); name >= 0) {
            came.push_back(name);
          }
        }
      }
      return came;
    }

    std::unique_ptr<Timers> mTimers = std::make_unique<Timers>();
  };
} // namespace

TEST_F(
  TouchTimers,
  ARefusedTimeStaysDueAndComesOnce
)
{
  for (int name = 0; name < kNames; ++name) {
    SCOPED_TRACE(name);
    gRefused = 0;
    gRefuse = true;
    Start(name, 1);
    ASSERT_TRUE(Refused(3)) << "not tried again";
    EXPECT_TRUE(mTimers->Running(name));
    gRefuse = false;
    EXPECT_EQ(Came(1, 5000), std::vector<int>{name});
    EXPECT_FALSE(mTimers->Running(name));
    EXPECT_TRUE(Came(1, 100).empty()) << "came twice";
  }
}

/**
 * The match poll as the layer runs it: each time that comes starts the next one.
 */
TEST_F(
  TouchTimers,
  ThePollGoesOnAfterARefusal
)
{
  Start(kPoll, 1);
  ASSERT_EQ(Came(1, 5000), std::vector<int>{kPoll});
  gRefuse = true;
  Start(kPoll, 1);
  ASSERT_TRUE(Refused(1));
  gRefuse = false;
  for (int poll = 0; poll < 3; ++poll) {
    ASSERT_EQ(Came(1, 5000), std::vector<int>{kPoll}) << poll;
    Start(kPoll, 1);
  }
}

TEST_F(
  TouchTimers,
  ATimeTakenBackWhileRefusedNeverComes
)
{
  gRefuse = true;
  Start(kTouch, 1);
  Start(kPage, 1);
  ASSERT_TRUE(Refused(4));
  mTimers->Stop(kTouch);
  Start(kPage, 1); // anew: the round before it is over
  gRefuse = false;
  EXPECT_EQ(Came(1, 5000), std::vector<int>{kPage});
  EXPECT_TRUE(Came(1, 100).empty());
  // No timer of SDL's is left that would go on.
  const int refused = gRefused;
  gRefuse = true;
  SDL_Delay(100);
  EXPECT_EQ(gRefused, refused);
}

TEST_F(
  TouchTimers,
  ALayersTimeComesToNothingInTheNextLayer
)
{
  gRefuse = true;
  Start(kPoll, 1);
  ASSERT_TRUE(Refused(1));
  mTimers = std::make_unique<Timers>();
  gRefuse = false;
  EXPECT_TRUE(Came(1, 100).empty());
  Start(kPoll, 1);
  EXPECT_EQ(Came(1, 5000), std::vector<int>{kPoll});
}

TEST_F(
  TouchTimers,
  AcceptedTimesKeepTheirOrder
)
{
  Start(kLeave, 1);
  SDL_Delay(40);
  Start(kTouch, 1);
  SDL_Delay(40);
  EXPECT_EQ(Came(2, 5000), (std::vector<int>{kLeave, kTouch}));
  EXPECT_EQ(gRefused, 0);
}
