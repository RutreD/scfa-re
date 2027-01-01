// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "lua/LuaPrimitives.h"

using lu_byte = unsigned __int8;
using ls_nstr = int;
using lu_mem = size_t;
using lu_hash = unsigned int;
using ls_hash = int;
using Instruction = unsigned int;
using type_ptrdiff_t = __int64;
using CFunction = int(__cdecl*)(lua_State* L);
using Hook = void(__cdecl*)(lua_State* L, lua_Debug* ar);
using ReallocFunction =
  void*(__cdecl*)(void* ptr, int oldsize, int size, void* data, const char* allocName, unsigned int flags);
using FreeFunction = void(__cdecl*)(void* ptr, int oldsize, void* data);

struct type_lua_longjmp;

struct GCheader
{
  GCObject* next; // Intrusive GC list link.
  lu_byte tt;     // Type tag.
  lu_byte marked; // GC mark/color flags.
};

struct TString
{
  GCObject* next;
  lu_byte tt;
  lu_byte marked;
  lu_byte commonHeaderPad[2]; // CommonHeader tail padding in this fork.

  /**
   * Reserved-word index, one-based, or 0 for an ordinary string.
   *
   * A SINGLE BYTE, and it must stay one. Widening this field to an int32 reads
   * that garbage: it made ordinary identifiers come back with a non-zero
   * `reserved`, so the lexer returned `reserved + FIRST_RESERVED-1` instead of
   * TK_NAME and every `local <name>` after one could fail.
   */
  lu_byte reserved;
  lu_byte reservedPad[3];

  lu_hash hash; // Cached hash for string table lookup.
  size_t len;   // String length in bytes.
  char str[1];  // Flexible array tail.

  /**
   * Reads the characters and interns them in the owning thread's state, handed
   * back owned. Inlined into `SerConstructHelper<TString>::Construct`.
   */
  static void MemberConstruct(
    scfa::ReadArchive& archive,
    int version,
    const scfa::RRef& ownerRef,
    scfa::SerConstructResult& result
  );

  /**
   * Saves the characters, owned.
   */
  void MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    int version,
    const scfa::RRef& ownerRef,
    scfa::SerSaveConstructArgsResult& result
  );

  /**
   * Nothing: the construct hook built the string from its characters.
   * `SerSaveLoadHelper<TString>::Deserialize` is a bare `ret`.
   */
  void MemberDeserialize(
    scfa::ReadArchive*
  )
  {}

  /**
   * Nothing: the characters went out with the construct arguments.
   * `SerSaveLoadHelper<TString>::Serialize` is a bare `ret`.
   */
  void MemberSerialize(
    scfa::WriteArchive*
  ) const
  {}
};
// `newlstr` allocates the length plus 21 bytes: a 20-byte header and the NUL terminator.

struct Node
{
#if INTPTR_MAX == INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
  LuaPlus::TObject i_key;   // Hash key.
  LuaPlus::TObject i_val;   // Hash value.
  Node* next;               // Collision chain link.

  [[nodiscard]] Node* Next() const noexcept
  {
    return next;
  }
  void SetNext(
    Node* const node
  ) noexcept
  {
    next = node;
  }

  [[nodiscard]] int KeyTag() const noexcept
  {
    return i_key.tt;
  }
  [[nodiscard]] bool KeyIs(
    const int tag
  ) const noexcept
  {
    return i_key.tt == tag;
  }
  void SetKeyTag(
    const int tag
  ) noexcept
  {
    i_key.tt = tag;
  }
  [[nodiscard]] const LuaPlus::Value& KeyValue() const noexcept
  {
    return i_key.value;
  }
  [[nodiscard]] LuaPlus::TObject Key() const noexcept
  {
    return i_key;
  }
  void SetKey(
    const LuaPlus::TObject& key
  ) noexcept
  {
    i_key = key;
  }
#else
  /**
   * Changed in our engine implementation on x64: the key's type tag and the chain link share one word,
   * as a key's type needs 4 bits and the link is a distance within the table's node array (at most 2^24
   * nodes, setnodevector), so a node takes 16 bytes rather than 20. Lookups return the address of
   * `i_val`, so the value stays a whole TObject. nblocks still counts the x86 20 (LuaMemAccounting.h).
   */
  LuaPlus::TObject i_val;      // Hash value.
  LuaPlus::Value keyValue;     // Hash key's value.
  std::uint32_t keyTagAndLink; // Low 4 bits: key type, kDeadKeyTag for LUA_TNONE. The rest: signed distance, 0: the end
                               // of the chain.

