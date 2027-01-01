// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/misc/FileWriteExact.h"
#include "moho/misc/SessionStartup.h"
#include "moho/net/SessionSave.h"

#include <atomic>
#include <Windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <typeinfo>

#include <memory>
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/core/utils/Logging.h"
#include "moho/app/LauncherPaths.h"
#include "moho/client/Localization.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_String.h"
#include "moho/lua/SCR_ToLua.h"
#include "moho/misc/CSaveGameRequestImpl.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/misc/ReplaySource.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/misc/StringUtils.h"
#include "moho/net/NetConVars.h"
#include "moho/sim/CWldSessionLoaderImpl.h"
#include "moho/sim/ReplayTimeline.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/net/Common.h"
#include "moho/net/INetTCPSocket.h"
#include "moho/serialization/SaveGameFileHeader.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/UserArmy.h"
#include "moho/sim/WldSessionInfo.h"
#include "moho/ui/UiRuntimeTypes.h"
#include "lua/LuaTableIterator.h"
#include "platform/EnvNames.h"
#include "online/ReturnPlan.h"

#if SCFA_SERVER_MODE
#include "remote/client/RemoteClientManager.h"
#endif

/**
 * Added in our engine implementation: helpers shared with the file these
 * functions came from.
 */
namespace
{
  [[nodiscard]] moho::SSavedGameHeader BuildSavedGameHeader(
    const moho::CWldSession* const session
  )
  {
    moho::SSavedGameHeader header{};
    if (!session) {
      return header;
    }

    header.mMapName = session->mMapName;
    header.mFocusArmy = session->FocusArmy;

    header.mArmyInfo.resize(session->userArmies.size());
    for (std::size_t armyIndex = 0; armyIndex < session->userArmies.size(); ++armyIndex) {
      const moho::UserArmy* const userArmy = session->userArmies[armyIndex];
      if (userArmy != nullptr) {
        header.mArmyInfo[armyIndex].mPlayerName = userArmy->mPlayerName;
      }
    }

    header.mScenarioInfoText = moho::SCR_ToString(session->GetScenarioInfo());

    header.mLaunchInfo = session->mLaunchInfo;
    return header;
  }
  /**
   * `<save>.NEW`, and with a number behind it when this program has used that one before.
   */
  [[nodiscard]] fa::string MakeTempSavePath(
    const fa::string& basePath
  )
  {
    static std::atomic<unsigned> sSaves{0};
    const unsigned earlier = sSaves.fetch_add(1);
    return basePath + ".NEW" + (earlier == 0 ? fa::string() : fa::string(std::to_string(earlier).c_str()));
  }
} // namespace

namespace
{
  [[nodiscard]] const scfa::RRef& NullOwnerRef()
  {
    static const scfa::RRef kNullOwner{nullptr, nullptr};
    return kNullOwner;
  }

  [[nodiscard]] bool MatchesSavedGameIdentity(
    const moho::SSaveGameFileHeader& header
  )
  {
    return header.mGameIdPart1 == moho::APP_GetGameIdPart(0) && header.mGameIdPart2 == moho::APP_GetGameIdPart(1) &&
      header.mGameIdPart3 == moho::APP_GetGameIdPart(2) && header.mGameIdPart4 == moho::APP_GetGameIdPart(3);
  }

  using moho::ELinkStreamMode;

  constexpr std::uint8_t kInvalidSourceIndex = 255u;
  constexpr const char* kSessionSendChatMessageHelpText = "SessionSendChatMessage([client-or-clients,] message)";
  constexpr const char* kLaunchReplaySessionHelpText =
    "bool LaunchReplaySession(filename) - starts a replay of a given file, returns false if unable to launch";
  constexpr const char* kLaunchSinglePlayerSessionHelpText = "LaunchSinglePlayerSession(launchData)";
  constexpr const char* kLaunchSinglePlayerSessionBusyMessage =
    "Can't start a session while another one is starting or running.";
  constexpr const char* kNoActiveGameMessage = "GameSendChatMessage(): There is no active game.";
  constexpr const char* kInvalidClientIndexMessage =
    "Bad client index.  It must lie between 1 and %d inclusive, not %d.";
  constexpr const char* kInvalidClientSelectorMessage =
    "Bad value for client-or-clients.  It must be one integer or a table of integers.";
  constexpr const char* kChatEncodeFailureMessage = "Can't encode the message.";
  constexpr const char* kChatMessageTooLongMessage = "Message is too long.";
  constexpr const char* kInternalSaveGameHelpText = "InternalSaveGame";
  constexpr const char* kSessionGetCommandSourceNamesHelpText = "Return a table of  command sources.";
  constexpr const char* kLoadSavedGameHelpText = "bool LoadSavedGame(filename)";
  constexpr const char* kPrefetchSessionHelpText =
    "PrefetchSession(mapname, mods, hipri) -- start a background load with the given map and mods. "
    "If hipri is true, this will interrupt any previous loads in "
    "progress.";
  constexpr const char* kGetSessionClientsHelpText =
    "GetSessionClients() -- return a table of the various clients in the current session.";

  [[nodiscard]] LuaPlus::LuaState* ResolveBindingLuaState(
    lua_State* const luaContext
  ) noexcept
  {
    return luaContext ? luaContext->stateUserData : nullptr;
  }

  [[nodiscard]] scfa::RRef MakeSessionSaveDataRef(
    moho::SSessionSaveData* const saveData
  )
  {
    scfa::RRef out{};
    out.mObj = saveData;
    out.mType = scfa::RTypeOf<moho::SSessionSaveData>();
    return out;
  }

  /**
   * Reads one reflected `SSavedGameHeader` payload from a read archive lane
   * using the provided owner ref (or null-owner fallback).
   */
  [[nodiscard]] scfa::ReadArchive* ReadSavedGameHeaderPayload(
    scfa::ReadArchive* const archive,
    moho::SSavedGameHeader* const header,
    const scfa::RRef* const ownerRef
  )
  {
    if (archive == nullptr || header == nullptr) {
      return archive;
    }

    const scfa::RRef& effectiveOwner = ownerRef != nullptr ? *ownerRef : NullOwnerRef();
    archive->Read(moho::SSavedGameHeader::StaticGetClass(), header, effectiveOwner);
    return archive;
  }

