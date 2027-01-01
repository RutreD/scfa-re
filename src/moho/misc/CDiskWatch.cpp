// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CDiskWatch.h"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "scfa/core/time/Timer.h"
#include "scfa/core/utils/Logging.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/XFileError.h"

namespace moho
{
  fa::string WIN_GetLastError();
  std::uint32_t PLAT_GetCallStack(void* contextRecord, std::uint32_t maxFrames, std::uintptr_t* outFrames);
} // namespace moho

using namespace moho;

/**
 * GUARDED(platform): all of this file: a change of a file in a folder is reported.
 * - **Place:**
 * https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/files-and-paths.md#changes-in-a-folder
 * - **Differs:** Windows tells of changes by itself, elsewhere the folder is read again and compared.
 * - **Right:** each file that was written, made or removed is reported once.
 * - **Use:** moho::CDiskWatch, for the files that a mod's author changes while the game runs.
 * - **Never:** a decision of the simulation by it.
 * - **Test:** DiskWatch.ReportsAFileWrittenIntoAWatchedDirectory
 */
namespace
{
  /**
   * Never destroyed: a static initialiser elsewhere can create the watch, and register
   * DISK_ResetWatch with atexit, before this file's initialiser registers the mutex's
   * destructor, which then runs first at exit. bionic's FORTIFY aborts the process
   * when DISK_ResetWatch then locks the destroyed mutex.
   */
  [[clang::no_destroy]] std::mutex gDiskWatchInitMutex;
  CDiskWatch* gDiskWatch = nullptr;
  constexpr std::size_t kDefaultReadBufferSize = 0x1000u;
#if SCFA_PLATFORM_WINDOWS
  constexpr DWORD kDirectoryNotifyFilter =
    FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE;
#endif
  constexpr float kPendingEventDispatchDelayMs = 250.0f;
  constexpr const char* kEnablePrivilegesWarning =
    "CDiskWatch::EnablePrivileges: Unable to enable privilege: %s -- GetLastError(): %d "
    "Notifications may not work correctly owing to insufficient access rights/process privileges.";
#if SCFA_PLATFORM_WINDOWS
  constexpr const char* kReadDirectoryChangesFailedWarning = "CDiskWatch::Read() errors: %s";
  constexpr const char* kGetOverlappedResultFailedWarning = "CDiskWatch::Check(): GetOverlappedResult() errors: %s";
#endif

#if SCFA_PLATFORM_WINDOWS
  [[nodiscard]]
  int ComparePathViews(
    const std::string_view lhs,
    const std::string_view rhs
  )
  {
    const std::size_t sharedCount = std::min(lhs.size(), rhs.size());
    const int sharedResult = sharedCount == 0 ? 0 : std::memcmp(lhs.data(), rhs.data(), sharedCount);
    if (sharedResult != 0) {
      return sharedResult;
    }
    if (lhs.size() == rhs.size()) {
      return 0;
    }
    return lhs.size() < rhs.size() ? -1 : 1;
  }

  [[nodiscard]]
  int CompareDirectoryKeys(
    const fa::string& lhs,
    const fa::string& rhs
  )
  {
    return ComparePathViews(lhs.view(), rhs.view());
  }
#endif

  [[noreturn]] void ThrowFileWildError(
    const char* const message
  )
  {
    std::uintptr_t callstack[32]{};
    const std::uint32_t frameCount = moho::PLAT_GetCallStack(nullptr, 32u, callstack);
    const fa::string fullMessage =
      scfa::STR_Printf("%s: %s", "Moho::FILE_Wild", message != nullptr ? message : "File error.");
    throw moho::XFileError(fullMessage.to_std(), callstack, frameCount);
  }

  /**
   * Performs recursive wildcard matching with `*` and `?`, using case-folded
   * character comparison.
   */
  [[nodiscard]] bool FileWildMatch(
    const char* const path,
    const char* const pattern
  )
  {
    const char* currentPattern = pattern;
    const char token = *currentPattern;
    if (token == '\0') {
      return *path == '\0';
    }

    if (token == '*') {
      if (FileWildMatch(path, currentPattern + 1)) {
        return true;
      }
      if (*path == '\0') {
        return false;
      }
    } else if (token == '?') {
      return *path != '\0' && FileWildMatch(path + 1, currentPattern + 1);
    } else {
      const int pathFolded = std::tolower(static_cast<unsigned char>(*path));
      const int patternFolded = std::tolower(static_cast<unsigned char>(token));
      if (pathFolded != patternFolded) {
        return false;
      }
      currentPattern += 1;
    }

    return FileWildMatch(path + 1, currentPattern);
  }

#if SCFA_PLATFORM_WINDOWS
  [[nodiscard]]
  OVERLAPPED* AsOverlapped(
    CDiskDirWatch& watch
  )
  {
    return reinterpret_cast<OVERLAPPED*>(&watch.mReadOverlapped);
  }

