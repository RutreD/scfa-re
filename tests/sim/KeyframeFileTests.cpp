// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A packed keyframe (headless/KeyframeFile.h) is there only when it is whole: not after a write that failed, not over
// a limit, not when nobody committed it. One that is cut or changed later fails when it is unpacked. Each test writes
// some kilobytes into the folder for temporary files and deletes them.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <zstd.h>

#include "headless/KeyframeFile.h"
#include "moho/sim/SimKeyframe.h"
#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_WINDOWS
#include <Windows.h>
#else
#include <csignal>
#include <sys/resource.h>
#endif

namespace
{
  namespace fs = std::filesystem;
  using scfa::headless::CKeyframeFile;
  using scfa::headless::SKeyframeLimits;

  /**
   * Bytes that do not get smaller when they are packed, the same in each run.
   */
  std::string Noise(
    const std::size_t size
  )
  {
    std::string bytes(size, '\0');
    std::uint64_t state = 0x9E3779B97F4A7C15u;
    for (char& byte : bytes) {
      state ^= state << 13;
      state ^= state >> 7;
      state ^= state << 17;
      byte = static_cast<char>(state >> 32);
    }
    return bytes;
  }

  std::string Read(
    const fs::path& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
  }

  /**
   * What is in the packed bytes, or what is wrong with them after "error: ".
   */
  std::string Unpacked(
    const std::string& packed
  )
  {
    std::string raw(1'000'000, '\0');
    const std::size_t size = ZSTD_decompress(raw.data(), raw.size(), packed.data(), packed.size());
    if (ZSTD_isError(size)) {
      return std::string("error: ") + ZSTD_getErrorName(size);
    }
    raw.resize(size);
    return raw;
  }

#if !SCFA_PLATFORM_WINDOWS
  /**
   * While it lives, the system stops each file of this program at `bytes`. Windows has nothing like it.
   */
  class CFileLimit
  {
  public:
    explicit CFileLimit(
      const rlim_t bytes
    )
      : mHandler(std::signal(SIGXFSZ, SIG_IGN))
    {
      EXPECT_EQ(getrlimit(RLIMIT_FSIZE, &mBefore), 0);
      const rlimit limit{.rlim_cur = bytes, .rlim_max = mBefore.rlim_max};
      EXPECT_EQ(setrlimit(RLIMIT_FSIZE, &limit), 0);
    }
    CFileLimit(const CFileLimit&) = delete;
    CFileLimit& operator=(const CFileLimit&) = delete;
    ~CFileLimit()
    {
      setrlimit(RLIMIT_FSIZE, &mBefore);
      std::signal(SIGXFSZ, mHandler);
    }

  private:
    void (*mHandler)(int);
    rlimit mBefore{};
  };
#endif

  class KeyframeFile : public testing::Test
  {
  protected:
    void SetUp() override
    {
      const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
      mFolder = fs::temp_directory_path() / ("scfa-keyframe-" + std::to_string(now));
      ASSERT_TRUE(fs::create_directory(mFolder));
      mPath = mFolder / "one.zst";
    }
    void TearDown() override
    {
      std::error_code ignored;
      fs::remove_all(mFolder, ignored);
    }

    /**
     * Whether the folder has neither the file nor a part of it.
     */
    [[nodiscard]] bool NothingIsThere() const
    {
      return fs::is_empty(mFolder);
    }

    /**
     * Saves `bytes` in pieces, as an archive does, and does not look at what a write says.
     */
    [[nodiscard]] bool Save(
      const std::string& bytes,
      const SKeyframeLimits& limits,
      std::string* const error = nullptr
    ) const
    {
      CKeyframeFile file(mPath, limits);
      for (std::size_t at = 0; at < bytes.size(); at += 1000) {
        (void)file.Write(bytes.data() + at, std::min<std::size_t>(1000, bytes.size() - at));
      }
      const bool saved = file.Commit(mPath);
      if (error != nullptr) {
        *error = file.Error();
      }
      EXPECT_EQ(saved, file.Error().empty());
      return saved;
    }

