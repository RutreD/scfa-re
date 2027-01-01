// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/ReplayKeyframes.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <print>
#include <stdexcept>
#include <vector>

#include <zlib.h>

#include <memory>
#include "scfa/core/algorithms/MD5.h"
#include "scfa/core/containers/WriteArchive.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/CSaveGameRequestImpl.h"
#include "moho/misc/ISaveRequest.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/ISTIDriver.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/SimKeyframe.h"
#include "platform/OpenFile.h"

namespace scfa::headless
{
  namespace
  {
    using Clock = std::chrono::steady_clock;

    /**
     * Added in our engine implementation: see `scfa::CreateFastBinaryWriteArchive`. The file's
     * format is the same.
     */
    bool save_FastKeyframeArchive = true;
    moho::TConVar<bool> gTConVar_save_FastKeyframeArchive(
      "save_FastKeyframeArchive",
      "A replay keyframe's save looks up pointers in a hash index and writes through a memory buffer (1, the default), "
      "or as a saved game does (0). Same file format.",
      &save_FastKeyframeArchive
    );

    /**
     * One keyframe. The sim's thread calls `GetArchive` between beats and saves the sim into
     * it (`CSimDriver::PreparePendingSaveRequestLocked`); `CSimDriver::Dispatch` then calls
     * `Save` on the main thread, which hands the result back and deletes the request, as
     * `CSaveGameRequestImpl::Save` does.
     */
    class CKeyframeRequest final : public moho::ISaveRequest
    {
    public:
      CKeyframeRequest(
        CReplayKeyframes& owner,
        std::filesystem::path path,
        const moho::Sim* const sim
      )
        : mOwner(owner)
        , mPath(std::move(path))
        , mSim(sim)
      {}

      scfa::WriteArchive* GetArchive() override
      {
        mStart = Clock::now();
        mBeat = mSim != nullptr ? mSim->mCurBeat : 0u;
        moho::gSimExactSaveCount.fetch_add(1u);
        moho::gSimExactArchive.store(true);
        if (const SKeyframeLimits* const limits = mOwner.PackLimits()) {
          return PackedArchive(*limits);
        }
        std::FILE* const file = platform::OpenFile(WritePath(), "wb");
        if (file == nullptr) {
          // `Sim::SaveState` writes through the archive it is given; the driver catches the throw.
          throw std::runtime_error("cannot write " + moho::DISK_PathText(mPath));
        }
        mFile = std::shared_ptr<std::FILE>(file, moho::SFileStarCloser{});
        if (mSim != nullptr) {
          moho::SSimKeyframeHeader header{};
          moho::SIM_CaptureKeyframeHeader(*mSim, header);
          if (!moho::SIM_WriteKeyframeHeader(file, header)) {
            throw std::runtime_error("cannot write " + moho::DISK_PathText(mPath));
          }
        }
        mArchive =
          save_FastKeyframeArchive ? scfa::CreateFastBinaryWriteArchive(mFile) : scfa::CreateBinaryWriteArchive(mFile);
        return mArchive;
      }

      void Save(
        const moho::SSaveGameDispatchData& data
      ) override
      {
        const double seconds = std::chrono::duration<double>(Clock::now() - mStart).count();
        delete mArchive;
        mArchive = nullptr;
        // The last bytes leave the buffer at the flush, where a full disk may refuse them; the close can't tell.
        const bool written = mFile == nullptr || (std::fflush(mFile.get()) == 0 && std::ferror(mFile.get()) == 0);
        mFile.reset();
        if (mPacked != nullptr) {
          SavePacked(data, seconds);
        } else if (!written && data.useSuggestedName) {
          std::error_code ignored;
          std::filesystem::remove(WritePath(), ignored);
          mOwner.OnFailed(mBeat, "cannot write " + moho::DISK_PathText(mPath));
        } else if (mOwner.IsPreparing() && data.useSuggestedName) {
          std::error_code ignored;
          std::filesystem::rename(WritePath(), mPath, ignored);
          mOwner.OnPrepared(mBeat, seconds);
        } else {
          mOwner.OnSaved(mBeat, mPath, seconds, data.useSuggestedName, data.saveName.c_str());
        }
        delete this;
      }

    private:
      ~CKeyframeRequest()
      {
        delete mArchive;
      }