  [[maybe_unused]] [[nodiscard]]
  const OVERLAPPED* AsOverlapped(
    const CDiskDirWatch& watch
  )
  {
    return reinterpret_cast<const OVERLAPPED*>(&watch.mReadOverlapped);
  }

  [[nodiscard]]
  int ToDiskWatchActionCode(
    const DWORD notifyAction
  )
  {
    switch (notifyAction) {
    case FILE_ACTION_ADDED:
      return 1;
    case FILE_ACTION_REMOVED:
      return 2;
    case FILE_ACTION_MODIFIED:
      return 3;
    case FILE_ACTION_RENAMED_OLD_NAME:
      return 4;
    case FILE_ACTION_RENAMED_NEW_NAME:
      return 5;
    default:
      return 0;
    }
  }

  [[nodiscard]]
  fa::string NotifyFileNameToUtf8(
    const FILE_NOTIFY_INFORMATION& notifyRecord
  )
  {
    const std::wstring wideName(notifyRecord.FileName, notifyRecord.FileNameLength / sizeof(wchar_t));
    return scfa::STR_WideToUtf8(wideName.c_str());
  }
#endif

#if SCFA_PLATFORM_WINDOWS
  void SetEventTimestampFromTimer(
    SDiskWatchEvent& event,
    const scfa::time::Timer& timer
  )
  {
    const std::uint64_t rawTimestamp = static_cast<std::uint64_t>(timer.mTime);
    event.mTimestampLow = static_cast<std::uint32_t>(rawTimestamp & 0xFFFFFFFFu);
    event.mTimestampHigh = static_cast<std::uint32_t>(rawTimestamp >> 32u);
  }
#endif

  [[nodiscard]]
  std::uint64_t GetEventTimestamp(
    const SDiskWatchEvent& event
  )
  {
    return (static_cast<std::uint64_t>(event.mTimestampHigh) << 32u) | static_cast<std::uint64_t>(event.mTimestampLow);
  }

  [[nodiscard]]
  bool IsPendingEventReady(
    const SDiskWatchEvent& event
  )
  {
    const std::uint64_t timestamp = GetEventTimestamp(event);
    const std::uint64_t now = static_cast<std::uint64_t>(scfa::time::GetCycle());
    const std::uint64_t elapsedCycles = now >= timestamp ? now - timestamp : 0u;
    return scfa::time::CyclesToMilliseconds(static_cast<LONGLONG>(elapsedCycles)) >= kPendingEventDispatchDelayMs;
  }

#if SCFA_PLATFORM_WINDOWS
  [[nodiscard]]
  bool IsDuplicateEvent(
    const fa::vector<SDiskWatchEvent>& queuedEvents,
    const fa::string& eventPath,
    const int actionCode
  )
  {
    for (const auto& queuedEvent : queuedEvents) {
      if (queuedEvent.mActionCode == actionCode && CompareDirectoryKeys(queuedEvent.mPath, eventPath) == 0) {
        return true;
      }
    }
    return false;
  }
#endif

  [[nodiscard]]
  bool IsFileStillWriterLocked(
    const SDiskWatchEvent& event
  )
  {
#if SCFA_PLATFORM_WINDOWS
    if (event.mActionCode != FILE_ACTION_MODIFIED) {
      return false;
    }

    const std::wstring widePath = scfa::STR_Utf8ToWide(event.mPath.c_str());
    const HANDLE fileHandle = ::CreateFileW(
      widePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_READ_ATTRIBUTES, nullptr
    );

    const bool locked = fileHandle == INVALID_HANDLE_VALUE && ::GetLastError() == ERROR_SHARING_VIOLATION;
    if (fileHandle != INVALID_HANDLE_VALUE) {
      (void)::CloseHandle(fileHandle);
    }
    return locked;
#else
    // Added in our engine implementation (dedicated-server plan WPL.5): POSIX has no sharing
    // violations to wait out.
    (void)event;
    return false;
#endif
  }

