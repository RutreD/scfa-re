// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// The Lua 5.0 C API headers of LuaPlus build 1081, as FAF patched them. The
// engine implements all of Lua itself; only these declarations come from
// LuaPlus (src/lua/luaplus/LICENSE).
#include "lua/luaplus/include/lua.h"
#include "lua/luaplus/include/lauxlib.h"
#include "lua/luaplus/include/lualib.h"

#ifdef __cplusplus
}
#endif

#include <cstddef>
#include <cstdint>

#include "legacy/containers/String.h"
#include "lua/LuaArena.h"
#include "platform/NanSign.h"

#ifndef LUA_MULTRET
#define LUA_MULTRET (-1)
#endif

#ifndef LUA_REGISTRYINDEX
#define LUA_REGISTRYINDEX (-10000)
#endif

#ifndef LUA_GLOBALSINDEX
#define LUA_GLOBALSINDEX (-10001)
#endif

#ifndef LUA_ENVIRONINDEX
#define LUA_ENVIRONINDEX LUA_GLOBALSINDEX
#endif

#ifndef lua_upvalueindex
#define lua_upvalueindex(i) (LUA_GLOBALSINDEX - (i))
#endif

// `lua_getn` is a real function in this fork, not vanilla Lua's alias for
// luaL_getn. The two differ: luaL_getn consults the "sizes" weak table and then
// counts up from 1, whereas lua_getn goes straight at the table's array and
// hash parts. Aliasing them made every lua_getn call site reach the wrong body.
#ifdef lua_getn
#undef lua_getn
#endif
#ifdef __cplusplus
extern "C" {
#endif
int lua_getn(lua_State* L, int index);
#ifdef __cplusplus
}
#endif

#ifndef LUA_OK
#define LUA_OK 0
#define LUA_ERRRUN 1
#define LUA_ERRFILE 2
#define LUA_ERRSYNTAX 3
#define LUA_ERRMEM 4
#define LUA_ERRERR 5
#endif

#ifndef LUA_TNONE
#define LUA_TNONE (-1)
#define LUA_TNIL 0
#define LUA_TBOOLEAN 1
#define LUA_TLIGHTUSERDATA 2
#define LUA_TNUMBER 3
#define LUA_TSTRING 4
#define LUA_TTABLE 5
#endif

// LuaPlus 5.0 in this game build keeps separate tags for C functions/proto/upvalue.
#ifdef LUA_CFUNCTION
#undef LUA_CFUNCTION
#endif
#ifdef LUA_TFUNCTION
#undef LUA_TFUNCTION
#endif
#ifdef LUA_TUSERDATA
#undef LUA_TUSERDATA
#endif
#ifdef LUA_TTHREAD
#undef LUA_TTHREAD
#endif
#ifdef LUA_TPROTO
#undef LUA_TPROTO
#endif
#ifdef LUA_TUPVALUE
#undef LUA_TUPVALUE
#endif
#define LUA_CFUNCTION 6
#define LUA_TFUNCTION 7
#define LUA_TUSERDATA 8
#define LUA_TTHREAD 9
#define LUA_TPROTO 10
#define LUA_TUPVALUE 11

#define LUA_HOOKCALL 0
#define LUA_HOOKRET 1
#define LUA_HOOKLINE 2
#define LUA_HOOKCOUNT 3
#define LUA_HOOKTAILRET 4

#define LUA_MASKCALL (1 << LUA_HOOKCALL)
#define LUA_MASKRET (1 << LUA_HOOKRET)
#define LUA_MASKLINE (1 << LUA_HOOKLINE)
#define LUA_MASKCOUNT (1 << LUA_HOOKCOUNT)

#define LUA_NOREF (-2)
#define LUA_REFNIL (-1)

namespace scfa
{
  class Stream;
  class BinaryReader;
  class RType;
  class RRef;
  class WriteArchive;
  class ReadArchive;
  class SerConstructResult;
  class SerSaveConstructArgsResult;
} // namespace scfa

struct global_State;
union GCObject;
struct lua_State;

namespace moho
{
  class CMessageStream;
  class Sim;
  class CLuaTask;
  class CTaskStage;
} // namespace moho

void* lua_getglobaluserdata(lua_State* state);

/**
 * Looks up one named metafield on the object's metatable, leaving the
 * metatable stack slot consumed on success and restoring the stack on miss.
 */
int luaL_getmetafield(lua_State* L, int obj, const char* event);

/**
 * Starts one varargs lane for `format`, forwards to `luaO_pushvfstring`, and
 * returns the pushed string pointer from that worker.
 */
#ifdef __cplusplus
extern "C" {
#endif
const char* luaO_pushfstring(lua_State* L, const char* format, ...);
#ifdef __cplusplus
}
#endif

inline moho::Sim* lua_getglobaluserdata_typed(
  lua_State* state
)
{
  return static_cast<moho::Sim*>(::lua_getglobaluserdata(state));
}

// Preserve typed SDK call sites while matching LuaPlus API signature.
#define lua_getglobaluserdata lua_getglobaluserdata_typed

