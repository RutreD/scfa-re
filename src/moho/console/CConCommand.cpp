// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/console/CConCommand.h"
#include "moho/console/ConCommandJoin.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <map>
#include <mutex>
#include <new>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>

#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/streams/FileStream.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/exceptions/StdExcept.h"
#include "legacy/containers/Vector.h"
#include "lua/LuaObject.h"
#include "lua/LuaRuntimeTypes.h"
#include "moho/animation/CAniSkel.h"
#include "moho/client/Localization.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/console/CConAlias.h"
#include "moho/console/CConFunc.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/core/Thread.h"
#include "moho/entity/Entity.h"
#include "moho/entity/UserEntity.h"
#include "moho/math/MathReflection.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_String.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/misc/ScrDebugHooks.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/misc/IConOutputHandler.h"
#include "moho/misc/Stats.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/resource/RResId.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprintCapabilityEnums.h"
#include "moho/sim/CRandomStream.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/Sim.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/UserArmy.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/UnitAttributes.h"
#include "moho/unit/core/UserUnit.h"
#include "platform/NumberText.h"

using namespace moho;

namespace moho
{
  extern bool sPathDebuggerEnabled;
}

namespace moho
{
  [[nodiscard]] fa::string ToString(const moho::math::Vector3f& value);
}

bool moho::con_TestVarBool = false;
int moho::con_TestVar = 0;
std::uint8_t moho::con_TestVarUByte = 0;
float moho::con_TestVarFloat = 0.0f;

fa::string moho::con_TestVarStr("string");
bool moho::snd_ExtraDoWorkCalls = true;
int moho::recon_debug = -1; // -1: no army selected
bool moho::sPathDebuggerEnabled = false;
int moho::rule_Paranoid = 0;
float moho::rule_BlueprintReloadDelay = 0.5f;

/**
 * Issue-thread pacing convars, read by `CSimDriver::ThreadRun`. `net_Lag` is
 * subtracted from how far ahead of the last executed beat the thread is
 * willing to run, so raising it issues beats earlier; the debug level gates
 * the thread's running/waiting/exiting trace.
 */
int moho::sim_IssueThreadDebugLevel = 0;
/**
 * FAF's userInit.lua reports any change to it to moderators, so games run at
 * 500.
 */
float moho::net_Lag = 500.0f;

/**
 * AI economy tuning convars referenced by `moho::CEconomy::Reset`. The
 * console-startup registration wires these up as `TConVar<float>` instances at
 * static-init time; the storage definitions live here alongside the other
 * engine convars.
 */
float moho::ai_InitialEnergyCurrency = 0.0f;
float moho::ai_InitialMassCurrency = 0.0f;
float moho::ai_InitialEnergyCurrencyMax = 0.0f;
float moho::ai_InitialMassCurrencyMax = 0.0f;

namespace
{
  constexpr std::size_t kSavedConsoleCommandLimit = 0x64u;
  constexpr const char* kConTextMatchesHelpText = "strings ContextMatches(string)";
  constexpr const char* kConExecuteHelpText = "ConExecute('command string') -- Perform a console command";
  constexpr const char* kConExecuteSaveHelpText =
    "ConExecuteSave('command string') -- Perform a console command, saved to stack";

  /**
   * Saved console-command history, newest first.
   */
  fa::vector<fa::string> gSavedConsoleCommands;

  [[nodiscard]] LuaPlus::LuaState* ResolveBindingState(
    lua_State* const luaContext
  ) noexcept
  {
    return luaContext ? luaContext->stateUserData : nullptr;
  }

  [[nodiscard]]
  bool TokenEq(
    const fa::string* token,
    const std::string_view text
  ) noexcept
  {
    return token != nullptr && token->view() == text;
  }

  [[nodiscard]]
  bool TokenEqNoCase(
    const fa::string* token,
    const char* text
  ) noexcept
  {
    return token != nullptr && token->equals_no_case(text);
  }

  [[nodiscard]]
  const char* TokenDataOrEmpty(
    const fa::string* token
  ) noexcept
  {
    return token != nullptr ? token->c_str() : "";
  }

  [[nodiscard]]
  int ParseIntToken(
    const fa::string* token
  ) noexcept
  {
    return platform::ReadInt(TokenDataOrEmpty(token));
  }

  [[nodiscard]]
  std::uint32_t ParseUInt32Token(
    const fa::string* token
  ) noexcept
  {
    return static_cast<std::uint32_t>(scfa::STR_ParseUInt32(TokenDataOrEmpty(token)));
  }

  [[nodiscard]]
  float ParseFloatToken(
    const fa::string* token
  ) noexcept
  {
    return platform::ReadFloat(TokenDataOrEmpty(token));
  }

  [[nodiscard]]
  fa::string JoinConCommandTokens(
    const fa::vector<fa::string>& args,
    const std::size_t firstTokenIndex
  )
  {
    const std::size_t count = args.size();
    if (firstTokenIndex >= count) {
      return {};
    }

    return AppendJoinedStringRange(args.data() + firstTokenIndex, args.data() + count, " ");
  }

