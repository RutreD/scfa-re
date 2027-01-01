// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Sync.h"
#include "legacy/containers/Map.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/misc/Listener.h"
#include "moho/unit/Broadcaster.h"

namespace moho
{
  class CDiskWatch;

  struct SDiskWatchEvent
  {
    fa::string mPath;
    std::int32_t mActionCode;
    std::uint32_t mTimestampLow;
    std::uint32_t mTimestampHigh;
  };

  struct SDiskWatchOverlapped
  {
    std::uintptr_t mInternal;
    std::uintptr_t mInternalHigh;
    std::uint32_t mOffset;
    std::uint32_t mOffsetHigh;
    void* mEventHandle;
  };

  class CDiskDirWatch
  {
  public:
    /**
     * Binds one watch source to a lower-cased/chopped directory path and opens
     * the Win32 directory handle used by disk watch polling.
     */
    CDiskDirWatch(CDiskWatch* owner, scfa::StrArg directoryPath);

    /**
     * Closes the directory watch handle and releases watch-owned runtime
     * buffers.
     */
    ~CDiskDirWatch();

    /**
     * Polls one directory watch source and dispatches any resulting disk events.
     */
    void Update();

    [[nodiscard]]
    bool HasValidHandle() const;

  private:
    /**
     * Queues one asynchronous `ReadDirectoryChangesW` read for this directory.
     */
    void DoRead();

  public:
    CDiskWatch* mOwner;
    fa::vector<SDiskWatchEvent> mPendingEvents;
    fa::string mDirectoryPath;
    void* mDirectoryHandle;
    fa::vector<std::uint8_t> mReadBuffer;
    SDiskWatchOverlapped mReadOverlapped;
  };

  bool FILE_Wild(scfa::StrArg path, scfa::StrArg pattern, bool caseSensitive = false, char pathSeparator = '\\');

  /**
   * which is also why `OnEvent` below mangles as private (`EAE`). Its
   * `DListItem` node is what `CDiskWatch::mListeners` rings; its own
   * vtable (one pure slot) is what `~CDiskWatchListener` restores before
   * unlinking.
   */
  class CDiskWatchListener : private Listener<const SDiskWatchEvent&>
  {
    friend class CDiskWatch;

  public:
    /**
     * Initializes listener storage and optionally auto-registers it using a wildcard pattern.
     */
    explicit CDiskWatchListener(scfa::StrArg patterns);

    /**
     * Unregisters from the active watch, then clears pattern/event vectors.
     */
    ~CDiskWatchListener();

  private:
    /**
     * `Listener` slot 0: filters one broadcast event and queues or handles it.
     */
    void OnEvent(const SDiskWatchEvent& event) override;

  public:
    virtual bool FilterEvent(const SDiskWatchEvent& event);

    virtual void OnDiskWatchEvent(const SDiskWatchEvent& event);

    [[nodiscard]]
    bool AnyChangesPending();

    void CopyAndClearPendingChanges(fa::vector<SDiskWatchEvent>& outEvents);

  public:
    CDiskWatch* mWatch;
    fa::vector<SDiskWatchEvent> mEvents;
    fa::vector<fa::string> mPatterns;
  };

  class CDiskWatch
  {
  public:
    /**
     * Lower-cased directory path -> the watcher reading that directory.
     */
    using DiskWatchMap = fa::map<fa::string, CDiskDirWatch*>;

    /**
     * Initializes watch-list sentinel links and synchronization state.
     */
    CDiskWatch();

    /**
     * Unlinks listeners, releases all watched directories, and tears down the
     * lock/sentinel state.
     */
    ~CDiskWatch();

    void AddListener(CDiskWatchListener* listener);

    void RemoveListener(CDiskWatchListener* listener);

    /**
     * Adds one lower-cased directory watch source to the watch map when not
     * already present.
     */
    bool AddDirectory(scfa::StrArg directoryPath);

    /**
     * Removes one lower-cased watch directory from the watch map and destroys
     * its owned `CDiskDirWatch` instance.
     */
    bool RemoveDirectoryW(scfa::StrArg directoryPath);

    [[nodiscard]]
    bool EnablePrivileges() const;

  private:
    /**
     * Opens the current process token and enables/disables one named privilege.
     */
    [[nodiscard]]
    bool EnablePrivilege(const fa::string& privilegeName, bool enable = true) const;

  public:
    /**
     * Locks the watch map and runs `CDiskDirWatch::Update()` for each registered
     * directory watcher entry.
     */
    void WatchQuery();

  public:
    Broadcaster<const SDiskWatchEvent&> mListeners;
    scfa::core::SharedLock mLock;
    std::uint8_t mOpaque10[0x08];
    DiskWatchMap mDirWatchMap;
  };

  bool DISK_AddWatchDirectory(scfa::StrArg directoryPath);

  bool DISK_RemoveWatchDirectory(scfa::StrArg directoryPath);

  void DISK_AddWatchListener(CDiskWatchListener* listener);

  void DISK_RemoveWatchListener(CDiskWatchListener* listener);

  void DISK_ResetWatch();

  /**
   * Ensures the global disk-watch singleton exists, then pumps one watch-query
   * update pass.
   */
  void DISK_UpdateWatcher();

  /**
   * Added in our engine implementation: tells every disk-watch listener that these disk paths changed (a "modified"
   * event each, as the directory watch reports one), and drops their cached file info.
   */
  void DISK_NotifyChanged(const fa::vector<fa::string>& paths);
} // namespace moho
