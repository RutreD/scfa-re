// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>
#include <concepts>
#include <type_traits>
#include "legacy/math/X87Math.h"
#include "lua/LuaRuntimeTypes.h"

/**
 * Added in our engine implementation (replay keyframes), see LuaObject.cpp.
 */
extern "C" void lua_collectkeepingweaktables(lua_State* state);

extern "C" {
/**
 * Added in our engine implementation, headless `--bone-stats` (dedicated-server plan
 * WP8.5): while it is set, it is called with every C function that a script is about to
 * run. Null in the game, where nothing asks for it.
 */
using LuaCFunctionCallHook = void (*)(int (*function)(lua_State*));
void LUA_SetCFunctionCallHook(LuaCFunctionCallHook hook) noexcept;
}

namespace scfa
{
  class ReadArchive;
  class RType;
  class WriteArchive;
  class RRef;
} // namespace scfa

namespace LuaPlus
{
#pragma pack(push, 4)

  class LuaObject
  {
  public:
    inline static scfa::RType* sType = nullptr;

    class MiniLuaObject
    {
    public:
      LuaObject* m_next;  // Forward link in root-state owned LuaObject list.
      LuaObject** m_prev; // Back-link as pointer-to-link for O(1) unlink.
    };

    /**
     * Initializes an empty LuaObject with null state/list links and NIL type.
     */
    LuaObject();

    /**
     * Casts one raw C Lua state pointer to the owning `LuaState` wrapper and
     * forwards construction to the stack-lane constructor with index `-1`.
     */
    explicit LuaObject(lua_State* state);
    explicit LuaObject(LuaState* state);
    LuaObject(LuaState* state, int32_t stackIndex);

    /**
     * Binds this object to one caller-provided raw `TObject` lane and inserts
     * it into the owning root-state used-object list.
     */
    LuaObject(LuaState* state, TObject* obj);

    /**
     * Binds this object to one stack-value lane from `stackObject` and inserts
     * it into the owning root-state used-object list.
     */
    explicit LuaObject(const LuaStackObject& stackObject);

    /**
     * Copy-constructs a LuaObject by linking to the source object's state list
     * and copying its tagged value payload when a state is present.
     */
    LuaObject(const LuaObject& other);

    /**
     * Rebinds this object to the source object's Lua state/value and preserves
     * intrusive used-list ownership semantics.
     */
    LuaObject& operator=(const LuaObject& other);

    /**
     * Rebinds this object to one `LuaStackObject` slot by unlinking current
     * list ownership and linking to the resolved stack TValue lane.
     */
    LuaObject& operator=(const LuaStackObject& stackObject);

    /**
     * Unlinks this object from the owning state's intrusive used-object list
     * when bound and clears the tagged value to nil.
     */
    ~LuaObject();

    /**
     * Returns the active `LuaState` wrapper (`stateUserData`) from this
     * object's root C-state lane.
     */
    LuaState* GetActiveState() const;

    /**
     * Serializes LuaObject state binding and tagged payload into archive.
     */
    void MemberSerialize(scfa::WriteArchive* archive);

    /**
     * Deserializes LuaObject state binding and tagged payload from archive.
     */
    void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

    /**
     * Returns the active C Lua state pointer for this object's root state.
     */
    lua_State* GetActiveCState() const;

    /**
     * Rebinds this object to `state`'s root used-object intrusive list and
     * copies one caller-provided raw `TObject` payload into `m_object`.
     */
    void AddToUsedObjectList(LuaState* state, TObject* obj);

    /**
     * Rebinds this object to `state`'s root used-object intrusive list only
     * when root ownership changes, then copies one raw `TObject` payload.
     */
    void AssignTObject(LuaState* state, TObject* obj);

    /**
     * Rebinds this object to `state`'s root used-object intrusive list and
     * leaves the current `m_object` payload unchanged.
     */
    void AddToUsedList(LuaState* state);

    /**
     * Unlinks this object from the used-object list and clears its Lua state
     * and object payload back to nil.
     */
    void Reset();

    /**
     * Rules: - false if no state (m_state == nullptr) - false if type is NIL (tt == 0) - if type is BOOLEAN, return
     * underlying boolean value - true for any other non-NIL type
     */
    explicit operator bool() const noexcept;

    /**
     * Performs Lua semantic equality on this value and `other` after matching
     * type tags.
     */
    [[nodiscard]] bool operator==(const LuaObject& other) const;

    /**
     * Performs Lua semantic less-than comparison between this value and
     * `other`.
     */
    [[nodiscard]] bool operator<(const LuaObject& other) const;

    /**
     * @param key
     * @param obj
     */
    void SetTableHelper(const char* key, TObject* obj);
    void SetTableHelper(int32_t index, TObject* obj);

    /**
     * Writes one table entry by integer key directly through `luaV_settable`
     * using a caller-provided value slot.
     */
    void SetTableHelperRaw(int32_t index, StkId valueSlot);

    /**
     * Writes one table entry by Lua-object key through `luaV_settable` using
     * a caller-provided value slot.
     */
    void SetTableHelperRaw(const LuaObject& key, StkId valueSlot);

    /**
     * Sets Lua array-length metadata for this table object.
     */
    void SetN(int32_t n);

    /**
     * Pushes this object's `TObject` payload into `state->top`, validates root-state
     * ownership, extends stack space when needed, and returns the pre-increment slot.
     */
    StkId PushStack(lua_State* state) const;
    StkId PushStack(LuaState* state) const;

    /**
     * @param state
     * @param nArray
     * @param lnHash
     */
    void AssignNewTable(LuaState* state, int32_t nArray, uint32_t lnHash);

    /**
     * Rebinds to `state` root ownership when needed, then stores one numeric
     * Lua payload lane (`LUA_TNUMBER`).
     */
    void AssignNumber(LuaState* state, double number);

    /**
     * Rebinds to `state` root ownership when needed, then stores one integer
     * payload converted to Lua number lane (`LUA_TNUMBER`).
     */
    void AssignInteger(LuaState* state, int32_t value);
    void AssignNil(LuaState* state);

    /**
     * Rebinds to `state` root ownership when needed, then stores one boolean
     * payload lane (`LUA_TBOOLEAN`).
     */
    void AssignBoolean(LuaState* state, bool value);

    /**
     * Rebinds root-state ownership when needed and stores one interned
     * string payload (or `LUA_TNIL` for a null source pointer).
     */
    void AssignString(LuaState* state, const char* value);
    void AssignLightUserData(LuaState* state, void* value);

    /**
     * Rebinds this object to `state` root ownership and stores one
     * default-constructed reflected userdata payload of `type`.
     */
    scfa::RRef AssignNewUserData(LuaState* state, const scfa::RType* type);

    /**
     * Rebinds this object to `state` root ownership and stores one reflected
     * userdata payload built from `value`.
     */
    scfa::RRef AssignNewUserData(LuaState* state, const scfa::RRef& value);

    /**
     * Binds this object to one thread-state lane and updates root used-list
     * ownership if the thread root differs from current ownership.
     */
    void AssignThread(LuaState* state);

    /**
     * Writes one table entry by numeric index using a string-or-nil payload.
     */
    void SetString(int32_t index, const char* value);

    /**
     * Writes one table entry by string key using a string-or-nil payload.
     */
    void SetString(const char* key, const char* value);

    /**
     * Writes one table entry by LuaObject key using a string-or-nil payload
     * after validating shared-state ownership with `key`.
     */
    void SetString(const LuaObject& key, const char* value);

    /**
     * Writes one nil payload to a table field addressed by string key.
     */
    void SetNil(const char* key);

    /**
     * Writes one nil payload to a table slot addressed by integer key.
     */
    void SetNil(int32_t index);

    /**
     * Writes one nil payload to a table field addressed by LuaObject key
     * after validating shared-state ownership with `key`.
     */
    void SetNil(const LuaObject& key);

    /**
     * Writes one table entry by numeric index using a numeric payload.
     */
    void SetNumber(int32_t index, float value);

    /**
     * Writes one table entry by string key using a numeric payload.
     */
    void SetNumber(const char* key, float value);

    /**
     * Writes one table entry by LuaObject key using a numeric payload after
     * validating shared-state ownership with `key`.
     */
    void SetNumber(const LuaObject& key, float value);

    /**
     * Writes one table entry by integer key using an integer payload lane.
     */
    void SetInteger(int32_t index, int32_t value);

    /**
     * Writes one table entry by string key using an integer payload lane.
     */
    void SetInteger(const char* key, int32_t value);

    /**
     * Writes one table entry by LuaObject key using an integer payload lane
     * after validating shared-state ownership with `key`.
     */
    void SetInteger(const LuaObject& key, int32_t value);

