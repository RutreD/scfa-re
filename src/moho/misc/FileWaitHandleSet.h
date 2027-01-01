// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <Windows.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>

#include "legacy/thread/Condition.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/core/streams/Stream.h"
#include "legacy/containers/AutoPtr.h"
#include "legacy/containers/Map.h"
#include "moho/containers/TDatList.h"
#include "moho/misc/CVirtualFileSystem.h"
#include "platform/Interlocked.h"

struct lua_State;

namespace LuaPlus
{
  class LuaState;
}

namespace moho
{
  class CZipFile;
  class CScrLuaInitForm;

  enum EFileAttributes : std::uint32_t
  {
    FA_None = 0,
    FA_Directory = 1,
    FA_Readonly = 2,
    FA_Zipped = 4,
  };

  struct SDiskFileInfo
  {
    EFileAttributes mFileAttributes = FA_None;
    std::uint32_t mFileSize = 0;

    /**
     * The write time is an eight-byte quantity, and the whole record inherits
     * its alignment.
     */
    alignas(8) FILETIME mLastWriteTime{};
  };

  struct SFileWaitHandle : TDatListItem<SFileWaitHandle, void>
  {
    /**
     * Closes the owned zip file; the list-item base then unlinks this handle from the mounted-archive list. The unlink
     * comes last, which is what keeps a handle visible on the list for as long as it is being torn down.
     */
    ~SFileWaitHandle();

    volatile platform::InterlockedLong mLock = 0;
    CZipFile* mZipFile = nullptr;
  };

  using FWHSZipFile = SFileWaitHandle;

  struct FWHSEntry
  {
    SFileWaitHandle* mHandle = nullptr;
    std::uint32_t mZipEntryIndex = 0;
  };

  /**
   * The mounted-archive index: one entry per file inside every mounted `.scd`
   * / `.zip`, keyed on its canonical lower-cased path.
   */
  using FWHSZipEntryMap = fa::map<fa::string, FWHSEntry>;

  /**
   * The metadata cache: the last `SDiskFileInfo` resolved for a canonical
   * path, so a repeated `DiskGetFileInfo` does not re-hit the filesystem.
   */
  using FWHSFileInfoMap = fa::map<fa::string, SDiskFileInfo>;

  /**
   * The shared/exclusive gate at the front of `FWaitHandleSet`: readers
   * `Wait`/`Notify`, the one writer `Lock`/`NotifyAll`. Its constructor,
   * destructor and the four gate operations sit together.. , apart from the
   * rest of the wait-handle set.
   */
  class FWHSLock
  {
  public:
    /**
     * Constructs the mutex and condition and clears the three counters.
     */
    FWHSLock() = default;

    /**
     * Takes and drops the mutex once, so no gate operation is mid-flight, then
     * destroys the condition and the mutex.
     */
    ~FWHSLock();

    /**
     * Acquires one shared read lane for wait-handle state and waits while an
     * exclusive locker or queued lock waiters are active.
     */
    void Wait();

    /**
     * Releases one shared read lane and wakes queued exclusive waiters when the
     * shared-reader count reaches zero.
     */
    void Notify();

    /**
     * Acquires the exclusive lock lane, waiting for active readers and any
     * existing exclusive owner to drain.
     */
    void Lock();

    /**
     * Releases the exclusive lock lane and wakes all waiters.
     */
    void NotifyAll();

    fa::mutex mLock;
    fa::condition mObjectSender;
    std::int32_t mLockLevel = 0;
    std::int32_t mWaitingLevel = 0;
    std::uint8_t mIsLocked = 0;
  };

  /**
   * The per-thread error-string slot.
   */
  struct FWHSThreadState
  {
    /**
     * Creates the thread-specific slot `FWaitHandleSet::ErrorString` reads.
     */
    FWHSThreadState();

    /**
     * Releases the calling thread's error string and the slot.
     */
    ~FWHSThreadState();

    void* mTss = nullptr; // boost tss key runtime lane
  };

  /**
   * The process's file layer: the mounted archives, their entry index, the
   * file-info cache and the VFS, behind one shared/exclusive gate.
   * `FILE_EnsureWaitHandleSet` owns the one instance.
   */
  struct FWaitHandleSet : FWHSLock
  {
    /**
     * Constructs the gate, the empty archive list and maps, no VFS, and the
     * thread-specific error slot.
     */
    FWaitHandleSet();

    /**
     * Deletes the VFS and unpublishes `sPFWaitHandleSet`; the members then
     * release the error slot, both maps and the archive list.
     */
    ~FWaitHandleSet();

