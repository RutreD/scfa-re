// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

#include "remote/wire/BitStream.h"
#include "remote/wire/NameTable.h"
#include "remote/wire/OrdinalTable.h"
#include "remote/wire/SoundTable.h"

// Added in our engine implementation, server mode (plan WP7.2): the tables a session builds as
// it goes (sounds, names, resource deposits) and the reliable-stream record that carries their
// new entries. The server writes a client's record before the frames that use its entries; the
// client reads them in order. Record: varuint count of sound entries and the entries, then the
// same for names, deposits and terrain edits.
//
// The session numbers every sound and name its views' records hold, so that a record is built
// once and shared (`CSessionTableWriters`). A client gets a sound or a name with the first of its
// own lanes that names it, under a number of its own (`CClientTables`): what only other views name
// never reaches it, nor does a gap in the numbers tell that there is something.

namespace scfa::remote::wire
{
  /**
   * A resource deposit (WP11.2): the sim's `ResourceDeposit`, its type and footprint in map
   * cells. Deposits are created by sim Lua (`CreateResourceDeposit`) and never removed, so a
   * session sends each one once, in the sim's order.
   */
  struct SDeposit
  {
    std::uint8_t type = 0; // EDepositType
    std::int32_t x0 = 0;
    std::int32_t z0 = 0;
    std::int32_t x1 = 0;
    std::int32_t z1 = 0;

    [[nodiscard]] bool operator==(const SDeposit&) const noexcept = default;
  };

  /**
   * An inclusive rectangle of height-field cells, as `scfa::Rect2i` holds one.
   */
  struct SCellRect
  {
    std::int32_t x0 = 0;
    std::int32_t z0 = 0;
    std::int32_t x1 = 0;
    std::int32_t z1 = 0;

    [[nodiscard]] bool operator==(const SCellRect&) const noexcept = default;
  };

  /**
   * A terrain edit (WP11.2): one of the sim's changed-terrain rectangles for a beat
   * (`SSyncData::mPlayableRectUpdates`, from `Sim::FlattenMapRect`) and the heights the sim's
   * height field holds in it afterwards, clipped to the field, row by row. All edits are sent
   * (§6: the client renders the live height field, edits appear in fog as they do today).
   */
  struct STerrainEdit
  {
    SCellRect dirty;                    // as the sim listed it
    SCellRect cells;                    // `dirty` within the field; empty (x0 > x1) when outside
    std::vector<std::uint16_t> heights; // (x1 - x0 + 1) * (z1 - z0 + 1) of `cells`, rows of x

    [[nodiscard]] bool operator==(const STerrainEdit&) const noexcept = default;
  };

  /**
   * The session's side: what the records of all its views name, and the edits every client gets.
   */
  class CSessionTableWriters
  {
  public:
    CSessionTableWriters();
    CSessionTableWriters(const CSessionTableWriters&) = delete;
    CSessionTableWriters& operator=(const CSessionTableWriters&) = delete;

    static constexpr std::uint32_t kMaxDeposits = 1u << 16;
    static constexpr std::uint32_t kMaxTerrainEdits = 1u << 12; // in one record
    static constexpr std::uint32_t kMaxEditCells = 1u << 21;    // in one edit: a 1025-cell square fits

    /**
     * The session's id of `entry`, interning it. From any thread, as `Name`, `WriteSound` and `WriteName`.
     */
    [[nodiscard]] std::uint32_t Sound(const SSoundEntry& entry);
    /**
     * The session's id of `name`, as `Sound`.
     */
    [[nodiscard]] std::uint32_t Name(std::string_view name);
    /**
     * Writes the sound `id` as the entry `clientId` of a client's table (`CClientTables`).
     */
    void WriteSound(std::uint32_t id, std::uint32_t clientId, BitWriter& writer) const;
    /**
     * The name `id`, as `WriteSound`.
     */
    void WriteName(std::uint32_t id, std::uint32_t clientId, BitWriter& writer) const;
    /**
     * Tells this session from any other (for a thread's own caches of its ids).
     */
    [[nodiscard]] std::uint64_t Serial() const noexcept
    {
      return mSerial;
    }
    /**
     * Queues a deposit the sim added (false past `kMaxDeposits`, which the client would refuse).
     */
    bool Deposit(const SDeposit& deposit);
    /**
     * Deposits queued or written so far: the sim's deposits from this index on are new.
     */
    [[nodiscard]] std::size_t DepositCount() const noexcept
    {
      return mDepositCount;
    }
    /**
     * Queues a terrain edit (false when it is too large or too many are queued).
     */
    bool TerrainEdit(STerrainEdit edit);

