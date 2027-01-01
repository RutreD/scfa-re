// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiPrivate.h"

#include "platform/Window.h"

namespace
{
  constexpr const char* kIsKeyDownHelpText = "IsKeyDown(keyCode)";
  constexpr const char* kKeycodeMauiToMSWHelpText =
    "int KeycodeMauiToMSW(int) - given a char code from a key event, returns the MS Windows char code";
  constexpr const char* kKeycodeMSWToMauiHelpText =
    "int KeycodeMSWToMaui(int) - given a MS Windows char code, returns the Maui char code";
  constexpr const char* kINAddKeyMapTableHelpText = "IN_AddKeyMapTable(keyMapTable) - add a set of key mappings";
  constexpr const char* kINRemoveKeyMapTableHelpText =
    "IN_RemoveKeyMapTable(keyMapTable) - removes the keys from the key map";
  constexpr const char* kINClearKeyMapHelpText = "IN_ClearKeyMap() - clears all key mappings";

  UiKeyActionMap::~UiKeyActionMap()
  {
    ReleaseStrings();
  }

  UiKeyActionMap gUiKeyActionMap{};

  /**
   * No hand-written call exists for this stub because none is needed: it is
   * purely a consequence of this global declaration existing, no source line"
   * category as base-ctor chaining.
   */
  UiKeyRepeatMap gUiKeyRepeatMap{};

  void AppendLegacyStringOrThrow(
    fa::string& destination,
    const char* const text,
    const std::size_t length
  )
  {
    if (length > fa::string::maxCapGuard - destination.size()) {
      throw std::length_error("legacy string too long");
    }
    (void)destination.append(text, length);
  }

  void AppendLegacyStringOrThrow(
    fa::string& destination,
    const std::size_t count,
    const char value
  )
  {
    if (count > fa::string::maxCapGuard - destination.size()) {
      throw std::length_error("legacy string too long");
    }
    (void)destination.append(count, value);
  }

  /**
   * Iterates one Lua key-map table, parses each key token to packed key-mask
   * form, stores the bound action string, and records optional key-repeat lanes.
   */
  void AddUiKeyMapEntries(
    const LuaPlus::LuaObject& keyMapTable
  )
  {
    if (!keyMapTable.IsTable()) {
      scfa::Warnf("CUIKeyHandler::AddKeyMapTable needs a table");
      return;
    }

    for (LuaPlus::LuaTableIterator iter(keyMapTable, 1); !iter.m_isDone; iter.Next()) {
      const char* const keyBindingSpecText = iter.m_keyObj.GetString();
      fa::scoped_string keyBindingSpec{keyBindingSpecText != nullptr ? keyBindingSpecText : ""};
      const UiKeyMask keyMask = static_cast<UiKeyMask>(moho::IN_ParseKeyModifiers(keyBindingSpec));

      const LuaPlus::LuaObject actionObject = iter.m_valueObj["action"];
      const char* const actionText = actionObject.GetString();
      gUiKeyActionMap[keyMask].assign_owned_strong(actionText != nullptr ? actionText : "");

      const LuaPlus::LuaObject keyRepeatObject = iter.m_valueObj["keyRepeat"];
      if (!keyRepeatObject.IsNil() && keyRepeatObject.GetBoolean()) {
        gUiKeyRepeatMap[keyMask] = true;
      }
    }
  }

  /**
   * Iterates one Lua key-map table, parses each key token, and erases matching
   * action/repeat entries from runtime key-map stores.
   */
  void RemoveUiKeyMapEntries(
    const LuaPlus::LuaObject& keyMapTable
  )
  {
    if (!keyMapTable.IsTable()) {
      scfa::Warnf("CUIKeyHandler::RemoveKeyMapTable needs a table");
      return;
    }

    for (LuaPlus::LuaTableIterator iter(keyMapTable, 1); !iter.m_isDone; iter.Next()) {
      const char* const keyBindingSpecText = iter.m_keyObj.GetString();
      fa::scoped_string keyBindingSpec{keyBindingSpecText != nullptr ? keyBindingSpecText : ""};
      const UiKeyMask keyMask = static_cast<UiKeyMask>(moho::IN_ParseKeyModifiers(keyBindingSpec));
      gUiKeyActionMap.erase(keyMask);
      gUiKeyRepeatMap.erase(keyMask);
    }
  }

