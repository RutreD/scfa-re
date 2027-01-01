// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <Windows.h>

#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/core/containers/String.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "legacy/containers/AutoPtr.h"
#include "legacy/containers/Map.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"

namespace moho
{
  struct CZipFileEntry
  {
    std::uint16_t mGeneralPurposeFlags = 0;
    std::uint16_t mCompressionMethod = 0;
    std::uint16_t mDosDate = 0;
    std::uint16_t mDosTime = 0;
    std::uint32_t mCompressedSize = 0;
    std::uint32_t mUncompressedSize = 0;
    fa::string mName{};
    std::uint32_t mLocalHeaderOffset = 0;
    std::int32_t mCachedDataOffset = -1;
  };

  struct SZipFileCachedEntry
  {
    std::shared_ptr<CZipFileEntry> mEntry{};
    std::shared_ptr<const char> mData{};
  };

  struct ZipEntryNameLess
  {
    [[nodiscard]] static bool operator()(
      const fa::string& lhs,
      const fa::string& rhs
    )
    {
      return scfa::STR_CompareNoCase(lhs.c_str(), rhs.c_str()) < 0;
    }
  };

  /**
   * Canonical entry name -> index into `CZipFile::mEntries`.
   */
  using SZipFileNameIndexMap = fa::map<fa::string, std::uint32_t, ZipEntryNameLess>;

#pragma pack(push, 1)
  struct SZipLocalFileHeader
  {
    std::uint32_t mSignature = 0;
    std::uint16_t mVersionNeeded = 0;
    std::uint16_t mGeneralPurposeFlags = 0;
    std::uint16_t mCompressionMethod = 0;
    std::uint16_t mDosTime = 0;
    std::uint16_t mDosDate = 0;
    std::uint32_t mCrc32 = 0;
    std::uint32_t mCompressedSize = 0;
    std::uint32_t mUncompressedSize = 0;
    std::uint16_t mFileNameLength = 0;
    std::uint16_t mExtraFieldLength = 0;
  };
#pragma pack(pop)

  static_assert(
    offsetof(SZipLocalFileHeader, mFileNameLength) == 0x1A,
    "SZipLocalFileHeader::mFileNameLength offset must be 0x1A"
  );
  static_assert(
    offsetof(SZipLocalFileHeader, mExtraFieldLength) == 0x1C,
    "SZipLocalFileHeader::mExtraFieldLength offset must be 0x1C"
  );
  static_assert(sizeof(SZipLocalFileHeader) == 0x1E, "SZipLocalFileHeader size must be 0x1E");

  /**
   * Added in our engine implementation (`res_ZipKeepOpen`): while one of these lives on a thread,
   * that thread's `CZipFile::ReadEntry` calls keep each archive open instead of opening it for
   * every file. All of them close when it ends, as an open archive can't be replaced. Reads return
   * the same bytes. `/nozipkeepopen` turns it off at startup.
   */
  class CZipFileReadScope
  {
  public:
    CZipFileReadScope();
    ~CZipFileReadScope();
    CZipFileReadScope(const CZipFileReadScope&) = delete;
    CZipFileReadScope& operator=(const CZipFileReadScope&) = delete;

  private:
    bool mOwnsArchives = false;
  };

  class CZipFile
  {
  public:
    /**
     * A program with no UI, whose loaded data lives elsewhere.
     */
    static void SetKeepEntryData(bool keep) noexcept;

    static constexpr std::uint32_t kInvalidEntryIndex = 0xFFFFFFFFu;

    /**
     * Opens one zip archive path, parses central-directory metadata, and builds
     * entry-index lookup state used by the runtime read APIs.
     */
    explicit CZipFile(scfa::StrArg sourcePath);

    /**
     * Releases map/vector-owned zip metadata and resets the owned path string.
     */
    ~CZipFile();

    /**
     * Resolves one canonical zip entry name to entry index, or returns `0xFFFFFFFF`.
     */
    [[nodiscard]] std::uint32_t FindFile(const fa::string& canonicalPath) const;

    /**
     * Opens one zip entry by canonical path as a memory-backed read stream.
     */
    [[nodiscard]] fa::auto_ptr<scfa::Stream> OpenFile(const fa::string& canonicalPath) const;

    /**
     * Reads one zip entry by canonical path into immutable shared-memory bytes.
     */
    [[nodiscard]] scfa::MemBuffer<const char> ReadFile(const fa::string& canonicalPath) const;

    /**
     * Reads one zip entry by canonical path and returns a mutable byte copy.
     */
    [[nodiscard]] scfa::MemBuffer<char> CopyFile(const fa::string& canonicalPath) const;

    /**
     * Returns the canonical zip-entry name for one validated entry index.
     */
    [[nodiscard]] const fa::string& GetEntryName(std::uint32_t entryIndex) const;

    /**
     * Returns uncompressed byte size for one validated zip entry.
     */
    [[nodiscard]] std::uint32_t GetEntrySize(std::uint32_t entryIndex) const;

    /**
     * Converts the entry DOS date/time pair into Win32 FILETIME.
     */
    [[nodiscard]] FILETIME GetEntryLastModTime(std::uint32_t entryIndex) const;

    /**
     * Opens one zip entry by index as a memory-backed read stream.
     */
    [[nodiscard]] fa::auto_ptr<scfa::Stream> OpenEntry(std::uint32_t entryIndex) const;

    /**
     * Reads one zip entry by index, inflating method-8 entries when needed, and
     * caches immutable bytes for later reads.
     */
    [[nodiscard]] scfa::MemBuffer<const char> ReadEntry(std::uint32_t entryIndex) const;

    /**
     * Reads one zip entry by index and returns a mutable byte copy.
     */
    [[nodiscard]] scfa::MemBuffer<char> CopyEntry(std::uint32_t entryIndex) const;

  private:
    [[nodiscard]] SZipFileCachedEntry& GetCachedEntryOrThrow(std::uint32_t entryIndex, const char* message) const;
    [[nodiscard]] const CZipFileEntry& GetEntryOrThrow(std::uint32_t entryIndex, const char* message) const;
    void BuildEntryIndex(const char* archivePath);

  public:
    fa::string mPath{};
    fa::vector<SZipFileCachedEntry> mEntries{};
    /**
     * Added in our engine implementation: the archive's size when it was opened; no entry holds more than that.
     */
    std::uint64_t mArchiveSize = 0;
    /**
     * Changed in our engine implementation: entry indices sorted by name. The map keeps
     * a second copy of every name and a node per entry, for lookups only this file
     * makes.
     */
    fa::vector<std::uint32_t> mEntryByCanonicalPath{};
  };
} // namespace moho
