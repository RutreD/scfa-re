// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/IUIManager.h"

#include <cstdint>
#include <exception>
#include <mutex>
#include <new>

#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/core/utils/Global.h"
#include "legacy/exceptions/StdExcept.h"
#include "moho/render/textures/UiTexturePrefetch.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_Color.h"
#include "moho/misc/ListReadAhead.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/ui/CUIManager.h"
#include "moho/ui/UiPlacement.h"
#include "moho/ui/UiRuntimeTypes.h"

moho::CUIManager* moho::g_UIManager = nullptr;

namespace
{
  template <typename TCall>
  bool StartUIMainEntryWithState(
    LuaPlus::LuaState* const state,
    const moho::EUIState stateValue,
    const char* const entryPointName,
    TCall&& callEntryPoint
  )
  {
    moho::IUIManager* const uiManager = moho::UI_GetManager();
    if (state == nullptr || uiManager == nullptr) {
      return false;
    }

    // Added in our engine implementation (ui_TexturePrefetch): the menus' images are recorded while they are up
    if (moho::sUIState == moho::UIS_frontend && stateValue != moho::UIS_frontend) {
      moho::ui_texture_prefetch::OnFrontEndEnded();
    }
    if (stateValue == moho::UIS_frontend) {
      moho::ui_texture_prefetch::OnFrontEndStarting();
    }
    moho::sUIState = stateValue;
    if (!uiManager->SetNewLuaState(state)) {
      return false;
    }

    try {
      const LuaPlus::LuaObject uiMainModule = moho::SCR_ImportLuaModule(state, "/lua/ui/uimain.lua");
      if (uiMainModule.IsNil()) {
        return false;
      }

      const LuaPlus::LuaObject entryPoint = moho::SCR_GetLuaTableField(state, uiMainModule, entryPointName);
      if (entryPoint.IsNil()) {
        return false;
      }

      LuaPlus::LuaFunction<void> entryPointFn(entryPoint);
      callEntryPoint(entryPointFn);
      return true;
    } catch (const std::exception& exception) {
      scfa::Warnf(
        "Error running '/lua/ui/uimain.lua:%s':\n%s",
        entryPointName != nullptr ? entryPointName : "",
        exception.what() != nullptr ? exception.what() : ""
      );
      return false;
    } catch (...) {
      scfa::Warnf("Error running '/lua/ui/uimain.lua:%s'.", entryPointName != nullptr ? entryPointName : "");
      return false;
    }
  }

  template <typename TCall>
  bool StartUIMainEntry(
    const moho::EUIState stateValue,
    const char* const entryPointName,
    TCall&& callEntryPoint
  )
  {
    return StartUIMainEntryWithState(
      moho::USER_GetLuaState(), stateValue, entryPointName, static_cast<TCall&&>(callEntryPoint)
    );
  }
} // namespace

/**
 * Creates singleton UI manager instance on first request.
 */
moho::CUIManager* moho::IUIManager::Create()
{
  if (g_UIManager != nullptr) {
    return g_UIManager;
  }

  auto* const created = static_cast<CUIManager*>(::operator new(sizeof(CUIManager)));
  new (created) CUIManager();
  g_UIManager = created;
  return g_UIManager;
}

/**
 * Ensures singleton creation and runs `IUIManager::Init`.
 */
void moho::UI_Init()
{
  CUIManager* const manager = IUIManager::Create();
  if (manager == nullptr || !manager->Init()) {
    scfa::Die("UI_Init - could not create the UI manager.");
  }
}

/**
 * Tears down and deletes the singleton UI manager instance.
 */
void moho::UI_Exit()
{
  CUIManager* const manager = g_UIManager;
  if (manager == nullptr) {
    return;
  }

  manager->DeleteDtor();
  delete manager;
  g_UIManager = nullptr;
}

moho::IUIManager* moho::UI_GetManager()
{
  return g_UIManager;
}