  static constexpr std::uint32_t kKeyTagMask = 0xFu;
  static constexpr std::uint32_t kDeadKeyTag = 0xFu;
  static constexpr int kLinkShift = 4;

  [[nodiscard]] Node* Next() const noexcept
  {
    const std::int32_t distance = static_cast<std::int32_t>(keyTagAndLink) >> kLinkShift;
    return distance != 0 ? const_cast<Node*>(this) + distance : nullptr;
  }
  void SetNext(
    const Node* const node
  ) noexcept
  {
    const std::int32_t distance = node != nullptr ? static_cast<std::int32_t>(node - this) : 0;
    keyTagAndLink = (keyTagAndLink & kKeyTagMask) | (static_cast<std::uint32_t>(distance) << kLinkShift);
  }

  [[nodiscard]] int KeyTag() const noexcept
  {
    const std::uint32_t tag = keyTagAndLink & kKeyTagMask;
    return tag == kDeadKeyTag ? LUA_TNONE : static_cast<int>(tag);
  }
  /**
   * `tag` is a live type, never LUA_TNONE.
   */
  [[nodiscard]] bool KeyIs(
    const int tag
  ) const noexcept
  {
    return (keyTagAndLink & kKeyTagMask) == static_cast<std::uint32_t>(tag);
  }
  void SetKeyTag(
    const int tag
  ) noexcept
  {
    keyTagAndLink = (keyTagAndLink & ~kKeyTagMask) | (static_cast<std::uint32_t>(tag) & kKeyTagMask);
  }
  [[nodiscard]] const LuaPlus::Value& KeyValue() const noexcept
  {
    return keyValue;
  }
  [[nodiscard]] LuaPlus::TObject Key() const noexcept
  {
    LuaPlus::TObject key;
    key.tt = KeyTag();
    key.value = keyValue;
    return key;
  }
  void SetKey(
    const LuaPlus::TObject& key
  ) noexcept
  {
    SetKeyTag(key.tt);
    keyValue = key.value;
  }
#endif
};

struct Table
{
  GCObject* next;
  lu_byte tt;
  lu_byte marked;
  /**
   * Added in our engine implementation (lua_GcCleanLists, LuaGcCleanLists.inl): `gcFlags` says
   * whether the table was written since its last traversal, and `gcListLow`/`gcListHigh` where
   * that traversal's child list is.
   * Its bit 7 (lua_GlobalCache): `global_State::globalEpoch` counts this table's new keys.
   */
  lu_byte gcFlags;
  lu_byte gcListLow;
  int8_t flags;      // Cached "missing TM" bitset.
  lu_byte lsizenode; // log2(node array size).
  std::uint16_t gcListHigh;
  LuaPlus::ObjectPointer<Table> metatable;
  LuaPlus::ObjectPointer<LuaPlus::TObject> array; // Dense integer-key part.
  LuaPlus::ObjectPointer<Node> node;              // Hash node array.
  LuaPlus::ObjectPointer<Node> firstfree;         // First free hash node.
  LuaPlus::ObjectPointer<GCObject> gclist;        // GC gray list link.
  int sizearray;                                  // Dense array slot count.

