// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/BotTeamView.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "headless/BotObsText.h"
#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/Stream.h"
#include "lua/LuaObject.h"
#include "lua/LuaTableIterator.h"
#include "moho/math/GridPos.h"
#include "moho/sim/SSTIArmyVariableData.h"
#include "moho/sim/SimDriver.h"
#include "platform/NumberText.h"

// Added in our engine implementation, server mode: see BotTeamView.h.

namespace scfa::headless
{
  namespace
  {
    constexpr std::uint8_t kVision = 0; // wire::SGridSlot::kind
    constexpr std::uint8_t kWater = 1;
    constexpr const char* kPictureNames[remote::client::CGridSnapshots::kAllKinds] =
      {"vision", "water", "radar", "sonar", "omni"};
    constexpr std::uint32_t kPropKind = 2u; // top 4 bits of a prop's id
    constexpr int kStartBeats = 10;         // the map's own props, and those its script adds as the game starts

    /**
     * A Lua position's x and z; false for anything else.
     */
    [[nodiscard]] bool ReadPlace(
      const LuaPlus::LuaObject& place,
      SBotPlace& out
    )
    {
      if (!place.IsTable()) {
        return false;
      }
      const LuaPlus::LuaObject x = place.GetByIndex(1);
      const LuaPlus::LuaObject y = place.GetByIndex(2);
      const LuaPlus::LuaObject z = place.GetByIndex(3);
      if (!x.IsNumber() || !y.IsNumber() || !z.IsNumber()) {
        return false;
      }
      out = {static_cast<float>(x.GetNumber()), static_cast<float>(y.GetNumber()), static_cast<float>(z.GetNumber())};
      return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
    }

    void AppendPlace(
      std::string& out,
      const SBotPlace& place
    )
    {
      AppendFloat(out, place.x);
      out += ',';
      AppendFloat(out, place.z);
    }

    /**
     * Adds `,"key":<open>items<close>` when there are items, and empties them.
     */
    void TakeList(
      std::string& line,
      const char* const key,
      std::string& items
    )
    {
      if (!items.empty()) {
        line += ",\"";
        line += key;
        line += "\":[" + items + ']';
        items.clear();
      }
    }
  } // namespace

  CBotTeamView::CBotTeamView(
    const int army,
    const int every
  )
    : mArmy(army)
    , mGrids(static_cast<std::uint32_t>(std::max(every, 1)), remote::client::CGridSnapshots::kAllKinds)
    , mLuaState(new LuaPlus::LuaState(LuaPlus::LuaState::LIB_BASE))
  {}

  CBotTeamView::~CBotTeamView() = default;

  void CBotTeamView::Install()
  {
    mGrids.Install();
  }

  void CBotTeamView::Uninstall()
  {
    mGrids.Uninstall();
  }

  bool CBotTeamView::OnTeam(
    const int army
  ) const noexcept
  {
    return army >= 0 && static_cast<std::size_t>(army) < mTeam.size() && mTeam[static_cast<std::size_t>(army)];
  }

  const SBotPlace* CBotTeamView::PropPlace(
    const std::uint32_t id
  ) const noexcept
  {
    const auto found = mPlaces.find(id);
    return found != mPlaces.end() ? &found->second : nullptr;
  }

  void CBotTeamView::OnPacket(
    const moho::SSyncData& packet
  )
  {
    TakeArmies(packet);
    for (const moho::SEntityVariableUpdateEntry& update : packet.mEntityUpdates) {
      const auto id = static_cast<std::uint32_t>(update.mEntityId);
      if (id >> 28u != kPropKind) {
        continue;
      }
      const moho::math::Vector3f& position = update.mVariableData.mCurTransform.pos_;
      mPlaces[id] = {position.x, position.y, position.z};
      if (update.mVariableData.UsesUnderwaterReconGrid()) {
        mUnderwater.insert(id);
      } else {
        mUnderwater.erase(id);
      }
    }
    TakeSync(packet);
  }

