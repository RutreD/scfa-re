// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string_view>

#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"

struct lua_State;

namespace LuaPlus
{
  class LuaState;
}

namespace moho
{
  class CScrLuaInitForm;

  /**
   * Bounds-checked token index for console handlers: the argument vector's element, or null past the end. The shipped
   * handlers index the vector directly after a size check.
   */
  [[nodiscard]] inline const fa::string* ConCommandArg(
    const fa::vector<fa::string>& args,
    const std::size_t index
  ) noexcept
  {
    return index < args.size() ? &args[index] : nullptr;
  }

  class CConCommand
  {
  public:
    /**
     * Type-specific console command handler entry point. The argument is the parsed token vector itself:
     * `ExecuteConsoleCommandText` pushes `&parsedTokens` and dispatches straight through this slot.
     */
    virtual void Handle(const fa::vector<fa::string>& args) = 0;

    CConCommand(const CConCommand&) = delete;
    CConCommand& operator=(const CConCommand&) = delete;

    const char* mName;
    const char* mDescription;

    /**
     * Added in our engine implementation: what the console says after this variable was given a value, or null (the
     * default) for nothing. For one that a running game doesn't follow, so that the player learns it there.
     */
    const char* mSetNote = nullptr;

  protected:
    /**
     * const char* name, const char* description Initializes base command metadata and registers the command when name
     * is present.
     */
    CConCommand(const char* name, const char* description) noexcept;

    /**
     * Unregisters the command when it has a name. Non-virtual: the vtable's only slot is `Handle`. Each console
     * global's `atexit` destructor inlines it.
     */
    ~CConCommand();
  };

  /**
   * Address-backed startup convar payloads.
   */
  extern bool con_TestVarBool;
  extern int con_TestVar;
  extern std::uint8_t con_TestVarUByte;
  extern float con_TestVarFloat;
  extern fa::string con_TestVarStr;
  extern bool snd_ExtraDoWorkCalls;
  extern int recon_debug;
  extern int rule_Paranoid;
  extern float rule_BlueprintReloadDelay;

  /**
   * Trace level for the sim driver's issue thread (0 = silent).
   */
  extern int sim_IssueThreadDebugLevel;

  /**
   * Milliseconds of beat lead the issue thread runs with.
   */
  extern float net_Lag;
  extern float ai_InitialEnergyCurrency;
  extern float ai_InitialMassCurrency;
  extern float ai_InitialEnergyCurrencyMax;
  extern float ai_InitialMassCurrencyMax;

  /**
   * Console-tunable globals with no other subsystem owner (no consumer reads
   * them yet; storage lives in CConCommand.cpp alongside the rest of this
   * "no other home" bucket).
   */
  extern float cam_TrackProjectileTimeout;
  extern bool dbg_MonitorAddressSpace;
  extern float dump_Rate;
  extern float efx_WaveCutoff;
  extern float sc_FrameTimeClamp;
  extern bool sc_SkipIntro;
  extern bool ren_Clutter;
  extern int ren_FogIntensity;
  extern bool ren_HideSecondary;
  extern bool ren_NewFogUpdate;
  extern bool ren_NewPipeline;
  extern bool ren_Refraction;
  extern bool ren_RegenShore;
  extern bool ren_ShowBoneNames;
  extern bool ren_ShowSkeletons;
  extern bool ren_TTerrainGlow;
  extern int ren_TeamColorLookupCount;
  extern bool ren_Trees;
  extern float ren_ViewError;
  extern bool sim_DebugCheats;
  extern int sim_DebugDelay;
  extern bool sim_Interlocked;
  extern int sim_LogSize;
  extern bool sim_ReportCheats;
  extern float ui_BuildPlaceTarmacAlpha;
  extern float ui_CommandClickScale;
  extern float ui_fuelbarHeight;
  /**
   * Added in our engine implementation: planned factory ghost selection and
   * pre-orders switch.
   */
  extern bool ui_FactoryPreOrders;
  [[nodiscard]] bool IsFactoryPreOrdersEnabled();
  void SetFactoryPreOrdersEnabled(bool enabled);

  /**
   * Registers command definition in the process-global console command table by command name.
   */
  void RegisterConCommand(CConCommand& command);