    /**
     * Writes one boolean payload into this table by string key.
     */
    void SetBoolean(const char* key, bool value);

    /**
     * Writes one boolean payload into this table by numeric index.
     */
    void SetBoolean(int32_t index, bool value);

    /**
     * Writes one boolean payload into this table by LuaObject key after
     * validating shared-state ownership with `key`.
     */
    void SetBoolean(const LuaObject& key, bool value);

    /**
     * Writes one light-userdata payload into this table by numeric index.
     */
    void SetLightUserData(int32_t index, void* value);

    /**
     * Writes one light-userdata payload into this table by string key.
     */
    void SetLightUserData(const char* key, void* value);

    /**
     * Writes one light-userdata payload into this table by LuaObject key after
     * validating shared-state ownership with `key`.
     */
    void SetLightUserData(const LuaObject& key, void* value);

    /**
     * Writes one table field by string key after validating that both
     * objects share the same owning Lua state.
     */
    void SetObject(const char* key, const LuaObject& value);
    void SetObject(const char* key, LuaObject* value);

    /**
     * Writes one table entry by LuaObject key/value lanes after validating
     * shared-state ownership.
     */
    void SetObject(const LuaObject& key, const LuaObject& value);

    /**
     * @param index
     * @param value
     */
    void SetObject(int32_t index, const LuaObject& value);
    void SetObject(int32_t index, LuaObject* value);
    /**
     * Assigns `valueObj` as metatable for this object after validating shared
     * Lua-state ownership.
     */
    void SetMetaTable(const LuaObject& valueObj);

    /**
     * Returns this object's runtime metatable as a bound LuaObject.
     */
    [[nodiscard]] LuaObject GetMetaTable() const;

    /**
     * Creates one new Lua table and stores it under string key `key`.
     */
    [[nodiscard]] LuaObject CreateTable(const char* key, int32_t narray, int32_t lnhash);

    /**
     * Creates one new Lua table and stores it under integer key `index`.
     */
    [[nodiscard]] LuaObject CreateTable(int32_t index, int32_t narray, int32_t lnhash);

    /**
     * Creates one new Lua table and stores it under LuaObject key `key`.
     */
    [[nodiscard]] LuaObject CreateTable(const LuaObject& key, int32_t narray, int32_t lnhash);

    /**
     * Calls Lua `table.insert(this, key, obj)` using the active state and
     * restores the caller's original Lua stack top.
     */
    void Insert(int32_t key, const LuaObject& obj) const;

    /**
     * Appends `obj` to the end of this Lua table (`table.insert(this, obj)`)
     * using the active state and restores the caller's original Lua stack top.
     */
    void Insert(const LuaObject& obj) const;

    /**
     * Calls Lua `table.remove(this, index)` using the active state and
     * restores the caller's original Lua stack top.
     */
    void Remove(int32_t index) const;

    /**
     * Calls Lua `table.sort(this)` using the active state and restores the
     * caller's original Lua stack top.
     */
    void Sort() const;

    /**
     * @param index
     * @return
     */
    [[nodiscard]]
    LuaObject GetByIndex(int32_t index) const;

    /**
     * Looks up this table with a LuaObject key and returns the raw value.
     */
    [[nodiscard]] LuaObject GetByObject(const LuaObject& key) const;

    /**
     * Looks up this table with one Lua stack key lane and returns the raw
     * value as a bound LuaObject.
     */
    [[nodiscard]] LuaObject GetByObject(const LuaStackObject& obj) const;

    [[nodiscard]]
    LuaObject GetByName(const char* name) const;

    /**
     * Added in our engine implementation (lua_FastBindings): the slot `GetByName` reads, without building a LuaObject
     * (no link into the state's object list).
     */
    [[nodiscard]] const TObject* RawSlotByName(const char* name) const;

    /**
     * Added in our engine implementation: `RawSlotByName` for a table that has no LuaObject.
     */
    [[nodiscard]] static const TObject* RawSlotByName(lua_State* state, Table* table, const char* name);

    /**
     * Looks up a string key in a table object using the VM's interned-string
     * table path, then returns the raw table slot value as a LuaObject.
     */
    [[nodiscard]]
    LuaObject operator[](const char* name) const;

    /**
     * Validates object-state compatibility for table indexing with one
     * LuaObject key and returns the raw table slot value.
     */
    [[nodiscard]]
    LuaObject operator[](const LuaObject& key) const;

    /**
     * Validates integer indexing on a table object and returns the raw table
     * slot value for the numeric key.
     */
    [[nodiscard]]
    LuaObject operator[](int32_t index) const;

    /**
     * Validates root-state compatibility for table indexing with one
     * LuaStackObject key and returns the raw table slot value.
     */
    [[nodiscard]]
    LuaObject operator[](const LuaStackObject& key) const;

    /**
     * Traverses a dotted lookup path segment-by-segment; each segment is
     * treated as numeric index when parseable, otherwise as string key.
     */
    [[nodiscard]]
    LuaObject Lookup(const char* path) const;

    [[nodiscard]]
    int32_t GetN() const;

    /**
     * Pushes this object to the active Lua stack, reads Lua table length via
     * `lua_getn`, then restores stack top and returns that element count.
     */
    [[nodiscard]] int32_t GetCount() const;

    /**
     * Iterates all key/value pairs and returns total table-entry count.
     */
    [[nodiscard]] int32_t GetTableCount() const;

    /**
     * Returns the current interned string buffer when already string-typed; otherwise runs Lua's in-place
     * `luaV_tostring` coercion and returns `nullptr` when conversion fails.
     */
    [[nodiscard]] const char* ToString() const;

    /**
     * Raises one typed-operation error for this object value.
     */
    [[noreturn]] void TypeError(const char* operation) const;

    /**
     * Returns the raw Lua type tag for this object value.
     */
    [[nodiscard]] int Type() const;

    /**
     * Returns the runtime Lua typename string for this object value.
     */
    [[nodiscard]] const char* TypeName() const;

    /**
     * Creates one C closure using `tagMethod` stack upvalues and stores it in
     * this table object at `key`.
     */
    void Register(const char* key, CFunction value, int32_t tagMethod);

    /**
     * Table payloads are decoded recursively and reject nil keys/values.
     */
    void SCR_FromByteStream(LuaObject& out, LuaState* state, const scfa::BinaryReader* reader);

    /**
     * Added in our engine implementation: SCR_FromByteStream without its table-nesting cap, for a stream this process
     * encoded itself (the sim's `Sync` table).
     */
    void SCR_FromLocalByteStream(LuaObject& out, LuaState* state, const scfa::BinaryReader* reader);

    bool ToByteStream(scfa::Stream& stream);

    /**
     * Type checking methods
     */
    template <int kTypeTag>
    [[nodiscard]] bool IsTaggedType() const noexcept
    {
      return m_state && m_object.tt == kTypeTag;
    }

    /**
     * Returns true only for state-bound objects tagged as nil.
     */
    [[nodiscard]] bool IsNil() const noexcept;

    /**
     * Asserts state binding and returns whether this value is a boolean tag.
     */
    [[nodiscard]] bool IsBoolean() const;

    /**
     * Returns whether this value carries a numeric Lua tag.
     */
    [[nodiscard]] bool IsNumber() const noexcept;

    /**
     * Returns whether this value carries a string Lua tag.
     */
    [[nodiscard]] bool IsString() const noexcept;

    /**
     * Asserts state binding and returns whether this value carries a light-
     * userdata tag.
     */
    [[nodiscard]] bool IsLightUserData() const;

    /**
     * Returns whether this tagged Lua value is a table.
     */
    [[nodiscard]] bool IsTable() const noexcept
    {
      return m_object.tt == LUA_TTABLE;
    }

    /**
     * Asserts this object is state-bound, then accepts both Lua C-function
     * and Lua closure tags via `(tt | 1) == LUA_TFUNCTION`.
     */
    [[nodiscard]] bool IsFunction() const;

    /**
     * Returns true when this value is already numeric or can be coerced to a
     * numeric lane via `luaV_tonumber`.
     */
    [[nodiscard]] bool IsConvertibleToInteger() const;

    /**
     * Returns true when this value is already numeric or can be coerced to a
     * numeric lane via `luaV_tonumber`.
     */
    [[nodiscard]] bool IsConvertibleToNumber() const;

    /**
     * Returns true when this value is already string or number typed.
     */
    [[nodiscard]] bool IsConvertibleToString() const;

    /**
     * Returns true for both full userdata and light userdata tags.
     */
    [[nodiscard]] bool IsUserData() const noexcept;

