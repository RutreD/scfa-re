// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>

#include "legacy/containers/String.h"
#include "moho/containers/TDatList.h"
#include "moho/sim/WldSessionInfo.h"

namespace moho
{
  /**
   * Added in our engine implementation (plan WPR.35): whether a loaded session's Lua state gets a copy of the
   * blueprints. A program with no UI turns this off before it loads anything.
   */
  void WLD_SetSessionKeepsBlueprints(bool keep) noexcept;

  /**
   * Added in our engine implementation (`wld_EarlyCommandLineSession`): while held, a session's load waits before
   * SessionInit.lua, which needs the UI frames.
   */
  void WLD_HoldSessionScripts(bool hold) noexcept;

  /**
   * Added in our engine implementation (`wld_EarlyCommandLineSession`): while held.
   */
  void WLD_HoldDeviceUse(bool hold) noexcept;

  /**
   * Added in our engine implementation: returns once `WLD_HoldDeviceUse` holds nothing (at once on
   * the holding thread).
   */
  void WLD_WaitForDeviceUse() noexcept;

  class CWldMap;
  class RRuleGameRules;

  /**
   * Added in our engine implementation (`wld_StartSimEarly`): the rules and the map of `scenario` once its load has
   * both and has started building the sim's Lua state.
   */
  [[nodiscard]] bool
  WLD_GetEarlySimInputs(const SWldScenarioInfo* scenario, RRuleGameRules** outRules, CWldMap** outMap) noexcept;

  /**
   * Every virtual below except the destructor is pure.
   */
  class IWldSessionLoader
  {
  protected:
    /**
     * Installs the base `IWldSessionLoader` vtable lane and returns `this`. That is exactly what MSVC emits for this
     * abstract base's constructor, which the derived loader runs before overwriting the lane with its own vtable.
     */
    IWldSessionLoader() = default;

  public:
    /**
     * Restores the base `IWldSessionLoader` vtable lane during base destruction. Declaring this virtual added an eighth
     * slot at index 0 and displaced SetCreated, GetScenarioInfo, CreateScenarioInfo.
     */
    ~IWldSessionLoader();

    virtual void SetCreated() = 0;

    /**
     * Reorders requested scenario into MRU position and optionally marks it as active game-data source.
     */
    virtual SWldScenarioInfo* GetScenarioInfo(const char* mapName, fa::string* gameMods, bool setGameData) = 0;

    virtual SWldScenarioInfo* CreateScenarioInfo(const char* mapName, fa::string* gameMods) = 0;

    virtual bool IsLoaded() = 0;

    virtual SWldGameData* LoadGameData(SWldGameData* outData) = 0;

    /**
     * Drives background scenario-load scheduling and eviction.
     */
    virtual void Update() = 0;

    /**
     * Finalizes loader runtime and destroys all scenario entries.
     */
    virtual void Finalize() = 0;
  };

  class CWldSessionLoaderImpl final : public IWldSessionLoader
  {
  public:
    CWldSessionLoaderImpl();

    ~CWldSessionLoaderImpl();

    void SetCreated() override;

    SWldScenarioInfo* GetScenarioInfo(const char* mapName, fa::string* gameMods, bool setGameData) override;

    SWldScenarioInfo* CreateScenarioInfo(const char* mapName, fa::string* gameMods) override;

    bool IsLoaded() override;

    SWldGameData* LoadGameData(SWldGameData* outData) override;

    void Update() override;

    void Finalize() override;

    /**
     * Added in our engine implementation (a change of the featured mod while the game runs): what is loaded was read
     * from other files than those mounted now, so no session takes it; the next Update frees it.
     */
    void ForgetScenarios();

    /**
     * Added in our engine implementation: asks every load to stop and waits for them, for `limit` at most. False when
     * one still runs, as with a script of a map or a mod that never ends: `Finalize` would wait for it for ever.
     */
    [[nodiscard]] bool StopWithin(std::chrono::milliseconds limit);

  private:
    SWldScenarioInfo* FindOrCreateScenarioInfo(const char* mapName, const fa::string& gameMods);

    static SWldGameData* MoveGameData(SWldScenarioInfo* source, SWldGameData* outData);

  public:
    bool mCreated;
    bool mLoaded;
    bool mFinalized;
    TDatListItem<SWldScenarioInfo, void> mScenarioHead;
    SWldScenarioInfo* mGameData;
    SWldScenarioInfo* mActiveLoadScenario;
    /**
     * Added in our engine implementation (issue #779): a loader for a sim beside the game's, the sim-speed probe's. Its
     * loads skip SessionInit.lua, which calls into the game's UI, and leave the process-wide early sim inputs and
     * prepared sim Lua state, which are the game's next session's.
     */
    bool mBackground = false;
  };

  CWldSessionLoaderImpl* GetWldSessionLoader();
} // namespace moho