  /**
   * Clears both runtime key-map stores and returns one success lane.
   */
  int ClearUiKeyMaps() noexcept
  {
    gUiKeyActionMap.clear();
    gUiKeyRepeatMap.clear();
    return 0;
  }

  /**
   * Modifier bits `IN_ParseKeyModifiers` packs into a `UiKeyMask`; the parse lane still spells them numerically.
   */
  constexpr UiKeyMask kUiKeyMaskShift = 0x80000000u;
  constexpr UiKeyMask kUiKeyMaskCtrl = 0x40000000u;
  constexpr UiKeyMask kUiKeyMaskAlt = 0x20000000u;

  /**
   * The key-map mask of a pressed key: its Windows virtual-key code and the modifiers held.
   */
  [[nodiscard]] UiKeyMask PackKeyMask(
    const std::uint32_t virtualKey,
    const bool shiftDown,
    const bool ctrlDown,
    const bool altDown
  ) noexcept
  {
    return virtualKey | (shiftDown ? kUiKeyMaskShift : 0u) | (ctrlDown ? kUiKeyMaskCtrl : 0u) |
      (altDown ? kUiKeyMaskAlt : 0u);
  }

  /**
   * Win32 `WM_KEYDOWN`/`WM_KEYUP` `lParam` bit 30: the key was already down.
   */
  constexpr std::uint32_t kKeyEventRawFlagPreviouslyDown = 0x40000000u;
} // namespace

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_IsKeyDownL`.
 */
int moho::cfunc_IsKeyDown(
  lua_State* const luaContext
)
{
  return cfunc_IsKeyDownL(ResolveBindingState(luaContext));
}

/**
 * Publishes the global `IsKeyDown(keyCode)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_IsKeyDown_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "IsKeyDown", &moho::cfunc_IsKeyDown, nullptr, "<global>", kIsKeyDownHelpText
  );
  return &binder;
}

/**
 * Resolves one `EMauiKeyCode` enum string and pushes key-down boolean state.
 */
int moho::cfunc_IsKeyDownL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kIsKeyDownHelpText);

  scfa::RRef enumRef{};
  EMauiKeyCode keyCode = static_cast<EMauiKeyCode>(0);
  enumRef = scfa::MakeRRef<moho::EMauiKeyCode>(&keyCode);

  LuaPlus::LuaStackObject keyCodeArg(state, 1);
  const char* keyCodeName = lua_tostring(state->m_state, 1);
  if (keyCodeName == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&keyCodeArg, "string");
    keyCodeName = "";
  }

  SCR_GetEnum(state, keyCodeName, enumRef);
  lua_pushboolean(state->m_state, MAUI_KeyIsDown(keyCode));
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_KeycodeMauiToMSWL`.
 */
int moho::cfunc_KeycodeMauiToMSW(
  lua_State* const luaContext
)
{
  return cfunc_KeycodeMauiToMSWL(ResolveBindingState(luaContext));
}

/**
 * Publishes the global `KeycodeMauiToMSW(int)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_KeycodeMauiToMSW_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "KeycodeMauiToMSW",
    &moho::cfunc_KeycodeMauiToMSW,
    nullptr,
    "<global>",
    kKeycodeMauiToMSWHelpText
  );
  return &binder;
}

/**
 * Converts one Maui key code to MS Windows key code and pushes numeric result.
 */