    /**
     * Writes the queued deposits and terrain edits as the end of a record (`CClientTables::WriteRecord`) and forgets
     * them. False, with nothing written, when none are queued.
     */
    bool WriteEdits(BitWriter& writer);

  private:
    mutable std::mutex mInternLock; // `mSounds` and `mNames`
    std::uint64_t mSerial;  // tells this session's names from another's in a thread's cache (SessionTables.cpp)
    static constexpr std::uint32_t kNoEmptyName = 0xFFFFFFFFu;
    std::atomic<std::uint32_t> mEmptyName{kNoEmptyName}; // the empty name's id, once interned
    CSoundTableWriter mSounds;
    CNameTableWriter mNames;
    std::vector<SDeposit> mNewDeposits;
    std::size_t mDepositCount = 0;
    std::vector<STerrainEdit> mNewTerrainEdits;
  };

  /**
   * One client's sounds and names: the entries of the session (`CSessionTableWriters`) its own lanes named, numbered in
   * the order they first did. Every lane written for it goes through these (EntityFrame.h, PoseLane.h,
   * DecalSoundLanes.h), so an entry it needs can't be missed and one it doesn't need never goes. Several clients may
   * share them while they are sent the same lanes, each with its own `SHeld`; a copy goes on by itself under the same
   * numbers, as a client's never change. Used by one thread at a time.
   */
  class CClientTables
  {
  public:
    /**
     * `session` outlives this.
     */
    explicit CClientTables(
      const CSessionTableWriters& session
    ) noexcept
      : mSession(&session)
    {}

    /**
     * The client's number for the session's sound `id`, its next one if it has none yet; `kNone` stays `kNone`.
     */
    [[nodiscard]] std::uint32_t Sound(
      const std::uint32_t id
    )
    {
      return mSounds.Give(id);
    }
    /**
     * The same for a name.
     */
    [[nodiscard]] std::uint32_t Name(
      const std::uint32_t id
    )
    {
      return mNames.Give(id);
    }
    /**
     * As `Sound`, but `kNone` for one no lane has named.
     */
    [[nodiscard]] std::uint32_t KnownSound(
      const std::uint32_t id
    ) const noexcept
    {
      return mSounds.Find(id);
    }
    [[nodiscard]] std::uint32_t KnownName(
      const std::uint32_t id
    ) const noexcept
    {
      return mNames.Find(id);
    }

    /**
     * How many of the entries one client was sent.
     */
    struct SHeld
    {
      std::uint32_t sounds = 0;
      std::uint32_t names = 0;
    };
    /**
     * The record that brings a client from `held`, which moves on, to every entry given so far, with the beat's `edits`
     * (`CSessionTableWriters::WriteEdits`; empty: none). False, with nothing written, when it would say nothing.
     */
    bool WriteRecord(SHeld& held, const BitWriter& edits, BitWriter& writer) const;

  private:
    class CNumbers
    {
    public:
      [[nodiscard]] std::uint32_t Give(std::uint32_t id);
      [[nodiscard]] std::uint32_t Find(
        const std::uint32_t id
      ) const noexcept
      {
        return id < mClient.size() ? mClient[id] : COrdinalTable::kNone;
      }
      /**
       * The session's ids by the client's numbers.
       */
      [[nodiscard]] const std::vector<std::uint32_t>& Given() const noexcept
      {
        return mGiven;
      }

    private:
      std::vector<std::uint32_t> mClient; // by the session's id: the client's number, or `kNone`
      std::vector<std::uint32_t> mGiven;
    };

    const CSessionTableWriters* mSession;
    CNumbers mSounds;
    CNumbers mNames;
  };

  class CSessionTableReaders
  {
  public:
    /**
     * Reads one record; false (with whatever was read kept) when it is malformed.
     */
    [[nodiscard]] bool Read(BitReader& reader);

    [[nodiscard]] const CSoundTableReader& Sounds() const noexcept
    {
      return mSounds;
    }
    [[nodiscard]] const CNameTableReader& Names() const noexcept
    {
      return mNames;
    }
    /**
     * Every deposit read so far, in the sim's order.
     */
    [[nodiscard]] const std::vector<SDeposit>& Deposits() const noexcept
    {
      return mDeposits;
    }
    /**
     * The terrain edits read since the last call, in order (the client applies each once).
     */
    [[nodiscard]] std::vector<STerrainEdit> TakeTerrainEdits() noexcept
    {
      std::vector<STerrainEdit> taken;
      taken.swap(mTerrainEdits);
      return taken;
    }

  private:
    CSoundTableReader mSounds;
    CNameTableReader mNames;
    std::vector<SDeposit> mDeposits;
    std::vector<STerrainEdit> mTerrainEdits;
  };
} // namespace scfa::remote::wire