/**
 * Returns the global UI-manager singleton lane.
 */
moho::CUIManager* moho::GetUiManagerGlobalLaneA() noexcept
{
  return g_UIManager;
}

/**
 * Default-constructs command-mode name and payload Lua-object lanes.
 */
moho::UICommandModeData::UICommandModeData() = default;

/**
 * Copy-constructs command-mode name and payload Lua-object lanes.
 */
moho::UICommandModeData::UICommandModeData(
  const UICommandModeData& other
)
  : mMode(other.mMode)
  , mPayload(other.mPayload)
{}

/**
 * Releases one payload Lua object and one command-mode text lane.
 */
moho::UICommandModeData::~UICommandModeData() = default;

/**
 * Rebinds the UI manager to the user Lua state and runs
 * `/lua/ui/uimain.lua:StartFrontEndUI()`.
 */
bool moho::UI_StartFrontEnd()
{
  UI_StartListReadAhead(); // added in our engine implementation, see ListReadAhead.h
  return StartUIMainEntry(UIS_frontend, "StartFrontEndUI", [](const LuaPlus::LuaFunction<void>& entryPointFn) {
    entryPointFn();
  });
}

/**
 * Rebinds UI to the user Lua state and runs
 * `/lua/ui/uimain.lua:StartSplashScreen()`.
 */
bool moho::UI_StartSplashScreens()
{
  // Added in our engine implementation: the logo and intro movies play only when asked for, with /movies or the
  // preference movie.nologo set to false; otherwise the game opens on the main menu, as uimain's splash does itself
  // for movie.nologo or /nomovie (it calls EngineStartFrontEndUI, which is UI_StartFrontEnd).
  if (!CFG_GetArgOption("/movies", 0, nullptr)) {
    bool play = false;
    if (IUserPrefs* const preferences = USER_GetPreferences(); preferences != nullptr) {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock()); // #247
      play = !preferences->GetBoolean("movie.nologo", true);
    }
    if (!play) {
      return UI_StartFrontEnd();
    }
  }
  return StartUIMainEntry(UIS_splash, "StartSplashScreen", [](const LuaPlus::LuaFunction<void>& entryPointFn) {
    entryPointFn();
  });
}

/**
 * When UI state is `UIS_game`, builds one modifiers table and invokes
 * `/lua/ui/game/chat.lua:ActivateChat(modifiers)`.
 */
void moho::UI_ActivateChat(
  const bool shiftDown,
  const bool ctrlDown,
  const bool altDown
)
{
  if (sUIState != UIS_game || g_UIManager == nullptr || g_UIManager->mLuaState == nullptr) {
    return;
  }

  LuaPlus::LuaState* const state = g_UIManager->mLuaState;
  LuaPlus::LuaObject modifierTable{};
  modifierTable.AssignNewTable(state, 3, 0);
  if (shiftDown) {
    modifierTable.SetBoolean("Shift", true);
  }
  if (ctrlDown) {
    modifierTable.SetBoolean("Ctrl", true);
  }
  if (altDown) {
    modifierTable.SetBoolean("Alt", true);
  }

  LuaPlus::LuaObject chatModule = SCR_Import(state, "/lua/ui/game/chat.lua");
  LuaPlus::LuaObject activateChat = chatModule["ActivateChat"];
  LuaPlus::LuaFunction callback(activateChat);
  try {
    callback.Call_Object(modifierTable);
  } catch (const std::exception& exception) {
    scfa::Warnf(
      "Failure while running '/lua/ui/game/chat.lua:ActivateChat': %s",
      exception.what() != nullptr ? exception.what() : "<unknown>"
    );
  } catch (...) {
    scfa::Warnf("Failure while running '/lua/ui/game/chat.lua:ActivateChat': %s", "<unknown>");
  }
}

/**
 * Decodes one serialized Lua payload from network chat bytes and invokes
 * `/lua/ui/game/gamemain.lua:ReceiveChat(senderName, payloadObject)`.
 */
