// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "itself/OwnTree.h"

#include "adapters/outbound/readers/cpp/CppReader.h"
#include "core/facts/kinds/definitions/DefinitionFact.h"
#include "core/facts/kinds/words/WordFact.h"
#include "core/rule/proof/Proof.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <regex>
#include <sstream>
#include <tuple>

using namespace architecture_guard;

namespace
{
  const std::string kDeclared = kOwnRoot + "architecture.module";
  const std::vector<std::string> kNeeded{"architecture-guard"};

  std::string Replaced(
    std::string text,
    const std::string_view old,
    const std::string_view with
  )
  {
    const auto at = text.find(old);
    EXPECT_NE(at, std::string::npos) << "nothing to plant the fault in: " << old;
    return text.replace(at, old.size(), with);
  }

  /**
   * The codes of the refusals after `plant` changed the tree, each once.
   */
  std::set<std::string> RefusedAfter(
    void (*plant)(TreeInMemory&)
  )
  {
    auto run = OwnTree();
    plant(run.tree);
    std::set<std::string> refusals;
    for (const auto& finding : run.CheckAnew(kNeeded).findings) {
      refusals.insert(finding.refusal);
    }
    return refusals;
  }

  using Links = std::set<std::pair<std::string, std::string>>;

  /**
   * The libraries that each part is linked with, from the rows of `file`: a part, then what the build gives its target.
   */
  Links LinksIn(
    const char* const file
  )
  {
    Links links;
    std::ifstream rows(file);
    for (std::string row; std::getline(rows, row);) {
      std::istringstream words(row);
      std::string part;
      words >> part;
      for (std::string library; words >> library;) {
        if (library != "architecture_guard_language") { // the options of the compiler, for every part the same
          links.emplace(part, library);
        }
      }
    }
    return links;
  }

  /**
   * The library that the build makes of `part`.
   */
  std::string LibraryOf(
    std::string part
  )
  {
    std::ranges::replace_if(part, [](const char c) {
      return c == '/' || c == '-';
    }, '_');
    return "links_" + part;
  }

  const std::regex kReaderWritten(R"(\b(?:class|struct)\s+(\w+)[^;{]*:[^;{]*\bLanguageReader\b)");

  /**
   * What the parts of the rules declare or define and the collection of the rules does not name.
   */
  std::set<std::string> RulesLeftOut(
    TreeInMemory& tree
  )
  {
    const CppReader reader;
    NamePool names;
    FactShelf facts;
    reader.Lay(facts);
    const auto wordsOf = [&](const FileId file) {
      std::set<std::string> words;
      for (const auto& fact : facts.Of<WordFact>(file)) {
        if (!fact.text) {
          words.emplace(names.Spelled(fact.word));
        }
      }
      return words;
    };
    reader.Read(tree.TextOf(kOwnRoot + "assembly/rules/AllRules.cpp"), FileId{0}, names, facts);
    const auto collected = wordsOf(FileId{0});
    std::set<std::string> leftOut;
    std::uint32_t files = 0;
    for (const auto& path : tree.Names()) {
      if (!path.starts_with(kOwnRoot + "core/checks/") || !reader.Reads(path)) {
        continue;
      }
      const FileId file{++files};
      reader.Read(tree.TextOf(path), file, names, facts);
      // A header there says a rule and nothing else, so each of its words stands in the collection too.
      auto declared = path.ends_with(".h") ? wordsOf(file) : std::set<std::string>{};
      for (const auto& fact : facts.Of<DefinitionFact>(file)) {
        const std::string name(names.Spelled(fact.name));
        declared.insert(name.substr(name.rfind(':') + 1)); // npos + 1 is 0
      }
      std::ranges::set_difference(declared, collected, std::inserter(leftOut, leftOut.end()));
    }
    EXPECT_GT(files, 0U);
    return leftOut;
  }

  /**
   * The names that `form` finds in the code of the program.
   */
  std::set<std::string> NamesWritten(
    TreeInMemory& tree,
    const std::regex& form
  )
  {
    std::set<std::string> found;
    for (const auto& path : tree.Names()) {
      const auto& text = tree.TextOf(path);
      for (std::sregex_iterator at(text.begin(), text.end(), form); at != std::sregex_iterator(); ++at) {
        found.insert((*at)[1]);
      }
    }
    return found;
  }
} // namespace

