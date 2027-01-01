// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "lua/LuaRuntimeTypeInfo.h"

#include <cstddef>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "legacy/containers/String.h"
#include "lua/LuaObject.h"

/**
 * Constructs the table runtime type descriptor and preregisters it with
 * reflection registry using `typeid(Table)`.
 */
TableTypeInfo::TableTypeInfo()
{
  scfa::PreRegisterRType(typeid(Table), this);
}

/**
 * Constructs the TString runtime type descriptor and preregisters it with
 * reflection registry using `typeid(TString)`.
 */
TStringTypeInfo::TStringTypeInfo()
{
  scfa::PreRegisterRType(typeid(TString), this);
}

const char* TStringTypeInfo::GetName() const
{
  return "TString";
}

/**
 * Sets reflected runtime size for `TString`, initializes base RType state,
 * and finalizes field/base descriptors.
 */
void TStringTypeInfo::Init()
{
  // The registered size is the string header -- the character payload `str`
  // follows the header (see LuaRuntimeTypes.h), not sizeof(TString).
  size_ = offsetof(TString, str);
  scfa::RType::Init();
  Finish();
}

const char* TableTypeInfo::GetName() const
{
  return "Table";
}

/**
 * Sets reflected runtime size for `Table`, initializes base RType state,
 * and finalizes field/base descriptors.
 */
