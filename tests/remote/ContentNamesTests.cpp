// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "moho/sim/SimDriver.h"
#include "remote/ContentCheck.h"
#include "remote/client/SyncRebuilder.h"
#include "remote/net/GameLinks.h"
#include "remote/wire/EntityFrame.h"
#include "remote/wire/OrdinalTable.h"

// Added in our engine implementation: the server's content tables by name (`ContentNames`), which a client whose game
// data differs reads the views' blueprint and mesh ordinals through, and units the client has no blueprint for.

namespace
{
  using scfa::remote::wire::COrdinalTable;
  using scfa::remote::wire::SContentTables;

  SContentTables Tables(
    const std::vector<std::string>& blueprints,
    const std::vector<std::string>& meshes
  )
  {
    SContentTables tables;
    tables.blueprints = COrdinalTable::Build(blueprints);
    tables.meshes = COrdinalTable::Build(meshes);
    tables.sounds = COrdinalTable::Build({});
    return tables;
  }
} // namespace

TEST(
  ContentNames,
  TheServersOrdinalsAreReadByNameWhenTheClientsDataDiffers
)
{
  const SContentTables server = Tables(
    {"/props/defaultwreckage/defaultwreckage_prop.bp", "uab0101", "uab1101", "uab1103", "ual0001"},
    {"/units/uab0101/uab0101_mesh", "/units/uab1101/uab1101_mesh", "/units/uab1101/uab1101_mesh_wreck"}
  );
  // A newer game data with one blueprint more, sorting before the server's units: every unit's ordinal moves.
  const SContentTables client = Tables(
    {"/props/defaultwreckage/defaultwreckage_prop.bp", "uaa0001", "uab0101", "uab1101", "uab1103", "ual0001"},
    {"/units/uaa0001/uaa0001_mesh", "/units/uab0101/uab0101_mesh", "/units/uab1101/uab1101_mesh"}
  );
  ASSERT_NE(client.blueprints.Ordinal("uab1101"), server.blueprints.Ordinal("uab1101"));

  const std::vector<std::uint8_t> message = scfa::remote::EncodeContentNames(server);
  EXPECT_EQ(message[0], static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::ContentNames));
  SContentTables back;
  ASSERT_TRUE(scfa::remote::DecodeContentNames(message, back));
  EXPECT_EQ(back.Hash(), server.Hash());
  ASSERT_EQ(back.blueprints.Size(), server.blueprints.Size());
  for (std::uint32_t i = 0; i < server.blueprints.Size(); ++i) {
    EXPECT_EQ(back.blueprints.Name(i), server.blueprints.Name(i));
  }
  for (std::uint32_t i = 0; i < server.meshes.Size(); ++i) {
    EXPECT_EQ(back.meshes.Name(i), server.meshes.Name(i));
  }
  // What `ResolveBlueprints` does with them: each of the client's names to the server's ordinal, or none.
  EXPECT_EQ(back.blueprints.Ordinal("uab1101"), server.blueprints.Ordinal("uab1101"));
  EXPECT_EQ(back.blueprints.Ordinal("uaa0001"), COrdinalTable::kNone);
  EXPECT_EQ(back.meshes.Ordinal("/units/uab1101/uab1101_mesh_wreck"), 2u);

  // Shared prefixes are sent once: smaller than the names in full.
  std::size_t full = 0;
  for (std::uint32_t i = 0; i < server.blueprints.Size(); ++i) {
    full += server.blueprints.Name(i).size();
  }
  for (std::uint32_t i = 0; i < server.meshes.Size(); ++i) {
    full += server.meshes.Name(i).size();
  }
  EXPECT_LT(message.size(), full);

  // Empty tables travel too.
  ASSERT_TRUE(scfa::remote::DecodeContentNames(scfa::remote::EncodeContentNames(Tables({}, {})), back));
  EXPECT_EQ(back.blueprints.Size(), 0u);
}