  /**
   * Unregisters command definition from the process-global console command table, where its name leads to it.
   */
  void UnregisterConCommand(CConCommand& command);

  /**
   * const char* commandText, vector<string>& tokens, string& remainder Parses one command lane from `commandText`,
   * emits parsed tokens, and returns the post-`;` remainder for chained execution.
   */
  void CON_ParseCommand(const char* commandText, fa::vector<fa::string>& tokens, fa::string& remainder);

  /**
   * vector<string> const& Rebuilds one command line from tokens, quoting/escaping tokens that need protection.
   */
  [[nodiscard]] fa::string CON_UnparseCommand(const fa::vector<fa::string>& tokens);

  /**
   * Appends the current command table dump to `outText`.
   */
  void CON_GetCommandList(fa::string& outText, bool includeDescriptions);

  /**
   * Returns sorted command-name matches whose prefix case-insensitively
   * matches `prefix`.
   */
  [[nodiscard]] fa::vector<fa::string> CON_GetFindTextMatches(const char* prefix);

  /**
   * Formats one console line and routes it to output handlers (direct on main
   * thread, async otherwise).
   */
  void CON_Printf(const char* format, ...);

  /**
   * Tokenizes and executes a single console command text line through the global registry.
   */
  void ExecuteConsoleCommandText(const char* commandText);

  /**
   * Added in our engine implementation: asked, on the main thread only, about a line whose first word is no command;
   * true when it took the line.
   */
  using UnknownCommandHandler = bool (*)(const fa::vector<fa::string>& tokens);

  /**
   * Added in our engine implementation: sets the handler (client code, at static initialisation).
   */
  void CON_SetUnknownCommandHandler(UnknownCommandHandler handler);

  /**
   * Added in our engine implementation: the handler set, or nullptr.
   */
  [[nodiscard]] UnknownCommandHandler CON_GetUnknownCommandHandler();

  /**
   * Public console-execution entry point; forwards to command tokenizer/dispatcher.
   */
  void CON_Execute(const char* commandText);

  /**
   * @brief Executes a Lua chunk synchronously and records failure in the enclosing console dispatch.
   * @param scriptText Null-terminated chunk. A null pointer or empty chunk fails the dispatch.
   * @param state Lua state chosen by the command. A missing or unbound state fails the dispatch.
   */
  void CON_ExecuteLuaChunk(const char* scriptText, LuaPlus::LuaState* state);

  /**
   * @brief Executes a console command chain and reports its dispatch verdict.
   * @param commandText Console text, with optional semicolon separators.
   * @return True if at least one command ran and none reported failure on this thread, including nested dispatch and
   * Lua.
   * @note Dispatch cannot certify deferred work or a command run on another thread.
   * @note Unknown commands, failed Lua chunks and registered commands' `fa::runtime_error` leave the chain running.
   *       Exceptions outside the dispatcher's existing catch propagate to the caller.
   */
  [[nodiscard]] bool CON_TryExecute(const char* commandText);

  /**
   * Formats a console command string with varargs and executes it.
   */
  void CON_Executef(const char* format, ...);

  /**
   * Pushes a command into history stack (max 0x64 entries) and executes it.
   */
  void CON_ExecuteSave(const char* commandText);

  /**
   * Re-executes the most recent saved console command, when present.
   */
  void CON_ExecuteLastCommand();

  /**
   * Finds one registered console command by exact command-name key.
   */
  [[nodiscard]] CConCommand* CON_FindCommand(const char* commandName);

  /**
   * Added in our engine implementation (issue #1042): true for a console variable, not a function, alias or unknown
   * name. Only a variable is safe to run before the graphics device exists.
   */
  [[nodiscard]] bool CON_IsVariable(const char* name);

  /**
   * Added in our engine implementation (issue #1042): runs, in order, the commands of a `/con` list
   * (`name=value;command argument`) whose name `wanted` accepts.
   */
  void CON_ExecuteStartupCommands(std::string_view list, const std::function<bool(const char* name)>& wanted);

  /**
   * Lua callback thunk that unwraps `LuaPlus::LuaState*` and dispatches to
   * `cfunc_ConTextMatchesL`.
   */
  int cfunc_ConTextMatches(lua_State* luaContext);