  /**
   * Serializes one table metatable pointer lane, dense array payload lanes,
   * and non-empty hash key/value lanes using the archive owner context.
   */
  void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef);

  /**
   * Deserializes one Lua table metatable pointer lane, dense array payload
   * lanes, and hashed key/value lanes under owner GC traversal lock.
   */
  void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

  /**
   * Reads whether the table was saved by name. A named table is looked up in the loading state's
   * `__serialize_object_for_name` and handed back as it is.
   */
  static void MemberConstruct(
    scfa::ReadArchive& archive,
    int version,
    const scfa::RRef& ownerRef,
    scfa::SerConstructResult& result
  );

  /**
   * Saves the table's name when the owning state's `__serialize_name_for_object` has one for it, otherwise its array
   * and hash sizes.
   */
  void MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    int version,
    const scfa::RRef& ownerRef,
    scfa::SerSaveConstructArgsResult& result
  );

  static scfa::RType* sType;
};

/**
 * Added in our engine implementation (lua_GcCleanLists): every store into a table's array or hash slots, and every
 * change of its metatable.
 */
extern "C" void LuaTableFirstWrite(Table* table) noexcept;

inline void LuaTableWritten(
  Table* const table
) noexcept
{
  if ((table->gcFlags & 1u) == 0u) { // the first store since a collection traversed it
    LuaTableFirstWrite(table);
  }
}

/**
 * The table in which `luaL_setn` notes how long a table is, while the collector knows its keys (`gc_update::Lengths`),
 * null else.
 */
extern std::atomic<const Table*> gLuaLengthsFollowed;
extern "C" void LuaNewLength(Table* lengths, const LuaPlus::TObject* key) noexcept;

/**
 * Added in our engine implementation (lua_GcUpdate): `luaL_setn` stored a number at `key`, `isNew` where none was. The
 * number names nothing and the key is weak, so while the collector follows the table only a new key is news.
 */
inline void LuaLengthWritten(
  Table* const lengths,
  const LuaPlus::TObject* const key,
  const bool isNew
) noexcept
{
  if (gLuaLengthsFollowed.load(std::memory_order_relaxed) != lengths) {
    LuaTableWritten(lengths);
  } else if (isNew) {
    LuaNewLength(lengths, key);
  }
}

/**
 * Added in our engine implementation (lua_GcUpdate): `luaL_setn`'s store, through functions that report each of theirs,
 * as a rehash does. Without memory for that one the table is reported.
 */
class LuaLengthStore
{
public:
  explicit LuaLengthStore(
    Table* const lengths
  ) noexcept
    : mLengths(lengths)
    , mFlags(lengths->gcFlags)
    , mFollowed(gLuaLengthsFollowed.load(std::memory_order_relaxed) == lengths)
  {
    if (mFollowed) {
      lengths->gcFlags |= 1u; // written: nothing is reported
    }
  }

  void Done(
    const LuaPlus::TObject* const key,
    const bool isNew
  ) noexcept
  {
    if (mFollowed) {
      mLengths->gcFlags = mFlags;
      mFollowed = false;
      LuaLengthWritten(mLengths, key, isNew);
    }
  }

  ~LuaLengthStore()
  {
    if (mFollowed) { // thrown
      mLengths->gcFlags = mFlags;
      LuaTableWritten(mLengths);
    }
  }

  LuaLengthStore(const LuaLengthStore&) = delete;
  LuaLengthStore& operator=(const LuaLengthStore&) = delete;

private:
  Table* mLengths;
  lu_byte mFlags;
  bool mFollowed;
};

/**
 * Added in our engine implementation: a tag and its value in one write. A copy of the whole value soon after two
 * halves were written waits until both have reached the cache.
 */
inline void LuaSetWhole(
  LuaPlus::TObject* const slot,
  const int tag,
  const std::uint32_t valueBits
) noexcept
{
  static_assert(sizeof(LuaPlus::TObject) == 2 * sizeof(std::uint32_t) && offsetof(LuaPlus::TObject, value) == 4);
  const std::uint32_t halves[2] = {static_cast<std::uint32_t>(tag), valueBits};
  std::memcpy(static_cast<void*>(slot), halves, sizeof(halves));
}
inline std::uint32_t LuaPointerWord(
  const void* const pointer
) noexcept
{
#if INTPTR_MAX == INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
  return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(pointer));
#else
  return lua::PointerBits(pointer);