void TableTypeInfo::Init()
{
  size_ = sizeof(Table);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the closure runtime type descriptor and preregisters it with
 * reflection registry using `typeid(LClosure)`.
 */
LClosureTypeInfo::LClosureTypeInfo()
{
  scfa::PreRegisterRType(typeid(LClosure), this);
}

const char* LClosureTypeInfo::GetName() const
{
  return "LClosure";
}

/**
 * Sets reflected runtime size for `LClosure`, initializes base RType state,
 * and finalizes field/base descriptors.
 */
void LClosureTypeInfo::Init()
{
  size_ = sizeof(LClosure);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the upvalue runtime type descriptor and preregisters it with
 * reflection registry using `typeid(UpVal)`.
 */
UpValTypeInfo::UpValTypeInfo()
{
  scfa::PreRegisterRType(typeid(UpVal), this);
}

const char* UpValTypeInfo::GetName() const
{
  return "UpVal";
}

/**
 * Sets reflected runtime size for `UpVal`, initializes base RType state,
 * and finalizes field/base descriptors.
 */
void UpValTypeInfo::Init()
{
  size_ = sizeof(UpVal);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the proto runtime type descriptor and preregisters it with
 * reflection registry using `typeid(Proto)`.
 */
ProtoTypeInfo::ProtoTypeInfo()
{
  scfa::PreRegisterRType(typeid(Proto), this);
}

const char* ProtoTypeInfo::GetName() const
{
  return "Proto";
}

/**
 * Sets reflected runtime size for `Proto`, initializes base RType state,
 * and finalizes field/base descriptors.
 */
void ProtoTypeInfo::Init()
{
  size_ = sizeof(Proto);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the C lua_State runtime type descriptor and preregisters it with
 * reflection registry using `typeid(lua_State)`.
 */
lua_StateTypeInfo::lua_StateTypeInfo()
{
  scfa::PreRegisterRType(typeid(lua_State), this);
}

const char* lua_StateTypeInfo::GetName() const
{
  return "lua_State";
}

/**
 * Sets reflected runtime size for C `lua_State`, initializes base RType
 * state, and finalizes field/base descriptors.
 */
void lua_StateTypeInfo::Init()
{
  size_ = sizeof(lua_State);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the Udata runtime type descriptor and preregisters it with
 * reflection registry using `typeid(Udata)`.
 */
UdataTypeInfo::UdataTypeInfo()
{
  scfa::PreRegisterRType(typeid(Udata), this);
}

const char* UdataTypeInfo::GetName() const
{
  return "Udata";
}

/**
 * Sets reflected runtime size for `Udata`, initializes base RType state,
 * and finalizes field/base descriptors.
 */
void UdataTypeInfo::Init()
{
  size_ = sizeof(Udata);
  scfa::RType::Init();
  Finish();
}

// ---------------------------------------------------------------------------
// Startup registration
//
// Each descriptor registers its typeid from its constructor, so the descriptor
// only enters the reflection map if something constructs it.

namespace
{
  struct LuaTypeInfoBootstrap
  {
    LuaTypeInfoBootstrap()
    {
      register_TStringTypeInfoStartup();
      register_TableTypeInfoStartup();
      register_LClosureTypeInfoStartup();
      register_UpValTypeInfoStartup();
      register_ProtoTypeInfoStartup();
      register_lua_StateTypeInfoStartup();
      register_UdataTypeInfoStartup();
    }
  };

  LuaTypeInfoBootstrap gLuaRuntimeTypeInfoBootstrap;
} // namespace

void register_TStringTypeInfoStartup()
{
  static TStringTypeInfo sInstance;
}

void register_TableTypeInfoStartup()
{
  static TableTypeInfo sInstance;
}

void register_LClosureTypeInfoStartup()
{
  static LClosureTypeInfo sInstance;
}

void register_UpValTypeInfoStartup()
{
  static UpValTypeInfo sInstance;
}

void register_ProtoTypeInfoStartup()
{
  static ProtoTypeInfo sInstance;
}

void register_lua_StateTypeInfoStartup()
{
  static lua_StateTypeInfo sInstance;
}

void register_UdataTypeInfoStartup()
{
  static UdataTypeInfo sInstance;
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_TStringTypeInfoStartup_8f60e9,
  register_TStringTypeInfoStartup
)
SCFA_PREREGISTER_INIT(
  register_TableTypeInfoStartup_8f60e9,
  register_TableTypeInfoStartup
)
SCFA_PREREGISTER_INIT(
  register_LClosureTypeInfoStartup_8f60e9,
  register_LClosureTypeInfoStartup
)
SCFA_PREREGISTER_INIT(
  register_UpValTypeInfoStartup_8f60e9,
  register_UpValTypeInfoStartup
)
SCFA_PREREGISTER_INIT(
  register_ProtoTypeInfoStartup_8f60e9,
  register_ProtoTypeInfoStartup
)
SCFA_PREREGISTER_INIT(
  register_lua_StateTypeInfoStartup_8f60e9,
  register_lua_StateTypeInfoStartup
)
SCFA_PREREGISTER_INIT(
  register_UdataTypeInfoStartup_8f60e9,
  register_UdataTypeInfoStartup
)

extern "C" {
TString* luaS_newlstr(lua_State* L, const char* str, std::size_t len);
Udata* luaS_newudata(lua_State* L, scfa::RType* type);
Table* luaH_new(lua_State* L, int narray, int lnhash);
const LuaPlus::TObject* luaH_getstr(Table* t, TString* key);
Closure* luaF_newLclosure(lua_State* L, int nelems, const LuaPlus::TObject* environment);
UpVal* luaF_newupval(lua_State* L);
Proto* luaF_newproto(lua_State* L);
lua_State* luaE_newthread(lua_State* L);
extern const LuaPlus::TObject luaO_nilobject;
}

TString* ResolveSerializedNameForLuaObject(lua_State* const state, LuaPlus::Value value);

void TString::MemberConstruct(
  scfa::ReadArchive& archive,
  const int,
  const scfa::RRef& ownerRef,
  scfa::SerConstructResult& result
)
{
  lua_State* const state = ownerRef.TryUpcastLuaThreadState();
  fa::string characters;
  archive.ReadString(&characters);
  result.SetOwned(scfa::MakeRRef(luaS_newlstr(state, characters.c_str(), characters.size())), 0u);
}

void TString::MemberSaveConstructArgs(
  scfa::WriteArchive& archive,
  const int,
  const scfa::RRef&,
  scfa::SerSaveConstructArgsResult& result
)
{
  fa::string characters(str, len);
  archive.WriteString(&characters);
  result.SetOwned(0u);
}

void Table::MemberConstruct(
  scfa::ReadArchive& archive,
  const int,
  const scfa::RRef& ownerRef,
  scfa::SerConstructResult& result
)
{
  lua_State* const state = ownerRef.TryUpcastLuaThreadState();

  bool savedByName = false;
  archive.ReadBool(&savedByName);
  if (savedByName) {
    TString* name = nullptr;
    archive.ReadPointer(&name, &ownerRef);

    const LuaPlus::TObject* const objectsByName =
      luaH_getstr(static_cast<Table*>(state->_gt.value.p), luaS_newlstr(state, "__serialize_object_for_name", 0x1Bu));
    const LuaPlus::TObject* const named = (objectsByName->tt == LUA_TTABLE)
      ? luaH_getstr(static_cast<Table*>(objectsByName->value.p), name)
      : &luaO_nilobject;
    if (named->tt == LUA_TNIL) {
      throw scfa::SerializationError("No script object of that name");
    }
    if (named->tt != LUA_TTABLE) {
      throw scfa::SerializationError("Named script object was a table when saved but is not now.");
    }

    result.SetOwned(scfa::MakeRRef(static_cast<Table*>(named->value.p)), 1u);
    return;
  }

  int arraySize = 0;
  archive.ReadInt(&arraySize);
  lu_byte hashSizeLog2 = 0u;
  archive.ReadUByte(&hashSizeLog2);
  constexpr lu_byte kMaxHashSizeLog2 = 26u; // 2^26 slots are over 1 GB
  if (arraySize < 0 || hashSizeLog2 > kMaxHashSizeLog2) {
    throw scfa::SerializationError("State check did not pass: a table's sizes are out of range");
  }
  archive.CheckCount(arraySize);
  result.SetOwned(scfa::MakeRRef(luaH_new(state, arraySize, hashSizeLog2)), 0u);
}

void Table::MemberSaveConstructArgs(
  scfa::WriteArchive& archive,
  const int,
  const scfa::RRef& ownerRef,
  scfa::SerSaveConstructArgsResult& result
)
{
  lua_State* const state = ownerRef.TryUpcastLuaThreadState();

  LuaPlus::Value self{};
  self.p = this;
  if (TString* const name = ResolveSerializedNameForLuaObject(state, self)) {
    archive.WriteBool(true);
    archive.WritePointer(name, scfa::TrackedPointerState::Unowned, ownerRef);
    result.SetOwned(1u);
    return;
  }

  archive.WriteBool(false);
  archive.WriteInt(sizearray);
  archive.WriteUByte(lsizenode);
  result.SetOwned(0u);
}

void LClosure::MemberConstruct(
  scfa::ReadArchive& archive,
  const int,
  const scfa::RRef& ownerRef,
  scfa::SerConstructResult& result
)
{
  lua_State* const state = ownerRef.TryUpcastLuaThreadState();
  lu_byte upvalueCount = 0u;
  archive.ReadUByte(&upvalueCount);
  Closure* const closure = luaF_newLclosure(state, upvalueCount, &state->_gt);
  result.SetOwned(scfa::MakeRRef(&closure->l), 0u);
}

void LClosure::MemberSaveConstructArgs(
  scfa::WriteArchive& archive,
  const int,
  const scfa::RRef&,
  scfa::SerSaveConstructArgsResult& result
)
{
  archive.WriteUByte(nupvalues);
  result.SetOwned(0u);
}

void UpVal::MemberConstruct(
  scfa::ReadArchive&,
  const int,
  const scfa::RRef& ownerRef,
  scfa::SerConstructResult& result
)
{
  result.SetOwned(scfa::MakeRRef(luaF_newupval(ownerRef.TryUpcastLuaThreadState())), 0u);
}

void UpVal::MemberSaveConstructArgs(
  scfa::WriteArchive&,
  const int,
  const scfa::RRef&,
  scfa::SerSaveConstructArgsResult& result
)
{
  result.SetOwned(0u);
}

void UpVal::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  archive->Read(scfa::RTypeOf<LuaPlus::TObject>(), v, ownerRef);
}

void UpVal::MemberSerialize(
  scfa::WriteArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
) const
{
  archive->Write(scfa::RTypeOf<LuaPlus::TObject>(), v, ownerRef);
}

void Proto::MemberConstruct(
  scfa::ReadArchive&,
  const int,
  const scfa::RRef& ownerRef,
  scfa::SerConstructResult& result
)
{
  result.SetOwned(scfa::MakeRRef(luaF_newproto(ownerRef.TryUpcastLuaThreadState())), 0u);
}

void Proto::MemberSaveConstructArgs(
  scfa::WriteArchive&,
  const int,
  const scfa::RRef&,
  scfa::SerSaveConstructArgsResult& result
)
{
  result.SetOwned(0u);
}

void lua_State::MemberConstruct(
  scfa::ReadArchive& archive,
  const int,
  const scfa::RRef& ownerRef,
  scfa::SerConstructResult& result
)
{
  lua_State* const state = ownerRef.TryUpcastLuaThreadState();
  bool isMainThread = false;
  archive.ReadBool(&isMainThread);
  if (isMainThread) {
    result.SetUnowned(scfa::MakeRRef(state), 1u);
    return;
  }
  result.SetOwned(scfa::MakeRRef(luaE_newthread(state)), 0u);
}

void lua_State::MemberSaveConstructArgs(
  scfa::WriteArchive& archive,
  const int,
  const scfa::RRef& ownerRef,
  scfa::SerSaveConstructArgsResult& result
)
{
  lua_State* const state = ownerRef.TryUpcastLuaThreadState();
  if (l_G->mainthread != state) {
    throw scfa::SerializationError("State check did not pass: value.l_G->mainthread == &state");
  }

  const bool isMainThread = (this == state);
  archive.WriteBool(isMainThread);
  if (isMainThread) {
    result.SetUnowned(1u);
    return;
  }

  if (nCcalls != 0u) {
    throw scfa::SerializationError("Lua thread with live C calls cannot be saved");
  }
  result.SetOwned(0u);
}

void Udata::MemberConstruct(
  scfa::ReadArchive& archive,
  const int,
  const scfa::RRef& ownerRef,
  scfa::SerConstructResult& result
)
{
  lua_State* const state = ownerRef.TryUpcastLuaThreadState();
  const scfa::TypeHandle payloadType = archive.ReadTypeHandle();
  result.SetOwned(scfa::MakeRRef(luaS_newudata(state, payloadType.type)), 0u);
}

void Udata::MemberSaveConstructArgs(
  scfa::WriteArchive& archive,
  const int,
  const scfa::RRef&,
  scfa::SerSaveConstructArgsResult& result
)
{
  archive.WriteRefCounts(type);
  result.SetOwned(0u);
}

struct TStringSaveConstruct : scfa::SerSaveConstructHelper<TString>
{};

struct TStringConstruct : scfa::SerConstructHelper<TString>
{};

struct TStringSerializer : scfa::SerSaveLoadHelper<TString>
{};

struct TableSaveConstruct : scfa::SerSaveConstructHelper<Table>
{};

struct TableConstruct : scfa::SerConstructHelper<Table>
{};

struct LClosureSaveConstruct : scfa::SerSaveConstructHelper<LClosure>
{};

struct LClosureConstruct : scfa::SerConstructHelper<LClosure>
{};

struct UpValSaveConstruct : scfa::SerSaveConstructHelper<UpVal>
{};

struct UpValConstruct : scfa::SerConstructHelper<UpVal>
{};

struct UpValSerializer : scfa::SerSaveLoadHelper<UpVal>
{};

struct ProtoSaveConstruct : scfa::SerSaveConstructHelper<Proto>
{};

struct ProtoConstruct : scfa::SerConstructHelper<Proto>
{};

/**
 * `scfa::SerSaveConstructHelper<lua_State>`.
 */
struct lua_StateSaveConstruct : scfa::SerSaveConstructHelper<lua_State>
{};

/**
 * `scfa::SerConstructHelper<lua_State>`.
 */
struct lua_StateConstruct : scfa::SerConstructHelper<lua_State>
{};

struct UdataSaveConstruct : scfa::SerSaveConstructHelper<Udata>
{};

struct UdataConstruct : scfa::SerConstructHelper<Udata>
{};

namespace
{
  TStringSaveConstruct gTStringSaveConstruct;

  TStringConstruct gTStringConstruct;

  TStringSerializer gTStringSerializer;

  TableSaveConstruct gTableSaveConstruct;

  TableConstruct gTableConstruct;

  LClosureSaveConstruct gLClosureSaveConstruct;

  LClosureConstruct gLClosureConstruct;

  UpValSaveConstruct gUpValSaveConstruct;

  UpValConstruct gUpValConstruct;

  UpValSerializer gUpValSerializer;

  ProtoSaveConstruct gProtoSaveConstruct;

  ProtoConstruct gProtoConstruct;

  lua_StateSaveConstruct glua_StateSaveConstruct;

  lua_StateConstruct glua_StateConstruct;

  UdataSaveConstruct gUdataSaveConstruct;

  UdataConstruct gUdataConstruct;
} // namespace
