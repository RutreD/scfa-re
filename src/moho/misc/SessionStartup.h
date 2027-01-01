// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <memory>

#include "scfa/core/containers/String.h"
#include "legacy/containers/AutoPtr.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/serialization/SSavedGameHeader.h"

struct lua_State;

namespace scfa
{
  class ReadArchive;
  class Stream;
} // namespace scfa

namespace LuaPlus
{
  class LuaState;
  class LuaObject;
} // namespace LuaPlus

namespace moho
{
  class LaunchInfoBase;
  class CScrLuaInitForm;
  struct SWldSessionInfo;
  class CMatchStart;
  class CWldSession;
  struct SMatchRecording;

  /**
   * Opens and validates one saved-game file, then loads the serialized
   * `SSavedGameHeader` payload and owning read-archive state.
   */
  class CSavedGame
  {
  public:
    /**
     * Opens and validates one saved-game file and loads its header archive lane.
     */
    explicit CSavedGame(scfa::StrArg filename);

    /**
     * Releases the loaded read-archive lane and header-owned fields.
     */
    ~CSavedGame();

    /**
     * Builds one single-player `SWldSessionInfo` from loaded save payload.
     */
    [[nodiscard]] fa::auto_ptr<SWldSessionInfo> CreateSinglePlayerSessionInfo();

  private:
    fa::string mFilename;
    scfa::ReadArchive* mReader;
    SSavedGameHeader mHeader;
  };

  enum class ELinkStreamMode : int
  {
    Read = 1,
    Write = 2,
  };

  /**
   * Added in our engine implementation: the header of a replay, for what records one (`VCR_CreateReplay`, the
   * dedicated server).
   */
  void VCR_WriteReplayHeader(scfa::Stream& stream, const SWldSessionInfo& sessionInfo);

  /**
   * Added in our engine implementation: `OpenLinkStreamURI` (ReplaySessionSetup.cpp) for the
   * client's session startup, which writes the replay it records through the same function.
   */
  [[nodiscard]] std::unique_ptr<scfa::Stream> VCR_OpenLinkStreamURI(scfa::StrArg uri, ELinkStreamMode mode);

  /**
   * Added in our engine implementation: where a session's replay goes: `/savereplay`'s target, or `name` in the
   * profile's replay folder, which is made when missing (throws when it can't be).
   */
  [[nodiscard]] fa::string VCR_ReplayTarget(scfa::StrArg name);

  /**
   * Opens the replay sink for a session that wants one, writes the replay header, and hands the stream back for
   * `SIM_CreateDriver` to record into. `matchStart` holds the recording for Save Replay until the session has its
   * driver. The session's `mIsBeingRecorded` says what came of it: one that can't be opened stops no match.
   */
  [[nodiscard]] fa::auto_ptr<scfa::Stream>
  VCR_CreateReplay(SWldSessionInfo& sessionInfo, scfa::StrArg name, CMatchStart& matchStart);

  /**
   * Added in our engine implementation (issue #1486): its second half, from `sink`, which `recording` describes. A sink
   * that refuses the replay's first bytes is the same as none: the match isn't recorded (null), or only in memory for
   * its saves and for a player who comes back.
   */
  [[nodiscard]] std::unique_ptr<scfa::Stream> VCR_BeginReplay(
    std::unique_ptr<scfa::Stream> sink,
    std::shared_ptr<SMatchRecording> recording,
    const SWldSessionInfo& sessionInfo,
    CMatchStart& matchStart
  );

  /**
   * Loads replay file payload, reconstructs `LaunchInfoNew`, and creates one replay `SWldSessionInfo` bootstrap object.
   * Added in our engine implementation: `failureReason`, when the replay is refused, and `beats`, the replay's length,
   * which is read only when asked for.
   */
  [[nodiscard]] fa::auto_ptr<SWldSessionInfo> VCR_SetupReplaySession(
    scfa::StrArg filename,
    fa::string* failureReason = nullptr,
    std::unique_ptr<scfa::Stream>* commandStream = nullptr,
    int skipBeats = 0,
    std::int32_t* beats = nullptr
  );

