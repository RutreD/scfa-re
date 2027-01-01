// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/KeyframeFile.h"

#include <system_error>
#include <utility>

#include <zstd.h>

#include "moho/sim/SimKeyframe.h"
#include "platform/OpenFile.h"

namespace scfa::headless
{
  void CKeyframeFile::SContextFreer::operator()(
    ZSTD_CCtx_s* const context
  ) const noexcept
  {
    ZSTD_freeCCtx(context);
  }

  CKeyframeFile::CKeyframeFile(
    const std::filesystem::path& path,
    const SKeyframeLimits& limits,
    const int threads
  )
    : CKeyframeFile(path, limits, Context(ZSTD_createCCtx()), threads)
  {}

  CKeyframeFile::CKeyframeFile(
    const std::filesystem::path& path,
    const SKeyframeLimits& limits,
    Context context,
    const int threads
  )
    : mPart(path)
    , mLimits(limits)
    , mContext(std::move(context))
    , mOut(ZSTD_CStreamOutSize())
  {
    mPart += ".part";
    if (mContext == nullptr) {
      Fail("zstd has no memory to pack it");
      return;
    }
    if (
      ZSTD_isError(ZSTD_CCtx_setParameter(mContext.get(), ZSTD_c_compressionLevel, moho::kSimKeyframeZstdLevel)) ||
      ZSTD_isError(ZSTD_CCtx_setParameter(mContext.get(), ZSTD_c_checksumFlag, 1)) ||
      ZSTD_isError(ZSTD_CCtx_setParameter(mContext.get(), ZSTD_c_nbWorkers, threads))
    ) {
      Fail("zstd refuses its settings");
      return;
    }
    mFile = platform::OpenFile(mPart, "wb");
    if (mFile == nullptr) {
      Fail("cannot write " + platform::PathText(mPart));
      return;
    }
    // Without a buffer each write tells whether it reached the system, and none is left for the end.
    std::setvbuf(mFile, nullptr, _IONBF, 0);
  }

  CKeyframeFile::~CKeyframeFile()
  {
    Close();
  }

  bool CKeyframeFile::Write(
    const void* const bytes,
    const std::size_t byteCount
  )
  {
    if (!mError.empty()) {
      return false;
    }
    if (byteCount > mLimits.raw - mRaw) {
      return Fail("it is larger than " + std::to_string(mLimits.raw) + " bytes");
    }
    mRaw += byteCount;
    return Pack(bytes, byteCount, false);
  }

  bool CKeyframeFile::Commit(
    const std::filesystem::path& path
  )
  {
    if (!mError.empty() || !Pack(nullptr, 0, true)) {
      return false;
    }
    std::FILE* const file = std::exchange(mFile, nullptr);
    std::error_code error;
    if (std::fclose(file) != 0) {
      Fail("cannot write " + platform::PathText(mPart));
    } else if (std::filesystem::rename(mPart, path, error); error) {
      Fail("cannot write " + platform::PathText(path) + ": " + error.message());
    } else {
      return true;
    }
    std::filesystem::remove(mPart, error);
    return false;
  }

  bool CKeyframeFile::Pack(
    const void* const bytes,
    const std::size_t byteCount,
    const bool end
  )
  {
    ZSTD_inBuffer in{bytes, byteCount, 0u};
    for (;;) {
      ZSTD_outBuffer out{mOut.data(), mOut.size(), 0u};
      const std::size_t left = ZSTD_compressStream2(mContext.get(), &out, &in, end ? ZSTD_e_end : ZSTD_e_continue);
      if (ZSTD_isError(left)) {
        return Fail(std::string("zstd: ") + ZSTD_getErrorName(left));
      }
      if (out.pos > mLimits.packed - mPacked) {
        return Fail("packed it is larger than " + std::to_string(mLimits.packed) + " bytes");
      }
      if (std::fwrite(mOut.data(), 1u, out.pos, mFile) != out.pos) {
        return Fail("cannot write " + platform::PathText(mPart));
      }
      mPacked += out.pos;
      if (end ? left == 0u : in.pos == in.size) {
        return true;
      }
    }
  }

  bool CKeyframeFile::Fail(
    std::string error
  )
  {
    mError = std::move(error);
    Close();
    return false;
  }

  void CKeyframeFile::Close()
  {
    if (mFile == nullptr) {
      return;
    }
    std::fclose(std::exchange(mFile, nullptr));
    std::error_code ignored;
    std::filesystem::remove(mPart, ignored);
  }
} // namespace scfa::headless
