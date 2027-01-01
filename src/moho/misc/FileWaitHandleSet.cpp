// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/misc/FileWaitHandleSet.h"

#include "scfa/core/utils/Tss.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/misc/CZipFile.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <print>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_map>

#include "scfa/core/streams/FileStream.h"
#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/ScriptChunkCache.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/console/CConCommand.h"
#include "legacy/thread/Mutex.h"
#include "platform/PlatformDefines.h"
#if SCFA_PLATFORM_POSIX // system/files-and-paths#text-of-a-path
#include "platform/posix/NativePath.h"
#endif

namespace moho
{
  fa::string WIN_GetLastError();
}

namespace
{
  /**
   * Stored by every thread that asks for the set (FILE_EnsureWaitHandleSet), always the same address.
   */
  std::atomic<moho::FWaitHandleSet*> sPFWaitHandleSet{nullptr};

  [[nodiscard]] moho::FWaitHandleSet* WaitHandles() noexcept
  {
    return sPFWaitHandleSet.load(std::memory_order_relaxed);
  }

  /**
   * Added in our engine implementation (`DISK_SetAccessTrace`): the trace file, and the
   * lock that keeps the loader, sim and main threads' lines whole.
   */
  std::atomic<std::FILE*> sAccessTrace{nullptr};
  std::mutex sAccessTraceLock;

  constexpr const char* kDiskFindFilesHelpText =
    "files = DiskFindFiles(directory, pattern)\nreturns a list of files in a directory";
  constexpr const char* kDiskGetFileInfoHelpText =
    "info = DiskGetFileInfo(filename)\n"
    "returns a table describing the given file, or false if the file doesn't exist.\n"
    "    info.IsFolder -- true if the filename refers to a folder\n"
    "    info.IsReadOnly -- true if file is read-only\n"
    "    info.SizeBytes -- size of file in bytes\n"
    "    info.LastWriteTime -- timestamp of last write to file";
  constexpr const char* kDiskToLocalHelpText = "localPath = DiskToLocal(SysOrLocalPath)\n"
                                               "Converts a system path to a local path. Leaves\n"
                                               "path alone if already local.";
  constexpr const char* kBasenameHelpText =
    "base = Basename(fullPath,stripExtension?) -- return the last component of a path";
  constexpr const char* kDirnameHelpText = "base = Dirname(fullPath) -- return a path with trailing filename removed";
  constexpr const char* kFileCollapsePathHelpText =
    "path = FileCollapsePath(fullPath) -- collapse out any intermediate /./ or /../ directory names from a path";

  [[nodiscard]] LuaPlus::LuaState* ResolveBindingState(
    lua_State* const luaContext
  ) noexcept
  {
    return luaContext ? luaContext->stateUserData : nullptr;
  }

  /**
   * Releases one heap-allocated disk thread-state error string value.
   */
  void DestroyDiskThreadStateString(
    fa::string* const value
  )
  {
    delete value;
  }

  /**
   * Deletes a thread's error string, when the thread ends or the slot is released.
   */
  struct DiskThreadStateStringDeleter
  {
    static void operator()(
      fa::string* const value
    ) noexcept
    {
      DestroyDiskThreadStateString(value);
    }
  };

  /**
   * Per-thread error-string storage, whose string is deleted when the thread ends. The engine has one wait-handle set,
   * so one slot serves it.
   */
  [[nodiscard]] scfa::core::TssPtr<fa::string, DiskThreadStateStringDeleter>& DiskThreadStateString()
  {
    static auto* const slot = new scfa::core::TssPtr<fa::string, DiskThreadStateStringDeleter>();
    return *slot;
  }

  void CleanupDiskThreadStateValue(
    const moho::FWHSThreadState& /*runtime*/
  )
  {
    DiskThreadStateString().reset();
  }

  [[nodiscard]]
  fa::string* GetOrCreateDiskThreadStateValue(
    moho::FWHSThreadState& /*runtime*/
  )
  {
    auto& slot = DiskThreadStateString();
    if (slot.get() == nullptr) {
      slot.reset(new fa::string());
    }
    return slot.get();
  }

  /**
   * Creates one nested `Flags` table, stores it under the owner table at
   * `ownerTableIndex`, and returns a stack view for the nested table.
   */
  [[nodiscard]] LuaPlus::LuaStackObject CreateFlagsTableStackObject(
    LuaPlus::LuaState* const state,
    const int ownerTableIndex
  )
  {
    lua_newtable(state->m_state);
    lua_pushstring(state->m_state, "Flags");
    lua_pushvalue(state->m_state, lua_gettop(state->m_state) - 1);
    lua_settable(state->m_state, ownerTableIndex);
    return LuaPlus::LuaStackObject(state, lua_gettop(state->m_state));
  }

  [[maybe_unused]]
  [[nodiscard]]
  bool HasWriteTime(
    const moho::SDiskFileInfo& info
  )
  {
    return info.mLastWriteTime.dwLowDateTime != 0 || info.mLastWriteTime.dwHighDateTime != 0;
  }

