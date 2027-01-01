// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What the engine has to say goes through its log, which tells an attached debugger too. A message for the debugger
// alone is seen by nobody: https://github.com/Draiget/scfa-re/issues/1270
#include "Rules.h"

using namespace rules;

namespace
{
  /**
   * The log itself, and the layer that gives the other systems the function.
   */
  constexpr const char* kLog = "src/scfa/core/utils/Logging.cpp";
  constexpr const char* kPlatform = "src/platform/";

  Breaches MessagesForTheDebuggerAlone(
    const Texts& texts
  )
  {
    Breaches breaches;
    for (const auto& [file, text] : texts) {
      if (file == kLog || file.starts_with(kPlatform) || !text.contains("OutputDebugString")) {
        continue;
      }
      for (const Token& token : Tokens(text)) {
        if (token.text.starts_with("OutputDebugString")) {
          breaches.push_back(
            {file,
             token.line,
             "a message goes to an attached debugger alone",
             "a player's log would not have it, so nobody could report the fault",
             "Use scfa::Warnf or scfa::Logf (scfa/core/utils/Logging.h), and take a finished investigation's trace out"}
          );
        }
      }
    }
    return breaches;
  }

  TEST(
    LogRules,
    NoMessageIsForTheDebuggerAlone
  )
  {
    Texts texts;
    Read(texts, "src", std::regex(R"(.*\.(cpp|h|inl|hpp|mm))"));
    ASSERT_TRUE(texts.contains(kLog));
    const Breaches breaches = MessagesForTheDebuggerAlone(texts);
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    LogRules,
    NoMessageIsForTheDebuggerAlone_FindsEachMistake
  )
  {
    const std::string file = "src/moho/sim/Sim.cpp";
    for (const char* const line :
         {"::OutputDebugStringA(probe);", "OutputDebugStringW(L\"x\");", "if (bad) OutputDebugString(text);"}) {
      ExpectFound(MessagesForTheDebuggerAlone, Texts{{file, line}}, file, "debugger alone");
    }
    EXPECT_TRUE(MessagesForTheDebuggerAlone({{file, "// as OutputDebugStringA does"}}).empty());
    EXPECT_TRUE(MessagesForTheDebuggerAlone({{kLog, "::OutputDebugStringA(msg.c_str());"}}).empty());
  }
} // namespace