TEST(
  ContentNames,
  AMessageThatIsCutShortOrOutOfOrderIsRefused
)
{
  const SContentTables server = Tables({"uab0101", "uab1101"}, {"/units/uab0101/uab0101_mesh"});
  const std::vector<std::uint8_t> message = scfa::remote::EncodeContentNames(server);
  SContentTables back;
  for (std::size_t size = 0; size < message.size(); ++size) {
    EXPECT_FALSE(scfa::remote::DecodeContentNames(std::span<const std::uint8_t>(message).first(size), back)) << size;
  }
  std::vector<std::uint8_t> longer = message;
  longer.push_back(0u);
  EXPECT_FALSE(scfa::remote::DecodeContentNames(longer, back));
  std::vector<std::uint8_t> other = message;
  other[0] = static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::ContentReport);
  EXPECT_FALSE(scfa::remote::DecodeContentNames(other, back));

  const auto kind = static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::ContentNames);
  // "b" then "a": a table built from them would sort them, and every ordinal would be another table's.
  const std::vector<std::uint8_t> unsorted = {kind, 2u, 0u, 1u, 'b', 0u, 1u, 'a', 0u};
  EXPECT_FALSE(scfa::remote::DecodeContentNames(unsorted, back));
  // A name sharing more of the one before it than that one has.
  const std::vector<std::uint8_t> overshared = {kind, 2u, 0u, 1u, 'a', 2u, 1u, 'b', 0u};
  EXPECT_FALSE(scfa::remote::DecodeContentNames(overshared, back));
  // Upper case: the tables hold names lower-cased, so it isn't the sender's table.
  const std::vector<std::uint8_t> upper = {kind, 1u, 0u, 1u, 'A', 0u};
  EXPECT_FALSE(scfa::remote::DecodeContentNames(upper, back));
  const std::vector<std::uint8_t> fine = {kind, 2u, 0u, 1u, 'a', 1u, 1u, 'b', 0u};
  ASSERT_TRUE(scfa::remote::DecodeContentNames(fine, back));
  EXPECT_EQ(back.blueprints.Name(1), "ab");
}

TEST(
  ContentNames,
  AUnitTheClientHasNoBlueprintForIsNotMade
)
{
  scfa::remote::wire::SFrameCodec codec;
  scfa::remote::client::CSyncRebuilder rebuilder(codec, {}, {});

  scfa::remote::wire::SViewFrame frame;
  frame.beat = 10;
  scfa::remote::wire::SEntityRecord unit;
  unit.id = 0x00100001u;
  unit.isUnit = true;
  unit.blueprint = 7u; // past the client's (empty) table: a blueprint its rules don't have
  frame.entities.push_back(unit);
  scfa::remote::wire::SEntityRecord prop;
  prop.id = 0x20000001u;
  prop.isUnit = false;
  frame.entities.push_back(prop);

  moho::SSyncData first;
  ASSERT_TRUE(rebuilder.ApplyFrame(frame, 0u, first));
  EXPECT_TRUE(first.mNewUnits.empty());
  ASSERT_EQ(first.mNewEntities.size(), 1u);
  EXPECT_EQ(static_cast<std::uint32_t>(first.mNewEntities[0].mEntityId), prop.id);
  EXPECT_EQ(rebuilder.Stats().unitsWithoutBlueprint, 1u);

  // It moves and later leaves: no update and no removal names it, as the session never made it.
  frame.beat = 11;
  frame.entities[0].position[0] += 40u;
  moho::SSyncData second;
  ASSERT_TRUE(rebuilder.ApplyFrame(frame, 0u, second));
  EXPECT_TRUE(second.mNewUnits.empty());
  EXPECT_EQ(rebuilder.Stats().unitsWithoutBlueprint, 1u); // not tried again each beat it moves
  for (const moho::SEntityVariableUpdateEntry& update : second.mEntityUpdates) {
    EXPECT_NE(static_cast<std::uint32_t>(update.mEntityId), unit.id);
  }
  EXPECT_TRUE(second.mUnitUpdates.empty());
  frame.beat = 12;
  frame.entities.erase(frame.entities.begin());
  moho::SSyncData third;
  ASSERT_TRUE(rebuilder.ApplyFrame(frame, 0u, third));
  for (const moho::EntId id : third.mDeleteIds) {
    EXPECT_NE(static_cast<std::uint32_t>(id), unit.id);
  }
}

