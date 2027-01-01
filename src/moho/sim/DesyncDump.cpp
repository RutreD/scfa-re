// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/DesyncDump.h"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <format>
#include <utility>

#include <zlib.h>

#include "moho/sim/DesyncTelemetry.h"
#include "platform/LocalTime.h"

namespace moho
{
  namespace
  {
    [[nodiscard]] bool DeflateRaw(
      const void* const data,
      const std::size_t size,
      const int level,
      std::vector<unsigned char>& out
    )
    {
      out.clear();
      z_stream stream;
      std::memset(&stream, 0, sizeof(stream));
      if (
        deflateInit2_(&stream, level, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY, ZLIB_VERSION, sizeof(z_stream)) !=
        Z_OK
      ) {
        return false;
      }

      stream.next_in = static_cast<Bytef*>(const_cast<void*>(data));
      stream.avail_in = static_cast<uInt>(size);
      unsigned char chunk[64 * 1024];
      int status = Z_OK;
      while (status == Z_OK) {
        stream.next_out = chunk;
        stream.avail_out = sizeof(chunk);
        status = deflate(&stream, Z_FINISH);
        out.insert(out.end(), chunk, chunk + (sizeof(chunk) - stream.avail_out));
      }
      (void)deflateEnd(&stream);
      return status == Z_STREAM_END;
    }

    [[nodiscard]] std::uint32_t Crc32(
      const void* const data,
      const std::size_t size
    )
    {
      return static_cast<std::uint32_t>(crc32(0uL, static_cast<const Bytef*>(data), static_cast<uInt>(size)));
    }

    /**
     * A zip entry compressed before it is written, so a dump knows its size first; `mOk` false skips it.
     */
    struct SPackedEntry
    {
      std::string mName;
      std::vector<unsigned char> mDeflated;
      std::uint32_t mCrc = 0;
      std::uint32_t mRawSize = 0;
      bool mOk = false;
    };

    [[nodiscard]] SPackedEntry PackEntry(
      std::string name,
      const std::string& text
    )
    {
      SPackedEntry entry;
      entry.mName = std::move(name);
      entry.mOk = DeflateRaw(text.data(), text.size(), Z_DEFAULT_COMPRESSION, entry.mDeflated);
      entry.mCrc = Crc32(text.data(), text.size());
      entry.mRawSize = static_cast<std::uint32_t>(text.size());
      return entry;
    }

    /**
     * Bytes one entry takes in a zip: its data, its local header and its central directory record.
     */
    [[nodiscard]] constexpr std::size_t ZipEntryBytes(
      const std::size_t nameSize,
      const std::size_t dataSize
    ) noexcept
    {
      return 30u + 46u + 2u * nameSize + dataSize;
    }

    /**
     * A ring beat's raw deflate stream back to its text.
     */
    [[nodiscard]] bool InflateRaw(
      const std::vector<unsigned char>& deflated,
      const std::uint32_t rawSize,
      std::string& out
    )
    {
      out.assign(rawSize, '\0');
      if (rawSize == 0u) {
        return true;
      }
      z_stream stream;
      std::memset(&stream, 0, sizeof(stream));
      if (inflateInit2_(&stream, -MAX_WBITS, ZLIB_VERSION, sizeof(z_stream)) != Z_OK) {
        return false;
      }
      stream.next_in = const_cast<Bytef*>(deflated.data());
      stream.avail_in = static_cast<uInt>(deflated.size());
      stream.next_out = reinterpret_cast<Bytef*>(out.data());
      stream.avail_out = static_cast<uInt>(rawSize);
      const int status = inflate(&stream, Z_FINISH);
      const bool whole = status == Z_STREAM_END && stream.total_out == rawSize;
      (void)inflateEnd(&stream);
      return whole;
    }