  /**
   * Lazily creates the process-wide CDiskWatch singleton and registers reset
   * cleanup with `atexit`.
   */
  void EnsureDiskWatchInitialized()
  {
    std::lock_guard<std::mutex> lock(gDiskWatchInitMutex);
    if (gDiskWatch != nullptr) {
      return;
    }

    gDiskWatch = new CDiskWatch();
    std::atexit(&DISK_ResetWatch);
  }
} // namespace

bool moho::FILE_Wild(
  const scfa::StrArg path,
  const scfa::StrArg pattern,
  const bool caseSensitive,
  const char /*pathSeparator*/
)
{
  (void)caseSensitive;

  if (path == nullptr || path[0] == '\0') {
    ThrowFileWildError("Void argument.");
  }
  if (pattern == nullptr || pattern[0] == '\0') {
    ThrowFileWildError("Void argument.");
  }

  std::string normalizedPath(path);
  if (!normalizedPath.contains('.')) {
    normalizedPath.push_back('.');
  }

  std::string patternList(pattern);
  char* currentPattern = patternList.data();
  while (currentPattern != nullptr) {
    char* separator = std::strchr(currentPattern, ';');
    if (separator != nullptr) {
      *separator = '\0';
    }

    if (FileWildMatch(normalizedPath.c_str(), currentPattern)) {
      return true;
    }

    if (separator == nullptr) {
      return false;
    }
    currentPattern = separator + 1;
  }

  return false;
}

CDiskDirWatch::CDiskDirWatch(
  CDiskWatch* const owner,
  const scfa::StrArg directoryPath
)
  : mOwner(owner)
  , mPendingEvents()
  , mDirectoryPath(scfa::STR_Chop(directoryPath, '/'))
  , mDirectoryHandle(INVALID_HANDLE_VALUE)
  , mReadBuffer()
  , mReadOverlapped{}
{
  mReadBuffer.resize(kDefaultReadBufferSize, 0u);

  const char* const watchPath = mDirectoryPath.c_str();
#if SCFA_PLATFORM_WINDOWS
  // The folder is a mount's, the engine's UTF-8 text (issue #833).
  const HANDLE watchHandle = ::CreateFileW(
    scfa::STR_PathTextToWide(watchPath).c_str(),
    FILE_READ_DATA,
    FILE_SHARE_READ | FILE_SHARE_WRITE,
    nullptr,
    OPEN_EXISTING,
    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
    nullptr
  );
  mDirectoryHandle = watchHandle;

  if (watchHandle == INVALID_HANDLE_VALUE) {
    const fa::string errorText = WIN_GetLastError();
    scfa::Warnf("CDiskWatch(\"%s\") errors: %s", watchPath, errorText.c_str());
    return;
  }

  scfa::Logf("Tracking directory \"%s\"", directoryPath != nullptr ? directoryPath : "");
  DoRead();
#else
  // Added in our engine implementation (dedicated-server plan WPL.5): directories are not watched on POSIX; the handle
  // stays invalid, so CDiskWatch::AddDirectory reports the directory as not added.
  scfa::Warnf("CDiskWatch(\"%s\") failed: directory watching is not available on this platform", watchPath);
#endif
}

CDiskDirWatch::~CDiskDirWatch()
{
#if SCFA_PLATFORM_WINDOWS
  const HANDLE watchHandle = static_cast<HANDLE>(mDirectoryHandle);
  if (watchHandle != INVALID_HANDLE_VALUE) {
    (void)::CancelIo(watchHandle);
    (void)::CloseHandle(watchHandle);
  }
#endif
  mDirectoryHandle = INVALID_HANDLE_VALUE;

  mReadBuffer.clear();
  mPendingEvents.clear();
}

/**
 * Resets the overlapped state and schedules one asynchronous
 * `ReadDirectoryChangesW` pass for this watched directory.
 */
