// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <chrono>
#include <condition_variable>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "netlink/ThreadPlacer.h"

namespace scfa::netlink
{
  /**
   * Sends the delayed copies of issue #235 for every link: one thread, a queue ordered by due time. Close cancels a
   * link's copies, waits for a send in progress and takes no more of them, so no copy outlives its link. Added in our
   * engine implementation.
   */
  class DelayedSender
  {
  public:
    using Clock = std::chrono::steady_clock;
    using Send = std::function<void(const std::string&)>;

    /**
     * Whose copies they are: each link has one.
     */
    class Owner
    {
      friend class DelayedSender;
      bool mClosed = false; // under the sender's lock, for good
    };

    DelayedSender() = default;
    DelayedSender(const DelayedSender&) = delete;
    DelayedSender& operator=(const DelayedSender&) = delete;

    /**
     * Does nothing once the owner is closed: a library's thread or a send at work can still come here while Close runs.
     */
    void Schedule(
      const Owner& owner,
      const Clock::time_point due,
      std::string bytes,
      Send send,
      ThreadPlacer placer
    )
    {
      std::lock_guard lock(mMutex);
      if (owner.mClosed || mStop) {
        return;
      }
      // The placer travels with its item: Close takes both out of the queue.
      mQueue.emplace(due, Item{&owner, std::move(bytes), std::move(send), std::move(placer)});
      if (!mThread.joinable()) {
        mThread = std::thread([this] {
          Loop();
        });
      }
      mWake.notify_one();
    }

    void Close(
      Owner& owner
    )
    {
      std::unique_lock lock(mMutex);
      owner.mClosed = true;
      for (auto it = mQueue.begin(); it != mQueue.end();) {
        it = it->second.owner == &owner ? mQueue.erase(it) : std::next(it);
      }
      if (mBusy == &owner) {
        mBusyCancelled = true;
        if (std::this_thread::get_id() == mThread.get_id()) {
          return; // called from the owner's own placer or send, which cannot wait for itself
        }
      }
      mIdle.wait(lock, [&] {
        return mBusy != &owner;
      });
    }

    /**
     * For good, at the end of the program: what still waits is not sent.
     */
    void Stop()
    {
      {
        std::lock_guard lock(mMutex);
        mStop = true;
        mWake.notify_one();
      }
      if (mThread.joinable()) {
        mThread.join();
      }
    }

    ~DelayedSender()
    {
      Stop();
    }

  private:
    struct Item
    {
      const Owner* owner;
      std::string bytes;
      Send send;
      ThreadPlacer placer;
    };

    void Loop()
    {
      std::unique_lock lock(mMutex);
      while (!mStop) {
        if (mQueue.empty()) {
          mWake.wait(lock);
          continue;
        }
        const auto due = mQueue.begin()->first;
        if (Clock::now() < due) {
          mWake.wait_until(lock, due);
          continue;
        }
        Item item = std::move(mQueue.begin()->second);
        mQueue.erase(mQueue.begin());
        // Busy before the lock is given up: from here on Close waits, so the owner outlives its placer and its send.
        mBusy = item.owner;
        mBusyCancelled = false;
        lock.unlock();
        PlaceThisThreadOnce(item.placer); // our own thread, placed once at the class its sends are due at
        lock.lock();
        const bool cancelled = mBusyCancelled;
        lock.unlock();
        if (!cancelled) {
          item.send(item.bytes);
        }
        lock.lock();
        mBusy = nullptr;
        mIdle.notify_all();
      }
    }

    std::mutex mMutex;
    std::condition_variable mWake;
    std::condition_variable mIdle;
    std::multimap<Clock::time_point, Item> mQueue;
    const Owner* mBusy = nullptr;
    bool mBusyCancelled = false; // the owner of the item at work was closed meanwhile
    bool mStop = false;
    std::thread mThread;
  };
} // namespace scfa::netlink
