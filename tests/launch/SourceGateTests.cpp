// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The checks of a pull request that read the sources (cmake/gates/Check.cmake): what each refuses, what it lets pass,
// and that it looks at every file and every added line that it is asked about.
#include "cmake/gates/FafGameVersion.h"
#include "cmake/gates/LicenseLine.h"
#include "cmake/gates/NothrowNew.h"
#include "cmake/gates/PlatformMacros.h"
#include "cmake/gates/SharedFields.h"
#include "cmake/gates/SourceLines.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace
{
  using scfa::gates::Failure;
  using scfa::gates::Words;
  using scfa::gates::source::Find;
  using scfa::gates::source::Finds;
  namespace source = scfa::gates::source;
  namespace nothrow_new = scfa::gates::nothrow_new;
  namespace platform_macros = scfa::gates::platform_macros;
  namespace shared_fields = scfa::gates::shared_fields;
  namespace license = scfa::gates::license;
  namespace faf_version = scfa::gates::faf_version;

  /**
   * A checkout in memory, with a git that knows its files and one change.
   */
  class MemoryCheckout final : public scfa::gates::System
  {
  public:
    std::map<std::string, std::string> files; ///< by path from the root, which is "root"
    Words deleted;                            ///< what git tracks and the checkout no longer has
    std::string diff;
    std::vector<Words> asked;

    std::optional<std::string> Load(
      const std::string& path
    ) override
    {
      const std::string root = "root/";
      const auto found = path.starts_with(root) ? files.find(path.substr(root.size())) : files.find(path);
      return found == files.end() ? std::nullopt : std::optional(found->second);
    }
    void Replace(
      const std::string& path,
      const std::string& bytes
    ) override
    {
      files[path] = bytes;
    }
    void Remove(
      const std::string& path
    ) override
    {
      files.erase(path);
    }
    std::string StateOf(
      const std::string& path
    ) override
    {
      return path;
    }
    std::string Beside(
      const std::string& path
    ) override
    {
      return path + ".own";
    }
    void ForEach(
      std::size_t count,
      const std::function<void(std::size_t)>& work
    ) override
    {
      for (std::size_t at = 0; at < count; ++at) {
        work(at);
      }
    }
    std::string Run(
      const Words& command
    ) override
    {
      asked.push_back(command);
      const auto has = [&command](const char* const word) {
        return std::ranges::contains(command, word);
      };
      if (has("merge-base")) {
        return "c0ffee\r\n";
      }
      if (has("diff")) {
        return diff;
      }
      std::string names;
      for (const std::string& name : deleted) {
        names += name + '\0';
      }
      if (!has("--deleted")) {
        for (const auto& [name, text] : files) {
          names += name + '\0';
        }
      }
      return names;
    }
  };

  bool Refused(
    const source::LineRule& rule,
    const std::string& line
  )
  {
    return rule.refuses(line).has_value();
  }

  // ---- The platform macros ----

  TEST(
    PlatformMacros,
    TheCompilersMacrosAreRefused
  )
  {
    for (const char* const line :
         {"#ifdef _WIN32",
          "#ifndef _WIN32",
          "#if defined(_WIN64)",
          "#  elif defined(__APPLE__)",
          "#if defined(__linux__) && defined(__x86_64__)",
          "#elifdef __unix__",
          "#if __linux",
          "#ifdef _WIN32 // old code",
          "\t#if defined(__ANDROID__)",
          "#elifndef __MACH__",
          "#elif SCFA_PLATFORM_POSIX && defined(__x86_64__)",
          "#if defined(_M_X64) || defined(__x86_64__)",
          "#ifdef _M_IX86",
          "#if defined(__aarch64__)"}) {
      EXPECT_TRUE(Refused(platform_macros::Rule(), line)) << line;
    }
  }

  TEST(
    PlatformMacros,
    ACommentNamesWhatOnlyOneSystemHas
  )
  {
    for (const char* const line :
         {"#if SCFA_PLATFORM_LINUX",
          "#elif SCFA_PLATFORM_MACOS",
          "#if !SCFA_PLATFORM_LINUX",
          "#if SCFA_PLATFORM_ANDROID",
          "#if SCFA_PLATFORM_LINUX //"}) {
      EXPECT_TRUE(Refused(platform_macros::Rule(), line)) << line;
    }
    for (const char* const line :
         {"#if !SCFA_PLATFORM_ANDROID // bionic has no execinfo.h",
          "#if SCFA_PLATFORM_LINUX // MSG_NOSIGNAL",
          "#if SCFA_PLATFORM_MACOS /* Mach ports */"}) {
      EXPECT_FALSE(Refused(platform_macros::Rule(), line)) << line;
    }
  }

  TEST(
    PlatformMacros,
    TheNamesOfBeforeAreRefusedWithTheNewOne
  )
  {
    for (const char* const line :
         {"#if FAFRE_PLATFORM_WINDOWS", "#elif FAFRE_ARCH_64BIT", "#if !FAFRE_PLATFORM_POSIX // old"}) {
      EXPECT_TRUE(platform_macros::Rule().refuses(line).value_or("").contains("use SCFA_")) << line;
    }
    EXPECT_FALSE(Refused(platform_macros::Rule(), "#if SCFA_PLATFORM_WINDOWS // was FAFRE_PLATFORM_WINDOWS"));
  }

  TEST(
    PlatformMacros,
    OurMacrosAndOtherLinesPass
  )
  {
    for (const char* const line :
         {"#if SCFA_PLATFORM_WINDOWS",
          "#if !SCFA_PLATFORM_WINDOWS",
          "#if SCFA_PLATFORM_POSIX",
          "#elif SCFA_PLATFORM_POSIX && SCFA_ARCH_X64",
          "#if SCFA_ARCH_64BIT",
          "#if SCFA_ARCH_X86",
          "#if SCFA_PLATFORM_WINDOWS // was _WIN32",
          "#endif // SCFA_PLATFORM_LINUX",
          "#else // _WIN32",
          "// #ifdef _WIN32",
          "#define SCFA_PLATFORM_LINUX 1",
          "#include <windows.h>",
          "int _WIN32_value = 0;",
          ""}) {
      EXPECT_FALSE(Refused(platform_macros::Rule(), line)) << line;
    }
  }

  TEST(
    PlatformMacros,
    CoversTheProjectsCodeButTheHeader
  )
  {
    for (const char* const path :
         {"src/moho/app/WinApp.cpp", "tests/linux/Win32ShimHandleTests.cpp", "tools/difffuzz/src/dump_main.cpp"}) {
      EXPECT_TRUE(platform_macros::Rule().covers(path)) << path;
    }
    for (const char* const path :
         {"src/platform/PlatformDefines.h", "dependencies/SDL3/src/SDL.c", "src/sim_sources.cmake"}) {
      EXPECT_FALSE(platform_macros::Rule().covers(path)) << path;
    }
  }

  // ---- Requests for memory that answer with null ----

  TEST(
    NothrowNew,
    EachFormIsRefused
  )
  {
    for (const char* const line :
         {"auto* const loader = new (std::nothrow) Loader();",
          "void* const memory = ::operator new(size, std::nothrow);",
          "using std::nothrow;",
          "RAW_NEW(Type, std::nothrow)",
          "  const std::nothrow_t&",
          "new(nothrow) Unit(); // plain new would throw",
          "throw std::bad_alloc();",
          "      throw ::std::bad_alloc{};",
          "using std::bad_alloc; throw bad_alloc();",
          "error = std::make_exception_ptr(std::bad_alloc());"}) {
      EXPECT_TRUE(Refused(nothrow_new::Rule(), line)) << line;
    }
  }

  TEST(
    NothrowNew,
    OtherRequestsNamesAndCommentsPass
  )
  {
    for (const char* const line :
         {"auto* const loader = new Loader();",
          "static_assert(std::is_nothrow_move_constructible_v<T>);",
          "void Clear() noexcept;",
          "// was new (std::nothrow) Loader()",
          "auto* const loader = new Loader(); // not std::nothrow",
          "} catch (const std::bad_alloc&) {",
          "throw; // the std::bad_alloc",
          "scfa::MemoryRefused::Throw(bytes);",
          ""}) {
      EXPECT_FALSE(Refused(nothrow_new::Rule(), line)) << line;
    }
  }

  TEST(
    NothrowNew,
    CoversTheEngineButTheOperators
  )
  {
    for (const char* const path : {"src/moho/sim/Sim.cpp", "src/lua/LuaObjectVm.inl", "src/scfa/core/utils/Global.h"}) {
      EXPECT_TRUE(nothrow_new::Rule().covers(path)) << path;
    }
    for (const char* const path :
         {"src/scfa/core/utils/Global.cpp", "tests/core/HeapTests.cpp", "dependencies/zlib/zutil.c"}) {
      EXPECT_FALSE(nothrow_new::Rule().covers(path)) << path;
    }
  }

  // ---- The shared fields ----

  TEST(
    SharedFields,
    DirectWritesAreRefused
  )
  {
    for (const char* const line :
         {"unit->mUnitVarDat.mUnitStates |= kBit;",
          "  mUnit->mUnitVarDat.mUnitStates &= ~(1ull << UNITSTATE_Attacking);",
          "VarDat().mUnitStates ^= mask;",
          "mUnitStates = other.mUnitStates;",
          "data.mUnitStates = mUnitStates;",
          "unit->mVarDat.mUsingAltFootprint = 1u;",
          "mVarDat.mUsingAltFootprintSecondary=enabled;",
          "if (x) { unit->mUnitVarDat.mUnitStates |= kBit; }",
          "++unit->mVarDat.mUsingAltFootprint;",
          "mUnitStates <<= 1;",
          "mUnitStates++;"}) {
      EXPECT_TRUE(Refused(shared_fields::Rule(), line)) << line;
    }
  }

  TEST(
    SharedFields,
    TheHelperReadsAndDeclarationsPass
  )
  {
    for (const char* const line :
         {"SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates | kBit);",
          "moho::SIM_SharedWrite(mUnitStates, other.mUnitStates);",
          "return (SIM_SharedRead(mUnitVarDat.mUnitStates) & bit) != 0u;",
          "const bool same = a.mUnitStates == b.mUnitStates;",
          "if (unit->mUnitVarDat.mUnitStates != 0u) {",
          "const std::uint64_t states = unit->mUnitVarDat.mUnitStates;",
          "archive->WriteInt64(static_cast<std::int64_t>(mUnitStates));",
          "if (mUnitStates <= limit || mUnitStates >= other) {",
          "    // mUnitStates |= kBit; is what it did before",
          "    std::uint64_t mUnitStates = 0;",
          "    std::uint8_t mUsingAltFootprint = 0;",
          "  std::uint8_t mUsingAltFootprintSecondary{};"}) {
      EXPECT_FALSE(Refused(shared_fields::Rule(), line)) << line;
    }
  }

  TEST(
    SharedFields,
    CoversTheSimulationButTheHelper
  )
  {
    EXPECT_TRUE(shared_fields::Rule().covers("src/moho/unit/CUnitMotion.cpp"));
    EXPECT_FALSE(shared_fields::Rule().covers("src/remote/FrameBuilder.cpp"));
    EXPECT_FALSE(shared_fields::Rule().covers("src/moho/sim/SimSharedField.h"));
  }

  // ---- Which lines a rule is asked about ----

  TEST(
    SourceLines,
    EveryTrackedFileIsReadAndNamedWithItsLines
  )
  {
    MemoryCheckout checkout;
    checkout.files = {
      {"src/a.cpp", "int a;\n#ifdef _WIN32\n#endif\n#if SCFA_PLATFORM_LINUX\r\n#endif"},
      {"src/b.txt", "#ifdef _WIN32\n"},
      {"tests/c.h", "#if defined(__APPLE__)"},
    };
    checkout.deleted = {"src/gone.cpp"};
    const Finds finds = source::Check(checkout, platform_macros::Rule(), {.root = "root"});
    ASSERT_EQ(finds.size(), 3u);
    EXPECT_EQ(finds[0].path + ':' + std::to_string(finds[0].line), "src/a.cpp:2");
    EXPECT_EQ(finds[1].path + ':' + std::to_string(finds[1].line), "src/a.cpp:4");
    EXPECT_EQ(finds[2].path + ':' + std::to_string(finds[2].line), "tests/c.h:1");

    const Finds one = source::Check(checkout, platform_macros::Rule(), {.root = "root", .file = "tests/c.h"});
    ASSERT_EQ(one.size(), 1u);
    EXPECT_EQ(one[0].path, "tests/c.h");
    EXPECT_THROW(
      static_cast<void>(source::Check(checkout, platform_macros::Rule(), {.root = "root", .file = "src/none.cpp"})),
      Failure
    );
  }

  TEST(
    SourceLines,
    NothingToLookAtIsNoPass
  )
  {
    MemoryCheckout checkout;
    checkout.files = {{"README.md", ""}};
    EXPECT_THROW(static_cast<void>(source::Check(checkout, platform_macros::Rule(), {.root = "root"})), Failure);
    EXPECT_THROW(static_cast<void>(license::Check(checkout, "root", "")), Failure);
  }

  TEST(
    SourceLines,
    ARuleThatSeesNothingStopsTheCheck
  )
  {
    MemoryCheckout checkout;
    checkout.files = {{"src/a.cpp", ""}};
    source::LineRule blind = platform_macros::Rule();
    blind.refuses = [](std::string_view) {
      return std::optional<std::string>();
    };
    EXPECT_THROW(static_cast<void>(source::Check(checkout, blind, {.root = "root"})), Failure);
    for (const source::LineRule* const rule :
         {&platform_macros::Rule(), &nothrow_new::Rule(), &shared_fields::Rule()}) {
      EXPECT_TRUE(Refused(*rule, rule->planted)) << rule->planted;
    }
  }

  /**
   * Two files, one of them gone, and an added line that looks like the head of a file.
   */
  constexpr const char* kDiff = "diff --git a/src/a.cpp b/src/a.cpp\n"
                                "--- a/src/a.cpp\n"
                                "+++ b/src/a.cpp\n"
                                "@@ -3 +3,2 @@ void Function()\n"
                                "-#if SCFA_PLATFORM_WINDOWS\n"
                                "+#ifdef _WIN32\n"
                                "+++ b/src/other.cpp\n"
                                "@@ -9,2 +11 @@\n"
                                "--- a/src/other.cpp\n"
                                "-#endif\n"
                                "+#if defined(__APPLE__)\r\n"
                                "\\ No newline at end of file\n"
                                "diff --git a/src/gone.cpp b/src/gone.cpp\n"
                                "--- a/src/gone.cpp\n"
                                "+++ /dev/null\n"
                                "@@ -1 +0,0 @@\n"
                                "-#ifdef _WIN32\n"
                                "diff --git a/src/with blank.h b/src/with blank.h\n"
                                "--- /dev/null\n"
                                "+++ b/src/with blank.h\t\n"
                                "@@ -0,0 +1 @@\n"
                                "+#ifdef __linux__\n";

  TEST(
    SourceLines,
    OnlyTheAddedLinesOfAChangeCount
  )
  {
    MemoryCheckout checkout;
    checkout.files = {{"src/a.cpp", "#ifdef _WIN32\n"}}; // stands there already
    checkout.diff = kDiff;
    const Finds finds =
      source::Check(checkout, platform_macros::Rule(), {.root = "root", .base = "origin/master", .head = "HEAD~2"});
    std::vector<std::string> places;
    for (const Find& find : finds) {
      places.push_back(std::format("{}:{}", find.path, find.line));
    }
    EXPECT_EQ(places, (std::vector<std::string>{"src/a.cpp:3", "src/a.cpp:11", "src/with blank.h:1"}));
    // From where the change began, not from the base's newest commit.
    ASSERT_EQ(checkout.asked.size(), 2u);
    EXPECT_TRUE(std::ranges::contains(checkout.asked[1], "c0ffee"));
    EXPECT_FALSE(std::ranges::contains(checkout.asked[1], "origin/master"));
  }

  TEST(
    SourceLines,
    ACommitIsNoOptionAndNoCommand
  )
  {
    MemoryCheckout checkout;
    for (const char* const word : {"", "--output=x", "a;b", "$(x)", "a b", "a\"b", "%PATH%"}) {
      EXPECT_THROW(
        static_cast<void>(
          source::Check(checkout, platform_macros::Rule(), {.root = "root", .base = "origin/master", .head = word})
        ),
        Failure
      ) << word;
      EXPECT_TRUE(checkout.asked.empty()) << word;
    }
  }

  TEST(
    SourceLines,
    AFindIsToldAsACompilerOrGitHubWritesIt
  )
  {
    const Find find{"src/a.cpp", 7, "why"};
    EXPECT_EQ(source::Told(find, false), "src/a.cpp:7: why");
    EXPECT_EQ(source::Told(find, true), "::error file=src/a.cpp,line=7::why");
  }

  // ---- The licence line ----

  constexpr const char* kFirst = "// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.";

  TEST(
    LicenseLine,
    StandsAmongTheFirstLines
  )
  {
    const std::string line(license::kLine);
    EXPECT_TRUE(license::HasLine(std::format("{}\n{}\n#pragma once\n", kFirst, line)));
    EXPECT_TRUE(license::HasLine(std::format("\xEF\xBB\xBF{}\r\n{}\r\n#pragma once\r\n", kFirst, line)));
    EXPECT_TRUE(license::HasLine("\xEF\xBB\xBF" + line));
    EXPECT_TRUE(license::HasLine(line + '\n'));
    EXPECT_TRUE(license::HasLine("\n\n\n\n" + line));
    EXPECT_FALSE(license::HasLine("\n\n\n\n\n" + line + '\n'));
    EXPECT_FALSE(license::HasLine("#pragma once\n\n#include <vector>\n"));
    EXPECT_FALSE(license::HasLine(""));
    for (const std::string& other :
         {std::string("// Copyright (c) 2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later"),
          std::string("// Copyright (c) 2025-2026 Draiget and contributors. No license is granted; see LEGAL.md."),
          std::string("// Copyright (c) 2025-2026 Draiget and contributors. Source-available; see LICENSE."),
          line + ' '}) {
      EXPECT_FALSE(license::HasLine(std::format("{}\n{}\n", kFirst, other))) << other;
    }
  }

  TEST(
    LicenseLine,
    CoversEachCAndCppFileOfTheProject
  )
  {
    for (const char* const path :
         {"src/moho/sim/Sim.cpp",
          "src/moho/sim/Sim.h",
          "tests/server/SeatTests.cpp",
          "src/platform/posix/NtfsUpcaseTable.inc",
          "cmake/deps/libplum/scfa_plum_names.h",
          "src/lua/luaplus/include/lua.h",
          "src/legacy/math/Libm.cpp",
          "scripts/stackdump.cpp"}) {
      EXPECT_TRUE(license::Covers(path)) << path;
    }
    for (const char* const path :
         {"dependencies/zlib/zlib.h", "tools/replay_test.py", "CMakeLists.txt", "docs/reference/SWITCHES.md"}) {
      EXPECT_FALSE(license::Covers(path)) << path;
    }
  }

  TEST(
    LicenseLine,
    NamesEachFileWithoutIt
  )
  {
    MemoryCheckout checkout;
    checkout.files = {
      {"src/a.cpp", std::string(license::kLine) + '\n'}, {"src/b.cpp", "int b;\n"}, {"src/c.md", ""}, {"x.h", ""}
    };
    checkout.deleted = {"src/gone.h"};
    const Finds finds = license::Check(checkout, "root", "");
    ASSERT_EQ(finds.size(), 2u);
    EXPECT_EQ(finds[0].path, "src/b.cpp");
    EXPECT_EQ(finds[1].path, "x.h");
    EXPECT_TRUE(license::Check(checkout, "root", "src/a.cpp").empty());
    EXPECT_EQ(license::Check(checkout, "root", "src/b.cpp").size(), 1u);
  }

  // ---- FAF's game version ----

  constexpr const char* kVersions = "#pragma once\n\n"
                                    "#define SCFA_FAF_GAME_VERSION_OLDEST 3835\n"
                                    "#define SCFA_FAF_GAME_VERSION_LATEST 3841\n";

  std::string ModInfo(
    const int version
  )
  {
    return std::format("name = \"FAF\"\n  -- version = 1\nui_version = 7\r\nversion = {}   -- an integer\n", version);
  }

  TEST(
    FafGameVersion,
    ReadsTheRangeAndTheVersion
  )
  {
    EXPECT_EQ(faf_version::SupportedRange(kVersions), std::pair(3835, 3841));
    try {
      static_cast<void>(faf_version::SupportedRange("#define SCFA_FAF_GAME_VERSION_OLDEST 3835\n"));
      ADD_FAILURE() << "a header without the latest version was read";
    } catch (const Failure& failure) {
      EXPECT_TRUE(std::string_view(failure.what()).contains("SCFA_FAF_GAME_VERSION_LATEST"));
    }
    EXPECT_EQ(faf_version::ModVersion(ModInfo(3842)), 3842);
    EXPECT_EQ(faf_version::ModVersion("name = \"x\"\n"), std::nullopt);
    EXPECT_THROW(static_cast<void>(faf_version::ModVersion("version = 99999999999")), Failure);
  }

  TEST(
    FafGameVersion,
    ABranchAheadOfTheEngineIsRefused
  )
  {
    MemoryCheckout checkout;
    checkout.files = {
      {std::string(faf_version::kHeader), kVersions}, {"now.lua", ModInfo(3841)}, {"next.lua", ModInfo(3842)}
    };
    const faf_version::Answer today = faf_version::Check(checkout, "root", {"develop=now.lua", "deploy/fafbeta="});
    EXPECT_TRUE(today.refused.empty());
    EXPECT_EQ(
      today.seen,
      (Words{
        "develop: game version 3841",
        "deploy/fafbeta: no mod_info.lua (branch missing), skipped",
        "engine supports game versions 3835 to 3841"
      })
    );
    const faf_version::Answer ahead = faf_version::Check(checkout, "root", {"develop=next.lua", "deploy/faf=now.lua"});
    ASSERT_EQ(ahead.refused.size(), 1u);
    EXPECT_TRUE(ahead.refused[0].contains("develop is at game version 3842; the engine supports up to 3841"));
    EXPECT_THROW(static_cast<void>(faf_version::Check(checkout, "root", {"develop=none.lua"})), Failure);
    checkout.files["none.lua"] = "name = \"x\"\n";
    EXPECT_THROW(static_cast<void>(faf_version::Check(checkout, "root", {"develop=none.lua"})), Failure);
  }
} // namespace