void CDiskDirWatch::DoRead()
{
#if SCFA_PLATFORM_WINDOWS
  const HANDLE watchHandle = static_cast<HANDLE>(mDirectoryHandle);
  if (watchHandle == INVALID_HANDLE_VALUE || mReadBuffer.empty()) {
    return;
  }

  std::memset(&mReadOverlapped, 0, sizeof(mReadOverlapped));

  const BOOL readQueued = ::ReadDirectoryChangesW(
    watchHandle,
    mReadBuffer.data(),
    static_cast<DWORD>(mReadBuffer.size()),
    TRUE,
    kDirectoryNotifyFilter,
    nullptr,
    AsOverlapped(*this),
    nullptr
  );
  if (readQueued != FALSE) {
    return;
  }

  const fa::string errorText = WIN_GetLastError();
  scfa::Warnf(kReadDirectoryChangesFailedWarning, errorText.c_str());
  (void)::CloseHandle(watchHandle);
  mDirectoryHandle = INVALID_HANDLE_VALUE;
#endif
}

/**
 * Drains completed directory-change reads into pending events, re-arms
 * asynchronous reads, and dispatches settled events to watch listeners.
 */
void CDiskDirWatch::Update()
{
#if SCFA_PLATFORM_WINDOWS
  HANDLE watchHandle = static_cast<HANDLE>(mDirectoryHandle);
  while (watchHandle != INVALID_HANDLE_VALUE) {
    DWORD transferredBytes = 0;
    if (::GetOverlappedResult(watchHandle, AsOverlapped(*this), &transferredBytes, FALSE) != FALSE) {
      fa::vector<SDiskWatchEvent> queuedEvents{};

      if (!mReadBuffer.empty()) {
        auto* notifyRecord = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(mReadBuffer.data());
        while (notifyRecord != nullptr) {
          const fa::string leafNameUtf8 = NotifyFileNameToUtf8(*notifyRecord);

          SDiskWatchEvent event{};
          event.mPath = scfa::STR_Printf("%s\\%s", mDirectoryPath.c_str(), leafNameUtf8.c_str());
          event.mActionCode = ToDiskWatchActionCode(notifyRecord->Action);

          const scfa::time::Timer timestamp{};
          SetEventTimestampFromTimer(event, timestamp);

          if (!IsDuplicateEvent(queuedEvents, event.mPath, event.mActionCode)) {
            queuedEvents.push_back(event);
          }

          if (notifyRecord->NextEntryOffset == 0u) {
            break;
          }

          notifyRecord = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(
            reinterpret_cast<const std::uint8_t*>(notifyRecord) + notifyRecord->NextEntryOffset
          );
        }
      }

      for (const auto& event : queuedEvents) {
        mPendingEvents.push_back(event);
      }

      DoRead();
    } else {
      if (::GetLastError() == ERROR_IO_INCOMPLETE) {
        break;
      }

      const fa::string errorText = WIN_GetLastError();
      scfa::Warnf(kGetOverlappedResultFailedWarning, errorText.c_str());
      DoRead();
    }

    watchHandle = static_cast<HANDLE>(mDirectoryHandle);
  }
#endif

  for (auto* eventIt = mPendingEvents.begin(); eventIt != mPendingEvents.end();) {
    if (!IsPendingEventReady(*eventIt)) {
      ++eventIt;
      continue;
    }

    if (!IsFileStillWriterLocked(*eventIt)) {
      DISK_InvalidateFileInfoCache(eventIt->mPath.c_str());

      mOwner->mListeners.BroadcastEvent(*eventIt);
    }

    eventIt = mPendingEvents.erase(eventIt);
  }
}

bool CDiskDirWatch::HasValidHandle() const
{
  return static_cast<HANDLE>(mDirectoryHandle) != INVALID_HANDLE_VALUE;
}

CDiskWatchListener::CDiskWatchListener(
  const scfa::StrArg patterns
)
  : mWatch(nullptr)
  , mEvents()
  , mPatterns()
{
  if (patterns && patterns[0] != '\0') {
    mPatterns.push_back(fa::string(patterns));
    DISK_AddWatchListener(this);
  }
}

CDiskWatchListener::~CDiskWatchListener()
{
  if (mWatch != nullptr) {
    mWatch->RemoveListener(this);
  }
  mPatterns.clear();
  mEvents.clear();
}

void CDiskWatchListener::OnEvent(
  const SDiskWatchEvent& event
)
{
  if (FilterEvent(event)) {
    OnDiskWatchEvent(event);
  }
}

bool CDiskWatchListener::FilterEvent(
  const SDiskWatchEvent& event
)
{
  if (mPatterns.empty()) {
    return true;
  }

  const char* const path = event.mPath.c_str();
  for (const auto& pattern : mPatterns) {
    if (FILE_Wild(path, pattern.c_str())) {
      return true;
    }
  }
  return false;
}

