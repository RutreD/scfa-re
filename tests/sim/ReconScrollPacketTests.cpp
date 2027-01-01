// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Tests scroll snapshots and payload ownership across entity update fill paths.
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <print>

#include <gtest/gtest.h>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "moho/entity/SSTIEntityVariableData.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/sim/UnitUpdateFill.h"

namespace
{
  using namespace moho;

  void Check(
    bool value,
    const char* what
  )
  {
    EXPECT_TRUE(value) << what;
  }

  std::uint32_t Bits(
    float f
  )
  {
    return std::bit_cast<std::uint32_t>(f);
  }

  void RunReconTest(
    int workers,
    bool enabled,
    bool finish,
    std::size_t count
  )
  {
    sim_Workers = workers;
    sim_ParallelSync = true;
    sim_ParallelEntitySync = enabled;

    SSTIEntityVariableData source;
    source.mScrollBeatStart = {-1.0f, -2.0f};
    source.mScrollBeatEnd = {-3.0f, -4.0f};
    source.mRequestRefreshUI = 1;
    source.mHealth = 13.0f;
    source.mMaxHealth = 31.0f;
    source.mAuxValueVector.resize(3);
    source.mAuxValueVector[2].mAttachedEntityId = 12345;

    SPerArmyReconInfo recon{};
    recon.mHealth = 17.0f;
    recon.mMaxHealth = 41.0f;
    recon.mFractionComplete = 0.75f;
    recon.mMaybeDead = 0;

    SSyncData packet;
    std::size_t deferredCount = 0;
    {
      CUnitUpdateFills fills(&packet);
      for (std::size_t i = 0; i < count; ++i) {
        auto* entry = QueueEntityVariableUpdateDeferred(&packet, static_cast<EntId>(i + 1), source);
        bool deferred = entry != nullptr;
        deferredCount += deferred;
        if (!entry)
          entry = QueueEntityVariableUpdate(&packet, static_cast<EntId>(i + 1), source);
        ASSERT_NE(entry, nullptr) << "queue entry"; // dereferenced below

        // Every second record is ordinary: catches marker reuse and neighbor corruption.
        if ((i % 2) == 0) {
          SSTIEntityVariableData creator;
          creator.mScrollBeatStart = {-0.0f, 18.0f};
          creator.mScrollBeatEnd = {19.0f, 20.0f};
          OverrideEntityUpdateScroll(&packet, creator);
          // Scope ends before fill; no creator pointer may survive in deferred metadata.
          creator.mScrollBeatEnd = {91.0f, 92.0f};
          bool reconDeferred = OverrideDeferredEntityUpdateFromRecon(&packet, &recon);
          Check(reconDeferred == deferred, "newest deferred ownership");
          if (!reconDeferred) {
            entry->mVariableData.mMeshBlueprint = recon.mStiMesh;
            entry->mVariableData.mScmResource = recon.mMesh;
            entry->mVariableData.mHealth = recon.mHealth;
            entry->mVariableData.mMaxHealth = recon.mMaxHealth;
            entry->mVariableData.mFractionComplete = recon.mFractionComplete;
            entry->mVariableData.mIsDead = recon.mMaybeDead;
          }
        }
      }
      // Move legacy-vector records before fill.
      packet.mEntityUpdates.reserve(packet.mEntityUpdates.capacity() + 1024);
      source.mRequestRefreshUI = 0; // Entity::Sync clears this after queueing.
      if (finish)
        fills.Finish(); // Otherwise the destructor completes the serial fill.
    }

    // Finish/destructor has completed all reads before the source is mutated.
    source.mAuxValueVector[2].mAttachedEntityId = 54321;
    if (workers > 0 && enabled && finish) {
      const auto actualWorkers = CSimWorkerPool::Get().WorkerCount();
      Check(actualWorkers > 0, "worker pool available after Finish");
      std::println(
        "packet count={} configured workers={} pool workers={}; dispatch completed", count, workers, actualWorkers
      );
      // The caller helps with chunks: this does not assert a worker took a chunk.
    }

    const auto expectedDeferred = (workers > 0 && enabled) ? (count < 65536 ? count : 65536) : 0;
    Check(deferredCount == expectedDeferred, "serial/deferred/full-list path");
    ASSERT_GE(packet.mEntityUpdates.size(), count) << "every queued record in the packet";
    for (std::size_t i = 0; i < count; ++i) {
      const auto& entry = packet.mEntityUpdates[i];
      const auto& v = entry.mVariableData;
      Check(entry.mEntityId == static_cast<EntId>(i + 1), "record identity");
      Check(v.mRequestRefreshUI == 1, "queue-time refresh snapshot");
      Check(v.mAuxValueVector.size() == 3 && v.mAuxValueVector[2].mAttachedEntityId == 12345, "owned aux payload copy");
      if ((i % 2) == 0) {
        Check(Bits(v.mScrollBeatStart.x) == 0x80000000u && v.mScrollBeatStart.y == 18.0f, "captured start bits");
        Check(v.mScrollBeatEnd.x == 19.0f && v.mScrollBeatEnd.y == 20.0f, "captured end, not creator mutation");
        Check(v.mHealth == 17.0f && v.mMaxHealth == 41.0f && v.mFractionComplete == 0.75f, "recon overrides retained");
      } else {
        Check(v.mScrollBeatStart.x == -1.0f && v.mScrollBeatStart.y == -2.0f, "ordinary start unaffected");
        Check(v.mScrollBeatEnd.x == -3.0f && v.mScrollBeatEnd.y == -4.0f, "ordinary end unaffected");
        Check(v.mHealth == 13.0f && v.mMaxHealth == 31.0f, "ordinary health unaffected");
      }
    }

    // Mutating one owned record must not mutate its neighbor or the source.
    ASSERT_GE(count, 2u) << "neighbor ownership fixture";
    packet.mEntityUpdates[0].mVariableData.mAuxValueVector[2].mAttachedEntityId = 98765;
    Check(
      packet.mEntityUpdates[1].mVariableData.mAuxValueVector[2].mAttachedEntityId == 12345,
      "neighbor aux payload independent"
    );
    Check(source.mAuxValueVector[2].mAttachedEntityId == 54321, "source aux payload independent");
    Check(source.mScrollBeatStart.x == -1.0f && source.mScrollBeatEnd.x == -3.0f, "sim source endpoints unmodified");
    OverrideEntityUpdateScroll(nullptr, source);
    SSyncData empty;
    OverrideEntityUpdateScroll(&empty, source);
  }
} // namespace

