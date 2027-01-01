// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The program that works out what a game server may tell which player (tools/replays, sync-rules): made-up games whose
// answer is known, damaged files, the accepted policies in tools/sync-routing/policy, and the search in the game's Lua.

// Engine addition: https://github.com/Draiget/scfa-re/issues/940
#include "tools/replays/Api.h"
#include "ReplayFakes.h"

#include "tools/replays/Commands.h"
#include "tools/replays/Options.h"
#include "tools/replays/SyncRules.h"
#include "tools/replays/SyncTable.h"
#include "tools/replays/SyncWriters.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace
{
  using namespace scfa::replays;
  using fakes::Low;

  // ---- The game's tables ----

  /**
   * A value of Lua as `LuaObject::ToByteStream` writes it.
   */
  struct Lua
  {
    std::string bytes;

    Lua()
      : bytes("\x02")
    {}
    Lua(
      bool value
    )
      : bytes(value ? std::string("\x03\x01") : std::string("\x03\x00", 2))
    {}
    Lua(
      int value
    )
      : Lua(static_cast<double>(value))
    {}
    Lua(
      double value
    )
      : bytes(fakes::Number(static_cast<float>(value)))
    {}
    Lua(
      const char* value
    )
      : Lua(std::string(value))
    {}
    Lua(
      const std::string& value
    )
      : bytes(fakes::Told(value))
    {}
  };

  using Entries = std::vector<std::pair<Lua, Lua>>;

  Lua Table(
    const Entries& entries
  )
  {
    std::string content;
    for (const auto& [key, value] : entries) {
      content += key.bytes + value.bytes;
    }
    Lua table;
    table.bytes = fakes::Table(content);
    return table;
  }

  std::string Unit(
    int army,
    int serial
  )
  {
    return std::to_string(army << 20 | serial);
  }
  const std::string kProp = std::to_string(2 << 28 | 5);

  std::string Record(
    long long beat,
    const std::string& table
  )
  {
    return Low(static_cast<std::uint32_t>(beat)) + Low(static_cast<std::uint32_t>(table.size())) + table;
  }

  /**
   * The runs of a made-up game: on each beat the table of the run for nobody, and of the run for each army.
   */
  struct Game
  {
    int armies = 2;
    std::string allies; ///< `0:1;1:0;`
    std::vector<std::pair<Entries, std::vector<Entries>>> beats;
  };

  /**
   * Armies 0 and 1 against 2 and 3, with the usual kinds of key.
   */
  Game TeamGame()
  {
    Game game{.armies = 4, .allies = "0:1;1:0;2:3;3:2;", .beats = {}};
    for (int beat = 0; beat < 3; ++beat) {
      Entries data;
      Entries upgrades;
      for (int army = 0; army < 4; ++army) {
        data.emplace_back(Unit(army, 1), Table({{"x", army}}));
        upgrades.emplace_back(Unit(army, 2), Table({{"Back", "Shield"}}));
      }
      const auto score = [](bool all) {
        return Table({{"1", Table(all ? Entries{{"score", 5}, {"kills", 1}} : Entries{{"score", 5}})}});
      };
      Entries nobody = {
        {"UnitData", Table(data)},
        {"UserUnitEnhancements", Table(upgrades)},
        {"GameHasAIs", true},
        {"Score", score(true)},
        {"Debug", Table({{"x", 1}})},
      };
      std::vector<Entries> each;
      for (std::size_t army = 0; army < 4; ++army) {
        const std::size_t team = army / 2 * 2;
        each.push_back({
          {"UnitData", Table({data[army]})},
          {"UserUnitEnhancements", Table({upgrades[team], upgrades[team + 1]})},
          {"GameHasAIs", true},
          {"Score", score(army == 0)},
        });
      }
      game.beats.emplace_back(std::move(nobody), std::move(each));
    }
    return game;
  }

  SSyncPolicyRule Accepted(
    const std::string& key,
    ESyncRoute route,
    const std::string& source = "hand"
  )
  {
    return {.key = key, .route = route, .source = source, .games = 0, .note = ""};
  }

  class SyncRules : public testing::Test
  {
  protected:
    fs::path File(
      const std::string& name,
      const std::string& bytes
    )
    {
      Save(folder / name, bytes);
      return folder / name;
    }

    fs::path Dump(
      const std::string& name,
      const std::vector<Entries>& beats
    )
    {
      std::string bytes;
      for (std::size_t n = 0; n < beats.size(); ++n) {
        bytes += Record(static_cast<long long>(n + 1), Table(beats[n]).bytes);
      }
      return File(name, bytes);
    }

    /**
     * The runs as files: the one for nobody, then the one for each army.
     */
    std::vector<fs::path> Files(
      const Game& game
    )
    {
      std::vector<Entries> tables;
      for (const auto& [nobody, each] : game.beats) {
        tables.push_back(nobody);
      }
      std::vector<fs::path> files = {Dump("nobody", tables)};
      for (int army = 0; army < game.armies; ++army) {
        tables.clear();
        for (const auto& [nobody, each] : game.beats) {
          tables.push_back(each[static_cast<std::size_t>(army)]);
        }
        files.push_back(Dump(std::format("army{}", army), tables));
      }
      return files;
    }

    GameSeen See(
      const Game& game,
      const std::string& id = "g",
      int version = 3841
    )
    {
      const std::vector<fs::path> files = Files(game);
      SyncDump nobody(files[0]);
      std::vector<SyncDump> armies;
      for (std::size_t n = 1; n < files.size(); ++n) {
        armies.emplace_back(files[n]);
      }
      const std::vector<std::string> releases(kReleaseKeys.begin(), kReleaseKeys.end());
      GameSeen seen = Observe(nobody, armies, Allies("1 " + game.allies + "\n"), releases);
      seen.game = id;
      seen.gameVersion = version;
      return seen;
    }

    std::vector<GameSeen> Corpus(
      int games
    )
    {
      std::vector<GameSeen> corpus;
      for (int n = 0; n < games; ++n) {
        corpus.push_back(See(TeamGame(), std::format("g{}", n)));
      }
      return corpus;
    }

    Difference Differ(
      const std::vector<Entries>& lockstep,
      const std::vector<Entries>& routed,
      std::optional<int> army = std::nullopt
    )
    {
      SyncDump one(Dump("lockstep", lockstep));
      SyncDump other(Dump("routed", routed));
      return Compare(one, other, army, 0, 2);
    }

    TemporaryFolder folder{"syncrules"};
  };

  /**
   * On how many beats <route> gives an army something else.
   */
  long long Against(
    const KeySeen& key,
    ESyncRoute route
  )
  {
    return key.against[static_cast<std::size_t>(std::ranges::find(kGenericRoutes, route) - kGenericRoutes.begin())];
  }

  SSyncPolicyRule RuleOf(
    const SSyncPolicy& policy,
    std::string_view key
  )
  {
    const auto rule = std::ranges::find(policy.rules, key, &SSyncPolicyRule::key);
    return rule == policy.rules.end() ? SSyncPolicyRule{.key = "none", .source = "none", .note = ""} : *rule;
  }

  std::string StatusOf(
    const Rules& rules,
    std::string_view key
  )
  {
    const auto line = std::ranges::find(rules.review, key, &ReviewLine::key);
    return line == rules.review.end() ? "none" : line->status;
  }

  /**
   * What <act> throws; empty when it throws no Failure.
   */
  std::string Thrown(
    const std::function<void()>& act
  )
  {
    try {
      act();
    } catch (const Failure& why) {
      return why.what();
    }
    return "";
  }

  // ---- Reading a table ----

  /**
   * The digest of the only field of a table.
   */
  std::uint64_t DigestOf(
    const Lua& value
  )
  {
    const std::string bytes = Table({{"K", value}}).bytes;
    SyncTable table;
    table.Read(bytes);
    return table.At(*table.Find("K")).digest;
  }

  TEST_F(
    SyncRules,
    OrderOfAListAndAddressesMeanNothing
  )
  {
    EXPECT_EQ(DigestOf(Table({{1, "a"}, {2, "b"}})), DigestOf(Table({{1, "b"}, {2, "a"}})));
    EXPECT_EQ(DigestOf(Table({{"x", 1}, {"y", 2}})), DigestOf(Table({{"y", 2}, {"x", 1}})));
    EXPECT_EQ(DigestOf("table: 21399C08"), DigestOf("table: 0BADF00D"));

    EXPECT_NE(DigestOf(Table({{"x", 1}, {"y", 2}})), DigestOf(Table({{"x", 2}, {"y", 1}})));
    EXPECT_NE(DigestOf(Table({{1, "a"}, {2, "a"}})), DigestOf(Table({{1, "a"}})));
    EXPECT_NE(DigestOf(true), DigestOf(1));
    EXPECT_NE(DigestOf("1"), DigestOf(1));
    EXPECT_NE(DigestOf("tables: 21399C08"), DigestOf("tables: 0BADF00D"));
  }

  TEST_F(
    SyncRules,
    ValueIsWrittenAsLuaWould
  )
  {
    const std::string bytes = Table({{"K", Table({{"a", 1.5}, {2, false}, {"t", Table({})}})}}).bytes;
    SyncTable table;
    table.Read(bytes);
    EXPECT_EQ(table.Written(table.Find("K"), 200), "{[\"a\"] = 1.5, [2] = false, [\"t\"] = {}}");
    EXPECT_EQ(table.Written(table.Find("K"), 9).size(), 9u);
    EXPECT_EQ(table.Written(table.Find("none"), 200), "nil");
  }

  TEST_F(
    SyncRules,
    DamagedTableIsRefused
  )
  {
    const std::string good = Table({{"K", Table({{"x", 1}})}, {"L", "text"}}).bytes;
    SyncTable table;
    table.Read(good);
    // Cut off anywhere, it is no table any more: only all of it or nothing can be read.
    for (std::size_t length = 1; length < good.size(); ++length) {
      EXPECT_NE(
        Thrown([&] {
        table.Read(std::string_view(good).substr(0, length));
      }),
        ""
      ) << length;
    }
    EXPECT_NE(
      Thrown([&] {
      table.Read(good + "x");
    }),
      ""
    );
    EXPECT_NE(
      Thrown([&] {
      table.Read("\x04\x09\x05");
    }),
      ""
    );
    EXPECT_NE(
      Thrown([&] {
      table.Read(std::string(100000, '\x04'));
    }),
      ""
    );
    // As many tables in each other as Lua writes, each with the next one for the key 1, and one more.
    std::string deepest("\x04\x05", 2);
    std::string one("\x00\x00\x00\x80\x3F", 5);
    for (unsigned depth = 1; depth < scfa::lua_bytes::kMaxTableDepth; ++depth) {
      deepest = std::string("\x04", 1) + one + deepest + "\x05";
    }
    EXPECT_EQ(
      Thrown([&] {
      table.Read(deepest);
    }),
      ""
    );
    EXPECT_TRUE(table.Written(0, 40).starts_with("{[1] = {[1] = {[1] = ")) << table.Written(0, 40);
    EXPECT_NE(
      Thrown([&] {
      table.Read(std::string("\x04", 1) + one + deepest + "\x05");
    }),
      ""
    );
    EXPECT_EQ(
      Thrown([&] {
      table.Read("");
    }),
      ""
    );
    EXPECT_TRUE(table.Fields().empty());
  }

  TEST_F(
    SyncRules,
    DamagedDumpIsRefused
  )
  {
    const auto readAll = [](const fs::path& path) {
      return Thrown([&] {
        SyncDump dump(path);
        while (dump.Next()) {
          static_cast<void>(dump.Table());
        }
      });
    };
    const std::string beat = Record(1, Table({{"K", 1}}).bytes);
    EXPECT_EQ(readAll(File("good", beat + Record(2, "") + Record(3, beat.substr(8)))), "");
    EXPECT_NE(readAll(File("cut", beat + beat.substr(0, 5))), "");
    EXPECT_NE(readAll(File("short", beat + Record(2, "xxxx").substr(0, 10))), "");
    EXPECT_NE(readAll(File("back", beat + beat)), "");
    EXPECT_NE(readAll(File("size", Low(1) + Low(0xFFFFFFFF) + "x")), "");
    EXPECT_NE(readAll(folder / "missing"), "");
  }

  // ---- What the runs show ----

  TEST_F(
    SyncRules,
    IdsOfUnits
  )
  {
    const auto idOf = [](const Lua& key) {
      SyncTable table;
      const std::string bytes = Table({{"K", key}}).bytes;
      table.Read(bytes);
      return EntityIdOf(table.At(*table.Find("K")));
    };
    EXPECT_EQ(idOf("1048577"), 1048577u);
    EXPECT_EQ(idOf("Chat"), std::nullopt);
    EXPECT_EQ(idOf("12x"), std::nullopt);
    EXPECT_EQ(idOf("99999999999"), std::nullopt);
    EXPECT_EQ(idOf(1), std::nullopt); // the number of a list's entry
    EXPECT_EQ(UnitOwner(3u << 20 | 7), 3);
    EXPECT_EQ(UnitOwner(2u << 28 | 5), -1);
  }

  TEST_F(
    SyncRules,
    EachKindOfKeyFindsItsRoute
  )
  {
    const GameSeen seen = See(TeamGame());
    EXPECT_EQ(seen.beats, 3);
    EXPECT_EQ(seen.armies, 4);
    const auto against = [&](std::string_view key, ESyncRoute route) {
      return Against(seen.keys.find(key)->second, route);
    };
    EXPECT_EQ(against("UnitData", ESyncRoute::EntityOwner), 0);
    EXPECT_EQ(against("UnitData", ESyncRoute::Everyone), 3);
    EXPECT_EQ(against("UserUnitEnhancements", ESyncRoute::EntityOwner), 3);
    EXPECT_EQ(against("UserUnitEnhancements", ESyncRoute::EntityAllies), 0);
    EXPECT_EQ(against("GameHasAIs", ESyncRoute::Everyone), 0);
    EXPECT_EQ(against("Debug", ESyncRoute::Observers), 0);
    for (const ESyncRoute route : kGenericRoutes) {
      EXPECT_GT(against("Score", route), 0) << scfa::remote::SyncRouteName(route);
    }
  }

  TEST_F(
    SyncRules,
    WhatIsNoUnitGoesToAllWhoGetTheirOwnAndToNoAlly
  )
  {
    // `Allied` says no for a thing that belongs to no army.
    const Entries all = {{Unit(0, 1), 1}, {Unit(1, 1), 2}, {kProp, 3}, {"Chat", 4}};
    const Entries own = {all[0], all[2], all[3]};
    const Entries allies = {all[0], all[1], all[3]};
    const Game game{
      .armies = 1,
      .allies = "0:1;",
      .beats = {{{{"Own", Table(all)}, {"Allies", Table(all)}}, {{{"Own", Table(own)}, {"Allies", Table(allies)}}}}},
    };
    const GameSeen seen = See(game);
    EXPECT_EQ(Against(seen.keys.at("Own"), ESyncRoute::EntityOwner), 0);
    EXPECT_EQ(Against(seen.keys.at("Own"), ESyncRoute::EntityAllies), 1);
    EXPECT_EQ(Against(seen.keys.at("Allies"), ESyncRoute::EntityAllies), 0);
    EXPECT_EQ(Against(seen.keys.at("Allies"), ESyncRoute::EntityOwner), 1);
  }

  TEST_F(
    SyncRules,
    AlliesHoldFromTheirBeatOn
  )
  {
    Allies allies("1 0:1;1:0;\n5 0:;1:;\n");
    allies.Reach(1);
    EXPECT_TRUE(allies.Allied(0, 1));
    EXPECT_FALSE(allies.Allied(0, 2));
    allies.Reach(4);
    EXPECT_TRUE(allies.Allied(1, 0));
    allies.Reach(6);
    EXPECT_FALSE(allies.Allied(0, 1));
    EXPECT_NE(
      Thrown([] {
      Allies("no beat 0:1;\n");
    }),
      ""
    );
  }

  TEST_F(
    SyncRules,
    EndOfAUnitStaysWithItsOwner
  )
  {
    const Entries end = {{Unit(1, 9), false}};
    const Entries table = {{"UnitData", Table(end)}, {"Other", Table(end)}};
    const GameSeen seen = See({.armies = 2, .allies = "", .beats = {{table, {table, table}}}});
    EXPECT_EQ(Against(seen.keys.at("UnitData"), ESyncRoute::EntityOwner), 0);
    EXPECT_EQ(Against(seen.keys.at("Other"), ESyncRoute::EntityOwner), 1);
  }

  TEST_F(
    SyncRules,
    KeyOfAPlayersOwnRunIsCountedApart
  )
  {
    const GameSeen seen = See({.armies = 2, .allies = "", .beats = {{{}, {{{"Ping", Table({{"1", 1}})}}, {}}}}});
    EXPECT_EQ(seen.keys.at("Ping").beats, 0);
    EXPECT_EQ(seen.keys.at("Ping").contextBeats, 1);
  }

  TEST_F(
    SyncRules,
    SummaryComesBackFromItsFile
  )
  {
    GameSeen seen = See(TeamGame(), "28200307");
    seen.keys["Ping"].contextBeats = 2;
    const JsonNode json = ToJson(seen);
    const GameSeen again = GameSeenOf(json);
    EXPECT_EQ(again.game, "28200307");
    EXPECT_EQ(again.gameVersion, 3841);
    EXPECT_EQ(Written(ToJson(again), 1), Written(json, 1));

    const auto refusal = [&](const std::string& text) {
      File("bad.json", text);
      return Thrown([&] {
        static_cast<void>(GameSeenOf(LoadJson(folder / "bad.json")));
      });
    };
    EXPECT_NE(refusal(R"({"format": 1, "game": "1"})"), "");
    std::string newer = Written(json, 1);
    newer.replace(newer.find("\"format\": 1"), 11, "\"format\": 2");
    EXPECT_NE(refusal(newer).find("format 2"), std::string::npos);
  }

  // ---- The rules ----

  Rules RulesOf(
    const std::vector<GameSeen>& corpus,
    const SSyncPolicy& accepted = {},
    int games = 5,
    bool accept = false
  )
  {
    return Generate(Together(corpus, 3841), accepted, 3841, games, accept);
  }

  TEST_F(
    SyncRules,
    RouteNeedsEnoughGames
  )
  {
    std::vector<GameSeen> corpus = Corpus(4);
    const SSyncPolicyRule early = RuleOf(RulesOf(corpus).generated, "UnitData");
    EXPECT_EQ(early.route, ESyncRoute::Observers);
    EXPECT_EQ(early.source, "unclassified");
    EXPECT_NE(early.note.find("below K=5"), std::string::npos) << early.note;

    // The same game a second time, and one of another version, are not a fifth.
    corpus.push_back(See(TeamGame(), "g0"));
    corpus.push_back(See(TeamGame(), "g9", 3835));
    EXPECT_EQ(Together(corpus, 3841).games.size(), 4u);
    EXPECT_EQ(RuleOf(RulesOf(corpus).generated, "UnitData").source, "unclassified");

    corpus.push_back(See(TeamGame(), "g4"));
    const Rules rules = RulesOf(corpus);
    const SSyncPolicyRule rule = RuleOf(rules.generated, "UnitData");
    EXPECT_EQ(rule.route, ESyncRoute::EntityOwner);
    EXPECT_EQ(rule.source, "generated");
    EXPECT_EQ(rule.games, 5);
    EXPECT_EQ(RuleOf(rules.generated, "UserUnitEnhancements").route, ESyncRoute::EntityAllies);
    EXPECT_EQ(RuleOf(rules.generated, "GameHasAIs").route, ESyncRoute::Everyone);
    EXPECT_EQ(RuleOf(rules.generated, "Debug").route, ESyncRoute::Observers);
    EXPECT_EQ(RuleOf(rules.generated, "Debug").source, "generated");
    EXPECT_EQ(RuleOf(rules.generated, "Score").source, "unclassified");
    EXPECT_TRUE(std::ranges::all_of(rules.review, [](const ReviewLine& line) {
      return line.status == "NEW";
    }));
  }

  TEST_F(
    SyncRules,
    OneCounterexampleIsEnough
  )
  {
    Game odd = TeamGame();
    // Once, army 2 has what belongs to army 0.
    odd.beats[1].second[2][0].second = Table({{Unit(0, 1), Table({{"x", 0}})}, {Unit(2, 1), Table({{"x", 2}})}});
    std::vector<GameSeen> corpus = Corpus(5);
    corpus.push_back(See(odd, "odd"));
    EXPECT_NE(RuleOf(RulesOf(corpus).generated, "UnitData").route, ESyncRoute::EntityOwner);
  }

  TEST_F(
    SyncRules,
    AcceptedRuleChangesOnlyWhenToldTo
  )
  {
    const SSyncPolicy accepted{
      .gameVersion = 3841,
      .rules = {
        Accepted("GameHasAIs", ESyncRoute::Observers),
        Accepted("HelpPrompt", ESyncRoute::Everyone),
        Accepted("Score", ESyncRoute::Score, "special"),
        Accepted("UnitData", ESyncRoute::EntityOwner)
      },
    };
    const Rules held = RulesOf(Corpus(5), accepted);
    EXPECT_EQ(StatusOf(held, "UnitData"), "CONFIRMED");
    EXPECT_EQ(RuleOf(held.merged, "UnitData").source, "generated");
    EXPECT_EQ(StatusOf(held, "GameHasAIs"), "CONTRADICTED (held)");
    EXPECT_EQ(RuleOf(held.merged, "GameHasAIs").route, ESyncRoute::Observers);
    EXPECT_EQ(held.held, 1);
    // A route with code of its own stays in both, so that a server can run either.
    EXPECT_EQ(StatusOf(held, "Score"), "SPECIAL");
    EXPECT_EQ(RuleOf(held.merged, "Score").route, ESyncRoute::Score);
    EXPECT_EQ(RuleOf(held.generated, "Score").route, ESyncRoute::Score);
    EXPECT_EQ(RuleOf(held.generated, "Score").source, "special");
    EXPECT_EQ(StatusOf(held, "HelpPrompt"), "UNSEEN");
    EXPECT_EQ(RuleOf(held.merged, "HelpPrompt").route, ESyncRoute::Everyone);
    EXPECT_EQ(StatusOf(held, "UserUnitEnhancements"), "NEW");

    const Rules changed = RulesOf(Corpus(5), accepted, 5, true);
    EXPECT_EQ(RuleOf(changed.merged, "GameHasAIs").route, ESyncRoute::Everyone);
    EXPECT_EQ(changed.held, 0);
  }

  TEST_F(
    SyncRules,
    KeyThatWasAlwaysEmptyCountsAsUnseen
  )
  {
    const Entries table = {{"E", Table({})}, {"K", 1}};
    const std::vector<GameSeen> corpus = {See({.armies = 2, .allies = "", .beats = {{table, {table, table}}}})};
    const SSyncPolicy accepted{.gameVersion = 3841, .rules = {Accepted("E", ESyncRoute::Everyone)}};
    const Rules rules = RulesOf(corpus, accepted, 1);
    EXPECT_EQ(RuleOf(rules.generated, "E").note, "only ever an empty table");
    EXPECT_EQ(StatusOf(rules, "E"), "UNSEEN");
    EXPECT_EQ(RuleOf(rules.merged, "E").route, ESyncRoute::Everyone);
  }

  TEST_F(
    SyncRules,
    NewVersionStartsFromTheRulesOfTheLast
  )
  {
    const SSyncPolicy accepted{.gameVersion = 3840, .rules = {Accepted("Old", ESyncRoute::Score)}};
    const std::vector<GameSeen> corpus = Corpus(5);
    const Rules rules = RulesOf(corpus, accepted);
    EXPECT_EQ(rules.merged.gameVersion, 3841);
    EXPECT_EQ(RuleOf(rules.merged, "Old").route, ESyncRoute::Score);
    const std::string review = ReviewText(rules, Together(corpus, 3841), 3841, 5);
    EXPECT_NE(review.find("the accepted rules are those of game version 3840"), std::string::npos) << review;
  }

  // ---- What a server sent ----

  TEST_F(
    SyncRules,
    ServersTableAgainstThePlayersOwn
  )
  {
    const Entries own = {{"UnitData", Table({{Unit(0, 1), 1}, {Unit(1, 9), false}, {kProp, false}})}, {"Chat", "hi"}};
    const Entries sent = {{"UnitData", Table({{Unit(0, 1), 1}, {kProp, false}})}, {"Chat", "hi"}};
    // The end of another's unit is left out by the server; without an army nobody knows whose it is.
    EXPECT_FALSE(Differ({own}, {sent}, 0).any);
    EXPECT_TRUE(Differ({own}, {sent}).any);

    // What belongs to no army, as a prop, ends for everyone: the server sends it, and it is missing where it did not.
    const std::vector<Entries> ends = {{{"ReleaseIds", Table({{Unit(1, 7), true}, {kProp, true}})}}};
    EXPECT_FALSE(Differ(ends, {{{"ReleaseIds", Table({{kProp, true}})}}}, 0).any);
    EXPECT_TRUE(Differ(ends, {{}}, 0).any);

    const Difference missing = Differ({own, own}, {sent, {{"UnitData", sent[0].second}}}, 0);
    EXPECT_TRUE(missing.any);
    EXPECT_NE(missing.text.find("missing beat 2: focused \"hi\""), std::string::npos) << missing.text;
    const Difference extra = Differ({{}}, {{{"Chat", "hi"}}});
    EXPECT_TRUE(extra.any);
    EXPECT_NE(extra.text.find("extra beat 1: routed  \"hi\""), std::string::npos) << extra.text;
    EXPECT_TRUE(Differ({{{"Chat", "hi"}}}, {{{"Chat", "ho"}}}).any);
    // An empty table and none are the same to a player.
    EXPECT_FALSE(Differ({{{"Chat", Table({})}}}, {{}}).any);
  }

  TEST_F(
    SyncRules,
    LabelOfAWreckMayComeLater
  )
  {
    const Entries first = {{"Reclaim", Table({{"7", Table({{"mass", 5}})}})}};
    const Entries later = {{"Reclaim", Table({{"8", Table({{"mass", 6}})}})}};
    // The player sees wreck 8 only on beat 3, and hears of it then.
    EXPECT_FALSE(Differ({first, later, {}}, {first, {}, later}).any);
    const Entries wrong = {{"Reclaim", Table({{"8", Table({{"mass", 7}})}})}};
    EXPECT_TRUE(Differ({first, later, {}}, {first, {}, wrong}).any);
    EXPECT_TRUE(Differ({first, {}, later}, {first, later, {}}).any); // before the player's own game had it
  }

  // ---- The policy files ----

  TEST_F(
    SyncRules,
    AcceptedPoliciesAreTheCompiledTable
  )
  {
    std::map<std::string, ESyncRoute> compiled;
    for (const scfa::remote::SSyncKeyRoute& entry : scfa::remote::CompiledSyncKeyRoutes()) {
      compiled.emplace(entry.key, entry.route);
    }
    int policies = 0;
    for (const fs::directory_entry& entry : fs::directory_iterator(SCFA_SYNC_POLICY_DIR)) {
      if (entry.path().extension() != ".tsv") {
        continue;
      }
      ++policies;
      const auto policy = scfa::remote::ParseSyncPolicy(Load(entry.path()));
      ASSERT_TRUE(policy) << entry.path() << ": " << policy.error();
      EXPECT_EQ(entry.path().stem(), std::to_string(policy->gameVersion));
      std::map<std::string, ESyncRoute> routes;
      for (const SSyncPolicyRule& rule : policy->rules) {
        routes.emplace(rule.key, rule.route);
      }
      EXPECT_EQ(routes, compiled) << entry.path();
      // What the program writes is what it read.
      const auto again = scfa::remote::ParseSyncPolicy(scfa::remote::WriteSyncPolicy(*policy, "A test."));
      ASSERT_TRUE(again) << again.error();
      EXPECT_EQ(again->rules, policy->rules);
    }
    EXPECT_GT(policies, 0);
  }

  // ---- Who writes a key ----

  TEST_F(
    SyncRules,
    LinesThatWriteAKey
  )
  {
    const LuaSource lua(
      {{"lua/sim/a.lua",
        "function F()\n  Sync.Ping = {}\n  if Sync.Ping == nil then end\n  table.insert(Sync.Voice, 1)\n"
        "  local s = Sync.Score\n  s[1] = 2\n  Sync['Ping'][3] = 1 -- Sync.Voice = 1\nend\n"},
       {"lua/ui/b.lua", "Sync.Ping = 1\n"}}
    );
    const auto writers = lua.WritersOf({"Ping", "Voice", "Score"});
    using Places = std::set<LuaPlace>;
    EXPECT_EQ(writers.at("Ping"), (Places{{"lua/sim/a.lua", 2}, {"lua/sim/a.lua", 7}}));
    EXPECT_EQ(writers.at("Voice"), (Places{{"lua/sim/a.lua", 4}}));
    EXPECT_EQ(writers.at("Score"), (Places{{"lua/sim/a.lua", 6}}));
  }

  const std::string kBrain =
    "Brain = Class {\n  Toggle = function(self)\n    local function Inner(u)\n      u:Off()\n    end\n"
    "    while true do\n      if x then\n        Sync.MassFabs = 'end'\n      end\n    end\n  end,\n"
    "  Start = function(self)\n    self.EnergyThread = ForkThread(self.Toggle, self)\n  end,\n}\n";

  TEST_F(
    SyncRules,
    FunctionThatALineIsIn
  )
  {
    const LuaSource lua({{"lua/b.lua", kBrain}, {"lua/c.lua", "local x = 1\nfunction A(self)\n  Sync.K = 1\nend\n"}});
    EXPECT_EQ(lua.FunctionAt({"lua/b.lua", 4}), "Inner");
    EXPECT_EQ(lua.FunctionAt({"lua/b.lua", 8}), "Toggle");
    EXPECT_EQ(lua.FunctionAt({"lua/c.lua", 3}), "A");
    EXPECT_EQ(lua.FunctionAt({"lua/c.lua", 1}), "(main chunk)");
    EXPECT_EQ(lua.FunctionAt({"lua/c.lua", 900}), "(main chunk)");
    EXPECT_EQ(lua.FunctionAt({"lua/none.lua", 1}), "(main chunk)");

    // The words of blocks count where they are code: not in a text, also behind a quote in it, and not in a comment.
    const LuaSource words(
      {{"lua/d.lua",
        "function B()\n  if x then y() end\n  local s = 'it\\'s the end' -- end\n  local t = \"end\"\n"
        "  repeat x() until done\n  for a, b in c do d() end\n  Sync.K = 1\nend\nSync.L = 1\n"}}
    );
    EXPECT_EQ(words.FunctionAt({"lua/d.lua", 7}), "B");
    EXPECT_EQ(words.FunctionAt({"lua/d.lua", 9}), "(main chunk)");
  }

  TEST_F(
    SyncRules,
    FunctionIsCoveredByOneThatCallsIt
  )
  {
    const LuaSource lua(
      {{"lua/a.lua", "function SyncVoice(d)\n  Sync.Voice = d\nend\n"},
       {"lua/b.lua",
        "Brain = Class {\n  VoThread = function(self)\n    import('/lua/a.lua').SyncVoice(1)\n  end,\n}\n"
        "local Paint = function(d)\n  Sync.P = d\nend\nCallbacks.Share = function(d)\n  Paint(d)\nend\n"},
       {"lua/c.lua", kBrain}}
    );
    const Covered covered = {
      {"VoThread", "owned thread (Brain)"}, {"Callbacks.Share", "callback"}, {"EnergyThread", "owned thread (field)"}
    };
    EXPECT_NE(CoverageOf(lua, covered, "SyncVoice").find("owned thread"), std::string::npos);
    EXPECT_NE(CoverageOf(lua, covered, "Paint").find("callback"), std::string::npos);
    EXPECT_EQ(CoverageOf(lua, covered, "Toggle"), "via EnergyThread (lua/c.lua:13): owned thread (field)");
    EXPECT_EQ(CoverageOf(lua, {}, "SyncVoice"), "");

    // Two calls away counts, three do not: that far, everything is called by something.
    const LuaSource chain(
      {{"lua/e.lua", "function A()\n  B()\nend\nfunction B()\n  C()\nend\nfunction C()\n  D()\nend\n"}}
    );
    EXPECT_EQ(CoverageOf(chain, {{"A", "known"}}, "C"), "via B (lua/e.lua:5): via A (lua/e.lua:2): known");
    EXPECT_EQ(CoverageOf(chain, {{"A", "known"}}, "D"), "");
  }

  TEST_F(
    SyncRules,
    RouterSaysWhatItCovers
  )
  {
    const Covered covered = CoveredByTheRouter();
    EXPECT_EQ(covered.at("RelayChatMessage"), "wrapped (SimOwn)"); // only in the versions that have it
    EXPECT_EQ(covered.at("SendData"), "wrapped (FanOut)");
    EXPECT_EQ(covered.at("PlayVOSoundThread"), "owned thread (AIBrain)");
    EXPECT_EQ(covered.at("SyncCannotRequestRecall"), "run per view by the router (RunRecallStatus)");
  }

  // ---- The command ----

  TEST_F(
    SyncRules,
    FromRunsToAPolicy
  )
  {
    const auto run = [](const Words& words) {
      testing::internal::CaptureStdout();
      const int code = SyncRulesCommand(words);
      return std::pair(code, testing::internal::GetCapturedStdout());
    };
    const auto at = [&](const char* name) {
      return TextOf(folder / name);
    };
    Files(TeamGame());
    const std::string allies = TextOf(File("allies", "1 0:1;1:0;2:3;3:2;\n"));
    for (const char* const game : {"one", "two"}) {
      const auto [code, said] = run(
        {"observe",
         "--nobody",
         at("nobody"),
         "--armies",
         at("army0"),
         at("army1"),
         at("army2"),
         at("army3"),
         "--allies",
         allies,
         "--game",
         game,
         "--game-version",
         "3841",
         "--out",
         at(game)}
      );
      EXPECT_EQ(code, 0) << said;
    }
    const Words generate = {
      "generate",
      "--summaries",
      at("one"),
      at("two"),
      "--game-version",
      "3841",
      "--min-games",
      "2",
      "--out-generated",
      at("generated"),
      "--out-merged",
      at("merged"),
      "--report",
      at("review")
    };
    EXPECT_EQ(run(generate).first, 2); // all are new: somebody has to look
    const auto merged = scfa::remote::ParseSyncPolicy(Load(folder / "merged"));
    ASSERT_TRUE(merged) << merged.error();
    EXPECT_EQ(RuleOf(*merged, "UnitData").route, ESyncRoute::EntityOwner);
    EXPECT_NE(Load(folder / "review").find("NEW"), std::string::npos);

    // An accepted policy that says the same leaves nothing to look at but what no comparison finds.
    Words again = generate;
    again.insert(again.end(), {"--accepted", at("merged")});
    EXPECT_EQ(run(again).first, 0) << Load(folder / "review");

    const auto [code, said] = run({"compare", "--lockstep", at("army0"), "--routed", at("nobody"), "--army", "0"});
    EXPECT_EQ(code, 1);
    EXPECT_NE(said.find("differs beat 1"), std::string::npos) << said;
    EXPECT_EQ(run({"compare", "--lockstep", at("army0"), "--routed", at("army0")}).first, 0);

    const auto [writersCode, table] = run({"writers", "--summaries", at("one"), "--game-version", "3841"});
    EXPECT_EQ(writersCode, 0);
    EXPECT_NE(table.find("Score"), std::string::npos) << table;

    EXPECT_EQ(run({"export", "--game-version", "3841", "--out", at("exported")}).first, 0);
    EXPECT_NE(run({"emit", "--policy", at("exported")}).second.find("{\"UnitData\", ESyncRoute::"), std::string::npos);
  }

  TEST_F(
    SyncRules,
    WrongCallSaysWhatIsWrong
  )
  {
    const auto code = [](const Words& words) {
      try {
        static_cast<void>(SyncRulesCommand(words));
      } catch (const Usage& usage) {
        return usage.status;
      }
      return -1;
    };
    EXPECT_EQ(code({}), 2);
    EXPECT_EQ(code({"--help"}), 0);
    EXPECT_EQ(code({"obsreve"}), 2);
    EXPECT_EQ(code({"observe", "--help"}), 0);
    EXPECT_EQ(code({"observe", "--nobody", "a", "--armies", "b", "--game", "1", "--out", "c"}), 2); // of which version?

    const std::string dump = TextOf(Dump("empty", {}));
    const Words observe = {
      "observe",
      "--nobody",
      dump,
      "--armies",
      dump,
      "--game",
      "1",
      "--game-version",
      "3841",
      "--out",
      TextOf(folder / "out")
    };
    EXPECT_NE(
      Thrown([&] {
      static_cast<void>(SyncRulesCommand(observe));
    }),
      ""
    );
    EXPECT_FALSE(fs::exists(folder / "out"));

    const std::string policy = TextOf(File("policy.tsv", "# game-version: 3840\nK\tNoSuchRoute\n"));
    EXPECT_NE(
      Thrown([&] {
      static_cast<void>(SyncRulesCommand({"emit", "--policy", policy}));
    }).find("policy.tsv"),
      std::string::npos
    );
  }
} // namespace