  [[nodiscard]]
  moho::EFileAttributes BuildFileAttributesFromWin32(
    const DWORD win32Attributes
  )
  {
    const std::uint32_t readonlyFlag = (win32Attributes & FILE_ATTRIBUTE_READONLY) != 0 ? moho::FA_Readonly : 0u;
    const std::uint32_t directoryFlag = (win32Attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? moho::FA_Directory : 0u;
    return static_cast<moho::EFileAttributes>(readonlyFlag | directoryFlag);
  }

  [[nodiscard]]
  bool TryQueryFileAttributes(
    const fa::string& canonicalPath,
    moho::SDiskFileInfo* const outInfo
  )
  {
    const std::wstring sourcePathWide = scfa::STR_Utf8ToWide(canonicalPath.c_str());
    WIN32_FILE_ATTRIBUTE_DATA fileInfo{};
    if (::GetFileAttributesExW(sourcePathWide.c_str(), GetFileExInfoStandard, &fileInfo) == FALSE) {
      if (outInfo != nullptr) {
        outInfo->mFileAttributes = moho::FA_None;
        outInfo->mFileSize = 0;
        outInfo->mLastWriteTime = FILETIME{};
      }
      return false;
    }

    if (outInfo != nullptr) {
      outInfo->mFileAttributes = BuildFileAttributesFromWin32(fileInfo.dwFileAttributes);
      outInfo->mFileSize = fileInfo.nFileSizeLow;
      outInfo->mLastWriteTime = fileInfo.ftLastWriteTime;
    }
    return true;
  }

  void AddWaitHandleReference(
    moho::SFileWaitHandle* const handle
  )
  {
    if (handle != nullptr) {
      (void)::InterlockedExchangeAdd(&handle->mLock, 1);
    }
  }

  void ReleaseWaitHandleReference(
    moho::SFileWaitHandle* const handle
  )
  {
    if (handle == nullptr) {
      return;
    }

    if (::InterlockedExchangeAdd(&handle->mLock, -1) == 1) {
      moho::FILE_EnsureWaitHandleSet();
      if (WaitHandles() != nullptr) {
        WaitHandles()->RemoveEntry(handle);
      }
    }
  }

  void UnmapFileView(
    const char* const mappedView
  )
  {
    if (mappedView != nullptr) {
      (void)::UnmapViewOfFile(mappedView);
    }
  }

  void SetWaitHandleErrorString(
    moho::FWaitHandleSet* const waitHandleSet,
    const fa::string& errorText
  )
  {
    if (waitHandleSet == nullptr) {
      return;
    }

    if (fa::string* const errorSlot = waitHandleSet->ErrorString(); errorSlot != nullptr) {
      errorSlot->assign_owned(errorText.view());
    }
  }

  void SetWaitHandleErrorFromWin32(
    moho::FWaitHandleSet* const waitHandleSet
  )
  {
    SetWaitHandleErrorString(waitHandleSet, moho::WIN_GetLastError());
  }

  class ScopedWaitNotify
  {
  public:
    /**
     * Acquires one shared wait lane and arms deferred notify-on-scope-exit.
     */
    explicit ScopedWaitNotify(
      moho::FWaitHandleSet& waitHandleSet
    )
      : mWaitHandleSet(waitHandleSet)
    {
      mWaitHandleSet.Wait();
    }

    ~ScopedWaitNotify()
    {
      if (mShouldNotify) {
        mWaitHandleSet.Notify();
      }
    }

    /**
     * Emits one deferred shared-lane notify exactly once for the owning
     * wait-handle set.
     */
    void NotifyNow()
    {
      if (mShouldNotify) {
        mWaitHandleSet.Notify();
        mShouldNotify = false;
      }
    }

  private:
    moho::FWaitHandleSet& mWaitHandleSet;
    bool mShouldNotify = true;
  };

  class ScopedHandleRef
  {
  public:
    explicit ScopedHandleRef(
      moho::SFileWaitHandle* const handle
    )
      : mHandle(handle)
    {
      AddWaitHandleReference(mHandle);
    }

    ~ScopedHandleRef()
    {
      ReleaseWaitHandleReference(mHandle);
    }

  private:
    moho::SFileWaitHandle* mHandle = nullptr;
  };

  /**
   * Opens one canonicalized path from the mounted zip-entry map when present;
   * otherwise opens a plain file stream from disk.
   */
  [[nodiscard]]
  fa::auto_ptr<scfa::Stream> OpenFileReadFromWaitHandleSet(
    moho::FWaitHandleSet& waitHandleSet,
    const scfa::StrArg sourcePath
  )
  {
    fa::string canonicalPath{};
    scfa::STR_CanonizeFilename(&canonicalPath, sourcePath != nullptr ? sourcePath : "");

    ScopedWaitNotify notifyGuard(waitHandleSet);

    const moho::FWHSZipEntryMap::iterator zipEntry = waitHandleSet.mZipEntries.find(canonicalPath);
    if (zipEntry != waitHandleSet.mZipEntries.end()) {
      moho::SFileWaitHandle* const handle = zipEntry->second.mHandle;
      const std::uint32_t zipEntryIndex = zipEntry->second.mZipEntryIndex;
      ScopedHandleRef handleRef(handle);
      notifyGuard.NotifyNow();

      if (handle == nullptr || handle->mZipFile == nullptr) {
        return fa::auto_ptr<scfa::Stream>(nullptr);
      }

      moho::DISK_TraceAccess("open", canonicalPath.c_str());
      return handle->mZipFile->OpenEntry(zipEntryIndex);
    }

    moho::DISK_TraceAccess("open", canonicalPath.c_str());
    return fa::auto_ptr<scfa::Stream>(
      new scfa::FileStream(canonicalPath.c_str(), scfa::Stream::ModeReceive, 0x0Bu, 4096)
    );
  }

  /**
   * Every entry the given archive contributed to the mounted-file index. The map is keyed on the path, not on the
   * handle, so unmounting scans it, over and over, until the walk comes back empty.
   */
  [[nodiscard]]
  moho::FWHSZipEntryMap::iterator FindZipEntryByHandle(
    moho::FWHSZipEntryMap& zipEntries,
    const moho::SFileWaitHandle* const handle
  )
  {
    for (moho::FWHSZipEntryMap::iterator it = zipEntries.begin(); it != zipEntries.end(); ++it) {
      if (it->second.mHandle == handle) {
        return it;
      }
    }
    return zipEntries.end();
  }

  [[nodiscard]]
  moho::SFileWaitHandle* FindMountedZipHandleByCanonicalPath(
    moho::FWaitHandleSet& waitHandleSet,
    const fa::string& canonicalPath
  )
  {
    for (moho::SFileWaitHandle* const node : waitHandleSet.mZipFiles.owners()) {
      if (node->mZipFile->mPath == canonicalPath) {
        return node;
      }
    }
    return nullptr;
  }

  /**
   * Added in our engine implementation (the launcher's game-file update without a restart): the file each mounted
   * archive was opened from, by size and write time, so a mount of the same path after the file was replaced on
   * disk opens the new one instead of handing back the old archive. Read and written under the wait-handle set's
   * exclusive lock.
   */
  struct ArchiveStamp
  {
    std::uintmax_t size = 0;
    std::filesystem::file_time_type time{};
  };

  /**
   * Only found and erased by key, never walked: the map's order reaches nothing (mounting is outside the sim). Never
   * destroyed: the wait-handle set is made before it.
   */
  std::unordered_map<const moho::SFileWaitHandle*, ArchiveStamp>& ArchiveStamps()
  {
    static auto* const stamps = new std::unordered_map<const moho::SFileWaitHandle*, ArchiveStamp>();
    return *stamps;
  }

  [[nodiscard]]
  std::optional<ArchiveStamp> StampOf(
    const fa::string& canonicalPath
  )
  {
#if SCFA_PLATFORM_POSIX // system/files-and-paths#text-of-a-path
    // The canonical path is the engine's form (`\users\...\lua.nx2`), which only the Win32 file calls convert here
    // (CZipFile opens the archive through CreateFileW).
    const std::filesystem::path path(platform::posix::NativePath(canonicalPath.c_str()));
#else
    const std::filesystem::path path(scfa::STR_Utf8ToWide(canonicalPath.c_str()));
#endif
    std::error_code error;
    ArchiveStamp stamp;
    stamp.size = std::filesystem::file_size(path, error);
    if (error) {
      return std::nullopt;
    }
    stamp.time = std::filesystem::last_write_time(path, error);
    if (error) {
      return std::nullopt;
    }
    return stamp;
  }

  /**
   * Whether the file at the archive's path is no longer the one it was opened from (renamed aside, replaced).
   */
  [[nodiscard]]
  bool ReplacedOnDisk(
    const moho::SFileWaitHandle* const handle,
    const fa::string& canonicalPath
  )
  {
    const auto known = ArchiveStamps().find(handle);
    if (known == ArchiveStamps().end()) {
      return false;
    }
    const std::optional<ArchiveStamp> now = StampOf(canonicalPath);
    return now.has_value() && (now->size != known->second.size || now->time != known->second.time);
  }

  /**
   * The mounted paths of entries that differ between archives replaced on disk and their new files (main thread).
   * Never destroyed, like ArchiveStamps: a mount during exit must not find it gone.
   */
  fa::vector<fa::string>& ReplacedEntries()
  {
    static auto* const paths = new fa::vector<fa::string>();
    return *paths;
  }

  /**
   * Adds to ReplacedEntries every entry of `before` and `after` (the same archive path, the file replaced) whose sizes
   * or time differ or that only one of them has.
   */
  void NoteChangedEntries(
    const moho::CZipFile& before,
    const moho::CZipFile& after,
    const fa::string& prefix
  )
  {
    std::map<fa::string, std::tuple<std::uint32_t, std::uint32_t, std::uint16_t, std::uint16_t>> old;
    for (const moho::SZipFileCachedEntry& cached : before.mEntries) {
      if (const moho::CZipFileEntry* const e = cached.mEntry.get()) {
        old.emplace(
          scfa::STR_ToLower(e->mName.c_str()),
          std::tuple{e->mCompressedSize, e->mUncompressedSize, e->mDosDate, e->mDosTime}
        );
      }
    }
    const auto note = [&prefix](const fa::string& lowered) {
      if (lowered.empty() || lowered[lowered.size() - 1] == '/') {
        return;
      }
      fa::string path = prefix + lowered;
      for (std::size_t i = prefix.size(); i < path.size(); ++i) {
        if (path[i] == '/') {
          path[i] = '\\';
        }
      }
      ReplacedEntries().push_back(path);
    };
    for (const moho::SZipFileCachedEntry& cached : after.mEntries) {
      const moho::CZipFileEntry* const e = cached.mEntry.get();
      if (e == nullptr) {
        continue;
      }
      const fa::string lowered = scfa::STR_ToLower(e->mName.c_str());
      const auto it = old.find(lowered);
      if (
        it == old.end() || it->second != std::tuple{e->mCompressedSize, e->mUncompressedSize, e->mDosDate, e->mDosTime}
      ) {
        note(lowered);
      }
      if (it != old.end()) {
        old.erase(it);
      }
    }
    for (const auto& gone : old) {
      note(gone.first); // gone from the new file: whatever held it lets it go
    }
  }

  /**
   * Takes a replaced archive off the mounted-archive list and out of the mounted-file index, in one pass, so its path's
   * entries can name the new archive.
   */
  void RetireReplacedArchive(
    moho::FWaitHandleSet& waitHandleSet,
    moho::SFileWaitHandle* const handle
  )
  {
    for (auto it = waitHandleSet.mZipEntries.begin(); it != waitHandleSet.mZipEntries.end();) {
      it = it->second.mHandle == handle ? waitHandleSet.mZipEntries.erase(it) : std::next(it);
    }
    handle->ListUnlink();
    ArchiveStamps().erase(handle);
  }

  void LinkMountedZipHandle(
    moho::FWaitHandleSet& waitHandleSet,
    moho::SFileWaitHandle* const handle
  )
  {
    if (handle == nullptr) {
      return;
    }

    handle->ListLinkBefore(&waitHandleSet.mZipFiles);
  }

  /**
   * Canonicalizes one zip path, deduplicates mounted handles by archive path,
   * then inserts all non-directory zip entries into the mounted zip-entry map.
   */
  [[nodiscard]]
  moho::SFileWaitHandle* MountZipFile(
    moho::FWaitHandleSet& waitHandleSet,
    const scfa::StrArg sourcePath
  )
  {
    fa::string canonicalPath{};
    scfa::STR_CanonizeFilename(&canonicalPath, sourcePath != nullptr ? sourcePath : "");

    waitHandleSet.Lock();
    if (
      moho::SFileWaitHandle* const existingHandle = FindMountedZipHandleByCanonicalPath(waitHandleSet, canonicalPath);
      existingHandle != nullptr && !ReplacedOnDisk(existingHandle, canonicalPath)
    ) {
      AddWaitHandleReference(existingHandle);
      waitHandleSet.NotifyAll();
      return existingHandle;
    }
    waitHandleSet.NotifyAll();

    const std::optional<ArchiveStamp> stamp = StampOf(canonicalPath);
    std::unique_ptr<moho::CZipFile> mountedZip = std::make_unique<moho::CZipFile>(canonicalPath.c_str());
    if (mountedZip->mEntries.empty()) {
      return nullptr;
    }

    waitHandleSet.Lock();
    moho::SFileWaitHandle* const replaced = FindMountedZipHandleByCanonicalPath(waitHandleSet, canonicalPath);
    if (replaced != nullptr && !ReplacedOnDisk(replaced, canonicalPath)) {
      AddWaitHandleReference(replaced);
      waitHandleSet.NotifyAll();
      return replaced;
    }
    if (replaced != nullptr) {
      // The file at this path was replaced since it was mounted: its entries name the new archive from here on.
      fa::string prefix = canonicalPath;
      if (prefix.empty() || prefix[prefix.size() - 1] != '\\') {
        (void)prefix.push_back('\\');
      }
      if (replaced->mZipFile != nullptr) {
        NoteChangedEntries(*replaced->mZipFile, *mountedZip, prefix);
      }
      RetireReplacedArchive(waitHandleSet, replaced);
    }

    std::unique_ptr<moho::SFileWaitHandle> mountedHandle = std::make_unique<moho::SFileWaitHandle>();
    mountedHandle->mZipFile = mountedZip.release();
    mountedHandle->mLock = 1;

    fa::string mountedPathPrefix{};
    mountedPathPrefix.assign_owned(canonicalPath.view());
    if (mountedPathPrefix.empty() || mountedPathPrefix[mountedPathPrefix.size() - 1] != '\\') {
      (void)mountedPathPrefix.push_back('\\');
    }
    const std::size_t prefixSize = mountedPathPrefix.size();

    try {
      const std::size_t entryCount = mountedHandle->mZipFile->mEntries.size();
      for (std::size_t entryIndex = 0; entryIndex < entryCount; ++entryIndex) {
        const fa::string loweredEntryName =
          scfa::STR_ToLower(mountedHandle->mZipFile->GetEntryName(static_cast<std::uint32_t>(entryIndex)).c_str());
        if (!loweredEntryName.empty() && loweredEntryName[loweredEntryName.size() - 1] == '/') {
          continue;
        }

        fa::string mountedEntryPath = mountedPathPrefix + loweredEntryName;
        for (std::size_t cursor = prefixSize; cursor < mountedEntryPath.size(); ++cursor) {
          if (mountedEntryPath[cursor] == '/') {
            mountedEntryPath[cursor] = '\\';
          }
        }

        (void)waitHandleSet.mZipEntries.insert(
          {mountedEntryPath, moho::FWHSEntry{mountedHandle.get(), static_cast<std::uint32_t>(entryIndex)}}
        );
      }
    } catch (...) {
      while (true) {
        const moho::FWHSZipEntryMap::iterator danglingEntry =
          FindZipEntryByHandle(waitHandleSet.mZipEntries, mountedHandle.get());
        if (danglingEntry == waitHandleSet.mZipEntries.end()) {
          break;
        }
        (void)waitHandleSet.mZipEntries.erase(danglingEntry);
      }
      delete mountedHandle->mZipFile;
      mountedHandle->mZipFile = nullptr;
      waitHandleSet.NotifyAll();
      return nullptr;
    }

    LinkMountedZipHandle(waitHandleSet, mountedHandle.get());
    // A handle at the address of one released before takes no stamp of the old file.
    if (stamp.has_value()) {
      ArchiveStamps()[mountedHandle.get()] = *stamp;
    } else {
      ArchiveStamps().erase(mountedHandle.get());
    }
    waitHandleSet.NotifyAll();
    return mountedHandle.release();
  }

} // namespace

/**
 * Creates the thread-specific slot `FWaitHandleSet::ErrorString` reads.
 */
moho::FWHSThreadState::FWHSThreadState()
  : mTss(this)
{}

/**
 * Releases the calling thread's error string and the slot.
 */
moho::FWHSThreadState::~FWHSThreadState()
{
  CleanupDiskThreadStateValue(*this);
  mTss = nullptr;
}

/**
 * Takes and drops the mutex once, so no gate operation is mid-flight, before
 * the condition and the mutex are destroyed.
 */
moho::FWHSLock::~FWHSLock()
{
  fa::mutex::scoped_lock guard(mLock);
}

/**
 * Constructs the gate, the empty archive list and maps, no VFS, and the
 * thread-specific error slot.
 */
moho::FWaitHandleSet::FWaitHandleSet() = default;

/**
 * Deletes the VFS and unpublishes `sPFWaitHandleSet`; the members then release the error slot, both maps and the
 * archive list, and the gate destructor runs last.
 */
moho::FWaitHandleSet::~FWaitHandleSet()
{
  CVirtualFileSystem* const vfs = mHandle;
  mHandle = nullptr;
  delete vfs;
  sPFWaitHandleSet.store(nullptr, std::memory_order_relaxed);
}

/**
 * Constructs the process's wait-handle set on first use and publishes it.
 */
void moho::FILE_EnsureWaitHandleSet()
{
  static FWaitHandleSet sWaitHandleSet;
  sPFWaitHandleSet.store(&sWaitHandleSet, std::memory_order_relaxed);
}

/**
 * Returns the process-global file wait-handle runtime pointer.
 */
moho::FWaitHandleSet* moho::FILE_GetWaitHandleSet()
{
  FILE_EnsureWaitHandleSet();
  return WaitHandles();
}

/**
 * Opens one source path for read through the file wait-handle owner and
 * mounted zip-entry lookup chain.
 */
fa::auto_ptr<scfa::Stream> moho::DISK_OpenFileRead(
  const scfa::StrArg sourcePath
)
{
  FILE_EnsureWaitHandleSet();
  if (WaitHandles() == nullptr) {
    return fa::auto_ptr<scfa::Stream>(nullptr);
  }

  return OpenFileReadFromWaitHandleSet(*WaitHandles(), sourcePath);
}

/**
 * Opens one source path for write through a buffered `scfa::FileStream`. A failed open records the exception text as
 * the disk error, read back by `DISK_GetLastError`, and returns null.
 */
fa::auto_ptr<scfa::Stream> moho::DISK_OpenFileWrite(
  const scfa::StrArg sourcePath
)
{
  try {
    return fa::auto_ptr<scfa::Stream>(
      new scfa::FileStream(sourcePath != nullptr ? sourcePath : "", scfa::Stream::ModeSend, 0u, 4096)
    );
  } catch (const std::exception& error) {
    FWaitHandleSet::GetErrorString()->assign_owned(error.what());
    return fa::auto_ptr<scfa::Stream>(nullptr);
  }
}

/**
 * Mounts one zip archive through the process wait-handle runtime and returns
 * the intrusive mounted-handle reference.
 */
moho::SFileWaitHandle* moho::DISK_MountZipFile(
  const scfa::StrArg sourcePath
)
{
  FILE_EnsureWaitHandleSet();
  if (WaitHandles() == nullptr) {
    return nullptr;
  }

  return MountZipFile(*WaitHandles(), sourcePath);
}

fa::vector<fa::string> moho::DISK_TakeReplacedArchiveEntries()
{
  fa::vector<fa::string> taken;
  FILE_EnsureWaitHandleSet();
  if (WaitHandles() == nullptr) {
    return taken;
  }
  WaitHandles()->Lock();
  std::swap(taken, ReplacedEntries());
  WaitHandles()->NotifyAll();
  return taken;
}

/**
 * Reads one source path into an owned mutable memory buffer through the
 * process wait-handle runtime.
 */
scfa::MemBuffer<char> moho::DISK_ReadFile(
  const scfa::StrArg sourcePath
)
{
  FILE_EnsureWaitHandleSet();
  if (WaitHandles() == nullptr) {
    return {};
  }

  return WaitHandles()->ReadFile(sourcePath);
}

/**
 * Maps one source path into an immutable shared byte view through the process
 * wait-handle runtime.
 */
scfa::MemBuffer<const char> moho::DISK_MemoryMapFile(
  const scfa::StrArg sourcePath
)
{
  FILE_EnsureWaitHandleSet();
  if (WaitHandles() == nullptr) {
    return {};
  }

  return WaitHandles()->MemoryMapFile(sourcePath);
}

/**
 * Returns a copy of the current thread-local disk error text.
 */
fa::string moho::DISK_GetLastError()
{
  fa::string copiedError{};
  if (const fa::string* const currentError = FWaitHandleSet::GetErrorString(); currentError != nullptr) {
    copiedError.assign_owned(currentError->view());
  }
  return copiedError;
}

/**
 * Returns the process-global mounted virtual file-system owner pointer.
 */
moho::CVirtualFileSystem* moho::DISK_GetVFS()
{
  FILE_EnsureWaitHandleSet();
  return WaitHandles() != nullptr ? WaitHandles()->mHandle : nullptr;
}

/**
 * Installs the mounted virtual file system, returning the previous one.
 */
moho::CVirtualFileSystem* moho::DISK_ExchangeVFS(
  CVirtualFileSystem* const virtualFileSystem
)
{
  FILE_EnsureWaitHandleSet();
  if (WaitHandles() == nullptr) {
    return nullptr;
  }

  CVirtualFileSystem* const previous = WaitHandles()->mHandle;
  WaitHandles()->mHandle = virtualFileSystem;
  return previous;
}

/**
 * Invalidates one canonical file-info cache key in the global wait-handle
 * singleton.
 */
void moho::DISK_InvalidateFileInfoCache(
  const scfa::StrArg sourcePath
)
{
  if (sourcePath == nullptr || sourcePath[0] == '\0') {
    return;
  }

  FILE_EnsureWaitHandleSet();
  if (WaitHandles() != nullptr) {
    WaitHandles()->InvalidateFileInfoCache(sourcePath);
  }
}

/**
 * Added in our engine implementation (headless `--disk-trace`): installs or clears the
 * access trace file.
 */
void moho::DISK_SetAccessTrace(
  std::FILE* const file
)
{
  std::lock_guard<std::mutex> guard(sAccessTraceLock);
  std::FILE* const previous = sAccessTrace.exchange(file);
  if (previous != nullptr) {
    std::fflush(previous);
  }
}

/**
 * Added in our engine implementation: whether an access trace file is set.
 */
bool moho::DISK_AccessTraceOn()
{
  return sAccessTrace.load(std::memory_order_relaxed) != nullptr;
}

/**
 * Added in our engine implementation: one `kind path` line in the access trace,
 * when one is set.
 */
void moho::DISK_TraceAccess(
  const char* const kind,
  const scfa::StrArg path
)
{
  if (!DISK_AccessTraceOn()) {
    return;
  }
  std::lock_guard<std::mutex> guard(sAccessTraceLock);
  if (std::FILE* const file = sAccessTrace.load(std::memory_order_relaxed)) {
    std::println(file, "{} {}", kind, path != nullptr ? path : "");
  }
}

/**
 * Lua callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_DiskFindFilesL`.
 */
int moho::cfunc_DiskFindFiles(
  lua_State* const luaContext
)
{
  return cfunc_DiskFindFilesL(ResolveBindingState(luaContext));
}

/**
 * Enumerates mounted VFS paths that match `(directory, pattern)` and returns
 * a 1-based Lua string array.
 */
int moho::cfunc_DiskFindFilesL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kDiskFindFilesHelpText);

  fa::vector<fa::string> foundPaths{};
  FILE_EnsureWaitHandleSet();

  LuaPlus::LuaStackObject patternArg(state, 2);
  const char* const pattern = lua_tostring(state->m_state, 2);
  if (pattern == nullptr) {
    patternArg.TypeError("string");
  }

  LuaPlus::LuaStackObject directoryArg(state, 1);
  const char* const directory = lua_tostring(state->m_state, 1);
  if (directory == nullptr) {
    directoryArg.TypeError("string");
  }

  WaitHandles()->mHandle->EnumerateFiles(directory, pattern, true, &foundPaths);
  SCR_PrecompileScripts(foundPaths); // Added in our engine implementation (res_PrecompileScripts)

  lua_newtable(state->m_state);
  const int resultTableIndex = lua_gettop(state->m_state);
  for (std::size_t i = 0; i < foundPaths.size(); ++i) {
    lua_pushnumber(state->m_state, static_cast<lua_Number>(i + 1));
    lua_pushstring(state->m_state, foundPaths[i].c_str());
    lua_settable(state->m_state, resultTableIndex);
  }

  return 1;
}