TEST(
  Existing_ReconScrollPacket,
  SnapshotOwnershipAndEndpoints
)
{
  RunReconTest(0, true, true, 257);
  RunReconTest(2, false, true, 257);
  RunReconTest(2, true, true, 257);
  RunReconTest(2, true, false, 257);
  RunReconTest(2, true, true, 65537);
  RunReconTest(2, true, true, 257);
}

namespace
{
  /**
   * Saves one blip's recon record and loads it back, in exact (multiplayer save) or retail mode.
   */
  moho::SPerArmyReconInfo RoundTripReconInfo(
    const moho::SPerArmyReconInfo& saved,
    const bool exact
  )
  {
    const bool wasExact = moho::gSimExactArchive.exchange(exact);
    std::shared_ptr<std::FILE> file(std::tmpfile(), [](std::FILE* const f) {
      if (f != nullptr) {
        std::fclose(f);
      }
    });
    EXPECT_NE(file, nullptr);
    {
      std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateBinaryWriteArchive(file));
      const_cast<moho::SPerArmyReconInfo&>(saved).MemberSerialize(archive.get(), 1);
      archive->Close();
    }
    std::rewind(file.get());
    moho::SPerArmyReconInfo loaded{};
    {
      std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateBinaryReadArchive(file));
      loaded.MemberDeserialize(archive.get(), 1);
    }
    moho::gSimExactArchive.store(wasExact);
    return loaded;
  }
} // namespace