  template <typename TValue, typename ParseFn>
  void ApplyIntegralConVarCommand(
    const fa::vector<fa::string>& args,
    TValue* value,
    ParseFn parseFn
  )
  {
    if (value == nullptr) {
      return;
    }

    const fa::string* const op = ConCommandArg(args, 1);
    const fa::string* const rhs = ConCommandArg(args, 2);

    if (TokenEq(op, "=") && rhs != nullptr) {
      *value = static_cast<TValue>(parseFn(rhs));
      return;
    }
    if (TokenEq(op, "+=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value + static_cast<TValue>(parseFn(rhs)));
      return;
    }
    if (TokenEq(op, "-=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value - static_cast<TValue>(parseFn(rhs)));
      return;
    }
    if (TokenEq(op, "*=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value * static_cast<TValue>(parseFn(rhs)));
      return;
    }
    if (TokenEq(op, "/=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value / static_cast<TValue>(parseFn(rhs)));
      return;
    }
    if (TokenEq(op, "%=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value % static_cast<TValue>(parseFn(rhs)));
      return;
    }
    if (TokenEq(op, "&=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value & static_cast<TValue>(parseFn(rhs)));
      return;
    }
    if (TokenEq(op, "|=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value | static_cast<TValue>(parseFn(rhs)));
      return;
    }
    if (TokenEq(op, "^=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value ^ static_cast<TValue>(parseFn(rhs)));
      return;
    }

    if (TokenEqNoCase(op, "on") || TokenEqNoCase(op, "true")) {
      *value = static_cast<TValue>(1);
      return;
    }
    if (TokenEqNoCase(op, "off") || TokenEqNoCase(op, "false")) {
      *value = static_cast<TValue>(0);
      return;
    }
    if (TokenEqNoCase(op, "tog")) {
      *value = static_cast<TValue>((*value == static_cast<TValue>(0)) ? 1 : 0);
      return;
    }

    if (op != nullptr) {
      *value = static_cast<TValue>(parseFn(op));
    }
  }

  /**
   * Parses bool convar commands (`=`, on/off/true/false/show/tog, numeric fallback).
   */
  void HandleBoolConVarCommand(
    const fa::vector<fa::string>& args,
    const char* name,
    bool* value
  )
  {
    if (value == nullptr) {
      return;
    }

    if (args.size() < 2) {
      *value = !*value;
      CON_Printf("toggled %s equals %s", name ? name : "", *value ? "on" : "off");
      return;
    }

    const fa::string* const op = ConCommandArg(args, 1);
    const fa::string* const rhs = ConCommandArg(args, 2);

    if (TokenEq(op, "=") && rhs != nullptr) {
      *value = ParseIntToken(rhs) != 0;
      return;
    }
    if (TokenEqNoCase(op, "on") || TokenEqNoCase(op, "true")) {
      *value = true;
      return;
    }
    if (TokenEqNoCase(op, "off") || TokenEqNoCase(op, "false")) {
      *value = false;
      return;
    }
    if (TokenEqNoCase(op, "show")) {
      CON_Printf("flag %s is %s", name ? name : "", *value ? "on" : "off");
      return;
    }
    if (TokenEqNoCase(op, "tog")) {
      *value = !*value;
      return;
    }

    *value = ParseIntToken(op) != 0;
  }

  /**
   * Parses int convar commands with arithmetic/bitwise operators and aliases.
   */
  void HandleIntConVarCommand(
    const fa::vector<fa::string>& args,
    int* value
  )
  {
    ApplyIntegralConVarCommand<int>(args, value, ParseIntToken);
  }

  /**
   * Parses uint8 convar commands with arithmetic/bitwise operators and aliases.
   */
  void HandleUInt8ConVarCommand(
    const fa::vector<fa::string>& args,
    std::uint8_t* value
  )
  {
    ApplyIntegralConVarCommand<std::uint8_t>(args, value, ParseIntToken);
  }

  /**
   * Parses uint32 convar commands; supports decimal and `0x` numeric formats.
   */
  void HandleUInt32ConVarCommand(
    const fa::vector<fa::string>& args,
    std::uint32_t* value
  )
  {
    ApplyIntegralConVarCommand<std::uint32_t>(args, value, ParseUInt32Token);
  }

  /**
   * Parses float convar commands (`=`, `+=`, `-=`, `*=`, `/=`, direct numeric).
   */
  void HandleFloatConVarCommand(
    const fa::vector<fa::string>& args,
    float* value
  )
  {
    if (value == nullptr) {
      return;
    }

    const fa::string* const op = ConCommandArg(args, 1);
    const fa::string* const rhs = ConCommandArg(args, 2);

    if (TokenEq(op, "=") && rhs != nullptr) {
      *value = ParseFloatToken(rhs);
      return;
    }
    if (TokenEq(op, "+=") && rhs != nullptr) {
      *value += ParseFloatToken(rhs);
      return;
    }
    if (TokenEq(op, "-=") && rhs != nullptr) {
      *value -= ParseFloatToken(rhs);
      return;
    }
    if (TokenEq(op, "*=") && rhs != nullptr) {
      *value *= ParseFloatToken(rhs);
      return;
    }
    if (TokenEq(op, "/=") && rhs != nullptr) {
      *value /= ParseFloatToken(rhs);
      return;
    }

    *value = ParseFloatToken(op);
  }

  /**
   * Parses string convar commands (`= value` or direct assignment); prints current value when no args.
   */
  void HandleStringConVarCommand(
    const fa::vector<fa::string>& args,
    const char* name,
    fa::string* value
  )
  {
    if (value == nullptr) {
      return;
    }

    if (args.size() >= 2) {
      const fa::string* const op = ConCommandArg(args, 1);
      const fa::string* const rhs = ConCommandArg(args, 2);

      if (TokenEq(op, "=") && rhs != nullptr) {
        *value = TokenDataOrEmpty(rhs);
      } else {
        *value = TokenDataOrEmpty(op);
      }
      return;
    }

    CON_Printf("string %s == %s", name ? name : "", value->c_str());
  }

  struct ConsoleCommandNameLess
  {
    [[nodiscard]]
    static bool operator()(
      const std::string& lhs,
      const std::string& rhs
    ) noexcept
    {
      return _stricmp(lhs.c_str(), rhs.c_str()) < 0;
    }
  };

  using ConsoleCommandMap = std::map<std::string, CConCommand*, ConsoleCommandNameLess>;

  struct ConsoleCommandRegistry
  {
    ConsoleCommandMap commandsByName;
    std::mutex lock;
  };

  /**
   * Returns the process-global command-name map.
   */
  ConsoleCommandRegistry& GetConsoleCommandRegistry()
  {
    static ConsoleCommandRegistry sRegistry;
    return sRegistry;
  }

  [[nodiscard]]
  std::string ToStdName(
    const char* const name
  )
  {
    return (name == nullptr) ? std::string{} : std::string{name};
  }

  [[nodiscard]]
  std::string ToStdName(
    const std::string_view name
  )
  {
    return std::string{name};
  }

  /**
   * Returns the first command-map node whose key compares >= target using the
   * case-insensitive command-name comparator.
   */
  [[nodiscard]]
  ConsoleCommandMap::const_iterator LowerBoundCommandByName(
    const ConsoleCommandMap& commandsByName,
    const std::string_view commandName
  )
  {
    return commandsByName.lower_bound(ToStdName(commandName));
  }

  /**
   * Moves one command-map iterator to the next in-order entry.
   */
  template <typename TIter>
  void AdvanceCommandIterator(
    TIter& it
  )
  {
    ++it;
  }

  [[nodiscard]]
  bool IsConsoleWhitespace(
    const char ch
  ) noexcept
  {
    return ch == ' ' || ch == '\t';
  }

  void PushTokenFromRange(
    const std::string& text,
    const std::size_t begin,
    const std::size_t end,
    fa::vector<fa::string>& outTokens
  )
  {
    if (begin == std::string::npos || end < begin) {
      return;
    }

    const std::size_t len = end - begin;
    outTokens.push_back(fa::string(text.data() + begin, len));
  }

  void ParseCommandLine(
    const char* const commandText,
    fa::vector<fa::string>& tokens,
    fa::string& remainder
  )
  {
    tokens.clear();
    remainder.clear();

    if (commandText == nullptr || commandText[0] == '\0') {
      return;
    }

    std::string text(commandText);
    bool inQuotes = false;
    int tokenStart = -1;
    // Where a comment or `;` ends the line; otherwise the end of `text` after the loop, which removes the
    // backslash of each escaped quote and so shortens it.
    std::size_t tokenEnd = std::string::npos;

    for (std::size_t index = 0; index < text.size(); ++index) {
      const char ch = text[index];

      if (inQuotes) {
        if (ch == '"') {
          PushTokenFromRange(text, static_cast<std::size_t>(tokenStart), index, tokens);
          tokenStart = -1;
          inQuotes = false;
          continue;
        }

        if (ch == '\\' && index + 1 < text.size() && (text[index + 1] == '"' || text[index + 1] == '\\')) {
          text.erase(index, 1);
          continue;
        }

        continue;
      }

      if (ch == '#') {
        tokenEnd = index;
        break;
      }

      if (ch == ';') {
        tokenEnd = index;
        if (index + 1 < text.size()) {
          remainder = fa::string(text.c_str() + index + 1, text.size() - (index + 1));
        }
        break;
      }

      if (ch == '/' && index + 1 < text.size() && text[index + 1] == '/') {
        tokenEnd = index;
        break;
      }

      if (IsConsoleWhitespace(ch)) {
        if (tokenStart != -1) {
          PushTokenFromRange(text, static_cast<std::size_t>(tokenStart), index, tokens);
          tokenStart = -1;
        }
        continue;
      }

      if (tokenStart == -1) {
        tokenStart = static_cast<int>(index);

        if (ch == '"') {
          inQuotes = true;
          tokenStart = static_cast<int>(index + 1);
          continue;
        }

        if (ch == '\\' && index + 1 < text.size() && text[index + 1] == '"') {
          text.erase(index, 1);
          continue;
        }
      }
    }

    if (tokenStart != -1) {
      PushTokenFromRange(
        text, static_cast<std::size_t>(tokenStart), tokenEnd == std::string::npos ? text.size() : tokenEnd, tokens
      );
    }
  }

  /**
   * Builds a quoted token and escapes embedded `"` and `\\`.
   */
  [[nodiscard]]
  fa::string StringifyToken(
    const fa::string& token
  )
  {
    std::string out;
    out.reserve(token.size() + 2);
    out.push_back('"');

    for (const char ch : token.view()) {
      if (ch == '"' || ch == '\\') {
        out.push_back('\\');
      }
      out.push_back(ch);
    }

    out.push_back('"');
    return fa::string(out.data(), out.size());
  }

  [[nodiscard]]
  bool TokenNeedsStringify(
    const fa::string& token
  ) noexcept
  {
    const std::string_view text = token.view();
    if (text.empty()) {
      return true;
    }
    if (text.contains("//")) {
      return true;
    }
    return text.find_first_of("#; \t\"") != std::string_view::npos;
  }

  /**
   * Decrements each character in-place by one.
   */
  void DecStringChars(
    fa::string& text
  )
  {
    std::string decoded = text.to_std();
    for (char& ch : decoded) {
      --ch;
    }
    text = fa::string(decoded.data(), decoded.size());
  }

  /**
   * Dispatches one formatted console line to each registered output handler.
   */
  void OutputToConHandlers(
    const fa::string& line
  )
  {
    for (IConOutputHandler* handler : CON_GetOutputHandlers()) {
      if (handler != nullptr) {
        handler->Handle(line.c_str());
      }
    }
  }

  /**
   * Finds one command in the command map by case-insensitive key.
   */
  [[nodiscard]]
  CConCommand* FindCommandInMap(
    const ConsoleCommandMap& commandsByName,
    const std::string_view commandName
  )
  {
    const std::string key = ToStdName(commandName);
    const auto it = LowerBoundCommandByName(commandsByName, key);
    if (it == commandsByName.end()) {
      return nullptr;
    }

    if (_stricmp(it->first.c_str(), key.c_str()) != 0) {
      return nullptr;
    }

    return it->second;
  }

  /**
   * Inserts command by case-insensitive key when absent; reports duplicates.
   */
  void InsertCommandByName(
    ConsoleCommandMap& commandsByName,
    CConCommand& command
  )
  {
    const std::string key = ToStdName(command.mName);
    if (key.empty()) {
      return;
    }

    const auto [it, inserted] = commandsByName.emplace(key, &command);
    if (inserted) {
      return;
    }

    if (it->second == nullptr) {
      it->second = &command;
      return;
    }

    scfa::Warnf("Redundant definition of console command \"%s\"", command.mName ? command.mName : "");
  }

  [[nodiscard]]
  CConCommand* FindRegisteredConCommand(
    const std::string_view commandName
  )
  {
    auto& registry = GetConsoleCommandRegistry();
    std::scoped_lock lock{registry.lock};
    return FindCommandInMap(registry.commandsByName, commandName);
  }
} // namespace

/**
 * const char* name, const char* description
 *
 * Initializes base command metadata and auto-registers when name is present.
 */
moho::CConCommand::CConCommand(
  const char* const name,
  const char* const description
) noexcept
  : mName(name)
  , mDescription(description)
{
  if (mName != nullptr) {
    RegisterConCommand(*this);
  }
}

/**
 * Unregisters the command when it has a name.
 */
moho::CConCommand::~CConCommand()
{
  if (mName != nullptr) {
    UnregisterConCommand(*this);
  }
}

/**
 * Registers one command by exact key and warns on duplicate definitions.
 */
void moho::RegisterConCommand(
  CConCommand& command
)
{
  auto& registry = GetConsoleCommandRegistry();
  std::scoped_lock lock{registry.lock};
  InsertCommandByName(registry.commandsByName, command);
}

/**
 * Removes one command from the global map and warns when the key is unknown. A command that was refused as a duplicate
 * leaves the entry of the first one.
 */
void moho::UnregisterConCommand(
  CConCommand& command
)
{
  const std::string key = ToStdName(command.mName);
  if (key.empty()) {
    return;
  }

  auto& registry = GetConsoleCommandRegistry();
  std::scoped_lock lock{registry.lock};

  const auto it = registry.commandsByName.find(key);
  if (it == registry.commandsByName.end()) {
    scfa::Warnf("Removing an unrecognised console command: \"%s\"", command.mName ? command.mName : "");
    return;
  }

  if (it->second == &command) {
    registry.commandsByName.erase(it);
  }
}

/**
 * Parses one console command lane into tokens and remainder text.
 */
void moho::CON_ParseCommand(
  const char* const commandText,
  fa::vector<fa::string>& tokens,
  fa::string& remainder
)
{
  ParseCommandLine(commandText, tokens, remainder);
}

/**
 * Rebuilds one command string from parsed tokens with quote escaping.
 */
fa::string moho::CON_UnparseCommand(
  const fa::vector<fa::string>& tokens
)
{
  std::string out;
  for (std::size_t index = 0; index < tokens.size(); ++index) {
    if (index != 0u) {
      out.push_back(' ');
    }

    const fa::string& token = tokens[index];
    if (TokenNeedsStringify(token)) {
      const fa::string escaped = StringifyToken(token);
      out.append(escaped.view());
    } else {
      out.append(token.view());
    }
  }

  return fa::string(out.data(), out.size());
}

/**
 * Appends command listing text into `outText`.
 */
void moho::CON_GetCommandList(
  fa::string& outText,
  const bool includeDescriptions
)
{
  std::string merged = outText.to_std();

  auto& registry = GetConsoleCommandRegistry();
  std::scoped_lock lock{registry.lock};

  if (includeDescriptions) {
    merged.append(
      scfa::STR_Printf("%d console commands installed:\n", static_cast<int>(registry.commandsByName.size())).view()
    );
  }

  for (auto it = registry.commandsByName.begin(); it != registry.commandsByName.end(); AdvanceCommandIterator(it)) {
    const auto& [name, command] = *it;
    (void)name;
    if (command == nullptr) {
      continue;
    }

    if (includeDescriptions) {
      merged.append(
        scfa::STR_Printf(
          "  %s - %s\n", command->mName ? command->mName : "", command->mDescription ? command->mDescription : ""
        )
          .view()
      );
    } else {
      merged.append(scfa::STR_Printf("%s\n", command->mName ? command->mName : "").view());
    }
  }

  outText = fa::string(merged.data(), merged.size());
}

/**
 * Returns command names starting with `prefix` (case-insensitive).
 */
fa::vector<fa::string> moho::CON_GetFindTextMatches(
  const char* const prefix
)
{
  fa::vector<fa::string> matches;
  if (prefix == nullptr || prefix[0] == '\0') {
    return matches;
  }

  const std::string needle(prefix);
  auto& registry = GetConsoleCommandRegistry();
  std::scoped_lock lock{registry.lock};

  auto it = LowerBoundCommandByName(registry.commandsByName, needle);
  const std::size_t needleSize = needle.size();

  for (; it != registry.commandsByName.cend(); AdvanceCommandIterator(it)) {
    if (_strnicmp(prefix, it->first.c_str(), needleSize) != 0) {
      break;
    }
    matches.push_back(fa::string(it->first.data(), it->first.size()));
  }

  fa::vector<fa::string> out;
  out = matches;
  return out;
}

/**
 * Formats one output line and dispatches it to console handlers.
 */
void moho::CON_Printf(
  const char* const format,
  ...
)
{
  if (format == nullptr) {
    return;
  }

  va_list args;
  va_start(args, format);
  const char* formatRef = format;
  const fa::string line = scfa::STR_Va(formatRef, args);
  va_end(args);

  if (::GetCurrentThreadId() == THREAD_GetMainThreadId()) {
    OutputToConHandlers(line);
    return;
  }

  const fa::string captured(line);
  THREAD_InvokeAsync([captured]() {
    OutputToConHandlers(captured);
  }, 0u);
}

/**
 * Looks up command metadata by exact command key.
 */
moho::CConCommand* moho::CON_FindCommand(
  const char* const commandName
)
{
  if (commandName == nullptr) {
    return nullptr;
  }
  return FindRegisteredConCommand(commandName);
}

namespace
{
  /**
   * Added in our engine implementation: constant-initialised, so static initialisation order can't reset it.
   */
  moho::UnknownCommandHandler gUnknownCommandHandler = nullptr;

  /**
   * Aliases and Lua can re-enter the void dispatcher. A receipt observes only failures on this thread.
   */
  constinit thread_local std::uint64_t tDispatchFailures = 0;
} // namespace

void moho::CON_SetUnknownCommandHandler(
  const UnknownCommandHandler handler
)
{
  gUnknownCommandHandler = handler;
}

moho::UnknownCommandHandler moho::CON_GetUnknownCommandHandler()
{
  return gUnknownCommandHandler;
}

bool moho::CON_IsVariable(
  const char* const name
)
{
  CConCommand* const command = CON_FindCommand(name);
  return command != nullptr && dynamic_cast<CConFunc*>(command) == nullptr &&
    dynamic_cast<CConAlias*>(command) == nullptr;
}

void moho::CON_ExecuteStartupCommands(
  const std::string_view list,
  const std::function<bool(const char* name)>& wanted
)
{
  std::string line(list);
  std::ranges::replace(line, '=', ' ');
  for (const auto part : std::views::split(line, ';')) {
    const std::string command(part.begin(), part.end());
    const std::size_t first = command.find_first_not_of(" \t");
    if (first == std::string::npos) {
      continue;
    }
    const std::size_t last = command.find_first_of(" \t", first);
    if (wanted(command.substr(first, last - first).c_str())) {
      CON_Execute(command.c_str());
    }
  }
}

/**
 * Executes a semicolon-chain of console command text.
 */
void moho::ExecuteConsoleCommandText(
  const char* commandText
)
{
  if (commandText == nullptr || commandText[0] == '\0') {
    ++tDispatchFailures;
    return;
  }

  bool dispatched = false;
  fa::string pending(commandText);
  while (!pending.empty()) {
    fa::vector<fa::string> parsedTokens;
    fa::string remainder;
    CON_ParseCommand(pending.c_str(), parsedTokens, remainder);

    if (!parsedTokens.empty()) {
      dispatched = true;
      CConCommand* const command = CON_FindCommand(parsedTokens[0].c_str());
      if (command != nullptr) {
        // A failing command is logged and the chain carries on (runtime_error).
        try {
          command->Handle(parsedTokens);
          if (command->mSetNote != nullptr && parsedTokens.size() > 1) {
            CON_Printf("%s", command->mSetNote);
          }
        } catch (const fa::runtime_error& error) {
          ++tDispatchFailures;
          scfa::Warnf("Failed to run console command %s: %s", commandText, error.what());
        }
      } else {
        fa::string easterEgg("ipdlfz");
        DecStringChars(easterEgg);
        if (parsedTokens[0] == easterEgg) {
          fa::string go("Hp");
          fa::string tips("Ujqt");
          fa::string sens("Tfot");
          DecStringChars(go);
          DecStringChars(tips);
          DecStringChars(sens);
          CON_Printf("%s %s   %s %s", go.c_str(), tips.c_str(), go.c_str(), sens.c_str());
        } else if (
          gUnknownCommandHandler == nullptr || ::GetCurrentThreadId() != THREAD_GetMainThreadId() ||
          !gUnknownCommandHandler(parsedTokens)
        ) {
          ++tDispatchFailures;
          CON_Printf("No such console command \"%s\"", parsedTokens[0].c_str());
        }
      }
    }

    if (parsedTokens.empty() && remainder == pending) {
      break;
    }
    pending = remainder;
  }
  if (!dispatched) {
    ++tDispatchFailures;
  }
}

/**
 * Public console execution entry point used by Lua and UI helpers.
 */
void moho::CON_Execute(
  const char* commandText
)
{
  ExecuteConsoleCommandText(commandText);
}

void moho::CON_ExecuteLuaChunk(
  const char* const scriptText,
  LuaPlus::LuaState* const state
)
{
  if (scriptText == nullptr || scriptText[0] == '\0' || !SCR_LuaDoString(scriptText, state)) {
    ++tDispatchFailures;
  }
}

bool moho::CON_TryExecute(
  const char* commandText
)
{
  const auto before = tDispatchFailures;
  ExecuteConsoleCommandText(commandText);
  return before == tDispatchFailures;
}

/**
 * Formats a command string with varargs and forwards to `CON_Execute`.
 */
void moho::CON_Executef(
  const char* format,
  ...
)
{
  if (format == nullptr) {
    return;
  }

  va_list args;
  va_start(args, format);
  const fa::string rendered = scfa::STR_Va(format, args);
  va_end(args);
  CON_Execute(rendered.c_str());
}

/**
 * Pushes command text to history stack (front-insert, capped to 0x64 entries),
 * then executes the command.
 */
void moho::CON_ExecuteSave(
  const char* commandText
)
{
  if (commandText == nullptr || commandText[0] == '\0') {
    return;
  }

  gSavedConsoleCommands.push_back(fa::string(commandText));
  for (std::size_t index = gSavedConsoleCommands.size() - 1; index != 0u; --index) {
    gSavedConsoleCommands[index] = gSavedConsoleCommands[index - 1];
  }
  gSavedConsoleCommands[0] = fa::string(commandText);
  while (gSavedConsoleCommands.size() > kSavedConsoleCommandLimit) {
    gSavedConsoleCommands.pop_back();
  }

  CON_Execute(commandText);
}

/**
 * Executes the most-recent saved command when command history is non-empty.
 */
void moho::CON_ExecuteLastCommand()
{
  if (gSavedConsoleCommands.empty()) {
    return;
  }

  CON_Execute(gSavedConsoleCommands.front().c_str());
}

/**
 * Emits joined command arguments (`arg1..argN`) through console output.
 */
void moho::CON_Echo(
  const fa::vector<fa::string>& args
)
{
  if (args.size() < 2u) {
    return;
  }

  std::string text(ConCommandArg(args, 1)->view());
  for (std::size_t index = 2; index < args.size(); ++index) {
    const fa::string* const token = ConCommandArg(args, index);
    if (token == nullptr) {
      continue;
    }
    text.push_back(' ');
    text.append(token->view());
  }

  CON_Printf("%s", text.c_str());
}

/**
 * Emits one formatted line per registered command.
 */
void moho::CON_ListCommands(
  const fa::vector<fa::string>& args
)
{
  (void)args;

  fa::vector<fa::string> lines;
  {
    auto& registry = GetConsoleCommandRegistry();
    std::scoped_lock lock{registry.lock};
    for (auto it = registry.commandsByName.begin(); it != registry.commandsByName.end(); AdvanceCommandIterator(it)) {
      const auto& [name, command] = *it;
      (void)name;
      if (command == nullptr) {
        continue;
      }
      lines.push_back(
        scfa::STR_Printf(
          "  %-25s %s", command->mName ? command->mName : "", command->mDescription ? command->mDescription : ""
        )
      );
    }
  }

  for (const fa::string& line : lines) {
    CON_Printf("%s", line.c_str());
  }
}

/**
 * Prints the current engine-version string to console output.
 */
void moho::CON_GetVersion(
  const fa::vector<fa::string>& args
)
{
  (void)args;
  const fa::string engineVersion = moho::GetEngineVersion();
  CON_Printf("%s", engineVersion.c_str());
}

/**
 * Iterates all registered Lua init-form sets and dumps their binder docs.
 */
void moho::CON_LUADOC(
  const fa::vector<fa::string>& args
)
{
  (void)args;

  for (CScrLuaInitFormSet* initSet = CScrLuaInitFormSet::sSets; initSet != nullptr; initSet = initSet->mNextSet) {
    initSet->DumpDocs();
  }
}

/**
 * Joins command tokens from index 1 with spaces and emits one info-severity
 * log line.
 */
void moho::CON_Log(
  const fa::vector<fa::string>& args
)
{
  const fa::string message = JoinConCommandTokens(args, 1u);
  scfa::Logf("%s", message.c_str());
}

/**
 * Joins command tokens from index 1 with spaces and emits one warn-severity
 * log line.
 */
void moho::CON_Debug_Warn(
  const fa::vector<fa::string>& args
)
{
  const fa::string message = JoinConCommandTokens(args, 1u);
  scfa::Warnf("%s", message.c_str());
}

/**
 * Joins command tokens from index 1 with spaces and terminates through
 * `scfa::Die("%s", ...)`.
 */
void moho::CON_Debug_Error(
  const fa::vector<fa::string>& args
)
{
  const fa::string message = JoinConCommandTokens(args, 1u);
  scfa::Die("%s", message.c_str());
}

/**
 * Debug no-op callback slot.
 */
void moho::CON_Debug_Assert(
  const fa::vector<fa::string>& args
)
{
  (void)args;
}

/**
 * Intentionally crashes by writing zero to absolute address 0.
 */
void moho::CON_Debug_Crash(
  const fa::vector<fa::string>& args
)
{
  (void)args;
  *reinterpret_cast<volatile std::uint32_t*>(0) = 0u;
}

/**
 * Throws an exception with fixed debug text.
 */
void moho::CON_Debug_Throw(
  const fa::vector<fa::string>& args
)
{
  (void)args;
  throw std::runtime_error("Hope you really wanted to do that...");
}

/**
 * Emits one no-support line when called with a filespec argument; otherwise
 * prints command usage.
 */
void moho::CON_p4_Edit(
  const fa::vector<fa::string>& args
)
{
  const fa::string* const commandToken = ConCommandArg(args, 0u);
  SCFA_ASSERT(commandToken != nullptr);

  if (commandToken != nullptr && args.size() >= 2u) {
    CON_Printf("No P4 support in this build.");
    return;
  }

  CON_Printf("usage: %s <filemask>", commandToken->c_str());
}

/**
 * Emits one no-support line when called with a filespec argument; otherwise
 * prints command usage.
 */
void moho::CON_p4_IsOpenedForEdit(
  const fa::vector<fa::string>& args
)
{
  const fa::string* const commandToken = ConCommandArg(args, 0u);
  SCFA_ASSERT(commandToken != nullptr);

  if (commandToken != nullptr && args.size() >= 2u) {
    CON_Printf("No P4 support in this build.");
    return;
  }

  CON_Printf("usage: %s <filemask> [name]", commandToken->c_str());
}

namespace
{

} // namespace

/**
 * Legacy startup callback lane for anti-aliasing command wiring: when exactly two command tokens are present, forwards
 * token `0` to `d3d_AntiAliasingSamples`.
 */
void moho::CON_d3d_AntiAliasingSamplesSeedFromFirstToken(
  const fa::vector<fa::string>& args
)
{
  if (args.size() != 2u) {
    return;
  }

  const fa::string* const sampleToken = ConCommandArg(args, 0u);
  if (sampleToken == nullptr) {
    return;
  }

  CON_Executef("d3d_AntiAliasingSamples %s", sampleToken->c_str());
}

namespace
{
} // namespace

namespace
{
  int RunConTextMatchesLuaCallback(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kConTextMatchesHelpText);

    LuaPlus::LuaStackObject prefixStack(state, 1);
    const char* const prefix = lua_tostring(rawState, 1);
    if (prefix == nullptr) {
      prefixStack.TypeError("string");
    }

    fa::vector<fa::string> matches = CON_GetFindTextMatches(prefix);

    LuaPlus::LuaObject resultTable(state);
    resultTable.AssignNewTable(state, 0, static_cast<int>(matches.size()));
    int luaIndex = 1;
    for (const fa::string& match : matches) {
      resultTable.SetString(luaIndex, match.c_str());
      ++luaIndex;
    }

    resultTable.PushStack(state);
    return 1;
  }

  template <void (*TExecutor)(const char*)>
  int RunConExecuteLuaCallback(
    LuaPlus::LuaState* const state,
    const char* const helpText
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount != 1) {
      LuaPlus::LuaState::Error(
        state, "%s\n  requires %d args, but got %d", helpText != nullptr ? helpText : "", 1, argumentCount
      );
    }

    const char* const commandText = luaL_checkstring(rawState, 1);
    TExecutor(commandText);
    return 0;
  }
} // namespace

/**
 * Returns a Lua table of console-command text matches for one input prefix.
 */
int moho::cfunc_ConTextMatchesL(
  LuaPlus::LuaState* const state
)
{
  return RunConTextMatchesLuaCallback(state);
}

/**
 * Lua callback thunk from `lua_State*` context to `LuaPlus::LuaState*`.
 */
int moho::cfunc_ConTextMatches(
  lua_State* const luaContext
)
{
  return cfunc_ConTextMatchesL(ResolveBindingState(luaContext));
}

/**
 * Creates/returns Lua binder for global `ConTextMatches`.
 */
moho::CScrLuaInitForm* moho::func_ConTextMatches_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "ConTextMatches",
    &moho::cfunc_ConTextMatches,
    nullptr,
    "<global>",
    kConTextMatchesHelpText
  );
  return &binder;
}

/**
 * Validates one string argument and executes it as a console command.
 */
int moho::cfunc_ConExecuteL(
  LuaPlus::LuaState* const state
)
{
  return RunConExecuteLuaCallback<&moho::CON_Execute>(state, kConExecuteHelpText);
}

/**
 * Lua callback thunk from `lua_State*` context to `LuaPlus::LuaState*`.
 */
int moho::cfunc_ConExecute(
  lua_State* const luaContext
)
{
  return cfunc_ConExecuteL(ResolveBindingState(luaContext));
}

/**
 * Validates one string argument and executes it through save+execute path.
 */
int moho::cfunc_ConExecuteSaveL(
  LuaPlus::LuaState* const state
)
{
  return RunConExecuteLuaCallback<&moho::CON_ExecuteSave>(state, kConExecuteSaveHelpText);
}

/**
 * Lua callback thunk from `lua_State*` context to `LuaPlus::LuaState*`.
 */
int moho::cfunc_ConExecuteSave(
  lua_State* const luaContext
)
{
  return cfunc_ConExecuteSaveL(ResolveBindingState(luaContext));
}

/**
 * Creates/returns Lua binder for global `ConExecute`.
 */
moho::CScrLuaInitForm* moho::func_ConExecute_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "ConExecute", &moho::cfunc_ConExecute, nullptr, "<global>", kConExecuteHelpText
  );
  return &binder;
}

/**
 * Creates/returns Lua binder for global `ConExecuteSave`.
 */
moho::CScrLuaInitForm* moho::func_ConExecuteSave_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "ConExecuteSave",
    &moho::cfunc_ConExecuteSave,
    nullptr,
    "<global>",
    kConExecuteSaveHelpText
  );
  return &binder;
}

