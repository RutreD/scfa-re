// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/particles/ParticleTrim.h"

#include <condition_variable>
#include <deque>
#include <exception>
#include <map>
#include <mutex>
#include <thread>
#include <tuple>

#include "moho/misc/FileWaitHandleSet.h"
#include "platform/GiveWay.h"
#include "scfa/core/utils/Logging.h"

/**
 * Added in our engine implementation (`ren_ParticleTrim`): the shapes of the particle textures the game draws, each
 * worked out once, from its file, on a thread of its own.
 */
namespace moho::particletrim
{
  namespace
  {
    /**
     * A texture's file, what its blend shows, its frames, and the levels the card lacks.
     */
    using Key = std::tuple<std::string, Shown, std::uint16_t, std::uint16_t, std::uint32_t>;

    /**
     * Reads one texture and finds its shape; the square when that fails.
     */
    [[nodiscard]] Shape Work(
      const Key& key
    ) noexcept
    {
      const auto& [file, shown, across, down, skipped] = key;
      try {
        // At the thread's own priority: a frame may wait for the lock of the files.
        const scfa::MemBuffer<const char> bytes = DISK_MemoryMapFile(file.c_str());
        if (bytes.Size() == 0U) {
          return {};
        }
        const platform::GiveWay giveWay;
        const auto* const data = reinterpret_cast<const std::uint8_t*>(bytes.GetPtr(0U, 0U));
        return FindShape({data, bytes.Size()}, shown, {across, down}, skipped);
      } catch (const std::exception& exception) {
        scfa::Warnf("ParticleTrim: %s keeps the square: %s", file.c_str(), exception.what());
        return {};
      }
    }

    class Shapes
    {
    public:
      Shapes() = default;
      Shapes(const Shapes&) = delete;
      Shapes& operator=(const Shapes&) = delete;
      ~Shapes()
      {
        Stop();
      }

      [[nodiscard]] const Shape* Find(
        Key key
      )
      {
        const auto [entry, added] = mShapes.try_emplace(std::move(key));
        if (entry->second.ready) {
          return &entry->second.shape;
        }
        if (added) {
          const std::lock_guard<std::mutex> lock(mMutex);
          mWaiting.push_back(entry->first);
          if (!mThread.joinable()) {
            mThread = std::thread([this] {
              Run();
            });
          }
          mWake.notify_one();
        }
        Take();
        return entry->second.ready ? &entry->second.shape : nullptr;
      }

      void Stop()
      {
        {
          const std::lock_guard<std::mutex> lock(mMutex);
          mStop = true;
        }
        mWake.notify_all();
        if (mThread.joinable()) {
          mThread.join();
        }
      }

    private:
      struct Entry
      {
        Shape shape;
        bool ready = false;
      };

      /**
       * Takes what the thread has finished, and says now and then what it comes to.
       */
      void Take()
      {
        std::vector<std::pair<Key, Shape>> done;
        {
          const std::lock_guard<std::mutex> lock(mMutex);
          done.swap(mDone);
        }
        for (auto& [key, shape] : done) {
          Entry& entry = mShapes[key];
          entry.shape = shape;
          entry.ready = true;
          mArea += shape.hulls[0].area;
          mWideArea += shape.hulls[1].area;
          if (++mCount % 32U == 0U) {
            scfa::Logf(
              "ParticleTrim: %u particle textures so far, on average %.0f%% of the square is drawn near, %.0f%% "
              "farther off",
              mCount,
              100.0 * mArea / mCount,
              100.0 * mWideArea / mCount
            );
          }
        }
      }

      void Run()
      {
        for (;;) {
          Key key;
          {
            std::unique_lock<std::mutex> lock(mMutex);
            mWake.wait(lock, [this] {
              return mStop || !mWaiting.empty();
            });
            if (mStop) {
              return;
            }
            key = std::move(mWaiting.front());
            mWaiting.pop_front();
          }
          Shape shape = Work(key);
          const std::lock_guard<std::mutex> lock(mMutex);
          mDone.emplace_back(std::move(key), shape);
        }
      }

      std::map<Key, Entry> mShapes; // render thread only, as the tally
      std::uint32_t mCount = 0U;
      double mArea = 0.0;
      double mWideArea = 0.0;

      std::mutex mMutex; // of the ones below
      std::condition_variable mWake;
      std::deque<Key> mWaiting;
      std::vector<std::pair<Key, Shape>> mDone;
      bool mStop = false;
      std::thread mThread;
    };

    /**
     * Stopped before the end by `StopShapes`.
     */
    Shapes sShapes;
  } // namespace

  const Shape* FindShapeOf(
    const std::string_view file,
    const Shown shown,
    const Frames frames,
    const std::uint32_t skipped
  )
  {
    return sShapes.Find({std::string(file), shown, frames.across, frames.down, skipped});
  }

  void StopShapes()
  {
    sShapes.Stop();
  }
} // namespace moho::particletrim
