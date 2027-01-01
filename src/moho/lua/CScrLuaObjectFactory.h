// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/String.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "lua/LuaObject.h"

namespace scfa
{
  class RRef;
}

namespace moho
{
  class CScriptObject;

  /**
   * Creates a table metatable and sets __index = self.
   */
  LuaPlus::LuaObject SCR_CreateSimpleMetatable(LuaPlus::LuaState* state);

  /**
   * Calls global `import(modulePath)` and returns the resulting Lua object
   * while restoring the caller's original Lua stack top.
   */
  [[nodiscard]] LuaPlus::LuaObject SCR_Import(LuaPlus::LuaState* state, scfa::StrArg modulePath);

  /**
   * Imports a Lua module by calling global `import(modulePath)`.
   * Returns nil object on lookup/call failure.
   */
  [[nodiscard]] LuaPlus::LuaObject SCR_ImportLuaModule(LuaPlus::LuaState* state, const char* modulePath);

  /**
   * Reads one table field via raw stack gettable flow.
   * Returns nil object when table/state/field are invalid.
   */
  [[nodiscard]] LuaPlus::LuaObject
  SCR_GetLuaTableField(LuaPlus::LuaState* state, const LuaPlus::LuaObject& tableObj, const char* fieldName);

  /**
   * Reads one table field and throws with explicit messages when table/field
   * are unavailable.
   */
  [[nodiscard]] LuaPlus::LuaObject SCR_GetLuaTableFieldOrThrow(
    const LuaPlus::LuaObject& tableObj,
    const char* fieldName,
    const char* missingTableMessage,
    const char* missingFieldFormat
  );

  /**
   * SCR_ExpectArgs isn't the same check, its message says "between". Raises LuaState::Error with `helpText` unless the
   * Lua stack holds exactly `expectedArgs` values.
   */
  void SCR_ExpectExactArgs(LuaPlus::LuaState* state, int expectedArgs, const char* helpText);

  /**
   * Serializes one Lua object with SCR byte-stream encoding and returns the raw encoded bytes as `fa::string`.
   */
  [[nodiscard]] fa::string SCR_ToString(const LuaPlus::LuaObject& object);

  /**
   * Deep-copies one Lua object into `state`, recursively cloning table keys and values and cloning userdata through
   * reflected `movRef` handlers when crossing root-state boundaries.
   */
  [[nodiscard]] LuaPlus::LuaObject SCR_Copy(const LuaPlus::LuaObject& source, LuaPlus::LuaState* state);

  /**
   * Added in our engine implementation: while one of these lives on a thread, SCR_Copy on that thread
   * gives a table that is reached twice one copy, as the source has it, instead of two. Only for
   * states the sim never reads: sharing changes table identity. `lua_SessionSharedBlueprints` 0 turns
   * it off.
   */
  class SCR_CopySharedTablesScope
  {
  public:
    SCR_CopySharedTablesScope();
    ~SCR_CopySharedTablesScope();
    SCR_CopySharedTablesScope(const SCR_CopySharedTablesScope&) = delete;
    SCR_CopySharedTablesScope& operator=(const SCR_CopySharedTablesScope&) = delete;

  private:
    bool mActive = false;
  };

  /**
   * Returns a Lua-quoted/escaped string literal choosing `'` or `"` based on
   * source contents and escaping control/non-printable bytes.
   */
  [[nodiscard]] fa::string SCR_QuoteLuaString(scfa::StrArg text);

  /**
   * Recursively merges one reflected source object/reference into an existing Lua object, handling primitive upcasts,
   * pointers, indexed ranges, and named reflected fields.
   */
  void SCR_RObjectToLuaMerge(const scfa::RRef& source, LuaPlus::LuaObject& destination);

  /**
   * Recursively applies one Lua value/table into a reflected destination reference,
   * handling lexical, indexed, enum-flag, and named-field paths with warning logs.
   */
  [[nodiscard]] bool
  SCR_LuaBuildObject(LuaPlus::LuaObject valueObject, const scfa::RRef& destination, bool ignoreMissingFields);

  /**
   * Writes one enum lexical value into a reflected destination and, on failure,
   * raises a Lua error listing all valid enum option names.
   */
  void SCR_GetEnum(LuaPlus::LuaState* state, scfa::StrArg enumString, scfa::RRef& ref);

  /**
   * Loads and executes one Lua chunk from `scriptText`, warns on compile/runtime
   * failures, and restores the caller's original Lua stack top.
   */
  [[nodiscard]] bool SCR_LuaDoString(const char* scriptText, LuaPlus::LuaState* state);

  /**
   * Memory-maps one Lua source file, runs it through `lua_load` with the single-shot file loader, optionally swaps in a
   * caller-provided fenv, and executes the resulting chunk.
   */
  [[nodiscard]] bool SCR_LuaDoFile(LuaPlus::LuaState* state, const char* filename, LuaPlus::LuaObject* env);