/**
 * Returns/creates the global Lua binder definition for `DiskFindFiles`.
 */
moho::CScrLuaInitForm* moho::func_DiskFindFiles_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "DiskFindFiles", &moho::cfunc_DiskFindFiles, nullptr, "<global>", kDiskFindFilesHelpText
  );
  return &binder;
}

/**
 * Lua callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_DiskGetFileInfoL`.
 */
int moho::cfunc_DiskGetFileInfo(
  lua_State* const luaContext
)
{
  return cfunc_DiskGetFileInfoL(ResolveBindingState(luaContext));
}

/**
 * Resolves one mounted file path and returns Lua metadata details or `false`
 * when the file does not exist.
 */
int moho::cfunc_DiskGetFileInfoL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kDiskGetFileInfoHelpText);

  FILE_EnsureWaitHandleSet();
  CVirtualFileSystem* const vfs = WaitHandles()->mHandle;

  LuaPlus::LuaStackObject filenameArg(state, 1);
  const char* const filename = lua_tostring(state->m_state, 1);
  if (filename == nullptr) {
    filenameArg.TypeError("string");

    // Fixes: https://github.com/FAForever/FA-Binary-Patches/issues/125
    lua_pushboolean(state->m_state, 0);
    (void)lua_gettop(state->m_state);
    return 1;
  }

  SDiskFileInfo fileInfo{};
  if (vfs->GetFileInfo(filename, &fileInfo)) {
    lua_newtable(state->m_state);
    const int infoTableIndex = lua_gettop(state->m_state);

    const LuaPlus::LuaStackObject flagsStack = CreateFlagsTableStackObject(state, infoTableIndex);
    LuaPlus::LuaObject flagsTable(flagsStack);
    flagsTable.SetBoolean("IsFolder", (fileInfo.mFileAttributes & FA_Directory) != 0);
    flagsTable.SetBoolean("ReadOnly", (fileInfo.mFileAttributes & FA_Readonly) != 0);
    flagsTable.SetInteger("SizeBytes", static_cast<std::int32_t>(fileInfo.mFileSize));

    const std::uint64_t rawTimestamp = (static_cast<std::uint64_t>(fileInfo.mLastWriteTime.dwHighDateTime) << 32U) |
      static_cast<std::uint64_t>(fileInfo.mLastWriteTime.dwLowDateTime);
    const fa::string timestampText = scfa::STR_Printf("%016llx", rawTimestamp);
    flagsTable.SetString("TimeStamp", timestampText.c_str());

    FILETIME localFileTime{};
    SYSTEMTIME systemTime{};
    (void)::FileTimeToLocalFileTime(&fileInfo.mLastWriteTime, &localFileTime);
    (void)::FileTimeToSystemTime(&localFileTime, &systemTime);

    LuaPlus::LuaObject writeTimeTable(state);
    writeTimeTable.AssignNewTable(state, 0, 0);
    flagsTable.SetObject("WriteTime", writeTimeTable);
    writeTimeTable.SetInteger("year", systemTime.wYear);
    writeTimeTable.SetInteger("month", systemTime.wMonth);
    writeTimeTable.SetInteger("mday", systemTime.wDay);
    writeTimeTable.SetInteger("wday", systemTime.wDayOfWeek);
    writeTimeTable.SetInteger("hour", systemTime.wHour);
    writeTimeTable.SetInteger("minute", systemTime.wMinute);
    writeTimeTable.SetInteger("second", systemTime.wSecond);
  } else {
    lua_pushboolean(state->m_state, 0);
    (void)lua_gettop(state->m_state);
  }

  return 1;
}