  /**
   * Returns a Lua table of console-command text matches for one input prefix.
   */
  int cfunc_ConTextMatchesL(LuaPlus::LuaState* state);

  /**
   * Returns/creates Lua binder definition for global `ConTextMatches`.
   */
  CScrLuaInitForm* func_ConTextMatches_LuaFuncDef();

  /**
   * Lua callback thunk that unwraps `LuaPlus::LuaState*` and dispatches to
   * `cfunc_ConExecuteL`.
   */
  int cfunc_ConExecute(lua_State* luaContext);

  /**
   * Validates one string Lua argument and executes it as a console command.
   */
  int cfunc_ConExecuteL(LuaPlus::LuaState* state);

  /**
   * Lua callback thunk that unwraps `LuaPlus::LuaState*` and dispatches to
   * `cfunc_ConExecuteSaveL`.
   */
  int cfunc_ConExecuteSave(lua_State* luaContext);

  /**
   * Validates one string Lua argument, saves command into history, and executes it.
   */
  int cfunc_ConExecuteSaveL(LuaPlus::LuaState* state);

  /**
   * Returns/creates Lua binder definition for global `ConExecute`.
   */
  CScrLuaInitForm* func_ConExecute_LuaFuncDef();

  /**
   * Returns/creates Lua binder definition for global `ConExecuteSave`.
   */
  CScrLuaInitForm* func_ConExecuteSave_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_ConExecute_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ConExecute_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_ConExecuteSave_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ConExecuteSave_LuaFuncDef();

  /**
   * Prints the concatenated command arguments (`arg1..argN`) back to the
   * console output channel.
   */
  void CON_Echo(const fa::vector<fa::string>& args);

  /**
   * Emits one formatted line per registered command.
   */
  void CON_ListCommands(const fa::vector<fa::string>& args);

  /**
   * Prints the current engine-version string to console output.
   */
  void CON_GetVersion(const fa::vector<fa::string>& args);

  /**
   * Iterates all registered Lua init-form sets and dumps their binder docs.
   */
  void CON_LUADOC(const fa::vector<fa::string>& args);

  /**
   * Joins command tokens from index 1 into one Lua chunk, echoes it to console,
   * and executes it in the user Lua state.
   */
  void CON_LUA(const fa::vector<fa::string>& args);

  /**
   * Joins command tokens from index 1 with spaces and emits one info-severity
   * log line.
   */
  void CON_Log(const fa::vector<fa::string>& args);

  /**
   * Joins command tokens from index 1 with spaces and emits one warn-severity
   * log line.
   */
  void CON_Debug_Warn(const fa::vector<fa::string>& args);

  /**
   * Joins command tokens from index 1 with spaces and terminates through
   * `scfa::Die("%s", ...)`.
   */
  void CON_Debug_Error(const fa::vector<fa::string>& args);

  /**
   * Debug no-op callback slot.
   */
  void CON_Debug_Assert(const fa::vector<fa::string>& args);

  /**
   * Intentionally crashes by writing zero to absolute address 0.
   */
  void CON_Debug_Crash(const fa::vector<fa::string>& args);

  /**
   * Throws `std::exception` with fixed debug text.
   */
  void CON_Debug_Throw(const fa::vector<fa::string>& args);

  /**
   * Emits one no-support line when invoked with a filespec argument; otherwise
   * prints p4-edit usage text.
   */
  void CON_p4_Edit(const fa::vector<fa::string>& args);

  /**
   * Emits one no-support line when invoked with a filespec argument; otherwise
   * prints p4-is-opened usage text.
   */
  void CON_p4_IsOpenedForEdit(const fa::vector<fa::string>& args);

  /**
   * Parses `cam_SetLOD <cameraName> <lodScale>` and applies the LOD scale to
   * the named runtime camera when found.
   */
  void CAM_SetLOD(const fa::vector<fa::string>& args);

  /**
   * Logs active world-camera target position, heading/far-pitch orientation,
   * and target zoom to the console log output.
   */
  void CON_DumpCamera(const fa::vector<fa::string>& args);

