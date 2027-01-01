// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/resource/ResourceManager.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <exception>
#include <system_error>
#include <thread>
#include <vector>

#include <Windows.h>

#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/CVirtualFileSystem.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/resource/CResourceWatcher.h"
#include "moho/resource/ResourceFactory.h"
#include "moho/serialization/PrefetchHandleBase.h"
#include "moho/sim/SimWorkerPool.h"
#include <mutex>
#include "legacy/thread/Mutex.h"
#include "legacy/thread/Thread.h"

namespace moho
{
  bool res_EnablePrefetching = true;
  int res_PrefetcherActivityDelay = 3; // seconds
  int res_AfterPrefetchDelay = 250;    // milliseconds
  bool res_SpewLoadSpam = false;
  /**
   * Added in our engine implementation. A 32-bit process has too little address space to keep
   * files nobody uses.
   */
  int res_KeepSeconds = sizeof(void*) == 8 ? 120 : 0;
} // namespace moho

namespace
{
  moho::ResourceManager* sResourceManager = nullptr;
  std::once_flag sResourceManagerOnce;

  moho::TConVar<int> gTConVar_res_KeepSeconds(
    "res_KeepSeconds",
    "Seconds a loaded texture, mesh or animation stays in memory after its last use, so the next use doesn't read it "
    "again "
    "(0: not at all).",
    &moho::res_KeepSeconds
  );

  /**
   * Added in our engine implementation (res_KeepSeconds): every resource loaded since the first RES_TrimKept,
   * until it goes unused.
   */
  struct KeptResource
  {
    std::shared_ptr<void> resource;
    std::chrono::steady_clock::time_point used;
  };

  /**
   * Never freed: the list is emptied by RES_DropKept, before what the resources need goes.
   */
  struct KeptResources
  {
    std::mutex lock;
    std::vector<KeptResource> entries;
    std::chrono::steady_clock::time_point trimmed{};
    bool active = false;
  };

  KeptResources& Kept()
  {
    static KeptResources* const kept = new KeptResources();
    return *kept;
  }

  void KeepResource(
    const std::shared_ptr<void>& resource
  )
  {
    KeptResources& kept = Kept();
    const std::lock_guard<std::mutex> guard(kept.lock);
    if (kept.active && moho::res_KeepSeconds > 0) {
      kept.entries.push_back(KeptResource{resource, std::chrono::steady_clock::now()});
    }
  }

  moho::TConVar<bool> gTConVar_res_SpewLoadSpam(
    "res_SpewLoadSpam",
    "If true, spew spam with each resource load.",
    &moho::res_SpewLoadSpam
  );

  moho::TConVar<bool> gTConVar_res_EnablePrefetching(
    "res_EnablePrefetching",
    "If true, enable prefetching.",
    &moho::res_EnablePrefetching
  );

  moho::TConVar<int> gTConVar_res_PrefetcherActivityDelay(
    "res_PrefetcherActivityDelay",
    "Number of seconds to delay prefetching after there is foreground disk activity.",
    &moho::res_PrefetcherActivityDelay
  );

  moho::TConVar<int> gTConVar_res_AfterPrefetchDelay(
    "res_AfterPrefetchDelay",
    "Number of milliseconds to nap after prefetching something.  So the prefetcher thread doesn't bog us down too "
    "much.",
    &moho::res_AfterPrefetchDelay
  );

  /**
   * MSVC8's `std::set<T>::iterator` was mutable -- the const-element rule came with C++11. `fa::set` follows the modern
   * rule, so those writes go through this one accessor; the two ordering fields are never touched.
   */
  [[nodiscard]] moho::ResourceRecord& Record(
    const moho::ResourceRecordSet::iterator it
  ) noexcept
  {
    return const_cast<moho::ResourceRecord&>(*it);
  }

  /**
   * `/dir/file` names a file in the mounted file system; anything else not starting with a single `/` (a relative name,
   * or `//host/...`) is used as given.
   */
  [[nodiscard]] bool IsLiteralName(
    const char* const path
  ) noexcept
  {
    return path != nullptr && path[0] != '\0' && (path[0] != '/' || path[1] == '/');
  }