TEST(
  ArchitectureGuardItself,
  KeepsItsOwnDeclaration
)
{
  auto run = OwnTree();
  const auto outcome = run.CheckAnew(kNeeded);
  EXPECT_EQ(LinesOf(outcome), std::vector<std::string>{});
  EXPECT_EQ(ResultOf(outcome), Result::Passed);
  EXPECT_GT(outcome.counts.read, 0U);
}

TEST(
  ArchitectureGuardItself,
  PermitsByIncludeExactlyThePairsThatItDeclares
)
{
  auto run = OwnTree();
  const auto declared = PartsOf(run.tree.TextOf(kDeclared));
  std::vector<std::string> expected;
  std::size_t pairs = 0;
  for (const auto& from : declared.parts) {
    std::string text;
    int line = 0;
    for (const auto& to : declared.parts) {
      if (from == to) {
        continue;
      }
      ++pairs;
      ++line;
      // The start of the program offers no header, and is no more to be included for that.
      const auto header = declared.header.contains(to) ? declared.header.at(to) : "Main.cpp";
      text += "#include \"" + to + "/" + header + "\"\n";
      if (!declared.uses.at(from).contains(to)) {
        expected.push_back(
          kOwnRoot + from + "/Planted.cpp:" + std::to_string(line) + " forbidden-part " + from + " > " + to
        );
      }
    }
    run.tree.Write(kOwnRoot + from + "/Planted.cpp", text);
  }
  auto found = LinesOf(run.CheckAnew(kNeeded));
  std::ranges::sort(expected);
  std::ranges::sort(found);
  EXPECT_EQ(found, expected);
  EXPECT_EQ(pairs, declared.parts.size() * (declared.parts.size() - 1));
  EXPECT_GT(expected.size(), pairs / 2);
  RecordProperty("pairs", static_cast<int>(pairs));
  RecordProperty("forbidden", static_cast<int>(expected.size()));
}

TEST(
  ArchitectureGuardItself,
  IsLinkedAsItsDeclarationPermits
)
{
  auto run = OwnTree();
  const auto declared = PartsOf(run.tree.TextOf(kDeclared));
  Links permitted;
  for (const auto& [part, uses] : declared.uses) {
    for (const auto& used : uses) {
      permitted.emplace(part, LibraryOf(used));
    }
  }
  EXPECT_EQ(LinksIn(ARCHITECTURE_GUARD_LINKS), permitted);
  // The innermost part may use none, so its row shows the planted link alone.
  EXPECT_EQ(LinksIn(ARCHITECTURE_GUARD_PLANTED_LINK), (Links{{declared.parts.at(0), LibraryOf(declared.parts.at(1))}}));
}

TEST(
  ArchitectureGuardItself,
  TakesNoPermissionThatPointsOutwards
)
{
  auto run = OwnTree();
  auto text = run.tree.TextOf(kDeclared);
  const auto declared = PartsOf(text);
  std::set<std::pair<std::string, std::string>> planted;
  for (std::size_t inner = 0; inner < declared.parts.size(); ++inner) {
    const auto part = "part   " + declared.parts[inner] + "\n";
    auto uses = part;
    for (std::size_t outer = inner + 1; outer < declared.parts.size(); ++outer) {
      uses += "use    " + declared.parts[outer] + "\n";
      planted.emplace(declared.parts[inner], declared.parts[outer]);
    }
    text = Replaced(text, part, uses);
  }
  run.tree.Write(kDeclared, text);
  std::set<std::pair<std::string, std::string>> refused;
  for (const auto& finding : run.CheckAnew(kNeeded).findings) {
    if (finding.refusal == "outwards") {
      refused.emplace(finding.subject, finding.object);
    }
  }
  EXPECT_EQ(refused, planted);
  EXPECT_EQ(planted.size(), declared.parts.size() * (declared.parts.size() - 1) / 2);
}

