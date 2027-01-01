// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Each configure tries the options of cmake/settings with its compiler and linker, and looks whether they have their
// effect (cmake/ScfaTrySettings.cmake). It plants an option that is missing at each run; here is that nobody switches
// the look off, nor the check of the math functions that the simulation calls (cmake/gates/MathCalls.h).
#include "Rules.h"

namespace
{
  using namespace rules;

  constexpr const char* kTry = "cmake/ScfaTrySettings.cmake";
  constexpr const char* kSlow = "an option that does nothing is seen by nobody: the game runs as before, only slower";

  constexpr const char* kOrder =
    "the static initializers could run in another order than on other systems, and the players would leave each "
    "other's game";

  constexpr const char* kMath =
    "the simulation could call the system's sin or cos, which are not the same on every system, and the players would "
    "leave each other's game";

  constexpr const char* kMemory =
    "C++'s library on a Mac could take memory from the engine and give it to the system, which ends the game";

  constexpr const char* kRegisters =
    "a 32-bit game on a Mac with Apple silicon could compute with a wrong register, and its player would leave the "
    "others' game";

  constexpr const char* kHandlers =
    "the compiler could copy the instructions of the Lua interpreter into each other: the game runs as before, only "
    "slower";

  const std::vector<Need> kNeeds{
    {"cmake/ScfaHandlerSizes.cmake",
     "scfa_check_handler_sizes",
     "add_custom_command",
     {"TARGET", "${program}", "POST_BUILD"},
     kHandlers},
    {"cmake/ScfaHandlerSizes.cmake",
     "scfa_check_handler_sizes",
     "set_property",
     {"LINK_DEPENDS", "${script}"},
     "after an edit there a program that is linked already would not be looked at again"},
    {"cmake/ScfaHandlerSizes.cmake", "", "if", {"size", "GREATER", "most"}, kHandlers},
    {"cmake/ScfaPosix.cmake", "", "scfa_check_handler_sizes", {"headless"}, kHandlers},
    {"cmake/ScfaPosix.cmake", "", "scfa_check_handler_sizes", {"server"}, kHandlers},
    {"cmake/ScfaPosixClient.cmake", "", "scfa_check_handler_sizes", {"scfa_client"}, kHandlers},
    {"cmake/ScfaX87Registers.cmake",
     "scfa_check_x87_registers",
     "add_custom_command",
     {"TARGET", "${program}", "POST_BUILD"},
     kRegisters},
    {"cmake/ScfaX87Registers.cmake",
     "scfa_check_x87_registers",
     "set_property",
     {"LINK_DEPENDS", "${script}", "$<TARGET_FILE:scfa_x87_registers>"},
     "after an edit there a program that is linked already would not be looked at again"},
    {"cmake/ScfaX87Registers.cmake", "", "if", {"NOT", "results", "STREQUAL", "0;1"}, kRegisters},
    {"cmake/ScfaX87Registers.cmake", "", "message", {"FATAL_ERROR", "*SCFA_X87*"}, kRegisters},
    {"src/CMakeLists.txt", "", "scfa_check_x87_registers", {"headless"}, kRegisters},
    {"src/CMakeLists.txt", "", "scfa_check_x87_registers", {"scfa_main"}, kRegisters},
    {"tests/CMakeLists.txt", "", "scfa_check_x87_registers", {"scfa_x87_block_tests"}, kRegisters},
    {"cmake/ScfaMemoryFunctions.cmake",
     "scfa_check_memory_functions",
     "add_custom_command",
     {"TARGET", "${program}", "POST_BUILD"},
     kMemory},
    {"cmake/ScfaMemoryFunctions.cmake",
     "scfa_check_memory_functions",
     "set_property",
     {"LINK_DEPENDS", "${script}"},
     "after an edit there a program that is linked already would not be looked at again"},
    {"cmake/ScfaMemoryFunctions.cmake", "", "if", {"NOT", "shown", "STREQUAL", "defined"}, kMemory},
    {"cmake/ScfaPosix.cmake", "", "scfa_check_memory_functions", {"scfa_registration_dump_sim"}, kMemory},
    {"cmake/ScfaPosix.cmake", "", "scfa_check_memory_functions", {"scfa_library_memory_tests"}, kMemory},
    {"cmake/launch/release/macos.cmake",
     "scfa_release_pack",
     "scfa_run_logged",
     {"cmake", "--build", "${build}", "--target", "scfa_library_memory_tests"},
     kMemory},
    {"cmake/launch/release/macos.cmake",
     "scfa_release_pack",
     "scfa_run_logged",
     {"${build}/scfa_library_memory_tests"},
     kMemory},
    {"cmake/ScfaPosix.cmake", "", "foreach", {"_scfa_program", "headless", "scfa_client", "server"}, kMath},
    {"cmake/ScfaPosix.cmake", "", "list", {"APPEND", "_scfa_programs", "${_scfa_program}"}, kMath},
    {"cmake/ScfaPosix.cmake", "", "scfa_need_math_check", {"scfa_sim_libm_gate", "${_scfa_programs}"}, kMath},
    {"src/CMakeLists.txt", "", "foreach", {"_scfa_program", "headless", "scfa_main", "server", "headless_live"}, kMath},
    {"src/CMakeLists.txt", "", "list", {"APPEND", "_scfa_programs", "${_scfa_program}"}, kMath},
    {"src/CMakeLists.txt", "", "scfa_need_math_check", {"scfa_sim_libm_gate", "${_scfa_programs}"}, kMath},
    {"cmake/ScfaApplySettings.cmake", "", "include", {"${CMAKE_CURRENT_LIST_DIR}/ScfaTrySettings.cmake"}, kSlow},
    {kTry, "", "_scfa_try_settings", {}, kSlow},
    {kTry,
     "_scfa_try_settings",
     "_scfa_try_run",
     {"wrong", "call", "square", "library", "c", "call_without", "square_without", "first", "second"},
     "an option that the compiler does not know would be left out without a word"},
    {kTry,
     "_scfa_try_settings",
     "_scfa_try_run",
     {"wrong", "link", "link_without", "link_order", "link_turned"},
     "an option that the linker does not know would be left out without a word"},
    {kTry, "_scfa_try_settings", "if", {"NOT", "found", "STREQUAL", "direct"}, kSlow},
    {"cmake/ScfaPosix.cmake", "", "scfa_check_start_order", {"headless"}, kOrder},
    {"cmake/ScfaPosixClient.cmake", "", "scfa_check_start_order", {"scfa_client"}, kOrder},
    {"src/CMakeLists.txt", "", "scfa_check_start_order", {"headless"}, kOrder},
    {"src/CMakeLists.txt", "", "scfa_check_start_order", {"scfa_main"}, kOrder},
    {"cmake/ScfaStartOrder.cmake",
     "scfa_check_start_order",
     "add_custom_command",
     {"TARGET", "${program}", "POST_BUILD"},
     kOrder},
    {"cmake/ScfaStartOrder.cmake", "", "elseif", {"wrong"}, kOrder},
    {"cmake/ScfaStartOrder.cmake", "", "foreach", {"phase", "early", "ordinary"}, kOrder},
    {"cmake/ScfaStartOrder.cmake",
     "scfa_check_start_order",
     "set_property",
     {"LINK_DEPENDS", "*ScfaStartOrder.cmake"},
     "after an edit there a program that is linked already would not be looked at again"},
    {kTry,
     "_scfa_try_settings",
     "elseif",
     {"NOT", "without", "STREQUAL", "indirect"},
     "the look could be blind, and would find every option right"},
    {kTry,
     "_scfa_try_settings",
     "if",
     {"NOT", "order", "STREQUAL", "First;Second", "OR", "NOT", "turned", "STREQUAL", "Second;First"},
     kOrder},
  };

