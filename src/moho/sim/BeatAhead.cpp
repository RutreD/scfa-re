// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/BeatAhead.h"

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <exception>
#include <iterator>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "moho/console/CConCommand.h"
#include "moho/particles/PackedParticles.h"
#include "moho/particles/SParticleBuffer.h"
#include "moho/sim/SimDriver.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/profiling/Profiler.h"
#include "scfa/core/utils/Global.h"

namespace moho
{
  bool wld_BeatAhead = true;
} // namespace moho

namespace
{
  using namespace moho;

  TConVar<bool> gTConVar_wld_BeatAhead(
    "wld_BeatAhead",
    "The particles that a game tick brings are sorted and packed for the graphics card by a thread of their own before "
    "the frame takes the tick, and freed there afterwards (1, the default); 0 does it all in the frame, spread by "
    "ren_ParticlesPerFrame. The same particles either way.",
    &wld_BeatAhead
  );

  /**
   * A batch to be packed. The queue lets go of it once the frame has it; the thread hands its own hold back.
   */
  struct Job
  {
    enum class State
    {
      Waiting,
      Running,
      Done, ///< without `packed` when it failed
    };

    std::shared_ptr<const SParticleBuffer> batch;
    std::shared_ptr<const PackedParticles> packed;
    State state = State::Waiting;
  };

  /**
   * A beat that the frame is done with.
   */
  struct Spent
  {
    std::unique_ptr<SSyncData> beat;
    std::shared_ptr<const PackedParticles> packed;
    std::vector<std::shared_ptr<void>> resources; ///< textures and models out of the records

    void Keep(
      SSTIEntityVariableData& data
    )
    {
      if (data.mUnderlayTexture != nullptr) {
        resources.push_back(std::move(data.mUnderlayTexture));
      }
      if (data.mScmResource != nullptr) {
        resources.push_back(std::move(data.mScmResource));
      }
    }

    /**
     * Frees the large lists; what is left belongs to the main thread.
     */
    void Empty()
    {
      for (SEntityVariableUpdateEntry& update : beat->mEntityUpdates) {
        Keep(update.mVariableData);
      }
      Drop(beat->mEntityUpdates);
      Drop(beat->mUnitUpdates);
#if SCFA_ARCH_64BIT // sim_SyncEntityDelta
      Drop(beat->mEntityHotUpdates);
      Drop(beat->mUnitHotUpdates);
#endif
      Drop(beat->mPoseUpdates);
      Drop(beat->mPublishedCommandPackets);
      Drop(beat->mPublishedCommandDescriptors);
      if (packed != nullptr && beat->mParticleBuffer.use_count() == 1) { // `packed` holds their textures too
        Drop(static_cast<SParticleBuffer*>(beat->mParticleBuffer.get())->mParticles);
      }
    }

  private:
    template <class T>
    static void Drop(
      fa::vector<T>& list
    )
    {
      fa::vector<T> old;
      old.swap(list);
    }
  };

  /**
   * More than the beats that a sim computes ahead (`sim_ReplayLead`); a beat over it is packed in the frame.
   */
  constexpr std::size_t kMostJobs = 12;

  struct Worker
  {
    std::mutex mutex;
    std::condition_variable wake;
    std::condition_variable done;
    std::deque<std::shared_ptr<Job>> jobs;
    std::deque<Spent> spent;
    std::vector<Spent> emptied;                 ///< for the main thread to drop
    std::vector<std::shared_ptr<Job>> finished; ///< the same: a batch that nobody took may have no other holder
    bool busy = false;
    bool started = false;
    std::thread thread;

    /**
     * Under the lock. Without the thread the frame does all of it.
     */
    void Start()
    {
      if (std::exchange(started, true)) {
        return;
      }
      try {
        thread = std::thread([this] {
          Run();
        });
      } catch (const std::system_error&) {}
    }

    [[nodiscard]] std::shared_ptr<Job> NextJob() const
    {
      const auto next = std::ranges::find(jobs, Job::State::Waiting, [](const std::shared_ptr<Job>& job) {
        return job->state;
      });
      return next != jobs.end() ? *next : nullptr;
    }

