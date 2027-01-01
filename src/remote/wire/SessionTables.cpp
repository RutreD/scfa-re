// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/wire/SessionTables.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <string>
#include <unordered_map>

// Added in our engine implementation, server mode: see SessionTables.h.

namespace scfa::remote::wire
{
  namespace
  {
    struct SNameHash
    {
      using is_transparent = void;
      [[nodiscard]] std::size_t operator()(
        const std::string_view name
      ) const noexcept
      {
        return std::hash<std::string_view>{}(name);
      }
    };

    /**
     * Each thread's names already interned in one session (ids never change): a server's views ask for the same
     * few names thousands of times a beat on every worker, and only a name the thread hasn't seen takes the lock.
     */
    struct SThreadNames
    {
      std::uint64_t session = 0; // `CSessionTableWriters::mSerial`; another session starts the cache again
      std::unordered_map<std::string, std::uint32_t, SNameHash, std::equal_to<>> ids;
    };

    std::atomic<std::uint64_t> sSessionSerials{0};
  } // namespace

  CSessionTableWriters::CSessionTableWriters()
    : mSerial(sSessionSerials.fetch_add(1u, std::memory_order_relaxed) + 1u)
  {}

  std::uint32_t CSessionTableWriters::Sound(
    const SSoundEntry& entry
  )
  {
    const std::lock_guard<std::mutex> lock(mInternLock);
    return mSounds.Intern(entry);
  }

  std::uint32_t CSessionTableWriters::Name(
    const std::string_view name
  )
  {
    // Most names asked for are empty (a unit's custom name, a weapon's range visuals): no hash for those.
    if (name.empty()) {
      if (const std::uint32_t empty = mEmptyName.load(std::memory_order_acquire); empty != kNoEmptyName) {
        return empty;
      }
    }
    // In the function: outside of one it is made at every thread's start, and its table asks for memory.
    thread_local SThreadNames cache;
    if (cache.session != mSerial) {
      cache.ids.clear();
      cache.session = mSerial;
    }
    if (const auto found = cache.ids.find(name); found != cache.ids.end()) {
      return found->second;
    }
    std::uint32_t id;
    {
      const std::lock_guard<std::mutex> lock(mInternLock);
      id = mNames.Intern(name);
    }
    if (name.empty()) {
      mEmptyName.store(id, std::memory_order_release);
    }
    cache.ids.emplace(std::string(name), id);
    return id;
  }

  void CSessionTableWriters::WriteSound(
    const std::uint32_t id,
    const std::uint32_t clientId,
    BitWriter& writer
  ) const
  {
    const std::lock_guard<std::mutex> lock(mInternLock);
    mSounds.WriteEntry(id, clientId, writer);
  }

  void CSessionTableWriters::WriteName(
    const std::uint32_t id,
    const std::uint32_t clientId,
    BitWriter& writer
  ) const
  {
    const std::lock_guard<std::mutex> lock(mInternLock);
    mNames.WriteEntry(id, clientId, writer);
  }

  bool CSessionTableWriters::Deposit(
    const SDeposit& deposit
  )
  {
    if (mDepositCount >= kMaxDeposits) {
      return false;
    }
    mNewDeposits.push_back(deposit);
    ++mDepositCount;
    return true;
  }

  namespace
  {
    [[nodiscard]] bool CellRectValid(
      const SCellRect& rect
    ) noexcept
    {
      return rect.x0 <= rect.x1 && rect.z0 <= rect.z1;
    }

    [[nodiscard]] std::uint64_t CellCount(
      const SCellRect& rect
    ) noexcept
    {
      return CellRectValid(rect) ? (static_cast<std::uint64_t>(static_cast<std::int64_t>(rect.x1) - rect.x0 + 1) *
                                    static_cast<std::uint64_t>(static_cast<std::int64_t>(rect.z1) - rect.z0 + 1))
                                 : 0u;
    }

