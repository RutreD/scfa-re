// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "legacy/thread/Condition.h"
#include "legacy/thread/Thread.h"
#include <memory>
#include <string>
#include <unordered_map>
#include "scfa/core/containers/String.h"
#include "legacy/containers/Deque.h"
#include "legacy/containers/Map.h"
#include "legacy/containers/Set.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/containers/TDatList.h"
#include "moho/misc/CDiskWatch.h"
#include "moho/resource/RResId.h"
#include "platform/LoaderLift.h"

namespace scfa
{
  class RType;
}

namespace moho
{
  class CResourceWatcher;
  class PrefetchData;
  class PrefetchHandleBase;
  class ResourceFactoryBase;

  /**
   * One watcher's interest in one resource. It sits on two lists at once: the
   * record's watch list (this node's links) and the watcher's own vector of
   * watch pointers, which is how either side can find and free it.
   */
  struct ResourceWatch : TDatListItem<ResourceWatch, void>
  {
    ResourceWatch(scfa::StrArg path, CResourceWatcher* watcher);

    fa::string mPath;
    CResourceWatcher* mWatcher; // cleared when the watcher dies mid-notification
    bool mNotifying;            // set while `OnDiskWatchEvent` holds this node
  };

  /**
   * The manager's record for one (path, type) pair: the loaded resource (held
   * weakly, so it unloads once its last user lets go), the prefetch payload,
   * the load state, and who wants to hear about the file changing.
   */
  struct ResourceRecord
  {
    /**
     * A fresh, idle record for `name`; also the probe every lookup builds.
     */
    ResourceRecord(scfa::StrArg name, const scfa::RType* type);

    /**
     * Copies only the key; the copy starts idle with an empty watch list. The
     * record set's node builder inlines the same body.
     */
    ResourceRecord(const ResourceRecord& other);
    ResourceRecord& operator=(const ResourceRecord&) = delete;

    RResId mId;
    const scfa::RType* mType;
    bool mLoading;
    platform::LoaderId mLoader; // the thread that loads it, while mLoading
    bool mReloadPending;        // the file changed while it was loading
    std::weak_ptr<void> mResource;
    bool mLoadFailed;
    std::weak_ptr<PrefetchData> mPrefetch;
    TDatList<ResourceWatch, void> mWatches;
  };

  /**
   * Orders records by case-insensitive name, then by the type pointer.
   */
  struct ResourceRecordLess
  {
    [[nodiscard]] bool operator()(
      const ResourceRecord& lhs,
      const ResourceRecord& rhs
    ) const noexcept
    {
      const int compare = _stricmp(lhs.mId.name.c_str(), rhs.mId.name.c_str());
      return compare < 0 || (compare == 0 && lhs.mType < rhs.mType);
    }
  };

  /**
   * The record itself is the element.
   */
  using ResourceRecordSet = fa::set<ResourceRecord, ResourceRecordLess>;

  /**
   * Loads, caches and hot-reloads every file-backed resource. A resource is
   * held weakly, so it lives exactly as long as someone holds what
   * `GetResource` returned; a prefetch handle holds its resource strongly
   * through its `PrefetchData`, which is what keeps a prefetch set loaded.
   */
  class ResourceManager final : public CDiskWatchListener
  {
  public:
    /**
     * Builds the empty manager on `moho::sResourceManager`, stamps the
     * last-load time, and registers with the disk watch.
     */
    ResourceManager();

    /**
     * Member teardown only: the worker thread object is deleted first (the last member), then the conditions, queue,
     * records, factory map and pending list, the lock and the disk-watch listener base.
     */
    ~ResourceManager();

    bool FilterEvent(const SDiskWatchEvent& event) override;

    /**
     * Forgets every record for the changed path (whatever its type), drops the prefetched data, and tells each watcher;
     * a load in flight is flagged to run again.
     */
    void OnDiskWatchEvent(const SDiskWatchEvent& event) override;

    /**
     * Starts the manager: `Init`s every factory attached so far and registers
     * it under its resource type.
     */
    void ActivatePendingFactories();

    void AttachFactory(ResourceFactoryBase* factory);

    void DetachFactory(ResourceFactoryBase* factory);

    /**
     * The factory registered for `type`. There is no miss check: a record is
     * only ever made for a registered type.
     */
    [[nodiscard]] ResourceFactoryBase* FindFactory(const scfa::RType* type);

    /**
     * `~CResourceWatcher`'s half of the watch bookkeeping: frees each of the watcher's watches, except one
     * `OnDiskWatchEvent` is still holding, which is only detached so the event loop frees it.
     */
    void DetachWatcher(CResourceWatcher* watcher);

    /**
     * Stops the manager: clears the running flag, wakes the prefetch thread
     * and anything waiting on a load, then joins and deletes the thread.
     */
    void ShutdownBackgroundThread();