/**
 * Returns/creates the global Lua binder definition for `DiskGetFileInfo`.
 */
moho::CScrLuaInitForm* moho::func_DiskGetFileInfo_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(),
    "DiskGetFileInfo",
    &moho::cfunc_DiskGetFileInfo,
    nullptr,
    "<global>",
    kDiskGetFileInfoHelpText
  );
  return &binder;
}

/**
 * Lua callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_DiskToLocalL`.
 */
int moho::cfunc_DiskToLocal(
  lua_State* const luaContext
)
{
  return cfunc_DiskToLocalL(ResolveBindingState(luaContext));
}

/**
 * Converts one system path to mounted/local VFS path form.
 */
int moho::cfunc_DiskToLocalL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kDiskToLocalHelpText);

  FILE_EnsureWaitHandleSet();
  CVirtualFileSystem* const vfs = WaitHandles()->mHandle;

  LuaPlus::LuaStackObject pathArg(state, 1);
  const char* const sourcePath = lua_tostring(state->m_state, 1);
  if (sourcePath == nullptr) {
    pathArg.TypeError("string");
  }

  fa::string mountedPath{};
  (void)vfs->ToMountedPath(&mountedPath, sourcePath);
  lua_pushstring(state->m_state, mountedPath.c_str());
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Returns/creates the global Lua binder definition for `DiskToLocal`.
 */