#endif
}
inline void LuaSetWholeNumber(
  LuaPlus::TObject* const slot,
  const float number
) noexcept
{
  LuaSetWhole(slot, LUA_TNUMBER, std::bit_cast<std::uint32_t>(number));
}

/**
 * Added in our engine implementation: nil in [slot, end), two at a time; an odd one is met twice. The value beside the
 * tag becomes 0, which nothing reads of a nil.
 */
inline void LuaClearSlots(
  LuaPlus::TObject* slot,
  LuaPlus::TObject* const end
) noexcept
{
  static_assert(LUA_TNIL == 0);
  const std::ptrdiff_t count = end - slot;
  if (count >= 2) {
    std::memset(static_cast<void*>(end - 2), 0, 2 * sizeof(LuaPlus::TObject));
#pragma clang loop vectorize(disable) unroll(disable)
    for (; end - slot > 2; slot += 2) {
      std::memset(static_cast<void*>(slot), 0, 2 * sizeof(LuaPlus::TObject));
      __asm__ volatile("" : : : "memory"); // else the compiler makes the loop a call of memset, which costs more
    }
  } else if (count == 1) {
    std::memset(static_cast<void*>(slot), 0, sizeof(LuaPlus::TObject));
  }
}

/**
 * Added in our engine implementation (lua_QuickCalls): `CClosure::builtinKind`, the built-ins that the interpreter
 * does in place.
 */
enum LuaBuiltinKind : lu_byte
{
  kBuiltinNone,
  kBuiltinType,
  kBuiltinNext,
  kBuiltinPairs,
  kBuiltinFloor,
  kBuiltinAbs,
  kBuiltinSin,
  kBuiltinCos,
  kBuiltinAtan,
  kBuiltinSqrt,
  kBuiltinMin,
  kBuiltinMax,
  kBuiltinKinds,
};

/**
 * luaH_new: a new table is written and has no list (LuaGcSideMarks.inl).
 */
inline void LuaTableInitGcList(
  Table* const table
) noexcept
{
  table->gcFlags = 1u;
  table->gcListLow = 0xFFu;
  table->gcListHigh = 0xFFFFu;
}

/**
 * Added in our engine implementation (lua_GcCleanLists): the highest number of a list buffer, in bits 1 to 6 of
 * `Table::gcFlags`. The next one is 1 again.
 */
constexpr lu_byte kTableListBuffers = 63u;

/**
 * Added in our engine implementation (lua_GlobalCache, LuaGlobalCache.inl): `Table::gcFlags`' bit 7.
 */
constexpr lu_byte kTableReadByCache = 0x80u;

struct Udata
{
  GCObject* next;
  lu_byte tt;
  lu_byte marked;
  Table* metatable;
  /**
   * The payload's reflected type. Stock Lua keeps a byte count here; this fork
   * keeps the type - see LuaObject::GetUserData, which reads it and takes the
   * payload from right after the header.
   */
  scfa::RType* type;

  /**
   * The payload object, which directly follows this header.
   */
  [[nodiscard]] void* Payload() noexcept
  {
    return this + 1;
  }

  /**
   * Serializes userdata metatable pointer lane and typed payload bytes using
   * one owning Lua thread reference as archive owner context.
   */
  void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef);

  /**
   * Deserializes userdata metatable pointer lane and payload bytes under one
   * owning Lua thread traversal lock context.
   */
  void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

  /**
   * Reads the payload type and builds a default-constructed userdata of it in the owning thread's state
   * (`luaS_newudata`), owned. Inlined into `SerConstructHelper<Udata>::Construct`.
   */
  static void MemberConstruct(
    scfa::ReadArchive& archive,
    int version,
    const scfa::RRef& ownerRef,
    scfa::SerConstructResult& result
  );

  /**
   * Saves the payload type, owned. Inlined into
   * `SerSaveConstructHelper<Udata>::SaveConstructArgs`.
   */
  void MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    int version,
    const scfa::RRef& ownerRef,
    scfa::SerSaveConstructArgsResult& result
  );

  static scfa::RType* sType;
};

