// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/wire/DecalSoundLanes.h"
#include "remote/wire/SessionTables.h"
#include "remote/wire/WireFloat.h"

#include <cstring>

// Added in our engine implementation, server mode: see DecalSoundLanes.h.

namespace scfa::remote::wire
{
  namespace
  {
    /**
     * Past these a lane is damaged: a beat makes no more decals or sounds than this.
     */
    constexpr std::uint32_t kMaxCount = 1u << 20;
    constexpr std::uint32_t kWhole = 1u;

    class CWriter
    {
    public:
      explicit CWriter(
        std::vector<std::uint8_t>& out
      ) noexcept
        : mOut(out)
      {}

      void Varint(
        std::uint32_t value
      )
      {
        while (value >= 0x80u) {
          mOut.push_back(static_cast<std::uint8_t>(value | 0x80u));
          value >>= 7;
        }
        mOut.push_back(static_cast<std::uint8_t>(value));
      }
      void Byte(
        const std::uint8_t value
      )
      {
        mOut.push_back(value);
      }
      void Float(
        const float value
      )
      {
        const std::uint32_t bits = FloatToWire(value);
        for (int shift = 0; shift < 32; shift += 8) {
          mOut.push_back(static_cast<std::uint8_t>(bits >> shift));
        }
      }
      void Floats(
        const std::array<float, 3>& values
      )
      {
        for (const float value : values) {
          Float(value);
        }
      }

    private:
      std::vector<std::uint8_t>& mOut;
    };

    class CReader
    {
    public:
      explicit CReader(
        const std::span<const std::uint8_t> bytes
      ) noexcept
        : mBytes(bytes)
      {}

      [[nodiscard]] bool Ok() const noexcept
      {
        return mOk;
      }
      [[nodiscard]] bool AtEnd() const noexcept
      {
        return mAt >= mBytes.size();
      }
      std::uint8_t Byte() noexcept
      {
        if (mAt >= mBytes.size()) {
          mOk = false;
          return 0u;
        }
        return mBytes[mAt++];
      }
      std::uint32_t Varint() noexcept
      {
        std::uint32_t value = 0;
        for (int shift = 0; shift < 35; shift += 7) {
          const std::uint8_t byte = Byte();
          if (!mOk) {
            return 0u;
          }
          value |= static_cast<std::uint32_t>(byte & 0x7Fu) << shift;
          if ((byte & 0x80u) == 0u) {
            return value;
          }
        }
        mOk = false;
        return 0u;
      }
      std::uint32_t Count() noexcept
      {
        const std::uint32_t count = Varint();
        if (count > kMaxCount || count > mBytes.size() - (mAt < mBytes.size() ? mAt : mBytes.size())) {
          mOk = false; // every entry takes a byte at least
          return 0u;
        }
        return count;
      }
      float Float() noexcept
      {
        std::uint32_t bits = 0;
        for (int shift = 0; shift < 32; shift += 8) {
          bits |= static_cast<std::uint32_t>(Byte()) << shift;
        }
        return FloatFromWire(bits);
      }
      void Floats(
        std::array<float, 3>& values
      ) noexcept
      {
        for (float& value : values) {
          value = Float();
        }
      }

    private:
      std::span<const std::uint8_t> mBytes;
      std::size_t mAt = 0;
      bool mOk = true;
    };
  } // namespace