void CDiskWatchListener::OnDiskWatchEvent(
  const SDiskWatchEvent& event
)
{
  mEvents.push_back(event);
}

bool CDiskWatchListener::AnyChangesPending()
{
  if (mWatch == nullptr) {
    return !mEvents.empty();
  }

  scfa::core::func_LockShared(&mWatch->mLock);
  const bool pending = !mEvents.empty();
  scfa::core::func_UnlockShared(&mWatch->mLock);
  return pending;
}

void CDiskWatchListener::CopyAndClearPendingChanges(
  fa::vector<SDiskWatchEvent>& outEvents
)
{
  outEvents = fa::vector<SDiskWatchEvent>{};

  if (mWatch == nullptr) {
    std::swap(outEvents, mEvents);
    return;
  }

  scfa::core::func_LockShared(&mWatch->mLock);
  std::swap(outEvents, mEvents);
  scfa::core::func_UnlockShared(&mWatch->mLock);
}

CDiskWatch::CDiskWatch()
  : mListeners()
  , mLock()
  , mOpaque10{}
  , mDirWatchMap{}
{
  (void)EnablePrivileges();
}

/**
 * Deletes every watched directory. The rest is member teardown: the map, the lock and the listener ring head. Listeners
 * are not visited; each one still names this watch and removes itself in its own destructor.
 */
CDiskWatch::~CDiskWatch()
{
  for (auto& entry : mDirWatchMap) {
    delete entry.second;
  }
}

void CDiskWatch::AddListener(
  CDiskWatchListener* const listener
)
{
  scfa::core::func_LockShared(&mLock);
  mListeners.AddListener(listener);
  listener->mWatch = this;
  scfa::core::func_UnlockShared(&mLock);
}

void CDiskWatch::RemoveListener(
  CDiskWatchListener* const listener
)
{
  scfa::core::func_LockShared(&mLock);
  listener->ListUnlink();
  listener->mWatch = nullptr;
  scfa::core::func_UnlockShared(&mLock);
}

bool CDiskWatch::AddDirectory(
  const scfa::StrArg directoryPath
)
{
  scfa::core::func_LockShared(&mLock);

  const fa::string normalizedPath = scfa::STR_ToLower(directoryPath);
  if (normalizedPath.empty()) {
    scfa::core::func_UnlockShared(&mLock);
    return false;
  }

  if (mDirWatchMap.contains(normalizedPath)) {
    scfa::Warnf("CDiskWatch::AddDirectory(): Attempting to add \"%s\" more than once.", normalizedPath.c_str());
    scfa::core::func_UnlockShared(&mLock);
    return false;
  }

  std::unique_ptr<CDiskDirWatch> dirWatch = std::make_unique<CDiskDirWatch>(this, normalizedPath.c_str());
  if (!dirWatch->HasValidHandle()) {
    scfa::core::func_UnlockShared(&mLock);
    return false;
  }

  if (!mDirWatchMap.insert({normalizedPath, dirWatch.get()}).second) {
    scfa::core::func_UnlockShared(&mLock);
    return false;
  }

  dirWatch.release();
  scfa::core::func_UnlockShared(&mLock);
  return true;
}

bool CDiskWatch::RemoveDirectoryW(
  const scfa::StrArg directoryPath
)
{
  scfa::core::func_LockShared(&mLock);

  const fa::string normalizedPath = scfa::STR_ToLower(directoryPath);
  const DiskWatchMap::iterator watched = mDirWatchMap.find(normalizedPath);
  if (watched == mDirWatchMap.end()) {
    scfa::Warnf("CDiskWatch::RemoveDirectory(): \"%s\" was not monitored.", normalizedPath.c_str());
    scfa::core::func_UnlockShared(&mLock);
    return false;
  }

  delete watched->second;
  watched->second = nullptr;
  (void)mDirWatchMap.erase(watched);

  scfa::core::func_UnlockShared(&mLock);
  return true;
}

