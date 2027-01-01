// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The text that waits for the `/log` file (src/scfa/core/utils/LogTextQueue.h): the writes keep the order of the
// messages when several threads write, as with /logsync beside the writer thread.
#include "scfa/core/utils/LogTextQueue.h"

#include <chrono>
#include <future>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace
{
  TEST(
    LogTextQueue,
    TextThatWaitsBehindAWriteIsWrittenInItsOrder
  )
  {
    scfa::LogTextQueue queue;
    std::string file;
    std::promise<void> began;
    std::promise<void> goOn;
    queue.Append("1");
    std::thread slow([&] {
      queue.WriteOut([&](const std::string& text) {
        began.set_value();
        goOn.get_future().wait();
        file += text;
      });
    });
    began.get_future().wait();

    // A second writer waits for the first. It must not have taken "2" yet: whoever took "3" could then write before it.
    queue.Append("2");
    std::promise<void> asked;
    std::thread second([&] {
      asked.set_value();
      queue.WriteOut([&](const std::string& text) {
        file += text;
      });
    });
    asked.get_future().wait();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(queue.Waiting(), 1U);
    EXPECT_EQ(queue.Append("3"), 2U); // and a thread that only logs waits for neither

    goOn.set_value();
    slow.join();
    second.join();
    EXPECT_EQ(file, "123");
    EXPECT_EQ(queue.Waiting(), 0U);
  }

  TEST(
    LogTextQueue,
    NothingWaitingIsNoWrite
  )
  {
    scfa::LogTextQueue queue;
    int writes = 0;
    const auto count = [&writes](const std::string&) {
      ++writes;
    };
    queue.WriteOut(count);
    queue.TryWriteOut(count);
    EXPECT_EQ(writes, 0);
    queue.Append("a");
    queue.TryWriteOut(count);
    queue.WriteOut(count);
    EXPECT_EQ(writes, 1);
  }

  TEST(
    LogTextQueue,
    TheCrashPathSkipsAWriteThatAnotherThreadHolds
  )
  {
    scfa::LogTextQueue queue;
    std::string file;
    queue.Append("1");
    queue.WriteOut([&](const std::string& text) {
      queue.Append("2");
      std::thread([&] {
        queue.TryWriteOut([&](const std::string&) {
          ADD_FAILURE() << "wrote into another thread's write";
        });
      }).join();
      file += text;
    });
    EXPECT_EQ(queue.Waiting(), 1U);
    queue.TryWriteOut([&](const std::string& text) {
      file += text;
    });
    EXPECT_EQ(file, "12");
  }
} // namespace
