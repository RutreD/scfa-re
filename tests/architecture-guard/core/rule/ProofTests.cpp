// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "assembly/rules/AllRules.h"
#include "core/rule/proof/Proof.h"

#include <gtest/gtest.h>

#include <array>

using namespace architecture_guard;

namespace
{
  constexpr Refusal kRefusals[]{{"bad-line", "what", "cause", "cure"}};

  void RefuseEachFile(
    const ModuleEvidence& module,
    Verdict& verdict
  )
  {
    for (const auto& file : module.files) {
      verdict.Judged();
      if (file.link) {
        verdict.Refuse("bad-line", file.path, 1, "subject", "object");
      }
    }
  }

  SampleModule Module()
  {
    return SampleModule("module m\nlayer x\npart x/a");
  }

  Finding Planted()
  {
    return SampleModule::RefusedIn("A.h", 1, "bad-line", "subject", "object");
  }

  Sample Refused(
    Finding finding
  )
  {
    return {Module().Link("A.h"), {std::move(finding)}};
  }

  std::vector<Sample> Whole()
  {
    return {{Module().File("A.h")}, {Module(), {}, false}, Refused(Planted())};
  }

  constexpr Rule kWhole{"whole", "duty", kRefusals, {}, RefuseEachFile, Whole};

  std::vector<ProofGap> GapsOf(
    const Rule& rule
  )
  {
    std::vector<ProofGap> gaps;
    for (const auto& unproven : Prove({&rule, 1}, {}).unproven) {
      gaps.push_back(unproven.gap);
    }
    return gaps;
  }

  Rule With(
    std::vector<Sample> (*samples)()
  )
  {
    auto rule = kWhole;
    rule.samples = samples;
    return rule;
  }

  using Gaps = std::vector<ProofGap>;
  using Places = std::vector<std::pair<ProofGap, std::string>>;

  /**
   * The gaps of `rules`, each with its place.
   */
  Places PlacesOf(
    const std::span<const Rule> rules
  )
  {
    Places places;
    for (const auto& unproven : Prove(rules, {}).unproven) {
      places.emplace_back(unproven.gap, unproven.at);
    }
    return places;
  }
} // namespace

TEST(
  ArchitectureGuardProof,
  EveryRuleOfTheProgramIsProven
)
{
  const auto rules = AllRules();
  const auto proof = Prove(rules, WordsOf(rules));
  for (const auto& unproven : proof.unproven) {
    ADD_FAILURE() << unproven.rule << " gap " << static_cast<int>(unproven.gap) << " at " << unproven.at;
    for (const auto* said : {&unproven.found, &unproven.expected}) {
      for (const auto& finding : *said) {
        std::cout << (said == &unproven.found ? "  found " : "  stated ") << finding.file << ':' << finding.line << ' '
                  << finding.refusal << ' ' << finding.subject << " -> " << finding.object << '\n';
      }
    }
  }
  EXPECT_GT(proof.samples, rules.size());
}

TEST(
  ArchitectureGuardProof,
  ARuleWithAllItsSamplesIsProven
)
{
  EXPECT_EQ(GapsOf(kWhole), Gaps{});
}

TEST(
  ArchitectureGuardProof,
  ASampleIsWrongWhenAnyMemberOfItsFindingDiffers
)
{
  // The binding names each member: one that is added to a finding has to be added here.
  const auto wrong = [](auto change) {
    auto finding = Planted();
    auto& [file, line, rule, refusal, subject, object] = finding;
    change(file, line, refusal, subject, object);
    static Finding planted;
    planted = finding;
    return GapsOf(With([] {
      return std::vector<Sample>{{Module().File("A.h")}, Refused(Planted()), Refused(planted)};
    }));
  };
  EXPECT_EQ(wrong([](auto&...) {}), Gaps{});
  const Gaps differs{ProofGap::WrongFindings};
  EXPECT_EQ(
    wrong([](auto& file, auto&...) {
    file = "sample/B.h";
  }),
    differs
  );
  EXPECT_EQ(
    wrong([](auto&, auto& line, auto&...) {
    line = 2;
  }),
    differs
  );
  EXPECT_EQ(
    wrong([](auto&, auto&, auto&, auto& subject, auto&) {
    subject = "subj";
  }),
    differs
  );
  EXPECT_EQ(
    wrong([](auto&, auto&, auto&, auto&, auto& object) {
    object = "objects";
  }),
    differs
  );
  EXPECT_EQ(
    wrong([](auto&, auto&, auto& refusal, auto&, auto&) {
    refusal = "bad";
  }),
    (Gaps{ProofGap::WrongFindings, ProofGap::NoRefusal})
  );
}