int moho::cfunc_KeycodeMauiToMSWL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kKeycodeMauiToMSWHelpText);

  LuaPlus::LuaStackObject keyCodeArg(state, 1);
  if (lua_type(state->m_state, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&keyCodeArg, "integer");
  }

  const int mauiKeyCode = static_cast<int>(lua_tonumber(state->m_state, 1));
  bool isSpecial = false;
  const int mswKeyCode = ShellKeyToVirtualKey(mauiKeyCode, &isSpecial);
  (void)isSpecial;

  lua_pushnumber(state->m_state, static_cast<float>(mswKeyCode));
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_KeycodeMSWToMauiL`.
 */
int moho::cfunc_KeycodeMSWToMaui(
  lua_State* const luaContext
)
{
  return cfunc_KeycodeMSWToMauiL(ResolveBindingState(luaContext));
}

/**
 * Publishes the global `KeycodeMSWToMaui(int)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_KeycodeMSWToMaui_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "KeycodeMSWToMaui",
    &moho::cfunc_KeycodeMSWToMaui,
    nullptr,
    "<global>",
    kKeycodeMSWToMauiHelpText
  );
  return &binder;
}

/**
 * Converts one MS Windows key code to Maui key code and pushes numeric result.
 */
int moho::cfunc_KeycodeMSWToMauiL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kKeycodeMSWToMauiHelpText);

  LuaPlus::LuaStackObject keyCodeArg(state, 1);
  if (lua_type(state->m_state, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&keyCodeArg, "integer");
  }

  const int mswKeyCode = static_cast<int>(lua_tonumber(state->m_state, 1));
  const int mauiKeyCode = ShellKeyFromVirtualKey(mswKeyCode);
  lua_pushnumber(state->m_state, static_cast<float>(mauiKeyCode));
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback state and forwards to `cfunc_IN_AddKeyMapTableL`.
 */
int moho::cfunc_IN_AddKeyMapTable(
  lua_State* const luaContext
)
{
  return cfunc_IN_AddKeyMapTableL(ResolveBindingState(luaContext));
}

/**
 * Validates one key-map table argument and merges action/repeat entries into
 * the runtime key-map stores.
 */
int moho::cfunc_IN_AddKeyMapTableL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kINAddKeyMapTableHelpText);

  const LuaPlus::LuaObject keyMapTable(LuaPlus::LuaStackObject(state, 1));
  AddUiKeyMapEntries(keyMapTable);
  return 0;
}

/**
 * Publishes the global `IN_AddKeyMapTable(keyMapTable)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_IN_AddKeyMapTable_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "IN_AddKeyMapTable",
    &moho::cfunc_IN_AddKeyMapTable,
    nullptr,
    "<global>",
    kINAddKeyMapTableHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback state and forwards to `cfunc_IN_RemoveKeyMapTableL`.
 */
int moho::cfunc_IN_RemoveKeyMapTable(
  lua_State* const luaContext
)
{
  return cfunc_IN_RemoveKeyMapTableL(ResolveBindingState(luaContext));
}

/**
 * Validates one key-map table argument and removes each key binding from the
 * runtime action/repeat key-map stores.
 */
int moho::cfunc_IN_RemoveKeyMapTableL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kINRemoveKeyMapTableHelpText);

  const LuaPlus::LuaObject keyMapTable(LuaPlus::LuaStackObject(state, 1));
  RemoveUiKeyMapEntries(keyMapTable);
  return 0;
}

/**
 * Publishes the global `IN_RemoveKeyMapTable(keyMapTable)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_IN_RemoveKeyMapTable_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "IN_RemoveKeyMapTable",
    &moho::cfunc_IN_RemoveKeyMapTable,
    nullptr,
    "<global>",
    kINRemoveKeyMapTableHelpText
  );
  return &binder;
}

/**
 * Validates the zero-argument lane and clears all runtime key-map bindings.
 */
int moho::cfunc_IN_ClearKeyMap(
  lua_State* const luaContext
)
{
  LuaPlus::LuaState* const state = LuaPlus::LuaState::CastState(luaContext);
  moho::SCR_ExpectExactArgs(state, 0, kINClearKeyMapHelpText);

  ClearUiKeyMaps();
  return 0;
}