  /**
   * Opens Lua `createunit` dialog at current cursor screen position, or prints
   * localized no-session text when no world session is active.
   */
  void CON_PopupCreateUnitMenu(const fa::vector<fa::string>& args);

  /**
   * Toggles path-debugger UI module by calling Lua `CreateUI`/`DestroyUI`.
   */
  void CON_PathDebug(const fa::vector<fa::string>& args);

  /**
   * Spawns one prop at cursor world position using argument #1 as blueprint
   * path (or `/props/rplaceholder/rplaceholder_prop` when omitted).
   */
  void CON_CreateProp(const fa::vector<fa::string>& args);

  /**
   * Starts/ends a UI command mode (e.g. `RULEUCC_Move`) for the current world session, gated by an
   * `ERuleBPUnitCommandCaps` bit and the currently selected user-units.
   */
  void CON_StartCommandMode(const fa::vector<fa::string>& args);

  /**
   * Runs `CWldSession::GenerateBuildTemplates()` on the active session, or
   * prints localized "no session" feedback.
   */
  void CON_DebugGenerateBuildTemplateFromSelection(const fa::vector<fa::string>& args);

  /**
   * Runs `CWldSession::ClearBuildTemplates()` on the active session, or prints
   * localized "no session" feedback.
   */
  void CON_DebugClearBuildTemplates(const fa::vector<fa::string>& args);

  /**
   * Teleports currently selected units owned by the focus army to cursor world
   * position, preserving each unit orientation and recomputing spawn elevation.
   */
  void CON_TeleportSelectedUnits(const fa::vector<fa::string>& args);

  /**
   * Toggles the world session's invalid-build-placement-preview flag, which this command uses as a "skip UI command
   * validation" switch. Prints localized "no session" feedback when no session is active.
   */
  void SkipUIChecks(const fa::vector<fa::string>& args);

  /**
   * Restarts rendering of the current beat by zeroing the session's time-since-last-tick accumulator. Prints localized
   * "no session" feedback when no session is active.
   */
  void WLD_RestartBeat(const fa::vector<fa::string>& args);

  /**
   * Advances the sim one beat by forcing the session's time-since-last-tick accumulator to a full beat interval. Prints
   * localized "no session" feedback when no session is active.
   */
  void WLD_AdvanceBeat(const fa::vector<fa::string>& args);

  /**
   * Single-steps the active sim driver one tick. Prints localized "no
   * session" feedback when no sim driver is active.
   */
  void WLD_SingleStep(const fa::vector<fa::string>& args);

  /**
   * Parses one numeric argument and sets the active sim driver's requested sim rate, clamped to [-10, 50]. Prints usage
   * text for any other argument count; silently no-ops when no sim driver is active.
   */
  void WLD_GameSpeed(const fa::vector<fa::string>& args);

  /**
   * `FindUnit term...`.
   */
  void CON_FindUnit(const fa::vector<fa::string>& args);

  /**
   * Opens the script-debug window (`SCR_CreateDebugWindow`, a no-op if one is already active) and binds the debug hook
   * onto the user Lua state, then onto the active world session's Lua state when a session is active.
   */
  void SC_LuaDebugger(const fa::vector<fa::string>& args);

  /**
   * `DoSimCommand command args...`. Collects the current selection's entity IDs into a `BVSet<EntId, EntIdUniverse>`,
   * rejoins the arguments after the command name into one string via `CON_UnparseCommand`.
   */
  void DoSimCommand(const fa::vector<fa::string>& args);

  /**
   * Spawns one unit blueprint (argument #1) for an explicit army index (argument #2, else the session focus army) at
   * either an explicit screen point (arguments #3/#4) resolved through the world camera or the current cursor world.
   */
  void CON_CreateUnit(const fa::vector<fa::string>& args);

  /**
   * Scatters `count` (argument #2, default 100) copies of one prop blueprint (argument #1 lowercased, else the
   * placeholder prop) over uniformly random height-field cells.
   */
  void CON_LotsOfProps(const fa::vector<fa::string>& args);

  /**
   * Issues `UNITCOMMAND_KillSelf` against the active session's selection with
   * queue-clear set, or prints localized "no session" feedback.
   */
  void CON_KillSelectedUnits(const fa::vector<fa::string>& args);