      /**
       * The viewer looks for whole files only, so a file it waits for has another name until its end.
       */
      [[nodiscard]] std::filesystem::path WritePath() const
      {
        std::filesystem::path path = mPath;
        if (mOwner.IsPreparing()) {
          path += ".part";
        }
        return path;
      }

      /**
       * Packed as it is saved, so only the small file ever reaches the disk.
       */
      [[nodiscard]] scfa::WriteArchive* PackedArchive(
        const SKeyframeLimits& limits
      )
      {
        // The viewer waits for these: the sim's thread leaves the packing to one of zstd's, which is faster than it.
        mPacked = std::make_unique<CKeyframeFile>(mPath, limits, mOwner.IsPreparing() ? 1 : 0);
        if (mSim != nullptr && mPacked->Error().empty()) {
          moho::SSimKeyframeHeader header{};
          moho::SIM_CaptureKeyframeHeader(*mSim, header);
          mTick = header.tick;
          (void)moho::SIM_WriteKeyframeHeader(*mPacked, header); // the file keeps why it failed
        }
        if (!mPacked->Error().empty()) {
          throw std::runtime_error(mPacked->Error());
        }
        mArchive = scfa::CreateFastBinaryWriteArchive(*mPacked);
        return mArchive;
      }

      /**
       * Names the file when the sim was saved and every byte of it was written; else nothing is left of it.
       */
      void SavePacked(
        const moho::SSaveGameDispatchData& data,
        const double seconds
      )
      {
        // The viewer takes the tick from the name, without unpacking it.
        std::filesystem::path path = mPath;
        if (mOwner.IsPreparing()) {
          path.replace_filename("keyframe_" + std::to_string(mTick) + ".bin.zst");
        } else {
          path += ".zst";
        }
        if (!data.useSuggestedName || !mPacked->Commit(path)) {
          mOwner.OnFailed(mBeat, mPacked->Error().empty() ? data.saveName.c_str() : mPacked->Error());
        } else if (mOwner.IsPreparing()) {
          mOwner.OnPrepared(mBeat, seconds);
        } else {
          mOwner.OnPacked(mBeat, mPacked->RawBytes(), mPacked->PackedBytes(), seconds);
        }
      }

      CReplayKeyframes& mOwner;
      std::filesystem::path mPath;
      const moho::Sim* mSim;
      std::uint32_t mBeat = 0;
      Clock::time_point mStart{};
      std::shared_ptr<std::FILE> mFile;
      std::unique_ptr<CKeyframeFile> mPacked;
      std::uint32_t mTick = 0;
      scfa::WriteArchive* mArchive = nullptr;
    };

    [[nodiscard]] bool ReadWholeFile(
      const std::filesystem::path& path,
      std::vector<unsigned char>& bytes
    )
    {
      std::FILE* const file = platform::OpenFile(path, "rb");
      if (file == nullptr) {
        return false;
      }
      std::fseek(file, 0, SEEK_END);
      const long size = std::ftell(file);
      std::fseek(file, 0, SEEK_SET);
      bytes.resize(size > 0 ? static_cast<std::size_t>(size) : 0u);
      const bool read = bytes.empty() || std::fread(bytes.data(), bytes.size(), 1u, file) == 1u;
      std::fclose(file);
      return read;
    }
  } // namespace

  CReplayKeyframes::CReplayKeyframes(
    const std::string& directory,
    const int everyBeats,
    const bool keep,
    std::string label,
    std::map<int, std::string>* const index
  )
    : mDirectory(moho::DISK_PathFromText(directory.c_str()))
    , mLabel(std::move(label))
    , mEveryBeats(everyBeats)
    , mKeep(keep)
    , mNextBeat(index != nullptr && !index->empty() ? index->rbegin()->first + everyBeats : everyBeats)
    , mIndex(index)
  {
    std::error_code ignored;
    std::filesystem::create_directories(mDirectory, ignored);
  }

  void CReplayKeyframes::OnBeat(
    moho::ISTIDriver& driver,
    const moho::Sim* const sim,
    const int beat
  )
  {
    if (mPending || beat < mNextBeat) {
      return;
    }
    mPending = true;
    mNextBeat = beat + mEveryBeats;
    // The label in the name keeps parallel runs sharing a folder apart.
    const std::string name = mLabel + "_keyframe_" + std::to_string(beat) + ".bin";
    driver.RequestSaveGame(new CKeyframeRequest(*this, mDirectory / name, sim));
  }