  TEST(
    EffectRules,
    TheSettingsAreTriedAtEachConfigure
  )
  {
    ExpectKept([](const Texts& texts) {
      return Missing(texts, kNeeds);
    });
  }

  /**
   * Programs that link the simulation and are for the project alone. Every other one is for players and servers.
   */
  constexpr const char* kForUsAlone =
    R"(scfa_\w+_tests|scfa-sim-link|scfa_(server_probe|netbench|registration_dump(_sim)?|terrain_check)|\$\{\w+\})";

  /**
   * The programs that players or servers run and that go without the look at their order or their math functions.
   */
  Breaches GamesWithoutAnEffectCheck(
    const Texts& texts
  )
  {
    Breaches breaches;
    const std::string posix = "cmake/ScfaPosix.cmake";
    const std::string windows = "src/CMakeLists.txt";
    const std::vector<std::string> files{posix, "cmake/ScfaPosixClient.cmake", windows};
    const Commands inPosix = CommandsOf({*texts.find(posix)}, ".*");
    const Commands inWindows = CommandsOf({*texts.find(windows)}, ".*");
    const Command* const mathInPosix = FindCommand(inPosix, "", "^foreach _scfa_program ");
    const Command* const mathInWindows = FindCommand(inWindows, "", "^foreach _scfa_program ");
    std::set<std::string> games;
    for (const std::string& file : files) {
      const Commands commands = CommandsOf({*texts.find(file)}, ".*");
      for (const Command& command : commands) {
        const std::string name = command.At(0);
        if (
          command.name != "target_link_libraries" || !command.Has(std::regex("scfa_(sim|engine)")) ||
          std::regex_match(name, std::regex(kForUsAlone)) ||
          FindCommand(commands, "", "^add_executable " + name + "( |$)") == nullptr || !games.insert(file + name).second
        ) {
          continue;
        }
        if (FindCommand(commands, "", "^scfa_check_start_order " + name + "$") == nullptr) {
          breaches.push_back(
            {file,
             command.line,
             name + " links the simulation without a look at its order",
             kOrder,
             "Write scfa_check_start_order(" + name + ") below it"}
          );
        }
        if (
          file.starts_with("cmake/") &&
          FindCommand(commands, "", "^scfa_check_memory_functions " + name + "$") == nullptr
        ) {
          breaches.push_back(
            {file,
             command.line,
             name + " links the simulation without a look at its operator new and delete",
             kMemory,
             "Write scfa_check_memory_functions(" + name + ") below it"}
          );
        }
        const Command* const math = file == windows ? mathInWindows : mathInPosix;
        if (math == nullptr || !(Line(*math) + " ").contains(" " + name + " ")) {
          breaches.push_back(
            {file,
             command.line,
             name + " links the simulation without the check of its math functions",
             kMath,
             "Add it to the programs before scfa_need_math_check in " + (file == windows ? windows : posix)}
          );
        }
      }
    }
    if (games.size() < 6) { // headless and the server for two kinds of systems, the client, and the game of Windows
      breaches.push_back({posix, 0, "the programs of the game are no longer found", kOrder, "Read them anew here"});
    }
    return breaches;
  }

