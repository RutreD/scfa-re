// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// moho/console/CConCommand: parsing and unparsing console lines, the typed console variables' argument forms, the
// command registry (lookup, prefix matches, listing, register and unregister), semicolon chains, the saved-command
// history, a failing command, and the names of the sim's commands. The engine's own test variables (con_TestVar,
// con_TestVarBool, con_TestVarUByte, con_TestVarFloat, con_TestVarStr) are used and put back after each test.

#include "legacy/exceptions/StdExcept.h"
#include "lua/LuaObject.h"
#include "moho/console/CConAlias.h"
#include "moho/console/CConCommand.h"
#include "moho/core/Thread.h"
#include "moho/misc/IConOutputHandler.h"
#include "moho/sim/CSimConCommand.h"

#include "scfa/core/utils/Logging.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{
  /**
   * A command of the sim that does nothing.
   */
  class IdleSimCommand final : public moho::CSimConCommand
  {
  public:
    explicit IdleSimCommand(
      const char* const name
    )
      : CSimConCommand(true, name)
    {}

    int Run(
      moho::Sim*,
      ParsedCommandArgs*,
      moho::math::Vector3f*,
      moho::CArmyImpl*,
      moho::EntitySetTemplate<moho::Unit>*
    ) override
    {
      return 0;
    }
  };

  std::vector<std::string> Parse(
    const char* text,
    std::string* remainder = nullptr
  )
  {
    fa::vector<fa::string> tokens;
    fa::string rest;
    moho::CON_ParseCommand(text, tokens, rest);
    if (remainder != nullptr) {
      *remainder = rest.c_str();
    }
    std::vector<std::string> out;
    for (const fa::string& token : tokens) {
      out.emplace_back(token.data(), token.size());
    }
    return out;
  }

  std::string Unparse(
    const std::vector<std::string>& tokens
  )
  {
    fa::vector<fa::string> in;
    for (const std::string& token : tokens) {
      in.push_back(fa::string(token.data(), token.size()));
    }
    return moho::CON_UnparseCommand(in).c_str();
  }

  /**
   * Keeps every log line, to read what a variable printed.
   */
  class LogLines final : public scfa::LogTarget
  {
  public:
    LogLines()
      : scfa::LogTarget(true)
    {}

    void OnMessage(
      scfa::LogSeverity,
      const fa::string& message,
      const fa::vector<fa::string>&,
      int
    ) override
    {
      mLines.emplace_back(message.c_str());
    }

    bool Has(
      const std::string& text
    ) const
    {
      for (const std::string& line : mLines) {
        if (line.contains(text)) {
          return true;
        }
      }
      return false;
    }

    std::vector<std::string> mLines;
  };

  /**
   * Keeps every console line, to read what a variable printed (CON_Printf).
   */
  class ConsoleLines final : public moho::IConOutputHandler
  {
  public:
    ConsoleLines()
    {
      // CON_Printf prints in place only on the thread THREAD_InitInvoke recorded; the test runs there.
      moho::THREAD_InitInvoke();
      ListLinkBefore(&moho::CON_GetOutputHandlers());
    }

    void Handle(
      const char* const text
    ) override
    {
      mLines.emplace_back(text != nullptr ? text : "");
    }

    bool Has(
      const std::string& text
    ) const
    {
      return std::ranges::any_of(mLines, [&text](const std::string& line) {
        return line.contains(text);
      });
    }

    std::vector<std::string> mLines;
  };

  /**
   * Saves the test variables and restores them after each test.
   */
  class Console : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      mInt = moho::con_TestVar;
      mBool = moho::con_TestVarBool;
      mByte = moho::con_TestVarUByte;
      mFloat = moho::con_TestVarFloat;
      mStr = moho::con_TestVarStr.c_str();
    }

    void TearDown() override
    {
      moho::con_TestVar = mInt;
      moho::con_TestVarBool = mBool;
      moho::con_TestVarUByte = mByte;
      moho::con_TestVarFloat = mFloat;
      moho::con_TestVarStr = fa::string(mStr.c_str());
    }

  private:
    int mInt = 0;
    bool mBool = false;
    std::uint8_t mByte = 0;
    float mFloat = 0.0f;
    std::string mStr;
  };

  /**
   * A command that always fails, to see the chain go on after it.
   */
  class FailingCommand final : public moho::CConCommand
  {
  public:
    FailingCommand()
      : moho::CConCommand("test_ConsoleFails", "always throws")
    {}

    void Handle(
      const fa::vector<fa::string>&
    ) override
    {
      ++mCalls;
      throw fa::runtime_error(fa::string("refused on purpose"));
    }

    int mCalls = 0;
  };

  /**
   * Runs an empty dispatch on another thread, to see whether its failure stays on that thread.
   */
  class EmptyDispatchOnAnotherThreadCommand final : public moho::CConCommand
  {
  public:
    EmptyDispatchOnAnotherThreadCommand()
      : moho::CConCommand("test_ConsoleCrossThreadEmpty", "runs an empty dispatch on another thread")
    {}

    void Handle(
      const fa::vector<fa::string>&
    ) override
    {
      // The empty text fails before any registry lookup, so the other thread touches no shared console state;
      // joining it keeps the check free of timing.
      std::thread innerThread([this] {
        mInnerResult = moho::CON_TryExecute("");
      });
      innerThread.join();
      ++mCalls;
    }

    bool mInnerResult = true;
    int mCalls = 0;
  };

  /**
   * Throws a standard exception, to see the dispatcher leave it for the caller.
   */
  class StdThrowingCommand final : public moho::CConCommand
  {
  public:
    StdThrowingCommand()
      : moho::CConCommand("test_ConsoleStdThrows", "always throws a std exception")
    {}

    void Handle(
      const fa::vector<fa::string>&
    ) override
    {
      ++mCalls;
      throw std::runtime_error("std exception on purpose");
    }

    int mCalls = 0;
  };

  /**
   * Supplies an in-memory Lua chunk and state to the console's synchronous Lua adapter.
   */
  class LuaChunkCommand final : public moho::CConCommand
  {
  public:
    LuaChunkCommand(
      const char* name,
      LuaPlus::LuaState* state
    )
      : moho::CConCommand(name, "runs a Lua chunk from one console argument")
      , mState(state)
    {}

    void Handle(
      const fa::vector<fa::string>& args
    ) override
    {
      const fa::string* const chunk = moho::ConCommandArg(args, 1u);
      moho::CON_ExecuteLuaChunk(chunk != nullptr ? chunk->c_str() : nullptr, mState);
    }

  private:
    LuaPlus::LuaState* const mState;
  };

  class ScopedUnknownConsoleHandler final
  {
  public:
    explicit ScopedUnknownConsoleHandler(
      moho::UnknownCommandHandler handler
    )
      : mPreviousHandler(moho::CON_GetUnknownCommandHandler())
    {
      moho::CON_SetUnknownCommandHandler(handler);
    }

    ~ScopedUnknownConsoleHandler()
    {
      moho::CON_SetUnknownCommandHandler(mPreviousHandler);
    }

  private:
    const moho::UnknownCommandHandler mPreviousHandler;
  };

  /**
   * Keeps the tokens it was called with.
   */
  class TokensCommand final : public moho::CConCommand
  {
  public:
    TokensCommand()
      : moho::CConCommand("test_ConsoleTokens", "keeps its tokens")
    {}

    void Handle(
      const fa::vector<fa::string>& args
    ) override
    {
      mTokens.clear();
      for (const fa::string& token : args) {
        mTokens.emplace_back(token.data(), token.size());
      }
    }

    std::vector<std::string> mTokens;
  };

  std::uint32_t gTestU32 = 0;
  moho::TConVar<std::uint32_t> gTestU32Var("test_ConsoleU32", "uint32 console test variable", &gTestU32);
} // namespace

