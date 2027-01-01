// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

// Added in our engine implementation, server mode: the decals lane and the sounds lane, the ninth and tenth lanes of a
// `View` message (remote/net/GameLinks.h), after the command-records lane. A lockstep client gets both in its beat
// packet from its own sim: the decals its focus army may see (`SSyncData::mAddDecals` / `mRemoveDecals`, from
// `CDecalBuffer::CleanupTick`, scorch marks, the mass and hydrocarbon markers) and the sim's sound requests
// (`SSyncData::mAudioRequests`, from `CSimSoundManager`). A client of our server makes no sim, so the server sends
// them, each player only what its army may see (`CDecalBuffer`'s per-army flags; a one-shot sound where the army has
// vision or, under water, sonar: the test the client's own `CUserSoundManager::FilterSound` makes again).
//
// Both lanes: empty, nothing this beat. Otherwise (varints unsigned LEB128, floats 4 bytes little-endian):
//
// Decals:
//   varint flags                       bit 0: whole (the client drops every decal it holds that the lane doesn't add)
//   varint n, n object ids             removals (`SSyncData::mRemoveDecals`)
//   varint n, n decals                 object id, position, size, rotation (3 floats each), the two texture names and
//                                      the type (name table ids, wire/SessionTables.h), a byte: splat, the LOD
//                                      (float), the start tick, army and fidelity (varints)
//
// Sounds:
//   varint flags                       bit 0: whole (the client stops every loop it holds that the lane doesn't start)
//   varint n, n one-shots              sound table id, position (3 floats), layer (varint)
//   varint n, n loop starts            loop id (the server's number for the sim's `HSound`), sound table id
//   varint n, n loop ids               loop stops

namespace scfa::remote::wire
{
  class CClientTables; // wire/SessionTables.h

  /**
   * `SDecalInfo` as the lane carries it: names as name-table ids.
   */
  struct SDecalRecord
  {
    std::uint32_t object = 0;
    std::array<float, 3> position{};
    std::array<float, 3> size{};
    std::array<float, 3> rotation{};
    std::uint32_t texture1 = 0;
    std::uint32_t texture2 = 0;
    std::uint32_t type = 0;
    bool splat = false;
    float lod = 0.0f;
    std::uint32_t startTick = 0;
    std::uint32_t army = 0;
    std::uint32_t fidelity = 0;

    bool operator==(const SDecalRecord&) const = default;
  };

  struct SDecalLane
  {
    bool whole = false;
    std::vector<std::uint32_t> removed;
    std::vector<SDecalRecord> added;

    [[nodiscard]] bool Empty() const noexcept
    {
      return !whole && removed.empty() && added.empty();
    }
  };

  struct SOneShotSound
  {
    std::uint32_t sound = 0;
    std::array<float, 3> position{};
    std::uint32_t layer = 0;

    bool operator==(const SOneShotSound&) const = default;
  };

  struct SLoopStart
  {
    std::uint32_t loop = 0;
    std::uint32_t sound = 0;

    bool operator==(const SLoopStart&) const = default;
  };

  struct SSoundLane
  {
    bool whole = false;
    std::vector<SOneShotSound> oneShots;
    std::vector<SLoopStart> loopStarts;
    std::vector<std::uint32_t> loopStops;

    [[nodiscard]] bool Empty() const noexcept
    {
      return !whole && oneShots.empty() && loopStarts.empty() && loopStops.empty();
    }
  };

  /**
   * Appends `lane` to `out`; an empty lane appends nothing. Its names go by the client's ids of them, which `tables`
   * gives, as the sound lane's sounds; null writes the lane's own.
   */
  void EncodeDecalLane(const SDecalLane& lane, std::vector<std::uint8_t>& out, CClientTables* tables = nullptr);
  /**
   * Reads a whole lane (its bytes end with it); false for a damaged one. An empty span is an empty lane.
   */
  [[nodiscard]] bool DecodeDecalLane(std::span<const std::uint8_t> bytes, SDecalLane& out);
  void EncodeSoundLane(const SSoundLane& lane, std::vector<std::uint8_t>& out, CClientTables* tables = nullptr);
  [[nodiscard]] bool DecodeSoundLane(std::span<const std::uint8_t> bytes, SSoundLane& out);

  /**
   * One of the sim's decals this beat, for `CDecalRoutes::Beat`.
   */
  struct SLiveDecal
  {
    std::uint32_t object = 0;
    std::uint32_t created = 0; // the tick its handle was made: an object id used again is another decal
    std::uint32_t armies = 0;  // a bit per army that may see it
    const SDecalRecord* record = nullptr;
  };

  /**
   * The server's side of the decals lane: what each player's client holds, and each beat's changes to it. An object id
   * the sim used again (another creation tick) is removed one beat and added the next, as the client's
   * `CWldSession::ApplyBeatEffects` adds a beat's decals before it removes.
   *
   * Each client gets the decals under numbers of its own, in the order it gets them: the sim's object numbers are the
   * whole game's, and a gap in them would tell of a decal the client wasn't sent.
   */
  class CDecalRoutes
  {
  public:
    static constexpr std::size_t kArmies = 32;

    /**
     * `live` in ascending object order. For every army of `armies`, its lane into `lanes[army]` (cleared first);
     * `wholeArmies`' lanes are whole (their clients hold nothing we know of).
     */
    void Beat(
      std::span<const SLiveDecal> live,
      std::uint32_t armies,
      std::uint32_t wholeArmies,
      std::array<SDecalLane, kArmies>& lanes
    );

    /**
     * Decals `army`'s client holds.
     */
    [[nodiscard]] std::size_t Held(
      const std::size_t army
    ) const noexcept
    {
      return army < kArmies ? mSent[army].size() : 0u;
    }

  private:
    struct SSent
    {
      std::uint32_t object;
      std::uint32_t created;
      std::uint32_t number; // its client's
    };
    std::array<std::vector<SSent>, kArmies> mSent;    // by object, ascending
    std::array<std::uint32_t, kArmies> mLastNumber{}; // the last number given out, from 1
    std::vector<SSent> mScratch;
  };

  /**
   * The client's side of the decals lane: the object ids it holds, and a lane applied to them. Removals of ids it
   * doesn't hold are dropped; with a whole lane, every held id the lane doesn't add goes.
   */
  class CDecalLaneReceiver
  {
  public:
    /**
     * `removed` and `added` get what the client's decal manager should drop and add.
     */
    void Apply(const SDecalLane& lane, std::vector<std::uint32_t>& removed, std::vector<const SDecalRecord*>& added);

    [[nodiscard]] std::size_t Held() const noexcept
    {
      return mHeld.size();
    }

  private:
    std::unordered_map<std::uint32_t, bool> mHeld;
  };
} // namespace scfa::remote::wire
