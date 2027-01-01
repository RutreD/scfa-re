// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/misc/ReplaySeal.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <istream>
#include <ostream>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

#include "scfa/core/streams/Stream.h"
#include "scfa/core/utils/Logging.h"
#include "update/Utf8Path.h"

namespace
{
  /**
   * A seal in its file: the count of bytes, then the digest. Small enough for one write, so a program that is ended
   * leaves a whole one.
   */
  using SealBytes = std::array<char, sizeof(std::uint64_t) + sizeof(scfa::SHA256::Digest)>;

  /**
   * The seal's file, written anew at each flush that has more.
   */
  class CSealFile
  {
  public:
    explicit CSealFile(
      std::filesystem::path path
    )
      : mPath(std::move(path))
      , mFile(mPath, std::ios::binary | std::ios::trunc)
    {
      if (!mFile.is_open()) {
        WarnUnsealed();
      }
    }

    void Write(
      const moho::SReplaySeal& seal
    )
    {
      if (!mFile.is_open() || seal.bytes == mBytes) {
        return;
      }
      mBytes = seal.bytes;
      SealBytes bytes;
      for (std::size_t at = 0; at < sizeof(seal.bytes); ++at) {
        bytes[at] = static_cast<char>(seal.bytes >> (8 * at));
      }
      std::memcpy(bytes.data() + sizeof(seal.bytes), seal.digest.data(), seal.digest.size());
      if (!mFile.seekp(0).write(bytes.data(), bytes.size()).flush()) {
        Remove(); // an old seal would offer a replay that ends too early
        WarnUnsealed();
      }
    }

    void Remove()
    {
      mFile.close();
      std::error_code ignored;
      std::filesystem::remove(mPath, ignored);
    }

  private:
    void WarnUnsealed() const
    {
      scfa::Warnf(
        "This match's replay can't be saved by another program: its seal (%s) can't be written",
        moho::PathToUtf8(mPath).c_str()
      );
    }

    std::filesystem::path mPath;
    std::ofstream mFile;
    std::uint64_t mBytes = 0;
  };

  class CSealedRecording final : public scfa::Stream
  {
  public:
    CSealedRecording(
      std::unique_ptr<scfa::Stream> sink,
      std::string where,
      moho::ReplayEnd end,
      std::unique_ptr<CSealFile> file
    )
      : mSink(std::move(sink))
      , mWhere(std::move(where))
      , mEnd(std::move(end))
      , mFile(std::move(file))
    {}

    ~CSealedRecording() override
    {
      CSealedRecording::VirtFlush(); // the sink's own end hides a failed write
      if (mSink != nullptr) {
        mSink.reset();
        if (mEnd) {
          mEnd(mSealer.Seal());
        }
      }
    }

    void VirtWrite(
      const char* const data,
      const std::size_t size
    ) override
    {
      if (mSink == nullptr) {
        return;
      }
      try {
        mSink->Write(data, size);
        mSealer.Add(data, size);
      } catch (const std::runtime_error& error) {
        GiveUp(error);
      }
    }

    void VirtFlush() override // at every beat, by CDecoder
    {
      if (mSink == nullptr) {
        return;
      }
      try {
        mSink->VirtFlush();
        if (mFile != nullptr) {
          mFile->Write(mSealer.Seal());
        }
      } catch (const std::runtime_error& error) {
        GiveUp(error);
      }
    }

    void VirtClose(
      const Mode mode
    ) override
    {
      if (mSink != nullptr) {
        mSink->VirtClose(mode);
      }
    }

  private:
    void GiveUp(
      const std::runtime_error& error
    )
    {
      scfa::Warnf(
        "This match is recorded no further, its replay (%s) refused a write: %s", mWhere.c_str(), error.what()
      );
      mSink.reset();
      if (mFile != nullptr) {
        mFile->Remove();
      }
      if (mEnd) {
        mEnd(std::nullopt);
      }
    }

    std::unique_ptr<scfa::Stream> mSink; ///< null once it refused a write
    std::string mWhere;
    moho::ReplayEnd mEnd;
    std::unique_ptr<CSealFile> mFile; ///< null: nobody else reads the seal
    moho::CReplaySealer mSealer;
  };
} // namespace

void moho::CReplaySealer::Add(
  const void* const data,
  const std::size_t size
) noexcept
{
  mHash.Update(data, size);
  mBytes += size;
}

moho::SReplaySeal moho::CReplaySealer::Seal() const noexcept
{
  return {.bytes = mBytes, .digest = mHash.Snapshot()};
}

std::unique_ptr<scfa::Stream> moho::REPLAY_SealRecording(
  std::unique_ptr<scfa::Stream> sink,
  std::string where,
  ReplayEnd end
)
{
  if (sink == nullptr) {
    return nullptr;
  }
  return std::make_unique<CSealedRecording>(std::move(sink), std::move(where), std::move(end), nullptr);
}

std::unique_ptr<scfa::Stream> moho::REPLAY_SealRecording(
  std::unique_ptr<scfa::Stream> sink,
  std::string where,
  std::filesystem::path sealFile
)
{
  if (sink == nullptr) {
    return nullptr;
  }
  return std::make_unique<CSealedRecording>(
    std::move(sink), std::move(where), ReplayEnd(), std::make_unique<CSealFile>(std::move(sealFile))
  );
}

std::optional<moho::SReplaySeal> moho::REPLAY_ReadSeal(
  const std::filesystem::path& sealFile
)
{
  std::ifstream file(sealFile, std::ios::binary);
  SealBytes bytes;
  if (!file.read(bytes.data(), bytes.size())) {
    return std::nullopt;
  }
  SReplaySeal seal;
  for (std::size_t at = 0; at < sizeof(seal.bytes); ++at) {
    seal.bytes |= std::uint64_t{static_cast<std::uint8_t>(bytes[at])} << (8 * at);
  }
  std::memcpy(seal.digest.data(), bytes.data() + sizeof(seal.bytes), seal.digest.size());
  return seal;
}

bool moho::REPLAY_CopySealed(
  std::istream& from,
  std::ostream& to,
  const SReplaySeal& seal
)
{
  constexpr std::uint64_t kPiece = 256u * 1024u;
  std::vector<char> piece(static_cast<std::size_t>(std::min(kPiece, seal.bytes)));
  CReplaySealer copied;
  for (std::uint64_t left = seal.bytes; left != 0;) {
    const auto size = static_cast<std::size_t>(std::min<std::uint64_t>(left, piece.size()));
    if (!from.read(piece.data(), static_cast<std::streamsize>(size))) {
      return false;
    }
    if (!to.write(piece.data(), static_cast<std::streamsize>(size))) {
      return false;
    }
    copied.Add(piece.data(), size);
    left -= size;
  }
  return to.flush() && copied.Seal() == seal;
}