TEST(
  ArchitectureGuardItself,
  KnowsTheFormatOfTheKeptFactsInTheStoreAlone
)
{
  auto run = OwnTree();
  const auto declared = PartsOf(run.tree.TextOf(kDeclared));
  const std::string store = "adapters/outbound/store";
  ASSERT_TRUE(std::ranges::contains(declared.parts, store));
  std::set<std::string> planted;
  for (const auto& part : declared.parts) {
    const auto file = kOwnRoot + part + "/Planted.cpp";
    run.tree.Write(file, "#include <flatbuffers/flatbuffers.h>\n#include \"KeptFacts_generated.h\"\n");
    if (part != store) {
      planted.insert(file + ":1 undeclared-header " + part + " > flatbuffers/flatbuffers.h");
      planted.insert(file + ":2 undeclared-header " + part + " > KeptFacts_generated.h");
    }
  }
  const auto lines = LinesOf(run.CheckAnew(kNeeded));
  EXPECT_EQ(std::set<std::string>(lines.begin(), lines.end()), planted);
}

TEST(
  ArchitectureGuardItself,
  SaysNoForeignWordInAnyPart
)
{
  auto run = OwnTree();
  const auto declared = PartsOf(run.tree.TextOf(kDeclared));
  std::vector<std::string> planted;
  for (const auto& part : declared.parts) {
    const auto file = kOwnRoot + part + "/Planted.cpp";
    // Each word, so that a layer cannot stop avoiding one of them unnoticed.
    run.tree.Write(
      file, "// moho may be named here\nint mohoFiles;\nauto a = \"src/MOHO\";\nint scfa, gpg_x, ofDraiget;\n"
    );
    planted.insert(
      planted.end(),
      {file + ":2 mohoFiles", file + ":3 MOHO", file + ":4 scfa", file + ":4 gpg_x", file + ":4 ofDraiget"}
    );
  }
  std::vector<std::string> refused;
  for (const auto& finding : run.CheckAnew(kNeeded).findings) {
    EXPECT_EQ(finding.refusal, "foreign-word") << finding.file;
    refused.push_back(finding.file + ":" + std::to_string(finding.line) + " " + finding.object);
  }
  std::ranges::sort(planted);
  std::ranges::sort(refused);
  EXPECT_EQ(refused, planted);
}

TEST(
  ArchitectureGuardItself,
  LeavesNoRuleAndNoReaderOutOfTheProgram
)
{
  auto run = OwnTree();
  const auto declared = PartsOf(run.tree.TextOf(kDeclared));
  std::size_t rules = 0;
  std::size_t readers = 0;
  for (const auto& part : declared.parts) {
    const bool rule = part.starts_with("core/checks/");
    if (!rule && !part.starts_with("adapters/outbound/readers/")) {
      continue;
    }
    ++(rule ? rules : readers);
    const auto header = declared.header.at(part);
    const auto name = header.substr(0, header.size() - 2);
    const auto collection = kOwnRoot + (rule ? "assembly/rules/AllRules.cpp" : "assembly/readers/AllReaders.cpp");
    const auto text = run.tree.TextOf(collection);
    const auto isLeftOut = [&](const std::string& without) {
      run.tree.Write(collection, without);
      const auto findings = run.Check(kNeeded).findings;
      return std::ranges::any_of(findings, [&](const Finding& finding) {
        return finding.refusal == "left-out" && finding.object == part;
      });
    };
    EXPECT_FALSE(isLeftOut(text)) << part;
    EXPECT_TRUE(isLeftOut(Replaced(text, "#include \"" + part + "/" + header + "\"\n", ""))) << part;
    auto unnamed = text;
    for (auto at = unnamed.find(" " + name); at != std::string::npos; at = unnamed.find(" " + name)) {
      unnamed.erase(at, name.size() + 1);
    }
    EXPECT_TRUE(isLeftOut(unnamed)) << part << " is included and not named";
    run.tree.Write(collection, text);
  }
  EXPECT_EQ(AllRules().size(), rules);
  EXPECT_EQ(AllReaders().size(), readers);
}

TEST(
  ArchitectureGuardItself,
  CollectsEachRuleAndReaderThatItsCodeHas
)
{
  auto run = OwnTree();
  EXPECT_EQ(RulesLeftOut(run.tree), std::set<std::string>{});
  EXPECT_EQ(NamesWritten(run.tree, kReaderWritten).size(), AllReaders().size());

  // A second one in a part that is there already: its part is collected, and it runs nowhere.
  run.tree.Write(kOwnRoot + "core/checks/structure/place/Second.h", "Rule Second();\n");
  run.tree.Write(kOwnRoot + "core/checks/structure/place/Third.cpp", "Rule\nThird( )\n{}\n");
  run.tree.Write(kOwnRoot + "core/checks/structure/place/Extra.cpp", "auto ExtraRule() -> Rule\n{\n  return {};\n}\n");
  run.tree.Write(kOwnRoot + "core/checks/structure/place/Fourth.h", "auto Fourth() -> Rule;\n");
  run.tree.Write(kOwnRoot + "adapters/outbound/readers/cpp/Other.h", "class Other : public LanguageReader\n");
  EXPECT_EQ(RulesLeftOut(run.tree), (std::set<std::string>{"ExtraRule", "Fourth", "Second", "Third", "auto"}));
  EXPECT_EQ(NamesWritten(run.tree, kReaderWritten).size(), AllReaders().size() + 1);
}