  void EncodeDecalLane(
    const SDecalLane& lane,
    std::vector<std::uint8_t>& out,
    CClientTables* const tables
  )
  {
    if (lane.Empty()) {
      return;
    }
    const auto name = [tables](const std::uint32_t id) {
      return tables != nullptr ? tables->Name(id) : id;
    };
    CWriter writer(out);
    writer.Varint(lane.whole ? kWhole : 0u);
    writer.Varint(static_cast<std::uint32_t>(lane.removed.size()));
    for (const std::uint32_t object : lane.removed) {
      writer.Varint(object);
    }
    writer.Varint(static_cast<std::uint32_t>(lane.added.size()));
    for (const SDecalRecord& decal : lane.added) {
      writer.Varint(decal.object);
      writer.Floats(decal.position);
      writer.Floats(decal.size);
      writer.Floats(decal.rotation);
      writer.Varint(name(decal.texture1));
      writer.Varint(name(decal.texture2));
      writer.Varint(name(decal.type));
      writer.Byte(decal.splat ? 1u : 0u);
      writer.Float(decal.lod);
      writer.Varint(decal.startTick);
      writer.Varint(decal.army);
      writer.Varint(decal.fidelity);
    }
  }

  bool DecodeDecalLane(
    const std::span<const std::uint8_t> bytes,
    SDecalLane& out
  )
  {
    out = SDecalLane{};
    if (bytes.empty()) {
      return true;
    }
    CReader reader(bytes);
    const std::uint32_t flags = reader.Varint();
    if (!reader.Ok() || (flags & ~kWhole) != 0u) {
      return false;
    }
    out.whole = (flags & kWhole) != 0u;
    const std::uint32_t removed = reader.Count();
    out.removed.reserve(removed);
    for (std::uint32_t i = 0; i < removed && reader.Ok(); ++i) {
      out.removed.push_back(reader.Varint());
    }
    const std::uint32_t added = reader.Count();
    out.added.reserve(added);
    for (std::uint32_t i = 0; i < added && reader.Ok(); ++i) {
      SDecalRecord& decal = out.added.emplace_back();
      decal.object = reader.Varint();
      reader.Floats(decal.position);
      reader.Floats(decal.size);
      reader.Floats(decal.rotation);
      decal.texture1 = reader.Varint();
      decal.texture2 = reader.Varint();
      decal.type = reader.Varint();
      const std::uint8_t splat = reader.Byte();
      decal.splat = splat != 0u;
      decal.lod = reader.Float();
      decal.startTick = reader.Varint();
      decal.army = reader.Varint();
      decal.fidelity = reader.Varint();
      if (splat > 1u) {
        return false;
      }
    }
    return reader.Ok() && reader.AtEnd();
  }

  void EncodeSoundLane(
    const SSoundLane& lane,
    std::vector<std::uint8_t>& out,
    CClientTables* const tables
  )
  {
    if (lane.Empty()) {
      return;
    }
    const auto soundId = [tables](const std::uint32_t id) {
      return tables != nullptr ? tables->Sound(id) : id;
    };
    CWriter writer(out);
    writer.Varint(lane.whole ? kWhole : 0u);
    writer.Varint(static_cast<std::uint32_t>(lane.oneShots.size()));
    for (const SOneShotSound& sound : lane.oneShots) {
      writer.Varint(soundId(sound.sound));
      writer.Floats(sound.position);
      writer.Varint(sound.layer);
    }
    writer.Varint(static_cast<std::uint32_t>(lane.loopStarts.size()));
    for (const SLoopStart& start : lane.loopStarts) {
      writer.Varint(start.loop);
      writer.Varint(soundId(start.sound));
    }
    writer.Varint(static_cast<std::uint32_t>(lane.loopStops.size()));
    for (const std::uint32_t loop : lane.loopStops) {
      writer.Varint(loop);
    }
  }