moho::CScrLuaInitForm* moho::register_ConExecute_LuaFuncDef()
{
  return func_ConExecute_LuaFuncDef();
}

moho::CScrLuaInitForm* moho::register_ConExecuteSave_LuaFuncDef()
{
  return func_ConExecuteSave_LuaFuncDef();
}

/**
 * Dispatches bool convar command parsing and mutation.
 */
template <>
void moho::TConVar<bool>::Handle(
  const fa::vector<fa::string>& args
)
{
  HandleBoolConVarCommand(args, mName, mValue);
}

/**
 * Handles int convar command; prints current value when no RHS command args are provided.
 */
template <>
void moho::TConVar<int>::Handle(
  const fa::vector<fa::string>& args
)
{
  int* const value = mValue;
  if (value == nullptr) {
    return;
  }

  if (args.size() >= 2) {
    HandleIntConVarCommand(args, value);
  } else {
    CON_Printf("int %s == %d", mName ? mName : "", *value);
  }
}

/**
 * Handles uint8 convar command; prints current value when no RHS command args are provided.
 */
template <>
void moho::TConVar<std::uint8_t>::Handle(
  const fa::vector<fa::string>& args
)
{
  std::uint8_t* const value = mValue;
  if (value == nullptr) {
    return;
  }

  if (args.size() >= 2) {
    HandleUInt8ConVarCommand(args, value);
  } else {
    CON_Printf("uint8 %s == %d", mName ? mName : "", static_cast<int>(*value));
  }
}