  void CBotTeamView::TakeArmies(
    const moho::SSyncData& packet
  )
  {
    if (static_cast<std::size_t>(mArmy) >= packet.mArmyUpdates.size()) {
      return;
    }
    // Never the script's scores: in a replay it sends everyone's, where a player in the game got the allies' only.
    const moho::BVIntSet& allies = packet.mArmyUpdates[static_cast<std::size_t>(mArmy)].mAllies;
    mTeam.assign(packet.mArmyUpdates.size(), false);
    mAllies.clear();
    mOut.clear();
    for (std::size_t index = 0; index < packet.mArmyUpdates.size(); ++index) {
      const moho::SSTIArmyVariableData& army = packet.mArmyUpdates[index];
      const bool own = index == static_cast<std::size_t>(mArmy);
      mTeam[index] = own || allies.Contains(static_cast<unsigned int>(index));
      if (mTeam[index] && !own) {
        AppendEconomy(mAllies[static_cast<int>(index)], army.mEconomyTotals);
      }
      if (army.mIsOutOfGame != 0u) {
        mOut += (mOut.empty() ? "" : ",") + std::to_string(index);
      }
    }
  }

  void CBotTeamView::TakeSync(
    const moho::SSyncData& packet
  )
  {
    if (packet.mStream == nullptr) {
      return;
    }
    (void)packet.mStream->VirtSeek(scfa::Stream::ModeReceive, scfa::Stream::OriginBegin, 0);
    {
      scfa::BinaryReader reader(packet.mStream);
      LuaPlus::LuaObject sync;
      sync.SCR_FromLocalByteStream(sync, mLuaState.get(), &reader);
      if (sync.IsTable()) {
        TakeProps(sync["Reclaim"], packet.mCurBeat);
        TakeAlerts(sync);
      }
    }
    // The runner's own readers start at the beginning too.
    (void)packet.mStream->VirtSeek(scfa::Stream::ModeReceive, scfa::Stream::OriginBegin, 0);
  }

  /**
   * {entity id: {mass, position} | false}: what the script's reclaim labels are made of.
   */
  void CBotTeamView::TakeProps(
    const LuaPlus::LuaObject& reclaim,
    const int beat
  )
  {
    if (!reclaim.IsTable()) {
      return;
    }
    for (LuaPlus::LuaTableIterator it(reclaim, 1); !it.m_isDone; it.Next()) {
      const LuaPlus::LuaObject& key = it.GetKey();
      std::uint32_t id = 0;
      if (key.IsString()) {
        id = platform::ReadUnsigned(key.GetString());
      } else if (key.IsNumber()) {
        id = static_cast<std::uint32_t>(key.GetNumber());
      }
      if (id == 0u) {
        continue;
      }
      const LuaPlus::LuaObject& value = it.GetValue();
      SBotPlace place;
      const LuaPlus::LuaObject massValue = value.IsTable() ? value["mass"] : LuaPlus::LuaObject();
      const float mass = massValue.IsNumber() ? static_cast<float>(massValue.GetNumber()) : NAN;
      if (!std::isfinite(mass) || !ReadPlace(value["position"], place)) {
        mProps.erase(id);
        continue;
      }
      const auto [at, isNew] = mProps.try_emplace(id);
      SProp& prop = at->second;
      mPropsAll += isNew ? 1u : 0u;
      prop.place = place;
      prop.mass = mass;
      prop.fromStart = prop.fromStart || beat <= kStartBeats;
      prop.underwater = mUnderwater.contains(id);
    }
  }