void moho::func_ReceiveChat(
  const fa::string& senderName,
  const scfa::MemBuffer<const char>& data
)
{
  if (g_UIManager == nullptr || g_UIManager->mLuaState == nullptr) {
    return;
  }

  LuaPlus::LuaState* const state = g_UIManager->mLuaState;
  scfa::MemBufferStream stream(data, 0xFFFFFFFFu);
  scfa::BinaryReader reader(&stream);
  LuaPlus::LuaObject payloadObject{};

  // Added in our engine implementation: the payload is any bytes a peer sent as
  // chat. The decode throws on a truncated or malformed payload, and here it
  // ran outside the handler below, on the main thread; such a message is
  // dropped with a warning instead.
  try {
    payloadObject.SCR_FromByteStream(payloadObject, state, &reader);
  } catch (const std::bad_alloc&) {
    throw;
  } catch (const std::exception& exception) {
    scfa::Warnf(
      "Ignoring malformed chat message from %s: %s",
      senderName.c_str(),
      exception.what() != nullptr ? exception.what() : "<unknown>"
    );
    return;
  }

  LuaPlus::LuaObject gameMainModule = SCR_Import(state, "/lua/ui/game/gamemain.lua");
  LuaPlus::LuaObject receiveChat = gameMainModule["ReceiveChat"];
  LuaPlus::LuaFunction callback(receiveChat);
  try {
    callback.Call_StrObject(senderName.c_str(), payloadObject);
  } catch (const std::exception& exception) {
    scfa::Warnf(
      "Failure while running '/lua/ui/game/gamemain.lua:ReceiveChat': %s",
      exception.what() != nullptr ? exception.what() : "<unknown>"
    );
  } catch (...) {
    scfa::Warnf("Failure while running '/lua/ui/game/gamemain.lua:ReceiveChat': %s", "<unknown>");
  }
}

/**
 * Rebinds UI to the user Lua state and runs
 * `/lua/ui/uimain.lua:StartHostLobbyUI(...)`.
 */
bool moho::UI_StartHostLobbyUI(
  const char* const protocol,
  const int port,
  const char* const playerName,
  const char* const gameName,
  const char* const mapName
)
{
  return StartUIMainEntry(
    UIS_lobby,
    "StartHostLobbyUI",
    [protocol, port, playerName, gameName, mapName](const LuaPlus::LuaFunction<void>& entryPointFn) {
    entryPointFn(
      protocol != nullptr ? protocol : "",
      port,
      playerName != nullptr ? playerName : "",
      gameName != nullptr ? gameName : "",
      mapName != nullptr ? mapName : ""
    );
  }
  );
}

/**
 * Rebinds UI to the user Lua state and runs
 * `/lua/ui/uimain.lua:StartJoinLobbyUI(...)`.
 */
bool moho::UI_StartJoinLobbyUI(
  const char* const protocol,
  const char* const endpoint,
  const char* const playerName
)
{
  return StartUIMainEntry(
    UIS_lobby, "StartJoinLobbyUI", [protocol, endpoint, playerName](const LuaPlus::LuaFunction<void>& entryPointFn) {
    entryPointFn(
      protocol != nullptr ? protocol : "", endpoint != nullptr ? endpoint : "", playerName != nullptr ? playerName : ""
    );
  }
  );
}

/**
 * Rebinds UI to the provided Lua state and runs
 * `/lua/ui/uimain.lua:StartGameUI()`.
 */
void (*moho::gUIBeforeStartGameUI)(LuaPlus::LuaState* state) =
  nullptr; // Added in our engine implementation, IUIManager.h

bool moho::UI_StartGameUI(
  LuaPlus::LuaState* const state
)
{
  return StartUIMainEntryWithState(
    state, UIS_game, "StartGameUI", [state](const LuaPlus::LuaFunction<void>& entryPointFn) {
    if (gUIBeforeStartGameUI != nullptr) {
      gUIBeforeStartGameUI(state);
    }
    entryPointFn();
  }
  );
}