    [[nodiscard]] std::uint32_t ZigZag(
      const std::int32_t value
    ) noexcept
    {
      return (static_cast<std::uint32_t>(value) << 1) ^ static_cast<std::uint32_t>(value >> 31);
    }

    [[nodiscard]] std::int32_t UnZigZag(
      const std::uint32_t value
    ) noexcept
    {
      return static_cast<std::int32_t>(value >> 1) ^ -static_cast<std::int32_t>(value & 1u);
    }
  } // namespace

  bool CSessionTableWriters::TerrainEdit(
    STerrainEdit edit
  )
  {
    if (
      mNewTerrainEdits.size() >= kMaxTerrainEdits || CellCount(edit.cells) > kMaxEditCells ||
      edit.heights.size() != CellCount(edit.cells)
    ) {
      return false;
    }
    mNewTerrainEdits.push_back(std::move(edit));
    return true;
  }

  namespace
  {
    void WriteCellRect(
      const SCellRect& rect,
      BitWriter& writer
    )
    {
      writer.WriteVarUint(ZigZag(rect.x0));
      writer.WriteVarUint(ZigZag(rect.z0));
      writer.WriteVarUint(ZigZag(rect.x1));
      writer.WriteVarUint(ZigZag(rect.z1));
    }

    [[nodiscard]] SCellRect ReadCellRect(
      BitReader& reader
    )
    {
      SCellRect rect{};
      rect.x0 = UnZigZag(reader.ReadVarUint());
      rect.z0 = UnZigZag(reader.ReadVarUint());
      rect.x1 = UnZigZag(reader.ReadVarUint());
      rect.z1 = UnZigZag(reader.ReadVarUint());
      return rect;
    }
  } // namespace

  bool CSessionTableWriters::WriteEdits(
    BitWriter& writer
  )
  {
    if (mNewDeposits.empty() && mNewTerrainEdits.empty()) {
      return false;
    }
    writer.WriteVarUint(static_cast<std::uint32_t>(mNewDeposits.size()));
    for (const SDeposit& deposit : mNewDeposits) {
      writer.WriteBits(deposit.type, 8);
      writer.WriteVarUint(ZigZag(deposit.x0));
      writer.WriteVarUint(ZigZag(deposit.z0));
      writer.WriteVarUint(ZigZag(deposit.x1));
      writer.WriteVarUint(ZigZag(deposit.z1));
    }
    // Terrain edits: both rectangles, then the heights as the first one and each next one's
    // difference from the one before (flattened ground is one height: a byte a cell).
    writer.WriteVarUint(static_cast<std::uint32_t>(mNewTerrainEdits.size()));
    for (const STerrainEdit& edit : mNewTerrainEdits) {
      WriteCellRect(edit.dirty, writer);
      writer.WriteBool(CellRectValid(edit.cells));
      if (!CellRectValid(edit.cells)) {
        continue;
      }
      WriteCellRect(edit.cells, writer);
      std::uint16_t previous = 0;
      for (const std::uint16_t height : edit.heights) {
        writer.WriteVarUint(ZigZag(static_cast<std::int32_t>(height) - static_cast<std::int32_t>(previous)));
        previous = height;
      }
    }
    mNewDeposits.clear();
    mNewTerrainEdits.clear();
    return true;
  }

  std::uint32_t CClientTables::CNumbers::Give(
    const std::uint32_t id
  )
  {
    if (id == COrdinalTable::kNone) {
      return id;
    }
    if (id >= mClient.size()) {
      mClient.resize(static_cast<std::size_t>(id) + 1u, COrdinalTable::kNone);
    }
    std::uint32_t& number = mClient[id];
    if (number == COrdinalTable::kNone) {
      number = static_cast<std::uint32_t>(mGiven.size());
      mGiven.push_back(id);
    }
    return number;
  }

