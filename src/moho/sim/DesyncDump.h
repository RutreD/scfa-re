// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #216): the files of a desync dump, as the zip a player keeps and as the
// .tar.gz that is uploaded. tools/cmd/desync-diff reads both; tests/samples/desync-dump.* is the dump both sides are
// tested with, so a change here changes the sample too.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "moho/sim/SimWorkerPool.h"

namespace moho
{
  /**
   * One beat's log, compressed.
   */
  struct SDesyncDumpBeat
  {
    int mBeat = 0;
    std::uint32_t mCrc = 0;
    std::uint32_t mRawSize = 0;
    std::vector<unsigned char> mDeflated;
    SFpuControlState mFpu{};
    unsigned int mWorkers = 0;
    unsigned int mCommands = 0;
  };

  /**
   * A checksum that differed from ours.
   */
  struct SDesyncDumpRecord
  {
    int mBeat = 0;
    int mSource = 0;
    int mDetectedAtBeat = 0;
    std::string mOurs;
    std::string mReported;
  };

  struct SDesyncDumpArmy
  {
    int mIndex = 0;
    std::string mPlayer;
    std::string mArmy;
  };

  /**
   * What header.json tells.
   */
  struct SDesyncDumpFacts
  {
    std::string mBuildLabel;
    std::string mBuildIdentity;
    std::string mBuildCommit;
    std::string mBuildArch;
    bool mBuildDirty = false;
    int mFafGameVersion = 0;
    unsigned int mSimFixes = 0;
    std::string mMap;
    std::string mGameModsMd5;
    bool mReplay = false;
    std::string mFafGameId;
    std::vector<std::string> mCommandSources;
    std::vector<SDesyncDumpArmy> mArmies;
    int mLocalArmy = -1;
    int mLastAgreedBeat = -1;
    int mDumpBeat = 0;
    int mForcedDumpBeat = -1;
    std::vector<SDesyncDumpRecord> mRecords; // the first is the desync
    int mChecksumPeriod = 0;
    unsigned int mSimWorkers = 0;
    SFpuControlState mFpu{};
    SFpuControlState mFpuAtStart{};
    std::string mSwitches; // name=value lines
    std::string mReplayPath;
  };

  /**
   * A row of hashes.csv: what one player sent for a beat, and ours.
   */
  struct SDesyncDumpHash
  {
    int mBeat = 0;
    int mSource = 0;
    std::string mName;
    std::string mReported;
    std::string mOurs;
  };

  /**
   * The text files of a dump, without the beats and the notes.
   */
  struct SDesyncDumpTexts
  {
    std::string mHeader;
    std::string mHashes;
    std::string mState;
    std::string mLog;
    std::string mEnvironment;
    std::string mModules;
  };

  [[nodiscard]] std::string DESYNC_DumpHeader(const SDesyncDumpFacts& facts);
  [[nodiscard]] std::string DESYNC_DumpHashes(std::span<const SDesyncDumpHash> hashes);

  /**
   * Compresses a beat's log into `beat`; false when that fails.
   */
  [[nodiscard]] bool DESYNC_PackBeat(const std::string& text, SDesyncDumpBeat& beat);

  /**
   * The bytes a beat takes in the zip.
   */
  [[nodiscard]] std::size_t DESYNC_DumpBeatBytes(const SDesyncDumpBeat& beat);

  /**
   * The dump as a zip. Its texts are packed first, so their size is known before a beat is chosen.
   */
  class CDesyncDumpZip
  {
  public:
    explicit CDesyncDumpZip(const SDesyncDumpTexts& texts);
    ~CDesyncDumpZip();
    CDesyncDumpZip(const CDesyncDumpZip&) = delete;
    CDesyncDumpZip& operator=(const CDesyncDumpZip&) = delete;

    /**
     * The bytes the texts take in the zip.
     */
    [[nodiscard]] std::size_t TextBytes() const;

    /**
     * Writes everything, notes.txt last so it can be written again alone; returns the zip's size.
     */
    std::uint32_t Write(std::FILE* file, std::span<const SDesyncDumpBeat* const> beats, const std::string& notes);

    /**
     * Writes notes.txt again in the zip that Write made; returns the zip's new size.
     */
    std::uint32_t RewriteNotes(std::FILE* file, const std::string& notes);

  private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
  };

  /**
   * The same files as a .tar.gz, the beats as text; false when it could not be written whole.
   */
  [[nodiscard]] bool DESYNC_WriteDumpUpload(
    std::FILE* file,
    const SDesyncDumpTexts& texts,
    std::span<const SDesyncDumpBeat* const> beats,
    const std::string& notes
  );
} // namespace moho