moho::CScrLuaInitForm* moho::func_DiskToLocal_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "DiskToLocal", &moho::cfunc_DiskToLocal, nullptr, "<global>", kDiskToLocalHelpText
  );
  return &binder;
}

/**
 * Lua callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_BasenameL`.
 */
int moho::cfunc_Basename(
  lua_State* const luaContext
)
{
  return cfunc_BasenameL(ResolveBindingState(luaContext));
}

/**
 * Returns the last path component for one input path, with optional
 * extension stripping.
 */
int moho::cfunc_BasenameL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kBasenameHelpText);

  LuaPlus::LuaStackObject stripArg(state, 2);
  LuaPlus::LuaStackObject pathArg(state, 1);
  const char* const fullPath = lua_tostring(state->m_state, 1);
  if (fullPath == nullptr) {
    pathArg.TypeError("string");
  }

  const bool stripExtension = stripArg.GetBoolean();
  const fa::string basename = FILE_Base(fullPath, stripExtension);
  lua_pushstring(state->m_state, basename.c_str());
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Returns/creates the global Lua binder definition for `Basename`.
 */
moho::CScrLuaInitForm* moho::func_Basename_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "Basename", &moho::cfunc_Basename, nullptr, "<global>", kBasenameHelpText
  );
  return &binder;
}