TEST(
  ConsoleParse,
  SplitsTokensQuotesCommentsAndTheRestAfterASemicolon
)
{
  std::string rest;
  EXPECT_EQ(Parse("a  b\t\"c d\" e;next cmd", &rest), (std::vector<std::string>{"a", "b", "c d", "e"}));
  EXPECT_EQ(rest, "next cmd");

  EXPECT_EQ(Parse("x y # comment z"), (std::vector<std::string>{"x", "y"}));
  EXPECT_EQ(Parse("x y// comment"), (std::vector<std::string>{"x", "y"}));
  EXPECT_EQ(Parse("x a/b"), (std::vector<std::string>{"x", "a/b"})) << "one slash is part of a token";
  EXPECT_EQ(Parse(R"(say "a \"q\" b\\c")"), (std::vector<std::string>{"say", R"(a "q" b\c)"}));
  EXPECT_EQ(Parse(R"(say \"word)"), (std::vector<std::string>{"say", "\"word"})) << "an escaped quote outside quotes";
  EXPECT_EQ(Parse("say \"#;// inside\""), (std::vector<std::string>{"say", "#;// inside"}));

  EXPECT_TRUE(Parse("").empty());
  EXPECT_TRUE(Parse(nullptr).empty());
  EXPECT_TRUE(Parse("   ", &rest).empty());
  EXPECT_EQ(Parse("only;", &rest), (std::vector<std::string>{"only"}));
  EXPECT_EQ(rest, "") << "nothing after the semicolon";
}

TEST(
  ConsoleParse,
  UnparseQuotesWhatTheParserWouldSplitAndRoundTrips
)
{
  EXPECT_EQ(Unparse({"set", "x", "1"}), "set x 1");
  EXPECT_EQ(Unparse({"say", "two words", ""}), R"(say "two words" "")");
  EXPECT_EQ(Unparse({"q", R"(a"b\c)"}), R"(q "a\"b\\c")");
  EXPECT_EQ(Unparse({"c", "#x", "a;b", "u//v", "t\tu"}), "c \"#x\" \"a;b\" \"u//v\" \"t\tu\"");
  EXPECT_EQ(Unparse({}), "");

  const std::vector<std::string> tokens{"cmd", "a b", R"(q"x)", R"(back\slash)", "#hash", "semi;colon", "plain"};
  EXPECT_EQ(Parse(Unparse(tokens).c_str()), tokens);
}

TEST(
  ConsoleParse,
  LineBreaksStayInsideTheirToken
)
{
  EXPECT_EQ(
    Parse("SimLua local a = 1\n-- comment\r\nLOG('J1')"),
    (std::vector<std::string>{"SimLua", "local", "a", "=", "1\n--", "comment\r\nLOG('J1')"})
  );
  EXPECT_EQ(Unparse({"a\nb", "c"}), "a\nb c") << "a line break needs no quotes";
  EXPECT_EQ(Parse(Unparse({"a\nb", "\n", "c\r"}).c_str()), (std::vector<std::string>{"a\nb", "\n", "c\r"}));
}

TEST(
  ConsoleAlias,
  HandsItsArgumentsOnUnchanged
)
{
  TokensCommand command;
  moho::CConAlias alias("test_ConsoleAlias", "expands to test_ConsoleTokens", "test_ConsoleTokens first");

  moho::ExecuteConsoleCommandText("test_ConsoleAlias");
  EXPECT_EQ(command.mTokens, (std::vector<std::string>{"test_ConsoleTokens", "first"}));

  moho::ExecuteConsoleCommandText("test_ConsoleAlias x\n-- y \"two words\" \"u//v\" \"#;\" \"\" q\"r b\\c last");
  EXPECT_EQ(
    command.mTokens,
    (std::vector<std::string>{
      "test_ConsoleTokens", "first", "x\n--", "y", "two words", "u//v", "#;", "", "q\"r", "b\\c", "last"
    })
  );
}

TEST_F(
  Console,
  IntVariableTakesValuesOperatorsAndSwitchWords
)
{
  struct Step
  {
    const char* command;
    int expected;
  };
  const Step steps[] = {
    {"con_TestVar 5", 5},
    {"con_TestVar = 7", 7},
    {"con_TestVar += 3", 10},
    {"con_TestVar -= 4", 6},
    {"con_TestVar *= 3", 18},
    {"con_TestVar /= 4", 4},
    {"con_TestVar %= 3", 1},
    {"con_TestVar |= 6", 7},
    {"con_TestVar &= 5", 5},
    {"con_TestVar ^= 1", 4},
    {"con_TestVar off", 0},
    {"con_TestVar on", 1},
    {"con_TestVar tog", 0},
    {"con_TestVar tog", 1},
    {"con_TestVar FALSE", 0},
    {"con_TestVar True", 1},
    {"CON_TESTVAR 42", 42}, // names are case-insensitive
  };
  for (const Step& step : steps) {
    moho::CON_Execute(step.command);
    EXPECT_EQ(moho::con_TestVar, step.expected) << step.command;
  }
  moho::CON_Execute("con_TestVar"); // no argument: unchanged
  EXPECT_EQ(moho::con_TestVar, 42);
  moho::CON_Execute("con_TestVar = "); // "=" without a value is read as a number: 0
  EXPECT_EQ(moho::con_TestVar, 0);
}

TEST_F(
  Console,
  ByteAndUInt32VariablesWrapAndReadHex
)
{
  moho::CON_Execute("con_TestVarUByte = 255");
  EXPECT_EQ(moho::con_TestVarUByte, 255);
  moho::CON_Execute("con_TestVarUByte += 1");
  EXPECT_EQ(moho::con_TestVarUByte, 0) << "uint8 wraps";
  moho::CON_Execute("con_TestVarUByte tog");
  EXPECT_EQ(moho::con_TestVarUByte, 1);

  moho::CON_Execute("test_ConsoleU32 0x10");
  EXPECT_EQ(gTestU32, 16u);
  moho::CON_Execute("test_ConsoleU32 *= 0x10");
  EXPECT_EQ(gTestU32, 256u);
  moho::CON_Execute("test_ConsoleU32 = 2000000000");
  EXPECT_EQ(gTestU32, 2000000000u);
}

TEST_F(
  Console,
  FloatVariableTakesValuesAndOperators
)
{
  moho::CON_Execute("con_TestVarFloat = 1.5");
  moho::CON_Execute("con_TestVarFloat += 0.25");
  moho::CON_Execute("con_TestVarFloat -= 0.75");
  moho::CON_Execute("con_TestVarFloat *= 4");
  moho::CON_Execute("con_TestVarFloat /= 2");
  EXPECT_FLOAT_EQ(moho::con_TestVarFloat, 2.0f);
  moho::CON_Execute("con_TestVarFloat 3.5");
  EXPECT_FLOAT_EQ(moho::con_TestVarFloat, 3.5f);
}

TEST_F(
  Console,
  BoolVariableTogglesShowsAndParses
)
{
  ConsoleLines console;
  LogLines log;
  moho::con_TestVarBool = false;
  moho::CON_Execute("con_TestVarBool");
  EXPECT_TRUE(moho::con_TestVarBool) << "no argument toggles";
  EXPECT_TRUE(console.Has("toggled con_TestVarBool equals on"));
  moho::CON_Execute("con_TestVarBool show");
  EXPECT_TRUE(console.Has("flag con_TestVarBool is on"));
  EXPECT_FALSE(log.Has("con_TestVarBool is")) << "the binary prints these to the console only";

  moho::CON_Execute("con_TestVarBool = 0");
  EXPECT_FALSE(moho::con_TestVarBool);
  moho::CON_Execute("con_TestVarBool ON");
  EXPECT_TRUE(moho::con_TestVarBool);
  moho::CON_Execute("con_TestVarBool false");
  EXPECT_FALSE(moho::con_TestVarBool);
  moho::CON_Execute("con_TestVarBool tog");
  EXPECT_TRUE(moho::con_TestVarBool);
  moho::CON_Execute("con_TestVarBool 0");
  EXPECT_FALSE(moho::con_TestVarBool);
  moho::CON_Execute("con_TestVarBool 5");
  EXPECT_TRUE(moho::con_TestVarBool);
}

TEST_F(
  Console,
  StringVariableAssignsAndPrints
)
{
  ConsoleLines console;
  LogLines log;
  moho::CON_Execute("con_TestVarStr hello");
  EXPECT_STREQ(moho::con_TestVarStr.c_str(), "hello");
  moho::CON_Execute("con_TestVarStr = \"two words\"");
  EXPECT_STREQ(moho::con_TestVarStr.c_str(), "two words");
  moho::CON_Execute("con_TestVarStr");
  EXPECT_TRUE(console.Has("string con_TestVarStr == two words"));
  EXPECT_FALSE(log.Has("string con_TestVarStr ==")) << "the binary prints this to the console only";
}

TEST_F(
  Console,
  NumberVariablesPrintTheirValueToTheConsole
)
{
  ConsoleLines console;
  LogLines log;
  moho::CON_Execute("con_TestVar 42");
  moho::CON_Execute("con_TestVar");
  EXPECT_TRUE(console.Has("int con_TestVar == 42"));
  moho::CON_Execute("con_TestVarUByte 7");
  moho::CON_Execute("con_TestVarUByte");
  EXPECT_TRUE(console.Has("uint8 con_TestVarUByte == 7"));
  moho::CON_Execute("con_TestVarFloat 0.5");
  moho::CON_Execute("con_TestVarFloat");
  EXPECT_TRUE(console.Has("float con_TestVarFloat == 0.5000"));
  moho::CON_Execute("test_ConsoleU32 26");
  moho::CON_Execute("test_ConsoleU32");
  EXPECT_TRUE(console.Has("uint32 test_ConsoleU32 == 26 (1a)"));
  for (const std::string& line : log.mLines) {
    EXPECT_FALSE(line.contains(" == ")) << "the binary prints these to the console only: " << line;
  }
}

TEST_F(
  Console,
  AVariableThatARunningGameDoesNotFollowSaysSoWhenItIsSet
)
{
  ConsoleLines console;
  const std::string note = "from the next lobby or skirmish";
  moho::CON_Execute("path_FlowField");
  EXPECT_FALSE(console.Has(note)) << "asking for the value sets nothing";
  moho::CON_Execute("path_FlowField 0");
  EXPECT_TRUE(console.Has(note));

  console.mLines.clear();
  moho::CON_Execute("con_TestVar 42");
  EXPECT_TRUE(console.mLines.empty()) << "a variable without a note stays silent, as in the original game";
}

TEST_F(
  Console,
  ChainsRunInOrderAndSurviveUnknownAndFailingCommands
)
{
  LogLines log;
  FailingCommand failing;
  moho::CON_Execute("con_TestVar 1; no_such_command x ; test_ConsoleFails; con_TestVar += 2;con_TestVar *= 5");
  EXPECT_EQ(moho::con_TestVar, 15);
  EXPECT_EQ(failing.mCalls, 1);
  EXPECT_TRUE(log.Has("Failed to run console command")) << "a failing command is logged";
  EXPECT_TRUE(log.Has("refused on purpose"));

  moho::CON_Executef("con_TestVar = %d", 9);
  EXPECT_EQ(moho::con_TestVar, 9);
  moho::CON_Execute(";;  ;");
  moho::CON_Execute(nullptr);
  moho::CON_Execute("hockey"); // the old unknown-command joke, which prints instead of failing
  EXPECT_EQ(moho::con_TestVar, 9);
}

TEST_F(
  Console,
  TryExecuteReportsMissingThrowingAndEmptyCommands
)
{
  ConsoleLines console;
  LogLines log;
  const ScopedUnknownConsoleHandler noFallback(nullptr);
  FailingCommand failing;
  moho::con_TestVar = 0;

  EXPECT_FALSE(moho::CON_TryExecute("test_ConsoleMissing"));
  EXPECT_TRUE(console.Has("No such console command \"test_ConsoleMissing\""));
  EXPECT_FALSE(moho::CON_TryExecute("test_ConsoleFails"));
  EXPECT_EQ(failing.mCalls, 1);
  EXPECT_TRUE(log.Has("Failed to run console command test_ConsoleFails: refused on purpose"));

  EXPECT_FALSE(moho::CON_TryExecute(nullptr));
  for (const char* const empty : {"", " \t", ";;  ;", "# comment", "\"\""}) {
    EXPECT_FALSE(moho::CON_TryExecute(empty)) << empty;
  }

  EXPECT_TRUE(moho::CON_TryExecute("; con_TestVar += 1; ; # comment"));
  EXPECT_EQ(moho::con_TestVar, 1);
}

TEST_F(
  Console,
  TryExecuteUsesTheUnknownHandlerVerdictAndPreservesItsExceptions
)
{
  ConsoleLines console;
  moho::con_TestVar = 0;
  const ScopedUnknownConsoleHandler fallback([](const fa::vector<fa::string>& tokens) -> bool {
    ++moho::con_TestVar;
    if (tokens[0] == "test_ConsoleFallbackThrows") {
      throw fa::runtime_error(fa::string("fallback threw on purpose"));
    }
    return tokens[0] == "test_ConsoleRecovered" && tokens.size() == 2 && tokens[1] == "two words";
  });

  EXPECT_TRUE(moho::CON_TryExecute("test_ConsoleRecovered \"two words\""));
  EXPECT_EQ(moho::con_TestVar, 1);
  EXPECT_FALSE(console.Has("No such console command"));
  EXPECT_FALSE(moho::CON_TryExecute("test_ConsoleRecovered \"wrong argument\""));
  EXPECT_EQ(moho::con_TestVar, 2);
  EXPECT_TRUE(console.Has("No such console command \"test_ConsoleRecovered\""));

  EXPECT_TRUE(moho::CON_TryExecute("hockey"));
  EXPECT_EQ(moho::con_TestVar, 2);
  EXPECT_THROW((void)moho::CON_TryExecute("test_ConsoleFallbackThrows; con_TestVar += 10"), fa::runtime_error);
  EXPECT_EQ(moho::con_TestVar, 3);
  EXPECT_TRUE(moho::CON_TryExecute("con_TestVar += 1"));
  EXPECT_EQ(moho::con_TestVar, 4);
}

TEST_F(
  Console,
  TryExecuteContinuesChainsAndCarriesNestedAliasFailures
)
{
  ConsoleLines console;
  const ScopedUnknownConsoleHandler noFallback(nullptr);
  FailingCommand failing;
  moho::CConAlias inner("test_ConsoleInnerAlias", "runs a failing command", "test_ConsoleFails; con_TestVar *= 5");
  moho::CConAlias outer("test_ConsoleOuterAlias", "runs the inner alias", "test_ConsoleInnerAlias; con_TestVar += 2");
  moho::con_TestVar = 1;

  EXPECT_FALSE(moho::CON_TryExecute("con_TestVar += 2; test_ConsoleMissing; con_TestVar *= 5"));
  EXPECT_EQ(moho::con_TestVar, 15);
  EXPECT_TRUE(console.Has("No such console command \"test_ConsoleMissing\""));

  EXPECT_FALSE(moho::CON_TryExecute("test_ConsoleOuterAlias; con_TestVar *= 2"));
  EXPECT_EQ(failing.mCalls, 1);
  EXPECT_EQ(moho::con_TestVar, 154);

  EXPECT_TRUE(moho::CON_TryExecute("con_TestVar += 1"));
  EXPECT_EQ(moho::con_TestVar, 155);
}

TEST_F(
  Console,
  TryExecuteDoesNotLetAnotherThreadsFailurePoisonThisThread
)
{
  EmptyDispatchOnAnotherThreadCommand command;
  moho::con_TestVar = 0;

  EXPECT_TRUE(moho::CON_TryExecute("test_ConsoleCrossThreadEmpty")) << "the outer dispatch succeeded";
  EXPECT_EQ(command.mCalls, 1);
  EXPECT_FALSE(command.mInnerResult) << "the inner empty dispatch really failed, on its own thread";
  EXPECT_TRUE(moho::CON_TryExecute("con_TestVar += 1"));
  EXPECT_EQ(moho::con_TestVar, 1);
}

TEST_F(
  Console,
  TryExecutePreservesNonFaExceptionsFromRegisteredHandlers
)
{
  StdThrowingCommand command;
  moho::con_TestVar = 0;
  bool caughtStd = false;

  try {
    (void)moho::CON_TryExecute("test_ConsoleStdThrows; con_TestVar += 10");
    ADD_FAILURE() << "a non-fa exception must reach the caller";
  } catch (const fa::runtime_error&) {
    ADD_FAILURE() << "the std exception was turned into an fa one";
  } catch (const std::runtime_error& error) {
    caughtStd = true;
    EXPECT_STREQ(error.what(), "std exception on purpose");
  }

  EXPECT_TRUE(caughtStd);
  EXPECT_EQ(command.mCalls, 1);
  EXPECT_EQ(moho::con_TestVar, 0) << "the rest of the chain does not run past a propagating exception";
  EXPECT_TRUE(moho::CON_TryExecute("con_TestVar += 1"));
  EXPECT_EQ(moho::con_TestVar, 1);
}

TEST_F(
  Console,
  TryExecuteReportsEmptyMalformedAndFailingLuaChunks
)
{
  LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
  LuaChunkCommand command("test_ConsoleLua", &state);
  LogLines log;
  lua_State* const rawState = state.GetCState();
  lua_pushnumber(rawState, 42);
  const int savedTop = lua_gettop(rawState);

  moho::CON_Execute(R"(test_ConsoleLua "console_lua_result = 3")");
  ASSERT_TRUE(moho::CON_TryExecute(R"(test_ConsoleLua "console_lua_result = console_lua_result + 4; return false")"));
  EXPECT_EQ(state.GetGlobal("console_lua_result").GetInteger(), 7);

  EXPECT_FALSE(moho::CON_TryExecute("test_ConsoleLua"));
  EXPECT_FALSE(moho::CON_TryExecute(R"(test_ConsoleLua "")"));
  EXPECT_FALSE(moho::CON_TryExecute(R"(test_ConsoleLua "local =")"));
  EXPECT_TRUE(log.Has("Fault running lua command:"));
  EXPECT_FALSE(moho::CON_TryExecute(R"cmd(test_ConsoleLua "error('console Lua runtime failure')")cmd"));
  EXPECT_TRUE(log.Has("console Lua runtime failure"));

  ASSERT_EQ(lua_gettop(rawState), savedTop);
  EXPECT_EQ(lua_tonumber(rawState, savedTop), 42);
  EXPECT_TRUE(moho::CON_TryExecute(R"(test_ConsoleLua "console_lua_result = 8")"));
  EXPECT_EQ(state.GetGlobal("console_lua_result").GetInteger(), 8);
}

TEST_F(
  Console,
  TryExecuteCarriesLuaFailuresThroughConExecuteAndAliases
)
{
  LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
  lua_pushcfunction(state.GetCState(), &moho::cfunc_ConExecute);
  lua_setglobal(state.GetCState(), "ConExecute");
  LuaChunkCommand command("test_ConsoleLua", &state);
  moho::CConAlias alias(
    "test_ConsoleLuaAlias",
    "runs a failing Lua chunk",
    R"cmd(test_ConsoleLua "error('nested Lua failure')"; con_TestVar += 2)cmd"
  );
  moho::con_TestVar = 1;

  EXPECT_FALSE(
    moho::CON_TryExecute(
      R"(test_ConsoleLua "ConExecute('test_ConsoleLuaAlias'); console_lua_result = 17"; con_TestVar *= 3)"
    )
  );
  EXPECT_EQ(moho::con_TestVar, 9);
  EXPECT_TRUE(moho::CON_TryExecute(R"cmd(test_ConsoleLua "assert(console_lua_result == 17)")cmd"));
}

TEST_F(
  Console,
  TryExecuteReportsMissingAndUnboundLuaStates
)
{
  LuaPlus::LuaState unboundState(LuaPlus::LuaState::UNBOUND);
  LuaChunkCommand missing("test_ConsoleMissingLuaState", nullptr);
  LuaChunkCommand unbound("test_ConsoleUnboundLuaState", &unboundState);
  moho::con_TestVar = 0;

  EXPECT_FALSE(moho::CON_TryExecute(R"(test_ConsoleMissingLuaState "return 1"; con_TestVar += 1)"));
  EXPECT_FALSE(moho::CON_TryExecute(R"(test_ConsoleUnboundLuaState "return 1"; con_TestVar += 1)"));
  EXPECT_EQ(moho::con_TestVar, 2);
}

TEST_F(
  Console,
  SavedCommandRunsAgainAsTheLastCommand
)
{
  moho::con_TestVar = 0;
  moho::CON_ExecuteSave("con_TestVar += 3");
  EXPECT_EQ(moho::con_TestVar, 3);
  moho::CON_ExecuteLastCommand();
  EXPECT_EQ(moho::con_TestVar, 6);
  moho::CON_ExecuteSave("");
  moho::CON_ExecuteLastCommand();
  EXPECT_EQ(moho::con_TestVar, 9) << "an empty command is not saved";
}

TEST(
  ConsoleRegistry,
  FindsByAnyCaseListsAndMatchesPrefixes
)
{
  moho::CConCommand* const command = moho::CON_FindCommand("con_testvar");
  ASSERT_NE(command, nullptr);
  EXPECT_STREQ(command->mName, "con_TestVar");
  EXPECT_EQ(moho::CON_FindCommand("CON_TESTVAR"), command);
  EXPECT_EQ(moho::CON_FindCommand(nullptr), nullptr);
  EXPECT_EQ(moho::CON_FindCommand("con_TestVa"), nullptr) << "lookup is by the whole name";

  const fa::vector<fa::string> matches = moho::CON_GetFindTextMatches("CON_TESTVAR");
  std::vector<std::string> names;
  for (const fa::string& match : matches) {
    names.emplace_back(match.c_str());
  }
  for (const char* expected :
       {"con_TestVar", "con_TestVarBool", "con_TestVarFloat", "con_TestVarStr", "con_TestVarUByte"}) {
    EXPECT_NE(std::find(names.begin(), names.end(), expected), names.end()) << expected;
  }
  EXPECT_TRUE(moho::CON_GetFindTextMatches("").empty());
  EXPECT_TRUE(moho::CON_GetFindTextMatches(nullptr).empty());
  EXPECT_TRUE(moho::CON_GetFindTextMatches("zzz_no_such_prefix").empty());

  fa::string list("before\n");
  moho::CON_GetCommandList(list, true);
  const std::string withDescriptions = list.c_str();
  EXPECT_EQ(withDescriptions.rfind("before\n", 0), 0u) << "the list is appended";
  EXPECT_NE(withDescriptions.find("console commands installed:"), std::string::npos);
  EXPECT_NE(withDescriptions.find("  test_ConsoleU32 - uint32 console test variable\n"), std::string::npos);

  fa::string names2;
  moho::CON_GetCommandList(names2, false);
  EXPECT_NE(std::string(names2.c_str()).find("\ntest_ConsoleU32\n"), std::string::npos);
}

TEST(
  ConsoleRegistry,
  CommandsRegisterForTheirLifetimeAndDuplicatesWarn
)
{
  LogLines log;
  int value = 0;
  {
    moho::TConVar<int> scoped("test_ConsoleScoped", "lives for one block", &value);
    moho::CON_Execute("test_ConsoleScoped 4");
    EXPECT_EQ(value, 4);

    {
      moho::TConVar<int> duplicate("test_ConsoleScoped", "second definition", &value);
      EXPECT_TRUE(log.Has("Redundant definition of console command \"test_ConsoleScoped\""));
      EXPECT_EQ(moho::CON_FindCommand("test_ConsoleScoped"), &scoped) << "the first definition stays";
    }
    EXPECT_EQ(moho::CON_FindCommand("test_ConsoleScoped"), &scoped) << "also when the refused one goes";
    moho::CON_Execute("test_ConsoleScoped 7");
    EXPECT_EQ(value, 7);

    moho::TConVar<int> otherCase("TEST_consolescoped", "the name in other letters", &value);
    moho::UnregisterConCommand(otherCase);
    EXPECT_EQ(moho::CON_FindCommand("test_ConsoleScoped"), &scoped) << "names are the same in any case";
  }
  EXPECT_EQ(moho::CON_FindCommand("test_ConsoleScoped"), nullptr);
  moho::CON_Execute("test_ConsoleScoped 9");
  EXPECT_EQ(value, 7);
}

/**
 * The first of two commands with one name goes first: its name goes with it, and the refused one has none to remove.
 */
TEST(
  ConsoleRegistry,
  TheRegisteredCommandTakesItsNameWithItAndTheRefusedOneWarns
)
{
  LogLines log;
  int value = 0;
  auto first = std::make_unique<moho::TConVar<int>>("test_ConsoleFirst", "registered", &value);
  auto refused = std::make_unique<moho::TConVar<int>>("test_ConsoleFirst", "refused", &value);
  first.reset();
  EXPECT_EQ(moho::CON_FindCommand("test_ConsoleFirst"), nullptr);
  EXPECT_FALSE(log.Has("Removing an unrecognised console command"));
  refused.reset();
  EXPECT_TRUE(log.Has("Removing an unrecognised console command: \"test_ConsoleFirst\""));
}

/**
 * The sim's own commands: the later of two with one name replaces the first, whose end must not take it away.
 */
TEST(
  ConsoleRegistry,
  AReplacedCommandOfTheSimLeavesTheOneThatReplacedIt
)
{
  auto first = std::make_unique<IdleSimCommand>("test_SimScoped");
  {
    const IdleSimCommand later("TEST_simscoped");
    EXPECT_EQ(moho::FindRegisteredSimConCommand("test_SimScoped"), &later);
    first.reset();
    EXPECT_EQ(moho::FindRegisteredSimConCommand("test_SimScoped"), &later) << "also when the replaced one goes";
  }
  EXPECT_EQ(moho::FindRegisteredSimConCommand("test_SimScoped"), nullptr);
}

TEST(
  ConsoleRegistry,
  EchoAndListRunWithoutAConsoleWindow
)
{
  fa::vector<fa::string> args;
  args.push_back(fa::string("echo"));
  moho::CON_Echo(args); // nothing to say
  args.push_back(fa::string("hello"));
  args.push_back(fa::string("world"));
  moho::CON_Echo(args);
  moho::CON_ListCommands(args);
  SUCCEED();
}