  /**
   * Added in our engine implementation (issue #275): the same from a stream
   * already open. `filename` only names it in messages.
   */
  [[nodiscard]] fa::auto_ptr<SWldSessionInfo> VCR_SetupReplaySessionFromStream(
    std::unique_ptr<scfa::Stream> replayStream,
    scfa::StrArg filename,
    fa::string* failureReason,
    std::unique_ptr<scfa::Stream>* commandStream,
    int skipBeats = 0,
    std::int32_t* beats = nullptr
  );

  /**
   * Added in our engine implementation: a live game's stream has its first bytes, or has ended. Never waits.
   */
  [[nodiscard]] bool VCR_LiveStreamReady(scfa::Stream& stream);

  /**
   * Added in our engine implementation (replay timeline): sums the stream's beats from here to its end,
   * and comes back here.
   */
  [[nodiscard]] std::int32_t VCR_ScanReplayBeats(scfa::Stream& stream);

  /**
   * Added in our engine implementation (dedicated-server plan WPL.4): the name
   * of the local client VCR_SetupReplaySession creates. The user Lua state is
   * user-side code, so SessionStartup.cpp (user side) sets this during static
   * initialisation; without a user side the name is the key's text, "Local".
   */
  using ReplayLocalClientNameHook = fa::string (*)();
  extern ReplayLocalClientNameHook sReplayLocalClientName;

  /**
   * Added in our engine implementation: whether the serialized Lua values a replay or saved game carries (game mods,
   * scenario, army setups) decode (moho/misc/ReplaySessionSetup.cpp).
   */
  [[nodiscard]] bool
  LaunchInfoStringsDecode(const LaunchInfoBase& launchInfo, const fa::vector<fa::string>& armySetups);

  /**
   * Gives a single-player session info its one local command source and client: appends the source to the launch info,
   * gives every army that source, and binds a one-client local client manager.
   */
  void SetupSinglePlayerCommandSourceLane(SWldSessionInfo& sessionInfo, const char* playerName);

  /**
   * Builds one single-player `SWldSessionInfo` from Lua launch payload.
   */
  [[nodiscard]] fa::auto_ptr<SWldSessionInfo> WLD_SetupSessionInfo(const LuaPlus::LuaObject& launchData);

  /**
   * Added in our engine implementation: the launch that plays `session`'s game again from its start. It asks for a
   * replay when that launch did, also when its file couldn't be written (issue #1487).
   */
  [[nodiscard]] fa::auto_ptr<SWldSessionInfo> WLD_SetupRestart(const CWldSession& session);

  /**
   * Added in our engine implementation (the map editor, src/editor): when set, `WLD_SetupSessionInfo`
   * turns cheats on for the single-player session it builds, as the `debug.enable_debug_facilities`
   * preference does, without writing that preference (the editor shares Game.prefs with the game). The
   * editor's view of the whole map during play needs it (`CWldSession::ValidateFocusArmyRequest`). False
   * in the game.
   */
  extern bool gSessionCheats;

