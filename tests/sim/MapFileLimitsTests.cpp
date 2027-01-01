// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A map file whose sizes say more than the file holds is refused before memory is taken for them (MapFileLimits.h).

#include "../core/CommitLimit.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <vector>

#include "moho/sim/CBackgroundTaskControl.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/MapFileLimits.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/core/utils/Global.h"

namespace
{
  using PrematureEOF = scfa::BinaryReader::PrematureEOF;

  /**
   * The numbers given, then `more` zero bytes, as a stream.
   */
  std::unique_ptr<scfa::MemBufferStream> File(
    const std::vector<std::uint32_t>& numbers,
    const std::size_t more = 0
  )
  {
    std::vector<char> bytes(numbers.size() * sizeof(std::uint32_t) + more, 0);
    if (!numbers.empty()) {
      std::memcpy(bytes.data(), numbers.data(), numbers.size() * sizeof(std::uint32_t));
    }
    return std::make_unique<scfa::MemBufferStream>(scfa::CopyMemBuffer(bytes.data(), bytes.size()));
  }
} // namespace

TEST(
  MapFileLimits,
  SizesAreHeldAgainstTheFile
)
{
  const auto fits = [](const std::uint32_t width, const std::uint32_t height, const std::size_t bytes) {
    const auto stream = File({}, bytes);
    const scfa::BinaryReader reader(stream.get());
    try {
      moho::MAP_RequireSize(reader, width, height);
    } catch (const PrematureEOF&) {
      return false;
    }
    return moho::MAP_BytesLeft(reader) == bytes; // the reader is where it was
  };
  EXPECT_TRUE(fits(256, 256, 2u * 257u * 257u));
  EXPECT_FALSE(fits(256, 256, 2u * 257u * 257u - 1u));
  EXPECT_TRUE(fits(4096, 4096, 2u * 4097u * 4097u));
  EXPECT_FALSE(fits(4096, 4096, 100));
  EXPECT_FALSE(fits(0, 256, 1000));
  EXPECT_FALSE(fits(256, 0, 1000));
  // Products of these wrap in 32 bits, some to a small number.
  for (const std::uint32_t side : {0xFFFFFFFFu, 0x80000000u, 65535u, 65536u, moho::kMaxMapSide + 1u}) {
    EXPECT_FALSE(fits(side, side, 1000)) << side;
    EXPECT_FALSE(fits(side, 1, 1000)) << side;
  }
}

TEST(
  MapFileLimits,
  ASkyHasAsManyPartsAsItsIndicesReach
)
{
  EXPECT_TRUE(moho::MAP_IsSkyMesh(16, 6));
  EXPECT_TRUE(moho::MAP_IsSkyMesh(254, 257));
  EXPECT_FALSE(moho::MAP_IsSkyMesh(255, 256));
  EXPECT_FALSE(moho::MAP_IsSkyMesh(0, 6));
  EXPECT_FALSE(moho::MAP_IsSkyMesh(16, 0));
  EXPECT_FALSE(moho::MAP_IsSkyMesh(-1, -1));
  EXPECT_FALSE(moho::MAP_IsSkyMesh(0x7FFFFFFF, 0x7FFFFFFF));
}

TEST(
  MapFileLimits,
  ATinyTerrainFileTakesNoMemory
)
{
  for (const std::uint32_t side : {30000u, 65535u, 16384u, 0x7FFFFFFFu}) {
    // Version, width, height, height scale.
    const auto stream = File({0x38u, side, side, 0x3C000000u}, 64);
    scfa::BinaryReader reader(stream.get());
    const std::unique_ptr<moho::IWldTerrainRes> terrain(moho::WLD_CreateHeadlessTerrainRes());
    moho::CBackgroundTaskControl control{};
    EXPECT_THROW((void)terrain->Load(reader, nullptr, control), PrematureEOF) << side;
  }
}

TEST(
  MapFileLimits,
  APropCountIsHeldAgainstTheFile
)
{
  for (const std::uint32_t count : {0xFFFFFFFFu, 0x10000000u, 2000000u}) {
    const auto stream = File({count}, 200);
    scfa::BinaryReader reader(stream.get());
    const std::unique_ptr<moho::CWldProps> props(moho::WLD_CreateProps());
    moho::CBackgroundTaskControl control{};
    EXPECT_THROW((void)props->Load(reader, control), PrematureEOF) << count;
    EXPECT_TRUE(props->mEntries.empty());
  }
}

namespace
{
  /**
   * Runs `load` with memory for small requests only, as the loading thread does: it calls a map damaged when its load
   * throws.
   */
  template <class Load>
  void LoadWithoutMemory(
    const Load& load
  )
  {
    (void)scfa::SetDieHandler([](const char* const reason) {
      std::fprintf(stderr, "ended: %s\n", reason);
      std::fflush(stderr);
      std::_Exit(9);
    });
    scfa::RefusalsEndTheProgram();
    const NoMemoryLeft none(scfa::RefusalRule::kLarge);
    try {
      load();
    } catch (const std::exception&) {}
    std::_Exit(none.Holds() ? 0 : 3);
  }
} // namespace

/**
 * The map is the simulation's: when the memory for it is refused, that is no damaged file, however much it was.
 */
TEST(
  MapFileLimitsDeathTest,
  AMapWithoutMemoryIsNoDamagedFile
)
{
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || SCFA_PLATFORM_MACOS
  GTEST_SKIP() << "cannot work here: a sanitizer needs memory of its own for each block, and macOS keeps to no limit";
#else
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(
    {
      const auto stream = File({0x38u, 1024u, 1024u, 0x3C000000u}, 2u * 1025u * 1025u);
      scfa::BinaryReader reader(stream.get());
      const std::unique_ptr<moho::IWldTerrainRes> terrain(moho::WLD_CreateHeadlessTerrainRes());
      moho::CBackgroundTaskControl control{};
      LoadWithoutMemory([&] {
        (void)terrain->Load(reader, nullptr, control);
      });
    },
    ::testing::ExitedWithCode(9),
    "ended: The system gave no memory: 1048576 bytes were asked for"
  );
  EXPECT_EXIT(
    {
      constexpr std::uint32_t kProps = 60'000u;
      const auto stream = File({kProps}, kProps * (1u + 15u * sizeof(float)));
      scfa::BinaryReader reader(stream.get());
      moho::CWldProps* const props = moho::WLD_CreateProps();
      moho::CBackgroundTaskControl control{};
      LoadWithoutMemory([&] {
        (void)props->Load(reader, control);
      });
    },
    ::testing::ExitedWithCode(9),
    "ended: The system gave no memory: .* bytes were asked for"
  );
#endif
}