  void CReplayKeyframes::OnSaved(
    const std::uint32_t beat,
    const std::filesystem::path& path,
    const double saveSeconds,
    const bool succeeded,
    const std::string& error
  )
  {
    mPending = false;
    std::vector<unsigned char> bytes;
    if (!succeeded || !ReadWholeFile(path, bytes) || bytes.empty()) {
      OnFailed(beat, succeeded ? "empty file" : error);
      return;
    }

    scfa::MD5Context md5{};
    md5.Reset();
    md5.Update(bytes.data(), bytes.size());

    const Clock::time_point packStart = Clock::now();
    uLongf packedSize = moho::SIM_KeyframePackBound(static_cast<uLong>(bytes.size()));
    std::vector<unsigned char> packed(packedSize);
    const bool packedOk =
      compress2(packed.data(), &packedSize, bytes.data(), static_cast<uLong>(bytes.size()), 1) == Z_OK;
    const double packSeconds = std::chrono::duration<double>(Clock::now() - packStart).count();

    ++mCount;
    mLargestRaw = std::max<std::uint64_t>(mLargestRaw, bytes.size());
    if (packedOk) {
      mLargestPacked = std::max<std::uint64_t>(mLargestPacked, packedSize);
      mTotalPacked += packedSize;
    }
    mLongestSave = std::max(mLongestSave, saveSeconds);
    mTotalSave += saveSeconds;
    mTotalPack += packSeconds;

    std::println(
      "[{}] keyframe beat {}: {} bytes, zlib-1 {} bytes in {:.0f} ms, saved within {:.0f} ms, md5 {}",
      mLabel,
      beat,
      bytes.size(),
      packedOk ? static_cast<unsigned long>(packedSize) : 0ul,
      packSeconds * 1000.0,
      saveSeconds * 1000.0,
      md5.Digest().ToString().c_str()
    );
    std::fflush(stdout);

    if (mIndex != nullptr) {
      (*mIndex)[static_cast<int>(beat)] = moho::DISK_PathText(path);
    }

    if (!mKeep) {
      std::error_code ignored;
      std::filesystem::remove(path, ignored);
    }
  }

  void CReplayKeyframes::OnFailed(
    const std::uint32_t beat,
    const std::string& error
  )
  {
    mPending = false;
    ++mFailures;
    std::println("[{}] KEYFRAME-FAILED beat {}: {}", mLabel, beat, error);
    std::fflush(stdout);
  }

  void CReplayKeyframes::OnPacked(
    const std::uint32_t beat,
    const std::uint64_t rawBytes,
    const std::uint64_t packedBytes,
    const double saveSeconds
  )
  {
    mPending = false;
    ++mCount;
    mLargestRaw = std::max(mLargestRaw, rawBytes);
    mLongestSave = std::max(mLongestSave, saveSeconds);
    mTotalSave += saveSeconds;
    std::println(
      "[{}] keyframe beat {}: {} bytes, packed {} bytes, saved within {:.0f} ms",
      mLabel,
      beat,
      rawBytes,
      packedBytes,
      saveSeconds * 1000.0
    );
    std::fflush(stdout);
  }

  void CReplayKeyframes::OnPrepared(
    const std::uint32_t beat,
    const double saveSeconds
  )
  {
    mPending = false;
    ++mCount;
    mLongestSave = std::max(mLongestSave, saveSeconds);
    mTotalSave += saveSeconds;
    std::println("[{}] keyframe beat {} prepared in {:.0f} ms", mLabel, beat, saveSeconds * 1000.0);
    std::fflush(stdout);
  }

  std::string CReplayKeyframes::Summary() const
  {
    char line[320];
    std::snprintf(
      line,
      sizeof(line),
      "keyframes: %d taken, %d failed, largest %.1f MB raw / %.1f MB zlib-1, all zlib-1 %.1f MB, "
      "save at most %.0f ms (mean %.0f), zlib mean %.0f ms",
      mCount,
      mFailures,
      static_cast<double>(mLargestRaw) / 1048576.0,
      static_cast<double>(mLargestPacked) / 1048576.0,
      static_cast<double>(mTotalPacked) / 1048576.0,
      mLongestSave * 1000.0,
      mCount > 0 ? mTotalSave * 1000.0 / mCount : 0.0,
      mCount > 0 ? mTotalPack * 1000.0 / mCount : 0.0
    );
    return line;
  }
} // namespace scfa::headless