/**
 * Handles float convar command; prints current value when no RHS command args are provided.
 */
template <>
void moho::TConVar<float>::Handle(
  const fa::vector<fa::string>& args
)
{
  float* const value = mValue;
  if (value == nullptr) {
    return;
  }

  if (args.size() >= 2) {
    HandleFloatConVarCommand(args, value);
  } else {
    CON_Printf("float %s == %.4f", mName ? mName : "", *value);
  }
}

/**
 * Handles uint32 convar command; prints current value when no RHS command args are provided.
 */
template <>
void moho::TConVar<std::uint32_t>::Handle(
  const fa::vector<fa::string>& args
)
{
  std::uint32_t* const value = mValue;
  if (value == nullptr) {
    return;
  }

  if (args.size() >= 2) {
    HandleUInt32ConVarCommand(args, value);
  } else {
    CON_Printf("uint32 %s == %u (%x)", mName ? mName : "", *value, *value);
  }
}

/**
 * Handles string convar command assignment and value display.
 */
template <>
void moho::TConVar<fa::string>::Handle(
  const fa::vector<fa::string>& args
)
{
  HandleStringConVarCommand(args, mName, mValue);
}

namespace
{
  constexpr const char* kConsoleStartupTestVarDescription = "Test variable - not used.";
  constexpr const char* kConsoleStartupSndExtraDoWorkCallsDescription = "Enable mid-frame DoWork calls.";
  constexpr const char* kConsoleStartupConEchoDescription = "Echo out input to function.";
  constexpr const char* kConsoleStartupConListCommandsDescription = "List all console commands and variables.";
  constexpr const char* kConsoleStartupConLuaDocDescription = "Dump out documentation for Lua functions";
  constexpr const char* kConsoleStartupConGetVersionDescription = "Get game version";
  constexpr const char* kConsoleStartupConExecuteLastCommandDescription = "Repeat the last command.";
  constexpr const char* kConsoleStartupConPrintStatsDescription = "Test the stat system";
  constexpr const char* kConsoleStartupConClearStatsDescription = "Clear stats starting with given parent";
  constexpr const char* kConsoleStartupConBeginLoggingStatsDescription = "Begin logging stats";
  constexpr const char* kConsoleStartupConEndLoggingStatsDescription = "End logging stats";
  constexpr const char* kConsoleStartupConLogDescription = "Log a string (for debugging purposes)";
  constexpr const char* kConsoleStartupConDebugWarnDescription = "Log a warning string (for debugging purposes)";
  constexpr const char* kConsoleStartupConDebugErrorDescription = "Log an error string (for debugging purposes)";
  constexpr const char* kConsoleStartupConDebugAssertDescription = "Fail an assertion (for debugging purposes)";
  constexpr const char* kConsoleStartupConDebugCrashDescription = "Cause a crash (for debugging purposes)";
  constexpr const char* kConsoleStartupConDebugThrowDescription = "Throw a std::exception.";
  constexpr const char* kConsoleStartupConP4EditDescription = "Check out file(s) from perfoce";
  constexpr const char* kConsoleStartupConP4IsOpenedForEditDescription = "Is the specified file opened for edit?";
  constexpr const char* kConsoleStartupReconDebugDescription = "Show debug recon info for specified army index";
  constexpr const char* kConsoleStartupRuleParanoidDescription =
    "Paranoid mode for RULE system, print all error messages.";
  constexpr const char* kConsoleStartupRuleBlueprintReloadDelayDescription =
    "seconds to delay before reloading a blueprint once we notice that it has changed.";

  CConFunc gCConFunc_CON_Echo("CON_Echo", kConsoleStartupConEchoDescription, &moho::CON_Echo);

  CConFunc
    gCConFunc_CON_ListCommands("CON_ListCommands", kConsoleStartupConListCommandsDescription, &moho::CON_ListCommands);

  CConFunc gCConFunc_PrintStats("PrintStats", kConsoleStartupConPrintStatsDescription, &moho::CON_PrintStats);

  CConFunc gCConFunc_ClearStats("ClearStats", kConsoleStartupConClearStatsDescription, &moho::CON_ClearStats);

  CConFunc gCConFunc_BeginLoggingStats(
    "BeginLoggingStats",
    kConsoleStartupConBeginLoggingStatsDescription,
    &moho::CON_BeginLoggingStats
  );

  CConFunc gCConFunc_EndLoggingStats(
    "EndLoggingStats",
    kConsoleStartupConEndLoggingStatsDescription,
    &moho::CON_EndLoggingStats
  );

  CConFunc gCConFunc_LUADOC("LUADOC", kConsoleStartupConLuaDocDescription, &moho::CON_LUADOC);

  CConFunc gCConFunc_GetVersion("GetVersion", kConsoleStartupConGetVersionDescription, &moho::CON_GetVersion);