bool CDiskWatch::EnablePrivileges() const
{
  fa::vector<fa::string> privilegeNames{};
  privilegeNames.push_back(scfa::STR_WideToUtf8(L"SeBackupPrivilege"));
  privilegeNames.push_back(scfa::STR_WideToUtf8(L"SeRestorePrivilege"));
  privilegeNames.push_back(scfa::STR_WideToUtf8(L"SeChangeNotifyPrivilege"));

  bool allPrivilegesEnabled = true;
  for (const auto& privilegeName : privilegeNames) {
    if (EnablePrivilege(privilegeName, true)) {
      continue;
    }

    const DWORD lastError = ::GetLastError();
    scfa::Warnf(kEnablePrivilegesWarning, privilegeName.c_str(), lastError);
    allPrivilegesEnabled = false;
  }

  return allPrivilegesEnabled;
}

bool CDiskWatch::EnablePrivilege(
  const fa::string& privilegeName,
  const bool enable
) const
{
#if SCFA_PLATFORM_WINDOWS
  HANDLE tokenHandle = nullptr;
  const HANDLE currentProcess = ::GetCurrentProcess();
  if (!::OpenProcessToken(currentProcess, TOKEN_ADJUST_PRIVILEGES, &tokenHandle)) {
    return false;
  }

  TOKEN_PRIVILEGES newState{};
  newState.PrivilegeCount = 1;
  if (!::LookupPrivilegeValueA(nullptr, privilegeName.c_str(), &newState.Privileges[0].Luid)) {
    (void)::CloseHandle(tokenHandle);
    return false;
  }

  newState.Privileges[0].Attributes = enable ? SE_PRIVILEGE_ENABLED : 0u;
  (void)::AdjustTokenPrivileges(tokenHandle, FALSE, &newState, sizeof(newState), nullptr, nullptr);
  const bool success = ::GetLastError() == ERROR_SUCCESS;

  (void)::CloseHandle(tokenHandle);
  return success;
#else
  // Added in our engine implementation (dedicated-server plan WPL.5): POSIX has no process
  // privileges to enable.
  (void)privilegeName;
  (void)enable;
  return true;
#endif
}

void CDiskWatch::WatchQuery()
{
  scfa::core::func_LockShared(&mLock);

  for (const auto& [directoryPath, dirWatch] : mDirWatchMap) {
    if (dirWatch != nullptr) {
      dirWatch->Update();
    }
  }

  scfa::core::func_UnlockShared(&mLock);
}

void moho::DISK_NotifyChanged(
  const fa::vector<fa::string>& paths
)
{
  if (paths.empty()) {
    return;
  }
  EnsureDiskWatchInitialized();
  if (gDiskWatch == nullptr) {
    return;
  }
  constexpr std::int32_t kDiskActionModified = 3; // FILE_ACTION_MODIFIED, as the directory watch reports a change
  scfa::core::func_LockShared(&gDiskWatch->mLock);
  for (const fa::string& path : paths) {
    DISK_InvalidateFileInfoCache(path.c_str());
    SDiskWatchEvent event{};
    event.mPath = path;
    event.mActionCode = kDiskActionModified;
    gDiskWatch->mListeners.BroadcastEvent(event);
  }
  scfa::core::func_UnlockShared(&gDiskWatch->mLock);
}

bool moho::DISK_AddWatchDirectory(
  const scfa::StrArg directoryPath
)
{
  EnsureDiskWatchInitialized();
  if (gDiskWatch == nullptr) {
    return false;
  }

  return gDiskWatch->AddDirectory(directoryPath);
}

bool moho::DISK_RemoveWatchDirectory(
  const scfa::StrArg directoryPath
)
{
  EnsureDiskWatchInitialized();
  if (gDiskWatch == nullptr) {
    return false;
  }

  return gDiskWatch->RemoveDirectoryW(directoryPath);
}

void moho::DISK_AddWatchListener(
  CDiskWatchListener* const listener
)
{
  if (listener == nullptr) {
    return;
  }

  EnsureDiskWatchInitialized();
  gDiskWatch->AddListener(listener);
}

void moho::DISK_RemoveWatchListener(
  CDiskWatchListener* const listener
)
{
  if (listener == nullptr) {
    return;
  }

  EnsureDiskWatchInitialized();
  gDiskWatch->RemoveListener(listener);
}

void moho::DISK_UpdateWatcher()
{
  EnsureDiskWatchInitialized();
  if (gDiskWatch != nullptr) {
    gDiskWatch->WatchQuery();
  }
}

void moho::DISK_ResetWatch()
{
  std::lock_guard<std::mutex> lock(gDiskWatchInitMutex);
  delete gDiskWatch;
  gDiskWatch = nullptr;
}