  bool CClientTables::WriteRecord(
    SHeld& held,
    const BitWriter& edits,
    BitWriter& writer
  ) const
  {
    const std::vector<std::uint32_t>& sounds = mSounds.Given();
    const std::vector<std::uint32_t>& names = mNames.Given();
    if (held.sounds == sounds.size() && held.names == names.size() && edits.BitCount() == 0u) {
      return false;
    }
    writer.WriteVarUint(static_cast<std::uint32_t>(sounds.size() - held.sounds));
    for (; held.sounds < sounds.size(); ++held.sounds) {
      mSession->WriteSound(sounds[held.sounds], held.sounds, writer);
    }
    writer.WriteVarUint(static_cast<std::uint32_t>(names.size() - held.names));
    for (; held.names < names.size(); ++held.names) {
      mSession->WriteName(names[held.names], held.names, writer);
    }
    if (edits.BitCount() != 0u) {
      writer.Append(edits);
    } else {
      writer.WriteVarUint(0u); // deposits
      writer.WriteVarUint(0u); // terrain edits
    }
    return true;
  }

  bool CSessionTableReaders::Read(
    BitReader& reader
  )
  {
    const std::uint32_t sounds = reader.ReadVarUint();
    if (!reader.Ok() || sounds > CSoundTableReader::kMaxEntries) {
      return false;
    }
    for (std::uint32_t i = 0; i < sounds; ++i) {
      if (!mSounds.ReadEntry(reader)) {
        return false;
      }
    }
    const std::uint32_t names = reader.ReadVarUint();
    if (!reader.Ok() || names > CNameTableReader::kMaxEntries) {
      return false;
    }
    for (std::uint32_t i = 0; i < names; ++i) {
      if (!mNames.ReadEntry(reader)) {
        return false;
      }
    }
    const std::uint32_t deposits = reader.ReadVarUint();
    if (
      !reader.Ok() ||
      deposits >
        CSessionTableWriters::kMaxDeposits - std::min<std::size_t>(mDeposits.size(), CSessionTableWriters::kMaxDeposits)
    ) {
      return false;
    }
    for (std::uint32_t i = 0; i < deposits; ++i) {
      SDeposit deposit{};
      deposit.type = static_cast<std::uint8_t>(reader.ReadBits(8));
      deposit.x0 = UnZigZag(reader.ReadVarUint());
      deposit.z0 = UnZigZag(reader.ReadVarUint());
      deposit.x1 = UnZigZag(reader.ReadVarUint());
      deposit.z1 = UnZigZag(reader.ReadVarUint());
      if (!reader.Ok()) {
        return false;
      }
      mDeposits.push_back(deposit);
    }
    const std::uint32_t edits = reader.ReadVarUint();
    if (!reader.Ok() || edits > CSessionTableWriters::kMaxTerrainEdits) {
      return false;
    }
    for (std::uint32_t i = 0; i < edits; ++i) {
      STerrainEdit edit{};
      edit.dirty = ReadCellRect(reader);
      if (reader.ReadBool()) {
        edit.cells = ReadCellRect(reader);
        const std::uint64_t cells = CellCount(edit.cells);
        if (!reader.Ok() || cells == 0u || cells > CSessionTableWriters::kMaxEditCells) {
          return false;
        }
        edit.heights.resize(static_cast<std::size_t>(cells));
        std::int32_t previous = 0;
        for (std::uint16_t& height : edit.heights) {
          const std::int32_t value = previous + UnZigZag(reader.ReadVarUint());
          if (!reader.Ok() || value < 0 || value > 0xFFFF) {
            return false;
          }
          height = static_cast<std::uint16_t>(value);
          previous = value;
        }
      } else {
        edit.cells = SCellRect{0, 0, -1, -1};
      }
      if (!reader.Ok()) {
        return false;
      }
      mTerrainEdits.push_back(std::move(edit));
    }
    return reader.Ok();
  }
} // namespace scfa::remote::wire
