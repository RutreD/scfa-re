// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What a view's client gets of a contact its army never saw (src/remote/UnknownContacts.h): a stand-in's blueprint, one
// for all units that look alike while unknown, none of what the blip knows besides, and a new view id once the army has
// seen the unit (src/remote/ViewIdMap.h).

#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

#include "moho/ai/IAiReconDB.h"
#include "moho/entity/SSTIEntityVariableData.h"
#include "remote/UnknownContacts.h"
#include "remote/ViewIdMap.h"
#include "remote/wire/EntityFrame.h"
#include "remote/wire/OrdinalTable.h"

namespace
{
  using scfa::remote::CContactStandIns;
  using scfa::remote::CViewIdMap;
  using scfa::remote::HideUnknownContact;
  using scfa::remote::SUnknownLook;
  using scfa::remote::ViewMayKnow;
  using scfa::remote::wire::COrdinalTable;
  using scfa::remote::wire::SEntityRecord;
  using scfa::remote::wire::SUnitDetail;

  constexpr std::uint32_t kNone = COrdinalTable::kNone;

  constexpr std::uint32_t Blip(
    const std::uint32_t army,
    const std::uint32_t serial
  )
  {
    return 0x30000000u | (army << 20u) | serial;
  }

  /**
   * The view id the client gets `simId` under.
   */
  std::uint32_t ViewId(
    CViewIdMap& map,
    const std::uint32_t simId
  )
  {
    SEntityRecord record;
    record.id = simId;
    map.TranslateRecord(record, [](std::uint32_t) {
      return true;
    });
    return record.id;
  }

  SEntityRecord Contact(
    const std::uint32_t id,
    const std::uint32_t blueprint,
    const int flags
  )
  {
    SEntityRecord record;
    record.id = id;
    record.isUnit = true;
    record.blueprint = blueprint;
    SUnitDetail detail;
    detail.reconFlags = static_cast<decltype(detail.reconFlags)>(flags);
    (void)record.unit.detail.Assign(detail);
    return record;
  }
} // namespace

TEST(
  UnknownContacts,
  UnitsThatLookAlikeShareOneStandIn
)
{
  CContactStandIns standIns;
  EXPECT_FALSE(standIns.Built());
  EXPECT_EQ(standIns.For(3u), kNone);
  const std::vector<SUnknownLook> looks = {
    {.blueprint = 2u, .mobile = true, .icon = true, .pickable = true, .ordinary = false}, // a commander
    {.blueprint = 9u, .mobile = true, .icon = true, .pickable = true, .ordinary = true},
    {.blueprint = 5u, .mobile = true, .icon = true, .pickable = true, .ordinary = true},
    {.blueprint = 3u, .mobile = false, .icon = true, .pickable = true, .ordinary = true},
    {.blueprint = 7u, .mobile = false, .icon = true, .pickable = true, .ordinary = false},
    {.blueprint = 1u, .mobile = true, .icon = false, .pickable = true, .ordinary = false}, // no ordinary one like it
    {.blueprint = kNone, .mobile = true, .icon = true, .pickable = true, .ordinary = true},
  };
  standIns.Build(looks);
  EXPECT_TRUE(standIns.Built());
  for (const std::uint32_t mobile : {2u, 5u, 9u}) {
    EXPECT_EQ(standIns.For(mobile), 5u);
  }
  EXPECT_EQ(standIns.For(3u), 3u);
  EXPECT_EQ(standIns.For(7u), 3u);
  EXPECT_EQ(standIns.For(1u), 1u);
  EXPECT_FALSE(standIns.Flies(5u));
  EXPECT_FALSE(standIns.Flies(99u));
  EXPECT_EQ(standIns.For(4u), kNone); // not a unit's
  EXPECT_EQ(standIns.For(kNone), kNone);
}