    /**
     * Builds the reflection reference a full userdata stands for. The engine stores the object's `scfa::RType*` in the
     * `Udata` header's `len` field and lays the object itself out immediately after the header.
     */
    [[nodiscard]] scfa::RRef GetUserData() const;

    /**
     * Validates bound state ownership, raises Lua type error for non-nil/non-boolean
     * lanes, and returns Lua truthiness for nil/boolean payloads.
     */
    [[nodiscard]] bool GetBoolean() const;
    /**
     * Asserts state binding, enforces numeric type, and returns numeric payload.
     */
    [[nodiscard]] double GetNumber() const;

    /**
     * Asserts state binding, enforces numeric type, and returns int-truncated payload.
     */
    [[nodiscard]] int32_t GetInteger() const;

    /**
     * Asserts this object is bound to a Lua state, raises Lua's typed-operation error when the value is not a string,
     * and returns the underlying interned-string character buffer.
     */
    [[nodiscard]] const char* GetString() const;

    /**
     * Converts numeric values to string in-place when needed and returns the
     * current string length; returns zero when conversion fails.
     */
    [[nodiscard]] int32_t ToStrLen();

    /**
     * Returns numeric payload when already numeric, otherwise attempts Lua
     * numeric coercion and returns `0` on conversion failure.
     */
    [[nodiscard]] double ToNumber() const;

    /**
     * Returns one integer truncation of this value when numeric/coercible,
     * otherwise returns `0`.
     */
    [[nodiscard]] int32_t ToInteger() const;

  public:
    LuaObject* m_next;  // Intrusive list node next (managed by LuaState root).
    LuaObject** m_prev; // Intrusive list back-link (pointer-to-owner-link).
    LuaState* m_state;  // Owning root LuaState wrapper.
    TObject m_object;   // Cached tagged Lua value payload.
  };

  class LuaStackObject
  {
  public:
    LuaStackObject()
      : m_state(nullptr)
      , m_stackIndex(0)
    {}

    /**
     * Captures a `(LuaState*, stackIndex)` pair for deferred stack-value access.
     */
    LuaStackObject(LuaState* state, int32_t stackIndex);
    [[nodiscard]] bool IsNil() const;

    /**
     * Raises a Lua argument type error for the current stack slot.
     */
    [[noreturn]] void TypeError(const char* expectedType) const;
    [[noreturn]] void TypeError(const char* expectedType, int32_t) const;
    static void TypeError(LuaStackObject* self, const char* expectedType);

    /**
     * Reads the current stack slot as a string, raising a type error when
     * Lua cannot coerce the value.
     */
    [[nodiscard]] const char* GetString() const;

    /**
     * Reads the current stack slot as an integer number and raises a type
     * error when the Lua value is not numeric.
     */
    [[nodiscard]] int32_t GetInteger() const;

    /**
     * Validates numeric stack type and returns one numeric payload from the
     * current Lua stack slot.
     */
    [[nodiscard]] double ToNumber() const;

    [[nodiscard]] double GetNumber() const
    {
      return ToNumber();
    }

    /**
     * Reads the current stack slot as a boolean, allowing nil as false.
     */
    [[nodiscard]] bool GetBoolean() const;

    /**
     * Pushes one string key and performs a raw table lookup against this
     * stack slot, returning a stack-object view for the fetched value.
     */
    [[nodiscard]] LuaStackObject GetByName(const char* name) const;
    [[nodiscard]] static bool GetBoolean(
      const LuaStackObject* self
    )
    {
      return self != nullptr ? self->GetBoolean() : false;
    }

  public:
    LuaState* m_state;    // Wrapper state that owns the stack view.
    int32_t m_stackIndex; // Lua stack index captured by this view.
  };

  class LuaState
  {
  public:
    inline static scfa::RType* sType = nullptr;

    enum StandardLibraries : int32_t
    {
      LIB_NONE = 0,
      LIB_BASE = 1,
      LIB_OSIO = 2,
    };

    LuaState() = default;

    /**
     * Initializes a root-owned Lua state wrapper, creates a fresh `lua_State`,
     * installs userdata/GC callbacks, and runs standard-library init lane.
     */
    explicit LuaState(StandardLibraries initStandardLibrary);

    /**
     * Added in our engine implementation: the same, with `incrementalGc` choosing the incremental collector
     * (LuaGcIncremental.h) for the new state. Only the two UI states ask for it.
     */
    LuaState(StandardLibraries initStandardLibrary, bool incrementalGc);

    /**
     * Creates a coroutine thread state rooted in `parentState->m_rootState`, captures the new thread object from the
     * root stack, and binds `stateUserData` back to this wrapper.
     */
    explicit LuaState(LuaState* parentState);

    /**
     * Selects the constructor that leaves the wrapper unbound.
     */
    enum Unbound
    {
      UNBOUND
    };

    /**
     * Builds a wrapper bound to nothing: no thread, no root, no tracked objects. An archive load makes one
     * (`MemberConstruct`) and `LuaStateSerializer` binds it to its restored thread.
     */
    explicit LuaState(Unbound);

    /**
     * Builds an unbound wrapper for an archive load, handed back unowned.
     * Inlined into `SerConstructHelper<LuaState>::Construct`.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Refuses to save the root state itself; a thread wrapper is saved
     * unowned with no arguments.
     */
    void MemberSaveConstructArgs(
      scfa::WriteArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerSaveConstructArgsResult& result
    );

    /**
     * Clears root-owned live LuaObject lanes, detaches state userdata,
     * optionally closes owned lua_State, then destroys `m_threadObj`.
     */
    ~LuaState();

    /**
     * Binds this wrapper to one existing C lua_State lane, initializes root
     * sentinel links for main-thread ownership, and updates state userdata.
     */
    void SetState(lua_State* state);

    /**
     * Reads the root wrapper, then the thread against the root's own
     * `lua_State`, and binds this wrapper to that thread.
     */
    void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

    /**
     * Saves the root wrapper against the owner, and the thread against the
     * root's own `lua_State`.
     */
    void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef);

    lua_State* GetCState() const;

    [[nodiscard]]
    LuaObject GetGlobal(const char* name);

    [[nodiscard]]
    LuaObject GetGlobals();

    /**
     * Added in our engine implementation (lua_FastFactoryLookup): `globals[name][index]` read raw; null when the name
     * is not interned, `globals[name]` is no table or the slot is nil.
     */
    [[nodiscard]] const TObject* RawGlobalIndexSlot(const char* name, int32_t index) const;

    /**
     * Added in our engine implementation (replay keyframes): the registry's weak table
     * of array sizes that `table.insert` and `table.getn` keep, created if missing.
     */
    LuaObject GetTableSizes();

    /**
     * Returns the C++ wrapper pointer stored in `lua_State::stateUserData`.
     */
    [[nodiscard]] static LuaState* CastState(lua_State* state);

    LuaState* GetRootState();
    const LuaState* GetRootState() const;
    LuaState* GetActiveState();
    lua_State* GetActiveCState();
    const LuaObject* GetThreadObject() const;

    /**
     * Pushes nil to this state's Lua stack and returns the pushed stack view.
     */
    [[nodiscard]] LuaStackObject PushNil();

    /**
     * Pushes one numeric value to this state's Lua stack and returns it as a
     * stack-object view.
     */
    [[nodiscard]] LuaStackObject PushNumber(float n);

    LuaStackObject Stack(int32_t index);

    /**
     * Validates that stack slot `index` is coercible to string and returns
     * its char pointer + optional byte length.
     */
    [[nodiscard]] const char* CheckString(int32_t index, size_t* lengthOut);

    /**
     * Validates numeric argument `index` and returns its number lane.
     */
    [[nodiscard]] lua_Number CheckNumber(int index);

    /**
     * Returns optional numeric argument `index` or `defaultValue`.
     */
    [[nodiscard]] lua_Number OptNumber(int index, lua_Number defaultValue);

    int32_t GetTop() const;
    bool IsRootState() const;

    /**
     * Formats one Lua error message and raises it through `lua_error`.
     */
    [[noreturn]] static void Error(LuaState* state, const char* format, ...);

  private:
    /**
     * Initializes selected Lua standard libraries, script helper globals,
     * and always registers `LOG` / `_ALERT` on globals table.
     */
    void Init(StandardLibraries initStandardLibrary);