  void CBotTeamView::TakeAlerts(
    const LuaPlus::LuaObject& sync
  )
  {
    const LuaPlus::LuaObject launches = sync["NukeLaunchData"];
    for (int i = 1; launches.IsTable() && launches.GetByIndex(i).IsTable(); ++i) {
      const LuaPlus::LuaObject launch = launches.GetByIndex(i);
      if (!launch["army"].IsNumber()) {
        continue;
      }
      const int army = static_cast<int>(launch["army"].GetNumber());
      mNukes += (mNukes.empty() ? "[" : ",[") + std::to_string(army);
      SBotPlace target;
      if (OnTeam(army) && ReadPlace(launch["location"], target)) {
        mNukes += ',';
        AppendPlace(mNukes, target);
      }
      mNukes += ']';
    }

    const LuaPlus::LuaObject pings = sync["Ping"];
    for (int i = 1; pings.IsTable() && pings.GetByIndex(i).IsTable(); ++i) {
      const LuaPlus::LuaObject ping = pings.GetByIndex(i);
      SBotPlace place;
      // With an action it moves, renames or removes a marker; without one it is a new ping.
      if (!ping["Action"].IsNil() || !ping["Owner"].IsNumber() || !ReadPlace(ping["Location"], place)) {
        continue;
      }
      const int army = static_cast<int>(ping["Owner"].GetNumber());
      if (army == mArmy || !OnTeam(army)) {
        continue;
      }
      mPings += (mPings.empty() ? "[" : ",[") + std::to_string(army) + ',';
      const LuaPlus::LuaObject type = ping["Type"];
      AppendEscaped(mPings, type.IsString() ? type.GetString() : "");
      mPings += ',';
      AppendPlace(mPings, place);
      mPings += ']';
    }
  }

  bool CBotTeamView::CoversAny(
    const std::uint8_t kind,
    const SCellRange columns,
    const SCellRange rows
  ) const noexcept
  {
    for (const remote::wire::SGridSlot& slot : mSight) {
      if (slot.kind != kind) {
        continue;
      }
      for (std::uint32_t z = rows.from; z < std::min(rows.to, slot.bits.height); ++z) {
        for (std::uint32_t x = columns.from; x < std::min(columns.to, slot.bits.width); ++x) {
          if (slot.bits.cells[static_cast<std::size_t>(z) * slot.bits.width + x] != 0u) {
            return true;
          }
        }
      }
    }
    return false;
  }

  CBotTeamView::SCellRange CBotTeamView::CellsOf(
    const std::uint32_t part,
    const std::uint32_t cells
  ) noexcept
  {
    // Rounded outwards: a grid the picture doesn't divide has cells in two parts.
    return {part * cells / kPictureCells, ((part + 1u) * cells + kPictureCells - 1u) / kPictureCells};
  }

  bool CBotTeamView::Sees(
    const SProp& prop
  ) const
  {
    // A water cell is twice as wide as a vision cell, so each grid is asked by its own cell size.
    for (const remote::wire::SGridSlot& slot : mSight) {
      if (slot.kind != (prop.underwater ? kWater : kVision) || slot.gridSize == 0u) {
        continue;
      }
      moho::math::Vector3f position{prop.place.x, prop.place.y, prop.place.z};
      const moho::GridPos cell(&position, static_cast<int>(slot.gridSize));
      if (
        cell.x >= 0 && cell.z >= 0 && static_cast<std::uint32_t>(cell.x) < slot.bits.width &&
        static_cast<std::uint32_t>(cell.z) < slot.bits.height &&
        slot.bits.cells[static_cast<std::size_t>(cell.z) * slot.bits.width + static_cast<std::size_t>(cell.x)] != 0u
      ) {
        return true;
      }
    }
    return false;
  }

  void CBotTeamView::AppendProps(
    std::string& line
  )
  {
    std::string gone;
    for (auto known = mKnown.begin(); known != mKnown.end();) {
      const auto now = mProps.find(known->first);
      const bool there = now != mProps.end() && now->second.place == known->second.place;
      if (there || !Sees(known->second)) {
        ++known;
        continue;
      }
      gone += (gone.empty() ? "" : ",") + std::to_string(known->first);
      known = mKnown.erase(known);
      ++mPropsGone;
    }

    std::string add;
    for (const auto& [id, prop] : mProps) {
      const auto known = mKnown.find(id);
      if (known != mKnown.end() && known->second.place == prop.place && known->second.mass == prop.mass) {
        continue;
      }
      const bool knownFromStart = known == mKnown.end() && prop.fromStart && !mStartWritten;
      if (!knownFromStart && !Sees(prop)) {
        continue;
      }
      mPropsKnown += known == mKnown.end() ? 1u : 0u;
      mKnown[id] = prop;
      add += (add.empty() ? "[" : ",[") + std::to_string(id) + ',';
      AppendPlace(add, prop.place);
      add += ',';
      AppendFloat(add, prop.mass);
      add += prop.underwater ? ",1]" : "]";
    }

    if (!add.empty() || !gone.empty()) {
      line += ",\"props\":{";
      line += add.empty() ? "" : "\"add\":[" + add + ']';
      line += !add.empty() && !gone.empty() ? "," : "";
      line += gone.empty() ? "" : "\"gone\":[" + gone + ']';
      line += '}';
    }
  }