/**
 * Imports `uimain.lua`, resolves `ShowEscapeDialog`, and dispatches one bool
 * argument to the Lua callback.
 */
bool moho::ShowEscapeDialog(
  const bool showDialog
)
{
  CUIManager* const manager = g_UIManager;
  LuaPlus::LuaState* const state = manager != nullptr ? manager->mLuaState : nullptr;
  if (state == nullptr) {
    return false; // nothing that could ask
  }

  // A script error is logged and answers false (runtime_error).
  try {
    const LuaPlus::LuaObject uiMainModule = SCR_Import(state, "/lua/ui/uimain.lua");
    const LuaPlus::LuaObject showEscapeDialogObj = uiMainModule["ShowEscapeDialog"];
    LuaPlus::LuaFunction<bool> showEscapeDialogFn(showEscapeDialogObj);
    (void)showEscapeDialogFn(showDialog);
    return true;
  } catch (const fa::runtime_error& error) {
    scfa::Warnf("Failure while running '/lua/ui/uimain.lua:ShowEscapeDialog': %s", error.what());
  }
  return false;
}

/**
 * Imports `uimain.lua`, resolves `UpdateDisconnectDialog`, and invokes the
 * callback with no parameters.
 */
bool moho::UI_UpdateDisconnectDialogCallback()
{
  CUIManager* const manager = g_UIManager;
  LuaPlus::LuaState* const state = manager != nullptr ? manager->mLuaState : nullptr;
  if (state == nullptr) {
    return true;
  }

  // A script error is logged and answers false (runtime_error).
  try {
    const LuaPlus::LuaObject uiMainModule = SCR_Import(state, "/lua/ui/uimain.lua");
    const LuaPlus::LuaObject updateDisconnectDialogObj = uiMainModule["UpdateDisconnectDialog"];
    LuaPlus::LuaFunction<void> updateDisconnectDialogFn(updateDisconnectDialogObj);
    updateDisconnectDialogFn();
    return true;
  } catch (const fa::runtime_error& error) {
    scfa::Warnf("Failure while running '/lua/ui/uimain.lua:UpdateDisconnectDialog': %s", error.what());
  }
  return false;
}

/**
 * Added in our engine implementation (issue #190): see the header.
 */
void moho::UI_NoteServerGameQuiet(
  const bool quiet
)
{
  CUIManager* const manager = g_UIManager;
  LuaPlus::LuaState* const state = manager != nullptr ? manager->mLuaState : nullptr;
  if (state == nullptr) {
    return;
  }
  try {
    const LuaPlus::LuaObject uiMainModule = SCR_Import(state, "/lua/ui/uimain.lua");
    const LuaPlus::LuaObject callback = uiMainModule["OnServerGameQuiet"];
    if (!callback.IsFunction()) {
      return;
    }
    LuaPlus::LuaFunction<void> function(callback);
    function(quiet);
  } catch (const fa::runtime_error& error) {
    scfa::Warnf("Error running '/lua/ui/uimain.lua:OnServerGameQuiet': %s", error.what());
  }
}

void moho::UI_NoteServerGameLost(
  const char* const why,
  const bool wayBack
)
{
  CUIManager* const manager = g_UIManager;
  LuaPlus::LuaState* const state = manager != nullptr ? manager->mLuaState : nullptr;
  if (state == nullptr) {
    return;
  }
  try {
    const LuaPlus::LuaObject uiMainModule = SCR_Import(state, "/lua/ui/uimain.lua");
    const LuaPlus::LuaObject callback = uiMainModule["OnServerGameLost"];
    if (!callback.IsFunction()) {
      return;
    }
    LuaPlus::LuaFunction<void> function(callback);
    function(why, wayBack);
  } catch (const fa::runtime_error& error) {
    scfa::Warnf("Error running '/lua/ui/uimain.lua:OnServerGameLost': %s", error.what());
  }
}