  /**
   * Replaces one owned read-archive lane and destroys the previous instance
   * when the incoming pointer differs.
   */
  [[nodiscard]] scfa::ReadArchive* ReplaceReadArchiveLane(
    scfa::ReadArchive*& current,
    scfa::ReadArchive* const replacement
  )
  {
    if (current != replacement && current != nullptr) {
      delete current;
    }
    current = replacement;
    return current;
  }

} // namespace

namespace moho
{
  namespace
  {
    /**
     * Added in our engine implementation (issue #275): where a recording goes that has no file.
     */
    class CNoReplayFile final : public scfa::Stream
    {
    public:
      void VirtWrite(
        const char*,
        size_t
      ) override
      {}
    };
  } // namespace

  fa::string VCR_ReplayTarget(
    const scfa::StrArg name
  )
  {
    fa::vector<fa::string> savedReplayArgs{};
    if (CFG_GetArgOption("/savereplay", 1u, &savedReplayArgs)) {
      return FILE_SuggestedExt(savedReplayArgs[0].c_str(), USER_GetReplayExt().c_str());
    }
    fa::string replayDirectory{};
    // A name that already carries a separator is taken as a path and used
    // as-is; only a bare name goes under the per-profile replay directory.
    if (std::strchr(name, '/') == nullptr && std::strchr(name, '\\') == nullptr) {
      replayDirectory = USER_GetReplayDir() + OPTIONS_GetCurrentProfileName() + "\\";
      MakeFolder(replayDirectory.to_std());
    }
    return FILE_SuggestedExt((replayDirectory + name).c_str(), USER_GetReplayExt().c_str());
  }

  /**
   * Opens the replay sink for one session and writes the replay header, then hands the stream to the caller, which
   * passes it into `SIM_CreateDriver` so every dispatched command is mirrored into it.
   */
  fa::auto_ptr<scfa::Stream> VCR_CreateReplay(
    SWldSessionInfo& sessionInfo,
    const scfa::StrArg name,
    CMatchStart& matchStart
  )
  {
    sessionInfo.mIsBeingRecorded = false;
    LaunchInfoBase* const launchInfoBase = sessionInfo.mReplayWanted ? sessionInfo.mLaunchInfo.get() : nullptr;
    LaunchInfoNew* const launchInfo = launchInfoBase != nullptr ? launchInfoBase->GetNew() : nullptr;
    if (launchInfo == nullptr) {
      return fa::auto_ptr<scfa::Stream>(nullptr);
    }

    std::unique_ptr<scfa::Stream> replayStream;
    std::shared_ptr<SMatchRecording> recording; // Added in our engine implementation (issue #1473): for Save Replay
    try { // Added in our engine implementation: without a folder for it the game isn't recorded, but it is played
      const fa::string replayPath = VCR_ReplayTarget(name);
      replayStream = moho::VCR_OpenLinkStreamURI(replayPath.c_str(), ELinkStreamMode::Write);
      if (replayStream != nullptr) {
        scfa::Logf("Writing replay to \"%s\"", replayPath.c_str());
        recording = REPLAY_Recording(replayPath.c_str());
      } else {
        // Two clients sharing one profile both target LastGame; the second open
        // fails and that client simply does not record.
        scfa::Logf("Can\'t create the replay file \"%s\"", replayPath.c_str());
      }
    } catch (const std::runtime_error& error) {
      scfa::Warnf("This game is not recorded: %s", error.what());
    }
    fa::auto_ptr<scfa::Stream> replay(
      VCR_BeginReplay(std::move(replayStream), std::move(recording), sessionInfo, matchStart).release()
    );
    sessionInfo.mIsBeingRecorded = replay.get() != nullptr;
    return replay;
  }

  std::unique_ptr<scfa::Stream> VCR_BeginReplay(
    std::unique_ptr<scfa::Stream> sink,
    std::shared_ptr<SMatchRecording> recording,
    const SWldSessionInfo& sessionInfo,
    CMatchStart& matchStart
  )
  {
    // A player who comes back gets the match from the others' recordings (issue #275), and a save takes its replay from
    // there (issue #608), so such a match is kept in memory, file or not.
    const bool canBeSaved = sessionInfo.mIsMultiplayer && net_SessionSave != 0;
    const bool inMemory = canBeSaved || (sessionInfo.mIsMultiplayer && net_RejoinAccept != 0);
    const bool opened = sink != nullptr;
    if (!opened && !inMemory) {
      return nullptr;
    }
    // The header, or a restored game's saved replay so far.
    std::unique_ptr<scfa::Stream> replay = SESSIONSAVE_BeginRecording(
      opened ? REPLAY_WatchRecording(std::move(sink), recording) : std::make_unique<CNoReplayFile>(),
      sessionInfo,
      canBeSaved
    );
    if (replay == nullptr) {
      return nullptr;
    }
    if (!opened || (recording != nullptr && recording->state == ERecordingState::Failed)) {
      if (!inMemory) {
        return nullptr;
      }
      scfa::Logf("The match is recorded in memory only, for its saves and for a player who comes back");
      recording.reset();
    }
    matchStart.SetRecording(std::move(recording));
    return replay;
  }

  /**
   * Seeds one local command source, applies it to all army launch source sets, and binds a one-client local
   * client-manager lane for single-player startup. `WLD_SetupSessionInfo` and `WLD_SetupRestart` both use it.
   */
  void SetupSinglePlayerCommandSourceLane(
    SWldSessionInfo& sessionInfo,
    const char* playerName
  )
  {
    auto* const launchInfo = sessionInfo.mLaunchInfo.get();
    if (launchInfo == nullptr) {
      return;
    }

    const char* const localPlayerName = playerName != nullptr ? playerName : "";

    SSTICommandSource localCommandSource{};
    localCommandSource.mIndex = 0u;
    localCommandSource.mName = localPlayerName;
    localCommandSource.mTimeouts = -1;
    AppendSSTICommandSource(launchInfo->mCommandSources.mSrcs, localCommandSource);

    sessionInfo.mSourceId = 0u;

    BVIntSet localSourceSet{};
    (void)localSourceSet.Add(0u);
    for (ArmyLaunchInfo& armySourceInfo : launchInfo->mArmyLaunchInfo) {
      armySourceInfo.mUnitSources = localSourceSet;
    }

    IClientManager* const createdManager = CLIENT_CreateClientManager(1u, nullptr, 0, true);
    if (createdManager != sessionInfo.mClientManager && sessionInfo.mClientManager != nullptr) {
      delete sessionInfo.mClientManager;
    }
    sessionInfo.mClientManager = createdManager;

    if (sessionInfo.mClientManager != nullptr) {
      sessionInfo.mClientManager->CreateLocalClient(localPlayerName, 0, 0, sessionInfo.mSourceId);
    }
  }