  CConFunc gCConFunc_CON_ExecuteLastCommand(
    "CON_ExecuteLastCommand",
    kConsoleStartupConExecuteLastCommandDescription,
    [](const fa::vector<fa::string>&) {
      moho::CON_ExecuteLastCommand();
    }
  );

  CConFunc gCConFunc_Log("Log", kConsoleStartupConLogDescription, &CON_Log);

  CConFunc gCConFunc_Debug_Warn("Debug_Warn", kConsoleStartupConDebugWarnDescription, &CON_Debug_Warn);

  CConFunc gCConFunc_Debug_Error("Debug_Error", kConsoleStartupConDebugErrorDescription, &CON_Debug_Error);

  CConFunc gCConFunc_Debug_Assert("Debug_Assert", kConsoleStartupConDebugAssertDescription, &CON_Debug_Assert);

  CConFunc gCConFunc_Debug_Crash("Debug_Crash", kConsoleStartupConDebugCrashDescription, &CON_Debug_Crash);

  CConFunc gCConFunc_Debug_Throw("Debug_Throw", kConsoleStartupConDebugThrowDescription, &CON_Debug_Throw);

  CConFunc gCConFunc_p4_Edit("p4_Edit", kConsoleStartupConP4EditDescription, &moho::CON_p4_Edit);

  CConFunc gCConFunc_p4_IsOpenedForEdit(
    "p4_IsOpenedForEdit",
    kConsoleStartupConP4IsOpenedForEditDescription,
    &moho::CON_p4_IsOpenedForEdit
  );

  TConVar<bool> gTConVar_con_TestVarBool("con_TestVarBool", kConsoleStartupTestVarDescription, &moho::con_TestVarBool);

  TConVar<int> gTConVar_con_TestVar("con_TestVar", kConsoleStartupTestVarDescription, &moho::con_TestVar);

  TConVar<float>
    gTConVar_con_TestVarFloat("con_TestVarFloat", kConsoleStartupTestVarDescription, &moho::con_TestVarFloat);

  TConVar<fa::string>
    gTConVar_con_TestVarStr("con_TestVarStr", kConsoleStartupTestVarDescription, &moho::con_TestVarStr);

  TConVar<int> gTConVar_recon_debug("recon_debug", kConsoleStartupReconDebugDescription, &moho::recon_debug);

  TConVar<int> gTConVar_rule_Paranoid("rule_Paranoid", kConsoleStartupRuleParanoidDescription, &moho::rule_Paranoid);

  TConVar<float> gTConVar_rule_BlueprintReloadDelay(
    "rule_BlueprintReloadDelay",
    kConsoleStartupRuleBlueprintReloadDelayDescription,
    &moho::rule_BlueprintReloadDelay
  );

  TConVar<bool> gTConVar_snd_ExtraDoWorkCalls(
    "snd_ExtraDoWorkCalls",
    kConsoleStartupSndExtraDoWorkCallsDescription,
    &moho::snd_ExtraDoWorkCalls
  );

  TConVar<std::uint8_t>
    gTConVar_con_TestVarUByte("con_TestVarUByte", kConsoleStartupTestVarDescription, &moho::con_TestVarUByte);
} // namespace

namespace
{
  /**
   * Drives this file's Lua binder registrations.
   *
   * Nothing in this tree reproduces that array, so a thunk that no source line
   * names is simply never run - the binder is never constructed, the form never
   * joins its init-form set, and the global it publishes is missing at runtime
   * with no diagnostic beyond FAF's own "access to nonexistent global
   * variable".
   *
   * This object is that call, and it is also the source-level invocation
   * that keeps the thunks out of the linker's dead-strip.
   */
  struct CConCommandLuaBinderBootstrap
  {
    CConCommandLuaBinderBootstrap()
    {
      (void)::moho::register_ConExecute_LuaFuncDef();
      (void)::moho::register_ConExecuteSave_LuaFuncDef();
    }
  };

  const CConCommandLuaBinderBootstrap gCConCommandLuaBinderBootstrap{};
} // namespace

namespace
{
  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct CConCommandLuaFuncDefBootstrap
  {
    CConCommandLuaFuncDefBootstrap()
    {
      (void)::moho::func_ConTextMatches_LuaFuncDef();
    }
  };

  const CConCommandLuaFuncDefBootstrap gCConCommandLuaFuncDefBootstrap{};
} // namespace

namespace
{
  constexpr const char* kConsoleStartupAiInitialEnergyCurrencyDescription = "Initial currency of energy economy.";
  constexpr const char* kConsoleStartupAiInitialEnergyCurrencyMaxDescription = "Initial currency of energy economy.";
} // namespace

namespace moho
{
  TConVar<float> gTConVar_ai_InitialEnergyCurrency(
    "ai_InitialEnergyCurrency",
    kConsoleStartupAiInitialEnergyCurrencyDescription,
    &moho::ai_InitialEnergyCurrency
  );

  TConVar<float> gTConVar_ai_InitialEnergyCurrencyMax(
    "ai_InitialEnergyCurrencyMax",
    kConsoleStartupAiInitialEnergyCurrencyMaxDescription,
    &moho::ai_InitialEnergyCurrencyMax
  );

} // namespace moho

namespace
{
  constexpr const char* kConsoleStartupNetLagDescription = "Lag, in milliseconds.";
} // namespace

// The other net_* convars are registered once, in net/NetConVars.cpp.
namespace moho
{
  TConVar<float> gTConVar_net_Lag("net_Lag", kConsoleStartupNetLagDescription, &moho::net_Lag);

} // namespace moho

namespace
{
  constexpr const char* kConsoleStartupSimDebugCheatsDescription = "Log a backtrace when we detect a cheat.";
  constexpr const char* kConsoleStartupSimDebugDelayDescription =
    "Milliseconds to delay each sim tick to simulate a slow sim.";
  constexpr const char* kConsoleStartupSimInterlockedDescription =
    "If true, force the sim and UI threads to run interlocked.";
  constexpr const char* kConsoleStartupSimIssueThreadDebugLevelDescription =
    "How much debug spam to spew from the issue thread.";
  constexpr const char* kConsoleStartupSimKeepAllLogFilesDescription =
    "If true, keep all long files instead of just the ones for beats that appear out-of-sync.";
  constexpr const char* kConsoleStartupSimLogSizeDescription = "How many ticks to log before flushing files.";
  constexpr const char* kConsoleStartupSimReportCheatsDescription = "Report cheating when cheats are enabled.";
  constexpr const char* kConsoleStartupSimShowDamageDescription = "Show debug damage info";
} // namespace

// New console-tunable storage with no other subsystem owner.
bool moho::sim_DebugCheats = false;
int moho::sim_DebugDelay = 0;
bool moho::sim_Interlocked = true;
int moho::sim_LogSize = 10;
bool moho::sim_ReportCheats = false;

namespace moho
{
  extern bool sim_KeepAllLogFiles;
  extern bool sim_ShowDamage;

  TConVar<bool>
    gTConVar_sim_DebugCheats("sim_DebugCheats", kConsoleStartupSimDebugCheatsDescription, &moho::sim_DebugCheats);

  TConVar<int>
    gTConVar_sim_DebugDelay("sim_DebugDelay", kConsoleStartupSimDebugDelayDescription, &moho::sim_DebugDelay);

  TConVar<bool>
    gTConVar_sim_Interlocked("sim_Interlocked", kConsoleStartupSimInterlockedDescription, &moho::sim_Interlocked);

  TConVar<int> gTConVar_sim_IssueThreadDebugLevel(
    "sim_IssueThreadDebugLevel",
    kConsoleStartupSimIssueThreadDebugLevelDescription,
    &moho::sim_IssueThreadDebugLevel
  );

  TConVar<bool> gTConVar_sim_KeepAllLogFiles(
    "sim_KeepAllLogFiles",
    kConsoleStartupSimKeepAllLogFilesDescription,
    &moho::sim_KeepAllLogFiles
  );

  TConVar<int> gTConVar_sim_LogSize("sim_LogSize", kConsoleStartupSimLogSizeDescription, &moho::sim_LogSize);

  TConVar<bool>
    gTConVar_sim_ReportCheats("sim_ReportCheats", kConsoleStartupSimReportCheatsDescription, &moho::sim_ReportCheats);

  TConVar<bool>
    gTConVar_sim_ShowDamage("sim_ShowDamage", kConsoleStartupSimShowDamageDescription, &moho::sim_ShowDamage);

} // namespace moho

namespace
{
  constexpr const char* kConsoleStartupCamEntityBoxExpandDescription =
    "How much to expand the entity box when targetting entity";
  constexpr const char* kConsoleStartupCamFarFOVDescription =
    "FOV to use for perspective camera at farthest zoom, in degrees";
  constexpr const char* kConsoleStartupCamFarPitchDescription = "Pitch of camera at farthest zoom, in degrees";
  constexpr const char* kConsoleStartupCamMinSpinPitchDescription = "The min pitch resulting from a spin";
  constexpr const char* kConsoleStartupCamNearFOVDescription =
    "FOV to use for perspective camera at nearest zoom, in degrees";
  constexpr const char* kConsoleStartupCamNearPitchDescription = "Pitch of camera at nearest zoom, in degrees";
  constexpr const char* kConsoleStartupCamNearZoomDescription = "Closest mouse can zoom in to terrain";
  constexpr const char* kConsoleStartupCamPanSpeedDescription = "How fast the camera pans.";
  constexpr const char* kConsoleStartupCamShakeMultDescription = "How much camera shake to allow.";
  constexpr const char* kConsoleStartupCamSpinSpeedDescription =
    "How fast mouse spins camera, in degrees across screen size";
  constexpr const char* kConsoleStartupCamTrackProjectileTimeoutDescription = "Delay after tracking a projectile.";
  constexpr const char* kConsoleStartupCamZoomAmountDescription = "How far to zoom in response to the mouse wheel.";
  constexpr const char* kConsoleStartupCamZoomSpeedLargeDescription =
    "How fast the camera actually moves in response to a large zoom.";
  constexpr const char* kConsoleStartupCamZoomSpeedSmallDescription =
    "How fast the camera actually moves in response to a small zoom.";
} // namespace

// New console-tunable storage with no other subsystem owner.
float moho::cam_TrackProjectileTimeout = 6.0f;

namespace moho
{
  extern float cam_EntityBoxExpand;
  extern float cam_FarFOV;
  extern float cam_FarPitch;
  extern float cam_MinSpinPitch;
  extern float cam_NearFOV;
  extern float cam_NearPitch;
  extern float cam_NearZoom;
  extern float cam_PanSpeed;
  extern float cam_ShakeMult;
  extern float cam_SpinSpeed;
  extern float cam_ZoomAmount;
  extern float cam_ZoomSpeedLarge;
  extern float cam_ZoomSpeedSmall;

  TConVar<float> gTConVar_cam_EntityBoxExpand(
    "cam_EntityBoxExpand",
    kConsoleStartupCamEntityBoxExpandDescription,
    &moho::cam_EntityBoxExpand
  );