void moho::UI_NoteServerPlayerAway(
  const char* const name,
  const char* const what,
  const int seconds
)
{
  CUIManager* const manager = g_UIManager;
  LuaPlus::LuaState* const state = manager != nullptr ? manager->mLuaState : nullptr;
  if (state == nullptr) {
    return;
  }
  try {
    const LuaPlus::LuaObject uiMainModule = SCR_Import(state, "/lua/ui/uimain.lua");
    const LuaPlus::LuaObject callback = uiMainModule["OnServerPlayerAway"];
    if (!callback.IsFunction()) {
      return;
    }
    LuaPlus::LuaFunction<void> function(callback);
    function(name, what, seconds);
  } catch (const fa::runtime_error& error) {
    scfa::Warnf("Error running '/lua/ui/uimain.lua:OnServerPlayerAway': %s", error.what());
  }
}

void moho::UI_NoteServerFocusRefused(
  const int askedArmy,
  const int keptArmy
)
{
  CUIManager* const manager = g_UIManager;
  LuaPlus::LuaState* const state = manager != nullptr ? manager->mLuaState : nullptr;
  if (state == nullptr) {
    return;
  }
  try {
    const LuaPlus::LuaObject uiMainModule = SCR_Import(state, "/lua/ui/uimain.lua");
    const LuaPlus::LuaObject callback = uiMainModule["OnServerFocusRefused"];
    if (!callback.IsFunction()) {
      return;
    }
    LuaPlus::LuaFunction<void> function(callback);
    function(askedArmy + 1, keptArmy + 1);
  } catch (const fa::runtime_error& error) {
    scfa::Warnf("Error running '/lua/ui/uimain.lua:OnServerFocusRefused': %s", error.what());
  }
}

void moho::UI_NoteServerHostsDiffer(
  const char* const host,
  const char* const other
)
{
  CUIManager* const manager = g_UIManager;
  LuaPlus::LuaState* const state = manager != nullptr ? manager->mLuaState : nullptr;
  if (state == nullptr) {
    return;
  }
  try {
    const LuaPlus::LuaObject uiMainModule = SCR_Import(state, "/lua/ui/uimain.lua");
    const LuaPlus::LuaObject callback = uiMainModule["OnServerHostsDiffer"];
    if (!callback.IsFunction()) {
      return;
    }
    LuaPlus::LuaFunction<void> function(callback);
    function(host, other);
  } catch (const fa::runtime_error& error) {
    scfa::Warnf("Error running '/lua/ui/uimain.lua:OnServerHostsDiffer': %s", error.what());
  }
}

/**
 * Default-constructs `outCommandModeData`, imports `/lua/ui/game/commandmode.lua`, and calls `GetCommandMode()` through
 * the active UI manager Lua state.
 */
void moho::UI_GetCommandMode(
  UICommandModeData& outCommandModeData
)
{
  outCommandModeData.mMode.clear();
  outCommandModeData.mPayload = LuaPlus::LuaObject{};

  CUIManager* const manager = g_UIManager;
  LuaPlus::LuaState* const state = manager != nullptr ? manager->mLuaState : nullptr;
  if (state == nullptr) {
    return;
  }

  // A script error is logged and leaves the default mode (runtime_error).
  try {
    const LuaPlus::LuaObject commandModeModule = SCR_Import(state, "/lua/ui/game/commandmode.lua");
    const LuaPlus::LuaObject getCommandModeObj = commandModeModule["GetCommandMode"];
    LuaPlus::LuaFunction<LuaPlus::LuaObject> getCommandModeFn(getCommandModeObj);

    const LuaPlus::LuaObject result = getCommandModeFn();
    if (!result.IsTable()) {
      return;
    }

    const LuaPlus::LuaObject modeField = result[1];
    if (modeField.IsString()) {
      const char* const modeText = modeField.GetString();
      outCommandModeData.mMode = modeText != nullptr ? modeText : "";
    }

    const LuaPlus::LuaObject payloadField = result[2];
    if (payloadField.IsTable()) {
      outCommandModeData.mPayload = payloadField;
    }
  } catch (const fa::runtime_error& error) {
    scfa::Warnf("Failure while running '/lua/ui/game/commandmode.lua:GetCommandMode': %s", error.what());
  }
}