// Retail saves a blip's health twice and never its max health. A multiplayer save
// keeps the max health, so a restored game shows enemy blips as the saved one did
// (issue #578).
TEST(
  Existing_ReconScrollPacket,
  ExactArchiveKeepsBlipMaxHealth
)
{
  moho::SPerArmyReconInfo saved{};
  saved.mReconFlags = 1u;
  saved.mNeedsFlush = 1u;
  saved.mHealth = 300.0f;
  saved.mMaxHealth = 2450.0f;
  saved.mFractionComplete = 0.5f;

  const moho::SPerArmyReconInfo exact = RoundTripReconInfo(saved, true);
  EXPECT_EQ(exact.mHealth, 300.0f);
  EXPECT_EQ(exact.mMaxHealth, 2450.0f);
  EXPECT_EQ(exact.mFractionComplete, 0.5f);

  const moho::SPerArmyReconInfo retail = RoundTripReconInfo(saved, false);
  EXPECT_EQ(retail.mHealth, 300.0f);
  EXPECT_EQ(retail.mMaxHealth, 0.0f);
  EXPECT_EQ(retail.mFractionComplete, 0.5f);
}

/**
 * A record with nothing to publish still holds what the blip last showed; retail saves only
 * its flags, a multiplayer save keeps the rest, so the restored blip shows the same health
 * (issue #578).
 */
TEST(
  Existing_ReconScrollPacket,
  ExactArchiveKeepsAFlushedBlipsValues
)
{
  moho::SPerArmyReconInfo saved{};
  saved.mReconFlags = 1u;
  saved.mNeedsFlush = 0u;
  saved.mHealth = 265.0f;
  saved.mMaxHealth = 265.0f;
  saved.mFractionComplete = 1.0f;

  const moho::SPerArmyReconInfo exact = RoundTripReconInfo(saved, true);
  EXPECT_EQ(exact.mNeedsFlush, 0u);
  EXPECT_EQ(exact.mHealth, 265.0f);
  EXPECT_EQ(exact.mMaxHealth, 265.0f);
  EXPECT_EQ(exact.mFractionComplete, 1.0f);

  const moho::SPerArmyReconInfo retail = RoundTripReconInfo(saved, false);
  EXPECT_EQ(retail.mHealth, 0.0f);
  EXPECT_EQ(retail.mFractionComplete, 0.0f);
}

/**
 * A unit whose script forces its other footprint says so in every copy of its record, also in one that moves when the
 * packet's list grows.
 */
TEST(
  ReconScrollPacket,
  ACopiedRecordKeepsTheForcedFootprint
)
{
  moho::SSTIEntityVariableData source;
  source.mUsingAltFootprintSecondary = 1u;

  const moho::SSTIEntityVariableData constructed(source);
  EXPECT_EQ(constructed.mUsingAltFootprint, 0u);
  EXPECT_EQ(constructed.mUsingAltFootprintSecondary, 1u);

  moho::SSyncData packet;
  packet.mEntityUpdates.push_back(moho::SEntityVariableUpdateEntry{});
  packet.mEntityUpdates.back().mVariableData = source;
  const std::size_t room = packet.mEntityUpdates.capacity();
  while (packet.mEntityUpdates.capacity() == room) {
    packet.mEntityUpdates.push_back(moho::SEntityVariableUpdateEntry{});
  }
  EXPECT_EQ(packet.mEntityUpdates.front().mVariableData.mUsingAltFootprintSecondary, 1u);
}

/**
 * A jammer's fake blip stays fake through a save and load (a replay rewind, a rejoin); the blip
 * keeps these fields in another order than the type they are saved as. The bytes after it are
 * what the blip holds next, and must come back as they were.
 */