struct CClosure
{
  GCObject* next;
  lu_byte tt;
  lu_byte marked;
  lu_byte builtinKind; // Added in our engine implementation: LuaBuiltinKind, set with `f`
  int8_t reservedHeader;
  lu_byte nupvalues;
  lu_byte isC;
  GCObject* gclist;
  CFunction f;
  lu_byte reservedTail[36]; // Build-specific expansion before upvalue tail.
  LuaPlus::TObject upvalue_m1[1];
  LuaPlus::TObject upvalue[1];
};

/**
 * Added in our engine implementation (multiplayer saves on the server, issue #577): a C closure a save writes as
 * another value instead of by name.
 */
inline bool (*gLuaSaveCClosureAs)(const CClosure* closure, LuaPlus::TObject& out) = nullptr;

struct LocVar
{
  TString* varname;
  int startpc;
  int endpc;
};

/**
 * Its 8-byte fields force a natural 8-byte alignment, so any `align(4)` here would be silently ignored (C4359). Don't
 * add an alignment specifier.
 */
struct Proto
{
  GCObject* next;
  lu_byte tt;
  lu_byte marked;
#if INTPTR_MAX == INT32_MAX // lua_NameRecords
  LuaPlus::TObject* k;      // Constant table.
  Instruction* code;        // Bytecode stream.
  Proto** p;                // Nested function prototypes.
  int* lineinfo;            // PC -> source line map.
  LocVar* locvars;          // Local debug names/ranges.
  TString** upvalues;       // Upvalue names.
  TString* source;          // Defining chunk name.
  int sizeupvalues;
  int sizek;
  int sizecode;
  int sizelineinfo;
  int sizep;
  int sizelocvars;
  int lineDefined;
  GCObject* gclist;
  lu_byte nups;
  lu_byte numparams;
  lu_byte is_vararg;
  lu_byte maxstacksize;
  int32_t reserved0;
  int32_t reserved1;
  int32_t reserved2;
  int32_t reserved3;
  int32_t reserved4;
  int32_t reserved5;
  int32_t reserved6;
  int32_t reserved7;
  int64_t reserved8;
#else
  /**
   * Changed in our engine implementation on 64-bit: what a call and the reads of globals need lies in the first 64
   * bytes, and what only the compiler, the collector and errors read after it.
   */
  lu_byte nups;
  lu_byte numparams;
  lu_byte is_vararg;
  lu_byte maxstacksize;
  Instruction* code;              // Bytecode stream.
  LuaPlus::TObject* runConstants; // The constants as the interpreter reads them (LuaNameRecords.h), not saved.
  // Added in our engine implementation (lua_GlobalCache, LuaGlobalCache.inl), not saved: where this function's reads of
  // globals found their values, for one environment, while `global_State::globalEpoch` is `globalEpoch`.
  std::uint32_t* globalSlots;                    // per constant: the value's place as arena bits, 0 or 1: none
  LuaPlus::ObjectPointer<const Table> globalEnv; // null: nothing is known
  std::uint32_t globalEpoch;
  LuaPlus::ObjectPointer<const LuaPlus::TObject> globalIndex; // the metatable's `__index`; null: not used
  LuaPlus::ObjectPointer<const Table> globalHandler;          // the table that was there
  std::uint32_t globalWait;                          // so many more reads without an answer here until it is filled
  LuaPlus::ObjectPointer<const Table> globalChecked; // lua_GlobalCacheCheck: the environment, with globalEnv null
  LuaPlus::TObject* k;                               // Constant table.
  Proto** p;                                         // Nested function prototypes.
  int* lineinfo;                                     // PC -> source line map.
  LocVar* locvars;                                   // Local debug names/ranges.
  TString** upvalues;                                // Upvalue names.
  TString* source;                                   // Defining chunk name.
  int sizeupvalues;
  int sizek;
  int sizecode;
  int sizelineinfo;
  int sizep;
  int sizelocvars;
  int lineDefined;
  std::uint32_t globalStarts; // times it was begun since the last collection
  GCObject* gclist;
  /**
   * Added in our engine implementation (lua_QuickCalls): the string `next` as arena bits and its hash, for the loops
   * over a table in this function. Without them the size stays the same: the address of every later object follows
   * from it.
   */
  std::uint32_t nextName;
  std::uint32_t nextHash;
#endif