    /**
     * A .tar.gz written front to back: ustar entries through one gzip stream (the dump upload).
     */
    class CTarGzOut
    {
    public:
      explicit CTarGzOut(
        std::FILE* const file
      )
        : mFile(file)
        , mTime(static_cast<std::uint64_t>(std::time(nullptr)))
      {
        std::memset(&mStream, 0, sizeof(mStream));
        mOk = deflateInit2_(
                &mStream,
                Z_DEFAULT_COMPRESSION,
                Z_DEFLATED,
                MAX_WBITS + 16,
                8,
                Z_DEFAULT_STRATEGY,
                ZLIB_VERSION,
                sizeof(z_stream)
              ) == Z_OK;
        mInit = mOk;
      }

      ~CTarGzOut()
      {
        if (mInit) {
          (void)deflateEnd(&mStream);
        }
      }

      CTarGzOut(const CTarGzOut&) = delete;
      CTarGzOut& operator=(const CTarGzOut&) = delete;

      void Add(
        const std::string& name,
        const std::string& data
      )
      {
        char header[512] = {};
        std::memcpy(header, name.data(), std::min<std::size_t>(name.size(), 99u));
        std::memcpy(header + 100, "0000644", 7u);
        std::memcpy(header + 108, "0000000", 7u);
        std::memcpy(header + 116, "0000000", 7u);
        std::snprintf(header + 124, 12u, "%011llo", static_cast<unsigned long long>(data.size()));
        std::snprintf(header + 136, 12u, "%011llo", static_cast<unsigned long long>(mTime));
        std::memset(header + 148, ' ', 8u); // the checksum counts its own field as spaces
        header[156] = '0';
        std::memcpy(header + 257, "ustar", 6u);
        std::memcpy(header + 263, "00", 2u);
        unsigned checksum = 0;
        for (const char c : header) {
          checksum += static_cast<unsigned char>(c);
        }
        std::snprintf(header + 148, 8u, "%06o", checksum);
        header[155] = ' ';
        Write(header, sizeof(header));
        Write(data.data(), data.size());
        static const char kZeros[512] = {};
        Write(kZeros, (512u - data.size() % 512u) % 512u);
      }

      /**
       * Two empty blocks end the archive; false when compression or a write failed.
       */
      [[nodiscard]] bool Finish()
      {
        static const char kZeros[1024] = {};
        Write(kZeros, sizeof(kZeros));
        Write(nullptr, 0u, Z_FINISH);
        return mOk;
      }

    private:
      void Write(
        const void* const data,
        const std::size_t size,
        const int flush = Z_NO_FLUSH
      )
      {
        if (!mOk) {
          return;
        }
        mStream.next_in = static_cast<Bytef*>(const_cast<void*>(data));
        mStream.avail_in = static_cast<uInt>(size);
        unsigned char chunk[64 * 1024];
        do {
          mStream.next_out = chunk;
          mStream.avail_out = sizeof(chunk);
          const int status = deflate(&mStream, flush);
          if (status == Z_STREAM_ERROR) {
            mOk = false;
            return;
          }
          const std::size_t produced = sizeof(chunk) - mStream.avail_out;
          if (produced != 0u && std::fwrite(chunk, 1u, produced, mFile) != produced) {
            mOk = false;
            return;
          }
        } while (mStream.avail_out == 0u || (flush == Z_FINISH && mStream.avail_in != 0u));
      }

      std::FILE* mFile;
      std::uint64_t mTime;
      z_stream mStream;
      bool mInit = false;
      bool mOk = false;
    };

    /**
     * A zip archive written front to back; the last entry can be rewritten in place later.
     */
    class CZipOut
    {
    public:
      struct SEntry
      {
        std::string mName;
        std::uint32_t mCrc = 0;
        std::uint32_t mCompressedSize = 0;
        std::uint32_t mRawSize = 0;
        std::uint32_t mOffset = 0;
      };