TEST(
  UnknownContacts,
  ABusyAircraftHasNoSignAndABusyGroundUnitKeepsIts
)
{
  // The game hides an enemy's sign while the unit is busy, only when its blueprint can fly. The stand-in never does.
  CContactStandIns standIns;
  standIns.Build(
    std::vector<SUnknownLook>{
      {.blueprint = 1u, .mobile = true, .icon = true, .pickable = true, .ordinary = true, .flies = true},
      {.blueprint = 2u, .mobile = true, .icon = true, .pickable = true, .ordinary = false},
      {.blueprint = 3u, .mobile = true, .icon = false, .pickable = true, .ordinary = true, .flies = true},
      {.blueprint = 4u, .mobile = true, .icon = true, .pickable = true, .ordinary = true},
    }
  );
  EXPECT_EQ(standIns.For(1u), 4u);
  EXPECT_EQ(standIns.For(3u), 3u); // only aircraft look like it: no sign to keep
  const auto sign = [&standIns](const std::uint32_t blueprint, const bool busy) {
    SEntityRecord record = Contact(Blip(1, 1), blueprint, static_cast<int>(moho::RECON_Radar));
    record.unit.unitFlags = busy ? 8u : 0u;
    HideUnknownContact(record, standIns);
    const SEntityRecord once = record;
    HideUnknownContact(record, standIns);
    EXPECT_TRUE(once == record);
    return (static_cast<std::uint32_t>(record.unit.detail->reconFlags) &
            static_cast<std::uint32_t>(moho::RECON_KnownFake)) == 0u;
  };
  EXPECT_TRUE(sign(1u, false));
  EXPECT_FALSE(sign(1u, true));
  EXPECT_TRUE(sign(4u, false));
  EXPECT_TRUE(sign(4u, true));
}

TEST(
  UnknownContacts,
  AUnitAScriptShowsToEveryoneIsKnown
)
{
  SEntityRecord record = Contact(Blip(1, 7), 4u, static_cast<int>(moho::RECON_Radar));
  record.flags = static_cast<std::uint32_t>(moho::EUserEntityVisibilityMode::ReconGrid) << 2u;
  EXPECT_FALSE(ViewMayKnow(record, 1u));
  record.flags = static_cast<std::uint32_t>(moho::EUserEntityVisibilityMode::Hidden) << 2u;
  EXPECT_FALSE(ViewMayKnow(record, 1u));
  record.flags = static_cast<std::uint32_t>(moho::EUserEntityVisibilityMode::MapPlayableRect) << 2u;
  EXPECT_TRUE(ViewMayKnow(record, 1u));
}

TEST(
  UnknownContacts,
  AViewKnowsWhatItsArmySawAndItsAllies
)
{
  constexpr std::uint32_t kAllies = 0b0101u; // armies 0 and 2
  const int onRadar = static_cast<int>(moho::RECON_Radar);
  const int seenOnce = onRadar | static_cast<int>(moho::RECON_LOSEver);
  EXPECT_FALSE(ViewMayKnow(Contact(Blip(1, 7), 4u, onRadar), kAllies));
  EXPECT_FALSE(ViewMayKnow(Contact(Blip(1, 7), 4u, onRadar | static_cast<int>(moho::RECON_Omni)), kAllies));
  EXPECT_TRUE(ViewMayKnow(Contact(Blip(1, 7), 4u, seenOnce), kAllies));
  EXPECT_TRUE(ViewMayKnow(Contact(Blip(2, 7), 4u, onRadar), kAllies));
  EXPECT_FALSE(ViewMayKnow(Contact(Blip(0xFF, 7), 4u, onRadar), kAllies)); // no army's
  EXPECT_TRUE(ViewMayKnow(Contact(0x00100007u, 4u, 0), kAllies));          // a unit, not a contact
  SEntityRecord shot;
  shot.id = 0x10100007u;
  EXPECT_TRUE(ViewMayKnow(shot, kAllies));
}

