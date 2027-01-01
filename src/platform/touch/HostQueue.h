// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #480): what the touch layer gives the game's thread
// (src/platform/sdl/TouchSdl.cpp): tasks in the order they were given, each run where its wake comes in SDL's queue,
// so that what was given before a task has been taken when it runs, and the input it gives comes next (SDL's NextEvent
// takes what the host queued before its next event, src/platform/sdl/WindowSdl.cpp). Also Windows' rule for a double
// click, which the input the host gives follows. Headers only, so that tests/touch/HostQueueTests.cpp pins the rules
// without SDL or the engine.

#include <cstdint>
#include <cstdlib>
#include <deque>
#include <mutex>

namespace platform::touch::host_queue
{
  /**
   * A task for the game's thread, and the number it takes (two places of the picture, src/moho/ui/TouchTaskPlaces.h).
   */
  using Task = void (*)(std::uint64_t argument);

  struct Entry
  {
    Task task = nullptr;
    std::uint64_t argument = 0;
    bool newest = false; // given by PushNewest: a later one of the same task may take its place
    bool idle = false;   // the idle task's place: it runs what PushIdle last gave
  };

  /**
   * The tasks that wait, one wake each in SDL's queue: a wake takes the oldest, so the tasks keep the order they were
   * given in among themselves and with what SDL queued between them. Any thread may give; the game's thread takes. A
   * `wake` puts a wake in SDL's queue, under the queue's lock, so that tasks two threads give at once have their wakes
   * in their own order; it says whether it could. SDL's queue may be full (issue #1337) or not there yet: then the
   * task waits all the same, and its wake follows with one of the next events (GiveOwedWakes).
   */
  class Queue
  {
  public:
    /**
     * Puts `task` after everything given before it.
     */
    template <class Wake>
    void Push(
      const Task task,
      const std::uint64_t argument,
      Wake&& wake
    )
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      Put(Entry{task, argument, false, false}, wake);
    }

    /**
     * The same, in place of the last thing given where that is this task's from PushNewest and still waits, as Windows
     * coalesces mouse moves: then it takes that place and needs no wake of its own.
     */
    template <class Wake>
    void PushNewest(
      const Task task,
      const std::uint64_t argument,
      Wake&& wake
    )
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      if (!mEntries.empty() && mEntries.back().newest && mEntries.back().task == task) {
        mEntries.back().argument = argument;
        return;
      }
      Put(Entry{task, argument, true, false}, wake);
    }

    /**
     * `task` runs once nothing else waits: what was given before it and what came after it, and where it is given
     * outside the game's events (a frame's Lua, before the frame's paint) that frame's paint too.
     */
    template <class Wake>
    void PushIdle(
      const Task task,
      const std::uint64_t argument,
      Wake&& wake
    )
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      mIdleTask = task;
      mIdleArgument = argument;
      if (!mIdleWaits) {
        mIdleWaits = true;
        Put(Entry{nullptr, 0, false, true}, wake);
      }
    }

    /**
     * For one wake: the task to run, if any. Where the idle task's turn comes while others wait behind it, it goes
     * behind them again with a new wake.
     */
    template <class Wake>
    [[nodiscard]] bool Take(
      Entry& taken,
      Wake&& wake
    )
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      if (mEntries.empty()) {
        return false;
      }
      const Entry entry = mEntries.front();
      mEntries.pop_front();
      if (!entry.idle) {
        taken = entry;
        return true;
      }
      if (!mEntries.empty()) {
        Put(entry, wake);
        return false;
      }
      mIdleWaits = false;
      taken = Entry{mIdleTask, mIdleArgument, false, false};
      return mIdleTask != nullptr;
    }

    /**
     * The wakes SDL's queue had no room for: at each of its events, which leaves a place behind.
     */
    template <class Wake>
    void GiveOwedWakes(
      Wake&& wake
    )
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      while (mOwedWakes > 0 && wake()) {
        --mOwedWakes;
      }
    }

    /**
     * How many tasks wait, the idle task's place among them.
     */
    [[nodiscard]] std::size_t Waiting() const
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      return mEntries.size();
    }

  private:
    /**
     * The entry behind the others, with its wake or a wake owed, under the lock. Any wake takes the oldest entry, so
     * it doesn't matter which entry's is owed.
     */
    template <class Wake>
    void Put(
      const Entry& entry,
      Wake& wake
    )
    {
      mEntries.push_back(entry);
      if (!wake()) {
        ++mOwedWakes;
      }
    }

    mutable std::mutex mMutex;
    std::deque<Entry> mEntries;
    std::size_t mOwedWakes = 0; // how many of the entries have no wake in SDL's queue
    Task mIdleTask = nullptr;
    std::uint64_t mIdleArgument = 0;
    bool mIdleWaits = false;
  };

  /**
   * Windows' double click for a window whose class has CS_DBLCLKS, as Windows gives it: a press of
   * the same button within kTime of the last and within half of kDistance of it each way is the second of a double
   * click, and the press after that is one of its own. Times in milliseconds of a clock that only goes forward.
   */
  class DoubleClicks
  {
  public:
    static constexpr std::uint32_t kTime = 500; // GetDoubleClickTime
    static constexpr int kDistance = 4;         // SM_CXDOUBLECLK, SM_CYDOUBLECLK

    /**
     * How long a press of `button` at x, y at `now` would still be a double click with the last press; 0 where it
     * would be a press of its own.
     */
    [[nodiscard]] std::uint32_t Wait(
      const int button,
      const int x,
      const int y,
      const std::uint32_t now
    ) const
    {
      if (
        mButton == kNoPress || button != mButton || now - mTime > kTime || std::abs(x - mX) > kDistance / 2 ||
        std::abs(y - mY) > kDistance / 2
      ) {
        return 0;
      }
      return kTime + 1 - (now - mTime);
    }

    /**
     * A press of `button` at x, y at `now`: 2 where it is the second of a double click, else 1.
     */
    [[nodiscard]] int Press(
      const int button,
      const int x,
      const int y,
      const std::uint32_t now
    )
    {
      if (Wait(button, x, y, now) != 0) {
        mButton = kNoPress;
        return 2;
      }
      mButton = button;
      mX = x;
      mY = y;
      mTime = now;
      return 1;
    }

  private:
    /**
     * The host's buttons count from 0, its left one.
     */
    static constexpr int kNoPress = -1; // no press a next one could double

    int mButton = kNoPress;
    int mX = 0;
    int mY = 0;
    std::uint32_t mTime = 0;
  };
} // namespace platform::touch::host_queue