    /**
     * Returns the record's prefetch handle for `path`, creating it when there is none, and queues it for the prefetch
     * thread (starting the thread on first use) unless the resource is already loaded.
     */
    [[nodiscard]] PrefetchHandleBase PrefetchResource(scfa::StrArg path, const scfa::RType* type);

    /**
     * Added in our engine implementation: the same for something about to be drawn. A worker of its own preloads it
     * at once, where the prefetch thread waits for seconds without other loads.
     */
    [[nodiscard]] PrefetchHandleBase PrefetchResourceSoon(scfa::StrArg path, const scfa::RType* type);

    /**
     * Added in our engine implementation: true once loading the handle's resource needs no file work (a
     * null handle included).
     */
    [[nodiscard]] bool IsPrefetched(const PrefetchHandleBase& handle);

    /**
     * Resolves `path` (VFS paths through the mounted file system), finds or
     * makes its record, registers `watcher` for changes to it, and loads it.
     */
    [[nodiscard]] std::shared_ptr<void>
    GetResource(scfa::StrArg path, CResourceWatcher* watcher, const scfa::RType* type);

  private:
    /**
     * The prefetch worker: while the manager runs, takes queued prefetches one at a time and preloads each, keeping out
     * of the way of foreground loads and disk activity.
     */
    void PrefetchThread();

    /**
     * Added in our engine implementation: the worker of `PrefetchResourceSoon`.
     */
    void PrefetchSoonThread();

    /**
     * Added in our engine implementation: preloads one queued prefetch. The lock is held on entry and exit and dropped
     * for the file work.
     */
    void PreloadLocked(const std::shared_ptr<PrefetchData>& prefetch, fa::recursive_mutex::scoped_lock& lock);

    /**
     * Waits out a load in progress, then returns the record's live resource, loading it (from prefetched data when
     * there is some) when there is none and it has not failed before.
     */
    [[nodiscard]] std::shared_ptr<void> LoadRecord(ResourceRecord& record, fa::recursive_mutex::scoped_lock& lock);

    /**
     * Added in our engine implementation: the record of (`name`, `type`), a fresh idle one when there was none. Found
     * through an index by the name in lower case; the ordered set compares whole mounted paths at every step.
     */
    [[nodiscard]] ResourceRecord& RecordFor(const fa::string& name, const scfa::RType* type);

    mutable fa::recursive_mutex mLock;
    fa::vector<ResourceFactoryBase*> mPendingFactories;
    fa::map<const scfa::RType*, ResourceFactoryBase*> mFactories;
    bool mRunning;
    int mLoadsInProgress;
    std::chrono::steady_clock::time_point mLastLoadTime;
    ResourceRecordSet mRecords;
    std::unordered_map<std::string, ResourceRecord*> mRecordIndex; // records are never taken out of the set
    std::string mRecordKey;                                        // RecordFor's, kept for its storage
    fa::deque<std::weak_ptr<PrefetchData>> mPrefetchQueue;
    fa::condition mPrefetchQueued;
    fa::condition mLoadFinished;
    std::unique_ptr<fa::thread> mPrefetchThread;
  };

  // `boost::xtime`'s 64-bit `sec` (the time point's 64-bit count here) makes
  // the class 8-aligned.

  /**
   * The `boost::call_once` target that builds the one manager, a function-
   * local static, and publishes it.
   */
  void RES_EnsureResourceManager();

  /**
   * The manager, built on first use; every `RES_*` entry point and every
   * factory constructor inlines this.
   */
  [[nodiscard]] ResourceManager* RES_GetResourceManager();

  /**
   * Added in our engine implementation (res_KeepSeconds): called by the client each frame. Loaded files stay in memory
   * until nothing has used them for that long.
   */
  void RES_TrimKept();

  /**
   * Added in our engine implementation: gives up every kept resource (the end of a match, and
   * before the device goes).
   */
  void RES_DropKept();

  /**
   * `ResourceManager::GetResource` on the singleton; the result owns the
   * resource. Callers `static_pointer_cast` it to the type they asked for.
   */
  [[nodiscard]] std::shared_ptr<void>
  RES_GetResource(scfa::StrArg path, CResourceWatcher* resourceWatcher, const scfa::RType* resourceType);

  /**
   * `ResourceManager::ActivatePendingFactories` on the singleton; `IWinApp`'s
   * startup inlines it.
   */
  void RES_ActivatePendingFactories();

  /**
   * `ResourceManager::ShutdownBackgroundThread` on the singleton.
   */
  void RES_Exit();

  extern bool res_EnablePrefetching;
  extern int res_PrefetcherActivityDelay;
  extern int res_AfterPrefetchDelay;
  extern bool res_SpewLoadSpam;
} // namespace moho
