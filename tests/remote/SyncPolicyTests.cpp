// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The Lua Sync routing policy as a file (remote/SyncPolicy.h): the reader, the
// committed policy of each validated FAF version against the compiled table, and the routes of voice cues and chat.

#include <cstdio>
#include <string>

#include <gtest/gtest.h>

#include "remote/SyncRouting.h"

#ifndef SCFA_SYNC_POLICY_DIR
#error "SCFA_SYNC_POLICY_DIR names tools/sync-routing/policy"
#endif

namespace
{
  using scfa::remote::ESyncRoute;
  using scfa::remote::ParseSyncPolicy;
  using scfa::remote::SSyncPolicy;

  std::string ReadFile(
    const std::string& path
  )
  {
    std::string text;
    std::FILE* const file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
      return text;
    }
    char buffer[4096];
    for (std::size_t read = std::fread(buffer, 1u, sizeof(buffer), file); read != 0u;
         read = std::fread(buffer, 1u, sizeof(buffer), file)) {
      text.append(buffer, read);
    }
    std::fclose(file);
    return text;
  }
} // namespace

TEST(
  SyncPolicy,
  ReadsKeysRoutesAndVersion
)
{
  const auto policy = ParseSyncPolicy(
    "# a comment\r\n# game-version: 3840\nUnitData\tEntityOwner\tgenerated\t7\n\nScore\tScore\tspecial\t0\tnote\n"
    "Ping\tObservers\n"
  );
  ASSERT_TRUE(policy) << policy.error();
  EXPECT_EQ(policy->gameVersion, 3840);
  ASSERT_EQ(policy->rules.size(), 3u);
  EXPECT_EQ(policy->rules[0].key, "Ping"); // sorted
  EXPECT_EQ(policy->rules[0].route, ESyncRoute::Observers);
  EXPECT_EQ(policy->rules[1].key, "Score");
  EXPECT_EQ(policy->rules[1].route, ESyncRoute::Score);
  EXPECT_EQ(policy->rules[2].route, ESyncRoute::EntityOwner);
}

TEST(
  SyncPolicy,
  RefusesBadFiles
)
{
  EXPECT_FALSE(ParseSyncPolicy("UnitData\tEntityOwner\n")); // no version
  EXPECT_FALSE(ParseSyncPolicy("# game-version: 3840\nUnitData\tNoSuchRoute\n"));
  EXPECT_FALSE(ParseSyncPolicy("# game-version: 3840\nUnitData\n"));
  EXPECT_FALSE(ParseSyncPolicy("# game-version: 3840\nA\tEveryone\nA\tObservers\n"));
  EXPECT_FALSE(ParseSyncPolicy("# game-version: x\nA\tEveryone\n"));
}

TEST(
  SyncPolicy,
  RouteNamesRoundTrip
)
{
  for (const auto route :
       {ESyncRoute::Everyone,
        ESyncRoute::Reclaim,
        ESyncRoute::EntityOwner,
        ESyncRoute::EntityAllies,
        ESyncRoute::ReleasedIds,
        ESyncRoute::Score,
        ESyncRoute::ScoreAccum,
        ESyncRoute::NukeLaunch,
        ESyncRoute::Chat,
        ESyncRoute::ArmyEntries,
        ESyncRoute::Observers}) {
    ESyncRoute parsed = ESyncRoute::Everyone;
    ASSERT_TRUE(scfa::remote::ParseSyncRouteName(scfa::remote::SyncRouteName(route), parsed));
    EXPECT_EQ(parsed, route);
  }
}

/**
 * The committed policy file is what the compiled table says: a change to one without the other fails here.
 */
TEST(
  SyncPolicy,
  CommittedPolicyIsTheCompiledTable
)
{
  for (const int version : scfa::remote::kSyncPolicyGameVersions) {
    const std::string path = std::string(SCFA_SYNC_POLICY_DIR) + "/" + std::to_string(version) + ".tsv";
    const std::string text = ReadFile(path);
    if (text.empty()) {
      continue; // a version validated before policy files: the compiled table alone
    }
    const auto policy = ParseSyncPolicy(text);
    ASSERT_TRUE(policy) << path << ": " << policy.error();
    EXPECT_EQ(policy->gameVersion, version);
    const auto compiled = scfa::remote::CompiledSyncKeyRoutes();
    ASSERT_EQ(policy->rules.size(), compiled.size()) << path;
    for (std::size_t index = 0; index < compiled.size(); ++index) {
      EXPECT_EQ(policy->rules[index].key, compiled[index].key) << path;
      EXPECT_EQ(policy->rules[index].route, compiled[index].route) << path << " " << policy->rules[index].key;
    }
  }
}

/**
 * A voice cue the sim writes at focus -1 (a map's voice-over through `ScenarioFramework.Dialogue`) is written by every
 * lockstep client; an army's own cues come from its brain's thread, which runs under that army's view.
 */