  TConVar<float> gTConVar_cam_FarFOV("cam_FarFOV", kConsoleStartupCamFarFOVDescription, &moho::cam_FarFOV);

  TConVar<float> gTConVar_cam_FarPitch("cam_FarPitch", kConsoleStartupCamFarPitchDescription, &moho::cam_FarPitch);

  TConVar<float>
    gTConVar_cam_MinSpinPitch("cam_MinSpinPitch", kConsoleStartupCamMinSpinPitchDescription, &moho::cam_MinSpinPitch);

  TConVar<float> gTConVar_cam_NearFOV("cam_NearFOV", kConsoleStartupCamNearFOVDescription, &moho::cam_NearFOV);

  TConVar<float> gTConVar_cam_NearPitch("cam_NearPitch", kConsoleStartupCamNearPitchDescription, &moho::cam_NearPitch);

  TConVar<float> gTConVar_cam_NearZoom("cam_NearZoom", kConsoleStartupCamNearZoomDescription, &moho::cam_NearZoom);

  TConVar<float> gTConVar_cam_PanSpeed("cam_PanSpeed", kConsoleStartupCamPanSpeedDescription, &moho::cam_PanSpeed);

  TConVar<float> gTConVar_cam_ShakeMult("cam_ShakeMult", kConsoleStartupCamShakeMultDescription, &moho::cam_ShakeMult);

  TConVar<float> gTConVar_cam_SpinSpeed("cam_SpinSpeed", kConsoleStartupCamSpinSpeedDescription, &moho::cam_SpinSpeed);

  TConVar<float> gTConVar_cam_TrackProjectileTimeout(
    "cam_TrackProjectileTimeout",
    kConsoleStartupCamTrackProjectileTimeoutDescription,
    &moho::cam_TrackProjectileTimeout
  );

  TConVar<float>
    gTConVar_cam_ZoomAmount("cam_ZoomAmount", kConsoleStartupCamZoomAmountDescription, &moho::cam_ZoomAmount);

  TConVar<float> gTConVar_cam_ZoomSpeedLarge(
    "cam_ZoomSpeedLarge",
    kConsoleStartupCamZoomSpeedLargeDescription,
    &moho::cam_ZoomSpeedLarge
  );

  TConVar<float> gTConVar_cam_ZoomSpeedSmall(
    "cam_ZoomSpeedSmall",
    kConsoleStartupCamZoomSpeedSmallDescription,
    &moho::cam_ZoomSpeedSmall
  );

} // namespace moho

namespace
{
  constexpr const char* kConsoleStartupDbgMetronomeDescription = "Tick a metronome every tick.";
  constexpr const char* kConsoleStartupDbgMonitorAddressSpaceDescription = "If true, monitor address space usage.";
  constexpr const char* kConsoleStartupDebugMovieDescription = "debug movie output";
  constexpr const char* kConsoleStartupDumpRateDescription = "Frame rate to use for movie dumps";
  constexpr const char* kConsoleStartupEdEnableHookDescription = "";
  constexpr const char* kConsoleStartupEfxWaveCutoffDescription = "Shoreline LOD cutoff";
  constexpr const char* kConsoleStartupFogDistanceFogDescription = "Distance fog enabled?";
  constexpr const char* kConsoleStartupFogOffsetMultiplierDescription =
    "amount to fudge offset by to make fog go away as we zoom out";
  constexpr const char* kConsoleStartupScFrameTimeClampDescription = "Minimum time between frames, in milliseconds";
  constexpr const char* kConsoleStartupScSkipIntroDescription = "Skip intro movies";
  constexpr const char* kConsoleStartupSndCheckDistanceDescription = "Do distance checks for sound culling.";
  constexpr const char* kConsoleStartupSndCheckLOSDescription = "Do LOS checks for sound culling.";
  constexpr const char* kConsoleStartupSndSpewSoundDescription = "Spew debug sound info";
  constexpr const char* kConsoleStartupWldRunWithTheWindDescription = "If true, run beats as fast as we can.";
  constexpr const char* kConsoleStartupWldSkewRateAdjustBaseDescription =
    "How much to adjust the sim rate based on one beat of skew.";
  constexpr const char* kConsoleStartupWldSkewRateAdjustMaxDescription =
    "Max amount to adjust the sim rate due to skew.";
} // namespace

// New console-tunable storage with no other subsystem owner.
bool moho::dbg_MonitorAddressSpace = false;
float moho::dump_Rate = 30.0f;
float moho::efx_WaveCutoff = 400.0f;
float moho::sc_FrameTimeClamp = 4.0f;
bool moho::sc_SkipIntro = false;

namespace moho
{
  extern bool dbg_Metronome;
  extern bool debug_movie;
  extern bool ed_EnableHook;
  extern bool fog_DistanceFog;
  extern float fog_OffsetMultiplier;
  extern bool snd_CheckDistance;
  extern bool snd_CheckLOS;
  extern bool snd_SpewSound;
  extern bool wld_RunWithTheWind;
  extern float wld_SkewRateAdjustBase;
  extern float wld_SkewRateAdjustMax;

  TConVar<bool> gTConVar_dbg_Metronome("dbg_Metronome", kConsoleStartupDbgMetronomeDescription, &moho::dbg_Metronome);

  TConVar<bool> gTConVar_dbg_MonitorAddressSpace(
    "dbg_MonitorAddressSpace",
    kConsoleStartupDbgMonitorAddressSpaceDescription,
    &moho::dbg_MonitorAddressSpace
  );

  TConVar<bool> gTConVar_debug_movie("debug_movie", kConsoleStartupDebugMovieDescription, &moho::debug_movie);

  TConVar<float> gTConVar_dump_Rate("dump_Rate", kConsoleStartupDumpRateDescription, &moho::dump_Rate);

  TConVar<bool> gTConVar_ed_EnableHook("ed_EnableHook", kConsoleStartupEdEnableHookDescription, &moho::ed_EnableHook);

  TConVar<float>
    gTConVar_efx_WaveCutoff("efx_WaveCutoff", kConsoleStartupEfxWaveCutoffDescription, &moho::efx_WaveCutoff);

  TConVar<bool>
    gTConVar_fog_DistanceFog("fog_DistanceFog", kConsoleStartupFogDistanceFogDescription, &moho::fog_DistanceFog);

  TConVar<float> gTConVar_fog_OffsetMultiplier(
    "fog_OffsetMultiplier",
    kConsoleStartupFogOffsetMultiplierDescription,
    &moho::fog_OffsetMultiplier
  );

  TConVar<float> gTConVar_sc_FrameTimeClamp(
    "sc_FrameTimeClamp",
    kConsoleStartupScFrameTimeClampDescription,
    &moho::sc_FrameTimeClamp
  );

  TConVar<bool> gTConVar_sc_SkipIntro("sc_SkipIntro", kConsoleStartupScSkipIntroDescription, &moho::sc_SkipIntro);

  TConVar<bool> gTConVar_snd_CheckDistance(
    "snd_CheckDistance",
    kConsoleStartupSndCheckDistanceDescription,
    &moho::snd_CheckDistance
  );

  TConVar<bool> gTConVar_snd_CheckLOS("snd_CheckLOS", kConsoleStartupSndCheckLOSDescription, &moho::snd_CheckLOS);

  TConVar<bool> gTConVar_snd_SpewSound("snd_SpewSound", kConsoleStartupSndSpewSoundDescription, &moho::snd_SpewSound);

  TConVar<bool> gTConVar_wld_RunWithTheWind(
    "wld_RunWithTheWind",
    kConsoleStartupWldRunWithTheWindDescription,
    &moho::wld_RunWithTheWind
  );

  TConVar<float> gTConVar_wld_SkewRateAdjustBase(
    "wld_SkewRateAdjustBase",
    kConsoleStartupWldSkewRateAdjustBaseDescription,
    &moho::wld_SkewRateAdjustBase
  );

  TConVar<float> gTConVar_wld_SkewRateAdjustMax(
    "wld_SkewRateAdjustMax",
    kConsoleStartupWldSkewRateAdjustMaxDescription,
    &moho::wld_SkewRateAdjustMax
  );

} // namespace moho

namespace
{
  constexpr const char* kConsoleStartupUIShowControlUnderMouseDescription =
    "Highlights the control currently under the mouse";
  constexpr const char* kConsoleStartupUiBuildPlaceTarmacAlphaDescription =
    "Tarmac alpha for buildings that are about to be placed";
  constexpr const char* kConsoleStartupUiCommandClickScaleDescription =
    "Scale applied to the click distance size of command waypoints";
  constexpr const char* kConsoleStartupUiFuelbarHeightDescription =
    "size of the fuel bar as a fraction of the bar height";
} // namespace

// New console-tunable storage with no other subsystem owner.
float moho::ui_BuildPlaceTarmacAlpha = 0.5f;
float moho::ui_CommandClickScale = 1.0f;
float moho::ui_fuelbarHeight = 0.25f;

namespace moho
{
  extern bool UI_ShowControlUnderMouse;

  TConVar<bool> gTConVar_UI_ShowControlUnderMouse(
    "UI_ShowControlUnderMouse",
    kConsoleStartupUIShowControlUnderMouseDescription,
    &moho::UI_ShowControlUnderMouse
  );

  TConVar<float> gTConVar_ui_BuildPlaceTarmacAlpha(
    "ui_BuildPlaceTarmacAlpha",
    kConsoleStartupUiBuildPlaceTarmacAlphaDescription,
    &moho::ui_BuildPlaceTarmacAlpha
  );

  TConVar<float> gTConVar_ui_CommandClickScale(
    "ui_CommandClickScale",
    kConsoleStartupUiCommandClickScaleDescription,
    &moho::ui_CommandClickScale
  );

  TConVar<float>
    gTConVar_ui_fuelbarHeight("ui_fuelbarHeight", kConsoleStartupUiFuelbarHeightDescription, &moho::ui_fuelbarHeight);

} // namespace moho