/**
 * Lua callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_DirnameL`.
 */
int moho::cfunc_Dirname(
  lua_State* const luaContext
)
{
  return cfunc_DirnameL(ResolveBindingState(luaContext));
}

/**
 * Returns one path with trailing filename removed.
 */
int moho::cfunc_DirnameL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kDirnameHelpText);

  LuaPlus::LuaStackObject pathArg(state, 1);
  const char* const fullPath = lua_tostring(state->m_state, 1);
  if (fullPath == nullptr) {
    pathArg.TypeError("string");
  }

  const fa::string dirname = FILE_DirPrefix(fullPath);
  lua_pushstring(state->m_state, dirname.c_str());
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Returns/creates the global Lua binder definition for `Dirname`.
 */
moho::CScrLuaInitForm* moho::func_Dirname_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "Dirname", &moho::cfunc_Dirname, nullptr, "<global>", kDirnameHelpText
  );
  return &binder;
}

/**
 * Lua callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_FileCollapsePathL`.
 */
int moho::cfunc_FileCollapsePath(
  lua_State* const luaContext
)
{
  return cfunc_FileCollapsePathL(ResolveBindingState(luaContext));
}

/**
 * Collapses one path (`/./`, `/../`) and returns `(collapsedPath, success)`.
 */
int moho::cfunc_FileCollapsePathL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kFileCollapsePathHelpText);

  LuaPlus::LuaStackObject pathArg(state, 1);
  const char* const fullPath = lua_tostring(state->m_state, 1);
  if (fullPath == nullptr) {
    pathArg.TypeError("string");
  }

  bool success = false;
  const fa::string collapsedPath = FILE_CollapsePath(fullPath, &success);
  lua_pushstring(state->m_state, collapsedPath.c_str());
  (void)lua_gettop(state->m_state);
  lua_pushboolean(state->m_state, success ? 1 : 0);
  (void)lua_gettop(state->m_state);
  return 2;
}

/**
 * Returns/creates the global Lua binder definition for `FileCollapsePath`.
 */
moho::CScrLuaInitForm* moho::func_FileCollapsePath_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(),
    "FileCollapsePath",
    &moho::cfunc_FileCollapsePath,
    nullptr,
    "<global>",
    kFileCollapsePathHelpText
  );
  return &binder;
}

moho::CScrLuaInitForm* moho::register_DiskFindFiles_LuaFuncDef()
{
  return func_DiskFindFiles_LuaFuncDef();
}

moho::CScrLuaInitForm* moho::register_DiskGetFileInfo_LuaFuncDef()
{
  return func_DiskGetFileInfo_LuaFuncDef();
}

moho::CScrLuaInitForm* moho::register_DiskToLocal_LuaFuncDef()
{
  return func_DiskToLocal_LuaFuncDef();
}

moho::CScrLuaInitForm* moho::register_Basename_LuaFuncDef()
{
  return func_Basename_LuaFuncDef();
}

moho::CScrLuaInitForm* moho::register_Dirname_LuaFuncDef()
{
  return func_Dirname_LuaFuncDef();
}

moho::CScrLuaInitForm* moho::register_FileCollapsePath_LuaFuncDef()
{
  return func_FileCollapsePath_LuaFuncDef();
}

namespace
{
  /**
   * Runs this file's registration thunks at static-init time.
   *
   * They were defined and never called, so the binders never joined their
   * init-form set and these globals did not exist in any Lua state. The
   * damage was not a missing function - FAF's /lua/system/config.lua puts an
   * __index on _G that raises on any nonexistent global, and that handler
   * itself calls repr(), which globalInit only defines a file later. So the
   * first missing global sent __index into unbounded recursion and killed the
   * whole bootstrap with a C stack overflow.
   */
  struct FileWaitHandleSetLuaFunctionBootstrap
  {
    FileWaitHandleSetLuaFunctionBootstrap()
    {
      (void)moho::register_DiskFindFiles_LuaFuncDef();
      (void)moho::register_DiskGetFileInfo_LuaFuncDef();
      (void)moho::register_DiskToLocal_LuaFuncDef();
      (void)moho::register_Basename_LuaFuncDef();
      (void)moho::register_Dirname_LuaFuncDef();
      (void)moho::register_FileCollapsePath_LuaFuncDef();
    }
  };

  const FileWaitHandleSetLuaFunctionBootstrap gFileWaitHandleSetLuaFunctionBootstrap{};
} // namespace

/**
 * Acquires one shared read lane for wait-handle state and waits while an
 * exclusive locker or queued lock waiters are active.
 */
