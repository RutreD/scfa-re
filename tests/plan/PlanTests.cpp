// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Added in our engine implementation (issue #610): the planner of `scfa check --plan` on a small build in memory that
// is shaped like the engine's: one object library whose objects the game links all and the programs without a window
// link in part, sources that several programs compile themselves, a precompiled header, a generated header, and tests
// that read folders of the checkout. Each case names the change and what has to be chosen, and what must not be.

#include "plan/Graph.h"
#include "plan/Plan.h"

#include "online/Json.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace
{
  using namespace scfa::plan;
  using scfa::online::JsonNode;

  const char* const kEngine = "src/CMakeFiles/scfa_engine.dir/";

  /**
   * A build statement that compiles `source` of the checkout into `object`.
   */
  std::string Compile(
    const std::string& target,
    const std::string& object,
    const std::string& source,
    const std::string& definitions = "",
    const bool header = false
  )
  {
    return "build " + object + ": CXX_COMPILER__" + target + "_unscanned_Release C$:/w/" + source +
      (header ? " | src/CMakeFiles/scfa_engine.dir/cmake_pch.cxx.pch" : "") + " || cmake_object_order_depends_target_" +
      target + "\n  DEFINES = -DNDEBUG " + definitions + "\n  FLAGS = /O2 -IC$:/w/src\n";
  }

  std::string Link(
    const std::string& target,
    const std::string& program,
    const std::vector<std::string>& inputs,
    const std::string& orderOnly = ""
  )
  {
    std::string line = "build " + program + ": CXX_EXECUTABLE_LINKER__" + target + "_Release";
    for (const std::string& input : inputs) {
      line += " " + input;
    }
    line += " | lib/gtest.lib";
    if (!orderOnly.empty()) {
      line += " || " + orderOnly;
    }
    return line + "\n  LINK_FLAGS = /machine:x64\nbuild " + target + ": phony " + program + "\n";
  }

  struct Build
  {
    std::string statements;
    std::string includes;
    std::string tests = R"({"kind":"ctestInfo","tests":[)";
    std::string testFiles;
    std::string globs;
    bool anyTest = false;

    void Includes(
      const std::string& object,
      const std::vector<std::string>& headers
    )
    {
      includes += object + ": #deps " + std::to_string(headers.size()) + ", deps mtime 1 (VALID)\n";
      for (const std::string& header : headers) {
        includes += "    ../" + header + "\n";
      }
      includes += "\n";
    }

    /**
     * A test that ctest knows; without `known` only its own file names the program, as before the program is built.
     */
    void Test(
      const std::string& name,
      const std::string& program,
      const std::string& argument = "",
      const bool disabled = false,
      const bool known = true
    )
    {
      tests += std::string(anyTest ? "," : "") + R"({"name":")" + name + R"(",)";
      if (known) {
        tests +=
          R"("command":["C:/w/build/)" + program + "\"" + (argument.empty() ? "" : ",\"C:/w/" + argument + "\"") + "],";
      }
      tests += R"("properties":[{"name":"LABELS","value":["Existing"]})";
      tests += std::string(disabled ? R"(,{"name":"DISABLED","value":true})" : "") + "]}";
      testFiles += "add_test([=[" + name + "]=] \"C:/w/build/" + program + "\")\n";
      anyTest = true;
    }

    [[nodiscard]] RawBuild Raw() const
    {
      RawBuild raw;
      raw.sourceRoot = "C:/w";
      raw.buildRoot = "C:\\w\\build";
      raw.statements = statements;
      raw.includes = includes;
      raw.testsJson = tests + "]}";
      raw.testFiles = testFiles;
      raw.globs = globs;
      raw.parts = "game scfa_mesh_auto_lod_tests\nserver scfa_seat_tests\n";
      raw.products = "game scfa_main\nserver server\nheadless headless\n";
      return raw;
    }
  };

  std::string Object(
    const std::string& path
  )
  {
    return kEngine + path + ".obj";
  }

  /**
   * The engine as Windows builds it, with or without the programs that only server mode has.
   */
  Build Engine()
  {
    Build build;
    const std::string pch = std::string(kEngine) + "cmake_pch.cxx";
    build.statements =
      "cmake_ninja_workdir = C$:/w/build/\n"
      "build build.ninja: RERUN_CMAKE | C$:/w/CMakeLists.txt C$:/w/src/sources.cmake C$:/w/src/sim_sources.cmake "
      "C$:/w/cmake/ScfaTests.cmake C$:/w/cmake/pgo/names.txt C$:/tools/cmake/Modules/CMakeCXXInformation.cmake\n"
      "build generated/Switches.h: CUSTOM_COMMAND C$:/w/docs/SWITCHES.md || cmake_object_order_depends_target_x\n"
      "  COMMAND = cmake -P gen.cmake\n"
      "build generated/Names.h: CUSTOM_COMMAND\n" // runs for every build and names nothing that it reads
      "  COMMAND = cmake -P names.cmake\n"
      "build " +
      pch + ".obj: CXX_COMPILER__scfa_engine_unscanned_Release C$:/w/build/" + pch + " | " + std::string(kEngine) +
      "cmake_pch.hxx\n  FLAGS = /O2\n"
      "build " +
      pch + ".pch: phony " + pch + ".obj\n";
    build.Includes(pch + ".obj", {"src/scfa/core/Common.h"});
    for (const char* source :
         {"moho/mesh/MeshAutoLod.cpp",
          "moho/render/lights/SimLights.cpp",
          "moho/sim/Sim.cpp",
          "moho/a/Util.cpp",
          "moho/b/Util.cpp"}) {
      build.statements += Compile("scfa_engine", Object(source), std::string("src/") + source, "", true);
    }
    build.Includes(
      Object("moho/mesh/MeshAutoLod.cpp"), {"src/moho/mesh/MeshAutoLod.h", "src/legacy/containers/Vector.h"}
    );
    build.Includes(
      Object("moho/render/lights/SimLights.cpp"), {"src/moho/render/lights/SimLights.h", "build/generated/Names.h"}
    );
    build.Includes(Object("moho/sim/Sim.cpp"), {"src/legacy/containers/Vector.h", "build/generated/Switches.h"});
    build.Includes(Object("moho/a/Util.cpp"), {"src/moho/a/Util.h"});
    build.Includes(Object("moho/b/Util.cpp"), {"src/moho/b/Util.h"});

    const std::vector<std::string> sim{
      Object("moho/render/lights/SimLights.cpp"),
      Object("moho/sim/Sim.cpp"),
      Object("moho/a/Util.cpp"),
      Object("moho/b/Util.cpp")
    };
    std::vector<std::string> all{Object("moho/mesh/MeshAutoLod.cpp")};
    all.insert(all.end(), sim.begin(), sim.end());

    // Sources that each program compiles itself.
    for (const char* target : {"scfa_main", "headless", "server"}) {
      const std::string object = std::string("src/CMakeFiles/") + target + ".dir/server/EffectOpEncoder.cpp.obj";
      build.statements += Compile(target, object, "src/server/EffectOpEncoder.cpp");
      build.Includes(object, {"src/server/EffectOpEncoder.h"});
    }
    build.statements +=
      Compile("server", "src/CMakeFiles/server.dir/server/RestListener.cpp.obj", "src/server/RestListener.cpp");
    build.Includes("src/CMakeFiles/server.dir/server/RestListener.cpp.obj", {"src/server/RestListener.h"});

    std::vector<std::string> inputs = all;
    inputs.push_back("src/CMakeFiles/scfa_main.dir/server/EffectOpEncoder.cpp.obj");
    build.statements += Link("scfa_main", "src/main_x64.exe", inputs);
    build.statements += "build faf_main: phony src/main_x64.exe\n"; // an older name of the same program
    inputs = sim;
    inputs.push_back("src/CMakeFiles/headless.dir/server/EffectOpEncoder.cpp.obj");
    // The whole object library has to be built first. That is no input: the mesh code is not in this program.
    build.statements +=
      Link("headless", "src/headless_x64.exe", inputs, "cmake_object_order_depends_target_scfa_engine");
    inputs = sim;
    inputs.push_back("src/CMakeFiles/server.dir/server/RestListener.cpp.obj");
    inputs.push_back("src/CMakeFiles/server.dir/server/EffectOpEncoder.cpp.obj");
    build.statements += Link("server", "src/server_x64.exe", inputs, "cmake_object_order_depends_target_scfa_engine");

    // Tests: one on the whole engine, one on the simulation with a server source of its own, one on two sources.
    const auto test = [&](
                        const std::string& target,
                        const std::string& source,
                        std::vector<std::string> with,
                        const std::string& definitions = ""
                      ) {
      const std::string object = "tests/CMakeFiles/" + target + ".dir/" + source + ".obj";
      build.statements += Compile(target, object, "tests/" + source, definitions);
      build.Includes(object, {"tests/TestSupport.h"});
      with.insert(with.begin(), object);
      build.statements += Link(target, "tests/" + target + ".exe", with);
    };
    test("scfa_mesh_auto_lod_tests", "mesh/MeshAutoLodTests.cpp", all);
    build.Test("mesh_auto_lod", "tests/scfa_mesh_auto_lod_tests.exe", "", false, false);
    build.statements += Compile(
      "scfa_seat_tests",
      "tests/CMakeFiles/scfa_seat_tests.dir/__/src/server/RestListener.cpp.obj",
      "src/server/RestListener.cpp"
    );
    build.Includes(
      "tests/CMakeFiles/scfa_seat_tests.dir/__/src/server/RestListener.cpp.obj", {"src/server/RestListener.h"}
    );
    std::vector<std::string> seat = sim;
    seat.push_back("tests/CMakeFiles/scfa_seat_tests.dir/__/src/server/RestListener.cpp.obj");
    test("scfa_seat_tests", "server/SeatTests.cpp", seat);
    build.Test("server_seat", "tests/scfa_seat_tests.exe");
    build.statements += Compile(
      "scfa_effect_op_encoder_tests",
      "tests/CMakeFiles/scfa_effect_op_encoder_tests.dir/__/src/server/EffectOpEncoder.cpp.obj",
      "src/server/EffectOpEncoder.cpp"
    );
    build.Includes(
      "tests/CMakeFiles/scfa_effect_op_encoder_tests.dir/__/src/server/EffectOpEncoder.cpp.obj",
      {"src/server/EffectOpEncoder.h"}
    );
    test(
      "scfa_effect_op_encoder_tests",
      "server/EffectOpEncoderTests.cpp",
      {"tests/CMakeFiles/scfa_effect_op_encoder_tests.dir/__/src/server/EffectOpEncoder.cpp.obj"}
    );
    build.Test("effect_op_encoder", "tests/scfa_effect_op_encoder_tests.exe");
    // The Lua tests load the engine's hooks from a folder that a definition names, and a golden file as an argument.
    test("scfa_lua_tests", "lua/LuaTests.cpp", sim, "-DSCFA_HOOK_LUA_DIR=\\\"C:/w/data/scfa/lua\\\"");
    build.statements += Compile(
      "scfa_lua_tests",
      "tests/CMakeFiles/scfa_lua_tests.dir/lua/ScrMauiMovieTests.cpp.obj",
      "tests/lua/ScrMauiMovieTests.cpp"
    );
    build.Includes("tests/CMakeFiles/scfa_lua_tests.dir/lua/ScrMauiMovieTests.cpp.obj", {"tests/TestSupport.h"});
    build.Test("lua", "tests/scfa_lua_tests.exe", "tests/lua/golden.txt");
    build.Test("off", "tests/scfa_lua_tests.exe", "", true);
    return build;
  }

  Policy ThePolicy(
    const std::vector<std::string>& configurations = {"windows-x64"}
  )
  {
    std::string list;
    for (const std::string& name : configurations) {
      list += (list.empty() ? "\"" : ",\"") + name + "\"";
    }
    const auto policy = ReadPolicy(
      R"({"kind":"scfa-plan-policy","version":1,"configurations":[)" + list +
      R"(],"replay_programs":["headless","server"],"modules":[
        {"name":"deterministic math","replay":"extended","paths":["^src/legacy/math/"]},
        {"name":"engine","paths":["^src/"]},{"name":"tests","paths":["^tests/"]},{"name":"game data","paths":["^data/"]},
        {"name":"build","paths":["^cmake/","CMakeLists\\.txt$"]},{"name":"guides","paths":["^docs/","\\.md$"]}],
        "prose":["^(?!docs/SWITCHES\\.md$).*\\.md$"],"planner":["^tools/plan/"],
        "ties":[{"paths":["^data/maps/"],"tests":["server_seat"],"why":"the seats are read from a map"},
                {"paths":["^docs/NAMES\\.md$"],"makes":["generated/Names.h"],"why":"a step writes the names from it"},
                {"paths":["^docs/ELSEWHERE\\.md$"],"makes":["generated/Absent.h"],"why":"another build writes it"},
                {"paths":["^src/moho/mesh/[a-z]+\\.hlsl$"],"makes":["src/moho/mesh/MeshAutoLod.h"],
                 "why":"the header holds the shader's text, checked in"}]})"
    );
    EXPECT_TRUE(policy.has_value()) << (policy ? "" : policy.error());
    return *policy;
  }

  Graph GraphOf(
    const Build& build,
    const std::string& configuration = "windows-x64"
  )
  {
    auto graph = ReadBuild(build.Raw());
    EXPECT_TRUE(graph.has_value()) << (graph ? "" : graph.error());
    graph->configuration = configuration;
    graph->commit = "c0ffee";
    graph->tree = "7ee";
    return *graph;
  }

  struct Answer
  {
    std::string text;
    JsonNode json;

    [[nodiscard]] const JsonNode& Configuration(
      const std::string& name = "windows-x64"
    ) const
    {
      for (const JsonNode& configuration : json.Get("configurations")->items) {
        if (configuration.String("name") == name) {
          return configuration;
        }
      }
      ADD_FAILURE() << "the plan has no configuration " << name;
      return json;
    }

    [[nodiscard]] std::set<std::string> Names(
      const char* list,
      const char* key,
      const std::string& configuration = "windows-x64"
    ) const
    {
      std::set<std::string> names;
      for (const JsonNode& item : Configuration(configuration).Get(list)->items) {
        names.insert(key == nullptr ? item.text : item.String(key));
      }
      return names;
    }

    [[nodiscard]] std::set<std::string> Tests(
      const std::string& configuration = "windows-x64"
    ) const
    {
      return Names("tests", "name", configuration);
    }

    [[nodiscard]] std::set<std::string> Programs() const
    {
      return Names("products", "part");
    }

    [[nodiscard]] std::string Replay() const
    {
      return json.Get("replay")->String("required");
    }

    [[nodiscard]] std::set<std::string> Flags() const
    {
      std::set<std::string> kinds;
      for (const JsonNode& flag : json.Get("flags")->items) {
        kinds.insert(flag.String("kind") + " " + flag.String("path"));
      }
      return kinds;
    }
  };

  Answer PlanOf(
    Request request
  )
  {
    request.base = "base";
    request.head = "head";
    if (request.policy.version == 0) {
      request.policy = ThePolicy();
    }
    Answer answer;
    answer.text = MakePlan(request);
    const std::vector<std::string> errors = CheckPlan(answer.text);
    EXPECT_TRUE(errors.empty()) << (errors.empty() ? "" : errors.front()) << "\n" << answer.text;
    answer.json = *scfa::online::ParseJson(answer.text);
    return answer;
  }

  Answer PlanOf(
    const std::vector<Change>& changes
  )
  {
    Request request;
    request.changes = changes;
    request.snapshots.push_back({GraphOf(Engine()), {}});
    request.existing.replay = "none";
    return PlanOf(std::move(request));
  }

  using Set = std::set<std::string>;

  // ---- The graph of a build ----

  TEST(
    PlanGraph,
    KeepsALinksInputsInTheirOrderAndWhatOnlyComesFirstApart
  )
  {
    const Graph graph = GraphOf(Engine());
    const std::vector<int> makers = Makers(graph);
    const int headless = graph.Find("@build/src/headless_x64.exe");
    ASSERT_GE(headless, 0);
    const Edge& link = graph.edges[makers[headless]];
    ASSERT_EQ(link.named, 5);
    EXPECT_EQ(graph.nodes[link.inputs[0]], "@build/" + Object("moho/render/lights/SimLights.cpp"));
    EXPECT_EQ(graph.nodes[link.inputs[4]], "@build/src/CMakeFiles/headless.dir/server/EffectOpEncoder.cpp.obj");
    ASSERT_EQ(link.orderOnly.size(), 1U);
    EXPECT_EQ(graph.nodes[link.orderOnly[0]], "@build/cmake_object_order_depends_target_scfa_engine");
    // A file of the compiler is no file of the checkout: counted, and not kept.
    EXPECT_EQ(graph.Find("C:/tools/cmake/Modules/CMakeCXXInformation.cmake"), -1);
    EXPECT_GE(graph.outside, 1);
    EXPECT_EQ(graph.cmakeInputs.size(), 5U);
  }

  TEST(
    PlanGraph,
    TakesATestsProgramFromCtestsOwnFileBeforeItIsBuilt
  )
  {
    const Graph graph = GraphOf(Engine());
    const auto found = std::ranges::find(graph.tests, "mesh_auto_lod", &scfa::plan::Test::name);
    ASSERT_NE(found, graph.tests.end());
    ASSERT_EQ(found->command.size(), 1U);
    EXPECT_EQ(found->command[0], "@build/tests/scfa_mesh_auto_lod_tests.exe");
    const auto lua = std::ranges::find(graph.tests, "lua", &scfa::plan::Test::name);
    ASSERT_EQ(lua->command.size(), 2U);
    EXPECT_EQ(lua->command[1], "tests/lua/golden.txt");
    EXPECT_TRUE(std::ranges::find(graph.tests, "off", &scfa::plan::Test::name)->disabled);
  }

  TEST(
    PlanGraph,
    ComesBackFromItsSnapshotAsItWas
  )
  {
    Build build = Engine();
    build.globs = "file(GLOB_RECURSE NEW_GLOB LIST_DIRECTORIES false \"C:/w/data/scfa/*\")\n"
                  "file(GLOB NEW_GLOB LIST_DIRECTORIES true \"C:/w/build/generated/*.h\")\n";
    const Graph graph = GraphOf(build);
    ASSERT_EQ(graph.globs.size(), 1U); // what a build writes is listed by no commit
    const auto back = ReadGraph(WriteGraph(graph));
    ASSERT_TRUE(back.has_value()) << back.error();
    EXPECT_EQ(WriteGraph(*back), WriteGraph(graph));
    EXPECT_EQ(back->globs[0].folder, "data/scfa");
    EXPECT_TRUE(back->globs[0].recurse);
  }

  TEST(
    PlanGraph,
    RefusesASnapshotThatIsCutOrOfAnotherLayout
  )
  {
    const std::string text = WriteGraph(GraphOf(Engine()));
    EXPECT_FALSE(ReadGraph(text.substr(0, text.size() / 2)).has_value());
    std::string other = text;
    other.replace(other.find("\"schema\":1"), 10, "\"schema\":9");
    EXPECT_FALSE(ReadGraph(other).has_value());
    std::string wild = text;
    wild.replace(wild.find("\"in\":\""), 6, "\"in\":\"99999 ");
    EXPECT_FALSE(ReadGraph(wild).has_value());
    EXPECT_FALSE(ReadGraph("{}").has_value());
  }

  TEST(
    PlanGraph,
    ABuildWithoutWhatCMakeReadIsNoGraph
  )
  {
    RawBuild raw = Engine().Raw();
    raw.statements.erase(
      raw.statements.find("build build.ninja"),
      raw.statements.find("build generated") - raw.statements.find("build build.ninja")
    );
    EXPECT_FALSE(ReadBuild(raw).has_value());
  }

  // ---- What a change reaches ----

  TEST(
    Plan,
    ARenderersSourceReachesTheGameAndItsTestAndNoServer
  )
  {
    const Answer plan = PlanOf({{'M', "src/moho/mesh/MeshAutoLod.cpp"}});
    EXPECT_EQ(plan.Programs(), Set{"game"});
    EXPECT_EQ(plan.Tests(), Set{"mesh_auto_lod"});
    EXPECT_EQ(plan.Names("targets", nullptr), (Set{"scfa_main", "scfa_mesh_auto_lod_tests"}));
    EXPECT_EQ(plan.Replay(), "none");
  }

  TEST(
    Plan,
    ASimulationSourceInARenderFolderReachesTheServerAndTheRecordedGames
  )
  {
    const Answer plan = PlanOf({{'M', "src/moho/render/lights/SimLights.cpp"}});
    EXPECT_EQ(plan.Programs(), (Set{"game", "headless", "server"}));
    EXPECT_TRUE(plan.Tests().contains("server_seat"));
    EXPECT_EQ(plan.Replay(), "core");
    EXPECT_NE(plan.json.Get("replay")->Get("why")->items.front().text.find("SimLights.cpp"), std::string::npos);
  }

  TEST(
    Plan,
    AServersSourceReachesTheServerAndTheTestThatCompilesItToo
  )
  {
    const Answer plan = PlanOf({{'M', "src/server/RestListener.cpp"}});
    EXPECT_EQ(plan.Programs(), Set{"server"});
    EXPECT_EQ(plan.Tests(), Set{"server_seat"});
    EXPECT_EQ(plan.Replay(), "core"); // the server runs the simulation
  }

  TEST(
    Plan,
    ASourceThatFourProgramsCompileReachesEachOfThem
  )
  {
    const Answer plan = PlanOf({{'M', "src/server/EffectOpEncoder.cpp"}});
    EXPECT_EQ(plan.Programs(), (Set{"game", "headless", "server"}));
    EXPECT_EQ(plan.Tests(), Set{"effect_op_encoder"});
  }

  TEST(
    Plan,
    AHeaderReachesEveryFileThatIncludesIt
  )
  {
    EXPECT_EQ(PlanOf({{'M', "src/moho/mesh/MeshAutoLod.h"}}).Programs(), Set{"game"});
    const Answer shared = PlanOf({{'M', "src/legacy/containers/Vector.h"}});
    EXPECT_EQ(shared.Programs(), (Set{"game", "headless", "server"}));
    EXPECT_EQ(shared.Tests(), (Set{"lua", "mesh_auto_lod", "server_seat"}));
    EXPECT_EQ(shared.Replay(), "core");
  }

  TEST(
    Plan,
    AHeaderOfThePrecompiledOneReachesEveryObjectThatUsesIt
  )
  {
    const Answer plan = PlanOf({{'M', "src/scfa/core/Common.h"}});
    EXPECT_EQ(plan.Programs(), (Set{"game", "headless", "server"}));
    EXPECT_TRUE(plan.Tests().contains("mesh_auto_lod"));
    // What compiles without it stays out.
    EXPECT_FALSE(plan.Tests().contains("effect_op_encoder"));
  }

  TEST(
    Plan,
    AGuideThatABuildReadsIsNoProse
  )
  {
    const Answer switches = PlanOf({{'M', "docs/SWITCHES.md"}});
    EXPECT_EQ(switches.json.Get("changes")->items[0].String("kind"), "build-input");
    EXPECT_EQ(switches.Programs(), (Set{"game", "headless", "server"}));
    EXPECT_EQ(switches.Replay(), "core");

    const Answer guide = PlanOf({{'M', "docs/PERFORMANCE.md"}});
    EXPECT_EQ(guide.json.Get("changes")->items[0].String("kind"), "prose");
    EXPECT_TRUE(guide.Programs().empty());
    EXPECT_TRUE(guide.Tests().empty());
    EXPECT_EQ(guide.json.String("nothing_because"), "only text for people changed");
    EXPECT_EQ(guide.Replay(), "none");
  }

  TEST(
    Plan,
    AFileThatATestReadsWhenItRunsReachesThatTest
  )
  {
    EXPECT_EQ(PlanOf({{'M', "data/scfa/lua/userInit.lua"}}).Tests(), Set{"lua"}); // a folder in a definition
    EXPECT_EQ(PlanOf({{'M', "tests/lua/golden.txt"}}).Tests(), Set{"lua"});       // an argument of the test
    EXPECT_EQ(PlanOf({{'M', "data/maps/x.scmap"}}).Tests(), Set{"server_seat"});  // a tie of the policy
  }

  TEST(
    Plan,
    AChangedTestHasToRunSomewhere
  )
  {
    // Windows builds the changed file into its Lua tests; Linux has Lua tests too, built of other files.
    Build linux = Engine();
    const std::string object = "tests/CMakeFiles/scfa_lua_tests.dir/lua/ScrMauiMovieTests.cpp.obj";
    const std::size_t at = linux.statements.find("build " + object);
    linux.statements.erase(at, linux.statements.find("\nbuild ", at + 1) + 1 - at);
    const Change change{'A', "tests/lua/ScrMauiMovieTests.cpp"};

    Request both;
    both.policy = ThePolicy({"windows-x64", "linux-x64"});
    both.changes = {change};
    Graph windows = GraphOf(Engine());
    // The object belongs to the test program here.
    const int program = windows.Find("@build/tests/scfa_lua_tests.exe");
    Edge& link = windows.edges[Makers(windows)[program]];
    link.inputs.insert(link.inputs.begin(), windows.Find("@build/" + object));
    ++link.named;
    both.snapshots = {{windows, {}}, {GraphOf(linux, "linux-x64"), {}}};
    const Answer runs = PlanOf(both);
    EXPECT_EQ(runs.Tests("windows-x64"), Set{"lua"});
    EXPECT_TRUE(runs.Tests("linux-x64").empty()); // another Lua suite is no run of this test
    EXPECT_TRUE(runs.Flags().empty());

    Request alone;
    alone.policy = ThePolicy({"linux-x64"});
    alone.changes = {change};
    alone.snapshots = {{GraphOf(linux, "linux-x64"), {}}};
    EXPECT_EQ(PlanOf(alone).Flags(), Set{"test-without-a-run tests/lua/ScrMauiMovieTests.cpp"});

    // Where a configuration builds everything, nothing was looked at there: the plan says so and claims no run.
    Request open;
    open.policy = ThePolicy({"linux-x64", "macos-arm64"});
    open.changes = {change};
    open.snapshots = {{GraphOf(linux, "linux-x64"), {}}};
    EXPECT_EQ(PlanOf(open).Flags(), Set{"test-run-not-shown tests/lua/ScrMauiMovieTests.cpp"});
  }

  TEST(
    Plan,
    ATestThatIsSwitchedOffIsNamedAndNotCounted
  )
  {
    const Answer plan = PlanOf({{'M', "tests/lua/LuaTests.cpp"}});
    EXPECT_EQ(plan.Tests(), Set{"lua"});
    const JsonNode* flags = plan.Configuration().Get("flags");
    ASSERT_EQ(flags->items.size(), 1U);
    EXPECT_EQ(flags->items[0].String("kind"), "disabled-test");
  }

  // ---- Where the graph no longer holds ----

  TEST(
    Plan,
    AChangeToWhatCMakeReadsAsksForEverything
  )
  {
    for (const char* path : {
           "src/sources.cmake", "CMakeLists.txt", "cmake/ScfaTests.cmake", "cmake/New.cmake", "tests/new/CMakeLists.txt"
         }) {
      const Answer plan = PlanOf({{'M', path}});
      EXPECT_EQ(plan.Configuration().String("state"), "everything") << path;
      EXPECT_FALSE(plan.Configuration().Get("reasons")->items.empty()) << path;
      EXPECT_TRUE(plan.Tests().empty());
      EXPECT_EQ(plan.Replay(), "core") << path; // nothing shows that the simulation is out of reach
    }
    // A file that CMake read is one by the build's own word, whatever its name; one that only looks like CMake's is
    // one by its name, before any build has read it.
    const Answer read = PlanOf({{'M', "cmake/pgo/names.txt"}});
    EXPECT_EQ(read.Configuration().String("state"), "everything");
    EXPECT_NE(read.Configuration().Get("reasons")->items[0].text.find("is read by CMake"), std::string::npos);
    const Answer named = PlanOf({{'A', "cmake/New.cmake"}});
    EXPECT_NE(named.Configuration().Get("reasons")->items[0].text.find("describes a build"), std::string::npos);
  }

  TEST(
    Plan,
    AMovedSourceCountsAtBothPlaces
  )
  {
    // Moved without its list: the old place is in the graph, and what it was linked into has to be built again.
    const Answer moved = PlanOf({{'D', "src/moho/mesh/MeshAutoLod.cpp"}, {'A', "src/moho/mesh/lod/MeshAutoLod.cpp"}});
    EXPECT_EQ(moved.Programs(), Set{"game"});
    EXPECT_EQ(moved.Configuration().Get("notes")->items.size(), 1U); // the new place is compiled by nothing yet
    // With its list, CMake writes another build.
    const Answer listed = PlanOf(
      {{'D', "src/moho/mesh/MeshAutoLod.cpp"}, {'A', "src/moho/mesh/lod/MeshAutoLod.cpp"}, {'M', "src/sources.cmake"}}
    );
    EXPECT_EQ(listed.Configuration().String("state"), "everything");
  }

  TEST(
    Plan,
    ANewHeaderMayBeFoundBeforeOneOfItsName
  )
  {
    const Answer plan = PlanOf({{'A', "src/moho/Util.h"}});
    EXPECT_EQ(plan.Programs(), (Set{"game", "headless", "server"})); // whoever includes a/Util.h or b/Util.h
    EXPECT_TRUE(PlanOf({{'A', "src/moho/Fresh.h"}}).Programs().empty());
  }

  TEST(
    Plan,
    WithoutACompilesIncludesAChangedHeaderCountsForIt
  )
  {
    Build build = Engine();
    const std::string record = Object("moho/sim/Sim.cpp") + ": #deps";
    const std::size_t at = build.includes.find(record);
    build.includes.replace(build.includes.find("(VALID)", at), 7, "(STALE)"); // an old record proves nothing
    Request request;
    request.changes = {{'M', "src/moho/mesh/MeshAutoLod.h"}};
    request.snapshots.push_back({GraphOf(build), {}});
    request.existing.replay = "none";
    const Answer plan = PlanOf(request);
    EXPECT_EQ(plan.Programs(), (Set{"game", "headless", "server"}));
    EXPECT_EQ(plan.Configuration().Get("graph")->Number("without_includes"), 1.0);
  }

  TEST(
    Plan,
    AFileMoreInAFolderThatCMakeListsAsksForEverything
  )
  {
    Build build = Engine();
    build.globs = "file(GLOB_RECURSE NEW_GLOB LIST_DIRECTORIES false \"C:/w/data/scfa/*\")\n";
    Request request;
    request.snapshots.push_back({GraphOf(build), {}});
    request.existing.replay = "none";
    request.changes = {{'A', "data/scfa/lua/new.lua"}};
    EXPECT_EQ(PlanOf(request).Configuration().String("state"), "everything");
    request.changes = {{'M', "data/scfa/lua/userInit.lua"}}; // a changed file is the same list
    EXPECT_EQ(PlanOf(request).Configuration().String("state"), "planned");
  }

  TEST(
    Plan,
    ASnapshotOlderThanTheBaseHoldsUnlessTheBuildChangedSince
  )
  {
    Request request;
    request.changes = {{'M', "src/moho/mesh/MeshAutoLod.cpp"}};
    request.existing.replay = "none";
    request.snapshots.push_back({GraphOf(Engine()), {{'M', "src/moho/sim/Sim.cpp"}, {'M', "docs/PERFORMANCE.md"}}});
    const Answer holds = PlanOf(request);
    EXPECT_EQ(holds.Configuration().String("state"), "planned");
    EXPECT_EQ(holds.Programs(), Set{"game"}); // what changed before the base is the base's own, and not this change
    request.snapshots[0].drift.push_back({'M', "src/sim_sources.cmake"});
    const Answer stale = PlanOf(request);
    EXPECT_EQ(stale.Configuration().String("state"), "everything");
    EXPECT_NE(stale.Configuration().Get("reasons")->items[0].text.find("since the snapshot"), std::string::npos);
  }

  TEST(
    Plan,
    AConfigurationWithoutAGraphAsksForEverything
  )
  {
    Request request;
    request.policy = ThePolicy({"windows-x64", "linux-x64"});
    request.changes = {{'M', "src/moho/mesh/MeshAutoLod.cpp"}};
    request.snapshots.push_back({GraphOf(Engine()), {}});
    request.existing.replay = "smoke";
    const Answer plan = PlanOf(request);
    EXPECT_EQ(plan.Configuration("windows-x64").String("state"), "planned");
    EXPECT_EQ(plan.Configuration("linux-x64").String("state"), "no-graph");
    EXPECT_EQ(plan.json.Get("replay")->String("derived"), "unknown");
    EXPECT_EQ(plan.Replay(), "core");
  }

  TEST(
    Plan,
    APathThatNothingKnowsAsksForEverything
  )
  {
    const Answer plan = PlanOf({{'M', "runs/output.bin"}});
    EXPECT_TRUE(plan.json.Bool("everything"));
    EXPECT_EQ(plan.Configuration().String("state"), "everything");
  }

  TEST(
    Plan,
    AChangeToThePlannerIsNotJudgedByItsOwnPlan
  )
  {
    const auto reason = [](const Answer& plan) {
      for (const JsonNode& item : plan.json.Get("reasons")->items) {
        if (item.text.find("may not judge itself") != std::string::npos) {
          return item.text;
        }
      }
      return std::string();
    };
    const Answer plan = PlanOf({{'M', "tools/plan/policy.json"}, {'M', "docs/PERFORMANCE.md"}});
    EXPECT_TRUE(plan.json.Bool("everything"));
    EXPECT_EQ(plan.Configuration().String("state"), "everything");
    EXPECT_TRUE(reason(plan).starts_with("tools/plan/policy.json is part of the planner")) << plan.text;
    // Many of them are one reason, which names the first.
    const Answer many = PlanOf(
      {{'M', "tools/plan/a.cpp"},
       {'M', "tools/plan/b.cpp"},
       {'M', "tools/plan/c.cpp"},
       {'M', "tools/plan/d.cpp"},
       {'M', "tools/plan/e.cpp"}}
    );
    EXPECT_TRUE(reason(many).starts_with("tools/plan/a.cpp, tools/plan/b.cpp, tools/plan/c.cpp and 2 more are part"))
      << many.text;
  }

  // ---- The recorded games ----

  TEST(
    Plan,
    TodaysRulesStayAndTheGraphOnlyAdds
  )
  {
    Request request;
    request.snapshots.push_back({GraphOf(Engine()), {}});
    request.changes = {{'M', "src/moho/mesh/MeshAutoLod.cpp"}};
    request.existing.replay = "smoke"; // today every change to code plays three games
    Answer plan = PlanOf(request);
    EXPECT_EQ(plan.json.Get("replay")->String("derived"), "none");
    EXPECT_EQ(plan.Replay(), "smoke");

    request.changes = {{'M', "src/moho/render/lights/SimLights.cpp"}};
    plan = PlanOf(request);
    EXPECT_EQ(plan.json.Get("replay")->String("derived"), "core"); // today's folders do not name this file
    EXPECT_EQ(plan.Replay(), "core");

    request.existing.replay = "extended";
    EXPECT_EQ(PlanOf(request).Replay(), "extended");
  }

  TEST(
    Plan,
    APartThatAsksForTheExtendedSetGetsItWhenItReachesTheSimulation
  )
  {
    Build build = Engine();
    build.statements += Compile("scfa_engine", Object("legacy/math/X87Math.cpp"), "src/legacy/math/X87Math.cpp");
    const std::string link = "build src/headless_x64.exe: CXX_EXECUTABLE_LINKER__headless_Release";
    build.statements.insert(build.statements.find(link) + link.size(), " " + Object("legacy/math/X87Math.cpp"));
    Request request;
    request.snapshots.push_back({GraphOf(build), {}});
    request.existing.replay = "core";
    request.changes = {{'M', "src/legacy/math/X87Math.cpp"}};
    EXPECT_EQ(PlanOf(request).Replay(), "extended");
    // Not planned: the part alone decides.
    request.changes.push_back({'M', "CMakeLists.txt"});
    EXPECT_EQ(PlanOf(request).Replay(), "extended");
  }

  // ---- A plan that may be used ----

  TEST(
    PlanCheck,
    RefusesWhatTheLayoutDoesNotHave
  )
  {
    const std::string plan = PlanOf({{'M', "src/moho/mesh/MeshAutoLod.cpp"}}).text;
    ASSERT_TRUE(CheckPlan(plan).empty());
    const auto with = [&](const std::string& from, const std::string& to) {
      std::string changed = plan;
      const std::size_t at = changed.find(from);
      EXPECT_NE(at, std::string::npos) << from;
      changed.replace(at, from.size(), to);
      return CheckPlan(changed);
    };
    EXPECT_FALSE(with("\"dirty\":", "\"skip\":true,\"dirty\":").empty()); // a key more
    EXPECT_FALSE(with("\"state\":\"planned\"", "\"state\":\"fine\"").empty());
    EXPECT_FALSE(with("\"schema\":1", "\"schema\":2").empty());
    EXPECT_FALSE(with("\"required\":\"none\"", "\"required\":\"few\"").empty());
    EXPECT_FALSE(with("\"head\":\"head\"", "\"head\":\"\"").empty());
    EXPECT_FALSE(with("\"policy\":1", "\"policy\":0").empty());
    EXPECT_FALSE(CheckPlan("").empty());
    EXPECT_FALSE(CheckPlan("{}").empty());
    EXPECT_FALSE(CheckPlan(plan.substr(0, plan.size() / 2)).empty());
    EXPECT_FALSE(DescribePlan("{}").has_value());
  }

  TEST(
    PlanCheck,
    RefusesAPlanThatChoosesNothingWithoutAReason
  )
  {
    // The plan of a change that reaches nothing says so. Without that line it would be an empty run that passes.
    const std::string nothing = PlanOf({{'M', "docs/PERFORMANCE.md"}}).text;
    std::string silent = nothing;
    const std::string reason = "\"nothing_because\":\"only text for people changed\"";
    silent.replace(silent.find(reason), reason.size(), "\"nothing_because\":\"\"");
    EXPECT_FALSE(CheckPlan(silent).empty());

    // A configuration that is not planned has to say why, and may choose nothing by itself.
    const std::string widened = PlanOf({{'M', "CMakeLists.txt"}}).text;
    std::string mute = widened;
    const std::size_t at = mute.find("\"reasons\":[\"", mute.find("\"state\":\"everything\""));
    mute.replace(at, mute.find(']', at) + 1 - at, "\"reasons\":[]");
    EXPECT_FALSE(CheckPlan(mute).empty());
  }

  TEST(
    PlanCheck,
    RefusesFewerRecordedGamesThanTodaysRulesAsk
  )
  {
    Request request;
    request.snapshots.push_back({GraphOf(Engine()), {}});
    request.changes = {{'M', "src/moho/mesh/MeshAutoLod.cpp"}};
    request.existing.replay = "core";
    std::string plan = PlanOf(request).text;
    plan.replace(plan.find("\"required\":\"core\""), 17, "\"required\":\"none\"");
    EXPECT_FALSE(CheckPlan(plan).empty());
  }

  TEST(
    PlanCheck,
    DescribesEachDecisionWithTheFilesThatLedToIt
  )
  {
    const auto text = DescribePlan(PlanOf({{'M', "src/server/RestListener.cpp"}}).text);
    ASSERT_TRUE(text.has_value());
    EXPECT_NE(text->find("builds server (server): src/server/RestListener.cpp -> "), std::string::npos) << *text;
    EXPECT_NE(text->find("runs server_seat: src/server/RestListener.cpp -> "), std::string::npos) << *text;
  }

  // ---- The same program from two builds ----

  TEST(
    PlanCompare,
    FindsAnotherOrderAnotherSetAndOtherSettings
  )
  {
    const Graph before = GraphOf(Engine());
    EXPECT_TRUE(CompareLinks(before, before, "headless", "headless").empty());
    // An older name of a target names the same program.
    EXPECT_TRUE(CompareLinks(before, before, "scfa_main", "faf_main").empty());

    const auto changed = [&](const std::string& from, const std::string& to) {
      Build build = Engine();
      const std::size_t link = build.statements.find("build src/headless_x64.exe");
      const std::size_t at = build.statements.find(from, link);
      EXPECT_NE(at, std::string::npos) << from;
      build.statements.replace(at, from.size(), to);
      return CompareLinks(before, GraphOf(build), "headless", "headless");
    };
    // Two files of one name in two folders, exchanged: the same set in another order.
    const std::string a = Object("moho/a/Util.cpp");
    const std::string b = Object("moho/b/Util.cpp");
    const auto swapped = changed(a + " " + b, b + " " + a);
    ASSERT_EQ(swapped.size(), 1U);
    EXPECT_EQ(swapped[0].what, "order");
    EXPECT_NE(swapped[0].detail.find("src/moho/a/Util.cpp"), std::string::npos);

    const auto missing = changed(" " + Object("moho/sim/Sim.cpp"), "");
    EXPECT_TRUE(std::ranges::any_of(missing, [](const Difference& difference) {
      return difference.what == "only in the first" && difference.detail == "object of src/moho/sim/Sim.cpp";
    }));
    const auto twice = changed(a + " ", a + " " + a + " ");
    EXPECT_TRUE(std::ranges::any_of(twice, [](const Difference& difference) {
      return difference.what == "linked twice";
    }));
    EXPECT_TRUE(
      std::ranges::any_of(changed("/machine:x64", "/machine:x64 /opt:noref"), [](const Difference& difference) {
      return difference.what == "linked with other settings";
    })
    );

    // The same sources compiled by another target, in another folder, with the same settings: no difference.
    Build apart = Engine();
    std::string& text = apart.statements;
    for (std::size_t at = text.find("scfa_engine.dir"); at != std::string::npos;
         at = text.find("scfa_engine.dir", at)) {
      text.replace(at, 15, "scfa_sim_only.dir");
    }
    std::string& includes = apart.includes;
    for (std::size_t at = includes.find("scfa_engine.dir"); at != std::string::npos;
         at = includes.find("scfa_engine.dir", at)) {
      includes.replace(at, 15, "scfa_sim_only.dir");
    }
    EXPECT_TRUE(CompareLinks(before, GraphOf(apart), "headless", "headless").empty());
    // ... and with another optimization for one of them.
    const std::size_t sim = text.find("moho/sim/Sim.cpp.obj: CXX_COMPILER");
    text.replace(text.find("/O2", sim), 3, "/O1");
    const auto settings = CompareLinks(before, GraphOf(apart), "headless", "headless");
    ASSERT_EQ(settings.size(), 1U);
    EXPECT_EQ(settings[0].what, "compiled with other settings");
    EXPECT_EQ(settings[0].detail, "object of src/moho/sim/Sim.cpp");
  }

  // ---- What the planner is given ----

  TEST(
    PlanInput,
    ReadsGitsListOfChangesAndRefusesAnotherLine
  )
  {
    const auto changes = ReadChanges("M\tsrc/a.cpp\nA\tsrc\\b.h\r\nD\tdocs/x.md\nM\tsrc/a.cpp\n");
    ASSERT_TRUE(changes.has_value());
    ASSERT_EQ(changes->size(), 3U);
    EXPECT_EQ((*changes)[1].path, "src/b.h");
    EXPECT_EQ((*changes)[2].status, 'D');
    EXPECT_FALSE(ReadChanges("R100\tsrc/a.cpp\tsrc/b.cpp\n").has_value()); // the command asks git for no moves
    EXPECT_FALSE(ReadChanges("src/a.cpp\n").has_value());
    EXPECT_TRUE(ReadChanges("")->empty());
  }

  TEST(
    PlanInput,
    RefusesAPolicyWithoutItsPartsOrWithAWrongPattern
  )
  {
    EXPECT_FALSE(ReadPolicy("{}").has_value());
    EXPECT_FALSE(
      ReadPolicy(R"({"kind":"scfa-plan-policy","version":1,"configurations":["a"],"replay_programs":["headless"],
      "modules":[{"name":"x","paths":["("]}]})")
        .has_value()
    );
    EXPECT_FALSE(
      ReadPolicy(R"({"kind":"scfa-plan-policy","version":1,"configurations":[],"replay_programs":["headless"],
      "modules":[{"name":"x","paths":["^src/"]}]})")
        .has_value()
    );
    EXPECT_FALSE(ReadExisting(R"({"replay":{"level":"some"}})").has_value());
    EXPECT_EQ(ReadExisting("")->replay, "unknown");
  }

  TEST(
    PlanInput,
    NothingChangedIsAPlanThatSaysSo
  )
  {
    const Answer plan = PlanOf(std::vector<Change>{});
    EXPECT_EQ(plan.json.String("nothing_because"), "nothing changed");
    EXPECT_TRUE(plan.Tests().empty());
  }

  TEST(
    PlanInput,
    FitsAFilesNameToAPattern
  )
  {
    EXPECT_TRUE(FitsGlob("*.lua", "a.lua"));
    EXPECT_TRUE(FitsGlob("*", "anything"));
    EXPECT_TRUE(FitsGlob("a?c*", "abcdef"));
    EXPECT_FALSE(FitsGlob("*.lua", "a.luac"));
    EXPECT_FALSE(FitsGlob("a?c", "ac"));
    EXPECT_EQ(NodePath("c:\\W\\build\\x\\..\\y.obj", "C:/w", "C:/w/build"), "@build/y.obj");
    EXPECT_EQ(NodePath("C:/w/src/./a.cpp", "C:/w", "C:/w/build"), "src/a.cpp");
    EXPECT_EQ(NodePath("C:/wide/a.cpp", "C:/w", "C:/w/build"), "");
  }

  TEST(
    PlanInput,
    FindsAFileAsCMakesPatternDoes
  )
  {
    const Glob flat{"src/moho", "*.cpp", false, false, {}};
    EXPECT_TRUE(Finds(flat, "src/moho/A.cpp"));
    EXPECT_FALSE(Finds(flat, "src/moho/sim/A.cpp")); // only the folder itself
    EXPECT_FALSE(Finds(flat, "src/mohox/A.cpp"));
    EXPECT_FALSE(Finds(flat, "src/moho/A.h"));
    const Glob deep{"src/moho", "*.cpp", true, false, {}};
    EXPECT_TRUE(Finds(deep, "src/moho/sim/deep/A.cpp"));
    const Glob folders{"dependencies", "*/src/*.c", false, false, {}};
    EXPECT_TRUE(Finds(folders, "dependencies/zlib/src/a.c"));
    EXPECT_FALSE(Finds(folders, "dependencies/zlib/a.c"));
    EXPECT_FALSE(Finds(folders, "dependencies/zlib/src/more/a.c"));
    const Glob letters{"", "[Rr]eadme.*", false, false, {}};
    EXPECT_TRUE(
      Finds(letters, "Readme.md")
    ); // a set of letters fits as a star does: too much is found, never too little
    EXPECT_FALSE(Finds(letters, "docs/Readme.md"));
  }

  TEST(
    PlanCompare,
    CountsWhatAProgramWaitsForAndNotOnlyWhatItLinks
  )
  {
    // headless links two objects of the engine's three. When it waits for the whole library, the third compiles too.
    const auto build = [](const bool alone) {
      Build made;
      made.statements = "cmake_ninja_workdir = C$:/w/build/\nbuild build.ninja: RERUN_CMAKE | C$:/w/CMakeLists.txt\n";
      for (const char* source : {"moho/mesh/MeshAutoLod.cpp", "moho/sim/Sim.cpp", "moho/a/Util.cpp"}) {
        made.statements += Compile("scfa_engine", Object(source), std::string("src/") + source);
      }
      made.statements += "build src/scfa_engine: phony " + Object("moho/mesh/MeshAutoLod.cpp") + " " +
        Object("moho/sim/Sim.cpp") + " " + Object("moho/a/Util.cpp") + "\n";
      made.statements += Link(
        "headless",
        "src/headless_x64.exe",
        {Object("moho/sim/Sim.cpp"), Object("moho/a/Util.cpp")},
        alone ? "" : "src/scfa_engine"
      );
      return GraphOf(made);
    };
    const Graph whole = build(false);
    const Graph alone = build(true);
    ASSERT_TRUE(WorkOf(whole, "headless").has_value());
    EXPECT_EQ(WorkOf(whole, "headless")->compiles, 3);
    EXPECT_EQ(WorkOf(whole, "headless")->statements, 4);
    EXPECT_EQ(WorkOf(alone, "headless")->compiles, 2);
    EXPECT_EQ(WorkOf(alone, "headless")->statements, 3);
    EXPECT_FALSE(WorkOf(alone, "server").has_value());
    // What it links is the same in both, and that is all the comparison of two links looks at.
    EXPECT_TRUE(CompareLinks(whole, alone, "headless", "headless").empty());
  }

  // ---- A snapshot that is older than the change's base ----

  TEST(
    PlanStale,
    AFileChangedSinceTheSnapshotMayIncludeTheChangedHeaderByNow
  )
  {
    Request request;
    request.changes = {{'M', "src/moho/mesh/MeshAutoLod.h"}};
    request.existing.replay = "none";
    request.snapshots.push_back({GraphOf(Engine()), {}});
    EXPECT_EQ(PlanOf(request).Programs(), Set{"game"});
    // Sim.cpp was changed after the snapshot and before the change's base: nobody compiled its new text.
    request.snapshots[0].drift = {{'M', "src/moho/sim/Sim.cpp"}};
    const Answer plan = PlanOf(request);
    EXPECT_EQ(plan.Configuration().String("state"), "planned");
    EXPECT_EQ(plan.Programs(), (Set{"game", "headless", "server"}));
    EXPECT_EQ(plan.Replay(), "core");
    EXPECT_EQ(plan.Configuration().Get("graph")->Number("without_includes"), 1.0);
    // The same for a header that such a file reads: the two sources named Util.cpp are not touched by it.
    request.snapshots[0].drift = {{'M', "src/moho/render/lights/SimLights.h"}};
    EXPECT_EQ(PlanOf(request).Configuration().Get("graph")->Number("without_includes"), 1.0);
  }

  TEST(
    PlanStale,
    AFileAddedOrDeletedSinceTheSnapshotWhereCMakeListsFilesAsksForEverything
  )
  {
    Build build = Engine();
    build.globs = "file(GLOB_RECURSE NEW_GLOB LIST_DIRECTORIES false \"C:/w/data/scfa/*\")\n";
    Request request;
    request.changes = {{'M', "src/moho/mesh/MeshAutoLod.cpp"}};
    request.existing.replay = "none";
    request.snapshots.push_back({GraphOf(build), {{'M', "data/scfa/lua/userInit.lua"}}});
    EXPECT_EQ(PlanOf(request).Configuration().String("state"), "planned");
    for (const char status : {'A', 'D'}) {
      request.snapshots[0].drift = {{status, "data/scfa/lua/other.lua"}};
      const Answer plan = PlanOf(request);
      EXPECT_EQ(plan.Configuration().String("state"), "everything") << status;
      EXPECT_NE(plan.Configuration().Get("reasons")->items[0].text.find("since the snapshot"), std::string::npos);
    }
  }

  /**
   * A disk on which every file was written at `usual`, but those in `at`.
   */
  Disk DiskOf(
    const std::map<std::string, std::int64_t>& at,
    const std::vector<std::string>& files = {},
    const std::int64_t usual = 100
  )
  {
    Disk disk;
    disk.writtenAt = [at, usual](const std::string& path) {
      const auto found = at.find(path);
      return found == at.end() ? usual : found->second;
    };
    disk.below = [files](const std::string& folder, const bool, const bool) {
      std::vector<std::string> below;
      for (const std::string& file : files) {
        if (file.starts_with(folder + "/")) {
          below.push_back(file);
        }
      }
      return below;
    };
    return disk;
  }

  int WithoutIncludes(
    const Graph& graph
  )
  {
    int count = 0;
    for (const Edge& edge : graph.edges) {
      count += edge.includesKnown ? 0 : 1;
    }
    return count;
  }

  TEST(
    PlanStale,
    ABuildFolderWhoseFilesAreAllOlderThanWhatItMadeSaysWhatItKnows
  )
  {
    Graph graph = GraphOf(Engine());
    const int before = WithoutIncludes(graph);
    CheckAgainstDisk(graph, DiskOf({}));
    EXPECT_EQ(WithoutIncludes(graph), before);
    EXPECT_TRUE(graph.since.empty());
  }

  TEST(
    PlanStale,
    AnObjectOlderThanAFileItWasCompiledFromLosesItsIncludes
  )
  {
    Graph graph = GraphOf(Engine());
    const int before = WithoutIncludes(graph);
    // The header was written after the two objects that include it were compiled.
    CheckAgainstDisk(graph, DiskOf({{"src/legacy/containers/Vector.h", 200}}));
    EXPECT_EQ(WithoutIncludes(graph), before + 2);
    EXPECT_FALSE(
      graph
        .edges[static_cast<std::size_t>(Makers(graph)[graph.Find(std::string("@build/") + Object("moho/sim/Sim.cpp"))])]
        .includesKnown
    );
    EXPECT_TRUE(graph.since.empty());

    // An object that is gone, and a source that is gone, say as little.
    Graph gone = GraphOf(Engine());
    CheckAgainstDisk(
      gone, DiskOf({{std::string("@build/") + Object("moho/a/Util.cpp"), -1}, {"src/moho/b/Util.h", -1}})
    );
    EXPECT_EQ(WithoutIncludes(gone), before + 2);

    // With it a changed header reaches the program whose object nobody compiled since.
    Request request;
    request.changes = {{'M', "src/moho/mesh/MeshAutoLod.h"}};
    request.existing.replay = "none";
    request.snapshots.push_back({graph, {}});
    EXPECT_EQ(PlanOf(request).Programs(), (Set{"game", "headless", "server"}));
  }

  TEST(
    PlanStale,
    AFileThatCMakeReadAndThatIsNewerThanTheBuildStatementsAsksForEverything
  )
  {
    Graph graph = GraphOf(Engine());
    CheckAgainstDisk(graph, DiskOf({{"src/sim_sources.cmake", 300}, {"@build/build.ninja", 250}}, {}, 200));
    ASSERT_EQ(graph.since.size(), 1U);
    EXPECT_EQ(graph.since[0].path, "src/sim_sources.cmake");
    const auto back = ReadGraph(WriteGraph(graph)); // a snapshot keeps it
    ASSERT_TRUE(back.has_value()) << back.error();
    ASSERT_EQ(back->since.size(), 1U);
    Request request;
    request.changes = {{'M', "src/moho/mesh/MeshAutoLod.cpp"}};
    request.existing.replay = "none";
    request.snapshots.push_back({*back, {}});
    const Answer plan = PlanOf(request);
    EXPECT_EQ(plan.Configuration().String("state"), "everything");
    EXPECT_NE(plan.Configuration().Get("reasons")->items[0].text.find("src/sim_sources.cmake"), std::string::npos);
  }

  TEST(
    PlanStale,
    AFileThatAPatternOfCMakesFindsNowAndDidNotFindThenAsksForEverything
  )
  {
    Build build = Engine();
    build.globs = "file(GLOB_RECURSE NEW_GLOB LIST_DIRECTORIES false \"C:/w/data/scfa/*.lua\")\nset(OLD_GLOB\n"
                  "  \"C:/w/data/scfa/lua/userInit.lua\"\n  \"C:/w/data/scfa/lua/gone.lua\"\n  )\n"
                  "if(NOT \"${NEW_GLOB}\" STREQUAL \"${OLD_GLOB}\")\n  message(\"-- GLOB mismatch!\")\nendif()\n"
                  "file(GLOB NEW_GLOB LIST_DIRECTORIES true \"C:/w/data/maps/*\")\nset(OLD_GLOB\n  )\n";
    Graph graph = GraphOf(build);
    ASSERT_EQ(graph.globs.size(), 2U);
    EXPECT_EQ(
      graph.globs[0].members, (std::vector<std::string>{"data/scfa/lua/userInit.lua", "data/scfa/lua/gone.lua"})
    );
    EXPECT_TRUE(graph.globs[1].members.empty());
    Graph same = graph;
    CheckAgainstDisk(
      same, DiskOf({}, {"data/scfa/lua/userInit.lua", "data/scfa/lua/gone.lua", "data/scfa/readme.txt"})
    );
    EXPECT_TRUE(same.since.empty());
    CheckAgainstDisk(graph, DiskOf({}, {"data/scfa/lua/userInit.lua", "data/scfa/lua/new.lua", "data/maps/one"}));
    std::set<std::string> since;
    for (const Change& change : graph.since) {
      since.insert(std::string(1, change.status) + " " + change.path);
    }
    EXPECT_EQ(since, (Set{"A data/scfa/lua/new.lua", "D data/scfa/lua/gone.lua", "A data/maps/one"}));
  }

  TEST(
    Plan,
    AFileThatABuildStepReadsWithoutNamingItReachesWhatTheStepWrites
  )
  {
    // The guide is prose by its name, and no statement reads it: the tie alone says that a header is written from it.
    const Answer names = PlanOf({{'M', "docs/NAMES.md"}});
    EXPECT_EQ(names.Configuration().String("state"), "planned");
    EXPECT_EQ(names.Programs(), (Set{"game", "headless", "server"}));
    EXPECT_EQ(names.Replay(), "core");
    EXPECT_EQ(names.json.Get("changes")->items[0].String("kind"), "build-input");
    // Another guide stays prose.
    EXPECT_TRUE(PlanOf({{'M', "docs/OTHER.md"}}).Programs().empty());
    // A build that does not have the written file cannot place the tie.
    const Answer elsewhere = PlanOf({{'M', "docs/ELSEWHERE.md"}});
    EXPECT_EQ(elsewhere.Configuration().String("state"), "everything");
    EXPECT_NE(elsewhere.Configuration().Get("reasons")->items[0].text.find("generated/Absent.h"), std::string::npos);
    // A checked-in file that is written from another one: a change of the other one reaches what reads the file.
    const Answer shader = PlanOf({{'M', "src/moho/mesh/lod.hlsl"}});
    EXPECT_EQ(shader.Configuration().String("state"), "planned");
    EXPECT_EQ(shader.Programs(), Set{"game"});
    EXPECT_EQ(shader.json.Get("changes")->items[0].String("kind"), "build-input");
  }

  TEST(
    Plan,
    AProgramThatIsLinkedUnderItsTargetsNameIsFound
  )
  {
    // As Linux builds it: the program is `server` in the build's top folder, and no other statement names it.
    Build build = Engine();
    const auto replace = [&](const std::string& what, const std::string& with) {
      for (std::size_t at = build.statements.find(what); at != std::string::npos;
           at = build.statements.find(what, at + with.size())) {
        build.statements.replace(at, what.size(), with);
      }
    };
    replace("build server: phony src/server_x64.exe\n", "");
    replace("src/server_x64.exe", "server");
    Request request;
    request.changes = {{'M', "src/server/RestListener.cpp"}};
    request.snapshots.push_back({GraphOf(build), {}});
    request.existing.replay = "none";
    const Answer plan = PlanOf(request);
    EXPECT_EQ(plan.Configuration().String("state"), "planned");
    EXPECT_EQ(plan.Programs(), Set{"server"});
    EXPECT_EQ(plan.Replay(), "core");
  }

  TEST(
    Plan,
    AGraphWithoutAProgramThatPlaysRecordedGamesAsksForEverything
  )
  {
    // The table of the commands names a program for the part, and the build has none of that name.
    Build build = Engine();
    for (std::size_t at = build.statements.find("build headless: phony "); at != std::string::npos;) {
      build.statements.replace(at, 14, "build headles_:");
      break;
    }
    Request request;
    request.changes = {{'M', "src/moho/mesh/MeshAutoLod.cpp"}};
    request.snapshots.push_back({GraphOf(build), {}});
    request.existing.replay = "none";
    const Answer plan = PlanOf(request);
    EXPECT_EQ(plan.Configuration().String("state"), "everything");
    EXPECT_NE(plan.Configuration().Get("reasons")->items[0].text.find("no program headless"), std::string::npos);
    EXPECT_EQ(plan.Replay(), "core");
  }

  TEST(
    Plan,
    ATieThatFitsNoFileOfTheCheckoutAsksForEverything
  )
  {
    Request request;
    request.changes = {{'M', "src/moho/mesh/MeshAutoLod.cpp"}};
    request.snapshots.push_back({GraphOf(Engine()), {}});
    request.existing.replay = "none";
    request.filesKnown = true;
    request.files = {"data/maps/x.scmap", "docs/NAMES.md", "docs/ELSEWHERE.md", "src/moho/mesh/lod.hlsl"};
    EXPECT_EQ(PlanOf(request).Configuration().String("state"), "planned");

    // The guide moved, and the policy still names the old place: its tie would never be followed again.
    request.files[1] = "docs/reference/NAMES.md";
    const Answer moved = PlanOf(request);
    EXPECT_TRUE(moved.json.Bool("everything"));
    EXPECT_EQ(moved.Configuration().String("state"), "everything");
    bool said = false;
    for (const JsonNode& item : moved.json.Get("reasons")->items) {
      said = said || (item.text.find("NAMES") != std::string::npos && item.text.ends_with("the policy is out of date"));
    }
    EXPECT_TRUE(said) << moved.text;

    // Without the list of files nothing is known about it, and the tie stays as it is.
    request.filesKnown = false;
    EXPECT_EQ(PlanOf(request).Configuration().String("state"), "planned");
  }

  TEST(
    PlanStale,
    AListThatNamesItsFilesFromAFolderOnIsReadAsTheSameFiles
  )
  {
    Build build = Engine();
    build.globs = "file(GLOB NEW_GLOB LIST_DIRECTORIES true RELATIVE \"C:/w/src/presets\" \"C:/w/src/presets/*.lua\")\n"
                  "set(OLD_GLOB\n  \"one.lua\"\n  \"two.lua\"\n  )\n";
    Graph graph = GraphOf(build);
    ASSERT_EQ(graph.globs.size(), 1U);
    EXPECT_EQ(graph.globs[0].folder, "src/presets");
    EXPECT_EQ(graph.globs[0].members, (std::vector<std::string>{"src/presets/one.lua", "src/presets/two.lua"}));
    Graph same = graph;
    CheckAgainstDisk(same, DiskOf({}, {"src/presets/one.lua", "src/presets/two.lua"}));
    EXPECT_TRUE(same.since.empty());
    CheckAgainstDisk(graph, DiskOf({}, {"src/presets/one.lua", "src/presets/three.lua"}));
    std::set<std::string> since;
    for (const Change& change : graph.since) {
      since.insert(std::string(1, change.status) + " " + change.path);
    }
    EXPECT_EQ(since, (Set{"A src/presets/three.lua", "D src/presets/two.lua"}));
  }
} // namespace