  public:
    lua_State* m_state; // Underlying C lua_State*.
    // One slot, two meanings: a thread state's is the `CLuaTask` running it, a root
    // state's is the task stage `ForkThread` puts new threads on (Sim::Setup, the session).
    union
    {
      moho::CLuaTask* m_luaTask;     // Thread state: its CLuaTask owner (if any).
      moho::CTaskStage* m_taskStage; // Root state: the stage for forked threads.
    };
    uint8_t m_ownState;                    // 1 when wrapper owns/destroys lua_State.
    LuaObject m_threadObj;                 // LuaObject representing this thread in parent/root state.
    LuaState* m_rootState;                 // Root wrapper for shared LuaObject tracking.
    LuaObject::MiniLuaObject m_headObject; // Sentinel head for live LuaObject intrusive list.
    LuaObject::MiniLuaObject m_tailObject; // Sentinel tail for live LuaObject intrusive list.
  };

  /**
   * Pushes one C-string to the Lua stack and returns a stack-object view for
   * the pushed slot.
   */
  [[nodiscard]] LuaStackObject PushStringAndCaptureStackObject(LuaState* state, const char* value);

  inline void LuaPush(
    lua_State* L,
    LuaPlus::LuaObject& obj
  )
  {
    obj.PushStack(L);
  }

  inline void LuaPush(
    lua_State* L,
    const LuaPlus::LuaObject& obj
  )
  {
    const_cast<LuaPlus::LuaObject&>(obj).PushStack(L);
  }

  inline void LuaPush(
    lua_State* L,
    LuaPlus::LuaObject* obj
  )
  {
    if (obj) {
      obj->PushStack(L);
    } else {
      lua_pushnil(L);
    }
  }

  inline void LuaPush(
    lua_State* L,
    const LuaPlus::LuaObject* obj
  )
  {
    if (obj) {
      const_cast<LuaPlus::LuaObject*>(obj)->PushStack(L);
    } else {
      lua_pushnil(L);
    }
  }

  inline void LuaPush(
    lua_State* L,
    const char* s
  )
  {
    lua_pushstring(L, s ? s : "");
  }

  inline void LuaPush(
    lua_State* L,
    char* s
  )
  {
    lua_pushstring(L, s ? s : "");
  }

  inline void LuaPush(
    lua_State* L,
    const fa::string& s
  )
  {
    lua_pushlstring(L, s.c_str(), static_cast<size_t>(s.size()));
  }

  inline void LuaPush(
    lua_State* L,
    const std::string& s
  )
  {
    lua_pushlstring(L, s.c_str(), static_cast<size_t>(s.size()));
  }

  inline void LuaPush(
    lua_State* L,
    bool v
  )
  {
    lua_pushboolean(L, v ? 1 : 0);
  }

  inline void LuaPush(
    lua_State* L,
    int v
  )
  {
    lua_pushnumber(L, static_cast<lua_Number>(v));
  }

  inline void LuaPush(
    lua_State* L,
    unsigned int v
  )
  {
    lua_pushnumber(L, static_cast<lua_Number>(v));
  }

  inline void LuaPush(
    lua_State* L,
    long v
  )
  {
    lua_pushnumber(L, static_cast<lua_Number>(v));
  }

  inline void LuaPush(
    lua_State* L,
    unsigned long v
  )
  {
    lua_pushnumber(L, static_cast<lua_Number>(v));
  }

  inline void LuaPush(
    lua_State* L,
    float v
  )
  {
    lua_pushnumber(L, static_cast<lua_Number>(v));
  }

  inline void LuaPush(
    lua_State* L,
    double v
  )
  {
    lua_pushnumber(L, static_cast<lua_Number>(v));
  }

  /**
   * Engine objects go across as their Lua peer, never as a raw pointer.
   *
   * Without this, `Unit*` had no viable overload of its own and bound to the
   * `bool` one above through a boolean conversion, so every callback that
   * hands a unit to a script -- `OnStartBuild`, `OnAdjacentTo`,
   * `RunScriptUnit`'s whole family -- pushed the literal `true` in its place.
   *
   * Being an exact match, this template outranks that boolean conversion; the
   * non-template `LuaObject*` / `const char*` overloads still outrank it in
   * turn, so only engine objects with a Lua peer land here.
   */
  template <class T>
    requires requires(T* p) {
      { p->GetLuaObject() } -> std::same_as<LuaPlus::LuaObject>;
    }
  inline void LuaPush(
    lua_State* L,
    T* obj
  )
  {
    if (obj == nullptr) {
      lua_pushnil(L);
      return;
    }
    obj->GetLuaObject().PushStack(L);
  }

  /**
   * The same rule for every other script object: push its `mLuaObj` peer.
   *
   * Only `Unit` declares `GetLuaObject()`, so the overload above was never
   * viable for `Entity*`, `Projectile*`, `Prop*`, `Shield*` and the rest --
   * and, exactly as described there, they fell through to `LuaPush(bool)` and
   * reached the script as the literal `true`.
   * `Unit:OnCollisionCheck(self, other)` then read `other.Army` off a boolean,
   * the same-army test failed, and it answered `true`: every projectile
   * collided with its own side's units and buildings, CollideFriendly
   * notwithstanding.
   *
   * Constrained to be mutually exclusive with the `GetLuaObject()` overload, so
   * `Unit*` keeps its existing binding.
   */
  template <class T>
    requires(!requires(T* p) {
              { p->GetLuaObject() } -> std::same_as<LuaPlus::LuaObject>;
            }) && requires(T* p) {
      { p->mLuaObj } -> std::convertible_to<const LuaPlus::LuaObject&>;
    }
  inline void LuaPush(
    lua_State* L,
    T* obj
  )
  {
    if (obj == nullptr) {
      lua_pushnil(L);
      return;
    }
    obj->mLuaObj.PushStack(L);
  }

  /**
   * LuaPlus's LuaAutoBlock: records a state's stack top and restores it when
   * the block leaves scope, by any path.
   *
   * Normal exits inline the same call.
   */
  class LuaAutoBlock
  {
  public:
    explicit LuaAutoBlock(
      LuaState* const state
    )
      : m_state(state->m_state)
      , m_stackTop(lua_gettop(m_state))
    {}

    ~LuaAutoBlock()
    {
      lua_settop(m_state, m_stackTop);
    }

    LuaAutoBlock(const LuaAutoBlock&) = delete;
    LuaAutoBlock& operator=(const LuaAutoBlock&) = delete;

  private:
    lua_State* m_state;
    int m_stackTop;
  };

  /**
   * The same for a raw lua_State, for the call helpers below. A script error leaves its message where the function
   * stood and goes on as a C++ exception, so a plain lua_settop after the call would not run.
   */
  class LuaStackTopGuard
  {
  public:
    explicit LuaStackTopGuard(
      lua_State* const state
    )
      : m_state(state)
      , m_stackTop(lua_gettop(state))
    {}

    ~LuaStackTopGuard()
    {
      lua_settop(m_state, m_stackTop);
    }

    LuaStackTopGuard(const LuaStackTopGuard&) = delete;
    LuaStackTopGuard& operator=(const LuaStackTopGuard&) = delete;

  private:
    lua_State* m_state;
    int m_stackTop;
  };

  template <class Ret = void>
  class LuaFunction : public LuaObject
  {
  public:
    /**
     * Wraps a Lua object as callable function and throws a Lua type error when the source object is not a function. The
     * five addresses are five instantiations.
     */
    explicit LuaFunction(
      const LuaObject& obj
    )
      : LuaObject(obj)
    {
      if (!IsFunction()) {
        TypeError("call");
      }
    }

    /**
     * Executes this Lua function with no arguments, expecting one return
     * value, and restores the caller stack top afterward.
     */
    void Call() const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_call(activeState, 0, 1);
    }

    /**
     * Executes this Lua function with zero arguments and returns one boolean
     * result while restoring caller stack top.
     */
    [[nodiscard]] bool Call_x_Bool() const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_call(activeState, 0, 1);
      const bool result = lua_toboolean(activeState, -1) != 0;
      return result;
    }

    /**
     * Executes this Lua function with one boolean argument and restores
     * caller stack top after a one-result call.
     */
    void Call_Bool(
      const bool value
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushboolean(activeState, value ? 1 : 0);
      lua_call(activeState, 1, 1);
    }

    /**
     * Executes this Lua function with one integer argument and restores
     * caller stack top after a one-result call.
     */
    void Call_Int(
      const int value
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushnumber(activeState, static_cast<lua_Number>(value));
      lua_call(activeState, 1, 1);
    }

    /**
     * Executes this Lua function with one Lua object argument and restores
     * caller stack top after a one-result call.
     */
    void Call_Object(
      const LuaObject& value
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      value.PushStack(activeState);
      lua_call(activeState, 1, 1);
    }

    /**
     * Executes this Lua function with two integer arguments and restores
     * caller stack top after a one-result call.
     */
    void Call_Int2(
      const int value0,
      const int value1
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushnumber(activeState, static_cast<lua_Number>(value0));
      lua_pushnumber(activeState, static_cast<lua_Number>(value1));
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with two numeric arguments and restores
     * caller stack top after a one-result call.
     */
    void Call_Num2(
      const float value0,
      const float value1
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushnumber(activeState, static_cast<lua_Number>(value0));
      lua_pushnumber(activeState, static_cast<lua_Number>(value1));
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with three string arguments and restores
     * caller stack top after a one-result call.
     */
    void Call_Str3(
      const char* value0,
      const char* value1,
      const char* value2
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushstring(activeState, value0);
      lua_pushstring(activeState, value1);
      lua_pushstring(activeState, value2);
      lua_call(activeState, 3, 1);
    }

    /**
     * Executes this Lua function with one integer argument and returns one
     * numeric result while restoring caller stack top.
     */
    [[nodiscard]] lua_Number Call_Int_Num(
      const int value
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushnumber(activeState, static_cast<lua_Number>(value));
      lua_call(activeState, 1, 1);
      const lua_Number result = lua_tonumber(activeState, -1);
      return result;
    }

    /**
     * Executes this Lua function with integer + string arguments and
     * restores caller stack top after a one-result call.
     */
    void Call_IntStr(
      const int value,
      const char* text
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushnumber(activeState, static_cast<lua_Number>(value));
      lua_pushstring(activeState, text);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with fixed `false` + string arguments and
     * restores caller stack top after a one-result call.
     */
    void Call_FalseStr(
      const char* text
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushboolean(activeState, 0);
      lua_pushstring(activeState, text);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with object + string arguments and restores
     * caller stack top after a one-result call.
     */
    void Call_ObjectStr(
      const LuaObject& objectArg,
      const char* textArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushstring(activeState, textArg);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with object + boolean arguments and
     * restores caller stack top after a one-result call.
     */
    void Call_ObjectBool(
      const LuaObject& objectArg,
      const bool boolArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushboolean(activeState, boolArg ? 1 : 0);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with string + false + two strings and
     * restores caller stack top after a one-result call.
     */
    void Call_StrFalseStr2(
      const char* value0,
      const char* value1,
      const char* value2
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushstring(activeState, value0);
      lua_pushboolean(activeState, 0);
      lua_pushstring(activeState, value1);
      lua_pushstring(activeState, value2);
      lua_call(activeState, 4, 1);
    }

    /**
     * Executes this Lua function with one object argument, returns one string
     * result, and restores caller stack top.
     */
    [[nodiscard]] const char* Call_Object_Str(
      const LuaObject& objectArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_call(activeState, 1, 1);
      const char* const result = lua_tostring(activeState, -1);
      return result;
    }

    /**
     * Executes this Lua function with one object argument, returns one
     * boolean result, and restores caller stack top.
     */
    [[nodiscard]] bool Call_Object_bool(
      const LuaObject& objectArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_call(activeState, 1, 1);
      const bool result = lua_toboolean(activeState, -1) != 0;
      return result;
    }

    /**
     * Executes this Lua function with object + numeric arguments and restores
     * caller stack top after a one-result call.
     */
    void Call_ObjectNum(
      const LuaObject& objectArg,
      const lua_Number numberArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushnumber(activeState, numberArg);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with string + object arguments and restores
     * caller stack top after a one-result call.
     */
    void Call_StrObject(
      const char* textArg,
      const LuaObject& objectArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushstring(activeState, textArg);
      objectArg.PushStack(activeState);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with one unsigned integer argument, returns
     * one numeric result, and restores caller stack top.
     */
    [[nodiscard]] lua_Number Call_Uint_Num(
      const unsigned int value
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushnumber(activeState, static_cast<lua_Number>(value));
      lua_call(activeState, 1, 1);
      const lua_Number result = lua_tonumber(activeState, -1);
      return result;
    }

    /**
     * Executes this Lua function with one object argument, returns one
     * numeric result, and restores caller stack top.
     */
    [[nodiscard]] lua_Number Call_Obj_Num(
      const LuaObject& objectArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_call(activeState, 1, 1);
      const lua_Number result = lua_tonumber(activeState, -1);
      return result;
    }

    /**
     * Executes this Lua function with object + numeric-char arguments and
     * restores caller stack top after a one-result call.
     */
    void Call_ObjectChar(
      const LuaObject& objectArg,
      const int charValue
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushnumber(activeState, static_cast<lua_Number>(charValue));
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with one object argument, converts the one
     * numeric return value to integer, and restores caller stack top.
     */
    [[nodiscard]] int Call_Object_Int(
      const LuaObject& objectArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_call(activeState, 1, 1);
      const int result = fa::TruncateToInt(lua_tonumber(activeState, -1));
      return result;
    }

    /**
     * Executes this Lua function with integer + object arguments and restores
     * caller stack top after a one-result call.
     */
    void Call_IntObject(
      const int intArg,
      const LuaObject& objectArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushnumber(activeState, static_cast<lua_Number>(intArg));
      objectArg.PushStack(activeState);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with object + two-string arguments and
     * restores caller stack top after a one-result call.
     */
    void Call_ObjectStr2(
      const LuaObject& objectArg,
      const char* text0,
      const char* text1
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushstring(activeState, text0);
      lua_pushstring(activeState, text1);
      lua_call(activeState, 3, 1);
    }

    /**
     * Executes this Lua function with object + optional entity Lua object
     * arguments and restores caller stack top after a one-result call.
     */
    void Call_ObjectEnt(
      const LuaObject& objectArg,
      const LuaObject* entityLuaObject
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      if (entityLuaObject) {
        entityLuaObject->PushStack(activeState);
      } else {
        lua_pushnil(activeState);
      }
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with fixed `true`, returns one Lua object
     * result, and restores caller stack top.
     */
    [[nodiscard]] LuaObject Call_True_Obj() const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushboolean(activeState, 1);
      lua_call(activeState, 1, 1);
      LuaObject result{LuaStackObject(GetActiveState(), -1)};
      return result;
    }

    /**
     * Executes this Lua function with two object arguments and restores
     * caller stack top after a one-result call.
     */
    void Call_Obj2(
      const LuaObject& objectArg0,
      const LuaObject& objectArg1
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg0.PushStack(activeState);
      objectArg1.PushStack(activeState);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with zero arguments, returns one Lua object
     * result, and restores caller stack top.
     */
    [[nodiscard]] LuaObject Call_Obj() const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_call(activeState, 0, 1);
      LuaObject result{LuaStackObject(GetActiveState(), -1)};
      return result;
    }

    /**
     * Executes this Lua function with object + string arguments, returns one
     * boolean result, and restores caller stack top.
     */
    [[nodiscard]] bool Call_ObjectStr_Bool(
      const LuaObject& objectArg,
      const char* textArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushstring(activeState, textArg);
      lua_call(activeState, 2, 1);
      const bool result = lua_toboolean(activeState, -1) != 0;
      return result;
    }

    /**
     * Executes this Lua function with one string argument and restores
     * caller stack top after a one-result call.
     */
    void Call_String(
      const std::string& textArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushlstring(activeState, textArg.c_str(), static_cast<size_t>(textArg.size()));
      lua_call(activeState, 1, 1);
    }

    /**
     * Executes this Lua function with object + boolean arguments, returns one
     * boolean result, and restores caller stack top.
     */
    [[nodiscard]] bool Call_ObjectBool_Bool(
      const LuaObject& objectArg,
      const bool boolArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushboolean(activeState, boolArg ? 1 : 0);
      lua_call(activeState, 2, 1);
      const bool result = lua_toboolean(activeState, -1) != 0;
      return result;
    }

    /**
     * Executes this Lua function with one string argument, returns one Lua
     * object result, and restores caller stack top.
     */
    [[nodiscard]] LuaObject Call_Str_Obj(
      const char* textArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushstring(activeState, textArg);
      lua_call(activeState, 1, 1);
      LuaObject result{LuaStackObject(GetActiveState(), -1)};
      return result;
    }

    /**
     * Executes this Lua function with object + string + number arguments and
     * restores caller stack top after a one-result call.
     */
    void Call_ObjectStrNum(
      const LuaObject& objectArg,
      const char* textArg,
      const lua_Number numberArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushstring(activeState, textArg);
      lua_pushnumber(activeState, numberArg);
      lua_call(activeState, 3, 1);
    }

    /**
     * Executes this Lua function with object + unsigned integer arguments and
     * restores caller stack top after a one-result call.
     */
    void Call_ObjectInt(
      const LuaObject& objectArg,
      const unsigned int intArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushnumber(activeState, static_cast<lua_Number>(intArg));
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with object + two numeric arguments and
     * restores caller stack top after a one-result call.
     */
    void Call_ObjectNum2(
      const LuaObject& objectArg,
      const lua_Number numberArg0,
      const lua_Number numberArg1
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushnumber(activeState, numberArg0);
      lua_pushnumber(activeState, numberArg1);
      lua_call(activeState, 3, 1);
    }

    /**
     * Executes this Lua function with object + integer arguments, returns one
     * boolean result, and restores caller stack top.
     */
    [[nodiscard]] bool Call_ObjectInt_Bool(
      const LuaObject& objectArg,
      const int intArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushnumber(activeState, static_cast<lua_Number>(intArg));
      lua_call(activeState, 2, 1);
      const bool result = lua_toboolean(activeState, -1) != 0;
      return result;
    }

    /**
     * Executes this Lua function with object + three string arguments and
     * restores caller stack top after a one-result call.
     */
    void Call_ObjectStr3(
      const LuaObject& objectArg,
      const char* text0,
      const char* text1,
      const char* text2
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushstring(activeState, text0);
      lua_pushstring(activeState, text1);
      lua_pushstring(activeState, text2);
      lua_call(activeState, 4, 1);
    }

    /**
     * Executes this Lua function with two object arguments plus one string
     * argument and restores caller stack top after a one-result call.
     */
    void Call_Object2Str(
      const LuaObject& objectArg0,
      const LuaObject& objectArg1,
      const char* textArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg0.PushStack(activeState);
      objectArg1.PushStack(activeState);
      lua_pushstring(activeState, textArg);
      lua_call(activeState, 3, 1);
    }

    /**
     * Executes this Lua function with one string + integer + three strings
     * and restores caller stack top after a one-result call.
     */
    void Call_StrIntStr3(
      const char* protocol,
      const int port,
      const char* playerName,
      const char* gameName,
      const char* mapName
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushstring(activeState, protocol);
      lua_pushnumber(activeState, static_cast<lua_Number>(port));
      lua_pushstring(activeState, playerName);
      lua_pushstring(activeState, gameName);
      lua_pushstring(activeState, mapName);
      lua_call(activeState, 5, 1);
    }

    /**
     * Executes this Lua function with one string + one boolean argument and
     * restores caller stack top after a one-result call.
     */
    void Call_StringBool(
      const std::string& textArg,
      const bool boolArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushlstring(activeState, textArg.c_str(), static_cast<size_t>(textArg.size()));
      lua_pushboolean(activeState, boolArg ? 1 : 0);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with two object arguments, returns one
     * boolean result, and restores caller stack top.
     */
    [[nodiscard]] bool Call_Obj2_Bool(
      const LuaObject& objectArg0,
      const LuaObject& objectArg1
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg0.PushStack(activeState);
      objectArg1.PushStack(activeState);
      lua_call(activeState, 2, 1);
      const bool result = lua_toboolean(activeState, -1) != 0;
      return result;
    }

    /**
     * Executes this Lua function with one string + two object arguments and
     * restores caller stack top after a one-result call.
     */
    void Call_StrObject2(
      const char* textArg,
      const LuaObject& objectArg0,
      const LuaObject& objectArg1
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushstring(activeState, textArg);
      objectArg0.PushStack(activeState);
      objectArg1.PushStack(activeState);
      lua_call(activeState, 3, 1);
    }

    /**
     * Executes this Lua function with string + boolean arguments, returns one
     * Lua object result, and restores caller stack top.
     */
    [[nodiscard]] LuaObject Call_StrBool_Obj(
      const char* textArg,
      const bool boolArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushstring(activeState, textArg);
      lua_pushboolean(activeState, boolArg ? 1 : 0);
      lua_call(activeState, 2, 1);
      LuaObject result{LuaStackObject(GetActiveState(), -1)};
      return result;
    }

    /**
     * Executes this Lua function with object + optional script-object Lua
     * argument, returns one boolean result, and restores caller stack top.
     */
    [[nodiscard]] bool Call_ObjScrobj_Bool(
      const LuaObject& objectArg,
      const LuaObject* scriptObjectLuaArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      if (scriptObjectLuaArg) {
        scriptObjectLuaArg->PushStack(activeState);
      } else {
        lua_pushnil(activeState);
      }
      lua_call(activeState, 2, 1);
      const bool result = lua_toboolean(activeState, -1) != 0;
      return result;
    }

    /**
     * Executes this Lua function with one boolean + one string argument and
     * restores caller stack top after a one-result call.
     */
    void Call_BoolString(
      const bool boolArg,
      const std::string& textArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushboolean(activeState, boolArg ? 1 : 0);
      lua_pushlstring(activeState, textArg.c_str(), static_cast<size_t>(textArg.size()));
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with one object argument, returns one Lua
     * object result, and restores caller stack top.
     */
    [[nodiscard]] LuaObject Call_Object_Obj(
      const LuaObject& objectArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_call(activeState, 1, 1);
      LuaObject result{LuaStackObject(GetActiveState(), -1)};
      return result;
    }

    /**
     * Executes this Lua function with object + integer + object arguments and
     * restores caller stack top after a one-result call.
     */
    void Call_ObjectIntObject(
      const LuaObject& objectArg0,
      const int intArg,
      const LuaObject& objectArg1
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg0.PushStack(activeState);
      lua_pushnumber(activeState, static_cast<lua_Number>(intArg));
      objectArg1.PushStack(activeState);
      lua_call(activeState, 3, 1);
    }

    /**
     * Executes this Lua function with four numeric arguments, returns one
     * boolean result, and restores caller stack top.
     */
    [[nodiscard]] bool Call_Num4_bool(
      const lua_Number value0,
      const lua_Number value1,
      const lua_Number value2,
      const lua_Number value3
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushnumber(activeState, value0);
      lua_pushnumber(activeState, value1);
      lua_pushnumber(activeState, value2);
      lua_pushnumber(activeState, value3);
      lua_call(activeState, 4, 1);
      const bool result = lua_toboolean(activeState, -1) != 0;
      return result;
    }

    /**
     * Executes this Lua function with three object arguments and restores
     * caller stack top after a one-result call.
     */
    void Call_Object3(
      const LuaObject& objectArg0,
      const LuaObject& objectArg1,
      const LuaObject& objectArg2
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg0.PushStack(activeState);
      objectArg1.PushStack(activeState);
      objectArg2.PushStack(activeState);
      lua_call(activeState, 3, 1);
    }

    /**
     * Executes this Lua function with object + string arguments and restores
     * caller stack top after a one-result call.
     */
    void Call_ObjectString(
      const LuaObject& objectArg,
      const std::string& textArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushlstring(activeState, textArg.c_str(), static_cast<size_t>(textArg.size()));
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with three integer lanes and restores caller
     * stack top after a one-result call.
     */
    void Call_Int3(
      const int arg0,
      const unsigned int arg1,
      const unsigned int arg2
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushnumber(activeState, static_cast<lua_Number>(arg0));
      lua_pushnumber(activeState, static_cast<lua_Number>(arg1));
      lua_pushnumber(activeState, static_cast<lua_Number>(arg2));
      lua_call(activeState, 3, 1);
    }

    /**
     * Executes this Lua function with object + optional weapon-Lua-object
     * arguments and restores caller stack top after a one-result call.
     */
    void Call_ObjectWeap(
      const LuaObject& objectArg,
      const LuaObject* weaponLuaArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, weaponLuaArg);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with object + optional unit-Lua-object
     * arguments and restores caller stack top after a one-result call.
     */
    void Call_ObjectUnit(
      const LuaObject& objectArg,
      const LuaObject* unitLuaArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, unitLuaArg);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with object + optional unit-Lua-object
     * arguments, returns one boolean result, and restores caller stack top.
     */
    [[nodiscard]] bool Call_Unit_Bool(
      const LuaObject& objectArg,
      const LuaObject* unitLuaArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, unitLuaArg);
      lua_call(activeState, 2, 1);
      const bool result = lua_toboolean(activeState, -1) != 0;
      return result;
    }

    /**
     * Executes this Lua function with object + optional weapon-Lua-object
     * arguments, returns one boolean result, and restores caller stack top.
     */
    [[nodiscard]] bool Call_ObjectWeap_Bool(
      const LuaObject& objectArg,
      const LuaObject* weaponLuaArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, weaponLuaArg);
      lua_call(activeState, 2, 1);
      const bool result = lua_toboolean(activeState, -1) != 0;
      return result;
    }

    /**
     * Executes this Lua function with object + optional unit-Lua-object +
     * two numeric arguments and restores caller stack top.
     */
    void Call_ObjectUnitNum2(
      const LuaObject& objectArg,
      const LuaObject* unitLuaArg,
      const lua_Number numberArg0,
      const lua_Number numberArg1
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, unitLuaArg);
      lua_pushnumber(activeState, numberArg0);
      lua_pushnumber(activeState, numberArg1);
      lua_call(activeState, 4, 1);
    }

    /**
     * Executes this Lua function with two object arguments, returns one Lua
     * object result, and restores caller stack top.
     */
    [[nodiscard]] LuaObject Call_Obj2_Obj(
      const LuaObject& objectArg0,
      const LuaObject& objectArg1
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg0.PushStack(activeState);
      objectArg1.PushStack(activeState);
      lua_call(activeState, 2, 1);
      LuaObject result{LuaStackObject(GetActiveState(), -1)};
      return result;
    }

    /**
     * Executes this Lua function with object + optional weak-entity Lua
     * object arguments and restores caller stack top after a one-result call.
     */
    void Call_ObjectWeakent(
      const LuaObject& objectArg,
      const LuaObject* weakEntityLuaArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, weakEntityLuaArg);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with object + two optional unit-Lua-object
     * arguments and restores caller stack top after a one-result call.
     */
    void Call_ObjectUnit2(
      const LuaObject& objectArg,
      const LuaObject* unitLuaArg0,
      const LuaObject* unitLuaArg1
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, unitLuaArg0);
      LuaPush(activeState, unitLuaArg1);
      lua_call(activeState, 3, 1);
    }

    /**
     * Executes this Lua function with fixed selector `"launcher linkGame"` plus one
     * caller string argument and restores caller stack top.
     */
    void Call_LauncherLinkGame(
      const char* value
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushstring(activeState, "GPGNetGame");
      lua_pushstring(activeState, value);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with object + optional entity-Lua-object +
     * string + numeric arguments and restores caller stack top.
     */
    void Call_ObjectEntStrNum(
      const LuaObject& objectArg,
      const LuaObject* entityLuaArg,
      const char* textArg,
      const lua_Number numberArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, entityLuaArg);
      lua_pushstring(activeState, textArg);
      lua_pushnumber(activeState, numberArg);
      lua_call(activeState, 4, 1);
    }

    /**
     * Executes this Lua function with object + optional prop-Lua-object +
     * string + numeric arguments and restores caller stack top.
     */
    void Call_ObjectPropStrNum(
      const LuaObject& objectArg,
      const LuaObject* propLuaArg,
      const char* textArg,
      const lua_Number numberArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, propLuaArg);
      lua_pushstring(activeState, textArg);
      lua_pushnumber(activeState, numberArg);
      lua_call(activeState, 4, 1);
    }

    /**
     * Executes this Lua function with unsigned-int + optional brain-Lua-object
     * + two string arguments and restores caller stack top.
     */
    void Call_IntBrainStr2(
      const unsigned int arg0,
      const LuaObject* brainLuaArg,
      const char* textArg0,
      const char* textArg1
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushnumber(activeState, static_cast<lua_Number>(arg0));
      LuaPush(activeState, brainLuaArg);
      lua_pushstring(activeState, textArg0);
      lua_pushstring(activeState, textArg1);
      lua_call(activeState, 4, 1);
    }

    /**
     * Executes this Lua function with optional userunit-Lua-object + object
     * arguments, returns one numeric result, and restores caller stack top.
     */
    [[nodiscard]] lua_Number Call_UserunitObject_Num(
      const LuaObject* userUnitLuaArg,
      const LuaObject& objectArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      LuaPush(activeState, userUnitLuaArg);
      objectArg.PushStack(activeState);
      lua_call(activeState, 2, 1);
      const lua_Number result = lua_tonumber(activeState, -1);
      return result;
    }

    /**
     * Executes this Lua function with object + numeric arguments, returns one
     * Lua object result, and restores caller stack top.
     */
    [[nodiscard]] LuaObject Call_ObjectNum_Obj(
      const LuaObject& objectArg,
      const lua_Number numberArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushnumber(activeState, numberArg);
      lua_call(activeState, 2, 1);
      LuaObject result{LuaStackObject(GetActiveState(), -1)};
      return result;
    }

    /**
     * Executes this Lua function with object + string + three numeric
     * arguments and restores caller stack top.
     */
    void Call_ObjectStrNum3(
      const LuaObject& objectArg,
      const char* textArg,
      const lua_Number numberArg0,
      const lua_Number numberArg1,
      const lua_Number numberArg2
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushstring(activeState, textArg);
      lua_pushnumber(activeState, numberArg0);
      lua_pushnumber(activeState, numberArg1);
      lua_pushnumber(activeState, numberArg2);
      lua_call(activeState, 5, 1);
    }

    /**
     * Executes this Lua function with object + string arguments, returns one
     * boolean result, and restores caller stack top.
     */
    [[nodiscard]] bool Call_ObjectString_Bool(
      const LuaObject& objectArg,
      const std::string& textArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushlstring(activeState, textArg.c_str(), static_cast<size_t>(textArg.size()));
      lua_call(activeState, 2, 1);
      const bool result = lua_toboolean(activeState, -1) != 0;
      return result;
    }

    /**
     * Executes this Lua function with object + optional unit-Lua-object +
     * string arguments and restores caller stack top.
     */
    void Call_ObjectUnitString(
      const LuaObject& objectArg,
      const LuaObject* unitLuaArg,
      const std::string& textArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, unitLuaArg);
      lua_pushlstring(activeState, textArg.c_str(), static_cast<size_t>(textArg.size()));
      lua_call(activeState, 3, 1);
    }

    /**
     * Executes this Lua function with object + optional weak-unit Lua object +
     * integer arguments and restores caller stack top.
     */
    void Call_ObjectIntWeakunit(
      const LuaObject& objectArg,
      const int intArg,
      const LuaObject* weakUnitLuaArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, weakUnitLuaArg);
      lua_pushnumber(activeState, static_cast<lua_Number>(intArg));
      lua_call(activeState, 3, 1);
    }

    /**
     * Executes this Lua function with object + optional Lua object + four
     * numeric arguments and restores caller stack top.
     */
    void Call_ObjectObjNum4(
      const LuaObject& objectArg,
      const LuaObject* objectLuaArg,
      const lua_Number num0,
      const lua_Number num1,
      const lua_Number num2,
      const lua_Number num3
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, objectLuaArg);
      lua_pushnumber(activeState, num0);
      lua_pushnumber(activeState, num1);
      lua_pushnumber(activeState, num2);
      lua_pushnumber(activeState, num3);
      lua_call(activeState, 6, 1);
    }

    /**
     * Executes this Lua function with object + optional weak-unit Lua object +
     * two numeric arguments and restores caller stack top.
     */
    void Call_ObjectWeakunitNum2(
      const LuaObject& objectArg,
      const lua_Number num0,
      const lua_Number num1,
      const LuaObject* weakUnitLuaArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, weakUnitLuaArg);
      lua_pushnumber(activeState, num0);
      lua_pushnumber(activeState, num1);
      lua_call(activeState, 4, 1);
    }

    /**
     * Executes this Lua function with object + two string arguments and
     * restores caller stack top.
     */
    void Call_ObjectString2(
      const LuaObject& objectArg,
      const std::string& textArg0,
      const std::string& textArg1
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      lua_pushlstring(activeState, textArg0.c_str(), static_cast<size_t>(textArg0.size()));
      lua_pushlstring(activeState, textArg1.c_str(), static_cast<size_t>(textArg1.size()));
      lua_call(activeState, 3, 1);
    }

    /**
     * Executes this Lua function with object + optional weak-unit Lua object +
     * string arguments and restores caller stack top.
     */
    void Call_ObjectStringWeakunit(
      const LuaObject& objectArg,
      const std::string& textArg,
      const LuaObject* weakUnitLuaArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, weakUnitLuaArg);
      lua_pushlstring(activeState, textArg.c_str(), static_cast<size_t>(textArg.size()));
      lua_call(activeState, 3, 1);
    }

    /**
     * Executes this Lua function with two numbers + string + object + number
     * + boolean arguments and restores caller stack top.
     */
    void Call_Num2StrObjectNumBool(
      const lua_Number num0,
      const lua_Number num1,
      const char* textArg,
      const LuaObject& objectArg,
      const lua_Number num2,
      const bool boolArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushnumber(activeState, num0);
      lua_pushnumber(activeState, num1);
      lua_pushstring(activeState, textArg);
      objectArg.PushStack(activeState);
      lua_pushnumber(activeState, num2);
      lua_pushboolean(activeState, boolArg ? 1 : 0);
      lua_call(activeState, 6, 1);
    }

    /**
     * Executes this Lua function with object + optional weak-unit Lua object
     * arguments and restores caller stack top.
     */
    void Call_ObjectWeakunit(
      const LuaObject& objectArg,
      const LuaObject* weakUnitLuaArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, weakUnitLuaArg);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with four object arguments and restores
     * caller stack top.
     */
    void Call_Object4(
      const LuaObject& objectArg0,
      const LuaObject& objectArg1,
      const LuaObject& objectArg2,
      const LuaObject& objectArg3
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg0.PushStack(activeState);
      objectArg1.PushStack(activeState);
      objectArg2.PushStack(activeState);
      objectArg3.PushStack(activeState);
      lua_call(activeState, 4, 1);
    }

    /**
     * Executes this Lua function with string + object arguments and restores
     * caller stack top.
     */
    void Call_StringObject(
      const std::string& textArg,
      const LuaObject& objectArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushlstring(activeState, textArg.c_str(), static_cast<size_t>(textArg.size()));
      objectArg.PushStack(activeState);
      lua_call(activeState, 2, 1);
    }

    /**
     * Executes this Lua function with object + optional unit-Lua-object +
     * integer + boolean + string arguments and restores caller stack top.
     */
    void Call_ObjectUnitIntBoolStr(
      const LuaObject& objectArg,
      const LuaObject* unitLuaArg,
      const int intArg,
      const bool boolArg,
      const char* textArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, unitLuaArg);
      lua_pushnumber(activeState, static_cast<lua_Number>(intArg));
      lua_pushboolean(activeState, boolArg ? 1 : 0);
      lua_pushstring(activeState, textArg);
      lua_call(activeState, 5, 1);
    }

    /**
     * Executes this Lua function with string + two object arguments, returns
     * one Lua object result, and restores caller stack top.
     */
    [[nodiscard]] LuaObject Call_StrObject2_Obj(
      const char* textArg,
      const LuaObject& objectArg0,
      const LuaObject& objectArg1
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushstring(activeState, textArg);
      objectArg0.PushStack(activeState);
      objectArg1.PushStack(activeState);
      lua_call(activeState, 3, 1);
      LuaObject result{LuaStackObject(GetActiveState(), -1)};
      return result;
    }

    /**
     * Executes this Lua function with object + optional Lua object + string +
     * boolean arguments and restores caller stack top.
     */
    void Call_Obj2StrBool(
      const LuaObject& objectArg0,
      const LuaObject* objectArg1,
      const std::string& textArg,
      const bool boolArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg0.PushStack(activeState);
      LuaPush(activeState, objectArg1);
      lua_pushlstring(activeState, textArg.c_str(), static_cast<size_t>(textArg.size()));
      lua_pushboolean(activeState, boolArg ? 1 : 0);
      lua_call(activeState, 4, 1);
    }

    /**
     * Executes this Lua function with object + optional weak-unit Lua object +
     * string arguments and restores caller stack top.
     */
    void Call_ObjectWeakunitStr(
      const LuaObject& objectArg,
      const char* textArg,
      const LuaObject* weakUnitLuaArg
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      objectArg.PushStack(activeState);
      LuaPush(activeState, weakUnitLuaArg);
      lua_pushstring(activeState, textArg);
      lua_call(activeState, 3, 1);
    }

    template <class... Ts>
    Ret operator()(
      const Ts&... args
    ) const
    {
      LuaState* st = GetActiveState();
      if (!st) {
        if constexpr (std::is_void_v<Ret>) {
          return;
        } else {
          return Ret{};
        }
      }

      lua_State* L = st->GetCState();
      const LuaStackTopGuard restoreTop(L);
      PushStack(L);
      (LuaPush(L, args), ...);

      constexpr int kResultCount = std::is_void_v<Ret> ? 0 : 1;
      lua_call(L, sizeof...(Ts), kResultCount);

      if constexpr (std::is_void_v<Ret>) {
        return;
      } else if constexpr (std::is_same_v<Ret, LuaObject>) {
        Ret result{LuaStackObject(st, -1)};
        return result;
      } else if constexpr (std::is_same_v<Ret, bool>) {
        // Every hand-written Call_*_Bool sibling in this class converts the
        // single result with lua_toboolean before restoring the stack (see
        // Call_ObjectBool_Bool). Returning Ret{} here instead made every
        // LuaFunction<bool> call answer false whatever the script returned -
        // which is how a combo box lost the ability to suppress being shown
        // (its OnHide could never report "handled"), so every dropdown in the
        // options dialog stood open.
        const bool result = lua_toboolean(L, -1) != 0;
        return result;
      } else if constexpr (std::is_arithmetic_v<Ret>) {
        const Ret result = static_cast<Ret>(lua_tonumber(L, -1));
        return result;
      } else {
        return Ret{};
      }
    }

    void Call(
      LuaObject& obj,
      const char* s,
      const char* a4,
      const char* a5
    ) const
    {
      (void)(*this)(obj, s, a4, a5);
    }

    void Call(
      LuaObject& obj,
      const char* arg0
    ) const
    {
      (void)(*this)(obj, arg0);
    }

    /**
     * Calls the Lua lobby factory with the fixed UDP signature and returns
     * the created lobby object while restoring the caller stack top.
     */
    [[nodiscard]] LuaObject Call_UDP(
      const bool useUdp,
      const int localPort,
      const fa::string& playerName,
      const char* playerUidText,
      const LuaObject* natTraversalObject,
      const int natPort
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);

      lua_pushboolean(activeState, useUdp ? 1 : 0);
      lua_pushstring(activeState, "UDP");
      lua_pushnumber(activeState, static_cast<lua_Number>(localPort));
      lua_pushlstring(activeState, playerName.c_str(), static_cast<size_t>(playerName.size()));
      lua_pushstring(activeState, playerUidText ? playerUidText : "");
      if (natTraversalObject) {
        natTraversalObject->PushStack(activeState);
      } else {
        lua_pushnil(activeState);
      }
      lua_pushnumber(activeState, static_cast<lua_Number>(natPort));

      lua_call(activeState, 7, 1);
      LuaObject result{LuaStackObject(GetActiveState(), -1)};
      return result;
    }
  };

  template <>
  class LuaFunction<const char*> : public LuaObject
  {
  public:
    /**
     * Wraps a Lua object as callable function and raises type error for
     * non-function values.
     */
    explicit LuaFunction(
      const LuaObject& obj
    )
      : LuaObject(obj)
    {
      if (!IsFunction()) {
        TypeError("call");
      }
    }

    /**
     * Calls Lua function with one string argument and returns Lua string result.
     */
    [[nodiscard]] const char* operator()(
      const char* s
    ) const
    {
      lua_State* const activeState = GetActiveCState();
      const LuaStackTopGuard restoreTop(activeState);
      PushStack(activeState);
      lua_pushstring(activeState, s);
      lua_call(activeState, 1, 1);
      const char* const result = lua_tostring(activeState, -1);
      return result;
    }
  };

#pragma pack(pop)
} // namespace LuaPlus

/**
 * Advances one Lua table iterator lane and returns non-zero while a next
 * `(key, value)` pair exists.
 */
extern "C" int
LuaPlusH_next(LuaPlus::LuaState* state, LuaPlus::LuaObject* table, LuaPlus::LuaObject* key, LuaPlus::LuaObject* value);

/**
 * The two `lua_CFunction` entries of the `serialize` library table (`serializelib`), defined in
 * `scfa/core/containers/ArchiveSerialization.cpp` next to the reflection archive plumbing they drive.
 */
int LuaSerializeToString(lua_State* L);
int LuaSerializeFromString(lua_State* L);

namespace moho
{
  using GcUserParallelForFn =
    void (*)(std::size_t count, std::size_t grain, void (*fn)(void*, std::size_t, std::size_t), void* context);
  using GcUserWorkerCountFn = unsigned int (*)();

  struct UserGcDispatcher
  {
    GcUserParallelForFn parallelFor{nullptr};
    GcUserWorkerCountFn workerCount{nullptr};
    const bool* enabledFlag{nullptr};
    const bool* sweepEnabledFlag{nullptr};
  };

  void RegisterUserGcDispatcher(const UserGcDispatcher& dispatcher) noexcept;
} // namespace moho