TEST(
  ArchitectureGuardProof,
  ARuleWithoutOneOfItsSamplesIsNotProven
)
{
  EXPECT_EQ(
    GapsOf(With([] {
    return std::vector<Sample>{{Module().File("A.h")}};
  })),
    Gaps{ProofGap::RefusalUnshown}
  );
  EXPECT_EQ(
    GapsOf(With([] {
    return std::vector<Sample>{Refused(Planted())};
  })),
    Gaps{ProofGap::NothingPasses}
  );
  EXPECT_EQ(
    GapsOf(With([] {
    return std::vector<Sample>{};
  })),
    (Gaps{ProofGap::NothingPasses, ProofGap::RefusalUnshown})
  );
  // One that only shows where the rule has nothing to judge does not show that anything passes.
  EXPECT_EQ(
    GapsOf(With([] {
    return std::vector<Sample>{{Module(), {}, false}, Refused(Planted())};
  })),
    Gaps{ProofGap::NothingPasses}
  );
}

TEST(
  ArchitectureGuardProof,
  ARuleThatDoesNotJudgeWhatASampleStatesIsNotProven
)
{
  auto silent = kWhole;
  silent.judge = [](const ModuleEvidence&, Verdict&) {};
  EXPECT_EQ(GapsOf(silent), (Gaps{ProofGap::NothingJudged, ProofGap::WrongFindings, ProofGap::NothingJudged}));

  auto needless = kWhole;
  needless.judge = [](const ModuleEvidence& module, Verdict& verdict) {
    verdict.Judged();
    RefuseEachFile(module, verdict);
  };
  EXPECT_EQ(GapsOf(needless), Gaps{ProofGap::JudgedNeedlessly});

  auto nothing = kWhole;
  nothing.refusals = {};
  EXPECT_EQ(GapsOf(nothing), (Gaps{ProofGap::NoRefusal, ProofGap::NoRefusal}));
}

namespace
{
  Rule judgedRule;             ///< The one whose judge is weakened below: a judge takes nothing beside its two values.
  std::string_view overlooked; ///< The refusal that it no longer makes; empty for all of them.

  void Overlook(
    const ModuleEvidence& module,
    Verdict& verdict
  )
  {
    Verdict whole(judgedRule.id);
    judgedRule.judge(module, whole);
    for (std::size_t at = 0; at < whole.JudgedCount(); ++at) {
      verdict.Judged();
    }
    for (const auto& finding : whole.Findings()) {
      if (!overlooked.empty() && finding.refusal != overlooked) {
        verdict.Refuse(finding.refusal, finding.file, finding.line, finding.subject, finding.object);
      }
    }
  }
} // namespace

TEST(
  ArchitectureGuardProof,
  NoRuleOfTheProgramCanOverlookOneOfItsRefusals
)
{
  const auto rules = AllRules();
  const auto words = WordsOf(rules);
  for (const auto& rule : rules) {
    judgedRule = rule;
    auto weakened = rule;
    weakened.judge = Overlook;
    overlooked = "nothing";
    EXPECT_TRUE(Prove({&weakened, 1}, words).unproven.empty()) << rule.id;
    overlooked = {};
    EXPECT_FALSE(Prove({&weakened, 1}, words).unproven.empty()) << rule.id;
    for (const auto& refusal : rule.refusals) {
      overlooked = refusal.code;
      EXPECT_FALSE(Prove({&weakened, 1}, words).unproven.empty()) << rule.id << ": " << refusal.code;
    }
  }
}

TEST(
  ArchitectureGuardProof,
  TwoRulesCannotHaveOneName
)
{
  // The same rule twice has the same refusals too.
  const Rule rules[]{kWhole, kWhole};
  EXPECT_EQ(PlacesOf(rules), (Places{{ProofGap::SameName, ""}, {ProofGap::SameRefusal, "bad-line"}}));
}