/**
 * Invokes `/lua/ui/game/commandmode.lua:StartCommandMode(modeName, payload)`.
 */
void moho::UI_StartCommandMode(
  const UICommandModeData& commandModeData
)
{
  CUIManager* const manager = g_UIManager;
  LuaPlus::LuaState* const state = manager != nullptr ? manager->mLuaState : nullptr;
  if (state == nullptr) {
    return;
  }

  try {
    const LuaPlus::LuaObject commandModeModule = SCR_Import(state, "/lua/ui/game/commandmode.lua");
    const LuaPlus::LuaObject startCommandModeObj = commandModeModule["StartCommandMode"];
    LuaPlus::LuaFunction<void> startCommandModeFn(startCommandModeObj);
    startCommandModeFn(commandModeData.mMode.c_str(), commandModeData.mPayload);
  } catch (const std::exception& exception) {
    scfa::Warnf(
      "Error running '/lua/ui/game/commandmode.lua:StartCommandMode':\n%s",
      exception.what() != nullptr ? exception.what() : ""
    );
  } catch (...) {
    scfa::Warnf("Error running '/lua/ui/game/commandmode.lua:StartCommandMode'.");
  }
}

/**
 * Invokes `/lua/ui/game/commandmode.lua:EndCommandMode()` through the active
 * UI Lua state.
 */
void moho::UI_EndCommandMode()
{
  CUIManager* const manager = g_UIManager;
  LuaPlus::LuaState* const state = manager != nullptr ? manager->mLuaState : nullptr;
  if (state == nullptr) {
    return;
  }

  try {
    const LuaPlus::LuaObject commandModeModule = SCR_Import(state, "/lua/ui/game/commandmode.lua");
    const LuaPlus::LuaObject endCommandModeObj = commandModeModule["EndCommandMode"];
    LuaPlus::LuaFunction<bool> endCommandModeFn(endCommandModeObj);
    (void)endCommandModeFn();
  } catch (const std::exception& exception) {
    scfa::Warnf(
      "Failure while running '/lua/ui/game/commandmode.lua:EndCommandMode': %s",
      exception.what() != nullptr ? exception.what() : ""
    );
  }
}

/**
 * Invokes `/lua/ui/uimain.lua:StartCursorText(x, y, text, color, duration, anchorToCursor)`.
 */
void moho::UI_StartCursorText(
  const SMauiMousePos& screenPos,
  const char* const text,
  const std::uint32_t colorValue,
  const float durationSeconds,
  const bool anchorToCursor
)
{
  CUIManager* const manager = g_UIManager;
  LuaPlus::LuaState* const state = manager != nullptr ? manager->mLuaState : nullptr;
  if (state == nullptr) {
    return;
  }

  try {
    const LuaPlus::LuaObject uiMainModule = SCR_Import(state, "/lua/ui/uimain.lua");
    const LuaPlus::LuaObject startCursorTextObj = uiMainModule["StartCursorText"];
    LuaPlus::LuaFunction<void> startCursorTextFn(startCursorTextObj);
    const LuaPlus::LuaObject encodedColor = SCR_EncodeColor(state, colorValue);
    const float pixels = UI_PixelsPerUnit(); // Lua places the text in units of the interface
    startCursorTextFn(
      screenPos.x / pixels,
      screenPos.y / pixels,
      text != nullptr ? text : "",
      encodedColor,
      durationSeconds,
      anchorToCursor
    );
  } catch (const std::exception& exception) {
    scfa::Warnf(
      "Error running '/lua/ui/uimain.lua:StartCursorText':\n%s", exception.what() != nullptr ? exception.what() : ""
    );
  } catch (...) {
    scfa::Warnf("Error running '/lua/ui/uimain.lua:StartCursorText'.");
  }
}