  /**
   * Lua C callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_LaunchReplaySessionL`.
   */
  int cfunc_LaunchReplaySession(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `LaunchReplaySession`.
   */
  CScrLuaInitForm* func_LaunchReplaySession_LuaFuncDef();

  /**
   * Validates one replay filename arg, builds replay session info, starts
   * world-session begin flow on success, and returns one boolean status.
   */
  int cfunc_LaunchReplaySessionL(LuaPlus::LuaState* state);

  /**
   * Lua C callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_LaunchSinglePlayerSessionL`.
   */
  int cfunc_LaunchSinglePlayerSession(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `LaunchSinglePlayerSession`.
   */
  CScrLuaInitForm* func_LaunchSinglePlayerSession_LuaFuncDef();

  /**
   * Validates one launch payload from Lua, rejects launches while world-frame startup/runtime is active, builds
   * single-player session info, and starts world-session begin flow.
   */
  int cfunc_LaunchSinglePlayerSessionL(LuaPlus::LuaState* state);

  /**
   * Lua C callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_SessionSendChatMessageL`.
   */
  int cfunc_SessionSendChatMessage(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SessionSendChatMessage`.
   */
  CScrLuaInitForm* func_SessionSendChatMessage_LuaFuncDef();

  /**
   * Validates optional chat recipient selector(s), serializes one Lua message payload to byte-stream form, enforces
   * length cap, and broadcasts to the selected network clients.
   */
  int cfunc_SessionSendChatMessageL(LuaPlus::LuaState* state);

  /**
   * Lua C callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_SessionGetCommandSourceNamesL`.
   */
  int cfunc_SessionGetCommandSourceNames(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for
   * `SessionGetCommandSourceNames`.
   */
  CScrLuaInitForm* func_SessionGetCommandSourceNames_LuaFuncDef();

  /**
   * Builds and returns a Lua table of active session command-source names.
   */
  int cfunc_SessionGetCommandSourceNamesL(LuaPlus::LuaState* state);

  /**
   * Lua C callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_InternalSaveGameL`.
   */
  int cfunc_InternalSaveGame(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `InternalSaveGame`.
   */
  CScrLuaInitForm* func_InternalSaveGame_LuaFuncDef();

  /**
   * Validates one save request payload from Lua, seeds `CSaveGameRequestImpl` archive lanes with shared
   * `SSessionSaveData`, and queues request dispatch on the active sim driver.
   */
  int cfunc_InternalSaveGameL(LuaPlus::LuaState* state);

  /**
   * Lua C callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_LoadSavedGameL`.
   */
  int cfunc_LoadSavedGame(lua_State* luaContext);
  /**
   * Loads session information, begins the session, and returns Lua status/error values.
   */
  int cfunc_LoadSavedGameL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `LoadSavedGame`.
   */
  CScrLuaInitForm* func_LoadSavedGame_LuaFuncDef();

  /**
   * Lua C callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_PrefetchSessionL`.
   */
  int cfunc_PrefetchSession(lua_State* luaContext);

  /**
   * Parses `(mapname, mods, hipri)` and requests one background scenario load
   * from the world-session loader (`GetScenarioInfo`).
   */
  int cfunc_PrefetchSessionL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `PrefetchSession`.
   */
  CScrLuaInitForm* func_PrefetchSession_LuaFuncDef();

  /**
   * Lua C callback thunk that unwraps `lua_State*` and forwards to
   * `cfunc_GetSessionClientsL`.
   */
  int cfunc_GetSessionClients(lua_State* luaContext);

  /**
   * Builds and returns a Lua table describing every client in the active session (name, uid, connected, ping, quiet,
   * local, maxSP, authorizedCommandSources, ejectedBy). Returns nil when no session driver is active.
   */
  int cfunc_GetSessionClientsL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `GetSessionClients`.
   */
  CScrLuaInitForm* func_GetSessionClients_LuaFuncDef();


  /**
   * Added in our engine implementation (multiplayer saves, issue #575): the header a save of `session` starts
   * with (map, focus army, army names, scenario info text, launch info), as `InternalSaveGame` builds it.
   */
  [[nodiscard]] SSavedGameHeader SESSION_BuildSavedGameHeader(CWldSession* session);

  /**
   * Added in our engine implementation (issue #275): the lobby's `ScfaRejoinWait`, how many seconds the match waits for
   * one player, all absences together. 300 in a lobby without it; 0: the disconnection delay decides. Main thread.
   */
  [[nodiscard]] int SESSION_RejoinWaitSeconds(const CWldSession& session);
} // namespace moho