TEST(
  ArchitectureGuardProof,
  TwoRefusalsCannotHaveOneCode
)
{
  const Places twice{{ProofGap::SameRefusal, "bad-line"}};
  auto other = kWhole;
  other.id = "other";
  const Rule two[]{kWhole, other};
  EXPECT_EQ(PlacesOf(two), twice);

  constexpr Refusal kTwice[]{kRefusals[0], kRefusals[0]};
  auto one = kWhole;
  one.refusals = kTwice;
  EXPECT_EQ(PlacesOf({&one, 1}), twice);
}

TEST(
  ArchitectureGuardProof,
  TwoWordsOfOneOwnerCannotBeWrittenAlike
)
{
  const Places twice{{ProofGap::SameWord, "within"}};
  constexpr Refusal kOther[]{{"other-line", "what", "cause", "cure"}};
  constexpr Word kPart[]{{"within", Owner::Part, {}, "means"}};
  constexpr Word kLayer[]{{"within", Owner::Layer, {}, "means"}};
  constexpr Word kBoth[]{kPart[0], kPart[0]};
  auto rule = kWhole;
  rule.words = kBoth;
  EXPECT_EQ(PlacesOf({&rule, 1}), twice);

  rule.words = kPart;
  auto other = rule;
  other.id = "other";
  other.refusals = kOther;
  other.judge = [](const ModuleEvidence& module, Verdict& verdict) {
    for (const auto& file : module.files) {
      verdict.Judged();
      if (file.link) {
        verdict.Refuse("other-line", file.path, 1, "subject", "object");
      }
    }
  };
  other.samples = [] {
    auto planted = Planted();
    planted.refusal = "other-line";
    return std::vector<Sample>{{Module().File("A.h")}, Refused(planted)};
  };
  const Rule alike[]{rule, other};
  EXPECT_EQ(PlacesOf(alike), twice);
  other.words = kLayer;
  const Rule apart[]{rule, other};
  EXPECT_EQ(PlacesOf(apart), Places{});
}

TEST(
  ArchitectureGuardProof,
  EveryTextOfARuleIsThere
)
{
  const auto placesWithout = [](auto empty) {
    static constexpr Word kWord{"within", Owner::Part, {}, "means"};
    std::array refusals{kRefusals[0]};
    std::array words{kWord};
    auto rule = kWhole;
    rule.refusals = refusals;
    rule.words = words;
    empty(rule, refusals[0], words[0]);
    Places empties;
    for (const auto& place : PlacesOf({&rule, 1})) {
      // A refusal without its code is refused for its samples too.
      if (place.first == ProofGap::EmptyText) {
        empties.push_back(place);
      }
    }
    return empties;
  };
  const auto at = [](const std::string& place) {
    return Places{{ProofGap::EmptyText, place}};
  };
  EXPECT_EQ(placesWithout([](auto&...) {}), Places{});
  EXPECT_EQ(
    placesWithout([](auto& rule, auto&, auto&) {
    rule.id = {};
  }),
    at("id")
  );
  EXPECT_EQ(
    placesWithout([](auto& rule, auto&, auto&) {
    rule.duty = {};
  }),
    at("duty")
  );
  // The bindings name each member: one that is added has to be added here.
  EXPECT_EQ(
    placesWithout([](auto&, auto& refusal, auto&) {
    auto& [code, what, cause, cure] = refusal;
    code = what = cause = cure = {};
  }),
    (Places{
      {ProofGap::EmptyText, "refusal.code"},
      {ProofGap::EmptyText, "what"},
      {ProofGap::EmptyText, "cause"},
      {ProofGap::EmptyText, "cure"}
    })
  );
  EXPECT_EQ(
    placesWithout([](auto&, auto& refusal, auto&) {
    refusal.what = {};
  }),
    at("bad-line.what")
  );
  EXPECT_EQ(
    placesWithout([](auto&, auto& refusal, auto&) {
    refusal.cause = {};
  }),
    at("bad-line.cause")
  );
  EXPECT_EQ(
    placesWithout([](auto&, auto& refusal, auto&) {
    refusal.cure = {};
  }),
    at("bad-line.cure")
  );
  // `onlyValue` is empty for a word that takes any value.
  EXPECT_EQ(
    placesWithout([](auto&, auto&, auto& word) {
    auto& [name, owner, onlyValue, means, ofLetters] = word;
    name = means = {};
  }),
    (Places{{ProofGap::EmptyText, "word.name"}, {ProofGap::EmptyText, "means"}})
  );
  EXPECT_EQ(
    placesWithout([](auto&, auto&, auto& word) {
    word.means = {};
  }),
    at("within.means")
  );
}