    fs::path mFolder;
    fs::path mPath;
  };

  TEST_F(
    KeyframeFile,
    IsThereOnceItIsWhole
  )
  {
    const std::string bytes = Noise(5000) + std::string(5000, 'x');
    CKeyframeFile file(mPath);
    ASSERT_TRUE(file.Write(bytes.data(), bytes.size()));
    EXPECT_FALSE(fs::exists(mPath));
    ASSERT_TRUE(file.Commit(mPath));
    EXPECT_EQ(file.RawBytes(), bytes.size());
    EXPECT_EQ(file.PackedBytes(), fs::file_size(mPath));
    EXPECT_EQ(Unpacked(Read(mPath)), bytes);
    fs::remove(mPath);
    EXPECT_TRUE(NothingIsThere());
  }

  /**
   * The viewer's hidden copy packs beside its sim. More bytes than the thread may be behind with, so that the writer
   * has to wait for it too.
   */
  TEST_F(
    KeyframeFile,
    PacksTheSameOnAThreadOfItsOwn
  )
  {
    const std::string noise = Noise(1'000'000);
    CKeyframeFile file(mPath, {}, 1);
    ASSERT_TRUE(file.Error().empty()) << file.Error();
    constexpr int kTimes = 80;
    for (int i = 0; i < kTimes; ++i) {
      ASSERT_TRUE(file.Write(noise.data(), noise.size()));
    }
    EXPECT_FALSE(fs::exists(mPath));
    ASSERT_TRUE(file.Commit(mPath));
    EXPECT_EQ(file.RawBytes(), kTimes * noise.size());
    EXPECT_EQ(file.PackedBytes(), fs::file_size(mPath));

    const std::string packed = Read(mPath);
    std::string raw(kTimes * noise.size() + 1, '\0');
    ASSERT_EQ(ZSTD_decompress(raw.data(), raw.size(), packed.data(), packed.size()), kTimes * noise.size());
    for (int i = 0; i < kTimes; ++i) {
      ASSERT_EQ(raw.compare(i * noise.size(), noise.size(), noise), 0) << i;
    }
  }