/**
 * Publishes the global `IN_ClearKeyMap()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_IN_ClearKeyMap_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "IN_ClearKeyMap",
    &moho::cfunc_IN_ClearKeyMap,
    nullptr,
    "<global>",
    kINClearKeyMapHelpText
  );
  return &binder;
}

/**
 * Case-insensitive linear scan of `in_keyNames` for one key name; returns the
 * matching wxKeyCode (0..255) or -1 when no slot matches.
 */
int moho::IN_FindKeyNameIndexCi(
  const fa::string& needle
)
{
  const char* const needlePtr = needle.c_str();

  for (int index = 0; index < 256; ++index) {
    if (_stricmp(in_keyNames[index].c_str(), needlePtr) == 0) {
      return index;
    }
  }
  return -1;
}

/**
 * Yields `in_keyNames[keyCode]`, or an empty string when the code falls outside
 * the 256-slot table.
 */
fa::scoped_string moho::IN_GetKeyName(
  const unsigned int keyCode
)
{
  fa::scoped_string keyName{};
  if (keyCode < 256u) {
    const fa::string& slot = in_keyNames[keyCode];
    keyName.assign_owned(std::string_view{slot.c_str(), slot.size()});
  }
  return keyName;
}

/**
 * Renders one packed key mask as the human-readable chord `IN_BindKey` accepts -- modifier prefixes in the fixed order
 * `Ctrl-`, `Alt-`, `Shift-`, then the key name.
 */
fa::scoped_string moho::IN_DescribeKeyBinding(
  const UiKeyMask keyMask
)
{
  fa::scoped_string description{};

  if ((keyMask & kUiKeyMaskCtrl) != 0u) {
    AppendLegacyStringOrThrow(description, "Ctrl-", 5u);
  }
  if ((keyMask & kUiKeyMaskAlt) != 0u) {
    AppendLegacyStringOrThrow(description, "Alt-", 4u);
  }
  if ((keyMask & kUiKeyMaskShift) != 0u) {
    AppendLegacyStringOrThrow(description, "Shift-", 6u);
  }

  const UiKeyMask keyCode = keyMask & ~(kUiKeyMaskCtrl | kUiKeyMaskAlt | kUiKeyMaskShift);
  const fa::scoped_string keyName = IN_GetKeyName(keyCode);
  AppendLegacyStringOrThrow(description, keyName.c_str(), keyName.size());

  return description;
}

bool moho::IN_KeyRunsCommand(
  const int virtualKey,
  const std::uint32_t modifiers,
  const char* const command
)
{
  const auto bound = gUiKeyActionMap.find(PackKeyMask(
    static_cast<std::uint32_t>(virtualKey),
    (modifiers & platform::window::kModifierShift) != 0u,
    (modifiers & platform::window::kModifierControl) != 0u,
    (modifiers & platform::window::kModifierAlt) != 0u
  ));
  if (bound == gUiKeyActionMap.end()) {
    return false;
  }
  std::string action = bound->second.c_str();
  action.erase(action.find_last_not_of(' ') + 1u); // `IN_BindKey` leaves one behind each word
  return _stricmp(action.c_str(), command) == 0;
}

/**
 * The `IN_DumpKeyBindings` console command ("Shows all the key bindings"): walks `gUiKeyActionMap` in key order and
 * prints each entry as `"<chord> :: <console command> :: repeat = <true|false>"`.
 */
void moho::IN_DumpKeyBindings(
  const fa::vector<fa::string>& /*args*/
)
{
  for (const auto& binding : gUiKeyActionMap) {
    const fa::scoped_string chord = IN_DescribeKeyBinding(binding.first);
    const bool repeats = gUiKeyRepeatMap.contains(binding.first);
    CON_Printf("%s :: %s :: repeat = %s", chord.c_str(), binding.second.c_str(), repeats ? "true" : "false");
  }
}

/**
 * The `IN_DumpKeyNames` console command: prints every slot of
 * `in_keyNames[0..255]` as `"%04d = %s"`.
 */
void moho::IN_DumpKeyNames(
  const fa::vector<fa::string>& /*args*/
)
{
  for (int index = 0; index < 256; ++index) {
    CON_Printf("%04d = %s", index, in_keyNames[index].c_str());
  }
}