void moho::FWHSLock::Wait()
{
  fa::mutex::scoped_lock guard(mLock);
  while (mIsLocked != 0 || mWaitingLevel != 0) {
    mObjectSender.wait(guard);
  }
  ++mLockLevel;
}

/**
 * Releases one shared read lane and wakes queued exclusive waiters when the
 * shared-reader count reaches zero.
 */
void moho::FWHSLock::Notify()
{
  fa::mutex::scoped_lock guard(mLock);
  --mLockLevel;
  if (mWaitingLevel != 0 && mLockLevel == 0) {
    mObjectSender.notify_all();
  }
}

/**
 * Acquires the exclusive lock lane, waiting for active readers and any
 * existing exclusive owner to drain.
 */
void moho::FWHSLock::Lock()
{
  fa::mutex::scoped_lock guard(mLock);
  if (mLockLevel != 0 || mIsLocked != 0) {
    ++mWaitingLevel;
    while (mLockLevel != 0 || mIsLocked != 0) {
      mObjectSender.wait(guard);
    }
    --mWaitingLevel;
  }
  mIsLocked = 1;
}

/**
 * Releases the exclusive lock lane and wakes all waiters.
 */
void moho::FWHSLock::NotifyAll()
{
  fa::mutex::scoped_lock guard(mLock);
  mIsLocked = 0;
  mObjectSender.notify_all();
}

/**
 * Closes the owned zip file, then unlinks this handle from the active-handle ring and re-points both of its links at
 * itself so the detached node stays a valid one-element ring.
 */
moho::SFileWaitHandle::~SFileWaitHandle()
{
  delete mZipFile;
}

/**
 * Unlinks one zip wait-handle entry from the active-handle list, erases all
 * matching zip-map nodes, and destroys the detached handle object.
 */
void moho::FWaitHandleSet::RemoveEntry(
  SFileWaitHandle* const handle
)
{
  if (handle == nullptr) {
    return;
  }

  Lock();
  if (handle->mLock != 0) {
    NotifyAll();
    return;
  }

  // The handle stays on the archive list until `delete handle` below runs
  // `~SFileWaitHandle`, whose list-item base is what unlinks it. Anything woken by the
  // NotifyAll at the end of this function still sees it on the list.
  while (true) {
    const FWHSZipEntryMap::iterator entryToErase = FindZipEntryByHandle(mZipEntries, handle);
    if (entryToErase == mZipEntries.end()) {
      break;
    }
    (void)mZipEntries.erase(entryToErase);
  }
  ArchiveStamps().erase(handle);

  NotifyAll();
  delete handle;
}

/**
 * Resolves metadata for one canonical path through zip-entry records and the
 * cached file-info map, then falls back to Win32 file attributes.
 */
bool moho::FWaitHandleSet::GetFileInfo(
  const scfa::StrArg sourcePath,
  SDiskFileInfo* const outInfo,
  const bool realOnly
)
{
  if (sourcePath == nullptr || sourcePath[0] == '\0') {
    return false;
  }

  fa::string canonicalPath{};
  scfa::STR_CanonizeFilename(&canonicalPath, sourcePath);

  Wait();
  const FWHSZipEntryMap::iterator zipEntry = mZipEntries.find(canonicalPath);
  if (zipEntry != mZipEntries.end()) {
    SFileWaitHandle* const handle = zipEntry->second.mHandle;
    CZipFile* const zipFile = handle != nullptr ? handle->mZipFile : nullptr;
    const std::uint32_t zipEntryIndex = zipEntry->second.mZipEntryIndex;
    AddWaitHandleReference(handle);
    Notify();

    if (outInfo != nullptr) {
      outInfo->mFileAttributes = static_cast<EFileAttributes>(FA_Readonly | FA_Zipped);
      outInfo->mFileSize = zipFile != nullptr ? zipFile->GetEntrySize(zipEntryIndex) : 0;
      outInfo->mLastWriteTime = zipFile != nullptr ? zipFile->GetEntryLastModTime(zipEntryIndex) : FILETIME{};
    }

    ReleaseWaitHandleReference(handle);
    DISK_TraceAccess("stat", canonicalPath.c_str());
    return true;
  }

  if (realOnly) {
    Notify();
    return false;
  }

  const FWHSFileInfoMap::iterator cachedInfo = mFileInfo.find(canonicalPath);
  if (cachedInfo != mFileInfo.end()) {
    if (outInfo != nullptr) {
      *outInfo = cachedInfo->second;
    }
    const bool hasCachedWriteTime = HasWriteTime(cachedInfo->second);
    Notify();
    if (hasCachedWriteTime) {
      DISK_TraceAccess("stat", canonicalPath.c_str());
    }
    return hasCachedWriteTime;
  }

  Notify();

  SDiskFileInfo diskInfo{};
  const bool queryOk = TryQueryFileAttributes(canonicalPath, &diskInfo);
  if (queryOk) {
    Lock();
    mFileInfo[canonicalPath] = diskInfo;
    NotifyAll();
  }

  if (outInfo != nullptr) {
    *outInfo = diskInfo;
  }
  const bool found = queryOk && HasWriteTime(diskInfo);
  if (found) {
    DISK_TraceAccess("stat", canonicalPath.c_str());
  }
  return found;
}

/**
 * Returns one thread-local error string storage lane for this wait-handle
 * set owner.
 */
fa::string* moho::FWaitHandleSet::ErrorString()
{
  return GetOrCreateDiskThreadStateValue(mThreadStateInd);
}

/**
 * Returns the process-global wait-handle thread-local error string storage.
 */
fa::string* moho::FWaitHandleSet::GetErrorString()
{
  FILE_EnsureWaitHandleSet();
  if (WaitHandles() != nullptr) {
    return WaitHandles()->ErrorString();
  }

  thread_local fa::string sFallbackError{};
  return &sFallbackError;
}

/**
 * Reads one canonicalized file path into an owned mutable memory buffer,
 * preferring mounted zip entries when present.
 */
