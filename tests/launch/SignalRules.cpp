// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
/**
 * A POSIX program takes the signals of a crash through platform/posix/FatalSignals.h alone.
 *
 * The crash may have come while its thread held the heap's lock. A handler that takes memory then waits for itself, and
 * the first walk of a stack in a program takes some. FatalSignals makes that walk before it sets a handler (issue
 * #1436); a handler that is set some other way ends in the same standstill.
 *
 * The rule reads the text of src: a file that names one of these signals and calls `sigaction` or `signal` is refused,
 * wherever in the file the two stand, as the signals often come from a list.
 */

#include "Rules.h"

#include <set>

using namespace rules;

namespace
{
  /**
   * Who calls it for something else, by the file and a name that the call has among its words.
   */
  struct Other
  {
    const char* file;
    const char* word;
    const char* why;
  };

  const Other kOthers[] = {
    {"src/platform/posix/FatalSignals.cpp", "", "the one place"},
    {"src/platform/posix/KeptSignalHandlers.h", "", "puts back what a library took away"},
    {"src/scfa/core/diagnostics/CrashHooks.cpp", "", "Windows"},
    {"src/server/ServerMain.cpp", "CrashSignal", "walks no stack and takes no memory"},
    {"src/server/ServerMain.cpp", "StopSignal", "no crash"},
    {"src/server/ServerMain.cpp", "PauseSignal", "no crash"},
    {"src/server/ServerMain.cpp", "ForceStartSignal", "no crash"},
  };

  Breaches SignalsTakenInOnePlace(
    const Texts& texts
  )
  {
    static const std::set<std::string> kFatal = {"SIGSEGV", "SIGBUS", "SIGFPE", "SIGILL", "SIGABRT", "SIGTRAP"};
    Breaches breaches;
    for (const auto& [file, text] : texts) {
      if (!text.contains("SIG")) {
        continue;
      }
      const std::vector<Token> tokens = Tokens(text);
      if (!std::ranges::any_of(tokens, [](const Token& token) {
        return kFatal.contains(token.text);
      })) {
        continue;
      }
      for (std::size_t at = 0; at + 1 < tokens.size(); ++at) {
        if ((tokens[at].text != "sigaction" && tokens[at].text != "signal") || tokens[at + 1].text != "(") {
          continue;
        }
        const std::size_t end = MatchPair(tokens, at + 1, "(", ")");
        const auto has = [&](const std::string& word) {
          return std::any_of(
            tokens.begin() + static_cast<std::ptrdiff_t>(at),
            tokens.begin() + static_cast<std::ptrdiff_t>(end),
            [&](const Token& token) {
            return token.text == word;
          }
          );
        };
        const bool known = std::ranges::any_of(kOthers, [&](const Other& other) {
          return file == other.file && (*other.word == '\0' || has(other.word));
        });
        if (!known) {
          breaches.push_back(
            {file,
             tokens[at].line,
             tokens[at].text + " in a file that names a signal of a crash",
             "a handler that walks the stack first loads the unwinder, which waits for ever when the crash holds the "
             "heap's lock",
             "Take the signal with platform::posix::TakeSignals (src/platform/posix/FatalSignals.h)"}
          );
        }
      }
    }
    return breaches;
  }

  const Texts& Engine()
  {
    static const Texts texts = [] {
      Texts all;
      Read(all, "src", std::regex(R"(.*\.(cpp|h|inl))"));
      return all;
    }();
    return texts;
  }

  TEST(
    SignalRules,
    TheSignalsOfACrashAreTakenInOnePlace
  )
  {
    const Breaches breaches = SignalsTakenInOnePlace(Engine());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    SignalRules,
    TheSignalsOfACrashAreTakenInOnePlace_FindsEachMistake
  )
  {
    const std::string loop = R"(
void Planted()
{
  struct sigaction action{};
  action.sa_sigaction = &ReplayCrashSignal;
  for (const int signalNumber : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT}) {
    (void)::sigaction(signalNumber, &action, nullptr);
  }
}
)";
    const std::string headless = "src/headless/HeadlessMain.cpp";
    ExpectFound(SignalsTakenInOnePlace, Planted(Engine(), headless, "", loop), headless, "sigaction");
    const std::string server = "src/server/ServerMain.cpp";
    ExpectFound(
      SignalsTakenInOnePlace,
      Planted(Engine(), server, "", "void Planted() { std::signal(SIGSEGV, &Other); }\n"),
      server,
      "signal"
    );
    const std::string fine = "src/a/Fine.cpp";
    EXPECT_TRUE(SignalsTakenInOnePlace({{fine, "void F() { std::signal(SIGPIPE, SIG_IGN); }\n"}}).empty());
    EXPECT_TRUE(SignalsTakenInOnePlace({{fine, "// SIGSEGV\nvoid F() { std::signal(SIGXFSZ, SIG_IGN); }\n"}}).empty());
  }
} // namespace