      explicit CZipOut(
        std::FILE* const file
      )
        : mFile(file)
      {
        const std::tm local = platform::LocalTime(std::time(nullptr)).value_or(std::tm{});
        mDosTime = static_cast<std::uint16_t>((local.tm_hour << 11) | (local.tm_min << 5) | (local.tm_sec / 2));
        mDosDate = static_cast<std::uint16_t>(((local.tm_year - 80) << 9) | ((local.tm_mon + 1) << 5) | local.tm_mday);
      }

      /**
       * One entry whose data is already a raw deflate stream.
       */
      void AddDeflated(
        const std::string& name,
        const std::vector<unsigned char>& deflated,
        const std::uint32_t crc,
        const std::uint32_t rawSize
      )
      {
        SEntry entry;
        entry.mName = name;
        entry.mCrc = crc;
        entry.mCompressedSize = static_cast<std::uint32_t>(deflated.size());
        entry.mRawSize = rawSize;
        entry.mOffset = static_cast<std::uint32_t>(std::ftell(mFile));

        Put32(0x04034B50u);
        Put16(20u);
        Put16(0u);
        Put16(8u);
        Put16(mDosTime);
        Put16(mDosDate);
        Put32(entry.mCrc);
        Put32(entry.mCompressedSize);
        Put32(entry.mRawSize);
        Put16(static_cast<std::uint16_t>(name.size()));
        Put16(0u);
        (void)std::fwrite(name.data(), 1u, name.size(), mFile);
        if (!deflated.empty()) {
          (void)std::fwrite(deflated.data(), 1u, deflated.size(), mFile);
        }
        mEntries.push_back(std::move(entry));
      }

      void AddPacked(
        const SPackedEntry& entry
      )
      {
        if (entry.mOk) {
          AddDeflated(entry.mName, entry.mDeflated, entry.mCrc, entry.mRawSize);
        }
      }

      void AddText(
        const std::string& name,
        const std::string& text
      )
      {
        std::vector<unsigned char> deflated;
        if (DeflateRaw(text.data(), text.size(), Z_DEFAULT_COMPRESSION, deflated)) {
          AddDeflated(name, deflated, Crc32(text.data(), text.size()), static_cast<std::uint32_t>(text.size()));
        }
      }

      /**
       * Writes the central directory; returns the archive's size.
       */
      std::uint32_t Finish()
      {
        const auto directoryOffset = static_cast<std::uint32_t>(std::ftell(mFile));
        for (const SEntry& entry : mEntries) {
          Put32(0x02014B50u);
          Put16(20u);
          Put16(20u);
          Put16(0u);
          Put16(8u);
          Put16(mDosTime);
          Put16(mDosDate);
          Put32(entry.mCrc);
          Put32(entry.mCompressedSize);
          Put32(entry.mRawSize);
          Put16(static_cast<std::uint16_t>(entry.mName.size()));
          Put16(0u);
          Put16(0u);
          Put16(0u);
          Put16(0u);
          Put32(0u);
          Put32(entry.mOffset);
          (void)std::fwrite(entry.mName.data(), 1u, entry.mName.size(), mFile);
        }
        const auto directorySize = static_cast<std::uint32_t>(std::ftell(mFile)) - directoryOffset;
        Put32(0x06054B50u);
        Put16(0u);
        Put16(0u);
        Put16(static_cast<std::uint16_t>(mEntries.size()));
        Put16(static_cast<std::uint16_t>(mEntries.size()));
        Put32(directorySize);
        Put32(directoryOffset);
        Put16(0u);
        return static_cast<std::uint32_t>(std::ftell(mFile));
      }

      /**
       * Drops the last entry and moves the file position back to where it began.
       */
      void RewindLast()
      {
        if (!mEntries.empty()) {
          (void)std::fseek(mFile, static_cast<long>(mEntries.back().mOffset), SEEK_SET);
          mEntries.pop_back();
        }
      }