  /**
   * Serializes proto scalar metadata, constants/code/nested-proto lanes, and
   * debug name/source pointer lanes under the owning thread archive context.
   */
  void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef);

  /**
   * Deserializes proto scalar metadata, constants/code/nested-proto lanes,
   * and debug name/source pointer lanes, then validates bytecode consistency.
   */
  void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

  /**
   * Builds an empty prototype in the owning thread's state, owned. Inlined into
   * `SerConstructHelper<Proto>::Construct`.
   */
  static void MemberConstruct(
    scfa::ReadArchive& archive,
    int version,
    const scfa::RRef& ownerRef,
    scfa::SerConstructResult& result
  );

  /**
   * Saves nothing; the prototype is owned. Inlined into
   * `SerSaveConstructHelper<Proto>::SaveConstructArgs`.
   */
  void MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    int version,
    const scfa::RRef& ownerRef,
    scfa::SerSaveConstructArgsResult& result
  );

  static scfa::RType* sType;
};

#if INTPTR_MAX != INT32_MAX
static_assert(sizeof(Proto) == 160 && offsetof(Proto, k) == 64);
#endif

// `traverseproto` marks the whole object (source, k, upvalues, p, locvars), and
// `singlevaraux` resolves a local through `fs->f->locvars` with a 12-byte
// LocVar stride.

// The chunk writer reads every remaining field in one pass, in declaration
// order: lineDefined, nups, numparams, is_vararg, maxstacksize, then the
// sizelineinfo/lineinfo and sizecode/code vector lanes, which are what tell
// `DumpLines` and `DumpCode` apart.

struct UpVal
{
  GCObject* next;
  lu_byte tt;
  lu_byte marked;
  LuaPlus::TObject* v;    // Points to stack slot when open.
  LuaPlus::TObject value; // Closed value storage.

  /**
   * Builds a closed upvalue in the owning thread's state, owned. Inlined into
   * `SerConstructHelper<UpVal>::Construct`.
   */
  static void MemberConstruct(
    scfa::ReadArchive& archive,
    int version,
    const scfa::RRef& ownerRef,
    scfa::SerConstructResult& result
  );

  /**
   * Saves nothing; the upvalue is owned. Inlined into
   * `SerSaveConstructHelper<UpVal>::SaveConstructArgs`.
   */
  void MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    int version,
    const scfa::RRef& ownerRef,
    scfa::SerSaveConstructArgsResult& result
  );

  /**
   * Loads the value `v` points at. Inlined into
   * `SerSaveLoadHelper<UpVal>::Deserialize`.
   */
  void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

  /**
   * Saves the value `v` points at. Inlined into
   * `SerSaveLoadHelper<UpVal>::Serialize`.
   */
  void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef) const;
};

// luaF_newupval points `v` at the upvalue's own `value`.

/**
 * Shares its header with CClosure: tt/marked are single bytes like every other
 * collectable, followed by nupvalues/isC.
 */
struct LClosure
{
  GCObject* next;
  lu_byte tt;
  lu_byte marked;
  lu_byte reservedAfterHeader[2]; // CommonHeader tail padding.
  lu_byte nupvalues;
  lu_byte isC;
  lu_byte reservedAfterCounts[2];
  GCObject* gclist;
  LuaPlus::TObject g; // Closure environment/global table.
  Proto* p;
  UpVal* upvals[1]; // Flexible tail, one pointer each.

