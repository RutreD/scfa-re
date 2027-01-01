// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (dedicated-server plan WPL.4, WPR.11):
// CWldUiInterface, the user world's client-manager UI callbacks (console notices,
// chat to the UI Lua state, game-speed and bottleneck notes), and
// sCWldUiInterface, moved unchanged out of IClientMgrUIInterface.cpp, which keeps
// the interface's no-op defaults.
#include "moho/net/IClientMgrUIInterface.h"

#include <cstdint>
#include <exception>
#include <memory>
#include <string>

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/containers/String.h"
#include "lua/LuaObject.h"
#include "moho/client/Localization.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/console/CConCommand.h"
#include "moho/core/Thread.h"
#include "moho/net/CClientBase.h"
#include "moho/misc/SessionStartup.h"
#include "moho/net/LauncherLink.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/SimDriver.h"
#include "moho/ui/UiRuntimeTypes.h"

/**
 * Added in our engine implementation: helpers shared with the file these
 * functions came from.
 */
namespace
{
  /**
   * Async worker for the disconnect notice: localizes the "<LOC Engine0002>%s disconnected." message and console-prints
   * it with the disconnected client's nickname. Posted onto the main thread by CWldUiInterface::NoteDisconnect.
   */
  void ConPrintClientDisconnected(
    const fa::string& nickname
  )
  {
    const fa::string message = moho::Loc(moho::USER_GetLuaState(), "<LOC Engine0002>%s disconnected.");
    moho::CON_Printf("%s", moho::LocFormat(message.c_str(), {nickname.c_str()}).c_str());
  }

  /**
   * Added in our engine implementation: the CommandStreamCheck notice, posted by CWldUiInterface::NoteOrdersDiffer. It
   * goes to the console and, when the game's chat offers one (FAF's ChatController).
   */
  void ShowOrdersDifferNotice(
    const fa::string& text
  )
  {
    moho::CON_Printf("%s", text.c_str());

    LuaPlus::LuaState* const state = moho::USER_GetLuaState();
    if (state == nullptr) {
      return;
    }
    try {
      LuaPlus::LuaObject chat = moho::SCR_Import(state, "/lua/ui/game/chat/ChatController.lua");
      LuaPlus::LuaObject append = chat.IsTable() ? chat["AppendLocalSystemMessage"] : LuaPlus::LuaObject{};
      if (append.IsFunction()) {
        LuaPlus::LuaFunction callback(append);
        callback.Call_String(std::string(text.c_str()));
      }
    } catch (const std::exception& error) {
      scfa::Warnf("Could not show the order-check notice in chat: %s", error.what());
    }
  }
} // namespace

namespace moho
{
  CWldUiInterface sCWldUiInterface;

  /**
   * IClientMgrUIInterface::NoteDisconnect override: captures the disconnected client's nickname and posts the localized
   * console disconnect notice onto the main thread (so console output happens on the UI thread).
   */
  void CWldUiInterface::NoteDisconnect(
    const CClientBase* const client
  )
  {
    const fa::string nickname = client->GetNickname();
    THREAD_InvokeAsync([nickname]() {
      ConPrintClientDisconnected(nickname);
    }, 0u);
  }

  /**
   * Nothing: the game UI ignores eject requests (`ret 8`).
   */
  void CWldUiInterface::NoteEjectRequest(
    const CClientBase* const target,
    const CClientBase* const requester
  )
  {
    (void)target;
    (void)requester;
  }

  /**
   * IClientMgrUIInterface::ReceiveChat override: captures the sender's nickname and the received chat payload, then
   * posts the func_ReceiveChat decoder (which forwards to /lua/ui/game/gamemain.lua:ReceiveChat) onto the main thread.
   */
  void CWldUiInterface::ReceiveChat(
    const CClientBase* const sender,
    const scfa::MemBuffer<const char>& data
  )
  {
    const fa::string nickname = sender->GetNickname();
    THREAD_InvokeAsync([nickname, data]() {
      func_ReceiveChat(nickname, data);
    }, 0u);
  }

  /**
   * IClientMgrUIInterface::NoteGameSpeedChanged override for the game UI: posts the driver-gated game-speed-changed
   * notice, tagged with the requesting client's index (`IClient::mIndex`).
   */
  void CWldUiInterface::NoteGameSpeedChanged(
    const CClientBase* const client,
    const std::int32_t gameSpeed
  )
  {
    // `value<unsigned int>` in the bind_t RTTI: the index is bound unsigned.
    const auto clientIndex = static_cast<std::uint32_t>(client->GetIndex());
    THREAD_InvokeAsync([clientIndex, gameSpeed]() {
      UI_DriverNoteGameSpeedChanged(clientIndex, gameSpeed);
    }, 0u);
  }

  /**
   * Forwards one client-bottleneck snapshot to the launcher link reporting lane.
   */
  void CWldUiInterface::ReportBottleneck(
    const SClientBottleneckInfo& info
  )
  {
    LAUNCHLINK_ReportBottleneck(info);
  }

  /**
   * Forwards one bottleneck-cleared notification to the launcher link reporting lane.
   */
  void CWldUiInterface::ReportBottleneckCleared()
  {
    LAUNCHLINK_ReportBottleneckCleared();
  }

  /**
   * Added in our engine implementation (issue #275).
   */
  bool CWldUiInterface::NoteRejoinOffer(
    const fa::string& localSource,
    const fa::string& seats
  )
  {
    // Beats run while the map still loads. A launcher keeps the limit of its first offer.
    if (WLD_GetActiveSession() == nullptr) {
      return false;
    }
    // The lobby's options are in the main thread's Lua state.
    THREAD_InvokeAsync([localSource, seats]() {
      if (const CWldSession* const session = WLD_GetActiveSession(); session != nullptr) {
        LAUNCHLINK_ReportRejoinOffer(localSource, seats, SESSION_RejoinWaitSeconds(*session));
      }
    }, 0u);
    return true;
  }

  /**
   * Added in our engine implementation: posts the notice to the main thread, as
   * NoteDisconnect does.
   */
  void CWldUiInterface::NoteOrdersDiffer(
    const fa::string& sender,
    const fa::string& reporter,
    const bool selfReport,
    const bool stopped
  )
  {
    fa::string text = selfReport
      ? scfa::STR_Printf(
          "%s's orders reached you differently from what %s says it sent. Its desync reports are only logged.",
          sender.c_str(),
          sender.c_str()
        )
      : scfa::STR_Printf(
          "%s's orders reached players differently (seen in %s's acknowledgement). The game log has the details.",
          sender.c_str(),
          reporter.c_str()
        );
    if (stopped) {
      text = scfa::STR_Printf("%s The game has stopped to avoid a desync.", text.c_str());
    }
    THREAD_InvokeAsync([text]() {
      ShowOrdersDifferNotice(text);
    }, 0u);
  }

  /**
   * Forwards game-speed UI callback only while one active simulation driver
   * instance exists.
   */
  void UI_DriverNoteGameSpeedChanged(
    const std::int32_t slotZeroBased,
    const std::int32_t gameSpeed
  )
  {
    if (WLD_GetDriver() != nullptr) {
      UI_NoteGameSpeedChanged(slotZeroBased, gameSpeed);
    }
  }

} // namespace moho
