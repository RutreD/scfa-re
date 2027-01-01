// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#if SCFA_SERVER_MODE
#include <functional>
#include <vector>
#endif

#include "legacy/thread/Mutex.h"
#include <memory>
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"
#include "legacy/containers/String.h"

struct lua_State;
namespace LuaPlus
{
  class LuaState;
  class LuaObject;
} // namespace LuaPlus

namespace moho
{
  class StatItem;
  class CArmyStatItem;
  class CScrLuaInitForm;

  template <class T>
  class Stats
  {
  public:
    using item_type = T;

    virtual void Delete(const char* statPath) = 0;

  protected:
    ~Stats() = default;
  };

  template <>
  class Stats<StatItem> : scfa::NonCopyable
  {
  public:
    using item_type = StatItem;

    Stats();

    ~Stats();

    virtual void Delete(const char* statPath);

    [[nodiscard]] StatItem* GetItem(scfa::StrArg statPath, bool allowCreate);

    [[nodiscard]] StatItem* GetFloatItem(scfa::StrArg statPath);

    [[nodiscard]] StatItem* GetStringItem(scfa::StrArg statPath);

    [[nodiscard]] StatItem* GetIntItem(scfa::StrArg statPath);

    static scfa::RType* sType;

  public:
    /**
     * The root item, the reverse of their declaration order; loads swap a new
     * root in before the old one is deleted.
     */
    std::unique_ptr<StatItem> mItem;
    /**
     * Built in place by the constructor: the lock handle, then the
     * critical-section flag.
     */
    fa::mutex mLock;
  };

  using Stats_StatItem = Stats<StatItem>;

#if SCFA_SERVER_MODE
  /**
   * Added in our engine implementation, server mode: visits every item below the root, depth first in child order, with
   * its path as `GetItem` takes it ("Parent_Child"), holding the tree's lock throughout (the sim adds items under it).
   */
  void
  STAT_VisitItems(Stats<StatItem>& stats, const std::function<void(const fa::string& path, StatItem& item)>& visit);
  /**
   * Added in our engine implementation, server mode: the items `STAT_VisitItems` visits, in its order.
   */
  void STAT_CollectItems(Stats<StatItem>& stats, std::vector<StatItem*>& out);
#endif

  /**
   * Complete EngineStats object that extends `Stats<StatItem>` with logging state.
   */
  class EngineStats final : public Stats<StatItem>
  {
  public:
    EngineStats();

    ~EngineStats();

    [[nodiscard]] StatItem* GetItem3(scfa::StrArg statPath);

    [[nodiscard]] StatItem* GetItem_0(scfa::StrArg statPath);

    [[nodiscard]] StatItem* GetItem2(scfa::StrArg statPath);

    /**
     * Resolves one stats path through the float-item lane and creates missing
     * nodes as needed.
     */
    [[nodiscard]] StatItem* FindItem(const char* statPath);

    /**
     * Finalizes stats logging, writes the SupComMark report to the resolved
     * log file, clears captured sample history, and returns composite score.
     */
    [[nodiscard]] float EndLogging();

  public:
    fa::string mLogFileName;
    fa::string mResolvedLogFilePath;
    std::int32_t mLogFrameCount;
    std::uint8_t mIsLogging;
  };

  /**
   * The engine-stats singleton. `GetEngineStats` creates it on first use.
   *
   * It is declared `static` in this header, so every translation unit that
   * includes the header gets a copy of its own, each constant-initialized with
   * a dynamic initializer whose only job is to register its destructor
   * (`if (p) delete p;` through `~EngineStats`). Only StatItem.cpp's copy is
   * ever set.
   */
  static std::unique_ptr<EngineStats> sEngineStats;

  [[nodiscard]] EngineStats* GetEngineStats();

  /**
   * Builds a local-time filename prefix as `YYYY-MM-DD.HH-MM`.
   */
  [[nodiscard]] fa::string LOG_GenerateFilenamePrefix();