  /**
   * Serializes one closure's proto pointer, global-object lane, and upvalue
   * pointer array lanes under the owning thread archive context.
   */
  void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef);

  /**
   * Deserializes prototype/global-object/upvalue pointer lanes for one
   * Lua closure object.
   */
  void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

  /**
   * Reads the upvalue count and builds a closure with that many slots over the owning thread's globals, owned. Inlined
   * into `SerConstructHelper<LClosure>::Construct`.
   */
  static void MemberConstruct(
    scfa::ReadArchive& archive,
    int version,
    const scfa::RRef& ownerRef,
    scfa::SerConstructResult& result
  );

  /**
   * Saves the upvalue count, owned. Inlined into
   * `SerSaveConstructHelper<LClosure>::SaveConstructArgs`.
   */
  void MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    int version,
    const scfa::RRef& ownerRef,
    scfa::SerSaveConstructArgsResult& result
  );

  static scfa::RType* sType;
};

union Closure
{
  CClosure c;
  LClosure l;
};

struct CallInfo
{
  LuaPlus::StkId base; // Base stack slot for this frame.
  LuaPlus::StkId top;  // Stack limit for this frame.
  int state;           // CI_* state flags.
  const Instruction* savedpc;
  const Instruction** pc; // Live interpreter PC pointer.
  int32_t reserved0;
  int32_t reserved1;
  int32_t reserved2;
  int tailcalls; // Number of collapsed tail calls.
  int32_t reserved3;
};

struct Mbuffer
{
  char* buffer;
  size_t buffsize;
};

struct stringtable
{
  GCObject** hash;
  ls_nstr nuse;
  int size;
};

struct NamedUpvalues; // LuaGcNamedUpvalues.inl

struct GCState
{
  GCObject* tmark;
  GCObject* wk;
  GCObject* wv;
  GCObject* wkv;
  global_State* g;
  lua_State* L;
  NamedUpvalues* named; // Added in our engine implementation: this mark's
};

/**
 * The struct previously modelled the head region four bytes short (no
 * `tmudata` lane), which pushed `buff` through `_defaultmetatypes` onto the
 * wrong slots and made `_registry`/`_defaultmeta` alias each other's halves.
 */
struct global_State
{
  stringtable strt;                        // Interned string table.
  GCObject* rootgc;                        // Main GC root list.
  GCObject* rootgc1;                       // Secondary GC root list lane (debug traversal).
  GCObject* rootudata;                     // Userdata root list.
  GCObject* tmudata;                       // Userdata queued for finalization.
  Mbuffer buff;                            // Scratch concat buffer.
  lu_mem GCthreshold;                      // Next GC trigger threshold.
  int32_t gcTraversalLockDepth;            // GC traversal lock counter used by debug helpers.
  lu_mem nblocks;                          // Bytes currently allocated.
  LuaPlus::TObject _registry;              // Registry table.
  LuaPlus::TObject _defaultmeta;           // Default table/userdata metatable.
  lua_State* mainthread;                   // Main thread.
  lua_State* lstate;                       // Currently active thread.
  Node dummynode[1];                       // Shared empty-table node.
  TString* tmname[18];                     // Interned tag-method names.
  TString* typenames[12];                  // Interned type-name strings, indexed by tag.
  LuaPlus::TObject _defaultmetatypes[12];  // Default metatable per type tag.
  void (*fatalErrorFunc)(void);            // Fatal VM error sink.
  void* memData;                           // Allocator user context.
  ReallocFunction reallocFunc;             // Custom realloc callback.
  FreeFunction freeFunc;                   // Custom free callback.
  int minimumstrings;                      // String table floor.
  moho::Sim* globalUserData;               // Engine-owned Lua global userdata.
  void(__cdecl* userGCFunction)(GCState*); // Engine GC callback hook.
  lu_byte allocationTrackingEnabled;       // Debug allocation-tracking gate.
  lu_byte hookmask;                        // Hook event mask (CALL/RET/LINE/COUNT).
  lu_byte allowhook;                       // Hook enable gate.
  lu_byte incrementalGc;                   // Added in our engine implementation: LuaGcIncremental.h's state bits.
  int32_t basehookcount;                   // Hook countdown reset value.
  int32_t hookcount;                       // Current hook countdown.
#if INTPTR_MAX != INT32_MAX                // lua_GlobalCache
  std::uint32_t globalEpoch;               // Added in our engine implementation: lua_GlobalCache, LuaGlobalCache.inl
  std::uint32_t globalCollected;           // Added in our engine implementation: the epoch the last collection began
  std::uint32_t globalAgain;               // Added in our engine implementation: the last wait after a read in vain
#endif
  Hook hook; // Active debug hook callback.
};