/**
 * Iterates one Lua key-names table (string keys are hex code spellings like "0x20", values are name strings) and
 * overwrites `in_keyNames[parsedCode]` for each entry. Skips entries whose parsed code is > 0xFF with a warning.
 */
void moho::CUIKeyHandlerSetKeyNameTable(
  const LuaPlus::LuaObject& keyNamesTable
)
{
  if (!keyNamesTable.IsTable()) {
    scfa::Warnf("CUIKeyHandler::SetKeyNameTable did not receive a table");
    return;
  }

  for (LuaPlus::LuaTableIterator iter(keyNamesTable, 1); !iter.m_isDone; iter.Next()) {
    const char* const keyText = iter.m_keyObj.GetString();
    if (keyText == nullptr) {
      continue;
    }

    const unsigned int keyCode = scfa::STR_Xtoi(keyText);
    if (keyCode > 0xFFu) {
      scfa::Warnf("CUIKeyHandler::SetKeyNameTable met a wrong key code in the key names: %s", keyText);
      continue;
    }

    const char* const valueText = iter.m_valueObj.GetString();
    if (valueText == nullptr) {
      continue;
    }

    in_keyNames[keyCode].assign_owned(std::string_view{valueText, std::strlen(valueText)});
  }
}

/**
 * Imports `/lua/keymap/keyNames.lua`, passes its `keyNames` sub-table to `CUIKeyHandlerSetKeyNameTable` to populate
 * `in_keyNames`, then imports `/lua/keymap/keymapper.lua`, invokes `GetKeyMappings()`.
 */
void moho::CUIKeyHandlerLoadKeyMappings()
{
  LuaPlus::LuaState* const state = USER_GetLuaState();
  if (state == nullptr) {
    scfa::Warnf("CUIKeyHandler::LoadKeyMappings unable to resolve user lua state.");
    return;
  }

  const LuaPlus::LuaObject keyNamesModule = SCR_Import(state, "/lua/keymap/keyNames.lua");
  if (!keyNamesModule.IsTable()) {
    scfa::Warnf("CUIKeyHandler::LoadKeyMappings could not open the default key names file.");
    return;
  }

  const LuaPlus::LuaObject keyNamesTable = keyNamesModule.GetByName("keyNames");
  CUIKeyHandlerSetKeyNameTable(keyNamesTable);

  const LuaPlus::LuaObject keymapperModule = SCR_Import(state, "/lua/keymap/keymapper.lua");
  const LuaPlus::LuaObject getKeyMappingsObject = keymapperModule["GetKeyMappings"];
  const LuaPlus::LuaFunction<LuaPlus::LuaObject> getKeyMappingsFn(getKeyMappingsObject);
  const LuaPlus::LuaObject keyMapTable = getKeyMappingsFn.Call_Obj();
  if (keyMapTable.IsTable()) {
    AddUiKeyMapEntries(keyMapTable);
  } else {
    scfa::Warnf("CUIKeyHandler::LoadKeyMappings cannot map keys, a table is needed.");
  }
}

/**
 * Initializes the 256-entry `in_keyNames` array with "Unknown%02X" placeholder defaults (indexed by wxKeyCode), then
 * loads Lua-side key name and key-map tables via `CUIKeyHandlerLoadKeyMappings`.
 */
bool moho::IN_InitKeyHandler()
{
  for (int code = 0; code < 256; ++code) {
    const fa::string placeholder = scfa::STR_Printf("Unknown%02X", code);
    in_keyNames[code].assign(placeholder, 0u, fa::string::npos);
  }

  CUIKeyHandlerLoadKeyMappings();
  return true;
}

/**
 * Parses one key-binding token string (`key[-modifier[-modifier...]]`) into a single packed keycode/modifier mask.
 */