  TEST_F(
    KeyframeFile,
    IsNotThereWhenItsThreadGoesOverTheLimit
  )
  {
    const std::string bytes = Noise(100'000);
    CKeyframeFile file(mPath, {.packed = 50'000}, 1);
    (void)file.Write(bytes.data(), bytes.size());
    EXPECT_FALSE(file.Commit(mPath));
    EXPECT_EQ(file.Error(), "packed it is larger than 50000 bytes");
    EXPECT_TRUE(NothingIsThere());
  }

  /**
   * A header as a long game has it: what it holds of the sim's memory is most of its size.
   */
  moho::SSimKeyframeHeader Header()
  {
    moho::SSimKeyframeHeader header{};
    header.beat = 991;
    header.tick = 990;
    header.gameOver = true;
    header.timeouts = {3, -1};
    header.flattens = {{1, 2, 3, 4, 5.5f}};
    header.luaBlocks = 1ull << 40;
    header.luaThreshold = 1ull << 41;
    const std::string noise = Noise(300'000);
    header.laneNumbers.resize(noise.size() / sizeof(std::uint64_t));
    std::memcpy(header.laneNumbers.data(), noise.data(), noise.size());
    header.heldNumbers = {0x1000};
    header.heldSizes = {64};
    return header;
  }

  /**
   * SimKeyframeHeader.cpp's. A change of what follows the header takes the next one.
   */
  constexpr std::uint32_t kVersion = 10;
  /**
   * Without what the archive now has for SimBlockLane's list.
   */
  constexpr std::uint32_t kVersionWithoutLaneState = 9;
  /**
   * It also has the bytes of the blocks behind the numbers.
   */
  constexpr std::uint32_t kVersionWithBlocks = 8;

  /**
   * Its bytes in the order that saved games have, spelled out here, so that no change of the writer goes unseen.
   */
  std::string Bytes(
    const moho::SSimKeyframeHeader& header,
    const std::uint32_t version = kVersion
  )
  {
    std::string bytes;
    const auto add = [&bytes](const auto&... values) {
      (bytes.append(reinterpret_cast<const char*>(&values), sizeof(values)), ...);
    };
    const auto list = [&](const auto& values) {
      add(static_cast<std::uint32_t>(values.size()));
      bytes.append(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(values[0]));
    };
    add(std::uint32_t{0x4B465246}, version, header.beat, header.tick, header.pausedBy, header.commandSource);
    add(header.singleStep, header.gameEnded, header.gameOver, header.context, header.hashes);
    list(header.timeouts);
    list(header.flattens);
    add(header.luaBlocks, header.luaThreshold);
    const auto blockBytes = [&] {
      if (version == kVersionWithBlocks) {
        list(std::vector<std::uint8_t>{5, 6, 7});
      }
    };
    list(header.laneNumbers);
    blockBytes();
    list(header.heldNumbers);
    list(header.heldSizes);
    blockBytes();
    return bytes;
  }

  /**
   * `test replays` keeps a point only when nothing else stands beside it, and the header's bytes count like all others.
   * It once went through a file of its own, which no limit saw.
   */
  TEST_F(
    KeyframeFile,
    TakesTheHeaderWithoutAFileBesideIt
  )
  {
    const moho::SSimKeyframeHeader header = Header();
    CKeyframeFile file(mPath);
    ASSERT_TRUE(moho::SIM_WriteKeyframeHeader(file, header));
    EXPECT_EQ(std::distance(fs::directory_iterator(mFolder), fs::directory_iterator()), 1);
    EXPECT_GT(file.RawBytes(), header.laneNumbers.size() * sizeof(std::uint64_t));
    ASSERT_TRUE(file.Write("body", 4));
    ASSERT_TRUE(file.Commit(mPath));

    // The same bytes as in a file that is not packed, and what reads one of those reads them.
    const fs::path plain = mFolder / "plain";
    std::FILE* out = nullptr;
    ASSERT_EQ(fopen_s(&out, plain.string().c_str(), "w+b"), 0);
    EXPECT_TRUE(moho::SIM_WriteKeyframeHeader(out, header));
    std::rewind(out);
    moho::SSimKeyframeHeader again{};
    EXPECT_TRUE(moho::SIM_ReadKeyframeHeader(out, again));
    std::fclose(out);
    EXPECT_EQ(Read(plain), Bytes(header)) << "a game saved by an older build could not be loaded";
    EXPECT_EQ(Unpacked(Read(mPath)), Read(plain) + "body");
    EXPECT_EQ(again.tick, header.tick);
    EXPECT_TRUE(again.gameOver);
    EXPECT_EQ(again.laneNumbers, header.laneNumbers);
    EXPECT_EQ(again.heldSizes, header.heldSizes);
  }

  /**
   * What follows the header has other fields in another version, and would be read into the wrong ones.
   */
  TEST_F(
    KeyframeFile,
    OfAnotherVersionIsRefused
  )
  {
    const auto isRead = [&](const std::uint32_t version) {
      std::string changed = Bytes(Header(), version);
      std::memcpy(changed.data() + sizeof(std::uint32_t), &version, sizeof(version));
      const fs::path path = mFolder / "header";
      std::ofstream(path, std::ios::binary) << changed;
      std::FILE* file = nullptr;
      if (fopen_s(&file, path.string().c_str(), "rb") != 0) {
        ADD_FAILURE() << "cannot open " << path;
        return version != kVersion; // neither answer that is asked for
      }
      moho::SSimKeyframeHeader header{};
      const bool read = moho::SIM_ReadKeyframeHeader(file, header);
      std::fclose(file);
      return read;
    };
    EXPECT_TRUE(isRead(kVersion));
    EXPECT_TRUE(isRead(kVersionWithoutLaneState)) << "a game saved by an older build could not be loaded";
    EXPECT_TRUE(isRead(kVersionWithBlocks)) << "a game saved by an older build could not be loaded";
    EXPECT_FALSE(isRead(kVersionWithBlocks - 1)) << "a point from an older build, without what the body holds now";
    EXPECT_FALSE(isRead(kVersion + 1));
  }

  /**
   * A game saved before the list held numbers has addresses there, which serve as numbers.
   */
  TEST_F(
    KeyframeFile,
    KeepsTheListOfAnOlderVersion
  )
  {
    const moho::SSimKeyframeHeader header = Header();
    const fs::path path = mFolder / "older";
    for (const std::uint32_t version : {kVersionWithBlocks, kVersionWithoutLaneState, kVersion}) {
      std::ofstream(path, std::ios::binary | std::ios::trunc) << Bytes(header, version);
      std::FILE* file = nullptr;
      ASSERT_EQ(fopen_s(&file, path.string().c_str(), "rb"), 0);
      moho::SSimKeyframeHeader read{};
      EXPECT_TRUE(moho::SIM_ReadKeyframeHeader(file, read));
      std::fclose(file);
      EXPECT_EQ(read.laneNumbers, header.laneNumbers);
      EXPECT_EQ(read.heldNumbers, header.heldNumbers);
      EXPECT_EQ(read.heldSizes, header.heldSizes);
      EXPECT_EQ(read.hasLaneState, version == kVersion) << "how the archive behind the header is read";
    }
  }

  TEST_F(
    KeyframeFile,
    StopsAHeaderAtItsLimit
  )
  {
#if !SCFA_PLATFORM_WINDOWS
    const CFileLimit limit(100'000); // it stops a header that goes through another file, before the limits here do
#endif
    for (const SKeyframeLimits& limits : {SKeyframeLimits{.raw = 100'000}, SKeyframeLimits{.packed = 100'000}}) {
      CKeyframeFile file(mPath, limits);
      EXPECT_FALSE(moho::SIM_WriteKeyframeHeader(file, Header()));
      EXPECT_TRUE(file.Error().ends_with("larger than 100000 bytes")) << file.Error();
      EXPECT_TRUE(NothingIsThere());
      EXPECT_FALSE(file.Commit(mPath));
      EXPECT_TRUE(NothingIsThere());
    }
  }

  TEST_F(
    KeyframeFile,
    SaysThatZstdHadNoMemory
  )
  {
    CKeyframeFile file(mPath, {}, nullptr);
    EXPECT_EQ(file.Error(), "zstd has no memory to pack it");
    EXPECT_FALSE(file.Write("some bytes", 10));
    EXPECT_FALSE(file.Commit(mPath));
    EXPECT_TRUE(NothingIsThere());
  }

  TEST_F(
    KeyframeFile,
    TakesExactlyItsLimitAndNotOneByteMore
  )
  {
    const std::string bytes = Noise(9999);
    ASSERT_TRUE(Save(bytes, {}));
    const std::uint64_t packed = fs::file_size(mPath);
    fs::remove(mPath);

    ASSERT_TRUE(Save(bytes, {.raw = bytes.size(), .packed = packed}));
    fs::remove(mPath);

    std::string error;
    EXPECT_FALSE(Save(bytes, {.raw = bytes.size() - 1}, &error));
    EXPECT_EQ(error, "it is larger than 9998 bytes");
    EXPECT_TRUE(NothingIsThere());
    EXPECT_FALSE(Save(bytes, {.packed = packed - 1}, &error));
    EXPECT_EQ(error, "packed it is larger than " + std::to_string(packed - 1) + " bytes");
    EXPECT_TRUE(NothingIsThere());
  }

  TEST_F(
    KeyframeFile,
    NeverReachesTheDiskOverItsLimit
  )
  {
    constexpr std::uint64_t kLimit = 200'000;
    const std::string bytes = Noise(2 * kLimit);
    CKeyframeFile file(mPath, {.packed = kLimit});
    std::uint64_t largest = 0;
    std::size_t at = 0;
    for (; at < bytes.size() && file.Write(bytes.data() + at, 1000); at += 1000) {
      largest = std::max<std::uint64_t>(largest, fs::file_size(mPath.string() + ".part"));
    }
    EXPECT_LT(at, bytes.size());
    EXPECT_GT(largest, 0U);
    EXPECT_LE(largest, kLimit);
    EXPECT_FALSE(file.Commit(mPath));
    EXPECT_TRUE(NothingIsThere());
  }

  TEST_F(
    KeyframeFile,
    LeavesNothingWhenNobodyCommitsIt
  )
  {
    {
      CKeyframeFile file(mPath);
      ASSERT_TRUE(file.Write("some bytes", 10));
      EXPECT_FALSE(NothingIsThere());
    }
    EXPECT_TRUE(NothingIsThere());
  }

  TEST_F(
    KeyframeFile,
    IsNotThereWhenItsNameIsTaken
  )
  {
    fs::create_directories(mPath / "folder");
    std::string error;
    EXPECT_FALSE(Save("some bytes", {}, &error));
    EXPECT_TRUE(error.starts_with("cannot write ")) << error;
    EXPECT_FALSE(fs::exists(mPath.string() + ".part"));
  }

  TEST_F(
    KeyframeFile,
    ThatWasCutOrChangedIsRefused
  )
  {
    ASSERT_TRUE(Save(Noise(9000), {}));
    const std::string packed = Read(mPath);
    ASSERT_FALSE(Unpacked(packed).starts_with("error: "));
    for (const std::size_t size : {packed.size() - 1, packed.size() - 4, packed.size() / 2}) {
      EXPECT_TRUE(Unpacked(packed.substr(0, size)).starts_with("error: ")) << size;
    }
    for (const std::size_t at : {packed.size() / 3, packed.size() / 2, packed.size() - 1}) {
      std::string changed = packed;
      changed[at] = static_cast<char>(changed[at] ^ 1);
      EXPECT_TRUE(Unpacked(changed).starts_with("error: ")) << at;
    }
  }

  /**
   * The disk is full, or the system stops the file: the write that fails may be the last one, whose result an archive's
   * destructor drops.
   */
  TEST_F(
    KeyframeFile,
    IsNotThereAfterAWriteThatFailed
  )
  {
#if SCFA_PLATFORM_WINDOWS
    // No limit for a file here. The part is a pipe whose reader has gone: it opens, and the write at the end fails.
    mPath = R"(\\.\pipe\)" + mFolder.filename().string();
    const HANDLE reader =
      CreateNamedPipeA((mPath.string() + ".part").c_str(), PIPE_ACCESS_INBOUND, PIPE_TYPE_BYTE, 1, 0, 4096, 0, nullptr);
    ASSERT_NE(reader, INVALID_HANDLE_VALUE);
    CKeyframeFile file(mPath);
    ASSERT_TRUE(file.Error().empty()) << file.Error();
    ASSERT_TRUE(CloseHandle(reader));
    EXPECT_TRUE(file.Write("few", 3)); // nothing is written before the end
    const bool saved = file.Commit(mPath);
    const std::string error = file.Error();
#else
    const std::string bytes = Noise(300'000);
    std::string error;
    bool saved = true;
    {
      const CFileLimit limit(299'000);
      saved = Save(bytes, {}, &error);
    }
#endif
    EXPECT_FALSE(saved);
    EXPECT_TRUE(error.starts_with("cannot write ")) << error;
    EXPECT_TRUE(NothingIsThere());
  }
} // namespace