  fa::auto_ptr<SWldSessionInfo> WLD_SetupRestart(
    const CWldSession& session
  )
  {
    fa::auto_ptr<SWldSessionInfo> sessionInfo(new SWldSessionInfo());
    sessionInfo->mMapName = session.mMapName;
    sessionInfo->mLaunchInfo = session.mLaunchInfo;
    sessionInfo->mReplayWanted = session.ReplayWanted;
    sessionInfo->mIsReplay = false;
    sessionInfo->mIsMultiplayer = false;
    sessionInfo->mClientManager = nullptr;
    sessionInfo->mSourceId = kInvalidSourceIndex;

    // A session without a local source would read past the vector.
    const std::size_t localSourceIndex = static_cast<std::uint32_t>(session.ourCmdSource);
    const char* const localName =
      localSourceIndex < session.cmdSources.size() ? session.cmdSources[localSourceIndex].mName.c_str() : "";
    SetupSinglePlayerCommandSourceLane(*sessionInfo, localName);
    return sessionInfo;
  }

  bool gSessionCheats = false; // Added in our engine implementation, SessionStartup.h

  /**
   * Builds one single-player session bootstrap payload from Lua launch data.
   */
  fa::auto_ptr<SWldSessionInfo> WLD_SetupSessionInfo(
    const LuaPlus::LuaObject& launchData
  )
  {
    std::shared_ptr<LaunchInfoNew> launchInfo(new LaunchInfoNew());
    launchInfo->mCommandSources.mOriginalSource = 0;
    launchInfo->mCheatsEnabled = gSessionCheats || USER_DebugFacilitiesEnabled();

    const LuaPlus::LuaObject scenarioInfo = launchData["scenarioInfo"];
    // Added in our engine implementation (experimental flow-field pathing): a single-player game plays with
    // the player's choice, and its options say so, as a lobby's do (CMatchLobby::LaunchGame), so its replay
    // plays with it too.
    if (SCFA_FlowFieldWanted()) {
      LuaPlus::LuaObject options = scenarioInfo["Options"];
      if (options.IsTable()) {
        options.SetBoolean(kScfaFlowFieldOption, true);
      }
    }
    // Added in our engine implementation (#712): it names its sim fixes too, so its replay plays with them.
    {
      LuaPlus::LuaObject options = scenarioInfo["Options"];
      SCFA_RecordSimFixes(options);
    }
    launchInfo->mScenarioInfo = SCR_ToString(scenarioInfo);
    launchInfo->mGameMods = SCR_ToString(launchData["scenarioMods"]);

    {
      LuaPlus::LuaObject teamInfo = launchData["teamInfo"];
      LuaPlus::LuaTableIterator teamIterator(&teamInfo, 1);
      while (!teamIterator.m_isDone) {
        moho::AppendArmyLaunchInfo(launchInfo->mArmyLaunchInfo, ArmyLaunchInfo{});
        launchInfo->mStrVec.push_back(SCR_ToString(teamIterator.GetValue()));
        teamIterator.Next();
      }
    }

    {
      const LuaPlus::LuaObject randomSeed = launchData["RandomSeed"];
      if (randomSeed.IsNil()) {
        launchInfo->mInitSeed = static_cast<std::int32_t>(scfa::time::GetSystemTimer().ElapsedCycles());
      } else {
        launchInfo->mInitSeed = randomSeed.GetInteger();
      }
    }

    fa::auto_ptr<SWldSessionInfo> sessionInfo(new SWldSessionInfo());
    const char* const mapName = scenarioInfo["map"].GetString();
    sessionInfo->mMapName = mapName != nullptr ? mapName : "";
    sessionInfo->mLaunchInfo = std::static_pointer_cast<LaunchInfoBase>(launchInfo);
    sessionInfo->mReplayWanted = launchData["createReplay"].GetBoolean();
    sessionInfo->mIsReplay = false;
    sessionInfo->mIsMultiplayer = false;
    sessionInfo->mClientManager = nullptr;
    sessionInfo->mSourceId = kInvalidSourceIndex;

    const char* const playerName = launchData["playerName"].GetString();
    SetupSinglePlayerCommandSourceLane(*sessionInfo, playerName);
    return sessionInfo;
  }

  /**
   * Lua C callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_LaunchReplaySessionL`.
   */
  int cfunc_LaunchReplaySession(
    lua_State* const luaContext
  )
  {
    return cfunc_LaunchReplaySessionL(ResolveBindingLuaState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for `LaunchReplaySession`.
   */
  CScrLuaInitForm* func_LaunchReplaySession_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      "LaunchReplaySession",
      &moho::cfunc_LaunchReplaySession,
      nullptr,
      "<global>",
      kLaunchReplaySessionHelpText
    );
    return &binder;
  }