    TDatList<SFileWaitHandle, void> mZipFiles;
    FWHSZipEntryMap mZipEntries{};
    FWHSFileInfoMap mFileInfo{};
    CVirtualFileSystem* mHandle = nullptr;
    FWHSThreadState mThreadStateInd{};

    /**
     * Unlinks one zip wait-handle entry from the active-handle list, erases
     * matching zip-map records, and destroys the detached handle.
     */
    void RemoveEntry(SFileWaitHandle* handle);

    /**
     * Resolves metadata for one canonical path through zip-entry records and the
     * cached file-info map, then falls back to Win32 file attributes.
     */
    bool GetFileInfo(scfa::StrArg sourcePath, SDiskFileInfo* outInfo, bool realOnly);

    /**
     * Reads one canonicalized file path into an owned mutable memory buffer,
     * preferring mounted zip entries when present.
     */
    [[nodiscard]] scfa::MemBuffer<char> ReadFile(scfa::StrArg sourcePath);

    /**
     * Maps one canonicalized file path into an immutable shared memory view,
     * preferring mounted zip entries when present.
     */
    [[nodiscard]] scfa::MemBuffer<const char> MemoryMapFile(scfa::StrArg sourcePath);

    /**
     * Returns one thread-local error string storage lane for this wait-handle
     * set owner.
     */
    [[nodiscard]] fa::string* ErrorString();

    /**
     * Returns the process-global wait-handle thread-local error string storage.
     */
    [[nodiscard]] static fa::string* GetErrorString();

    /**
     * Canonicalizes one source path, acquires the exclusive lock lane, and
     * removes cached file-info records for that key.
     */
    void InvalidateFileInfoCache(scfa::StrArg sourcePath);
  };

  /**
   * Lazily ensures file wait-handle runtime storage is initialized and
   * globally published.
   */
  void FILE_EnsureWaitHandleSet();

  /**
   * Installs the mounted virtual file system and hands back the one it replaced, so the caller can destroy it. Here
   * that pointer is file-static, so the store needs a named door. This is a structural accommodation.
   */
  CVirtualFileSystem* DISK_ExchangeVFS(CVirtualFileSystem* virtualFileSystem);

  /**
   * Returns the process-global wait-handle set after one-time initialization.
   */
  [[nodiscard]] FWaitHandleSet* FILE_GetWaitHandleSet();

  /**
   * Opens one canonicalized file path for read, preferring mounted zip entries
   * from the wait-handle set before falling back to a regular file stream.
   */
  [[nodiscard]] fa::auto_ptr<scfa::Stream> DISK_OpenFileRead(scfa::StrArg sourcePath);

  /**
   * Opens one file path for write using the legacy buffered file-stream mode.
   */
  [[nodiscard]] fa::auto_ptr<scfa::Stream> DISK_OpenFileWrite(scfa::StrArg sourcePath);

  /**
   * Mounts one zip archive into the process wait-handle runtime and returns
   * the intrusive mounted-handle reference.
   */
  [[nodiscard]] SFileWaitHandle* DISK_MountZipFile(scfa::StrArg sourcePath);

  /**
   * Added in our engine implementation: the mounted paths (the form the mounted-file index and FindFile use) of the
   * entries that differ between archives replaced on disk since they were mounted and the new files mounted in their.
   */
  [[nodiscard]] fa::vector<fa::string> DISK_TakeReplacedArchiveEntries();

  /**
   * Reads one source path into an owned mutable memory buffer through the
   * process wait-handle runtime.
   */
  [[nodiscard]] scfa::MemBuffer<char> DISK_ReadFile(scfa::StrArg sourcePath);

  /**
   * Maps one source path into an immutable shared byte view through the process
   * wait-handle runtime.
   */
  [[nodiscard]] scfa::MemBuffer<const char> DISK_MemoryMapFile(scfa::StrArg sourcePath);

  /**
   * Returns a copy of the current thread-local disk error text.
   */
  [[nodiscard]] fa::string DISK_GetLastError();

  /**
   * Returns the process-global mounted virtual file-system owner pointer.
   */
  [[nodiscard]] CVirtualFileSystem* DISK_GetVFS();

  /**
   * Invalidates one canonical file-info cache entry in the process wait-handle
   * set.
   */
  void DISK_InvalidateFileInfoCache(scfa::StrArg sourcePath);

  /**
   * Added in our engine implementation (headless `--disk-trace`, docs/reference/SWITCHES.md): from now on every file
   * the engine finds, reads or maps and every directory listing is written to `file`, one line each.
   */
  void DISK_SetAccessTrace(std::FILE* file);