TEST(
  ArchitectureGuardItself,
  RefusesEachOtherFault
)
{
  using Refusals = std::set<std::string>;
  EXPECT_EQ(
    RefusedAfter([](TreeInMemory& tree) {
    tree.Write(kOwnRoot + "core/Helpers.h", "");
  }),
    Refusals{"outside-the-parts"}
  );
  EXPECT_EQ(
    RefusedAfter([](TreeInMemory& tree) {
    tree.Write(kOwnRoot + "core/model/names/inside/More.h", "");
  }),
    Refusals{"outside-the-parts"}
  );
  EXPECT_EQ(
    RefusedAfter([](TreeInMemory& tree) {
    tree.Write(kOwnRoot + "core/model/names/list.txt", "");
  }),
    Refusals{"unread-language"}
  );
  EXPECT_EQ(
    RefusedAfter([](TreeInMemory& tree) {
    tree.Write(kOwnRoot + "Helpers.h", "");
    tree.Write(kDeclared, Replaced(tree.TextOf(kDeclared), "file   Check.cmake\n", "file   Check.cmake Helpers.h\n"));
  }),
    Refusals{"code-outside-the-parts"}
  );
  EXPECT_EQ(
    RefusedAfter([](TreeInMemory& tree) {
    tree.Write(kOwnRoot + "core/model/names/architecture.module", "module inner\nduty   Hides.\n");
  }),
    (Refusals{"module-in-a-module", "no-part", "outside-the-parts"})
  );
  EXPECT_EQ(
    RefusedAfter([](TreeInMemory& tree) {
    tree.Link(kOwnRoot + "core/model/names/Else.h");
  }),
    Refusals{"link"}
  );
  EXPECT_EQ(
    RefusedAfter([](TreeInMemory& tree) {
    tree.Write(kOwnRoot + "core/model/names/A.cpp", "#include <fstream>\n");
  }),
    Refusals{"undeclared-header"}
  );
  EXPECT_EQ(
    RefusedAfter([](TreeInMemory& tree) {
    tree.Write(kOwnRoot + "core/model/names/A.cpp", "extern int a;\n");
  }),
    Refusals{"by-hand"}
  );
  EXPECT_EQ(
    RefusedAfter([](TreeInMemory& tree) {
    tree.Write(kOwnRoot + "core/model/names/A.cpp", "#include \"assembly/program/Main.cpp\"\n");
  }),
    (Refusals{"forbidden-part"})
  );
  EXPECT_EQ(
    RefusedAfter([](TreeInMemory& tree) {
    tree.Write(kOwnRoot + "core/model/paths/A.cpp", "#include \"../names/NamePool.h\"\n");
  }),
    Refusals{"forbidden-part"}
  );
  EXPECT_EQ(
    RefusedAfter([](TreeInMemory& tree) {
    tree.Write(
      kDeclared,
      Replaced(tree.TextOf(kDeclared), "part   core/evidence\n", "part   core/evidence\nuse    core/model/finding\n")
    );
  }),
    Refusals{"unused"}
  ) << "a permission inwards that nobody needs";
}