      void SetFile(
        std::FILE* const file
      ) noexcept
      {
        mFile = file;
      }

    private:
      void Put16(
        const std::uint32_t value
      )
      {
        const unsigned char bytes[2] = {static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8)};
        (void)std::fwrite(bytes, 1u, sizeof(bytes), mFile);
      }

      void Put32(
        const std::uint32_t value
      )
      {
        const unsigned char bytes[4] = {
          static_cast<unsigned char>(value),
          static_cast<unsigned char>(value >> 8),
          static_cast<unsigned char>(value >> 16),
          static_cast<unsigned char>(value >> 24)
        };
        (void)std::fwrite(bytes, 1u, sizeof(bytes), mFile);
      }

      std::FILE* mFile;
      std::vector<SEntry> mEntries;
      std::uint16_t mDosTime = 0;
      std::uint16_t mDosDate = 0;
    };

    struct TextFile
    {
      const char* name;
      std::string SDesyncDumpTexts::* text;
    };

    /**
     * The files in their order: these, the beats with beats.csv, the rest, notes.txt.
     */
    constexpr TextFile kBeforeBeats[] = {
      {"header.json", &SDesyncDumpTexts::mHeader},
      {"hashes.csv", &SDesyncDumpTexts::mHashes}
    };
    constexpr TextFile kAfterBeats[] = {
      {"state.txt", &SDesyncDumpTexts::mState},
      {"log.txt", &SDesyncDumpTexts::mLog},
      {"environment.txt", &SDesyncDumpTexts::mEnvironment},
      {"modules.txt", &SDesyncDumpTexts::mModules}
    };
    constexpr const char* kBeats = "beats.csv";
    constexpr const char* kNotes = "notes.txt";

    [[nodiscard]] std::string BeatFile(
      const SDesyncDumpBeat& beat
    )
    {
      return std::format("beats/beat{:05}.log", beat.mBeat);
    }

    [[nodiscard]] std::string BeatTable(
      const std::span<const SDesyncDumpBeat* const> beats
    )
    {
      std::string table = "beat,raw_bytes,stored_bytes,x87_control,mxcsr,sim_workers,commands,fpcr\n";
      for (const SDesyncDumpBeat* const beat : beats) {
        table += std::format(
          "{},{},{},0x{:04x},0x{:08x},{},{},0x{:08x}\n",
          beat->mBeat,
          beat->mRawSize,
          beat->mDeflated.size(),
          beat->mFpu.mX87ControlWord,
          beat->mFpu.mMxcsr,
          beat->mWorkers,
          beat->mCommands,
          beat->mFpu.mFpcr
        );
      }
      return table;
    }