  /**
   * Added in our engine implementation: whether `DISK_SetAccessTrace` has a file, so callers
   * skip building lines.
   */
  [[nodiscard]] bool DISK_AccessTraceOn();

  /**
   * Added in our engine implementation: writes `kind path` to the access trace when one is set.
   */
  void DISK_TraceAccess(const char* kind, scfa::StrArg path);

  /**
   * Lua callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_DiskFindFilesL`.
   */
  int cfunc_DiskFindFiles(lua_State* luaContext);

  /**
   * Enumerates mounted VFS files matching `(directory, pattern)` and returns
   * a 1-based Lua string array.
   */
  int cfunc_DiskFindFilesL(LuaPlus::LuaState* state);

  /**
   * Returns the global Lua binder definition for `DiskFindFiles`.
   */
  [[nodiscard]] CScrLuaInitForm* func_DiskFindFiles_LuaFuncDef();

  /**
   * Lua callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_DiskGetFileInfoL`.
   */
  int cfunc_DiskGetFileInfo(lua_State* luaContext);

  /**
   * Resolves one mounted file path and returns Lua metadata details or `false`
   * when the file does not exist.
   */
  int cfunc_DiskGetFileInfoL(LuaPlus::LuaState* state);

  /**
   * Returns the global Lua binder definition for `DiskGetFileInfo`.
   */
  [[nodiscard]] CScrLuaInitForm* func_DiskGetFileInfo_LuaFuncDef();

  /**
   * Lua callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_DiskToLocalL`.
   */
  int cfunc_DiskToLocal(lua_State* luaContext);

  /**
   * Converts one system path to mounted/local VFS path form.
   */
  int cfunc_DiskToLocalL(LuaPlus::LuaState* state);

  /**
   * Returns the global Lua binder definition for `DiskToLocal`.
   */
  [[nodiscard]] CScrLuaInitForm* func_DiskToLocal_LuaFuncDef();

  /**
   * Lua callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_BasenameL`.
   */
  int cfunc_Basename(lua_State* luaContext);

  /**
   * Returns the last path component for one input path, with optional
   * extension stripping.
   */
  int cfunc_BasenameL(LuaPlus::LuaState* state);

  /**
   * Returns the global Lua binder definition for `Basename`.
   */
  [[nodiscard]] CScrLuaInitForm* func_Basename_LuaFuncDef();

  /**
   * Lua callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_DirnameL`.
   */
  int cfunc_Dirname(lua_State* luaContext);

  /**
   * Returns one path with trailing filename removed.
   */
  int cfunc_DirnameL(LuaPlus::LuaState* state);

  /**
   * Returns the global Lua binder definition for `Dirname`.
   */
  [[nodiscard]] CScrLuaInitForm* func_Dirname_LuaFuncDef();

  /**
   * Lua callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_FileCollapsePathL`.
   */
  int cfunc_FileCollapsePath(lua_State* luaContext);

  /**
   * Collapses one path (`/./`, `/../`) and returns `(collapsedPath, success)`.
   */
  int cfunc_FileCollapsePathL(LuaPlus::LuaState* state);

  /**
   * Returns the global Lua binder definition for `FileCollapsePath`.
   */
  [[nodiscard]] CScrLuaInitForm* func_FileCollapsePath_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_DiskFindFiles_LuaFuncDef`.
   */
  [[nodiscard]] CScrLuaInitForm* register_DiskFindFiles_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_DiskGetFileInfo_LuaFuncDef`.
   */
  [[nodiscard]] CScrLuaInitForm* register_DiskGetFileInfo_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_DiskToLocal_LuaFuncDef`.
   */
  [[nodiscard]] CScrLuaInitForm* register_DiskToLocal_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_Basename_LuaFuncDef`.
   */
  [[nodiscard]] CScrLuaInitForm* register_Basename_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_Dirname_LuaFuncDef`.
   */
  [[nodiscard]] CScrLuaInitForm* register_Dirname_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_FileCollapsePath_LuaFuncDef`.
   */
  [[nodiscard]] CScrLuaInitForm* register_FileCollapsePath_LuaFuncDef();

  /**
   * Resolves file metadata through the wait-handle/VFS runtime when available.
   * The `realOnly` gate is preserved for callsite parity.
   */
  bool FILE_GetFileInfo(scfa::StrArg sourcePath, SDiskFileInfo* outInfo, bool realOnly);

  fa::string* FILE_ToMountedPath(fa::string* outPath, scfa::StrArg sourcePath);
} // namespace moho