TEST(
  ArchitectureGuardItself,
  LeadsEachDeclarationByHandToThePartThatDefinesIt
)
{
  using Refusals = std::set<std::string>;
  // What stands in a part of the inside, which may use `core/model/names` or nothing, and what the check says of it.
  const std::tuple<std::string_view, std::string_view, Refusals> plants[]{
    {"core/model/paths/A.h", "class DiskTree;\nvoid Use(DiskTree&);", {"other-part"}},
    {"core/model/paths/A.h", "void Use(class DiskTree&);", {"other-part"}},
    {"core/model/paths/A.h", "class A\n{\n  friend class DiskTree;\n};", {"other-part"}},
    {"core/model/paths/A.h", "enum class Result : int;", {"other-part"}},
    {"core/model/paths/A.h", "class Elsewhere;", {}},
    {"core/model/names/A.h", "class NamePool;", {}},
    {"core/facts/table/A.h", "class NamePool;\nvoid Use(NamePool&);", {}},
    {"core/model/paths/A.cpp", "extern std::vector<Rule> AllRules();", {"other-part"}},
    {"core/facts/table/A.cpp", "extern bool IsSameButForCase(int, int);", {"other-part"}},
    {"core/model/paths/A.cpp", "struct Foo\n{};\nextern Foo g_x;\nFoo g_x(1, 2);", {}},
    {"core/model/paths/A.cpp", "struct Foo\n{};\nextern Foo g_x;\nFoo g_x(kA, kB);", {}},
    {"core/model/paths/A.cpp", "extern \"C\" int f();\nint f() { return 1; }", {}},
    {"core/model/paths/A.cpp", "extern \"C\" int f();\nextern \"C\" int f() { return 1; }", {}},
    {"core/model/paths/A.cpp", "extern \"C\" { int f(); extern int v; }\nint f() { return 1; }\nint v = 1;", {}},
    {"core/model/paths/A.cpp", "extern \"C\" int f();\n}\nint architecture_guard::f() { return 1; }\nnamespace\n{", {}},
    {"core/model/paths/A.cpp", "extern \"C\" int f();\nnamespace n { int f() { return 1; } }", {"by-hand"}},
    {"core/model/paths/A.cpp", "extern \"C\" int AllRules();", {"other-part"}},
    {"core/model/paths/A.cpp", "extern void G(Foo);\nvoid G(Foo);", {"by-hand"}},
    {"core/model/paths/A.cpp", "const extern int count;", {"by-hand"}},
    {"core/model/paths/A.cpp", "const extern int count;\nconst int count = 1;", {}},
  };
  for (const auto& [file, text, refusals] : plants) {
    auto run = OwnTree();
    run.tree.Write(kOwnRoot + std::string(file), "namespace architecture_guard\n{\n" + std::string(text) + "\n}\n");
    Refusals found;
    for (const auto& finding : run.CheckAnew(kNeeded).findings) {
      found.insert(finding.refusal);
    }
    EXPECT_EQ(found, refusals) << file << ": " << text;
  }
  EXPECT_EQ(
    RefusedAfter([](TreeInMemory& tree) {
    tree.Write(kOwnRoot + "core/model/paths/A.cpp", "namespace architecture_guard { extern int AllRules(); }\n");
    const std::string part = "part   core/model/paths\n";
    tree.Write(kDeclared, Replaced(tree.TextOf(kDeclared), part, part + "extern architecture_guard::AllRules\n"));
  }),
    (Refusals{"other-part", "unused"})
  ) << "`extern` is for code outside the module";
  EXPECT_EQ(
    RefusedAfter([](TreeInMemory& tree) {
    tree.Write(kDeclared, Replaced(tree.TextOf(kDeclared), "avoid  scfa", "avoid  3d kernel32.dll scfa"));
  }),
    Refusals{"wrong-value"}
  ) << "no name and no word of a text holds a sign";
}

TEST(
  ArchitectureGuardItself,
  IsNotJudgedWithoutItsDeclaration
)
{
  auto run = OwnTree();
  run.tree.Remove(kDeclared);
  const auto outcome = run.CheckAnew(kNeeded);
  EXPECT_EQ(ResultOf(outcome), Result::NotJudged);
  EXPECT_EQ(
    outcome.hindrances,
    (std::vector<Hindrance>{{Obstacle::NoModule, ""}, {Obstacle::NeededModule, "architecture-guard"}})
  );
}

TEST(
  ArchitectureGuardItself,
  ReadsOneFileWhenOneChanged
)
{
  auto run = OwnTree();
  run.Check(kNeeded);
  EXPECT_GT(run.tree.read.size(), 60U);
  run.Check(kNeeded);
  EXPECT_EQ(run.tree.read.size(), 0U);
  const auto file = kOwnRoot + "core/model/names/NamePool.h";
  run.tree.Write(file, run.tree.TextOf(file) + "\n");
  run.Check(kNeeded);
  EXPECT_EQ(run.tree.read, std::vector<std::string>{file});
}
