// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform/sdl/TestInputQueue.h"

#include "platform/sdl/EventQueue.h"

#include <algorithm>
#include <initializer_list>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_version.h>
#include <gtest/gtest.h>

namespace
{
  class TestInputQueueTests : public testing::Test
  {
  protected:
    void SetUp() override
    {
      SDL_SetMainReady();
      ASSERT_EQ(SDL_GetVersion(), SDL_VERSION);
      ASSERT_TRUE(SDL_Init(SDL_INIT_EVENTS)) << SDL_GetError();
    }

    void TearDown() override
    {
      SDL_SetEventFilter(nullptr, nullptr);
      SDL_Quit();
    }
  };

  /**
   * The mark that SDL puts behind the events of a round is no event (issue #1413).
   */
  TEST_F(
    TestInputQueueTests,
    AQueueWithOnlySdlsOwnMarkHoldsNothing
  )
  {
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    EXPECT_FALSE(platform::window::sdl::QueueHoldsEvents());
    SDL_Event move{};
    move.type = SDL_EVENT_MOUSE_MOTION;
    ASSERT_TRUE(SDL_PushEvent(&move));
    EXPECT_TRUE(platform::window::sdl::QueueHoldsEvents());
    SDL_Event taken{};
    ASSERT_TRUE(SDL_PollEvent(&taken));
    EXPECT_EQ(taken.type, SDL_EVENT_MOUSE_MOTION);
    EXPECT_FALSE(platform::window::sdl::QueueHoldsEvents());
    EXPECT_TRUE(SDL_HasEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST))
      << "SDL counts its mark: QueueHoldsEvents is not needed";
  }

  TEST_F(
    TestInputQueueTests,
    AcceptedEdgesRetainOrder
  )
  {
    platform::window::sdl::TestInputQueue queue;
    SDL_Event press{};
    press.type = SDL_EVENT_KEY_DOWN;
    press.key.windowID = 41;
    press.key.which = 3;
    press.key.scancode = SDL_SCANCODE_A;
    press.key.key = SDLK_A;
    press.key.mod = SDL_KMOD_LSHIFT;
    press.key.raw = 0x11;
    press.key.down = true;
    press.key.repeat = false;
    SDL_Event release{};
    release.type = SDL_EVENT_KEY_UP;
    release.key.windowID = 41;
    release.key.which = 3;
    release.key.scancode = SDL_SCANCODE_A;
    release.key.key = SDLK_A;
    release.key.mod = SDL_KMOD_NONE;
    release.key.raw = 0x22;
    release.key.down = false;
    release.key.repeat = false;

    ASSERT_TRUE(queue.Submit(press, 1));
    ASSERT_TRUE(queue.Submit(release, 1));

    EXPECT_EQ(queue.accepted, 2U);
    EXPECT_EQ(queue.rejected, 0U);
    EXPECT_EQ(queue.firstRejectedStep, 0U);
    EXPECT_EQ(queue.firstRejectedType, 0U);
    SDL_Event edges[2]{};
    ASSERT_EQ(SDL_PeepEvents(edges, 2, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP), 2);
    const auto expectKey = [](const SDL_Event& edge, const SDL_Event& submitted) {
      EXPECT_EQ(edge.type, submitted.type);
      EXPECT_EQ(edge.common.timestamp, submitted.common.timestamp);
      EXPECT_EQ(edge.key.windowID, submitted.key.windowID);
      EXPECT_EQ(edge.key.which, submitted.key.which);
      EXPECT_EQ(edge.key.scancode, submitted.key.scancode);
      EXPECT_EQ(edge.key.key, submitted.key.key);
      EXPECT_EQ(edge.key.mod, submitted.key.mod);
      EXPECT_EQ(edge.key.raw, submitted.key.raw);
      EXPECT_EQ(edge.key.down, submitted.key.down);
      EXPECT_EQ(edge.key.repeat, submitted.key.repeat);
    };
    expectKey(edges[0], press);
    expectKey(edges[1], release);
    EXPECT_EQ(edges[0].type, SDL_EVENT_KEY_DOWN);
    EXPECT_EQ(edges[1].type, SDL_EVENT_KEY_UP);
    EXPECT_GT(edges[1].common.timestamp, edges[0].common.timestamp);
  }

  TEST_F(
    TestInputQueueTests,
    UnstampedSubmissionsCannotPredateAFutureStampedPress
  )
  {
    platform::window::sdl::TestInputQueue queue;
    const Uint64 futureStamp = SDL_GetTicksNS() + 1'000'000'000;
    SDL_Event press{};
    press.type = SDL_EVENT_KEY_DOWN;
    press.common.timestamp = futureStamp;
    press.key.key = SDLK_A;
    press.key.down = true;
    SDL_Event release{};
    release.type = SDL_EVENT_KEY_UP;
    release.key.key = SDLK_A;
    SDL_Event mouseRelease{};
    mouseRelease.type = SDL_EVENT_MOUSE_BUTTON_UP;
    mouseRelease.button.button = SDL_BUTTON_LEFT;
    SDL_Event text{};
    text.type = SDL_EVENT_TEXT_INPUT;
    text.text.text = "a";
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.y = 1.0f;
    wheel.wheel.integer_y = 1;

    EXPECT_TRUE(queue.Submit(press, 1));
    EXPECT_TRUE(queue.Submit(release, 2));
    EXPECT_TRUE(queue.Submit(mouseRelease, 3));
    EXPECT_TRUE(queue.Submit(text, 4));
    EXPECT_TRUE(queue.Submit(wheel, 5));
    EXPECT_EQ(queue.accepted, 5U);
    EXPECT_EQ(queue.rejected, 0U);
    EXPECT_EQ(queue.firstRejectedStep, 0U);
    EXPECT_EQ(queue.firstRejectedType, 0U);

    SDL_Event queued[5]{};
    ASSERT_EQ(SDL_PeepEvents(queued, 5, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST), 5);
    EXPECT_EQ(queued[0].type, SDL_EVENT_KEY_DOWN);
    EXPECT_GE(queued[0].common.timestamp, futureStamp);
    EXPECT_EQ(queued[1].type, SDL_EVENT_KEY_UP);
    EXPECT_EQ(queued[2].type, SDL_EVENT_MOUSE_BUTTON_UP);
    EXPECT_EQ(queued[3].type, SDL_EVENT_TEXT_INPUT);
    EXPECT_EQ(queued[4].type, SDL_EVENT_MOUSE_WHEEL);
    for (std::size_t index = 1; index < 5; ++index) {
      EXPECT_GT(queued[index].common.timestamp, queued[index - 1].common.timestamp);
    }
  }

  TEST_F(
    TestInputQueueTests,
    RestartClearsTheVerdictButPreservesTheOrderOfPendingReleases
  )
  {
    platform::window::sdl::TestInputQueue queue;
    SDL_Event release{};
    release.type = SDL_EVENT_MOUSE_BUTTON_UP;
    release.button.button = SDL_BUTTON_LEFT;
    release.common.timestamp = SDL_GetTicksNS() + 1'000'000'000;
    ASSERT_TRUE(queue.Submit(release, 3));
    SDL_Event unsupported{};
    unsupported.type = SDL_EVENT_USER;
    ASSERT_FALSE(queue.Submit(unsupported, 4));
    ASSERT_EQ(queue.firstRejectedStep, 4U);

    queue.Reset();
    EXPECT_EQ(queue.accepted, 0U);
    EXPECT_EQ(queue.rejected, 0U);
    EXPECT_EQ(queue.firstRejectedStep, 0U);
    EXPECT_EQ(queue.firstRejectedType, 0U);
    SDL_Event press{};
    press.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    press.button.button = SDL_BUTTON_LEFT;
    press.button.down = true;
    ASSERT_TRUE(queue.Submit(press, 1));
    SDL_Event queued[2]{};
    ASSERT_EQ(SDL_PeepEvents(queued, 2, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP), 2);
    EXPECT_EQ(queued[0].type, SDL_EVENT_MOUSE_BUTTON_UP);
    EXPECT_EQ(queued[1].type, SDL_EVENT_MOUSE_BUTTON_DOWN);
    EXPECT_GT(queued[1].common.timestamp, queued[0].common.timestamp);
  }

  TEST_F(
    TestInputQueueTests,
    RejectedReleaseIsCountedAndIdentified
  )
  {
    SDL_SetEventFilter([](void*, SDL_Event* event) {
      return event->type != SDL_EVENT_KEY_UP && event->type != SDL_EVENT_MOUSE_WHEEL;
    }, nullptr);
    platform::window::sdl::TestInputQueue queue;
    SDL_Event press{};
    press.type = SDL_EVENT_KEY_DOWN;
    SDL_Event release{};
    release.type = SDL_EVENT_KEY_UP;
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;

    queue.Submit(press, 2);
    queue.Submit(release, 3);
    queue.Submit(wheel, 4);

    EXPECT_EQ(queue.accepted, 1U);
    EXPECT_EQ(queue.rejected, 2U);
    EXPECT_EQ(queue.firstRejectedStep, 3U);
    EXPECT_EQ(queue.firstRejectedType, SDL_EVENT_KEY_UP);
    SDL_Event edge{};
    ASSERT_EQ(SDL_PeepEvents(&edge, 1, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP), 1);
    EXPECT_EQ(edge.type, SDL_EVENT_KEY_DOWN);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_UP));
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_WHEEL));
  }

  TEST_F(
    TestInputQueueTests,
    SaturatedQueuePreservesEventsAndFirstRefusalOnRetry
  )
  {
    constexpr int sdlQueueCapacity = 65'535;
    constexpr int fillerCount = sdlQueueCapacity - 1;
    constexpr int batchSize = 256;
    SDL_Event batch[batchSize]{};
    ASSERT_FALSE(SDL_HasEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST));
    for (int nextCode = 0; nextCode < fillerCount;) {
      const int count = std::min(batchSize, fillerCount - nextCode);
      for (int i = 0; i < count; ++i) {
        batch[i].type = SDL_EVENT_USER;
        batch[i].user.code = nextCode++;
      }
      ASSERT_EQ(SDL_PeepEvents(batch, count, SDL_ADDEVENT, 0, 0), count) << SDL_GetError();
    }

    platform::window::sdl::TestInputQueue queue;
    SDL_Event release{};
    release.type = SDL_EVENT_KEY_UP;
    release.key.timestamp = 42;
    release.key.windowID = 17;
    release.key.scancode = SDL_SCANCODE_A;
    release.key.key = SDLK_A;
    ASSERT_TRUE(queue.Submit(release, 2)) << SDL_GetError();
    SDL_Event overflow{};
    overflow.type = SDL_EVENT_USER;
    ASSERT_FALSE(SDL_PushEvent(&overflow));

    EXPECT_FALSE(queue.Submit(release, 3));
    EXPECT_EQ(queue.rejected, 1U);
    EXPECT_EQ(queue.firstRejectedStep, 3U);
    EXPECT_EQ(queue.firstRejectedType, SDL_EVENT_KEY_UP);

    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    EXPECT_FALSE(queue.Submit(wheel, 4));
    EXPECT_EQ(queue.accepted, 1U);
    EXPECT_EQ(queue.rejected, 2U);
    EXPECT_EQ(queue.firstRejectedStep, 3U);
    EXPECT_EQ(queue.firstRejectedType, SDL_EVENT_KEY_UP);
    ASSERT_EQ(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST), sdlQueueCapacity);

    SDL_Event freed{};
    ASSERT_EQ(SDL_PeepEvents(&freed, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST), 1);
    ASSERT_EQ(freed.type, SDL_EVENT_USER);
    ASSERT_EQ(freed.user.code, 0);
    ASSERT_TRUE(queue.Submit(release, 3)) << SDL_GetError();
    EXPECT_EQ(queue.accepted, 2U);
    EXPECT_EQ(queue.rejected, 2U);
    EXPECT_EQ(queue.firstRejectedStep, 3U);
    EXPECT_EQ(queue.firstRejectedType, SDL_EVENT_KEY_UP);

    for (int nextCode = 1; nextCode < fillerCount;) {
      const int count = std::min(batchSize, fillerCount - nextCode);
      ASSERT_EQ(SDL_PeepEvents(batch, count, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST), count);
      for (int i = 0; i < count; ++i) {
        ASSERT_EQ(batch[i].type, SDL_EVENT_USER) << nextCode;
        ASSERT_EQ(batch[i].user.code, nextCode);
        ++nextCode;
      }
    }
    SDL_Event releases[3]{};
    ASSERT_EQ(SDL_PeepEvents(releases, 3, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST), 2);
    for (int i = 0; i < 2; ++i) {
      SCOPED_TRACE(i);
      ASSERT_EQ(releases[i].type, SDL_EVENT_KEY_UP);
      EXPECT_EQ(releases[i].key.timestamp, 42U);
      EXPECT_EQ(releases[i].key.windowID, 17U);
      EXPECT_EQ(releases[i].key.scancode, SDL_SCANCODE_A);
      EXPECT_EQ(releases[i].key.key, SDLK_A);
    }
  }

  TEST_F(
    TestInputQueueTests,
    TimestampInsertionAndPaddingPreserveAdmission
  )
  {
    SDL_SetEventFilter([](void*, SDL_Event* event) {
      if (event->type == SDL_EVENT_MOUSE_BUTTON_UP) {
        event->button.padding = 1;
      }
      return true;
    }, nullptr);
    platform::window::sdl::TestInputQueue queue;
    SDL_Event release{};
    release.type = SDL_EVENT_MOUSE_BUTTON_UP;
    release.button.button = SDL_BUTTON_LEFT;

    ASSERT_TRUE(queue.Submit(release, 2));
    release.button.timestamp = 42;
    ASSERT_TRUE(queue.Submit(release, 3));

    EXPECT_EQ(queue.accepted, 2U);
    EXPECT_EQ(queue.rejected, 0U);
    SDL_Event queued[2]{};
    ASSERT_EQ(SDL_PeepEvents(queued, 2, SDL_GETEVENT, release.type, release.type), 2);
    EXPECT_NE(queued[0].button.timestamp, 0U);
    EXPECT_EQ(queued[1].button.timestamp, 42U);
  }

  TEST_F(
    TestInputQueueTests,
    AWatchCanInvalidateAdmission
  )
  {
    const SDL_EventFilter markRepeat = [](void*, SDL_Event* event) {
      if (event->type == SDL_EVENT_KEY_DOWN) {
        event->key.repeat = true;
      }
      return true;
    };
    ASSERT_TRUE(SDL_AddEventWatch(markRepeat, nullptr));
    platform::window::sdl::TestInputQueue queue;
    SDL_Event press{};
    press.type = SDL_EVENT_KEY_DOWN;
    press.key.down = true;
    EXPECT_FALSE(queue.Submit(press, 5));
    SDL_RemoveEventWatch(markRepeat, nullptr);

    EXPECT_EQ(queue.firstRejectedType, SDL_EVENT_KEY_DOWN);
    EXPECT_EQ(queue.firstRejectedStep, 5U);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
  }

  TEST_F(
    TestInputQueueTests,
    UnsupportedKindIsRejectedBeforeAnyCallback
  )
  {
    unsigned calls = 0;
    SDL_SetEventFilter([](void* context, SDL_Event*) {
      ++*static_cast<unsigned*>(context);
      return true;
    }, &calls);
    platform::window::sdl::TestInputQueue queue;
    SDL_Event unsupported{};
    unsupported.type = SDL_EVENT_USER;
    const bool accepted = queue.Submit(unsupported, 12);
    SDL_SetEventFilter(nullptr, nullptr);
    EXPECT_FALSE(accepted);
    EXPECT_EQ(calls, 0U);
    EXPECT_EQ(queue.accepted, 0U);
    EXPECT_EQ(queue.rejected, 1U);
    EXPECT_EQ(queue.firstRejectedStep, 12U);
    EXPECT_EQ(queue.firstRejectedType, SDL_EVENT_USER);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_USER));
  }

  TEST_F(
    TestInputQueueTests,
    AlteredDirectEventsRejectOnlyTheirOwnInsertion
  )
  {
    struct EventMutation
    {
      const char* name;
      Uint32 type;
      void (*mutate)(SDL_Event&);
    };
    const EventMutation mutations[]{
      {"release target",
       SDL_EVENT_KEY_UP,
       [](SDL_Event& event) {
      event.key.windowID = 17;
    }},
      {"unsupported type",
       SDL_EVENT_KEY_UP,
       [](SDL_Event& event) {
      event.type = SDL_EVENT_USER;
      event.user.code = 7;
    }},
      {"release type",
       SDL_EVENT_KEY_UP,
       [](SDL_Event& event) {
      event.type = SDL_EVENT_KEY_DOWN;
    }},
      {"press repeat",
       SDL_EVENT_KEY_DOWN,
       [](SDL_Event& event) {
      event.key.repeat = true;
    }},
      {"press modifiers",
       SDL_EVENT_KEY_DOWN,
       [](SDL_Event& event) {
      event.key.mod = SDL_KMOD_LSHIFT;
    }},
      {"press scancode",
       SDL_EVENT_KEY_DOWN,
       [](SDL_Event& event) {
      event.key.scancode = SDL_SCANCODE_A;
    }},
      {"wheel fraction",
       SDL_EVENT_MOUSE_WHEEL,
       [](SDL_Event& event) {
      event.wheel.y = 0.25f;
    }},
      {"wheel integer x",
       SDL_EVENT_MOUSE_WHEEL,
       [](SDL_Event& event) {
      event.wheel.integer_x = 1;
    }},
      {"wheel integer y",
       SDL_EVENT_MOUSE_WHEEL,
       [](SDL_Event& event) {
      event.wheel.integer_y = -1;
    }},
      {"wheel target",
       SDL_EVENT_MOUSE_WHEEL,
       [](SDL_Event& event) {
      event.wheel.windowID = 17;
    }},
      {"window close target",
       SDL_EVENT_WINDOW_CLOSE_REQUESTED,
       [](SDL_Event& event) {
      event.window.windowID = 17;
    }},
      {"text buffer",
       SDL_EVENT_TEXT_INPUT,
       [](SDL_Event& event) {
      event.text.text = "replacement";
    }},
      {"text target",
       SDL_EVENT_TEXT_INPUT,
       [](SDL_Event& event) {
      event.text.windowID = 17;
    }},
      {"motion state",
       SDL_EVENT_MOUSE_MOTION,
       [](SDL_Event& event) {
      event.motion.state = SDL_BUTTON_LMASK;
    }},
      {"motion target",
       SDL_EVENT_MOUSE_MOTION,
       [](SDL_Event& event) {
      event.motion.windowID = 17;
    }},
      {"mouse press button",
       SDL_EVENT_MOUSE_BUTTON_DOWN,
       [](SDL_Event& event) {
      event.button.button = SDL_BUTTON_RIGHT;
    }},
      {"mouse press target",
       SDL_EVENT_MOUSE_BUTTON_DOWN,
       [](SDL_Event& event) {
      event.button.windowID = 17;
    }},
      {"cleanup release position",
       SDL_EVENT_MOUSE_BUTTON_UP,
       [](SDL_Event& event) {
      event.button.x = 17.0f;
    }},
      {"assigned timestamp",
       SDL_EVENT_KEY_UP,
       [](SDL_Event& event) {
      event.key.timestamp = 0;
    }},
      {"press device",
       SDL_EVENT_KEY_DOWN,
       [](SDL_Event& event) {
      event.key.which = 17;
    }},
      {"press keycode",
       SDL_EVENT_KEY_DOWN,
       [](SDL_Event& event) {
      event.key.key = SDLK_A;
    }},
      {"press raw",
       SDL_EVENT_KEY_DOWN,
       [](SDL_Event& event) {
      event.key.raw = true;
    }},
      {"press down state",
       SDL_EVENT_KEY_DOWN,
       [](SDL_Event& event) {
      event.key.down = true;
    }},
      {"motion device",
       SDL_EVENT_MOUSE_MOTION,
       [](SDL_Event& event) {
      event.motion.which = 17;
    }},
      {"motion x",
       SDL_EVENT_MOUSE_MOTION,
       [](SDL_Event& event) {
      event.motion.x = 17.0f;
    }},
      {"motion y",
       SDL_EVENT_MOUSE_MOTION,
       [](SDL_Event& event) {
      event.motion.y = -17.0f;
    }},
      {"motion relative x",
       SDL_EVENT_MOUSE_MOTION,
       [](SDL_Event& event) {
      event.motion.xrel = 17.0f;
    }},
      {"motion relative y",
       SDL_EVENT_MOUSE_MOTION,
       [](SDL_Event& event) {
      event.motion.yrel = -17.0f;
    }},
      {"motion x negative zero",
       SDL_EVENT_MOUSE_MOTION,
       [](SDL_Event& event) {
      event.motion.x = -0.0f;
    }},
      {"motion y negative zero",
       SDL_EVENT_MOUSE_MOTION,
       [](SDL_Event& event) {
      event.motion.y = -0.0f;
    }},
      {"motion relative x negative zero",
       SDL_EVENT_MOUSE_MOTION,
       [](SDL_Event& event) {
      event.motion.xrel = -0.0f;
    }},
      {"motion relative y negative zero",
       SDL_EVENT_MOUSE_MOTION,
       [](SDL_Event& event) {
      event.motion.yrel = -0.0f;
    }},
      {"mouse press device",
       SDL_EVENT_MOUSE_BUTTON_DOWN,
       [](SDL_Event& event) {
      event.button.which = 17;
    }},
      {"mouse press down state",
       SDL_EVENT_MOUSE_BUTTON_DOWN,
       [](SDL_Event& event) {
      event.button.down = false;
    }},
      {"mouse press clicks",
       SDL_EVENT_MOUSE_BUTTON_DOWN,
       [](SDL_Event& event) {
      event.button.clicks = 2;
    }},
      {"mouse press position y",
       SDL_EVENT_MOUSE_BUTTON_DOWN,
       [](SDL_Event& event) {
      event.button.y = 17.0f;
    }},
      {"mouse press x negative zero",
       SDL_EVENT_MOUSE_BUTTON_DOWN,
       [](SDL_Event& event) {
      event.button.x = -0.0f;
    }},
      {"mouse press y negative zero",
       SDL_EVENT_MOUSE_BUTTON_DOWN,
       [](SDL_Event& event) {
      event.button.y = -0.0f;
    }},
      {"wheel device",
       SDL_EVENT_MOUSE_WHEEL,
       [](SDL_Event& event) {
      event.wheel.which = 17;
    }},
      {"wheel x",
       SDL_EVENT_MOUSE_WHEEL,
       [](SDL_Event& event) {
      event.wheel.x = 0.25f;
    }},
      {"wheel direction",
       SDL_EVENT_MOUSE_WHEEL,
       [](SDL_Event& event) {
      event.wheel.direction = SDL_MOUSEWHEEL_FLIPPED;
    }},
      {"wheel mouse x",
       SDL_EVENT_MOUSE_WHEEL,
       [](SDL_Event& event) {
      event.wheel.mouse_x = 17.0f;
    }},
      {"wheel mouse y",
       SDL_EVENT_MOUSE_WHEEL,
       [](SDL_Event& event) {
      event.wheel.mouse_y = -17.0f;
    }},
      {"wheel x negative zero",
       SDL_EVENT_MOUSE_WHEEL,
       [](SDL_Event& event) {
      event.wheel.x = -0.0f;
    }},
      {"wheel y negative zero",
       SDL_EVENT_MOUSE_WHEEL,
       [](SDL_Event& event) {
      event.wheel.y = -0.0f;
    }},
      {"wheel mouse x negative zero",
       SDL_EVENT_MOUSE_WHEEL,
       [](SDL_Event& event) {
      event.wheel.mouse_x = -0.0f;
    }},
      {"wheel mouse y negative zero",
       SDL_EVENT_MOUSE_WHEEL,
       [](SDL_Event& event) {
      event.wheel.mouse_y = -0.0f;
    }},
      {"window close data1",
       SDL_EVENT_WINDOW_CLOSE_REQUESTED,
       [](SDL_Event& event) {
      event.window.data1 = 17;
    }},
      {"window close data2", SDL_EVENT_WINDOW_CLOSE_REQUESTED, [](SDL_Event& event) {
      event.window.data2 = -17;
    }},
    };

    for (const auto& mutation : mutations) {
      SCOPED_TRACE(mutation.name);
      for (const bool enqueueAltered : {true, false}) {
        SCOPED_TRACE(enqueueAltered);
        struct FilterInsertion
        {
          const EventMutation& mutation;
          bool enqueueAltered;
          int added = 0;
          Uint32 alteredType = 0;
        } insertion{mutation, enqueueAltered};
        const SDL_EventFilter insertBystanders = [](void* context, SDL_Event* event) {
          auto& request = *static_cast<FilterInsertion*>(context);
          if (event->type != request.mutation.type) {
            return true;
          }
          request.mutation.mutate(*event);
          request.alteredType = event->type;
          SDL_Event bystanders[]{*event, {}};
          bystanders[1].type = SDL_EVENT_USER;
          request.added = SDL_PeepEvents(bystanders, 2, SDL_ADDEVENT, 0, 0);
          return request.enqueueAltered;
        };
        SDL_SetEventFilter(insertBystanders, &insertion);

        platform::window::sdl::TestInputQueue queue;
        SDL_Event requested{};
        requested.type = mutation.type;
        if (requested.type == SDL_EVENT_TEXT_INPUT) {
          requested.text.text = "requested";
        }
        if (requested.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
          requested.button.button = SDL_BUTTON_LEFT;
          requested.button.down = true;
        }
        EXPECT_FALSE(queue.Submit(requested, 7));
        EXPECT_EQ(queue.accepted, 0U);
        EXPECT_EQ(queue.rejected, 1U);
        EXPECT_EQ(queue.firstRejectedStep, 7U);
        EXPECT_EQ(queue.firstRejectedType, mutation.type);

        SDL_EventFilter installedFilter = nullptr;
        void* installedContext = nullptr;
        EXPECT_TRUE(SDL_GetEventFilter(&installedFilter, &installedContext));
        EXPECT_EQ(installedFilter, insertBystanders);
        EXPECT_EQ(installedContext, &insertion);
        SDL_SetEventFilter(nullptr, nullptr);
        ASSERT_EQ(insertion.added, 2);
        SDL_Event queued[3]{};
        ASSERT_EQ(SDL_PeepEvents(queued, 3, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST), 2);
        EXPECT_EQ(queued[0].type, insertion.alteredType);
        EXPECT_EQ(queued[1].type, SDL_EVENT_USER);
      }
    }
  }

  TEST_F(
    TestInputQueueTests,
    UnmutatedDirectEventsAreAcceptedAtTheQueue
  )
  {
    struct LawfulEvent
    {
      const char* name;
      Uint32 type;
      void (*fill)(SDL_Event&);
    };
    const LawfulEvent events[]{
      {"press",
       SDL_EVENT_KEY_DOWN,
       [](SDL_Event& event) {
      event.key.windowID = 17;
      event.key.which = 3;
      event.key.scancode = SDL_SCANCODE_A;
      event.key.key = SDLK_A;
      event.key.mod = SDL_KMOD_LSHIFT;
      event.key.raw = true;
      event.key.down = true;
    }},
      {"release",
       SDL_EVENT_KEY_UP,
       [](SDL_Event& event) {
      event.key.windowID = 17;
      event.key.which = 3;
      event.key.scancode = SDL_SCANCODE_A;
      event.key.key = SDLK_A;
      event.key.down = false;
    }},
      {"text",
       SDL_EVENT_TEXT_INPUT,
       [](SDL_Event& event) {
      event.text.windowID = 17;
      event.text.text = "requested";
    }},
      {"motion",
       SDL_EVENT_MOUSE_MOTION,
       [](SDL_Event& event) {
      event.motion.windowID = 17;
      event.motion.which = 3;
      event.motion.state = SDL_BUTTON_LMASK;
      event.motion.x = 10.0f;
      event.motion.y = 20.0f;
      event.motion.xrel = 1.0f;
      event.motion.yrel = -1.0f;
    }},
      {"mouse press",
       SDL_EVENT_MOUSE_BUTTON_DOWN,
       [](SDL_Event& event) {
      event.button.windowID = 17;
      event.button.which = 3;
      event.button.button = SDL_BUTTON_LEFT;
      event.button.down = true;
      event.button.clicks = 1;
      event.button.x = 10.0f;
      event.button.y = 20.0f;
    }},
      {"mouse release",
       SDL_EVENT_MOUSE_BUTTON_UP,
       [](SDL_Event& event) {
      event.button.windowID = 17;
      event.button.which = 3;
      event.button.button = SDL_BUTTON_LEFT;
      event.button.down = false;
      event.button.clicks = 1;
      event.button.x = 10.0f;
      event.button.y = 20.0f;
    }},
      {"wheel",
       SDL_EVENT_MOUSE_WHEEL,
       [](SDL_Event& event) {
      event.wheel.windowID = 17;
      event.wheel.which = 3;
      event.wheel.x = 1.0f;
      event.wheel.y = -2.0f;
      event.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
      event.wheel.mouse_x = 10.0f;
      event.wheel.mouse_y = 20.0f;
      event.wheel.integer_x = 1;
      event.wheel.integer_y = -2;
    }},
      {"window close", SDL_EVENT_WINDOW_CLOSE_REQUESTED, [](SDL_Event& event) {
      event.window.windowID = 17;
      event.window.data1 = 1;
      event.window.data2 = -2;
    }},
    };

    for (const auto& lawful : events) {
      SCOPED_TRACE(lawful.name);
      platform::window::sdl::TestInputQueue queue;
      SDL_Event requested{};
      requested.type = lawful.type;
      lawful.fill(requested);
      if (requested.type == SDL_EVENT_TEXT_INPUT) {
        ASSERT_NE(requested.text.text, nullptr);
      }
      ASSERT_TRUE(queue.Submit(requested, 11));
      EXPECT_EQ(queue.accepted, 1U);
      EXPECT_EQ(queue.rejected, 0U);
      SDL_Event drained{};
      ASSERT_EQ(SDL_PeepEvents(&drained, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST), 1);
      if (requested.type == SDL_EVENT_TEXT_INPUT) {
        EXPECT_EQ(drained.text.windowID, requested.text.windowID);
        EXPECT_STREQ(drained.text.text, "requested");
      } else {
        EXPECT_TRUE(platform::window::sdl::TestInputQueue::MatchesSubmission(requested, drained));
      }
    }
  }

  TEST_F(
    TestInputQueueTests,
    EarlierWatchCopiesAndMutationsCannotOwnTheQueuedPress
  )
  {
    enum class Action
    {
      Copy,
      Reenter,
      Restamp
    };
    struct Observation
    {
      Action action;
      unsigned calls = 0;
    };
    const SDL_EventFilter watch = [](void* context, SDL_Event* event) {
      auto& seen = *static_cast<Observation*>(context);
      if (++seen.calls != 1) {
        return true;
      }
      if (seen.action == Action::Reenter) {
        EXPECT_TRUE(SDL_PushEvent(event));
      } else {
        if (seen.action == Action::Restamp) {
          event->common.timestamp = 47;
        }
        EXPECT_EQ(SDL_PeepEvents(event, 1, SDL_ADDEVENT, 0, 0), 1);
      }
      return true;
    };
    for (const auto type : {SDL_EVENT_KEY_DOWN, SDL_EVENT_MOUSE_BUTTON_DOWN}) {
      for (const auto action : {Action::Copy, Action::Reenter, Action::Restamp}) {
        SCOPED_TRACE(type);
        SCOPED_TRACE(static_cast<int>(action));
        Observation seen{action};
        ASSERT_TRUE(SDL_AddEventWatch(watch, &seen));
        platform::window::sdl::TestInputQueue queue;
        SDL_Event press{};
        press.type = type;
        press.common.timestamp = 42;
        if (type == SDL_EVENT_KEY_DOWN) {
          press.key.down = true;
          press.key.key = SDLK_A;
        } else {
          press.button.down = true;
          press.button.button = SDL_BUTTON_LEFT;
        }
        const bool accepted = queue.Submit(press, 5);
        const bool changed = action == Action::Restamp;
        EXPECT_EQ(accepted, !changed);
        EXPECT_EQ(queue.rejected, changed ? 1U : 0U);
        SDL_Event sentinel{};
        sentinel.type = SDL_EVENT_USER;
        EXPECT_TRUE(SDL_PushEvent(&sentinel));
        SDL_RemoveEventWatch(watch, &seen);
        EXPECT_EQ(seen.calls, action == Action::Reenter ? 3U : 2U);
        SDL_Event queued[4]{};
        const int count = SDL_PeepEvents(queued, 4, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST);
        ASSERT_EQ(count, changed ? 2 : 3);
        EXPECT_EQ(queued[0].type, type);
        EXPECT_EQ(queued[count - 1].type, SDL_EVENT_USER);
        if (changed) {
          EXPECT_EQ(queued[0].common.timestamp, 47U);
        } else {
          EXPECT_EQ(queued[1].type, type);
          EXPECT_NE(queued[0].common.timestamp, queued[1].common.timestamp);
          EXPECT_EQ(queued[1].common.timestamp, press.common.timestamp);
        }
      }
    }
  }
} // namespace
