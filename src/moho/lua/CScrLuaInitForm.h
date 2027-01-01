// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace LuaPlus
{
  class LuaState;
}

struct lua_State;

namespace moho
{
  class CScrLuaInitForm;

  class CScrLuaInitFormSet
  {
  public:
    /**
     * Initializes the set name and links this set into the global set list head.
     */
    explicit CScrLuaInitFormSet(const char* setName);

    /**
     * Returns the head of the global Lua-init-form-set intrusive list.
     */
    static CScrLuaInitFormSet* GetFirst();

    /**
     * Returns the next set in the intrusive set chain.
     */
    [[nodiscard]] CScrLuaInitFormSet* GetNext();

    /**
     * Copies the raw 4-dword set record fields.
     */
    CScrLuaInitFormSet& operator=(const CScrLuaInitFormSet& other);

    /**
     * Pushes a Lua init form at the set head.
     */
    void AddInit(CScrLuaInitForm* form);

    /**
     * Marks the set as registered and executes all form handlers in list order.
     */
    void RunInits(LuaPlus::LuaState* state);

    /**
     * Dumps grouped Lua binder documentation entries for this set.
     */
    void DumpDocs();

  public:
    const char* mSetName; // doc/context set label
    CScrLuaInitForm* mForms;
    std::uint8_t mRegistered;
    CScrLuaInitFormSet* mNextSet;

    static CScrLuaInitFormSet* sSets;
  };

  class CScrLuaInitForm
  {
  public:
    /**
     * Stores form metadata and inserts this form at the head of the owning set list.
     */
    CScrLuaInitForm(CScrLuaInitFormSet& set, const char* name, const char* groupName, const char* docString);

    /**
     * Copies the base Lua init form metadata and next-link field.
     */
    CScrLuaInitForm(const CScrLuaInitForm& other);

    /**
     * Returns the registered Lua symbol name for this init form.
     */
    [[nodiscard]] const char* GetName() const;

    /**
     * Returns the group/category label used for doc grouping.
     */
    [[nodiscard]] const char* GetGroupName() const;

    /**
     * Returns the per-symbol doc/source string.
     */
    [[nodiscard]] const char* GetDocString() const;
    /**
     * A virtual destructor here took slot 0 and pushed Run into slot 1 in every one of them. Nothing deletes through a
     * CScrLuaInitForm*; the forms are static objects that link themselves into their set.
     */
    ~CScrLuaInitForm() = default;

    virtual void Run(LuaPlus::LuaState* state) = 0;

  public:
    const char* mName;
    const char* mGroupName;
    const char* mDocString;
    CScrLuaInitForm* mNextInSet;
  };

  /**
   * Resolves LuaPlus wrapper state pointer from raw `lua_State` callback lane.
   */
  [[nodiscard]] LuaPlus::LuaState* SCR_ResolveBindingState(lua_State* luaContext) noexcept;

  /**
   * Returns first init-form set whose name exactly matches `setName`.
   */
  [[nodiscard]] CScrLuaInitFormSet* SCR_FindLuaInitFormSet(const char* setName) noexcept;

  /**
   * Added in our engine implementation: the one "Sim", "Core" and "User" init-form sets, for the binders of every file.
   * Finds the set if a file has made it, or makes it.
   */
  [[nodiscard]] CScrLuaInitFormSet& SCR_SimLuaInitSet();
  [[nodiscard]] CScrLuaInitFormSet& SCR_CoreLuaInitSet();
  [[nodiscard]] CScrLuaInitFormSet& SCR_UserLuaInitSet();
} // namespace moho