int moho::IN_ParseKeyModifiers(
  const fa::string& keyBindingSpec
)
{
  // The three modifier strings, compared in ALT -> CTRL -> SHIFT order. The
  // spellings come from the data: every binding the shipped keymaps write is
  // `Alt-`, `Ctrl-` or `Shift-` (lua/keymap/defaultKeyMap.lua uses Ctrl 418
  // times, Shift 340, Alt 179). The compare is case-insensitive, so ALT and
  // SHIFT matched either way, but the middle one had been modelled as
  // "CONTROL" and so matched nothing - every Ctrl binding in the game logged
  // "unrecognized modifier string: Ctrl" and silently lost its modifier bit,
  // leaving it bound to the bare key. Which spelling sits in which slot is
  // fixed by the *other* end of this lane: `CUIKeyHandler::OnKeyDown` builds
  // the lookup key for this very map out of the wxKeyEvent flag bytes
  // (m_controlDown, m_shiftDown, m_altDown, m_metaDown).
  //
  // So the first of the three reference strings must be SHIFT and the third
  // ALT. They had been modelled the other way round, which put every `Shift-`
  // and `Alt-` binding in the map under a mask `OnKeyDown` can never produce:
  // measured at runtime, `Shift-6` was stored as 0x20000036 and `Alt-F9` as
  // 0x80000078, while a real Shift-6 press looks up 0x80000036 and a real
  // Alt-F9 press looks up 0x20000078. Neither ever matched, so every modified
  // binding in the shipped keymap was dead (Ctrl-only ones happened to work,
  // since 0x40000000 was right in both places). Worse, the wrong masks
  // collided with each other -- `Shift-R` landed on `Alt-R`'s real mask -- so
  // 12 of the 196 shipped bindings were silently overwriting one another; the
  // map held 184 entries before this and holds 196 after.
  const fa::scoped_string shiftModifier{"SHIFT"};
  const fa::scoped_string controlModifier{"CTRL"};
  const fa::scoped_string altModifier{"ALT"};

  // SBO scratch: 4 inline fa::string slots, teardown frees heap only when the
  // token count spilled past the inline window (start != inline origin).
  scfa::fastvector_n<fa::scoped_string, 4> tokens{};
  fa::scoped_string token{};

  // Tokenize the spec, inserting each token at begin() so the final slot 0 is
  // the last (key) token and the modifiers follow in reverse token order.
  const char* cursor = keyBindingSpec.c_str();
  while (scfa::STR_GetToken(cursor, "-", token)) {
    tokens.InsertAt(tokens.begin(), &token, &token + 1);
  }

  if (keyBindingSpec.empty()) {
    return 0;
  }

  int keyMask = IN_FindKeyNameIndexCi(tokens.Data()[0]);

  const std::size_t tokenCount = tokens.Size();
  for (std::size_t tokenIndex = 1u; tokenIndex < tokenCount; ++tokenIndex) {
    const fa::scoped_string& modifier = tokens.Data()[tokenIndex];
    if (_stricmp(modifier.c_str(), shiftModifier.c_str()) == 0) {
      keyMask |= static_cast<int>(0x80000000u);
    } else if (_stricmp(modifier.c_str(), controlModifier.c_str()) == 0) {
      keyMask |= static_cast<int>(0x40000000u);
    } else if (_stricmp(modifier.c_str(), altModifier.c_str()) == 0) {
      keyMask |= static_cast<int>(0x20000000u);
    } else {
      scfa::Warnf("Key map has a modifier string that is not recognized: %s\n", modifier.c_str());
    }
  }

  return keyMask;
}

/**
 * Validates the console-command token vector, parses token 1 as a key mask, joins every command token from index 2 with
 * one trailing space apiece, and assigns the completed legacy string to the key-action map.
 */