  /**
   * Validates one replay filename arg, builds replay session info, starts
   * world-session begin flow on success, and returns one boolean status.
   */
  int cfunc_LaunchReplaySessionL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kLaunchReplaySessionHelpText);

    LuaPlus::LuaStackObject filenameArg(state, 1);
    const char* replayFilename = lua_tostring(state->m_state, 1);
    if (replayFilename == nullptr) {
      LuaPlus::LuaStackObject::TypeError(&filenameArg, "string");
      replayFilename = "";
    }

    fa::auto_ptr<SWldSessionInfo> sessionInfo = REPLAY_SetupViewerSession(replayFilename, nullptr);
    const bool launchStarted = sessionInfo.get() != nullptr;
    if (launchStarted) {
      WLD_BeginSession(sessionInfo);
    }

    lua_pushboolean(state->m_state, launchStarted ? 1 : 0);
    return 1;
  }

  /**
   * Lua C callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_LaunchSinglePlayerSessionL`.
   */
  int cfunc_LaunchSinglePlayerSession(
    lua_State* const luaContext
  )
  {
    return cfunc_LaunchSinglePlayerSessionL(ResolveBindingLuaState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for `LaunchSinglePlayerSession`.
   */
  CScrLuaInitForm* func_LaunchSinglePlayerSession_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      "LaunchSinglePlayerSession",
      &moho::cfunc_LaunchSinglePlayerSession,
      nullptr,
      "<global>",
      "LaunchSinglePlayerSession(sessionInfo) -- launch a new single player session."
    );
    return &binder;
  }

  /**
   * Validates one launch payload from Lua, rejects launches while world-frame startup/runtime is active, builds
   * single-player session info, and starts world-session begin flow.
   */
  int cfunc_LaunchSinglePlayerSessionL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kLaunchSinglePlayerSessionHelpText);

    if (WLD_GetFrameAction() != EWldFrameAction::Inactive) {
      LuaPlus::LuaState::Error(state, kLaunchSinglePlayerSessionBusyMessage);
    }

    const LuaPlus::LuaObject launchData(LuaPlus::LuaStackObject(state, 1));
    fa::auto_ptr<SWldSessionInfo> sessionInfo = WLD_SetupSessionInfo(launchData);
    WLD_BeginSession(sessionInfo);
    return 0;
  }

  /**
   * Lua C callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_SessionSendChatMessageL`.
   */
  int cfunc_SessionSendChatMessage(
    lua_State* const luaContext
  )
  {
    return cfunc_SessionSendChatMessageL(ResolveBindingLuaState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for `SessionSendChatMessage`.
   */
  CScrLuaInitForm* func_SessionSendChatMessage_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      "SessionSendChatMessage",
      &moho::cfunc_SessionSendChatMessage,
      nullptr,
      "<global>",
      kSessionSendChatMessageHelpText
    );
    return &binder;
  }

  /**
   * Validates optional chat recipient selector(s), serializes one Lua message payload to byte-stream form, enforces
   * length cap, and broadcasts to the selected network clients.
   */
  int cfunc_SessionSendChatMessageL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 1 || argumentCount > 2) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kSessionSendChatMessageHelpText, 1, 2, argumentCount
      );
    }

    ISTIDriver* const activeDriver = WLD_GetDriver();
    if (activeDriver == nullptr) {
      LuaPlus::LuaState::Error(state, kNoActiveGameMessage);
      return 0;
    }

    CClientManagerImpl* const clientManager = activeDriver->GetClientManager();
    if (clientManager == nullptr) {
      LuaPlus::LuaState::Error(state, kNoActiveGameMessage);
      return 0;
    }

    const int clientCount = static_cast<int>(clientManager->NumberOfClients());
    int selectedClientMask = 0;

    if (argumentCount <= 1) {
      selectedClientMask = (1 << clientCount) - 1;
    } else {
      const int clientSelectorType = lua_type(rawState, 1);
      if (clientSelectorType == LUA_TNUMBER) {
        const LuaPlus::LuaStackObject selectorArg(state, 1);
        const int clientIndex = selectorArg.GetInteger();
        if (clientIndex < 1 || clientIndex > clientCount) {
          LuaPlus::LuaState::Error(state, kInvalidClientIndexMessage, clientCount, clientIndex);
        }
        selectedClientMask = (1 << (clientIndex - 1));
      } else if (clientSelectorType == LUA_TTABLE) {
        const LuaPlus::LuaStackObject selectorArg(state, 1);
        LuaPlus::LuaObject selectorObject(selectorArg);
        LuaPlus::LuaTableIterator selectorIt(&selectorObject, 1);
        while (!selectorIt.m_isDone) {
          LuaPlus::LuaObject& selectorValue = selectorIt.GetValue();
          if (!selectorValue.IsNumber()) {
            LuaPlus::LuaState::Error(state, kInvalidClientSelectorMessage);
          }

          const int clientIndex = selectorValue.GetInteger();
          if (clientIndex < 1 || clientIndex > clientCount) {
            LuaPlus::LuaState::Error(state, kInvalidClientIndexMessage, clientCount, clientIndex);
          }

          selectedClientMask |= (1 << (clientIndex - 1));
          selectorIt.Next();
        }
      } else {
        LuaPlus::LuaState::Error(state, kInvalidClientSelectorMessage);
      }
    }

    scfa::MemBufferStream messageStream(256u);
    const LuaPlus::LuaStackObject messageArg(state, lua_gettop(rawState));
    LuaPlus::LuaObject messageObject(messageArg);
    if (!const_cast<LuaPlus::LuaObject&>(messageObject).ToByteStream(messageStream)) {
      LuaPlus::LuaState::Error(state, kChatEncodeFailureMessage);
    }

    const std::size_t encodedSize = messageStream.BytesWritten();
    if (encodedSize > 0x400u) {
      LuaPlus::LuaState::Error(state, kChatMessageTooLongMessage);
    }

    const scfa::MemBuffer<const char> encodedMessage = scfa::CopyMemBuffer(messageStream.mWriteStart, encodedSize);
    for (int clientIndex = 0; clientIndex < clientCount; ++clientIndex) {
      if ((selectedClientMask & (1 << clientIndex)) == 0) {
        continue;
      }

      IClient* const client = clientManager->GetClient(clientIndex);
      if (client != nullptr) {
        client->ReceiveChat(encodedMessage);
      }
    }

    return 0;
  }

  /**
   * Lua C callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_SessionGetCommandSourceNamesL`.
   */
  int cfunc_SessionGetCommandSourceNames(
    lua_State* const luaContext
  )
  {
    return cfunc_SessionGetCommandSourceNamesL(ResolveBindingLuaState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for
   * `SessionGetCommandSourceNames`.
   */
  CScrLuaInitForm* func_SessionGetCommandSourceNames_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      "SessionGetCommandSourceNames",
      &moho::cfunc_SessionGetCommandSourceNames,
      nullptr,
      "<global>",
      kSessionGetCommandSourceNamesHelpText
    );
    return &binder;
  }

  /**
   * Builds and returns a Lua table of active session command-source names.
   */
  int cfunc_SessionGetCommandSourceNamesL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 0, kSessionGetCommandSourceNamesHelpText);

    CWldSession* const session = WLD_GetActiveSession();
    if (session == nullptr) {
      LuaPlus::LuaState::Error(state, "SessionGetCommandSourceNames(): there is no active session.");
    }

    LuaPlus::LuaObject commandSources{};
    commandSources.AssignNewTable(state, 0, 0);
    for (std::size_t sourceIndex = 0; sourceIndex < session->cmdSources.size(); ++sourceIndex) {
      const int luaIndex = static_cast<int>(sourceIndex + 1u);
      commandSources.SetString(luaIndex, session->cmdSources[sourceIndex].mName.c_str());
    }

    commandSources.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_LoadSavedGameL`.
   */
  int cfunc_LoadSavedGame(
    lua_State* const luaContext
  )
  {
    return cfunc_LoadSavedGameL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses one `(filename)` argument, builds a `CSavedGame`, and creates the
   * single-player session info, schedules loading, and returns status/error results.
   */
  int cfunc_LoadSavedGameL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kLoadSavedGameHelpText);

    LuaPlus::LuaStackObject filenameArg(state, 1);
    const char* const filename = lua_tostring(rawState, 1);
    if (filename == nullptr) {
      LuaPlus::LuaStackObject::TypeError(&filenameArg, "string");
    }

    try {
      fa::auto_ptr<SWldSessionInfo> sessionInfo;
      {
        CSavedGame savedGame(filename);
        sessionInfo = savedGame.CreateSinglePlayerSessionInfo();
      }
      WLD_BeginSession(sessionInfo);
      lua_pushboolean(rawState, 1);
      return 1;
    } catch (const SaveLoadError& error) {
      scfa::Warnf("Loading savegame \"%s\" errors: %s", filename, error.what());
      lua_pushboolean(rawState, 0);
      lua_pushstring(rawState, error.GetRawMessage().c_str());
      return 2;
    } catch (const std::exception& error) {
      scfa::Warnf("Loading savegame \"%s\" errors: %s", filename, error.what());
      lua_pushboolean(rawState, 0);
      lua_pushstring(rawState, "InternalError");
      lua_pushstring(rawState, error.what());
      return 3;
    }
  }

  /**
   * Publishes the global Lua binder definition for `LoadSavedGame`.
   */
  CScrLuaInitForm* func_LoadSavedGame_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      "LoadSavedGame",
      &moho::cfunc_LoadSavedGame,
      nullptr,
      "<global>",
      kLoadSavedGameHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_PrefetchSessionL`.
   */
  int cfunc_PrefetchSession(
    lua_State* const luaContext
  )
  {
    return cfunc_PrefetchSessionL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `(mapname, mods, hipri)` and starts a background scenario load by resolving the world-session loader and
   * requesting its scenario info for the given map and mods.
   */
  int cfunc_PrefetchSessionL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 3, kPrefetchSessionHelpText);

    LuaPlus::LuaStackObject mapNameArg(state, 1);
    const char* const mapName = lua_tostring(rawState, 1);
    if (mapName == nullptr) {
      LuaPlus::LuaStackObject::TypeError(&mapNameArg, "string");
    }

    LuaPlus::LuaObject modsObject(LuaPlus::LuaStackObject(state, 2));
    fa::string gameMods = SCR_ToString(modsObject);

    LuaPlus::LuaStackObject highPriorityArg(state, 3);
    const bool highPriority = highPriorityArg.GetBoolean();

    // Added in our engine implementation (issue #779): the sim-speed probe's loader shares the load's process-wide
    // state, so it stops before the lobby's map load begins.
    if (gStopBackgroundSim != nullptr) {
      gStopBackgroundSim();
    }
    CWldSessionLoaderImpl* const loader = GetWldSessionLoader();
    (void)loader->GetScenarioInfo(mapName, &gameMods, highPriority);
    return 0;
  }

  /**
   * Publishes the global Lua binder definition for `PrefetchSession`.
   */
  CScrLuaInitForm* func_PrefetchSession_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      "PrefetchSession",
      &moho::cfunc_PrefetchSession,
      nullptr,
      "<global>",
      kPrefetchSessionHelpText
    );
    return &binder;
  }

  /**
   * Publishes the global Lua binder definition for `GetSessionClients`.
   */
  CScrLuaInitForm* func_GetSessionClients_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      "GetSessionClients",
      &moho::cfunc_GetSessionClients,
      nullptr,
      "<global>",
      kGetSessionClientsHelpText
    );
    return &binder;
  }

  /**
   * Lua C callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_GetSessionClientsL`.
   */
  int cfunc_GetSessionClients(
    lua_State* const luaContext
  )
  {
    return cfunc_GetSessionClientsL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Enumerates every client in the active session and returns a Lua table of per-client records (name, uid, connected,
   * ping, quiet, local, ready, maxSP, authorizedCommandSources, ejectedBy). Returns nil when no simulation driver is
   * active.
   */
  int cfunc_GetSessionClientsL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 0, kGetSessionClientsHelpText);

    LuaPlus::LuaObject clientsTable{};

    ISTIDriver* const activeDriver = WLD_GetDriver();
    if (activeDriver == nullptr) {
      clientsTable.AssignNil(state);
      clientsTable.PushStack(state);
      return 1;
    }

    clientsTable.AssignNewTable(state, 0, 0);

    CClientManagerImpl* const clientManager = activeDriver->GetClientManager();
    IClient* const localClient = clientManager->GetLocalClient();
    const std::size_t clientCount = clientManager->NumberOfClients();

    for (std::size_t clientIndex = 0; clientIndex < clientCount; ++clientIndex) {
      auto* const client = static_cast<CClientBase*>(clientManager->GetClient(static_cast<int>(clientIndex)));
      if (client == nullptr) {
        continue; // Added in our engine implementation: a server session's roster has no client in a slot nobody holds
      }

      LuaPlus::LuaObject clientEntry{};
      clientEntry.AssignNewTable(state, 0, 0);

      clientEntry.SetInteger("maxSP", client->mSimRate);
      clientEntry.SetString("name", client->GetNickname().c_str());
      clientEntry.SetString("uid", scfa::STR_Printf("%u", client->GetOwnerId()).c_str());
      clientEntry.SetBoolean("connected", client->NoEjectionPending());
      clientEntry.SetNumber("ping", client->GetStatusMetricA());
      clientEntry.SetNumber("quiet", client->GetStatusMetricB());
      clientEntry.SetBoolean("local", static_cast<IClient*>(client) == localClient);
      // Added in our engine implementation: whether this player's game has loaded, for the wait before the start. Nil
      // where that isn't known: a game that plays from views isn't told it of the others.
#if SCFA_SERVER_MODE
      const std::optional<bool> ready = scfa::remote::client::KnownReady(*client);
#else
      const std::optional<bool> ready = client->IsReady();
#endif
      if (ready) {
        clientEntry.SetBoolean("ready", *ready);
      }

      // Added in our engine implementation (issue #275): only while this client
      // takes its seat back. Once it is on its way back it isn't reported as quiet,
      // so FAF's Connectivity dialog doesn't open and auto-eject it; /scfa's hook of
      // that dialog shows a panel with the stage instead.
      {
        std::scoped_lock rejoinLock(clientManager->mLock);
        SRejoinStatus rejoin{};
        if (static_cast<IClient*>(client) != localClient) {
          rejoin = clientManager->mPeerFeatures->RejoinStatus(static_cast<int>(clientIndex));
        } else if (clientManager->mRejoinFeed != nullptr) {
          rejoin = clientManager->mRejoinFeed->Status();
        }
        // The link's loss is only noticed long after it goes quiet. This is when
        // FAF's dialog opens, so the panel says why from the same moment.
        constexpr float kQuietMilliseconds = 5000.0f;
        if (
          rejoin.stage == ERejoinStage::None && static_cast<IClient*>(client) != localClient &&
          static_cast<float>(client->GetStatusMetricB()) > kQuietMilliseconds &&
          clientManager->mPeerFeatures->CanComeBack(*clientManager, static_cast<int>(clientIndex))
        ) {
          rejoin.stage = ERejoinStage::Lost;
        }
        if (static_cast<IClient*>(client) != localClient) {
          // Every absence of this player in the match, for the longest wait the lobby set.
          const float away = clientManager->mPeerFeatures->NoteAway(
            static_cast<int>(clientIndex),
            rejoin.stage != ERejoinStage::None && rejoin.stage != ERejoinStage::Back,
            static_cast<float>(client->GetStatusMetricB()) / 1000.0f,
            std::chrono::steady_clock::now()
          );
          if (rejoin.stage != ERejoinStage::None) {
            clientEntry.SetNumber("awaySeconds", away);
          }
        }
        if (rejoin.stage != ERejoinStage::None) {
          clientEntry.SetString("rejoinStage", RejoinStageName(rejoin.stage));
          if (rejoin.progress >= 0.0f) {
            clientEntry.SetNumber("rejoinProgress", rejoin.progress);
          }
          if (rejoin.stage != ERejoinStage::Lost) {
            clientEntry.SetNumber("quiet", 0.0f);
            if (static_cast<IClient*>(client) != localClient) {
              clientEntry.SetNumber(
                "rejoinSilent", clientManager->mPeerFeatures->RejoinSilenceSeconds(static_cast<int>(clientIndex))
              );
            }
          }
        }
      }

      LuaPlus::LuaObject commandSources{};
      commandSources.AssignNewTable(state, 0, 0);
      int commandSourceKey = 1;
      BVIntSet* const validSources = client->GetValidCommandSources();
      for (unsigned int value = validSources->GetNext(~0u); value != validSources->Max();
           value = validSources->GetNext(value)) {
        commandSources.SetInteger(commandSourceKey++, static_cast<int>(value + 1u));
      }
      clientEntry.SetObject("authorizedCommandSources", commandSources);

      fa::vector<const CClientBase*> ejecters;
      client->CollectEjecters(ejecters);

      LuaPlus::LuaObject ejectedByTable{};
      ejectedByTable.AssignNewTable(state, 0, 0);
      for (std::size_t ejecterIndex = 0; ejecterIndex < ejecters.size(); ++ejecterIndex) {
        ejectedByTable.SetInteger(static_cast<int>(ejecterIndex + 1), ejecters[ejecterIndex]->GetIndex() + 1);
      }
      clientEntry.SetObject("ejectedBy", ejectedByTable);

      clientsTable.SetObject(static_cast<int>(clientIndex + 1), clientEntry);
    }

    clientsTable.PushStack(state);
    return 1;
  }

  /**
   * Lua C callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_InternalSaveGameL`.
   */
  int cfunc_InternalSaveGame(
    lua_State* const luaContext
  )
  {
    return cfunc_InternalSaveGameL(ResolveBindingLuaState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for `InternalSaveGame`.
   */
  CScrLuaInitForm* func_InternalSaveGame_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      "InternalSaveGame",
      &moho::cfunc_InternalSaveGame,
      nullptr,
      "<global>",
      "InternalSaveGame(filename, friendlyname, oncompletion) -- save the current session."
    );
    return &binder;
  }

  /**
   * Validates one save request payload from Lua, seeds `CSaveGameRequestImpl` archive lanes with shared
   * `SSessionSaveData`, and queues request dispatch on the active sim driver.
   */
  int cfunc_InternalSaveGameL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 3, kInternalSaveGameHelpText);

    const LuaPlus::LuaStackObject savePathArg(state, 1);
    const char* const savePath = lua_tostring(rawState, 1);
    if (savePath == nullptr) {
      savePathArg.TypeError("string");
    }

    ISTIDriver* const driver = WLD_GetDriver();
    if (driver == nullptr) {
      LuaPlus::LuaState::Error(state, "There is no session to save!");
    }

    const LuaPlus::LuaStackObject sessionNameArg(state, 2);
    const char* const sessionName = lua_tostring(rawState, 2);
    if (sessionName == nullptr) {
      sessionNameArg.TypeError("string");
    }

    const LuaPlus::LuaStackObject completionArg(state, 3);
    const LuaPlus::LuaObject completionCallback(completionArg);

    // Changed in our engine implementation: a file that can't be written fails as one that fails later does. As an
    // error of this function it left the dialog of the save on the screen, which only the callback takes away.
    std::unique_ptr<CSaveGameRequestImpl> request;
    try {
      MakeFolder(USER_GetSaveGameDir().to_std());
      MakeFolder(FILE_Dir(savePath).to_std());
      request = std::make_unique<CSaveGameRequestImpl>(savePath, sessionName, completionCallback);

      CWldSession* const session = WLD_GetActiveSession();
      const std::shared_ptr<SSessionSaveData> saveData =
        session != nullptr ? session->GetSaveData() : std::shared_ptr<SSessionSaveData>{};

      scfa::WriteArchive* const archive = request->GetArchive();
      scfa::WriteRawPointer(
        archive, MakeSessionSaveDataRef(saveData.get()), scfa::TrackedPointerState::Shared, NullOwnerRef()
      );
      archive->EndSection(false);
    } catch (const std::exception& error) {
      scfa::Warnf("SAVE: %s", error.what());
      LuaPlus::LuaFunction<void>{completionCallback}(false, fa::string(error.what()));
      return 0;
    }

    driver->RequestSaveGame(request.release());
    return 0;
  }

  /**
   * Opens and validates one saved-game file and loads its header archive lane.
   */
  CSavedGame::CSavedGame(
    const scfa::StrArg filename
  )
    : mFilename(filename != nullptr ? filename : "")
    , mReader(nullptr)
    , mHeader()
  {
    const std::wstring widePath = scfa::STR_Utf8ToWide(mFilename.c_str());
    std::FILE* rawFile = nullptr;
    if (_wfopen_s(&rawFile, widePath.c_str(), L"rb") != 0) {
      rawFile = nullptr;
    }
    std::shared_ptr<std::FILE> file(rawFile, moho::SFileStarCloser{});
    if (!file.get()) {
      throw SaveLoadError("CantOpen");
    }

    SSaveGameFileHeader fileHeader{};
    if (
      std::fread(&fileHeader, sizeof(fileHeader), 1, file.get()) != 1 ||
      fileHeader.mMagic != kSaveGameFileHeaderMagic || fileHeader.mVersion != kSaveGameFileHeaderVersion ||
      !MatchesSavedGameIdentity(fileHeader)
    ) {
      throw SaveLoadError("InvalidFormat");
    }

    (void)ReplaceReadArchiveLane(mReader, scfa::CreateBinaryReadArchive(file));
    (void)ReadSavedGameHeaderPayload(mReader, &mHeader, nullptr);
    mReader->EndSection(false);
    if (mHeader.mVersion != 20) {
      throw SaveLoadError("WrongVersion");
    }
  }

  /**
   * Releases the loaded read-archive lane and header-owned fields.
   */
  CSavedGame::~CSavedGame()
  {
    delete mReader;
    mReader = nullptr;
  }

  /**
   * Builds one single-player `SWldSessionInfo` from loaded save payload.
   */
  fa::auto_ptr<SWldSessionInfo> CSavedGame::CreateSinglePlayerSessionInfo()
  {
    std::shared_ptr<LaunchInfoLoad> launchInfo(new LaunchInfoLoad());
    mReader->ReadPointerShared(&launchInfo->mLoadSessionData, &NullOwnerRef());
    mReader->EndSection(false);

    std::int32_t focusArmyIndex = mHeader.mFocusArmy;
    if (focusArmyIndex < 0) {
      focusArmyIndex = 0;
    }
    if (static_cast<std::size_t>(focusArmyIndex) >= mHeader.mArmyInfo.size()) {
      throw SaveLoadError("InvalidFormat");
    }

    const fa::string localArmyName = mHeader.mArmyInfo[static_cast<std::size_t>(focusArmyIndex)].mPlayerName;

    launchInfo->mCommandSources.mSrcs.clear();
    SSTICommandSource source{};
    source.mIndex = 0;
    source.mName = localArmyName;
    source.mTimeouts = -1;
    moho::AppendSSTICommandSource(launchInfo->mCommandSources.mSrcs, source);

    launchInfo->mArmyLaunchInfo.clear();
    launchInfo->mArmyLaunchInfo.reserve(mHeader.mArmyInfo.size());
    for (std::size_t armyIndex = 0; armyIndex < mHeader.mArmyInfo.size(); ++armyIndex) {
      ArmyLaunchInfo armySourceInfo{};
      (void)armySourceInfo.mUnitSources.Add(0);
      moho::AppendArmyLaunchInfo(launchInfo->mArmyLaunchInfo, armySourceInfo);
    }

    launchInfo->mCommandSources.mOriginalSource = mHeader.mFocusArmy;

    scfa::ReadArchive* const loadedArchive = mReader;
    mReader = nullptr;
    delete launchInfo->mReadArchive;
    launchInfo->mReadArchive = loadedArchive;

    launchInfo->mSharedLaunchInfo = mHeader.mLaunchInfo;
    launchInfo->mGameMods = launchInfo->mSharedLaunchInfo->mGameMods;
    launchInfo->mScenarioInfo = mHeader.mScenarioInfoText;
    launchInfo->mCheatsEnabled = USER_DebugFacilitiesEnabled();

    // Added in our engine implementation: refused here, where the load reports
    // failure, rather than when the session starts and nothing catches the
    // decode.
    if (!LaunchInfoStringsDecode(*launchInfo, {})) {
      throw SaveLoadError("InvalidFormat");
    }

    fa::auto_ptr<SWldSessionInfo> sessionInfo(new SWldSessionInfo());
    sessionInfo->mMapName = mHeader.mMapName;
    sessionInfo->mLaunchInfo = std::static_pointer_cast<LaunchInfoBase>(launchInfo);
    sessionInfo->mReplayWanted = false;
    sessionInfo->mIsReplay = false;
    sessionInfo->mIsMultiplayer = false;
    sessionInfo->mClientManager = CLIENT_CreateClientManager(1u, nullptr, 0, true);
    sessionInfo->mSourceId = kInvalidSourceIndex;

    if (sessionInfo->mClientManager != nullptr) {
      sessionInfo->mClientManager->CreateLocalClient(localArmyName.c_str(), 0, 0, 0u);
    }
    sessionInfo->mSourceId = 0u;

    return sessionInfo;
  }
} // namespace moho