namespace
{
  constexpr const char* kConsoleStartupRenBandwidthDisplayKernelDescription = "Width of bandwidth filter (in seconds).";
  constexpr const char* kConsoleStartupRenBandwidthDisplaySecondsDescription =
    "Number of seconds of bandwidth data to display.";
  constexpr const char* kConsoleStartupRenBloomDescription = "Render Blooms?";
  constexpr const char* kConsoleStartupRenBloomBlurCountDescription = "Bloom Blur Count";
  constexpr const char* kConsoleStartupRenBorderSizeDescription = "Size of edge border";
  constexpr const char* kConsoleStartupRenClipDecalLevelDescription =
    "Level at which we clip decals for super quick reject";
  constexpr const char* kConsoleStartupRenClipDecalsDescription = "Clip Decals vertex count";
  constexpr const char* kConsoleStartupRenClutterDescription = "Render clutter";
  constexpr const char* kConsoleStartupRenDecalAlbedoLodCutoffDescription =
    "Fudge factor for decal cutoff on zoom out for albedos";
  constexpr const char* kConsoleStartupRenDecalFadeFractionDescription =
    "fraction (0..1) of their range that decals start to fade";
  constexpr const char* kConsoleStartupRenDecalFidelityDescription = "";
  constexpr const char* kConsoleStartupRenDecalFlatTolDescription = "flatness tolerance";
  constexpr const char* kConsoleStartupRenDecalNormalLodCutoffDescription =
    "Fudge factor for decal cutoff on zoom out for normals";
  constexpr const char* kConsoleStartupRenDecalOverDrawDescription = "Render overdraw display for decals";
  constexpr const char* kConsoleStartupRenDecalsDescription = "Render Terrain Decals.";
  constexpr const char* kConsoleStartupRenErrorCacheDescription = "use error threshold cache?";
  constexpr const char* kConsoleStartupRenFogIntensityDescription = "intensity of gray fog";
  constexpr const char* kConsoleStartupRenFogOfWarDescription = "Draw terrain with fog-of-war.";
  constexpr const char* kConsoleStartupRenForceUpdateMinimapTerrainDescription =
    "Update the terrain tesselation/decals if it's a minimap";
  constexpr const char* kConsoleStartupRenFrameTimeSecondsDescription = "Number of seconds to display.";
  constexpr const char* kConsoleStartupRenFxDescription = "Render FX?";
  constexpr const char* kConsoleStartupRenGenerateMeshDescription = "Generate a new mesh or use the old one?";
  constexpr const char* kConsoleStartupRenHideSecondaryDescription = "Hide secondary views";
  constexpr const char* kConsoleStartupRenIgnoreDecalLODDescription = "Force decals to render regardless of LOD";
  constexpr const char* kConsoleStartupRenNewFogUpdateDescription = "Use new fog update code";
  constexpr const char* kConsoleStartupRenNewPipelineDescription = "";
  constexpr const char* kConsoleStartupRenNormalDecalsDescription = "Render Normal Decals";
  constexpr const char* kConsoleStartupRenOblivionDescription = "";
  constexpr const char* kConsoleStartupRenOnlyFirstViewDescription = "Render only the first view in the list";
  constexpr const char* kConsoleStartupRenPlayableBoundaryDescription = "";
  constexpr const char* kConsoleStartupRenReflectionDescription = "Render reflection?";
  constexpr const char* kConsoleStartupRenRefractionDescription = "Render refraction?";
  constexpr const char* kConsoleStartupRenRegenShoreDescription = "Regenerate shoreline (editor only)";
  constexpr const char* kConsoleStartupRenRenderNothingDescription = "Render nothing?";
  constexpr const char* kConsoleStartupRenSelectDescription = "Render select meshes?";
  constexpr const char* kConsoleStartupRenShadowBlurDescription = "Toggle shadow blurring";
  constexpr const char* kConsoleStartupRenShadowCoeffDescription = "";
  constexpr const char* kConsoleStartupRenShadowLODDescription = "At what LODMetric do we stop rendering shadows";
  constexpr const char* kConsoleStartupRenShadowSizeDescription = "Sizeof shadow texture";
  constexpr const char* kConsoleStartupRenShadowsDescription = "Render Shadows?";
  constexpr const char* kConsoleStartupRenShoreErrorCoeffDescription = "";
  constexpr const char* kConsoleStartupRenShowBandwidthUsageDescription =
    "Show the amount of network bandwidth we are using.";
  constexpr const char* kConsoleStartupRenShowBoneNamesDescription = "Show bone names";
  constexpr const char* kConsoleStartupRenShowDirtyTerrainDescription = "Show or hide the dirty terrain bits.";
  constexpr const char* kConsoleStartupRenShowFrameTimesDescription = "Graphically show the frame times.";
  constexpr const char* kConsoleStartupRenShowNetworkStatsDescription = "Show various network stats.";
  constexpr const char* kConsoleStartupRenShowNormalsDescription = "Variable to track show/hide normals rendering.";
  constexpr const char* kConsoleStartupRenShowWireframeDescription = "Variable to track show/hide wireframe rendering.";
  constexpr const char* kConsoleStartupRenSkirtDescription = "Use new fog update code";
  constexpr const char* kConsoleStartupRenSkyDomeDescription = "Render sky";
  constexpr const char* kConsoleStartupRenSplatsDescription = "Render Terrain splats.";
  constexpr const char* kConsoleStartupRenSyncTerrainLODDescription =
    "Distance at which to start display terrain sync changes";
  constexpr const char* kConsoleStartupRenTTerrainGlowDescription = "Render the terrain using TTerrainGlow";
  constexpr const char* kConsoleStartupRenTeamColorLookupCountDescription =
    "Number of 'channels' in team color lookup texture.";
  constexpr const char* kConsoleStartupRenTerrainDescription = "Show or hide the terrain.";
  constexpr const char* kConsoleStartupRenTreesDescription = "Show or hide the trees.";
  constexpr const char* kConsoleStartupRenUiDescription = "Render UI?";
  constexpr const char* kConsoleStartupRenUnitSilhouetteDescription = "";
  constexpr const char* kConsoleStartupRenViewErrorDescription = "";
  constexpr const char* kConsoleStartupRenWaterDescription = "Show or hide the water.";
  constexpr const char* kConsoleStartupRenWorldBorderDescription = "Render UI world border frame?";
  constexpr const char* kConsoleStartupRenBicubicnormalsDescription = "Sample normal map basis using bicubic filter";
  constexpr const char* kConsoleStartupRenFogDescription =
    "Do we render fog of war, rendering only no effect on database.";
  constexpr const char* kConsoleStartupRenGlowingDecalsDescription = "Render glowing decals";
} // namespace

// New console-tunable storage with no other subsystem owner.
bool moho::ren_Clutter = false;
int moho::ren_FogIntensity = 100;
bool moho::ren_HideSecondary = false;
bool moho::ren_NewFogUpdate = true;
bool moho::ren_NewPipeline = true;
bool moho::ren_Refraction = true;
bool moho::ren_RegenShore = false;
bool moho::ren_ShowBoneNames = false;
bool moho::ren_ShowSkeletons = false;
bool moho::ren_TTerrainGlow = false;
int moho::ren_TeamColorLookupCount = 32;
bool moho::ren_Trees = false;
/**
 * Added in our engine implementation: 0.004 (was 0.003) flickers less; FAF's interface sets the same in a game.
 */
float moho::ren_ViewError = 0.004f;

namespace moho
{
  extern float ren_BandwidthDisplayKernel;
  extern float ren_BandwidthDisplaySeconds;
  extern bool ren_Bloom;
  extern int ren_BloomBlurCount;
  extern float ren_BorderSize;
  extern int ren_ClipDecalLevel;
  extern bool ren_ClipDecals;
  extern float ren_DecalAlbedoLodCutoff;
  extern float ren_DecalFadeFraction;
  extern int ren_DecalFidelity;
  extern float ren_DecalFlatTol;
  extern float ren_DecalNormalLodCutoff;
  extern bool ren_DecalOverDraw;
  extern bool ren_Decals;
  extern bool ren_ErrorCache;
  extern bool ren_FogOfWar;
  extern bool ren_ForceUpdateMinimapTerrain;
  extern float ren_FrameTimeSeconds;
  extern bool ren_Fx;
  extern bool ren_GenerateMesh;
  extern bool ren_IgnoreDecalLOD;
  extern bool ren_NormalDecals;
  extern bool ren_Oblivion;
  extern bool ren_OnlyFirstView;
  extern bool ren_PlayableBoundary;
  extern bool ren_Reflection;
  extern bool ren_RenderNothing;
  extern bool ren_Select;
  extern bool ren_ShadowBlur;
  extern float ren_ShadowCoeff;
  extern float ren_ShadowLOD;
  extern int ren_ShadowSize;
  extern bool ren_Shadows;
  extern float ren_ShoreErrorCoeff;
  extern bool ren_ShowBandwidthUsage;
  extern bool ren_ShowDirtyTerrain;
  extern bool ren_ShowFrameTimes;
  extern bool ren_ShowNetworkStats;
  extern bool ren_ShowNormals;
  extern bool ren_ShowWireframe;
  extern bool ren_Skirt;
  extern bool ren_SkyDome;
  extern bool ren_Splats;
  extern float ren_SyncTerrainLOD;
  extern bool ren_Terrain;
  extern bool ren_Ui;
  extern bool ren_UnitSilhouette;
  extern bool ren_Water;
  extern bool ren_WorldBorder;
  extern bool ren_bicubicnormals;
  extern bool ren_fog;
  extern bool ren_glowingDecals;

  TConVar<float> gTConVar_ren_BandwidthDisplayKernel(
    "ren_BandwidthDisplayKernel",
    kConsoleStartupRenBandwidthDisplayKernelDescription,
    &moho::ren_BandwidthDisplayKernel
  );

  TConVar<float> gTConVar_ren_BandwidthDisplaySeconds(
    "ren_BandwidthDisplaySeconds",
    kConsoleStartupRenBandwidthDisplaySecondsDescription,
    &moho::ren_BandwidthDisplaySeconds
  );

  TConVar<bool> gTConVar_ren_Bloom("ren_Bloom", kConsoleStartupRenBloomDescription, &moho::ren_Bloom);

  TConVar<int> gTConVar_ren_BloomBlurCount(
    "ren_BloomBlurCount",
    kConsoleStartupRenBloomBlurCountDescription,
    &moho::ren_BloomBlurCount
  );

  TConVar<float>
    gTConVar_ren_BorderSize("ren_BorderSize", kConsoleStartupRenBorderSizeDescription, &moho::ren_BorderSize);

  TConVar<int> gTConVar_ren_ClipDecalLevel(
    "ren_ClipDecalLevel",
    kConsoleStartupRenClipDecalLevelDescription,
    &moho::ren_ClipDecalLevel
  );

  TConVar<bool>
    gTConVar_ren_ClipDecals("ren_ClipDecals", kConsoleStartupRenClipDecalsDescription, &moho::ren_ClipDecals);

  TConVar<bool> gTConVar_ren_Clutter("ren_Clutter", kConsoleStartupRenClutterDescription, &moho::ren_Clutter);

  TConVar<float> gTConVar_ren_DecalAlbedoLodCutoff(
    "ren_DecalAlbedoLodCutoff",
    kConsoleStartupRenDecalAlbedoLodCutoffDescription,
    &moho::ren_DecalAlbedoLodCutoff
  );

  TConVar<float> gTConVar_ren_DecalFadeFraction(
    "ren_DecalFadeFraction",
    kConsoleStartupRenDecalFadeFractionDescription,
    &moho::ren_DecalFadeFraction
  );

  TConVar<int> gTConVar_ren_DecalFidelity(
    "ren_DecalFidelity",
    kConsoleStartupRenDecalFidelityDescription,
    &moho::ren_DecalFidelity
  );

  TConVar<float>
    gTConVar_ren_DecalFlatTol("ren_DecalFlatTol", kConsoleStartupRenDecalFlatTolDescription, &moho::ren_DecalFlatTol);

  TConVar<float> gTConVar_ren_DecalNormalLodCutoff(
    "ren_DecalNormalLodCutoff",
    kConsoleStartupRenDecalNormalLodCutoffDescription,
    &moho::ren_DecalNormalLodCutoff
  );