  /**
   * Where the mounted file system puts `path`; empty when it has no such file.
   */
  [[nodiscard]] fa::string FindMountedFile(
    const char* const path
  )
  {
    fa::string found;
    (void)moho::FILE_GetWaitHandleSet()->mHandle->FindFile(&found, path, nullptr);
    return found;
  }

  /**
   * Sleeps until `until` with the manager unlocked.
   */
  void SleepUnlocked(
    fa::recursive_mutex::scoped_lock& lock,
    const std::chrono::steady_clock::time_point until
  )
  {
    lock.unlock();
    std::this_thread::sleep_until(until);
    lock.lock();
  }

  /**
   * Added in our engine implementation (issue #782): logs the exception a background preload threw. The file then
   * counts as failed, as after a foreground load that throws, until it changes on disk.
   */
  void WarnPreloadFailed(
    const char* const path
  )
  {
    try {
      throw;
    } catch (const std::exception& error) {
      scfa::Warnf("Pre-loading %s failed: %s", path, error.what());
    } catch (...) {
      scfa::Warnf("Pre-loading %s failed", path);
    }
  }
} // namespace

namespace moho
{
  ResourceWatch::ResourceWatch(
    const scfa::StrArg path,
    CResourceWatcher* const watcher
  )
    : mPath(path)
    , mWatcher(watcher)
    , mNotifying(false)
  {}

  ResourceRecord::ResourceRecord(
    const scfa::StrArg name,
    const scfa::RType* const type
  )
    : mId{fa::string(name)}
    , mType(type)
    , mLoading(false)
    , mReloadPending(false)
    , mLoadFailed(false)
  {}

  ResourceRecord::ResourceRecord(
    const ResourceRecord& other
  )
    : mId(other.mId)
    , mType(other.mType)
    , mLoading(false)
    , mReloadPending(false)
    , mLoadFailed(false)
  {}

  ResourceManager::ResourceManager()
    : CDiskWatchListener(nullptr)
    , mRunning(false)
    , mLoadsInProgress(0)
  {
    mLastLoadTime = std::chrono::steady_clock::now();
    DISK_AddWatchListener(this);
  }

  ResourceManager::~ResourceManager() = default;

  /**
   * Takes every event: the records decide what a path means.
   */
  bool ResourceManager::FilterEvent(
    const SDiskWatchEvent&
  )
  {
    return true;
  }

  /**
   * Every record for the path, of any type, forgets its resource, its load failure and its prefetched data; a load in
   * progress is told to run again. The watchers are gathered first and told afterwards, still under the lock.
   */
  void ResourceManager::OnDiskWatchEvent(
    const SDiskWatchEvent& event
  )
  {
    fa::recursive_mutex::scoped_lock lock(mLock);

    const ResourceRecordSet::iterator first = mRecords.lower_bound(ResourceRecord(event.mPath.c_str(), nullptr));
    const ResourceRecordSet::iterator last = mRecords.upper_bound(
      ResourceRecord(event.mPath.c_str(), reinterpret_cast<const scfa::RType*>(~std::uintptr_t{0}))
    );
    if (first == last) {
      return;
    }

    scfa::fastvector_n<ResourceWatch*, 8> changed;
    for (ResourceRecordSet::iterator it = first; it != last; ++it) {
      ResourceRecord& record = Record(it);
      if (record.mLoading) {
        record.mReloadPending = true;
      }
      record.mResource.reset();
      record.mLoadFailed = false;

      const std::shared_ptr<PrefetchData> prefetch = record.mPrefetch.lock();
      if (prefetch) {
        prefetch->mPrefetchData.reset();
        prefetch->mResource.reset();
      }

      for (ResourceWatch* const watch : record.mWatches.owners()) {
        watch->mNotifying = true;
        changed.push_back(watch);
      }
    }

    for (ResourceWatch* const watch : changed) {
      if (watch->mWatcher != nullptr) {
        watch->mWatcher->OnResourceChanged(watch->mPath.c_str());
        watch->mNotifying = false;
      } else {
        delete watch;
      }
    }
  }

  void ResourceManager::ActivatePendingFactories()
  {
    fa::recursive_mutex::scoped_lock lock(mLock);
    mRunning = true;
    for (ResourceFactoryBase* const factory : mPendingFactories) {
      factory->Init();
      mFactories.insert(std::make_pair(factory->mResourceType, factory));
    }
    mPendingFactories.clear();
  }