namespace
{
  /**
   * Added in our engine implementation (plan WPL.4): the localised local-client name VCR_SetupReplaySession
   * (moho/misc/ReplaySessionSetup.cpp) asks for.
   */
  [[nodiscard]] fa::string LocalizedReplayLocalClientName()
  {
    return moho::Loc(moho::USER_GetLuaState(), "<LOC Engine0031>Local");
  }

  struct ReplayLocalClientNameRegistrar
  {
    ReplayLocalClientNameRegistrar()
    {
      moho::sReplayLocalClientName = &LocalizedReplayLocalClientName;
    }
  };

  const ReplayLocalClientNameRegistrar gReplayLocalClientNameRegistrar{};

  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct SessionStartupLuaFuncDefBootstrap
  {
    SessionStartupLuaFuncDefBootstrap()
    {
      (void)::moho::func_LaunchReplaySession_LuaFuncDef();
      (void)::moho::func_LaunchSinglePlayerSession_LuaFuncDef();
      (void)::moho::func_SessionSendChatMessage_LuaFuncDef();
      (void)::moho::func_SessionGetCommandSourceNames_LuaFuncDef();
      (void)::moho::func_LoadSavedGame_LuaFuncDef();
      (void)::moho::func_PrefetchSession_LuaFuncDef();
      (void)::moho::func_GetSessionClients_LuaFuncDef();
      (void)::moho::func_InternalSaveGame_LuaFuncDef();
    }
  };