/**
 * A tree that stands gets no updates while the others around it change; one that moved gets one more the beat after, so
 * the screen doesn't go on sliding it, and then none. The caller's frame gives its storage back each time.
 */
TEST(
  ContentNames,
  OnlyWhatMovedOrStoppedIsUpdated
)
{
  scfa::remote::wire::SFrameCodec codec;
  scfa::remote::client::CSyncRebuilder rebuilder(codec, {}, {});
  constexpr std::uint32_t kFirst = 0x20000001u;
  constexpr std::uint32_t kTrees = 50u;
  const auto frameAt = [&](const std::uint32_t beat, const std::uint32_t moved) {
    scfa::remote::wire::SViewFrame frame;
    frame.frameId = beat;
    frame.beat = beat;
    for (std::uint32_t i = 0; i < kTrees; ++i) {
      scfa::remote::wire::SEntityRecord tree;
      tree.id = kFirst + i;
      tree.health = 10.0f;
      tree.position = {1000u + 100u * i, 200u, 3000u};
      if (i == 7u) {
        tree.position[0] += 50u * moved;
      }
      frame.entities.push_back(tree);
    }
    return frame;
  };
  const auto updated = [](const moho::SSyncData& packet) {
    std::vector<std::uint32_t> ids;
    for (const moho::SEntityVariableUpdateEntry& update : packet.mEntityUpdates) {
      ids.push_back(static_cast<std::uint32_t>(update.mEntityId));
    }
    return ids;
  };

  scfa::remote::wire::SViewFrame frame = frameAt(1u, 0u);
  moho::SSyncData first;
  ASSERT_TRUE(rebuilder.SwapInFrame(frame, 0u, first));
  EXPECT_EQ(first.mNewEntities.size(), kTrees);
  EXPECT_EQ(updated(first).size(), kTrees);
  EXPECT_TRUE(frame.entities.empty()); // nothing was shown before

  frame = frameAt(2u, 0u);
  moho::SSyncData still;
  ASSERT_TRUE(rebuilder.SwapInFrame(frame, 0u, still));
  EXPECT_TRUE(updated(still).empty());
  EXPECT_TRUE(frame == frameAt(1u, 0u));

  const std::vector<std::uint32_t> mover = {kFirst + 7u};
  frame = frameAt(3u, 1u);
  moho::SSyncData moving;
  ASSERT_TRUE(rebuilder.SwapInFrame(frame, 0u, moving));
  ASSERT_EQ(updated(moving), mover);
  const moho::SSTIEntityVariableData& slid = moving.mEntityUpdates[0].mVariableData;
  EXPECT_NE(slid.mCurTransform.pos_.x, slid.mLastTransform.pos_.x);

  frame = frameAt(4u, 1u);
  moho::SSyncData stopped;
  ASSERT_TRUE(rebuilder.SwapInFrame(frame, 0u, stopped));
  ASSERT_EQ(updated(stopped), mover);
  const moho::SSTIEntityVariableData& stands = stopped.mEntityUpdates[0].mVariableData;
  EXPECT_EQ(stands.mCurTransform.pos_.x, stands.mLastTransform.pos_.x);
  EXPECT_EQ(stands.mCurTransform.pos_.x, slid.mCurTransform.pos_.x);

  frame = frameAt(5u, 1u);
  moho::SSyncData after;
  ASSERT_TRUE(rebuilder.SwapInFrame(frame, 0u, after));
  EXPECT_TRUE(updated(after).empty());

  // It leaves: a removal, and the ones around it stay as they are.
  frame = frameAt(6u, 1u);
  frame.entities.erase(frame.entities.begin() + 7);
  moho::SSyncData gone;
  ASSERT_TRUE(rebuilder.SwapInFrame(frame, 0u, gone));
  EXPECT_TRUE(updated(gone).empty());
  ASSERT_EQ(gone.mDeleteIds.size(), 1u);
  EXPECT_EQ(static_cast<std::uint32_t>(gone.mDeleteIds[0]), mover[0]);
}