  /**
   * Advances one stats frame by applying frame pulse clears and capturing
   * per-item logging samples when logging is active.
   */
  void STAT_Frame();

  /**
   * Serializes one `StatItem` tree node into a Lua table, recursively emitting
   * child tables under `Children`.
   */
  void STAT_GetLuaTable(LuaPlus::LuaState* state, StatItem* item, LuaPlus::LuaObject& outObject);

  /**
   * Clears a stats subtree selected from the console argument vector and
   * forwards to the engine stats delete path.
   */
  void CON_ClearStats(const fa::vector<fa::string>& args);

  /**
   * Selects a logging file name from console args, resets the logging frame
   * counter, and enables stats logging.
   */
  void CON_BeginLoggingStats(const fa::vector<fa::string>& args);

  /**
   * Exercises and prints a debug stats subtree from the console command lane.
   */
  void CON_PrintStats(const fa::vector<fa::string>& args);

  /**
   * Imports `/lua/debug/EngineStats.lua` and calls its `Toggle` entry with
   * the requested stats mode token (default `"all"`).
   */
  void ShowStats(const fa::vector<fa::string>& args);

  /**
   * Imports `/lua/debug/ArmyStats.lua` and calls its `Show` entry with army
   * index + display mode from console args (defaults: focused army + `"all"`).
   */
  void ShowArmyStats(const fa::vector<fa::string>& args);

  /**
   * Console end-logging entry that finalizes the active stats log.
   */
  void CON_EndLoggingStats(const fa::vector<fa::string>& args);

  int cfunc_BeginLoggingStats(lua_State* luaContext);

  /**
   * Lua-side begin-logging callback that validates one string argument and
   * enables engine stat logging.
   */
  int cfunc_BeginLoggingStatsL(LuaPlus::LuaState* state);

  /**
   * Lua thunk that unwraps `lua_State*` into `LuaPlus::LuaState*` and forwards
   * to end-logging callback.
   */
  int cfunc_EndLoggingStats(lua_State* luaContext);

  /**
   * Lua-side end-logging callback that finalizes stats logging and optionally
   * exits the app after showing score summary.
   */
  int cfunc_EndLoggingStatsL(LuaPlus::LuaState* state);

  /**
   * Returns the global Lua binder for `BeginLoggingStats`.
   */
  [[nodiscard]] CScrLuaInitForm* func_BeginLoggingStats_LuaFuncDef();

  /**
   * Returns the global Lua binder for `EndLoggingStats`.
   */
  [[nodiscard]] CScrLuaInitForm* func_EndLoggingStats_LuaFuncDef();

  template <>
  class Stats<CArmyStatItem> : scfa::NonCopyable
  {
  public:
    using item_type = CArmyStatItem;

    Stats();

    ~Stats();

    virtual void Delete(const char* statPath);

    [[nodiscard]] CArmyStatItem* TraverseTables(scfa::StrArg statPath, bool allowCreate);

    /**
     * Create-enabled wrapper lane over token traversal used by legacy
     * CArmyStats helper callsites.
     */
    [[nodiscard]] CArmyStatItem* TraverseTablesCreate(scfa::StrArg statPath);

    /**
     * Resolves one tokenized path, creates missing nodes, and marks newly
     * created stat items as string-typed.
     */
    [[nodiscard]] CArmyStatItem* GetStringItem(scfa::StrArg statPath);

    static scfa::RType* sType;

  private:
    [[nodiscard]] static CArmyStatItem*
    WalkTokenPath(CArmyStatItem* root, const fa::vector<fa::string>& tokens, bool allowCreate, bool* didCreate);

  public:
    /**
     * The root item, the reverse of their declaration order; loads swap a new
     * root in before the old one is deleted.
     */
    std::unique_ptr<CArmyStatItem> mItem;
    /**
     * Built in place by the constructor: the lock handle, then the
     * critical-section flag.
     */
    fa::mutex mLock;
  };

  template <class T>
  class StatsRType;
} // namespace moho