  const SessionStartupLuaFuncDefBootstrap gSessionStartupLuaFuncDefBootstrap{};
} // namespace

namespace moho
{
  /**
   * Initializes one save request object, opens `<savePath>.NEW`, writes the
   * placeholder file header block, and serializes `SSavedGameHeader`.
   */
  SSavedGameHeader SESSION_BuildSavedGameHeader(
    CWldSession* const session
  )
  {
    return BuildSavedGameHeader(session);
  }

  namespace
  {
    /**
     * Added in our engine implementation (issue #575): the save module is linked by headless and the server too,
     * which have neither.
     */
    struct SSessionSaveHooks
    {
      SSessionSaveHooks()
      {
        gSessionSaveFolder = []() {
          // Test hook, unset for players: SCFA_SAVE_FOLDER keeps this game's multiplayer saves in that folder, so two
          // games on one PC (one account, one Documents folder) each have their own saves, as two players' PCs do.
          if (const char* const folder = std::getenv(SCFA_ENV("SAVE_FOLDER")); folder != nullptr && *folder != '\0') {
            std::string path = folder;
            if (path.back() != '\\' && path.back() != '/') {
              path.push_back('\\');
            }
            return path;
          }
          return std::string(USER_GetSaveGameDir().c_str());
        };
        gSessionSaveWorld = [](SSessionSaveWorld& out) {
          ISTIDriver* const driver = WLD_GetDriver();
          CWldSession* const session = WLD_GetActiveSession();
          if (driver == nullptr || session == nullptr) {
            return false;
          }
          out.driver = dynamic_cast<CSimDriver*>(driver);
          out.manager = driver->GetClientManager();
          // A multiplayer session keeps no launch info of its own; the driver
          // has it.
          std::shared_ptr<LaunchInfoBase> launch = session->mLaunchInfo;
          if (launch == nullptr && out.driver != nullptr) {
            launch = out.driver->GetLaunchInfo();
          }
          launch = SESSIONSAVE_LaunchToKeep(launch);
          out.launch = launch.get();
          out.map = session->mMapName.c_str();
          const std::size_t sources = out.launch != nullptr ? out.launch->mCommandSources.mSrcs.size() : 0u;
          for (const UserArmy* const army : session->userArmies) {
            SSessionSaveArmy entry;
            if (army != nullptr) {
              entry.outOfGame = army->mVarDat.mIsOutOfGame != 0u;
              for (std::size_t source = 0; source < sources; ++source) {
                if (army->mVarDat.mValidCommandSources.Contains(static_cast<unsigned int>(source))) {
                  entry.sources.push_back(static_cast<std::uint32_t>(source));
                }
              }
            }
            out.armies.push_back(std::move(entry));
          }
          out.header = [session, launch](SSavedGameHeader& header) {
            header = BuildSavedGameHeader(session);
            header.mLaunchInfo = launch;
            return true;
          };
          return out.driver != nullptr && out.manager != nullptr;
        };
      }
    };
    SSessionSaveHooks gSessionSaveHooks;
  } // namespace