TEST(
  Existing_ReconScrollPacket,
  SaveAndLoadKeepAFakeBlipsConstantData
)
{
  struct BlipConstDataAndNext
  {
    moho::SReconBlipUnitConstData data;
    std::uint8_t next[16];
  };
  BlipConstDataAndNext saved{};
  saved.data.mBuildStateTag = 1u;
  saved.data.mFake = 1u;
  for (std::uint8_t& byte : saved.next) {
    byte = 0xA5u;
  }

  std::shared_ptr<std::FILE> file(std::tmpfile(), [](std::FILE* const f) {
    if (f != nullptr) {
      std::fclose(f);
    }
  });
  ASSERT_NE(file, nullptr);
  {
    std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateBinaryWriteArchive(file));
    moho::SaveReconBlipConstData(archive.get(), saved.data);
    archive->Close();
  }
  std::rewind(file.get());
  BlipConstDataAndNext loaded{};
  for (std::uint8_t& byte : loaded.next) {
    byte = 0xA5u;
  }
  {
    std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateBinaryReadArchive(file));
    moho::LoadReconBlipConstData(archive.get(), loaded.data);
  }

  EXPECT_EQ(loaded.data.mFake, 1u);
  EXPECT_EQ(loaded.data.mBuildStateTag, 1u);
  EXPECT_EQ(loaded.data.mStatsRoot, nullptr);
  for (const std::uint8_t byte : loaded.next) {
    EXPECT_EQ(byte, 0xA5u);
  }
}

#if SCFA_ARCH_64BIT
/**
 * A blip keeps its records inside itself on 64 bits, in a vector on 32: both give the same records in the same order
 * and let go of the meshes at the same moment, below and above the count that fits.
 */
TEST(
  ReconRecords,
  HoldTheRecordsOfTheVector
)
{
  using moho::CReconRecords;
  using moho::SPerArmyReconInfo;
  for (const std::size_t count :
       {std::size_t{0}, std::size_t{1}, CReconRecords::kInline, CReconRecords::kInline + 1u}) {
    const auto pose = std::make_shared<int>(0);
    SPerArmyReconInfo empty{};
    empty.mHealth = 5.0f;
    empty.mMesh = std::shared_ptr<moho::RScmResource>(pose, nullptr);
    fa::vector<SPerArmyReconInfo> vector;
    vector.resize(count, empty);
    CReconRecords records;
    records.resize(count, empty);
    ASSERT_EQ(records.size(), vector.size());
    EXPECT_EQ(pose.use_count(), static_cast<long>(2u + 2u * count));
    for (std::size_t army = 0; army < count; ++army) {
      vector[army].mReconFlags = records[army].mReconFlags = static_cast<std::uint32_t>(army * 3u + 1u);
      vector[army].mMaxHealth = records[army].mMaxHealth = static_cast<float>(army);
    }

    const fa::vector<SPerArmyReconInfo> saved = records.ToVector();
    CReconRecords loaded;
    loaded.AssignFrom(saved);
    ASSERT_EQ(saved.size(), vector.size());
    ASSERT_EQ(loaded.size(), vector.size());
    for (std::size_t army = 0; army < count; ++army) {
      EXPECT_EQ(saved[army].mReconFlags, vector[army].mReconFlags);
      EXPECT_EQ(loaded[army].mReconFlags, vector[army].mReconFlags);
      EXPECT_EQ(loaded[army].mHealth, vector[army].mHealth);
      EXPECT_EQ(loaded[army].mMaxHealth, vector[army].mMaxHealth);
    }
    EXPECT_EQ(pose.use_count(), static_cast<long>(2u + 4u * count));
    records.clear();
    loaded.clear();
    EXPECT_EQ(loaded.size(), 0u);
    EXPECT_EQ(pose.use_count(), static_cast<long>(2u + 2u * count));
  }
}
#endif