TEST(
  UnknownContacts,
  RecordsOfUnknownContactsDifferInNothingButWhatTheGameShows
)
{
  CContactStandIns standIns;
  standIns.Build(
    std::vector<SUnknownLook>{
      {.blueprint = 4u, .mobile = true, .icon = true, .pickable = true, .ordinary = true},
      {.blueprint = 6u, .mobile = true, .icon = true, .pickable = true, .ordinary = false},
    }
  );
  // A scout, and a jammer's decoy of a commander with a name, its vision and sounds, at the same place.
  SEntityRecord plain = Contact(Blip(1, 1), 4u, static_cast<int>(moho::RECON_Radar));
  SEntityRecord telling = Contact(Blip(1, 1), 6u, static_cast<int>(moho::RECON_Radar));
  telling.unit.fake = 1;
  telling.appearance.mesh = 11u;
  telling.appearance.ambientSound = 12u;
  telling.appearance.rumbleSound = 13u;
  telling.appearance.underlay = 14u;
  telling.appearance.intel.front() = 26;
  telling.tickCreated = 1200u;
  telling.orientation = 77u;
  telling.maxHealth = 12000.0f;
  telling.unit.siloCounts[3] = 1u;
  telling.unit.unitStates = 5u;
  SUnitDetail detail = *telling.unit.detail;
  detail.customName = 15u;
  detail.economy[0] = 20.0f;
  detail.attributes.flags = {1u, 0u, 0u, 0u}; // a commander can't be captured
  detail.attributes.blueprint = 6u;
  (void)telling.unit.detail.Assign(detail);
  for (SEntityRecord* const record : {&plain, &telling}) {
    record->army = 1u;
    record->position = {10, 20, 30};
    record->velocity = {1, 0, -1};
    record->flags = 0x40u;
    record->unit.unitFlags = 8u;
  }
  const SEntityRecord world = telling;
  ASSERT_FALSE(plain == telling);

  HideUnknownContact(plain, standIns);
  HideUnknownContact(telling, standIns);
  EXPECT_TRUE(plain == telling);
  EXPECT_EQ(telling.blueprint, 4u);
  EXPECT_EQ(telling.id, world.id);
  EXPECT_EQ(telling.army, 1u);
  EXPECT_EQ(telling.position, world.position);
  EXPECT_EQ(telling.velocity, world.velocity);
  EXPECT_EQ(telling.flags, world.flags);
  EXPECT_EQ(telling.unit.unitFlags, 8u);
  EXPECT_EQ(telling.unit.detail->reconFlags, world.unit.detail->reconFlags);
  const SEntityRecord once = telling;
  HideUnknownContact(telling, standIns);
  EXPECT_TRUE(once == telling);
  EXPECT_EQ(world.unit.detail->customName, 15u); // the sim's own record keeps its shared detail
}

TEST(
  UnknownContacts,
  AContactSeenForTheFirstTimeGetsANewViewId
)
{
  CViewIdMap map(1u);
  map.AdvanceTo(10u);
  const std::uint32_t contact = Blip(1, 40);
  EXPECT_FALSE(map.IsUnknownContact(contact));
  EXPECT_FALSE(map.NoteContact(contact, false));
  EXPECT_TRUE(map.IsUnknownContact(contact));
  const std::uint32_t before = ViewId(map, contact);
  EXPECT_FALSE(map.NoteContact(contact, false)); // still only on radar
  EXPECT_EQ(ViewId(map, contact), before);

  EXPECT_TRUE(map.NoteContact(contact, true));
  EXPECT_FALSE(map.IsUnknownContact(contact));
  const std::uint32_t after = ViewId(map, contact);
  EXPECT_NE(after, before);
  EXPECT_FALSE(map.NoteContact(contact, true)); // once
  EXPECT_FALSE(map.NoteContact(contact, false));
  EXPECT_FALSE(map.IsUnknownContact(contact)); // what was seen stays known
  EXPECT_EQ(ViewId(map, contact), after);

  // An order on the unknown contact, given before its client had the new id, still finds it; later the old id is gone.
  std::uint32_t simId = 0;
  ASSERT_TRUE(map.EntityToSim(before, simId));
  EXPECT_EQ(simId, contact);
  ASSERT_TRUE(map.EntityToSim(after, simId));
  EXPECT_EQ(simId, contact);
  map.AdvanceTo(10u + CViewIdMap::kInboundGraceBeats);
  EXPECT_FALSE(map.EntityToSim(before, simId));
  ASSERT_TRUE(map.EntityToSim(after, simId));

  // One seen at once is never unknown, and one the sim deleted leaves nothing behind for its id's next use.
  const std::uint32_t inSight = Blip(1, 41);
  EXPECT_FALSE(map.NoteContact(inSight, true));
  EXPECT_FALSE(map.IsUnknownContact(inSight));
  map.RetireEntities(std::vector<std::uint32_t>{contact});
  EXPECT_FALSE(map.NoteContact(contact, false));
  EXPECT_TRUE(map.IsUnknownContact(contact));
}