#ifdef __cplusplus
extern "C" {
#endif
/**
 * This Lua has no lua_pcall, no luaD_pcall and no luaD_rawrunprotected: this call has their job. It wraps luaD_call in
 * a C++ try and returns the `code` of a lua::lua_Error, and 1 for anything else that is thrown.
 */
int LuaCallProtected(lua_State* L, int nargs, int nresults);
/**
 * The other half of the pair, and the one the LuaPlus surface exports: a bare
 * luaD_call with no handler at all, so an error keeps unwinding to whatever
 * protected boundary the caller sits inside. Routing those through the
 * protected form instead swallowed script errors and left the message where the
 * result belongs: CScriptObject::TaskTick read that string as TASKSTATUS 0
 * ("run again now") and spun the sim forever on the first error in a script
 * task's TaskTick.
 */
void LuaCallUnprotected(lua_State* L, int nargs, int nresults);
#ifdef __cplusplus
}
#endif
#define lua_call LuaCallUnprotected

namespace LuaPlus
{
  class LuaState;
  class LuaStackObject;
  class LuaObject;

  // Keep 4-byte alignment to mirror MSVC x86-era binary layout.
#pragma pack(push, 4)
#if INTPTR_MAX == INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
  using ValuePointer = void*;
#else
  /**
   * It reads and assigns as the pointer it holds.
   */
  class ValuePointer
  {
  public:
    ValuePointer() = default;
    ValuePointer(
      std::nullptr_t
    ) noexcept
      : mBits(0u)
    {}

    template <class T>
    ValuePointer& operator=(
      T* const pointer
    ) noexcept
    {
      mBits = lua::PointerBits(pointer);
      return *this;
    }
    ValuePointer& operator=(
      std::nullptr_t
    ) noexcept
    {
      mBits = 0u;
      return *this;
    }

    template <class T>
    [[nodiscard]] operator T*() const noexcept
    {
      return static_cast<T*>(lua::PointerFromBits(mBits));
    }

    [[nodiscard]] std::uint32_t Bits() const noexcept
    {
      return mBits;
    }

    [[nodiscard]] friend bool operator==(
      const ValuePointer lhs,
      const ValuePointer rhs
    ) noexcept
    {
      return lhs.mBits == rhs.mBits;
    }
    [[nodiscard]] friend bool operator!=(
      const ValuePointer lhs,
      const ValuePointer rhs
    ) noexcept
    {
      return lhs.mBits != rhs.mBits;
    }
    [[nodiscard]] friend bool operator==(
      const ValuePointer lhs,
      std::nullptr_t
    ) noexcept
    {
      return lhs.mBits == 0u;
    }
    [[nodiscard]] friend bool operator!=(
      const ValuePointer lhs,
      std::nullptr_t
    ) noexcept
    {
      return lhs.mBits != 0u;
    }

  private:
    std::uint32_t mBits;
  };
#endif

#if INTPTR_MAX == INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
  template <class T>
  using ObjectPointer = T*;
#else
  /**
   * A field naming a Lua object or a block a Lua object owns, in 4 bytes on x64 (LuaArena.h).
   */
  template <class T>
  class ObjectPointer
  {
  public:
    ObjectPointer() = default;
    ObjectPointer(
      T* const pointer
    ) noexcept
      : mBits(lua::PointerBits(pointer))
    {}

    [[nodiscard]] operator T*() const noexcept
    {
      return Get();
    }
    [[nodiscard]] T* operator->() const noexcept
    {
      return Get();
    }

  private:
    [[nodiscard]] T* Get() const noexcept
    {
      return static_cast<T*>(lua::PointerFromBits(mBits));
    }

    std::uint32_t mBits;
  };
#endif

  union Value
  {
    ValuePointer p;
    float n;
    int b;
  };

  /**
   * lua.org/source/5.0/lobject.h.html#TObject
   */
  struct TObject
  {
    int tt;
    Value value;

    TObject(
      int number
    )
      : tt{LUA_TNUMBER}
    {
      value.n = static_cast<float>(number);
    }
    TObject(
      float number
    )
      : tt{LUA_TNUMBER}
    {
      value.n = platform::NanToPc(number);
    }
    TObject(
      bool boolean
    )
      : tt{LUA_TBOOLEAN}
    {
      value.b = boolean ? 1 : 0;
    }
    TObject()
      : tt{LUA_TNIL}
    {
      value.p = nullptr;
    }

    /**
     * Serializes one tagged Lua value lane into write-archive format,
     * including named-object indirection and type-specific payload dispatch.
     */
    void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef);

    /**
     * Deserializes one tagged Lua value lane from read-archive format,
     * including named-object lookup and type-specific payload dispatch.
     */
    void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);
  };

  /**
   * The 32 bits `luaH_mainposition` hashes for a pointer key.
   */
  [[nodiscard]] inline std::uint32_t ValuePointerBits(
    const Value& value
  ) noexcept
  {
#if INTPTR_MAX == INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(value.p));
#else
    return value.p.Bits();
#endif
  }

  /**
   * A light userdata's pointer goes in and out of a value through these: on x64 it can lie above 4 GB.
   */
  inline void SetLightPointer(
    Value& value,
    void* const pointer
  ) noexcept
  {
#if INTPTR_MAX == INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
    value.p = pointer;
#else
    value.p = const_cast<void**>(lua::ArenaLightCell(pointer));
#endif
  }
  [[nodiscard]] inline void* LightPointer(
    const Value& value
  ) noexcept
  {
#if INTPTR_MAX == INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
    return value.p;
#else
    return *static_cast<void**>(value.p);
#endif
  }

  // Both are load-bearing for Node's 20-byte stride.

  using StkId = TObject*;
#pragma pack(pop)
} // namespace LuaPlus