  /**
   * Issues `UNITCOMMAND_DestroySelf` against the active session's selection
   * with queue-clear set, or prints localized "no session" feedback.
   */
  void CON_DestroySelectedUnits(const fa::vector<fa::string>& args);

  /**
   * Builds one `CreateUnitAtMouse(...)` Lua line per selected user-unit, positioned/oriented relative to the selection
   * centroid, and copies the whole script to the Windows clipboard.
   */
  void CON_CopySelectedUnitsToClipboard(const fa::vector<fa::string>& args);

  /**
   * `AddSplat [texture <path>]`. Drops one tarmac-style decal splat at the cursor's world position using the active
   * session's terrain decal manager.
   */
  void CON_AddSplat(const fa::vector<fa::string>& args);

  /**
   * Forwards the `(key, value)` pair from arguments #1/#2 through `ISTIDriver::ProcessInfoPair` for every selected unit
   * owned by the session focus army.
   */
  void CON_ProcessInfoPair(const fa::vector<fa::string>& args);

  /**
   * For each camera named in arguments #1.. toggles selection tracking: clears the camera target when the selection is
   * empty or already the camera's target.
   */
  void UI_TrackUnit(const fa::vector<fa::string>& args);

  /**
   * With no arguments prints the single selected unit's custom name; otherwise joins arguments #1.. into one
   * whitespace-trimmed name and publishes it as a `("CustomName", name)` info pair through the sim driver.
   */
  void RenameUnit(const fa::vector<fa::string>& args);

  /**
   * Legacy startup callback lane for anti-aliasing command wiring.
   */
  void CON_d3d_AntiAliasingSamplesSeedFromFirstToken(const fa::vector<fa::string>& args);

  /**
   * Parses one focus-army index argument and applies it to the active world
   * session; prints syntax/no-session console feedback when invalid.
   */
  void SetFocusArmy(const fa::vector<fa::string>& args);

  /**
   * Imports `/lua/ui/uiutil.lua` and calls `SetCurrentSkin(arg#1)` when a skin
   * token is provided.
   */
  void CON_UI_SetSkin(const fa::vector<fa::string>& args);

  /**
   * Imports `/lua/ui/uiutil.lua` and calls `RotateSkin` with arg#1 or default
   * `"+"` when no explicit direction token is provided.
   */
  void UI_RotateSkin(const fa::vector<fa::string>& args);

  /**
   * Imports `/lua/ui/uiutil.lua` and calls `RotateLayout` with arg#1 or
   * default `"+"` when no explicit direction token is provided.
   */
  void UI_RotateLayout(const fa::vector<fa::string>& args);

  /**
   * Imports `/lua/ui/game/gamemain.lua` and calls `HideGameUI()`.
   */
  void CON_UI_ToggleGamePanels(const fa::vector<fa::string>& args);

  /**
   * Shows the escape dialog through UI main callback lane.
   */
  void UI_Quit(const fa::vector<fa::string>& args);

  /**
   * Validates one selection-set name argument and calls
   * `/lua/ui/game/selection.lua:AddCurrentSelectionSet(name)`.
   */
  void UI_MakeSelectionSet(const fa::vector<fa::string>& args);

  /**
   * Validates one selection-set name argument and calls
   * `/lua/ui/game/selection.lua:ApplySelectionSet(name)`.
   */
  void UI_ApplySelectionSet(const fa::vector<fa::string>& args);

  /**
   * Console debug command that issues one fixed unit command (Stop/Pause/Dive/SiloBuildTactical/SiloBuildNuke) against
   * the active session's current selection.
   */
  void CON_IssueCommand(const fa::vector<fa::string>& args);

  /**
   * Imports `/lua/ui/game/multihead.lua` and calls `CreateSecondView()`.
   */
  void CON_UI_CreateHead1Map(const fa::vector<fa::string>& args);

  /**
   * Iterates camera-name command tokens starting at index 1, resolves each
   * named camera through `RCamManager`, and resets found cameras.
   */
  void UI_ResetView(const fa::vector<fa::string>& args);