  void CBotTeamView::AppendTeam(
    std::string& line
  )
  {
    std::string team;
    for (std::size_t index = 0; index < mTeam.size(); ++index) {
      if (mTeam[index]) {
        team += (team.empty() ? "" : ",") + std::to_string(index);
      }
    }
    if (team != mTeamWritten) {
      line += ",\"team\":[" + team + ']';
      mTeamWritten = std::move(team);
    }
  }

  void CBotTeamView::AppendPictures(
    std::string& line
  )
  {
    bool fog = false;
    for (std::uint8_t kind = 0; kind < mPictures.size(); ++kind) {
      const auto own = std::find_if(mSight.begin(), mSight.end(), [this, kind](const remote::wire::SGridSlot& slot) {
        return slot.kind == kind && slot.army == mArmy;
      });
      if (own == mSight.end()) {
        continue;
      }
      fog = fog || kind == kVision;
      std::string picture;
      picture.reserve(kPictureCells * kPictureCells / 4u);
      for (std::uint32_t row = 0; row < kPictureCells; ++row) {
        for (std::uint32_t column = 0; column < kPictureCells; column += 4u) {
          std::uint32_t digit = 0;
          for (std::uint32_t bit = 0; bit < 4u; ++bit) {
            const bool covered =
              CoversAny(kind, CellsOf(column + bit, own->bits.width), CellsOf(row, own->bits.height));
            digit = digit * 2u + (covered ? 1u : 0u);
          }
          picture += "0123456789abcdef"[digit];
        }
      }
      if (!mSizeWritten) {
        line += ",\"size\":[" + std::to_string(own->bits.width * own->gridSize) + ',' +
          std::to_string(own->bits.height * own->gridSize) + ']';
        mSizeWritten = true;
      }
      if (picture != mPictures[kind]) {
        line += ",\"";
        line += kPictureNames[kind];
        line += "\":\"" + picture + '"';
        mPictures[kind] = std::move(picture);
      }
    }
    // The sim keeps no vision grid when the game has no fog of war.
    if (!fog && !mSight.empty() && !mFogWritten) {
      line += ",\"fog\":false";
      mFogWritten = true;
    }
  }

  void CBotTeamView::AppendSample(
    const int beat,
    std::string& line
  )
  {
    std::vector<remote::wire::SGridSlot> sight;
    AppendSample(beat, mGrids.Take(static_cast<std::uint32_t>(beat), sight) ? &sight : nullptr, line);
  }

  void CBotTeamView::AppendSample(
    const int beat,
    const std::vector<remote::wire::SGridSlot>* const sight,
    std::string& line
  )
  {
    mSamplesWithoutSight += sight == nullptr ? 1u : 0u;
    mSight = sight != nullptr ? *sight : std::vector<remote::wire::SGridSlot>();
    AppendTeam(line);
    AppendProps(line);
    mStartWritten = mStartWritten || beat >= kStartBeats;
    AppendPictures(line);
    if (!mAllies.empty()) {
      line += ",\"allies\":{";
      bool first = true;
      for (const auto& [army, economy] : mAllies) {
        line += (first ? "\"" : ",\"") + std::to_string(army) + "\":" + economy;
        first = false;
      }
      line += '}';
    }
    if (!mOut.empty()) {
      line += ",\"out\":[" + mOut + ']';
    }
    TakeList(line, "nuke", mNukes);
    TakeList(line, "pings", mPings);
  }

  std::string CBotTeamView::Summary() const
  {
    return std::to_string(mPropsKnown) + " props seen of " + std::to_string(mPropsAll) + ", " +
      std::to_string(mPropsGone) + " seen gone, " + std::to_string(mSamplesWithoutSight) + " samples without sight";
  }
} // namespace scfa::headless