    void Run()
    {
      scfa::SetThreadName(0xFFFFFFFFu, "Beat ahead");
      std::unique_lock lock(mutex);
      for (;;) {
        busy = false;
        done.notify_all();
        std::shared_ptr<Job> job;
        wake.wait(lock, [&] {
          job = NextJob();
          return job != nullptr || !spent.empty();
        });
        busy = true;
        if (job != nullptr) {
          job->state = Job::State::Running;
          lock.unlock();
          std::shared_ptr<const PackedParticles> packed;
          try {
            SCFA_PROFILE_ZONE_NAMED("BeatAhead::Pack");
            const scfa::MayBeRefused without(scfa::RefusableRequest::WorkAhead);
            packed = PackParticles({job->batch->mParticles.begin(), job->batch->mParticles.end()});
          } catch (const std::exception&) {
            // The frame does it, and has the error itself if there is one.
          }
          lock.lock();
          job->packed = std::move(packed);
          job->state = Job::State::Done;
          finished.push_back(std::move(job));
          continue;
        }
        Spent one = std::move(spent.front());
        spent.pop_front();
        lock.unlock();
        {
          SCFA_PROFILE_ZONE_NAMED("BeatAhead::Free");
          one.Empty();
        }
        lock.lock();
        emptied.push_back(std::move(one));
      }
    }
  };

  [[clang::no_destroy]] Worker gWorker;
} // namespace

void moho::beat_ahead::Queued(
  const SSyncData& beat
)
{
  if (!wld_BeatAhead || !beat.mParticleBuffer) {
    return;
  }
  auto job = std::make_shared<Job>();
  job->batch = std::static_pointer_cast<const SParticleBuffer>(beat.mParticleBuffer);
  if (job->batch->mParticles.empty()) {
    return;
  }
  {
    const std::lock_guard lock(gWorker.mutex);
    if (gWorker.jobs.size() >= kMostJobs) {
      return;
    }
    gWorker.jobs.push_back(std::move(job));
    gWorker.Start();
  }
  gWorker.wake.notify_one();
}

std::shared_ptr<const PackedParticles> moho::beat_ahead::Take(
  const std::shared_ptr<const SParticleBuffer>& batch
)
{
  std::shared_ptr<const PackedParticles> packed;
  std::deque<std::shared_ptr<Job>> passed; // beats that nobody took, freed outside of the lock
  std::vector<std::shared_ptr<Job>> finished;
  {
    std::unique_lock lock(gWorker.mutex);
    const auto found = std::ranges::find(gWorker.jobs, batch, [](const std::shared_ptr<Job>& job) {
      return job->batch;
    });
    if (found != gWorker.jobs.end()) {
      const std::shared_ptr<Job> job = *found;
      std::move(gWorker.jobs.begin(), found + 1, std::back_inserter(passed));
      gWorker.jobs.erase(gWorker.jobs.begin(), found + 1);
      if (job->state != Job::State::Waiting) {
        SCFA_PROFILE_ZONE_NAMED("BeatAhead::Wait");
        gWorker.done.wait(lock, [&job] {
          return job->state == Job::State::Done;
        });
        packed = job->packed;
      }
    } else if (gWorker.jobs.size() >= kMostJobs) {
      // Full of beats that nobody took, as after a replay jumped back: this one found no room among them.
      passed.swap(gWorker.jobs);
    }
    finished.swap(gWorker.finished);
  }
  return packed;
}

void moho::beat_ahead::GiveBack(
  std::unique_ptr<SSyncData> beat,
  std::shared_ptr<const PackedParticles> packed
)
{
  std::vector<Spent> emptied;
  {
    const std::lock_guard lock(gWorker.mutex);
    emptied.swap(gWorker.emptied);
    gWorker.Start();
    if (gWorker.thread.joinable()) {
      gWorker.spent.push_back({.beat = std::move(beat), .packed = std::move(packed), .resources = {}});
    }
  }
  gWorker.wake.notify_one();
}

void moho::beat_ahead::Clear()
{
  std::deque<std::shared_ptr<Job>> jobs;
  std::deque<Spent> spent;
  std::vector<Spent> emptied;
  std::vector<std::shared_ptr<Job>> finished;
  std::unique_lock lock(gWorker.mutex);
  jobs.swap(gWorker.jobs);
  spent.swap(gWorker.spent);
  gWorker.done.wait(lock, [] {
    return !gWorker.busy;
  });
  emptied.swap(gWorker.emptied);
  finished.swap(gWorker.finished);
  lock.unlock();
}