void moho::IN_BindKey(
  const fa::vector<fa::string>& args
)
{
  if (args.size() < 3u) {
    CON_Printf("Syntax: IN_BindKey [key sequence] [console command]");
    return;
  }

  const fa::string* const keyBindingSpec = ConCommandArg(args, 1u);
  const int parsedKeyMask = IN_ParseKeyModifiers(*keyBindingSpec);
  if (parsedKeyMask == 0) {
    CON_Printf("Key sequence not recognized: %s", keyBindingSpec->c_str());
    return;
  }

  fa::scoped_string actionText{};
  for (std::size_t argumentIndex = 2u; argumentIndex < args.size(); ++argumentIndex) {
    const fa::string* const argument = ConCommandArg(args, argumentIndex);
    AppendLegacyStringOrThrow(actionText, argument->c_str(), argument->size());
    AppendLegacyStringOrThrow(actionText, 1u, ' ');
  }

  gUiKeyActionMap[static_cast<UiKeyMask>(parsedKeyMask)].assign_owned_strong(actionText.view());
}

/**
 * The `IN_SetKeyName` console command. Parses token 1 as a hex key code, rejects codes above 0xFF.
 */
void moho::IN_SetKeyName(
  const fa::vector<fa::string>& args
)
{
  if (args.size() < 3u) {
    CON_Printf("Syntax: IN_SetKeyName keyCodeHex nameString");
    return;
  }

  const fa::string* const keyCodeArg = ConCommandArg(args, 1u);
  const unsigned int keyCode = scfa::STR_Xtoi(keyCodeArg->c_str());
  if (keyCode > 0xFFu) {
    CON_Printf("Key code %02X not valid, it has to lie within 0x00 and 0xFF", keyCode);
    return;
  }

  const fa::string* const nameArg = ConCommandArg(args, 2u);
  if (IN_FindKeyNameIndexCi(*nameArg) == -1) {
    in_keyNames[keyCode].assign_owned(std::string_view{nameArg->c_str(), nameArg->size()});
    CON_Printf("Name of key code %02X is %s", keyCode, in_keyNames[keyCode].c_str());
  } else {
    CON_Printf("A key name has to be unique, %s is taken already", nameArg->c_str());
  }
}

/**
 * See the class declaration in UiRuntimeTypes.h for the full evidence trail.
 */
void moho::CUIKeyHandler::OnKeyDown(
  ShellKeyEvent& keyEvent
)
{
  if (moho::Maui_CurrentFocusControl.GetObjectPtr() != nullptr) {
    keyEvent.Skip();
    return;
  }

  const bool shiftDown = keyEvent.m_shiftDown;
  const bool ctrlDown = keyEvent.m_controlDown;
  const bool altDown = keyEvent.m_altDown;

  const UiKeyMask packedKeyMask = PackKeyMask(keyEvent.m_rawCode, shiftDown, ctrlDown, altDown);
  const bool keyIsTrackedForRepeat = gUiKeyRepeatMap.contains(packedKeyMask);
  if (!keyIsTrackedForRepeat && (keyEvent.m_rawFlags & kKeyEventRawFlagPreviouslyDown) != 0) {
    // Stray Win32 auto-repeat for a key this handler never saw go down
    // (e.g. focus changed mid-press): drop it rather than firing a binding.
    keyEvent.Skip();
    return;
  }

  const auto boundCommand = gUiKeyActionMap.find(packedKeyMask);
  if (boundCommand != gUiKeyActionMap.end()) {
    CON_Execute(boundCommand->second.c_str());
    keyEvent.Skip();
    return;
  }

  // No user key binding claimed this chord: fall back to the two hardcoded
  // shortcuts. Neither branch marks the event skipped, so window-library keeps
  // propagating the key afterward.
  constexpr std::int32_t kKeyCodeEnter = 13;
  constexpr std::int32_t kKeyCodeTilde = 0x7E; // '~'
  switch (keyEvent.m_keyCode) {
  case kKeyCodeEnter:
    UI_ActivateChat(shiftDown, ctrlDown, altDown);
    return;
  case kKeyCodeTilde:
    MAUI_ToggleConsole();
    return;
  default:
    keyEvent.Skip();
    return;
  }
}

/**
 * See the class declaration in UiRuntimeTypes.h for the full evidence trail.
 */
void moho::CUIKeyHandler::OnKeyUp(
  ShellKeyEvent& keyEvent
)
{
  keyEvent.Skip();
}