  TEST(
    EffectRules,
    EachGameIsLookedAt
  )
  {
    ExpectKept(GamesWithoutAnEffectCheck);
  }

  TEST(
    EffectRules,
    EachGameIsLookedAt_FindsEachWithout
  )
  {
    const char* const posix = "cmake/ScfaPosix.cmake";
    const char* const client = "cmake/ScfaPosixClient.cmake";
    const char* const windows = "src/CMakeLists.txt";
    for (const auto& [file, name] :
         {std::pair{posix, "server"},
          std::pair{posix, "headless"},
          std::pair{client, "scfa_client"},
          std::pair{windows, "server"},
          std::pair{windows, "headless"},
          std::pair{windows, "scfa_main"}}) {
      const std::string call = "scfa_check_start_order(" + std::string(name) + ")";
      ExpectFound(GamesWithoutAnEffectCheck, Planted(Checkout(), file, call, ""), file, name);
    }
    for (const auto& [file, name] :
         {std::pair{posix, "server"}, std::pair{posix, "headless"}, std::pair{client, "scfa_client"}}) {
      const std::string call = "scfa_check_memory_functions(" + std::string(name) + ")";
      ExpectFound(GamesWithoutAnEffectCheck, Planted(Checkout(), file, call, ""), file, "operator new");
    }
    ExpectFound(
      GamesWithoutAnEffectCheck, Planted(Checkout(), posix, " scfa_client server)", " scfa_client)"), posix, "server"
    );
    ExpectFound(
      GamesWithoutAnEffectCheck,
      Planted(Checkout(), windows, "headless scfa_main server", "headless server"),
      windows,
      "scfa_main links the simulation without the check of its math"
    );
    Texts more = Checkout();
    more[posix] += "\nadd_executable(scfa_new a.cpp)\ntarget_link_libraries(scfa_new PRIVATE scfa_sim)\n";
    ExpectFound(GamesWithoutAnEffectCheck, more, posix, "scfa_new");
  }

  TEST(
    EffectRules,
    TheSettingsAreTriedAtEachConfigure_FindsEachWord
  )
  {
    ExpectEveryWordCounts(kNeeds);
  }
} // namespace