TEST(
  SyncPolicy,
  VoiceReachesEveryPlayer
)
{
  bool known = false;
  EXPECT_EQ(scfa::remote::RouteOfSyncKey("Voice", known), ESyncRoute::Everyone);
  EXPECT_TRUE(known);
  EXPECT_EQ(scfa::remote::RouteOfSyncKey("ChatMessages", known), ESyncRoute::Chat);
}

/**
 * `ChatReachesFocus` is 3840's `ChatUtils.IsLocalRecipient`, case by case (armies 0-based here).
 */
TEST(
  SyncPolicy,
  ChatReachesWhomIsLocalRecipientLetsThrough
)
{
  using scfa::remote::ChatReachesFocus;
  using scfa::remote::EChatTo;
  // An observer gets every line, a private one or one with no recipient too.
  EXPECT_TRUE(ChatReachesFocus(-1, 2, EChatTo::Army, 3, false));
  EXPECT_TRUE(ChatReachesFocus(-1, 2, EChatTo::Other, -1, false));
  // `to = 'all'`: everyone.
  EXPECT_TRUE(ChatReachesFocus(5, 0, EChatTo::All, -1, false));
  // `to = 'allies'`: the sender and those who count the sender as an ally, no one else.
  EXPECT_TRUE(ChatReachesFocus(0, 0, EChatTo::Allies, -1, false));
  EXPECT_TRUE(ChatReachesFocus(2, 0, EChatTo::Allies, -1, true));
  EXPECT_FALSE(ChatReachesFocus(1, 0, EChatTo::Allies, -1, false));
  // A whisper: the sender and the army it names.
  EXPECT_TRUE(ChatReachesFocus(0, 0, EChatTo::Army, 2, false));
  EXPECT_TRUE(ChatReachesFocus(2, 0, EChatTo::Army, 2, true));
  EXPECT_FALSE(ChatReachesFocus(4, 0, EChatTo::Army, 2, true)); // an ally of both, but not named
  // Anything else (no `to`, an unknown word): no player.
  EXPECT_FALSE(ChatReachesFocus(0, 0, EChatTo::Other, -1, true));
}

/**
 * A string `to` as `IsLocalRecipient` reads it: 3841's Notify lines (`'notify'`) reach the sender and its allies, as
 * `'allies'` does; anything else no player.
 */
TEST(
  SyncPolicy,
  ChatNotifyLinesReachTheSenderAndAllies
)
{
  using scfa::remote::ChatReachesFocus;
  using scfa::remote::ChatToOfText;
  using scfa::remote::EChatTo;
  EXPECT_EQ(ChatToOfText("all"), EChatTo::All);
  EXPECT_EQ(ChatToOfText("allies"), EChatTo::Allies);
  EXPECT_EQ(ChatToOfText("notify"), EChatTo::Allies);
  EXPECT_EQ(ChatToOfText("Notify"), EChatTo::Other);
  EXPECT_EQ(ChatToOfText(""), EChatTo::Other);
  // "Starting T2" from army 2 (0-based) in a 2v2: the sender and its ally get it, the enemies don't.
  EXPECT_TRUE(ChatReachesFocus(2, 2, ChatToOfText("notify"), -1, false));
  EXPECT_TRUE(ChatReachesFocus(3, 2, ChatToOfText("notify"), -1, true));
  EXPECT_FALSE(ChatReachesFocus(0, 2, ChatToOfText("notify"), -1, false));
  EXPECT_TRUE(ChatReachesFocus(-1, 2, ChatToOfText("notify"), -1, false));
}

/**
 * A policy file in use answers every lookup; the compiled table stays as it is.
 */
TEST(
  SyncPolicy,
  LoadedPolicyAnswersLookups
)
{
  const auto policy = ParseSyncPolicy("# game-version: 3999\nZeta\tEntityAllies\nAlpha\tEveryone\n");
  ASSERT_TRUE(policy);
  const std::size_t compiledCount = scfa::remote::CompiledSyncKeyRoutes().size();
  scfa::remote::UseSyncPolicy(*policy);
  bool known = false;
  EXPECT_EQ(scfa::remote::RouteOfSyncKey("Zeta", known), ESyncRoute::EntityAllies);
  EXPECT_TRUE(known);
  EXPECT_EQ(scfa::remote::RouteOfSyncKey("UnitData", known), ESyncRoute::Observers);
  EXPECT_FALSE(known);
  EXPECT_EQ(scfa::remote::SyncKeyRoutes().size(), 2u);
  EXPECT_EQ(scfa::remote::CompiledSyncKeyRoutes().size(), compiledCount);
  EXPECT_TRUE(scfa::remote::ActiveSyncPolicyCovers(3999));
  EXPECT_FALSE(scfa::remote::ActiveSyncPolicyCovers(3840));
  EXPECT_EQ(scfa::remote::SyncPolicyGameVersionsText(), "3999");
  scfa::remote::UseCompiledSyncPolicy();
  EXPECT_EQ(scfa::remote::RouteOfSyncKey("UnitData", known), ESyncRoute::EntityOwner);
  EXPECT_TRUE(known);
}
