// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "moho/sim/CInfluenceMap.h"
#include "platform/PlatformDefines.h"

/**
 * Added in our engine implementation (sim_ReconTickAhead, 64-bit): while an army's ReconTick runs, sim workers compare
 * each unit with what the army's blip of it holds. For a unit where nothing changed the sim thread writes only the
 * checksum words, in the ordinary order; any other gets the ordinary turn.
 *
 * What a worker reads (units, the intel grids, the army's own records) is written by nothing in ReconTick but the turn
 * of the same unit and scripts. The sim thread and the workers take blocks of units from each other, so a unit is never
 * compared during its turn; and before a script calls an engine function everything prepared is dropped
 * (`Stop`, from the call gate), and the rest of the walk is the ordinary one.
 */
namespace moho
{
  class CAiReconDBImpl;
  class CEntityFlatList;
  class ReconBlip;
  class Unit;
  enum EReconFlags : std::int32_t;

#if SCFA_ARCH_64BIT
  extern bool sim_ReconTickAhead;
  extern bool sim_ReconTickAheadCheck;
  extern int sim_ReconTickAheadMin;

  class CReconTickAhead
  {
  public:
    static constexpr std::size_t kBlockUnits = 64u;

    enum class EKind : std::uint8_t
    {
      Nothing, // not visited, or neither seen nor known
      Same,    // its one blip already holds everything: only the checksum words
      Refresh, // the same flags, but another value to copy: RefreshBlip and the words
      Visit,   // the ordinary turn, with `mFlags`
    };

    /**
     * 64 units of the walk. The words and places of the Same and Refresh units are packed, in the units' order.
     */
    struct SBlock
    {
      static constexpr std::size_t kWords = 4u; // what UpdateBlip gives the checksum for one blip

      std::atomic<std::uint8_t> mState;
      std::array<EKind, kBlockUnits> mKinds;
      std::array<EReconFlags, kBlockUnits> mFlags;
      std::array<std::array<std::uint32_t, kWords>, kBlockUnits> mWords;
      std::array<CInfluenceMap::SBlipPlace, kBlockUnits> mPlaces;
      std::array<ReconBlip*, kBlockUnits> mVisited; // the blip of each Visit unit, or null; only to ask for its lines
    };

    /**
     * Readies `db`'s next ReconTick and returns the number of blocks for `Prepare` (0: the ordinary walk).
     */
    [[nodiscard]] std::size_t Start(const CAiReconDBImpl& db);

    /**
     * Prepares one block, unless another thread was there first or it is stopped. For any thread; does not throw.
     */
    void Prepare(std::size_t block);

    /**
     * Nothing prepared counts any more, and no block begins. The caller still waits for those in progress. Sim thread.
     */
    void Stop();

    /**
     * Stop, and waits for the blocks in progress.
     */
    void StopAndWait();

    /**
     * The places the current block's units leave in `map`, until `WritePlaces` (Stop calls it, too).
     */
    void KeepPlaces(
      CInfluenceMap* const map,
      const std::span<const CInfluenceMap::SBlipPlace> places
    ) noexcept
    {
      mPlacesMap = map;
      mKeptPlaces = places;
    }
    void WritePlaces();

    /**
     * Whether what is prepared counts for `db` right now.
     */
    [[nodiscard]] bool Serves(
      const CAiReconDBImpl& db
    ) const noexcept
    {
      return mServed == &db;
    }

    /**
     * The version of the unit list the blocks were cut from.
     */
    [[nodiscard]] std::uint32_t UnitsVersion() const noexcept
    {
      return mUnitsVersion;
    }

    /**
     * Block `block`; while a worker is at it, prepares blocks behind it. Null when it is now the caller's to do the
     * ordinary way.
     */
    [[nodiscard]] const SBlock* TakeBlock(std::size_t block) noexcept;

    /**
     * Counted for the log, on the sim thread.
     */
    struct SCounts
    {
      std::uint64_t mTicks = 0u;
      std::uint64_t mStopped = 0u;            // ticks in which a script ended it
      std::array<std::uint64_t, 4u> mUnits{}; // of each EKind
      std::uint64_t mOrdinary = 0u;           // units of blocks no worker had prepared
      std::uint64_t mNeedless = 0u;           // check mode: Visit, and nothing changed
      std::uint64_t mWrong = 0u;              // check mode
    } mCounts;
    void LogCounts() const;

  private:
    [[nodiscard]] bool Take(std::atomic<std::uint8_t>& state) const noexcept;
    void PrepareBlock(std::size_t block);

    const CAiReconDBImpl* mServed = nullptr; // null once stopped; sim thread only
    const CAiReconDBImpl* mDb = nullptr;     // only Start writes it
    const CEntityFlatList* mUnits = nullptr;
    std::uint32_t mUnitsVersion = 0u;
    std::unique_ptr<SBlock[]> mBlocks;
    std::size_t mBlockCapacity = 0u;
    std::size_t mBlockCount = 0u;
    CInfluenceMap* mPlacesMap = nullptr;
    std::span<const CInfluenceMap::SBlipPlace> mKeptPlaces;
    std::size_t mNextOwn = 0u; // the first block the sim thread may prepare while it waits
    std::atomic<bool> mStop{true};
    std::atomic<int> mActive{0};
  };

  extern CReconTickAhead gReconTickAhead;

  /**
   * What `RefreshBlip` would find for `unit`'s blip in army `armyIndex`'s record: true when it changes nothing.
   */
  [[nodiscard]] bool RECON_RecordIsFresh(const ReconBlip& blip, const Unit& unit, std::int32_t armyIndex);
  /**
   * The false blips `unit`'s jammer shows now.
   */
  [[nodiscard]] int RECON_JammerBlips(const Unit& unit) noexcept;
#endif
} // namespace moho