  /**
   * Before the manager starts, a factory waits in the pending list; after, it
   * registers under its resource type straight away.
   */
  void ResourceManager::AttachFactory(
    ResourceFactoryBase* const factory
  )
  {
    fa::recursive_mutex::scoped_lock lock(mLock);
    if (mRunning) {
      mFactories.insert(std::make_pair(factory->mResourceType, factory));
    } else {
      mPendingFactories.push_back(factory);
    }
  }

  void ResourceManager::DetachFactory(
    ResourceFactoryBase* const factory
  )
  {
    fa::recursive_mutex::scoped_lock lock(mLock);

    const auto registered = mFactories.find(factory->mResourceType);
    if (registered != mFactories.end()) {
      mFactories.erase(registered);
    }

    const auto pending = std::find(mPendingFactories.begin(), mPendingFactories.end(), factory);
    if (pending != mPendingFactories.end()) {
      mPendingFactories.erase(pending);
    }
  }

  ResourceFactoryBase* ResourceManager::FindFactory(
    const scfa::RType* const type
  )
  {
    return mFactories.find(type)->second;
  }

  void ResourceManager::DetachWatcher(
    CResourceWatcher* const watcher
  )
  {
    fa::recursive_mutex::scoped_lock lock(mLock);
    for (ResourceWatch* const watch : watcher->mWatches) {
      if (watch->mNotifying) {
        watch->mWatcher = nullptr;
      } else {
        delete watch;
      }
    }
    watcher->mWatches.ResetStorageToInline();
  }

  void ResourceManager::ShutdownBackgroundThread()
  {
    fa::recursive_mutex::scoped_lock lock(mLock);
    mRunning = false;
    if (mPrefetchThread) {
      mPrefetchQueued.notify_all();
      mLoadFinished.notify_all();
      lock.unlock();
      mPrefetchThread->join();
      mPrefetchThread.reset();
    }
  }

  /**
   * Runs at idle priority. Waits while prefetching is switched off (checking every ten seconds), while the queue is
   * empty, while a foreground load is running, and for `res_PrefetcherActivityDelay` seconds after the last one.
   */
  void ResourceManager::PrefetchThread()
  {
    scfa::SetThreadName(0xFFFFFFFFu, "Prefetcher thread.");
    (void)::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_IDLE);