  bool DecodeSoundLane(
    const std::span<const std::uint8_t> bytes,
    SSoundLane& out
  )
  {
    out = SSoundLane{};
    if (bytes.empty()) {
      return true;
    }
    CReader reader(bytes);
    const std::uint32_t flags = reader.Varint();
    if (!reader.Ok() || (flags & ~kWhole) != 0u) {
      return false;
    }
    out.whole = (flags & kWhole) != 0u;
    const std::uint32_t oneShots = reader.Count();
    out.oneShots.reserve(oneShots);
    for (std::uint32_t i = 0; i < oneShots && reader.Ok(); ++i) {
      SOneShotSound& sound = out.oneShots.emplace_back();
      sound.sound = reader.Varint();
      reader.Floats(sound.position);
      sound.layer = reader.Varint();
    }
    const std::uint32_t starts = reader.Count();
    out.loopStarts.reserve(starts);
    for (std::uint32_t i = 0; i < starts && reader.Ok(); ++i) {
      SLoopStart& start = out.loopStarts.emplace_back();
      start.loop = reader.Varint();
      start.sound = reader.Varint();
    }
    const std::uint32_t stops = reader.Count();
    out.loopStops.reserve(stops);
    for (std::uint32_t i = 0; i < stops && reader.Ok(); ++i) {
      out.loopStops.push_back(reader.Varint());
    }
    return reader.Ok() && reader.AtEnd();
  }

  void CDecalRoutes::Beat(
    const std::span<const SLiveDecal> live,
    const std::uint32_t armies,
    const std::uint32_t wholeArmies,
    std::array<SDecalLane, kArmies>& lanes
  )
  {
    for (std::size_t army = 0; army < kArmies; ++army) {
      SDecalLane& lane = lanes[army];
      lane = SDecalLane{};
      const std::uint32_t bit = std::uint32_t{1} << army;
      std::vector<SSent>& sent = mSent[army];
      if ((armies & bit) == 0u) {
        sent.clear();
        continue;
      }
      // A whole lane lists what the client is to hold, under the numbers it has already where it was sent some.
      lane.whole = (wholeArmies & bit) != 0u;
      const auto add = [&lane](const SLiveDecal& decal, const std::uint32_t number) {
        lane.added.push_back(*decal.record);
        lane.added.back().object = number;
      };
      mScratch.clear();
      std::size_t held = 0;
      std::size_t now = 0;
      while (held < sent.size() || now < live.size()) {
        if (now < live.size() && (live[now].armies & bit) == 0u) {
          ++now; // not this army's: if held, it goes when the walk passes its id below
          continue;
        }
        if (now == live.size() || (held < sent.size() && sent[held].object < live[now].object)) {
          lane.removed.push_back(sent[held].number);
          ++held;
        } else if (held == sent.size() || live[now].object < sent[held].object) {
          const std::uint32_t number = ++mLastNumber[army];
          add(live[now], number);
          mScratch.push_back({live[now].object, live[now].created, number});
          ++now;
        } else {
          if (sent[held].created == live[now].created) {
            mScratch.push_back(sent[held]);
            if (lane.whole) {
              add(live[now], sent[held].number);
            }
          } else {
            lane.removed.push_back(sent[held].number); // another decal under that id: added next beat
          }
          ++held;
          ++now;
        }
      }
      if (lane.whole) {
        lane.removed.clear(); // what isn't listed goes
      }
      sent.swap(mScratch);
    }
  }

  void CDecalLaneReceiver::Apply(
    const SDecalLane& lane,
    std::vector<std::uint32_t>& removed,
    std::vector<const SDecalRecord*>& added
  )
  {
    if (lane.whole) {
      std::unordered_map<std::uint32_t, bool> keep;
      for (const SDecalRecord& decal : lane.added) {
        keep.emplace(decal.object, true);
      }
      for (const auto& [object, unused] : mHeld) {
        if (!keep.contains(object)) {
          removed.push_back(object);
        }
      }
      for (const SDecalRecord& decal : lane.added) {
        if (!mHeld.contains(decal.object)) {
          added.push_back(&decal); // one it holds already stays as it is
        }
      }
      mHeld.swap(keep);
      return;
    }
    for (const std::uint32_t object : lane.removed) {
      if (mHeld.erase(object) != 0u) {
        removed.push_back(object);
      }
    }
    for (const SDecalRecord& decal : lane.added) {
      if (mHeld.emplace(decal.object, true).second) {
        added.push_back(&decal);
      }
    }
  }
} // namespace scfa::remote::wire
