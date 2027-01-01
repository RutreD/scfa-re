// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What a picture takes of the events that wait (src/platform/shell/WaitingEvents.h, issue #1413): all in their order,
// and of mouse moves that follow each other only the last. With events made up here, without a window.

#include "platform/shell/WaitingEvents.h"

#include <deque>
#include <functional>
#include <string>

#include <gtest/gtest.h>

namespace
{
  using platform::shell::NextEvent;

  /**
   * A small letter is a key, a digit a move to that place, a capital one in another window. A filter keeps '-', which
   * is no move, and '~', a finger's move.
   */
  struct Queue
  {
    std::deque<char>& system; ///< waits at the window system
    std::deque<char>& held;   ///< taken from it, not yet delivered

    [[nodiscard]] bool HasEvents()
    {
      while (!system.empty()) {
        held.push_back(system.front());
        system.pop_front();
      }
      return !held.empty();
    }
    [[nodiscard]] bool Poll(
      char& event
    )
    {
      while (!held.empty()) {
        event = held.front();
        held.pop_front();
        if (event != '-' && event != '~') {
          return true;
        }
      }
      return false;
    }
    [[nodiscard]] static bool IsMove(
      const char event
    )
    {
      return (event >= '0' && event <= '9') || (event >= 'A' && event <= 'Z');
    }
    [[nodiscard]] static bool SameWindow(
      const char one,
      const char other
    )
    {
      return (one >= 'A' && one <= 'Z') == (other >= 'A' && other <= 'Z');
    }
    [[nodiscard]] NextEvent After(
      const char event
    )
    {
      if (!HasEvents()) {
        return NextEvent::None;
      }
      const char next = held.front();
      return (IsMove(next) || next == '~') && SameWindow(event, next) ? NextEvent::Move : NextEvent::Other;
    }
    [[nodiscard]] bool Holds() const
    {
      return !held.empty();
    }
  };

  /**
   * What the game is given of `events` before one picture. `answer` is what it does with each.
   */
  std::string Given(
    const std::string& events,
    const std::function<void(char, std::deque<char>&, std::deque<char>&)>& answer = {}
  )
  {
    std::deque<char> system(events.begin(), events.end());
    std::deque<char> held;
    std::string given;
    const bool any = platform::shell::TakeWaitingEvents<char>(Queue{system, held}, [&](const char event) {
      given += event;
      if (answer) {
        answer(event, system, held);
      }
    });
    EXPECT_EQ(any, !events.empty());
    return given;
  }
} // namespace

TEST(
  WaitingEvents,
  OfARunOfMovesOnlyTheLastIsGiven
)
{
  EXPECT_EQ(Given(""), "");
  EXPECT_EQ(Given("7"), "7");
  EXPECT_EQ(Given("0123456789"), "9");
  EXPECT_EQ(Given("12ABC34"), "2C4") << "of each window it was in";
}

TEST(
  WaitingEvents,
  AMoveBeforeAnotherEventIsGivenBeforeIt
)
{
  // A click counts where the mouse was for it, not where it went afterwards.
  EXPECT_EQ(Given("123a456b"), "3a6b");
  EXPECT_EQ(Given("a1b"), "a1b");
  EXPECT_EQ(Given("ab12"), "ab2");
}

TEST(
  WaitingEvents,
  AnEventKeptFromTheGameHoldsNothingUp
)
{
  EXPECT_EQ(Given("-a-"), "a");
  EXPECT_EQ(Given("1-2"), "12");
}

TEST(
  WaitingEvents,
  AMoveIsNotLostToOneThatIsKeptFromTheGame
)
{
  EXPECT_EQ(Given("1~"), "1");
  EXPECT_EQ(Given("1~~2"), "2");
  EXPECT_EQ(Given("1~a"), "1a") << "the key counts where the mouse was for it";
  EXPECT_EQ(Given("a1~-b~"), "a1b");
  EXPECT_EQ(Given("1~A"), "1A") << "the mouse left the first window there";
}

TEST(
  WaitingEvents,
  MovesDuringASlowAnswerDontKeepThePictureBack
)
{
  // The mouse goes on while the script answers: the picture comes first.
  EXPECT_EQ(
    Given(
      "12",
      [](const char event, std::deque<char>& system, std::deque<char>&) {
    if (event != '9') {
      system.push_back('9');
    }
  }
    ),
    "2"
  );
  // Asked for by the script itself, they are no longer at the system, where they would wake the loop from its wait.
  EXPECT_EQ(
    Given(
      "12",
      [](const char event, std::deque<char>&, std::deque<char>& held) {
    if (event != '9') {
      held.push_back('9');
    }
  }
    ),
    "29"
  );
}