  CSaveGameRequestImpl::CSaveGameRequestImpl(
    const scfa::StrArg savePath,
    const scfa::StrArg sessionName,
    const LuaPlus::LuaObject& completionCallback
  )
    : mSavePath(savePath != nullptr ? savePath : "")
    , mTempPath(MakeTempSavePath(mSavePath))
    , mSessionName(sessionName != nullptr ? sessionName : "")
    , mCompletionCallback(completionCallback)
    , mFile()
    , mArchive(nullptr)
  {
    const SSavedGameHeader header = BuildSavedGameHeader(WLD_GetActiveSession());
    const fa::string& tempPath = mTempPath;
    const std::wstring wideTempPath = scfa::STR_Utf8ToWide(tempPath.c_str());
    std::FILE* file = nullptr;
    if (_wfopen_s(&file, wideTempPath.c_str(), L"wb") != 0) {
      file = nullptr;
    }
    mFile.reset(file, moho::SFileStarCloser{});

    if (!file) {
      const fa::string message = scfa::STR_Printf("Failure opening %s for writing", tempPath.c_str());
      throw scfa::SerializationError(message.c_str());
    }

    std::array<std::uint8_t, moho::kSaveGameFileHeaderSize> blankHeader{};
    if (!WriteExact(file, blankHeader.data(), blankHeader.size())) {
      throw scfa::SerializationError("Failure writing savegame header.");
    }

    std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateBinaryWriteArchive(mFile));
    const scfa::RRef ownerRef{nullptr, nullptr};
    archive->Write(SSavedGameHeader::StaticGetClass(), &header, ownerRef);
    archive->EndSection(false);
    mArchive = archive.release();
  }

} // namespace moho

int moho::SESSION_RejoinWaitSeconds(
  const CWldSession& session
)
{
  std::string option; // empty: the match has none
  if (const LuaPlus::LuaObject scenario = session.GetScenarioInfo(); scenario.IsTable()) {
    if (const LuaPlus::LuaObject options = scenario["Options"]; options.IsTable()) {
      const LuaPlus::LuaObject value = options[scfa::online::kRejoinWaitOption];
      if (value.IsNumber()) {
        option = std::to_string(static_cast<int>(value.GetNumber()));
      } else if (value.IsString()) {
        option = value.GetString();
      }
    }
  }
  return scfa::online::RejoinWaitSeconds(option);
}