struct alignas(
  8
) lua_State
{
  GCObject* next;
  lu_byte tt;
  lu_byte marked;
  LuaPlus::TObject* top;            // First free stack slot.
  LuaPlus::StkId base;              // Base of current function frame.
  global_State* l_G;                // Shared global VM state.
  CallInfo* ci;                     // Current call frame.
  LuaPlus::StkId stack_last;        // Last valid stack slot.
  LuaPlus::StkId stack;             // Stack base.
  int stacksize;                    // Allocated stack slots.
  CallInfo* end_ci;                 // End of callinfo array.
  CallInfo* base_ci;                // Callinfo array start.
  unsigned __int16 size_ci;         // Number of CallInfo entries.
  unsigned __int16 nCcalls;         // Nested C-call depth.
  LuaPlus::TObject _gt;             // Thread global table reference.
  GCObject* openupval;              // Open upvalue list head.
  GCObject* gclist;                 // Thread GC list link.
  unsigned int allocFlags;          // Allocator behavior flags.
  LuaPlus::LuaState* stateUserData; // C++ LuaState wrapper back-pointer.

  /**
   * Serializes raw VM stack/callframe/global/upvalue lanes for one
   * `lua_State` runtime object.
   */
  void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef);

  /**
   * Restores one Lua thread stack/callframe/global/upvalue lane set from a
   * serialized archive payload.
   */
  void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

  /**
   * Reads whether the saved thread was the main one: that is the loading state itself, handed back unowned; any other
   * becomes a new thread of it, owned. Inlined into `SerConstructHelper<lua_State>::Construct`.
   */
  static void MemberConstruct(
    scfa::ReadArchive& archive,
    int version,
    const scfa::RRef& ownerRef,
    scfa::SerConstructResult& result
  );

  /**
   * Checks the thread belongs to the owning state and saves whether it is
   * the main one; refuses a thread inside a C call.
   */
  void MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    int version,
    const scfa::RRef& ownerRef,
    scfa::SerSaveConstructArgsResult& result
  );

  // f_luaopen stores sizeof(lua_State) + sizeof(global_State) into nblocks as
  // 0x1A8, which leaves exactly 0x1A8 - 0x160 = 0x48 for this struct.

  static scfa::RType* sType;
};

union GCObject
{
  GCheader gch;
  TString ts;
  Udata u;
  Closure cl;
  Table h;
  Proto p;
  UpVal uv;
  lua_State th;
};

/**
 * Lua 5.0's `valtogco` (lstate.h): every collectable object is a member of the
 * `GCObject` union (a closure through `Closure`), and a union is
 * pointer-interconvertible with its members, so one of them is the union. The
 * way back is the member: `&o->ts`, `&o->h`, `&o->cl.l`.
 */
template <class T>
  requires(
    std::is_same_v<std::remove_const_t<T>, GCheader> || std::is_same_v<std::remove_const_t<T>, TString> ||
    std::is_same_v<std::remove_const_t<T>, Udata> || std::is_same_v<std::remove_const_t<T>, Closure> ||
    std::is_same_v<std::remove_const_t<T>, CClosure> || std::is_same_v<std::remove_const_t<T>, LClosure> ||
    std::is_same_v<std::remove_const_t<T>, Table> || std::is_same_v<std::remove_const_t<T>, Proto> ||
    std::is_same_v<std::remove_const_t<T>, UpVal> || std::is_same_v<std::remove_const_t<T>, lua_State>
  )
[[nodiscard]] inline auto* valtogco(
  T* const object
) noexcept
{
  if constexpr (std::is_const_v<T>) {
    return reinterpret_cast<const GCObject*>(object);
  } else {
    return reinterpret_cast<GCObject*>(object);
  }
}