  /**
   * Joins command tokens from index 1 and executes the resulting Lua chunk in
   * the active UI manager Lua state.
   */
  void UI_Lua(const fa::vector<fa::string>& args);

  /**
   * Validates world-session selection constraints and opens the in-game
   * rename dialog seeded with selected unit custom-name text.
   */
  void UI_ShowRenameDialog();

  /**
   * Walks each root UI frame and logs every control via depth-first traversal.
   */
  void UI_DumpControls(const fa::vector<fa::string>& args);

  /**
   * Dispatches `DumpControlsUnderMouse()` on the active UI manager when one is
   * available.
   */
  void UI_DumpControlsUnderCursor(const fa::vector<fa::string>& args);

  /**
   * Parses one `ren_MipSkipLevels` value argument and applies clamped
   * non-negative mip-skip state to active D3D device resources.
   */
  void CON_ren_MipSkipLevels(const fa::vector<fa::string>& args);

  /**
   * Opens `PreloadedTextures.txt`, asks active D3D resources to dump preloaded
   * texture state into it, then closes the stream.
   */
  void CON_DumpPreloadedTextures(const fa::vector<fa::string>& args);

  /**
   * `mesh_Rebatch <allowInstancing> <allowFloat16>` console command. Sets the two hardware-mesh-batching capability
   * flags from the literal token `"true"` (anything else clears the flag).
   */
  void CON_mesh_Rebatch(const fa::vector<fa::string>& args);

  /**
   * `EFX_CreateEmitterWindow [boneName]` console command. Opens one "Emitter Editor" (`WEmitterWx`) frame at the world
   * session's current cursor world position.
   */
  void EFX_CreateEmitterWindow(const fa::vector<fa::string>& args);

  /**
   * `ANI_DumpSkeleton` console command. Prints the current selection's first live unit's animation skeleton bone
   * hierarchy (indented, parent-then- children) to both the console and the log.
   */
  void ANI_DumpSkeleton();

  /**
   * Requests application main-loop exit through the active wx app object.
   */
  void WIN_AppRequestExit();

  /**
   * Lazily creates the log window when needed and toggles its visible state.
   */
  void WIN_ToggleLogDialog();

  /**
   * Parses one show/hide token and applies the requested visibility to the
   * log dialog window.
   */
  void WIN_ShowLogDialog(const fa::vector<fa::string>& args);

  /**
   * Reads UTF-8 clipboard text and executes it as Lua in active world-session
   * state (or user Lua state when no active session exists).
   */
  void CON_ExecutePasteBuffer();

  /**
   * A console variable bound to one typed global. Each instance is a
   * namespace-scope global: its constructor registers it and its destructor
   * (run through `atexit`) unregisters it.
   */
  template <typename T>
  class TConVar final : public CConCommand
  {
  public:
    TConVar(
      const char* name,
      const char* description,
      T* value,
      const char* setNote = nullptr
    ) noexcept
      : CConCommand(name, description)
      , mValue(value)
    {
      mSetNote = setNote;
    }

    void Handle(const fa::vector<fa::string>& args) override;

    T* mValue;
  };

  /**
   * Generic handler fallback; the real behaviour is provided via explicit
   * specializations below.
   */
  template <typename T>
  inline void TConVar<T>::Handle(
    const fa::vector<fa::string>& args
  )
  {
    (void)args;
  }

  /**
   * Handles bool console-convar commands.
   */
  template <>
  void TConVar<bool>::Handle(const fa::vector<fa::string>& args);

  /**
   * Handles int console-convar commands.
   */
  template <>
  void TConVar<int>::Handle(const fa::vector<fa::string>& args);

  /**
   * Handles uint8 console-convar commands.
   */
  template <>
  void TConVar<std::uint8_t>::Handle(const fa::vector<fa::string>& args);

  /**
   * Handles float console-convar commands.
   */
  template <>
  void TConVar<float>::Handle(const fa::vector<fa::string>& args);

  /**
   * Handles uint32 console-convar commands.
   */
  template <>
  void TConVar<std::uint32_t>::Handle(const fa::vector<fa::string>& args);

  /**
   * Handles string console-convar commands.
   */
  template <>
  void TConVar<fa::string>::Handle(const fa::vector<fa::string>& args);
} // namespace moho
