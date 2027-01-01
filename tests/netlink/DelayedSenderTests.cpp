// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Nothing of a link waits in the queue of delayed sends once the link has closed (issue #1044), whoever asks for a send
// while the close runs. A copy that waits holds what its function holds, so a pointer to that tells whether one is
// left.

#include "netlink/DelayedSender.h"

#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

using namespace scfa::netlink;
using namespace std::chrono_literals;

namespace
{
  /**
   * A sender with one owner whose first copy is being sent, and stays so until `finish` is called.
   */
  struct Sending
  {
    std::unique_ptr<DelayedSender::Owner> owner = std::make_unique<DelayedSender::Owner>();
    std::promise<void> began;
    std::promise<void> finish;
    std::shared_ptr<int> held = std::make_shared<int>(0);
    DelayedSender sender; // last: its thread ends before what it uses

    /**
     * Puts in a copy that is due in an hour.
     */
    void Later()
    {
      sender.Schedule(*owner, DelayedSender::Clock::now() + 1h, "later", [held = held](const std::string&) {}, {});
    }

    void Start(
      const bool sendsLater
    )
    {
      sender.Schedule(
        *owner,
        DelayedSender::Clock::now(),
        "now",
        [this, sendsLater, until = finish.get_future().share()](const std::string&) {
        began.set_value();
        (void)until.wait_for(15s);
        if (sendsLater) {
          Later();
        }
      },
        {}
      );
      began.get_future().wait();
    }

    /**
     * Closes the owner on a thread of its own, which has to wait for the copy at work.
     */
    std::thread Close()
    {
      std::thread closer([this] {
        sender.Close(*owner);
      });
      // Close takes what waits out of the queue, and then waits itself.
      for (int i = 0; i < 1000 && held.use_count() > 1; ++i) {
        std::this_thread::sleep_for(10ms);
      }
      EXPECT_EQ(held.use_count(), 1) << "Close did not take out what waited";
      return closer;
    }
  };
} // namespace

TEST(
  NetlinkDelayedSender,
  ACopyThatWaitsIsHeldUntilTheClose
)
{
  Sending link;
  link.Later();
  EXPECT_EQ(link.held.use_count(), 2);
  link.sender.Close(*link.owner);
  EXPECT_EQ(link.held.use_count(), 1);
}

TEST(
  NetlinkDelayedSender,
  AThreadThatAnswersWhileTheLinkClosesLeavesNothing
)
{
  Sending link;
  link.Later();
  link.Start(false);
  std::thread closer = link.Close();
  link.Later(); // as libjuice's thread does, which answers an echo until its agent is gone
  link.finish.set_value();
  closer.join();
  EXPECT_EQ(link.held.use_count(), 1) << "a copy waits for a link that has closed";
}

TEST(
  NetlinkDelayedSender,
  ACopyThatIsSentWhileTheLinkClosesLeavesNothing
)
{
  Sending link;
  link.Later();
  link.Start(true); // as a second copy does that the test shaping delays once more
  std::thread closer = link.Close();
  link.finish.set_value();
  closer.join();
  EXPECT_EQ(link.held.use_count(), 1) << "a copy waits for a link that has closed";
}

TEST(
  NetlinkDelayedSender,
  AClosedLinkLeavesTheOthersAlone
)
{
  Sending link;
  DelayedSender::Owner other;
  std::promise<std::string> sent;
  link.sender.Schedule(other, DelayedSender::Clock::now() + 50ms, "other", [&](const std::string& bytes) {
    sent.set_value(bytes);
  }, {});
  link.sender.Close(*link.owner);
  link.owner.reset();
  auto bytes = sent.get_future();
  ASSERT_EQ(bytes.wait_for(15s), std::future_status::ready);
  EXPECT_EQ(bytes.get(), "other");
  link.sender.Close(other);
}

/**
 * Issue #913: the program stops the sender before its static objects go.
 */
TEST(
  NetlinkDelayedSender,
  AStoppedSenderSendsNothingAndTakesNothing
)
{
  Sending link;
  link.Later();
  link.sender.Stop();
  bool sent = false;
  link.sender.Schedule(*link.owner, DelayedSender::Clock::now(), "late", [&, held = link.held](const std::string&) {
    sent = true;
  }, {});
  EXPECT_EQ(link.held.use_count(), 2) << "it took a copy after its stop";
  link.sender.Close(*link.owner); // a link may close after the stop, and waits for nothing
  EXPECT_EQ(link.held.use_count(), 1);
  link.sender.Stop();
  EXPECT_FALSE(sent);
}