/**
 * Builds one Lua table from desync payload strings and invokes
 * `/lua/ui/uimain.lua:ShowDesyncDialog(sessionTick, payloadTable)`.
 */
void moho::UI_ShowDesyncDialog(
  const int sessionTick,
  const fa::vector<fa::string>& payloadLines
)
{
  try {
    CUIManager* const manager = g_UIManager;
    LuaPlus::LuaState* const state = manager != nullptr ? manager->mLuaState : nullptr;
    if (state == nullptr) {
      return;
    }

    LuaPlus::LuaObject payloadTable;
    payloadTable.AssignNewTable(state, 0, 0);

    const fa::string* const begin = payloadLines.begin();
    const fa::string* const end = payloadLines.end();
    if (begin != nullptr && end != nullptr) {
      int payloadIndex = 1;
      for (const fa::string* it = begin; it != end; ++it, ++payloadIndex) {
        payloadTable.SetString(payloadIndex, it->c_str() != nullptr ? it->c_str() : "");
      }
    }

    const LuaPlus::LuaObject uiMainModule = SCR_Import(state, "/lua/ui/uimain.lua");
    const LuaPlus::LuaObject showDesyncDialogObj = uiMainModule["ShowDesyncDialog"];
    if (!showDesyncDialogObj.IsFunction()) {
      showDesyncDialogObj.TypeError("call");
    }

    LuaPlus::LuaFunction<void> showDesyncDialogFn(showDesyncDialogObj);
    showDesyncDialogFn(sessionTick, payloadTable);
  } catch (const std::exception& exception) {
    scfa::Warnf(
      "Failure while running '/lua/ui/uimain.lua:ShowDesyncDialog': %s",
      exception.what() != nullptr ? exception.what() : ""
    );
  }
}

bool moho::UI_StartRejoinScreen()
{
  return StartUIMainEntry(UIS_splash, "StartRejoinScreen", [](const LuaPlus::LuaFunction<void>& entryPointFn) {
    entryPointFn();
  });
}

void moho::UI_UpdateRejoinScreen(
  const char* const stage,
  const float progress
)
{
  CUIManager* const manager = g_UIManager;
  LuaPlus::LuaState* const state = manager != nullptr ? manager->mLuaState : nullptr;
  if (state == nullptr) {
    return;
  }

  try {
    const LuaPlus::LuaObject uiMainModule = SCR_Import(state, "/lua/ui/uimain.lua");
    const LuaPlus::LuaObject updateRejoinScreenObj = uiMainModule["UpdateRejoinScreen"];
    LuaPlus::LuaFunction<void> updateRejoinScreenFn(updateRejoinScreenObj);
    updateRejoinScreenFn(stage, progress);
  } catch (const fa::runtime_error& error) {
    scfa::Warnf("Error running '/lua/ui/uimain.lua:UpdateRejoinScreen': %s", error.what());
  }
}

void moho::UI_UpdateLeavingScreen(
  const float seconds
)
{
  CUIManager* const manager = g_UIManager;
  LuaPlus::LuaState* const state = manager != nullptr ? manager->mLuaState : nullptr;
  if (state == nullptr) {
    return;
  }

  try {
    const LuaPlus::LuaObject module = SCR_Import(state, "/scfa/modules/lua/ui/game/leaving.lua");
    const LuaPlus::LuaObject updateObj = module["Update"];
    LuaPlus::LuaFunction<void> update(updateObj);
    update(seconds);
  } catch (const fa::runtime_error& error) {
    scfa::Warnf("Error running '/scfa/modules/lua/ui/game/leaving.lua:Update': %s", error.what());
  }
}