  /**
   * Executes one resolved script file through `func_LuaDoScript`, restores the
   * caller's Lua stack top, and reports exceptions with file-context warnings.
   */
  [[nodiscard]] bool
  SCR_LuaDoScript(LuaPlus::LuaState* state, scfa::StrArg scriptPath, LuaPlus::LuaObject* outEnvironment);

  /**
   * Concatenates and executes one ordered Lua file list as a single chunk,
   * optionally setting one table environment before execution.
   */
  void SCR_LuaDoFileConcat(LuaPlus::LuaState* state, LuaPlus::LuaObject* outEnvironment, fa::vector<fa::string> files);

  /**
   * Resolves one script path, appends hook/mod overrides, then executes the
   * concatenated file chain.
   */
  void func_LuaDoScript(LuaPlus::LuaState* state, const char* scriptPath, LuaPlus::LuaObject* outEnvironment);

  /**
   * Adds one hook-directory prefix used when resolving doscript hook variants.
   */
  void SCR_AddHookDirectory(const char* hookDirectory);

  /**
   * Added in our engine implementation (a change of the featured mod while the game runs): these hook directories in
   * place of all there are, in this order. No script may load meanwhile, on any thread.
   */
  void SCR_SetHookDirectories(const fa::vector<fa::string>& hookDirectories);

  class CScrLuaObjectFactory
  {
  public:
    /**
     * Initializes the base factory and assigns a unique cached object index.
     */
    CScrLuaObjectFactory();

    /**
     * Copy-constructs base factory state by copying only the cached object index.
     */
    CScrLuaObjectFactory(const CScrLuaObjectFactory& other);

    /**
     * Assigns only the cached object index.
     */
    CScrLuaObjectFactory& operator=(const CScrLuaObjectFactory& other);

  protected:
    /**
     * Helper constructor for already-specializations that allocate their own
     * index externally before base construction.
     */
    explicit CScrLuaObjectFactory(int32_t factoryObjectIndex);

  public:
    /**
     * Helper used by metatable-factory constructors that follow:
     * `this[1] = ++CScrLuaObjectFactory::sNumIds`.
     */
    static int32_t AllocateFactoryObjectIndex();

    void SetFactoryObjectIndexForRecovery(
      const int32_t factoryObjectIndex
    ) noexcept
    {
      mFactoryObjectIndex = factoryObjectIndex;
    }

    /**
     * Returns one cached factory object from global `__factory_objects`,
     * creating/storing a new entry when the indexed slot is nil.
     */
    LuaPlus::LuaObject Get(LuaPlus::LuaState* state);

    /**
     * Added in our engine implementation: after a saved game's Lua state is loaded into `state`.
     */
    static std::size_t RebindLoadedFactoryObjects(LuaPlus::LuaState* state);

  protected:
    virtual LuaPlus::LuaObject Create(LuaPlus::LuaState* state) = 0;

  private:
    static int32_t sNumIds;
    int32_t mFactoryObjectIndex;
  };

  template <typename T>
  class CScrLuaMetatableFactory : public CScrLuaObjectFactory
  {
  public:
    static CScrLuaMetatableFactory& Instance()
    {
      static CScrLuaMetatableFactory sInstance{};
      return sInstance;
    }

  protected:
    /**
     * Creates the metatable for `T` through `SCR_CreateSimpleMetatable`. One out-of-line body per instantiation, which
     * is its only reference.
     */
    LuaPlus::LuaObject Create(
      LuaPlus::LuaState* state
    ) override
    {
      return SCR_CreateSimpleMetatable(state);
    }

  private:
    /**
     * Chains to `CScrLuaObjectFactory`, which claims the next factory-object index.
     */
    CScrLuaMetatableFactory() = default;
  };

  /**
   * Added in our engine implementation: a `func_Create*Object` function: the factory's metatable into `object`, unless
   * null. Instantiated in the file that calls it, where `T`'s factory specialization is visible.
   */
  template <class T>
  LuaPlus::LuaObject* SCR_WriteMetatable(
    LuaPlus::LuaObject* const object,
    LuaPlus::LuaState* const state
  )
  {
    if (object == nullptr) {
      return nullptr;
    }

    *object = CScrLuaMetatableFactory<T>::Instance().Get(state);
    return object;
  }

  template <>
  class CScrLuaMetatableFactory<CScriptObject*> final : public CScrLuaObjectFactory
  {
  public:
    /**
     * Returns the process-global metatable factory instance.
     */
    static CScrLuaMetatableFactory& Instance();

  protected:
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    /**
     * Constructs the CScriptObject metatable factory and assigns its cache index.
     */
    CScrLuaMetatableFactory();
    static CScrLuaMetatableFactory sInstance;
  };
} // namespace moho