    fa::recursive_mutex::scoped_lock lock(mLock);
    while (mRunning) {
      if (!res_EnablePrefetching) {
        SleepUnlocked(lock, std::chrono::steady_clock::now() + std::chrono::seconds(10));
        continue;
      }

      if (mPrefetchQueue.empty()) {
        mPrefetchQueued.wait(lock);
        continue;
      }

      if (mLoadsInProgress != 0) {
        mLoadFinished.wait(lock);
        continue;
      }

      const auto quietUntil = mLastLoadTime + std::chrono::seconds(res_PrefetcherActivityDelay);
      if (std::chrono::steady_clock::now() < quietUntil) {
        SleepUnlocked(lock, quietUntil);
        continue;
      }

      const std::shared_ptr<PrefetchData> prefetch = mPrefetchQueue.front().lock();
      mPrefetchQueue.pop_front();
      if (!prefetch) {
        continue;
      }

      ResourceRecord* const record = prefetch->mRecord;
      if (record->mLoading || record->mLoadFailed) {
        continue;
      }

      prefetch->mResource = record->mResource.lock();
      if (prefetch->mResource) {
        continue;
      }

      ResourceFactoryBase* const factory = FindFactory(record->mType);
      const platform::LoaderId loader =
        platform::LoaderId::Current(); // before the flag: its cleanup below covers all after
      record->mLoading = true;
      record->mLoader = loader;
      lock.unlock();
      if (res_SpewLoadSpam) {
        scfa::Debugf("Pre-loading %s resource from %s", record->mType->GetName(), record->mId.name.c_str());
      }
      std::shared_ptr<void> preloaded;
      bool threw = false;
      try {
        preloaded = factory->Preload(record->mId.name.c_str(), factory->mPrefetchType);
      } catch (...) {
        // Issue #782: a throw left the record loading for good, and ended this thread with the process.
        WarnPreloadFailed(record->mId.name.c_str());
        threw = true;
      }
      lock.lock();
      prefetch->mPrefetchData =
        std::move(preloaded); // Changed in our engine implementation: under the lock, IsPrefetched reads it

      if (record->mReloadPending) {
        record->mReloadPending = false;
        mPrefetchQueue.push_front(prefetch);
      } else if (threw) {
        record->mLoadFailed = true; // issue #782: failed, as a foreground load that throws is
      }
      mLoadFinished.notify_all();
      record->mLoading = false;

      SleepUnlocked(lock, std::chrono::steady_clock::now() + std::chrono::milliseconds(res_AfterPrefetchDelay));
    }
  }

  namespace
  {
    /**
     * Added in our engine implementation: the queue of PrefetchResourceSoon. Never freed: its worker may
     * outlive the statics.
     */
    struct SoonQueue
    {
      fa::deque<std::weak_ptr<PrefetchData>> queue;
      fa::condition queued;
      bool started = false;
    };

    SoonQueue& Soon()
    {
      static SoonQueue* const soon = new SoonQueue();
      return *soon;
    }
  } // namespace

  void ResourceManager::PreloadLocked(
    const std::shared_ptr<PrefetchData>& prefetch,
    fa::recursive_mutex::scoped_lock& lock
  )
  {
    ResourceRecord* const record = prefetch->mRecord;
    if (record->mLoading || record->mLoadFailed || prefetch->mPrefetchData) {
      return;
    }
    prefetch->mResource = record->mResource.lock();
    if (prefetch->mResource) {
      return;
    }
    ResourceFactoryBase* const factory = FindFactory(record->mType);
    const platform::LoaderId loader =
      platform::LoaderId::Current(); // before the flag: its cleanup below covers all after
    record->mLoading = true;
    record->mLoader = loader;
    lock.unlock();
    std::shared_ptr<void> preloaded;
    bool threw = false;
    try {
      preloaded = factory->Preload(record->mId.name.c_str(), factory->mPrefetchType);
    } catch (...) {
      WarnPreloadFailed(record->mId.name.c_str()); // issue #782, as in PrefetchThread
      threw = true;
    }
    lock.lock();
    prefetch->mPrefetchData = std::move(preloaded);
    if (record->mReloadPending) {
      record->mReloadPending = false;
      prefetch->mPrefetchData.reset();
    } else if (threw) {
      record->mLoadFailed = true;
    }
    record->mLoading = false;
    mLoadFinished.notify_all();
  }

  void ResourceManager::PrefetchSoonThread()
  {
    scfa::SetThreadName(0xFFFFFFFFu, "Prefetch soon thread.");
    (void)::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    SoonQueue& soon = Soon();
    fa::recursive_mutex::scoped_lock lock(mLock);
    while (mRunning) {
      if (soon.queue.empty()) {
        soon.queued.wait(lock);
        continue;
      }
      const std::shared_ptr<PrefetchData> prefetch = soon.queue.front().lock();
      soon.queue.pop_front();
      if (prefetch) {
        PreloadLocked(prefetch, lock);
      }
    }
  }

  PrefetchHandleBase ResourceManager::PrefetchResourceSoon(
    const scfa::StrArg path,
    const scfa::RType* const type
  )
  {
    fa::recursive_mutex::scoped_lock lock(mLock);
    const fa::string name = IsLiteralName(path) ? fa::string(path) : FindMountedFile(path);
    if (name.empty()) {
      return PrefetchHandleBase();
    }
    ResourceRecord& record = RecordFor(name, type);
    std::shared_ptr<PrefetchData> prefetch = record.mPrefetch.lock();
    if (!prefetch) {
      prefetch = std::shared_ptr<PrefetchData>(new PrefetchData(&record));
      record.mPrefetch = prefetch;
    }
    if (const std::shared_ptr<void> resource = record.mResource.lock(); !resource && !prefetch->mPrefetchData) {
      SoonQueue& soon = Soon();
      soon.queue.push_back(prefetch);
      if (soon.started) {
        soon.queued.notify_all();
      } else {
        try {
          CheckWorkerStartLimit(0u);
          std::thread([this] {
            PrefetchSoonThread();
          }).detach();
          soon.started = true; // it waits for `mLock`, held here
        } catch (const std::system_error&) {
          // Read here instead, as callers wait for it; the next one asks again.
          soon.queue.pop_back();
          PreloadLocked(prefetch, lock);
        }
      }
    }
    return PrefetchHandleBase(prefetch);
  }

  bool ResourceManager::IsPrefetched(
    const PrefetchHandleBase& handle
  )
  {
    if (!handle.mPtr) {
      return true;
    }
    fa::recursive_mutex::scoped_lock lock(mLock);
    const ResourceRecord& record = *handle.mPtr->mRecord;
    return handle.mPtr->mPrefetchData != nullptr || record.mLoadFailed || !record.mResource.expired();
  }

  PrefetchHandleBase ResourceManager::PrefetchResource(
    const scfa::StrArg path,
    const scfa::RType* const type
  )
  {
    fa::recursive_mutex::scoped_lock lock(mLock);

    const fa::string name = IsLiteralName(path) ? fa::string(path) : FindMountedFile(path);
    if (name.empty()) {
      return PrefetchHandleBase();
    }

    ResourceRecord& record = RecordFor(name, type);

    std::shared_ptr<PrefetchData> prefetch = record.mPrefetch.lock();
    if (!prefetch) {
      prefetch = std::shared_ptr<PrefetchData>(new PrefetchData(&record));
      record.mPrefetch = prefetch;
    }

    if (const std::shared_ptr<void> resource = record.mResource.lock(); !resource) {
      mPrefetchQueue.push_back(prefetch);
      if (mPrefetchThread) {
        mPrefetchQueued.notify_all();
      } else {
        try {
          CheckWorkerStartLimit(0u);
          mPrefetchThread.reset(new fa::thread([this]() {
            PrefetchThread();
          }));
        } catch (const std::system_error&) {
          // As in PrefetchResourceSoon.
          mPrefetchQueue.pop_back();
          PreloadLocked(prefetch, lock);
        }
      }
    }

    PrefetchHandleBase handle(prefetch);
    return handle;
  }

  /**
   * A name that is neither literal nor a VFS path (empty, or `/:`...) is rejected with a warning; a VFS path the
   * mounted file system has no file for loads as nothing.
   */
  std::shared_ptr<void> ResourceManager::GetResource(
    const scfa::StrArg path,
    CResourceWatcher* const watcher,
    const scfa::RType* const type
  )
  {
    fa::recursive_mutex::scoped_lock lock(mLock);

    fa::string name;
    if (IsLiteralName(path)) {
      name = path;
    } else if (path != nullptr && path[0] == '/' && path[1] != ':' && path[1] != '/') {
      name = FindMountedFile(path);
      if (name.empty()) {
        return std::shared_ptr<void>();
      }
    } else {
      scfa::Warnf("GetResource: Illegal name \"%s\"", path);
      return std::shared_ptr<void>();
    }

    ResourceRecord& record = RecordFor(name, type);

    if (watcher != nullptr) {
      bool watching = false;
      for (const ResourceWatch* const watch : record.mWatches.owners()) {
        if (watch->mWatcher == watcher) {
          watching = true;
          break;
        }
      }
      if (!watching) {
        ResourceWatch* const watch = new ResourceWatch(path, watcher);
        record.mWatches.push_back(watch);
        watcher->mWatches.push_back(watch);
      }
    }

    return LoadRecord(record, lock);
  }

  ResourceRecord& ResourceManager::RecordFor(
    const fa::string& name,
    const scfa::RType* const type
  )
  {
    // the key: the name as the set's order sees it (letters' case apart), then the type
    std::string& key = mRecordKey;
    key.assign(name.c_str(), name.size());
    for (char& letter : key) {
      letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
    }
    key.append(reinterpret_cast<const char*>(&type), sizeof(type));
    if (const auto known = mRecordIndex.find(key); known != mRecordIndex.end()) {
      return *known->second;
    }
    ResourceRecord& record = Record(mRecords.insert(ResourceRecord(name.c_str(), type)).first);
    mRecordIndex.emplace(key, &record);
    return record;
  }

  std::shared_ptr<void> ResourceManager::LoadRecord(
    ResourceRecord& record,
    fa::recursive_mutex::scoped_lock& lock
  )
  {
    const std::shared_ptr<PrefetchData> prefetch = record.mPrefetch.lock();
    while (record.mLoading) {
      const platform::LoaderLift lift(record.mLoader);
      mLoadFinished.wait(lock);
    }

    std::shared_ptr<void> resource = record.mResource.lock();
    if (resource || record.mLoadFailed) {
      return resource;
    }

    ResourceFactoryBase* const factory = FindFactory(record.mType);
    const platform::LoaderId loader = platform::LoaderId::Current(); // before the flag and its cleanup, both below
    const auto finish = [&]() {
      record.mResource = resource;
      if (!resource) {
        record.mLoadFailed = true;
      } else {
        KeepResource(resource);
      }
      record.mLoading = false;
      --mLoadsInProgress;
      mLastLoadTime = std::chrono::steady_clock::now();
      mLoadFinished.notify_all();
    };
    record.mLoading = true;
    record.mLoader = loader;
    ++mLoadsInProgress;
    while (true) {
      lock.unlock();
      try {
        if (prefetch && prefetch->mPrefetchData) {
          if (res_SpewLoadSpam) {
            scfa::Debugf("Completed %s resource prefetched from %s", record.mType->GetName(), record.mId.name.c_str());
          }
          resource =
            factory->LoadFrom(record.mId.name.c_str(), record.mType, prefetch->mPrefetchData, factory->mPrefetchType);
          prefetch->mPrefetchData.reset();
        } else {
          if (res_SpewLoadSpam) {
            scfa::Debugf("Pulling %s resource from %s", record.mType->GetName(), record.mId.name.c_str());
          }
          resource = factory->Load(record.mId.name.c_str(), record.mType);
        }
      } catch (...) {
        // Added in our engine implementation (issue #782): a load that throws is a failed load, as a null one is.
        // The record stayed loading and the next request for the file waited for good. The caller still gets the
        // error; later requests get the failure at once.
        lock.lock();
        if (prefetch) {
          prefetch->mPrefetchData.reset();
        }
        const bool changed = record.mReloadPending; // the file changed meanwhile: the next request tries it again
        record.mReloadPending = false;
        resource.reset();
        finish();
        record.mLoadFailed = !changed;
        throw;
      }
      if (prefetch) {
        prefetch->mResource = resource;
      }
      lock.lock();

      if (!record.mReloadPending) {
        break;
      }
      record.mReloadPending = false;
    }

    finish();
    return resource;
  }

  void RES_EnsureResourceManager()
  {
    static ResourceManager sInstance;
    sResourceManager = &sInstance;
  }

  ResourceManager* RES_GetResourceManager()
  {
    if (sResourceManager == nullptr) {
      std::call_once(sResourceManagerOnce, &RES_EnsureResourceManager);
    }
    return sResourceManager;
  }

  void RES_TrimKept()
  {
    // Released outside the lock: a resource's destructor may come back here through another load.
    std::vector<std::shared_ptr<void>> released;
    KeptResources& kept = Kept();
    const std::lock_guard<std::mutex> guard(kept.lock);
    kept.active = true;
    const auto now = std::chrono::steady_clock::now();
    if (now - kept.trimmed < std::chrono::seconds(1)) {
      return;
    }
    kept.trimmed = now;
    std::erase_if(kept.entries, [&](KeptResource& entry) {
      if (entry.resource.use_count() > 1) {
        entry.used = now;
        return false;
      }
      if (now - entry.used <= std::chrono::seconds(res_KeepSeconds)) {
        return false;
      }
      released.push_back(std::move(entry.resource));
      return true;
    });
  }

  void RES_DropKept()
  {
    std::vector<KeptResource> released;
    KeptResources& kept = Kept();
    const std::lock_guard<std::mutex> guard(kept.lock);
    released.swap(kept.entries);
    kept.active = false;
  }

  std::shared_ptr<void> RES_GetResource(
    const scfa::StrArg path,
    CResourceWatcher* const resourceWatcher,
    const scfa::RType* const resourceType
  )
  {
    return RES_GetResourceManager()->GetResource(path, resourceWatcher, resourceType);
  }

  void RES_ActivatePendingFactories()
  {
    RES_GetResourceManager()->ActivatePendingFactories();
  }

  void RES_Exit()
  {
    RES_GetResourceManager()->ShutdownBackgroundThread();
  }
} // namespace moho