scfa::MemBuffer<char> moho::FWaitHandleSet::ReadFile(
  const scfa::StrArg sourcePath
)
{
  if (sourcePath == nullptr || sourcePath[0] == '\0') {
    return {};
  }

  fa::string canonicalPath{};
  scfa::STR_CanonizeFilename(&canonicalPath, sourcePath);

  ScopedWaitNotify notifyGuard(*this);

  const FWHSZipEntryMap::iterator zipEntry = mZipEntries.find(canonicalPath);
  if (zipEntry != mZipEntries.end() && zipEntry->second.mHandle != nullptr) {
    SFileWaitHandle* const handle = zipEntry->second.mHandle;
    const std::uint32_t zipEntryIndex = zipEntry->second.mZipEntryIndex;
    ScopedHandleRef handleRef(handle);
    notifyGuard.NotifyNow();

    CZipFile* const zipFile = handle->mZipFile;
    if (zipFile == nullptr) {
      return {};
    }

    DISK_TraceAccess("read", canonicalPath.c_str());
    return zipFile->CopyEntry(zipEntryIndex);
  }

  notifyGuard.NotifyNow(); // Added in our engine implementation: as in MemoryMapFile
  const std::wstring sourcePathWide = scfa::STR_Utf8ToWide(canonicalPath.c_str());
  HANDLE fileHandle = ::CreateFileW(
    sourcePathWide.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr
  );
  if (fileHandle == INVALID_HANDLE_VALUE) {
    SetWaitHandleErrorFromWin32(this);
    return {};
  }

  const DWORD fileSize = ::GetFileSize(fileHandle, nullptr);
  if (fileSize == INVALID_FILE_SIZE && ::GetLastError() != NO_ERROR) {
    SetWaitHandleErrorFromWin32(this);
    (void)::CloseHandle(fileHandle);
    return {};
  }

  scfa::MemBuffer<char> diskBytes = scfa::AllocMemBuffer(static_cast<std::size_t>(fileSize));
  if (fileSize != 0 && diskBytes.data() == nullptr) {
    (void)::CloseHandle(fileHandle);
    return {};
  }

  DWORD bytesRead = 0;
  const BOOL readOk = ::ReadFile(fileHandle, diskBytes.data(), fileSize, &bytesRead, nullptr);
  (void)::CloseHandle(fileHandle);
  if (readOk == FALSE || bytesRead != fileSize) {
    if (readOk == FALSE) {
      SetWaitHandleErrorFromWin32(this);
    } else {
      SetWaitHandleErrorString(this, scfa::STR_Printf("short read (%u/%u bytes)", bytesRead, fileSize));
    }
    return {};
  }

  DISK_TraceAccess("read", canonicalPath.c_str());
  return diskBytes;
}

namespace
{
  moho::TConVar<bool> gTConVar_res_LowerInPlace(
    "res_LowerInPlace",
    "Lowercase and canonize file names by copying them once and editing in place (1, the default), or a character "
    "at a time as the original does (0). Same names either way.",
    &scfa::str_LowerInPlace
  );

} // namespace

/**
 * Maps one canonicalized file path into an immutable shared memory view,
 * preferring mounted zip entries when present.
 */
scfa::MemBuffer<const char> moho::FWaitHandleSet::MemoryMapFile(
  const scfa::StrArg sourcePath
)
{
  if (sourcePath == nullptr || sourcePath[0] == '\0') {
    return {};
  }

  fa::string canonicalPath{};
  scfa::STR_CanonizeFilename(&canonicalPath, sourcePath);

  ScopedWaitNotify notifyGuard(*this);

  const FWHSZipEntryMap::iterator zipEntry = mZipEntries.find(canonicalPath);
  if (zipEntry != mZipEntries.end() && zipEntry->second.mHandle != nullptr) {
    SFileWaitHandle* const handle = zipEntry->second.mHandle;
    const std::uint32_t zipEntryIndex = zipEntry->second.mZipEntryIndex;
    ScopedHandleRef handleRef(handle);
    notifyGuard.NotifyNow();

    CZipFile* const zipFile = handle->mZipFile;
    if (zipFile == nullptr) {
      return {};
    }

    DISK_TraceAccess("map", canonicalPath.c_str());
    return zipFile->ReadEntry(zipEntryIndex);
  }

  // Added in our engine implementation: the lock is for the archive index. Held over an open, which a virus scanner
  // makes slow, it stopped every other thread's first lookup of a path (GetFileInfo stores the answer under it).
  notifyGuard.NotifyNow();
  const std::wstring sourcePathWide = scfa::STR_Utf8ToWide(canonicalPath.c_str());
  HANDLE fileHandle = ::CreateFileW(
    sourcePathWide.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr
  );
  if (fileHandle == INVALID_HANDLE_VALUE) {
    SetWaitHandleErrorFromWin32(this);
    return {};
  }

  const DWORD fileSize = ::GetFileSize(fileHandle, nullptr);
  if (fileSize == INVALID_FILE_SIZE && ::GetLastError() != NO_ERROR) {
    SetWaitHandleErrorFromWin32(this);
    (void)::CloseHandle(fileHandle);
    return {};
  }

  HANDLE mappingHandle = ::CreateFileMappingW(fileHandle, nullptr, PAGE_READONLY, 0, 0, nullptr);
  if (mappingHandle == nullptr || mappingHandle == INVALID_HANDLE_VALUE) {
    SetWaitHandleErrorFromWin32(this);
    (void)::CloseHandle(fileHandle);
    return {};
  }

  const void* const mappedView = ::MapViewOfFile(mappingHandle, FILE_MAP_READ, 0, 0, 0);
  (void)::CloseHandle(mappingHandle);
  (void)::CloseHandle(fileHandle);
  if (mappedView == nullptr) {
    SetWaitHandleErrorFromWin32(this);
    return {};
  }

  const char* const begin = static_cast<const char*>(mappedView);
  const char* const end = begin + fileSize;
  std::shared_ptr<const char> mappedOwner(begin, &UnmapFileView);
  DISK_TraceAccess("map", canonicalPath.c_str());
  return scfa::MemBuffer<const char>(mappedOwner, begin, end);
}

/**
 * Canonicalizes one source path, acquires the exclusive lane, and removes all
 * matching cached file-info entries.
 */
void moho::FWaitHandleSet::InvalidateFileInfoCache(
  const scfa::StrArg sourcePath
)
{
  if (sourcePath == nullptr || sourcePath[0] == '\0') {
    return;
  }

  fa::string canonicalPath{};
  scfa::STR_CanonizeFilename(&canonicalPath, sourcePath);

  Lock();
  (void)mFileInfo.erase(canonicalPath);
  NotifyAll();
}

/**
 * Resolves file metadata through the wait-handle/VFS runtime when available.
 * The `realOnly` gate is preserved for callsite parity.
 */
bool moho::FILE_GetFileInfo(
  const scfa::StrArg sourcePath,
  SDiskFileInfo* const outInfo,
  const bool realOnly
)
{
  if (sourcePath == nullptr || sourcePath[0] == '\0') {
    return false;
  }

  FILE_EnsureWaitHandleSet();
  if (WaitHandles() != nullptr && WaitHandles()->mHandle != nullptr) {
    return WaitHandles()->mHandle->GetFileInfo(sourcePath, outInfo);
  }

  if (WaitHandles() != nullptr) {
    return WaitHandles()->GetFileInfo(sourcePath, outInfo, realOnly);
  }

  return false;
}

fa::string* moho::FILE_ToMountedPath(
  fa::string* const outPath,
  const scfa::StrArg sourcePath
)
{
  if (outPath == nullptr) {
    return nullptr;
  }

  FILE_EnsureWaitHandleSet();
  outPath->assign_owned(sourcePath != nullptr ? sourcePath : "");

  if (WaitHandles() != nullptr && WaitHandles()->mHandle != nullptr) {
    return WaitHandles()->mHandle->ToMountedPath(outPath, outPath->c_str());
  }

  return outPath;
}