    [[nodiscard]] const char* TrueOrFalse(
      const bool value
    ) noexcept
    {
      return value ? "true" : "false";
    }
  } // namespace

  std::string DESYNC_DumpHeader(
    const SDesyncDumpFacts& facts
  )
  {
    const auto text = [](const std::string& value) {
      return TELEMETRY_JsonString(value);
    };
    std::string header = "{\n  \"format\": 1,\n";
    header += std::format(
      "  \"build\": {{\"label\": {}, \"identity\": {}, \"commit\": {}, \"arch\": {}, \"dirty\": {}}},\n",
      text(facts.mBuildLabel),
      text(facts.mBuildIdentity),
      text(facts.mBuildCommit),
      text(facts.mBuildArch),
      TrueOrFalse(facts.mBuildDirty)
    );
    header += std::format(
      "  \"game\": {{\"faf_game_version\": {}, \"sim_fixes\": {}, \"map\": {}, \"game_mods_md5\": \"{}\", "
      "\"replay\": {}, \"faf_game_id\": {}}},\n",
      facts.mFafGameVersion,
      facts.mSimFixes,
      text(facts.mMap),
      facts.mGameModsMd5,
      TrueOrFalse(facts.mReplay),
      text(facts.mFafGameId)
    );
    header += "  \"command_sources\": [";
    for (std::size_t i = 0; i < facts.mCommandSources.size(); ++i) {
      header += std::format("{}{{\"index\": {}, \"name\": {}}}", i == 0 ? "" : ", ", i, text(facts.mCommandSources[i]));
    }
    header += "],\n  \"armies\": [";
    for (std::size_t i = 0; i < facts.mArmies.size(); ++i) {
      const SDesyncDumpArmy& army = facts.mArmies[i];
      header += std::format(
        "{}{{\"index\": {}, \"player\": {}, \"army\": {}}}",
        i == 0 ? "" : ", ",
        army.mIndex,
        text(army.mPlayer),
        text(army.mArmy)
      );
    }
    header += std::format("],\n  \"local_army\": {},\n", facts.mLocalArmy);

    const bool seen = !facts.mRecords.empty();
    const int first = seen ? facts.mRecords.front().mBeat : -1;
    const int detected = seen ? facts.mRecords.front().mDetectedAtBeat : -1;
    header += std::format(
      "  \"desync\": {{\"first_mismatched_beat\": {}, \"last_agreed_beat\": {}, \"detected_at_beat\": {}, "
      "\"delay_beats\": {}, \"dump_beat\": {}, \"forced_dump_beat\": {}, \"records\": [",
      first,
      facts.mLastAgreedBeat,
      detected,
      first >= 0 ? detected - first : -1,
      facts.mDumpBeat,
      facts.mForcedDumpBeat
    );
    for (std::size_t i = 0; i < facts.mRecords.size(); ++i) {
      const SDesyncDumpRecord& record = facts.mRecords[i];
      header += std::format(
        "{}{{\"beat\": {}, \"source\": {}, \"detected_at_beat\": {}, \"ours\": {}, \"reported\": {}}}",
        i == 0 ? "" : ", ",
        record.mBeat,
        record.mSource,
        record.mDetectedAtBeat,
        text(record.mOurs),
        text(record.mReported)
      );
    }
    header += "]},\n";

    // The x87 control word reads 0 on x64 builds, which do no x87 arithmetic, and the x87 word and
    // MXCSR read 0 on ARM64, whose control register is FPCR (SFpuControlState).
    header += std::format(
      "  \"settings\": {{\"sim_ChecksumPeriod\": {}, \"sim_workers_in_use\": {}, "
      "\"x87_control\": \"0x{:04x}\", \"mxcsr\": \"0x{:08x}\", \"x87_control_at_start\": \"0x{:04x}\", "
      "\"mxcsr_at_start\": \"0x{:08x}\", \"fpcr\": \"0x{:08x}\", \"fpcr_at_start\": \"0x{:08x}\", "
      "\"switches\": {}}},\n",
      facts.mChecksumPeriod,
      facts.mSimWorkers,
      facts.mFpu.mX87ControlWord,
      facts.mFpu.mMxcsr,
      facts.mFpuAtStart.mX87ControlWord,
      facts.mFpuAtStart.mMxcsr,
      facts.mFpu.mFpcr,
      facts.mFpuAtStart.mFpcr,
      text(facts.mSwitches)
    );
    header += "  \"replay\": " + text(facts.mReplayPath) + "\n}\n";
    return header;
  }

  std::string DESYNC_DumpHashes(
    const std::span<const SDesyncDumpHash> hashes
  )
  {
    std::string table = "beat,source,name,reported,ours,match\n";
    for (const SDesyncDumpHash& row : hashes) {
      std::string name = row.mName;
      std::replace(name.begin(), name.end(), ',', ' ');
      table += std::format(
        "{},{},{},{},{},{}\n",
        row.mBeat,
        row.mSource,
        name,
        row.mReported,
        row.mOurs,
        row.mReported == row.mOurs ? 1 : 0
      );
    }
    return table;
  }

  bool DESYNC_PackBeat(
    const std::string& text,
    SDesyncDumpBeat& beat
  )
  {
    beat.mRawSize = static_cast<std::uint32_t>(text.size());
    beat.mCrc = Crc32(text.data(), text.size());
    return DeflateRaw(text.data(), text.size(), 1, beat.mDeflated);
  }

  std::size_t DESYNC_DumpBeatBytes(
    const SDesyncDumpBeat& beat
  )
  {
    return ZipEntryBytes(BeatFile(beat).size(), beat.mDeflated.size());
  }

  struct CDesyncDumpZip::Impl
  {
    std::vector<SPackedEntry> mBefore;
    std::vector<SPackedEntry> mAfter;
    std::unique_ptr<CZipOut> mZip;
  };

  CDesyncDumpZip::CDesyncDumpZip(
    const SDesyncDumpTexts& texts
  )
    : mImpl(std::make_unique<Impl>())
  {
    for (const TextFile& file : kBeforeBeats) {
      mImpl->mBefore.push_back(PackEntry(file.name, texts.*file.text));
    }
    for (const TextFile& file : kAfterBeats) {
      mImpl->mAfter.push_back(PackEntry(file.name, texts.*file.text));
    }
  }

  CDesyncDumpZip::~CDesyncDumpZip() = default;

  std::size_t CDesyncDumpZip::TextBytes() const
  {
    std::size_t bytes = 0;
    for (const auto* const entries : {&mImpl->mBefore, &mImpl->mAfter}) {
      for (const SPackedEntry& entry : *entries) {
        bytes += ZipEntryBytes(entry.mName.size(), entry.mDeflated.size());
      }
    }
    return bytes;
  }

  std::uint32_t CDesyncDumpZip::Write(
    std::FILE* const file,
    const std::span<const SDesyncDumpBeat* const> beats,
    const std::string& notes
  )
  {
    mImpl->mZip = std::make_unique<CZipOut>(file);
    CZipOut& zip = *mImpl->mZip;
    for (const SPackedEntry& entry : std::exchange(mImpl->mBefore, {})) {
      zip.AddPacked(entry);
    }
    for (const SDesyncDumpBeat* const beat : beats) {
      zip.AddDeflated(BeatFile(*beat), beat->mDeflated, beat->mCrc, beat->mRawSize);
    }
    zip.AddText(kBeats, BeatTable(beats));
    for (const SPackedEntry& entry : std::exchange(mImpl->mAfter, {})) {
      zip.AddPacked(entry);
    }
    zip.AddText(kNotes, notes);
    const std::uint32_t size = zip.Finish();
    zip.SetFile(nullptr);
    return size;
  }

  std::uint32_t CDesyncDumpZip::RewriteNotes(
    std::FILE* const file,
    const std::string& notes
  )
  {
    CZipOut& zip = *mImpl->mZip;
    zip.SetFile(file);
    zip.RewindLast();
    zip.AddText(kNotes, notes);
    const std::uint32_t size = zip.Finish();
    zip.SetFile(nullptr);
    return size;
  }

  bool DESYNC_WriteDumpUpload(
    std::FILE* const file,
    const SDesyncDumpTexts& texts,
    const std::span<const SDesyncDumpBeat* const> beats,
    const std::string& notes
  )
  {
    CTarGzOut tar(file);
    for (const TextFile& text : kBeforeBeats) {
      tar.Add(text.name, texts.*text.text);
    }
    std::string log;
    for (const SDesyncDumpBeat* const beat : beats) {
      if (InflateRaw(beat->mDeflated, beat->mRawSize, log)) {
        tar.Add(BeatFile(*beat), log);
      }
    }
    tar.Add(kBeats, BeatTable(beats));
    for (const TextFile& text : kAfterBeats) {
      tar.Add(text.name, texts.*text.text);
    }
    tar.Add(kNotes, notes);
    return tar.Finish();
  }
} // namespace moho
