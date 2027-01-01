// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "scfa/core/containers/WriteArchive.h"

struct ZSTD_CCtx_s;

namespace scfa::headless
{
  /**
   * How large a packed keyframe may be: what goes into it, and what reaches the disk.
   */
  struct SKeyframeLimits
  {
    std::uint64_t raw = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t packed = std::numeric_limits<std::uint64_t>::max();
  };

  /**
   * A keyframe that is packed while the sim is saved into it, and that is there only when it is whole.
   *
   * It is written beside its place, as `<path>.part`. `Commit` gives it its name after the last byte is written and the
   * file is closed; without that the part is deleted. The end of a save says less: the C library may hold the last
   * bytes back until the file is closed, and only then is it known whether there was room for them. A failure is kept,
   * so that a caller who overlooks one gets no file.
   *
   * No byte over a limit is written, so nothing outside has to watch the file, and it is the same on each system.
   * The digest of zstd stands at the end: a file that was cut or changed later fails when it is unpacked.
   */
  class CKeyframeFile final : public scfa::WriteArchiveSink
  {
  public:
    /**
     * The memory in which zstd packs.
     */
    struct SContextFreer
    {
      void operator()(ZSTD_CCtx_s* context) const noexcept;
    };
    using Context = std::unique_ptr<ZSTD_CCtx_s, SContextFreer>;

    /**
     * With `threads` of zstd's own to pack it, `Write` only copies the bytes and waits once these are some 30 MB
     * behind. A failure or a limit then shows in a later `Write`, or in `Commit`.
     */
    explicit CKeyframeFile(const std::filesystem::path& path, const SKeyframeLimits& limits = {}, int threads = 0);
    /**
     * With an empty `context`, which is what zstd gives without memory for one, it fails and writes nothing.
     */
    CKeyframeFile(const std::filesystem::path& path, const SKeyframeLimits& limits, Context context, int threads = 0);
    CKeyframeFile(const CKeyframeFile&) = delete;
    CKeyframeFile& operator=(const CKeyframeFile&) = delete;
    ~CKeyframeFile() override;

    [[nodiscard]] bool Write(const void* bytes, std::size_t byteCount) override;

    /**
     * Ends the file and names it `path`. False when it is not whole; then nothing has that name.
     */
    [[nodiscard]] bool Commit(const std::filesystem::path& path);

    /**
     * Why it failed, or empty.
     */
    [[nodiscard]] const std::string& Error() const noexcept
    {
      return mError;
    }
    [[nodiscard]] std::uint64_t RawBytes() const noexcept
    {
      return mRaw;
    }
    [[nodiscard]] std::uint64_t PackedBytes() const noexcept
    {
      return mPacked;
    }

  private:
    /**
     * Packs `byteCount` bytes, or the end of the file, and writes what comes out.
     */
    [[nodiscard]] bool Pack(const void* bytes, std::size_t byteCount, bool end);
    bool Fail(std::string error);
    void Close();

    std::filesystem::path mPart;
    SKeyframeLimits mLimits;
    std::FILE* mFile = nullptr;
    Context mContext;
    std::vector<char> mOut;
    std::uint64_t mRaw = 0;
    std::uint64_t mPacked = 0;
    std::string mError;
  };
} // namespace scfa::headless
