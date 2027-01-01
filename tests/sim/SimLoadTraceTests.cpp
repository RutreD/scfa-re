// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The load records headless --load-trace writes (moho/sim/SimBeatTimes.h, issue #779): nothing is kept while off,
// records keep their order, the beat index counts ended beats from the start, and taking them stops the recording;
// a drain (the game's /simspeedtrace) hands them over and recording goes on.

#include <gtest/gtest.h>

#include "moho/sim/SimBeatTimes.h"

namespace
{
  moho::SSimLoadRecord Record(
    const moho::SSimLoadRecord::EKind kind,
    const std::uint32_t beat
  )
  {
    moho::SSimLoadRecord record;
    record.kind = kind;
    record.index = moho::SIM_LoadTraceBeatIndex();
    record.beat = beat;
    return record;
  }
} // namespace

TEST(
  SimLoadTrace,
  KeepsNothingWhileOff
)
{
  (void)moho::SIM_LoadTraceTake();
  EXPECT_FALSE(moho::SIM_LoadTraceOn());
  moho::SIM_LoadTraceNote(Record(moho::SSimLoadRecord::EKind::Load, 1));
  EXPECT_TRUE(moho::SIM_LoadTraceTake().empty());
}

TEST(
  SimLoadTrace,
  RecordsInOrderWithBeatIndex
)
{
  moho::SIM_LoadTraceStart();
  ASSERT_TRUE(moho::SIM_LoadTraceOn());
  EXPECT_EQ(moho::SIM_LoadTraceBeatIndex(), 0u);

  moho::SIM_LoadTraceNote(Record(moho::SSimLoadRecord::EKind::Load, 100));
  moho::SIM_LoadTraceEndBeat();
  moho::SIM_LoadTraceNote(Record(moho::SSimLoadRecord::EKind::Collection, 101));
  moho::SIM_LoadTraceEndBeat();
  moho::SSimLoadRecord dispatch = Record(moho::SSimLoadRecord::EKind::Dispatch, 101);
  dispatch.dispatchNanoseconds = 2'500'000;
  moho::SIM_LoadTraceNote(dispatch);

  const std::vector<moho::SSimLoadRecord> records = moho::SIM_LoadTraceTake();
  EXPECT_FALSE(moho::SIM_LoadTraceOn());
  ASSERT_EQ(records.size(), 3u);
  EXPECT_EQ(records[0].kind, moho::SSimLoadRecord::EKind::Load);
  EXPECT_EQ(records[0].index, 0u);
  EXPECT_EQ(records[0].beat, 100u);
  EXPECT_EQ(records[1].kind, moho::SSimLoadRecord::EKind::Collection);
  EXPECT_EQ(records[1].index, 1u);
  EXPECT_EQ(records[2].kind, moho::SSimLoadRecord::EKind::Dispatch);
  EXPECT_EQ(records[2].index, 2u);
  EXPECT_EQ(records[2].dispatchNanoseconds, 2'500'000u);
}

/**
 * Added in our engine implementation (/simspeedtrace): a drain hands over what was recorded and recording goes on.
 */
TEST(
  SimLoadTrace,
  DrainKeepsRecording
)
{
  moho::SIM_LoadTraceStart();
  moho::SIM_LoadTraceNote(Record(moho::SSimLoadRecord::EKind::Load, 7));
  moho::SSimLoadRecord take = Record(moho::SSimLoadRecord::EKind::Take, 8);
  take.atNanoseconds = moho::SIM_LoadTraceNow();
  take.simRate = 2.5f;
  moho::SIM_LoadTraceNote(take);
  const std::vector<moho::SSimLoadRecord> first = moho::SIM_LoadTraceDrain();
  ASSERT_EQ(first.size(), 2u);
  EXPECT_EQ(first[1].kind, moho::SSimLoadRecord::EKind::Take);
  EXPECT_GT(first[1].atNanoseconds, 0u);
  EXPECT_FLOAT_EQ(first[1].simRate, 2.5f);
  EXPECT_TRUE(moho::SIM_LoadTraceOn());
  EXPECT_TRUE(moho::SIM_LoadTraceDrain().empty());
  moho::SIM_LoadTraceNote(Record(moho::SSimLoadRecord::EKind::Load, 9));
  const std::vector<moho::SSimLoadRecord> rest = moho::SIM_LoadTraceTake();
  ASSERT_EQ(rest.size(), 1u);
  EXPECT_EQ(rest[0].beat, 9u);
  EXPECT_FALSE(moho::SIM_LoadTraceOn());
}

TEST(
  SimLoadTrace,
  StartClearsTheIndexAndEarlierRecords
)
{
  moho::SIM_LoadTraceStart();
  moho::SIM_LoadTraceNote(Record(moho::SSimLoadRecord::EKind::Load, 5));
  moho::SIM_LoadTraceEndBeat();
  moho::SIM_LoadTraceStart();
  EXPECT_EQ(moho::SIM_LoadTraceBeatIndex(), 0u);
  EXPECT_TRUE(moho::SIM_LoadTraceTake().empty());
}
