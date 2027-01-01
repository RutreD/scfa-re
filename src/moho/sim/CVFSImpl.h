// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <vector>

#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/misc/CVirtualFileSystem.h"

namespace moho
{
  struct SFileWaitHandle;

  struct SVFSMountPoint
  {
    /**
     * Initializes one mount-point lane with empty directory state, `/` mount
     * root, and no mounted zip handle.
     */
    SVFSMountPoint();

    /**
     * Initializes one mount-point lane from explicit directory/mountpoint text
     * tokens and clears mounted-zip ownership.
     */
    SVFSMountPoint(scfa::StrArg dir, scfa::StrArg mountpoint);

    SVFSMountPoint(const SVFSMountPoint& other);
    SVFSMountPoint(SVFSMountPoint&& other) noexcept;

    /**
     * Copies directory + mountpoint strings and transfers zip-handle ownership
     * with correct retain/release semantics.
     */
    SVFSMountPoint& operator=(const SVFSMountPoint& other);
    SVFSMountPoint& operator=(SVFSMountPoint&& other) noexcept;

    /**
     * Releases mountpoint-owned zip-handle reference and clears owned strings.
     */
    ~SVFSMountPoint();

    fa::string mDir;
    fa::string mMountpoint;
    SFileWaitHandle* mZipHandle;
  };

  class CVFSImpl : public CVirtualFileSystem
  {
  public:
    /**
     * &,boost::filesystem::basic_path<std::string,boost::filesystem::path_traits> const &
     *
     * Initializes VFS mountpoint storage and expands configured mount lanes.
     */
    CVFSImpl(const fa::vector<SVFSMountPoint>& mountpoints, const std::filesystem::path& launchDir);

    ~CVFSImpl() override;

    /**
     * Resolves one mounted path to an on-disk/zip-backed path and writes the
     * first match to `outPath`.
     */
    fa::string* FindFile(fa::string* outPath, scfa::StrArg sourcePath, SDiskFileInfo* outInfo) override;

    /**
     * Converts one real path under mounted directories into mounted VFS path
     * form.
     */
    fa::string* ToMountedPath(fa::string* outPath, scfa::StrArg sourcePath) override;

    /**
     * Resolves metadata for one mounted path through the file wait-handle set.
     */
    bool GetFileInfo(scfa::StrArg sourcePath, SDiskFileInfo* outInfo) override;

    /**
     * Enumerates mounted files that match `queryPath` under `mountPrefix`, traversing zip-backed and directory-backed
     * lanes, then sorts and de-duplicates the output list.
     */
    void EnumerateFiles(
      scfa::StrArg mountPrefix,
      scfa::StrArg queryPath,
      bool allowPrefixWildcard,
      fa::vector<fa::string>* outPaths
    ) override;

    /**
     * Enumerates child mounted directories beneath `mountPrefix`, then sorts
     * and de-duplicates the output list.
     */
    void EnumerateChildren(scfa::StrArg mountPrefix, fa::vector<fa::string>* outPaths) override;

  private:
    /**
     * Resolves one configured mount source to concrete search-path candidates
     * and forwards each candidate to `AddSearchPath`.
     */
    void AddMountPoint(const SVFSMountPoint& mountPoint, const std::filesystem::path& launchDir);

    /**
     * Registers one resolved directory/zip search path under the source mountpoint root, optionally enables disk-watch
     * registration for directory lanes, and mounts zip handles when needed.
     */
    void AddSearchPath(const SVFSMountPoint& mountPoint, const fa::string& resolvedPath, bool isDirectory);

  public:
    /**
     * Added in our engine implementation (map editor): mounts one more directory at `mountpoint`, after the others, as
     * an init file's MountDirectory does at startup. The editor mounts the map folders it makes this way.
     */
    void MountDirectoryLate(const std::filesystem::path& directory, scfa::StrArg mountpoint);

    /**
     * Added in our engine implementation (scfa-lua.nx2, moho/misc/ScfaLuaOverrides.cpp): one
     * mounted file served from another place. Both paths are lowercase; `mDiskPath` is a path
     * inside a zip archive, in the form FindFile gives (`<archive>\lua\ui\uimain.lua`).
     */
    struct SFileReplacement
    {
      fa::string mMountedPath;
      fa::string mDiskPath;
    };

    /**
     * Added in our engine implementation: FindFile and GetFileInfo answer each `replacements` entry's mounted path with
     * its disk path, before any mount point, and ToMountedPath maps the disk path back.
     */
    void SetFileReplacements(SFileWaitHandle* archive, std::vector<SFileReplacement> replacements);

    /**
     * Added in our engine implementation: the replacement for one lowercase mounted path, or nullptr.
     */
    [[nodiscard]] const SFileReplacement* FindReplacement(const fa::string& loweredMountedPath) const;

    fa::vector<SVFSMountPoint> mMountpoints;

    std::vector<SFileReplacement> mReplacements;
    SVFSMountPoint mReplacementArchive; // owns the archive's zip handle
  };

  /**
   * Allocates and returns one concrete `CVFSImpl` instance as the
   * `CVirtualFileSystem` interface.
   */
  [[nodiscard]] CVirtualFileSystem*
  VFS_Create(const fa::vector<SVFSMountPoint>& mountpoints, const std::filesystem::path& launchDir);

  /**
   * Added in our engine implementation (`res_CacheFileLookups`): forgets every remembered `CVFSImpl::FindFile` answer.
   * Called wherever the engine itself deletes or moves files, so a lookup after that sees the disk as it is.
   */
  void DISK_InvalidateFileLookups();

  /**
   * Added in our engine implementation: changes whenever mounted file lookups are invalidated (see
   * DISK_InvalidateFileLookups).
   */
  [[nodiscard]] std::uint64_t DISK_FileLookupGeneration();

  /**
   * Added in our engine implementation (dedicated-server plan WPR.22, `res_EnumOrderFuzz`): the order-fuzz seed, 0 when
   * off. Resolved from `/enumorderfuzz N` on first use, then the console variable.
   */
  [[nodiscard]] std::uint32_t DISK_EnumerationOrderFuzzSeed();

  /**
   * Added in our engine implementation (dedicated-server plan WPR.22): with `res_EnumOrderFuzz` on, puts one directory
   * listing, as the file system returned it, into a fixed pseudo-random order before the engine sorts it.
   */
  template <class Iterator, class NameOf>
  void DISK_FuzzEnumerationOrder(
    const Iterator first,
    const Iterator last,
    const NameOf nameOf
  )
  {
    const std::uint32_t seed = DISK_EnumerationOrderFuzzSeed();
    if (seed == 0u || last - first < 2) {
      return;
    }
    std::sort(first, last, [&nameOf](const auto& lhs, const auto& rhs) {
      return std::strcmp(nameOf(lhs), nameOf(rhs)) < 0;
    });
    std::uint64_t state = static_cast<std::uint64_t>(seed) * 0x9E3779B97F4A7C15ull;
    for (Iterator it = first; it != last; ++it) {
      for (const char* c = nameOf(*it); *c != '\0'; ++c) {
        state = (state ^ static_cast<unsigned char>(*c)) * 0x100000001B3ull;
      }
    }
    if (state == 0u) {
      state = 1u;
    }
    for (auto i = last - first - 1; i > 0; --i) {
      state ^= state << 13;
      state ^= state >> 7;
      state ^= state << 17;
      const auto j = static_cast<decltype(i)>(state % static_cast<std::uint64_t>(i + 1));
      std::iter_swap(first + i, first + j);
    }
  }
} // namespace moho