  TConVar<bool> gTConVar_ren_DecalOverDraw(
    "ren_DecalOverDraw",
    kConsoleStartupRenDecalOverDrawDescription,
    &moho::ren_DecalOverDraw
  );

  TConVar<bool> gTConVar_ren_Decals("ren_Decals", kConsoleStartupRenDecalsDescription, &moho::ren_Decals);

  TConVar<bool>
    gTConVar_ren_ErrorCache("ren_ErrorCache", kConsoleStartupRenErrorCacheDescription, &moho::ren_ErrorCache);

  TConVar<int>
    gTConVar_ren_FogIntensity("ren_FogIntensity", kConsoleStartupRenFogIntensityDescription, &moho::ren_FogIntensity);

  TConVar<bool> gTConVar_ren_FogOfWar("ren_FogOfWar", kConsoleStartupRenFogOfWarDescription, &moho::ren_FogOfWar);

  TConVar<bool> gTConVar_ren_ForceUpdateMinimapTerrain(
    "ren_ForceUpdateMinimapTerrain",
    kConsoleStartupRenForceUpdateMinimapTerrainDescription,
    &moho::ren_ForceUpdateMinimapTerrain
  );

  TConVar<float> gTConVar_ren_FrameTimeSeconds(
    "ren_FrameTimeSeconds",
    kConsoleStartupRenFrameTimeSecondsDescription,
    &moho::ren_FrameTimeSeconds
  );

  TConVar<bool> gTConVar_ren_Fx("ren_Fx", kConsoleStartupRenFxDescription, &moho::ren_Fx);

  TConVar<bool>
    gTConVar_ren_GenerateMesh("ren_GenerateMesh", kConsoleStartupRenGenerateMeshDescription, &moho::ren_GenerateMesh);

  TConVar<bool> gTConVar_ren_HideSecondary(
    "ren_HideSecondary",
    kConsoleStartupRenHideSecondaryDescription,
    &moho::ren_HideSecondary
  );

  TConVar<bool> gTConVar_ren_IgnoreDecalLOD(
    "ren_IgnoreDecalLOD",
    kConsoleStartupRenIgnoreDecalLODDescription,
    &moho::ren_IgnoreDecalLOD
  );

  TConVar<bool>
    gTConVar_ren_NewFogUpdate("ren_NewFogUpdate", kConsoleStartupRenNewFogUpdateDescription, &moho::ren_NewFogUpdate);

  TConVar<bool>
    gTConVar_ren_NewPipeline("ren_NewPipeline", kConsoleStartupRenNewPipelineDescription, &moho::ren_NewPipeline);

  TConVar<bool>
    gTConVar_ren_NormalDecals("ren_NormalDecals", kConsoleStartupRenNormalDecalsDescription, &moho::ren_NormalDecals);

  TConVar<bool> gTConVar_ren_Oblivion("ren_Oblivion", kConsoleStartupRenOblivionDescription, &moho::ren_Oblivion);

  TConVar<bool> gTConVar_ren_OnlyFirstView(
    "ren_OnlyFirstView",
    kConsoleStartupRenOnlyFirstViewDescription,
    &moho::ren_OnlyFirstView
  );

  TConVar<bool> gTConVar_ren_PlayableBoundary(
    "ren_PlayableBoundary",
    kConsoleStartupRenPlayableBoundaryDescription,
    &moho::ren_PlayableBoundary
  );

  TConVar<bool>
    gTConVar_ren_Reflection("ren_Reflection", kConsoleStartupRenReflectionDescription, &moho::ren_Reflection);

  TConVar<bool>
    gTConVar_ren_Refraction("ren_Refraction", kConsoleStartupRenRefractionDescription, &moho::ren_Refraction);

  TConVar<bool>
    gTConVar_ren_RegenShore("ren_RegenShore", kConsoleStartupRenRegenShoreDescription, &moho::ren_RegenShore);

  TConVar<bool> gTConVar_ren_RenderNothing(
    "ren_RenderNothing",
    kConsoleStartupRenRenderNothingDescription,
    &moho::ren_RenderNothing
  );

  TConVar<bool> gTConVar_ren_Select("ren_Select", kConsoleStartupRenSelectDescription, &moho::ren_Select);

  TConVar<bool>
    gTConVar_ren_ShadowBlur("ren_ShadowBlur", kConsoleStartupRenShadowBlurDescription, &moho::ren_ShadowBlur);

  TConVar<float>
    gTConVar_ren_ShadowCoeff("ren_ShadowCoeff", kConsoleStartupRenShadowCoeffDescription, &moho::ren_ShadowCoeff);

  TConVar<float> gTConVar_ren_ShadowLOD("ren_ShadowLOD", kConsoleStartupRenShadowLODDescription, &moho::ren_ShadowLOD);

  TConVar<int>
    gTConVar_ren_ShadowSize("ren_ShadowSize", kConsoleStartupRenShadowSizeDescription, &moho::ren_ShadowSize);

  TConVar<bool> gTConVar_ren_Shadows("ren_Shadows", kConsoleStartupRenShadowsDescription, &moho::ren_Shadows);

  TConVar<float> gTConVar_ren_ShoreErrorCoeff(
    "ren_ShoreErrorCoeff",
    kConsoleStartupRenShoreErrorCoeffDescription,
    &moho::ren_ShoreErrorCoeff
  );

  TConVar<bool> gTConVar_ren_ShowBandwidthUsage(
    "ren_ShowBandwidthUsage",
    kConsoleStartupRenShowBandwidthUsageDescription,
    &moho::ren_ShowBandwidthUsage
  );

  TConVar<bool> gTConVar_ren_ShowBoneNames(
    "ren_ShowBoneNames",
    kConsoleStartupRenShowBoneNamesDescription,
    &moho::ren_ShowBoneNames
  );

  TConVar<bool> gTConVar_ren_ShowDirtyTerrain(
    "ren_ShowDirtyTerrain",
    kConsoleStartupRenShowDirtyTerrainDescription,
    &moho::ren_ShowDirtyTerrain
  );

  TConVar<bool> gTConVar_ren_ShowFrameTimes(
    "ren_ShowFrameTimes",
    kConsoleStartupRenShowFrameTimesDescription,
    &moho::ren_ShowFrameTimes
  );

  TConVar<bool> gTConVar_ren_ShowNetworkStats(
    "ren_ShowNetworkStats",
    kConsoleStartupRenShowNetworkStatsDescription,
    &moho::ren_ShowNetworkStats
  );

  TConVar<bool>
    gTConVar_ren_ShowNormals("ren_ShowNormals", kConsoleStartupRenShowNormalsDescription, &moho::ren_ShowNormals);

  TConVar<bool> gTConVar_ren_ShowWireframe(
    "ren_ShowWireframe",
    kConsoleStartupRenShowWireframeDescription,
    &moho::ren_ShowWireframe
  );

  TConVar<bool> gTConVar_ren_Skirt("ren_Skirt", kConsoleStartupRenSkirtDescription, &moho::ren_Skirt);

  TConVar<bool> gTConVar_ren_SkyDome("ren_SkyDome", kConsoleStartupRenSkyDomeDescription, &moho::ren_SkyDome);

  TConVar<bool> gTConVar_ren_Splats("ren_Splats", kConsoleStartupRenSplatsDescription, &moho::ren_Splats);

  TConVar<float> gTConVar_ren_SyncTerrainLOD(
    "ren_SyncTerrainLOD",
    kConsoleStartupRenSyncTerrainLODDescription,
    &moho::ren_SyncTerrainLOD
  );

  TConVar<bool>
    gTConVar_ren_TTerrainGlow("ren_TTerrainGlow", kConsoleStartupRenTTerrainGlowDescription, &moho::ren_TTerrainGlow);

  TConVar<int> gTConVar_ren_TeamColorLookupCount(
    "ren_TeamColorLookupCount",
    kConsoleStartupRenTeamColorLookupCountDescription,
    &moho::ren_TeamColorLookupCount
  );

  TConVar<bool> gTConVar_ren_Terrain("ren_Terrain", kConsoleStartupRenTerrainDescription, &moho::ren_Terrain);

  TConVar<bool> gTConVar_ren_Trees("ren_Trees", kConsoleStartupRenTreesDescription, &moho::ren_Trees);

  TConVar<bool> gTConVar_ren_Ui("ren_Ui", kConsoleStartupRenUiDescription, &moho::ren_Ui);

  TConVar<bool> gTConVar_ren_UnitSilhouette(
    "ren_UnitSilhouette",
    kConsoleStartupRenUnitSilhouetteDescription,
    &moho::ren_UnitSilhouette
  );

  TConVar<float> gTConVar_ren_ViewError("ren_ViewError", kConsoleStartupRenViewErrorDescription, &moho::ren_ViewError);

  TConVar<bool> gTConVar_ren_Water("ren_Water", kConsoleStartupRenWaterDescription, &moho::ren_Water);

  TConVar<bool>
    gTConVar_ren_WorldBorder("ren_WorldBorder", kConsoleStartupRenWorldBorderDescription, &moho::ren_WorldBorder);

  TConVar<bool> gTConVar_ren_bicubicnormals(
    "ren_bicubicnormals",
    kConsoleStartupRenBicubicnormalsDescription,
    &moho::ren_bicubicnormals
  );

  TConVar<bool> gTConVar_ren_fog("ren_fog", kConsoleStartupRenFogDescription, &moho::ren_fog);

  TConVar<bool> gTConVar_ren_glowingDecals(
    "ren_glowingDecals",
    kConsoleStartupRenGlowingDecalsDescription,
    &moho::ren_glowingDecals
  );

} // namespace moho

namespace
{
} // namespace

namespace moho
{

} // namespace moho

namespace
{
  constexpr const char* kConsoleStartupSCAntiAliasingSamplesDescription = "";
} // namespace

namespace moho
{

  CConFunc gCConFunc_SC_AntiAliasingSamples(
    "SC_AntiAliasingSamples",
    kConsoleStartupSCAntiAliasingSamplesDescription,
    &moho::CON_d3d_AntiAliasingSamplesSeedFromFirstToken
  );

} // namespace moho

namespace
{
} // namespace

namespace moho
{

} // namespace moho

namespace
{
  constexpr const char* kConsoleStartupAiInitialMassCurrencyDescription = "Initial currency of mass economy.";
  constexpr const char* kConsoleStartupAiInitialMassCurrencyMaxDescription = "Initial currency of mass economy.";
} // namespace

namespace moho
{

  TConVar<float> gTConVar_ai_InitialMassCurrency(
    "ai_InitialMassCurrency",
    kConsoleStartupAiInitialMassCurrencyDescription,
    &moho::ai_InitialMassCurrency
  );

  TConVar<float> gTConVar_ai_InitialMassCurrencyMax(
    "ai_InitialMassCurrencyMax",
    kConsoleStartupAiInitialMassCurrencyMaxDescription,
    &moho::ai_InitialMassCurrencyMax
  );

} // namespace moho
