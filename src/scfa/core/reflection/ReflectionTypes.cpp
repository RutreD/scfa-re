// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/reflection/ReflectionPrivate.h"

#include <cstdint>
#include <cstring>

namespace
{
  scfa::RType* gEUIStateRRefType = nullptr;
  thread_local TypeInfoCache3 gEUIStateRRefCache{false, {}};
  scfa::RType* gLuaRawStateRRefType = nullptr;

  template <class TValue>
  TValue* TryUpcastValueOrThrow(
    const RRef& source,
    const std::type_info& targetTypeInfo,
    RType*& cachedTargetType
  )
  {
    if (!cachedTargetType) {
      cachedTargetType = scfa::LookupRType(targetTypeInfo);
    }

    const RRef upcast = scfa::REF_UpcastPtr(source, cachedTargetType);
    if (!upcast.mObj) {
      if (!cachedTargetType) {
        cachedTargetType = scfa::LookupRType(targetTypeInfo);
      }

      const char* const sourceName = source.mType ? source.mType->GetName() : "null";
      const char* const targetName = cachedTargetType->GetName();
      throw scfa::BadRefCast(nullptr, sourceName, targetName);
    }

    return static_cast<TValue*>(upcast.mObj);
  }
} // namespace

namespace scfa
{

  RType* RType::sType = nullptr;
  RType* RType::TObject = nullptr;

  RField::RField()
    : mName(nullptr)
    , mType(nullptr)
    , mOffset(0)
    , mFlags(0)
    , mDesc(nullptr)
  {}

  RField::RField(
    const char* name,
    RType* type,
    const int offset
  )
    : mName(name)
    , mType(type)
    , mOffset(offset)
    , mFlags(0)
    , mDesc(nullptr)
  {}

  RField::RField(
    const char* name,
    RType* type,
    const int offset,
    const int v,
    const char* desc
  )
    : mName(name)
    , mType(type)
    , mOffset(offset)
    , mFlags(v)
    , mDesc(desc)
  {}

  /**
   * Initializes an empty reflection reference `{nullptr, nullptr}`.
   */
  RRef::RRef() noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {}

  /**
   * Initializes a reflection reference from explicit object/type lanes.
   */
  RRef::RRef(
    void* const ptr,
    RType* const type
  ) noexcept
    : mObj(ptr)
    , mType(type)
  {}

  /**
   * Initializes one reflection reference from Lua `TString*` by routing through
   * `scfa::RRef_TString`.
   */
  RRef::RRef(
    TString* const value
  ) noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {
    scfa::RRef staged{};
    staged = scfa::MakeRRef<TString>(value);
    mObj = staged.mObj;
    mType = staged.mType;
  }

  /**
   * Initializes one reflection reference from a Lua `Table*` by routing through
   * `scfa::RRef_Table`.
   */
  RRef::RRef(
    Table* const value
  ) noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {
    scfa::RRef staged{};
    staged = scfa::MakeRRef<Table>(value);
    mObj = staged.mObj;
    mType = staged.mType;
  }

  /**
   * Initializes one reflection reference from Lua `LClosure*` by routing
   * through `scfa::RRef_LClosure`.
   */
  RRef::RRef(
    LClosure* const value
  ) noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {
    scfa::RRef staged{};
    staged = scfa::MakeRRef<LClosure>(value);
    mObj = staged.mObj;
    mType = staged.mType;
  }

  /**
   * Initializes one reflection reference from Lua `UpVal*` by routing through
   * `scfa::RRef_UpVal`.
   */
  RRef::RRef(
    UpVal* const value
  ) noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {
    scfa::RRef staged{};
    staged = scfa::MakeRRef<UpVal>(value);
    mObj = staged.mObj;
    mType = staged.mType;
  }

  /**
   * Initializes one reflection reference from Lua `Proto*` by routing through
   * `scfa::RRef_Proto`.
   */
  RRef::RRef(
    Proto* const value
  ) noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {
    scfa::RRef staged{};
    staged = scfa::MakeRRef<Proto>(value);
    mObj = staged.mObj;
    mType = staged.mType;
  }

  /**
   * Initializes one reflection reference from raw Lua `lua_State*` by routing
   * through `scfa::RRef_lua_State`.
   */
  RRef::RRef(
    lua_State* const value
  ) noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {
    scfa::RRef staged{};
    staged = scfa::MakeRRef<lua_State>(value);
    mObj = staged.mObj;
    mType = staged.mType;
  }

  /**
   * Initializes one reflection reference from Lua `Udata*` by routing through
   * `scfa::RRef_Udata`.
   */
  RRef::RRef(
    Udata* const value
  ) noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {
    scfa::RRef staged{};
    staged = scfa::MakeRRef<Udata>(value);
    mObj = staged.mObj;
    mType = staged.mType;
  }

  /**
   * Initializes one reflection reference from `scfa::ArchiveToken*` by routing
   * through `scfa::RRef_ArchiveToken`.
   */
  RRef::RRef(
    ArchiveToken* const value
  ) noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {
    const scfa::RRef staged = scfa::RRef_ArchiveToken(value);
    mObj = staged.mObj;
    mType = staged.mType;
  }

  /**
   * Initializes one reflection reference from `moho::RUnitBlueprint*` by
   * routing through `scfa::RRef_RUnitBlueprint`.
   */
  RRef::RRef(
    moho::RUnitBlueprint* const value
  ) noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {
    scfa::RRef staged{};
    staged = scfa::MakeRRef<moho::RUnitBlueprint>(value);
    mObj = staged.mObj;
    mType = staged.mType;
  }

  /**
   * Initializes one reflection reference from `char*` by routing through
   * `scfa::RRef_char`.
   */
  RRef::RRef(
    char* const value
  ) noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {
    scfa::RRef staged{};
    staged = scfa::MakeRRef<char>(value);
    mObj = staged.mObj;
    mType = staged.mType;
  }

  /**
   * Initializes one reflection reference from `short*` by routing through
   * `scfa::RRef_short`.
   */
  RRef::RRef(
    short* const value
  ) noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {
    scfa::RRef staged{};
    staged = scfa::MakeRRef<short>(value);
    mObj = staged.mObj;
    mType = staged.mType;
  }

  /**
   * Initializes one reflection reference from `long*` by routing through
   * `scfa::RRef_long`.
   */
  RRef::RRef(
    long* const value
  ) noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {
    scfa::RRef staged{};
    staged = scfa::MakeRRef<long>(value);
    mObj = staged.mObj;
    mType = staged.mType;
  }

  /**
   * Initializes one reflection reference from `signed char*` by routing through
   * `scfa::RRef_schar`.
   */
  RRef::RRef(
    signed char* const value
  ) noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {
    scfa::RRef staged{};
    staged = scfa::MakeRRef<signed char>(value);
    mObj = staged.mObj;
    mType = staged.mType;
  }

  /**
   * Initializes one reflection reference from `unsigned short*` by routing
   * through `scfa::RRef_ushort`.
   */
  RRef::RRef(
    unsigned short* const value
  ) noexcept
    : mObj(nullptr)
    , mType(nullptr)
  {
    scfa::RRef staged{};
    staged = scfa::MakeRRef<unsigned short>(value);
    mObj = staged.mObj;
    mType = staged.mType;
  }
  void* RRef::GetObject() const noexcept
  {
    return mObj;
  }

  /**
   * Builds one reflected reference bound to global `moho::sUIState`.
   */
  RRef* RRef::CurrentUIState(
    RRef* const out
  )
  {
    return BuildTypedRefWithCache<moho::EUIState>(
      out, &moho::sUIState, typeid(moho::EUIState), gEUIStateRRefType, gEUIStateRRefCache
    );
  }

  /**
   * Upcasts this reflected reference to one raw `lua_State*` lane and throws
   * `BadRefCast` with source/target type names on mismatch.
   */
  lua_State* RRef::TryUpcastLuaThreadState() const
  {
    if (!gLuaRawStateRRefType) {
      gLuaRawStateRRefType = scfa::LookupRType(typeid(lua_State));
    }

    const scfa::RRef upcast = scfa::REF_UpcastPtr(*this, gLuaRawStateRRefType);
    if (!upcast.mObj) {
      const char* const sourceName = mType ? mType->GetName() : "null";
      const char* const targetName = gLuaRawStateRRefType->GetName();
      throw BadRefCast(nullptr, sourceName, targetName);
    }

    return static_cast<lua_State*>(upcast.mObj);
  }

  /**
   * Upcasts this reflected reference to one `long*` lane and throws
   * `BadRefCast` with source/target type names on mismatch.
   */
  long* RRef::TryUpcastLong() const
  {
    static RType* sLongType = nullptr;
    return TryUpcastValueOrThrow<long>(*this, typeid(long), sLongType);
  }

  /**
   * Upcasts this reflected reference to one plain `char*` lane and throws
   * `BadRefCast` with source/target type names on mismatch.
   */
  char* RRef::TryUpcastChar() const
  {
    static RType* sCharType = nullptr;
    return TryUpcastValueOrThrow<char>(*this, typeid(char), sCharType);
  }

  /**
   * Upcasts this reflected reference to one `short*` lane and throws
   * `BadRefCast` with source/target type names on mismatch.
   */
  short* RRef::TryUpcastShort() const
  {
    static RType* sShortType = nullptr;
    return TryUpcastValueOrThrow<short>(*this, typeid(short), sShortType);
  }

  /**
   * Upcasts this reflected reference to one `int*` lane and throws
   * `BadRefCast` with source/target type names on mismatch.
   */
  int* RRef::TryUpcastInt() const
  {
    static RType* sIntType = nullptr;
    return TryUpcastValueOrThrow<int>(*this, typeid(int), sIntType);
  }

  /**
   * Upcasts this reflected reference to one `signed char*` lane and throws
   * `BadRefCast` with source/target type names on mismatch.
   */
  signed char* RRef::TryUpcastSignedChar() const
  {
    static RType* sSignedCharType = nullptr;
    return TryUpcastValueOrThrow<signed char>(*this, typeid(signed char), sSignedCharType);
  }

  /**
   * Upcasts this reflected reference to one `unsigned char*` lane and throws
   * `BadRefCast` with source/target type names on mismatch.
   */
  unsigned char* RRef::TryUpcastUnsignedChar() const
  {
    static RType* sUnsignedCharType = nullptr;
    return TryUpcastValueOrThrow<unsigned char>(*this, typeid(unsigned char), sUnsignedCharType);
  }

  /**
   * Upcasts this reflected reference to one `unsigned short*` lane and throws
   * `BadRefCast` with source/target type names on mismatch.
   */
  unsigned short* RRef::TryUpcastUnsignedShort() const
  {
    static RType* sUnsignedShortType = nullptr;
    return TryUpcastValueOrThrow<unsigned short>(*this, typeid(unsigned short), sUnsignedShortType);
  }

  /**
   * Upcasts this reflected reference to one `unsigned int*` lane and throws
   * `BadRefCast` with source/target type names on mismatch.
   */
  unsigned int* RRef::TryUpcastUnsignedInt() const
  {
    static RType* sUnsignedIntType = nullptr;
    return TryUpcastValueOrThrow<unsigned int>(*this, typeid(unsigned int), sUnsignedIntType);
  }

  /**
   * Upcasts this reflected reference to one `unsigned long*` lane and throws
   * `BadRefCast` with source/target type names on mismatch.
   */
  unsigned long* RRef::TryUpcastUnsignedLong() const
  {
    static RType* sUnsignedLongType = nullptr;
    return TryUpcastValueOrThrow<unsigned long>(*this, typeid(unsigned long), sUnsignedLongType);
  }

  /**
   * Upcasts this reflected reference to one `CAniPose` object lane and throws
   * `BadRefCast` with source/target names on mismatch.
   */
  moho::CAniPose* RRef::TryUpcastCAniPose() const
  {
    static RType* sCAniPoseType = nullptr;
    return TryUpcastValueOrThrow<moho::CAniPose>(*this, typeid(moho::CAniPose), sCAniPoseType);
  }

  /**
   * Upcasts this reflected reference to one `PositionHistory` object lane and
   * throws `BadRefCast` with source/target names on mismatch.
   */
  moho::PositionHistory* RRef::TryUpcastPositionHistory() const
  {
    static RType* sPositionHistoryType = nullptr;
    return TryUpcastValueOrThrow<moho::PositionHistory>(*this, typeid(moho::PositionHistory), sPositionHistoryType);
  }

  /**
   * Reads this reference as lexical text using the bound reflection type.
   */
  fa::string RRef::GetLexical() const
  {
    return mType->GetLexical(*this);
  }

  /**
   * Writes one lexical text value through the bound reflection type.
   */
  bool RRef::SetLexical(
    const char* name
  ) const
  {
    return mType->SetLexical(*this, name);
  }

  /**
   * Returns reflected type name for this reference, or `"null"` when untyped.
   */
  const char* RRef::GetName() const
  {
    if (!mType) {
      return "null";
    }

    return mType->GetName();
  }

  /**
   * Returns indexed element count for this reference, or zero when unindexed.
   */
  size_t RRef::GetCount() const
  {
    const RIndexed* indexed = mType->IsIndexed();
    if (!indexed) {
      return 0;
    }

    return indexed->GetCount(mObj);
  }

  /**
   * Returns the bound runtime reflection type descriptor.
   */
  const RType* RRef::GetRType() const
  {
    return mType;
  }

  /**
   * Returns indexed-view support for the bound type.
   */
  const RIndexed* RRef::IsIndexed() const
  {
    return mType->IsIndexed();
  }

  /**
   * Returns pointer-view support for the bound type.
   */
  const RIndexed* RRef::IsPointer() const
  {
    return mType->IsPointer();
  }

  int RRef::GetNumBases() const
  {
    const RField* first = mType->bases_.begin();
    if (!first) {
      return 0;
    }

    return static_cast<int>(mType->bases_.end() - first);
  }

  RRef RRef::GetBase(
    const int ind
  ) const
  {
    const RField* first = mType->bases_.begin();
    const RField& base = first[ind];

    RRef out{};
    out.mObj = static_cast<char*>(mObj) + base.mOffset;
    out.mType = base.mType;
    return out;
  }

  /**
   * Returns reflected field count for the bound type.
   */
  int RRef::GetNumFields() const
  {
    const RField* first = mType->fields_.begin();
    if (!first) {
      return 0;
    }

    return static_cast<int>(mType->fields_.end() - first);
  }

  RRef RRef::GetField(
    const int ind
  ) const
  {
    const RField* first = mType->fields_.begin();
    const RField& field = first[ind];

    RRef out{};
    out.mObj = static_cast<char*>(mObj) + field.mOffset;
    out.mType = field.mType;
    return out;
  }

  const char* RRef::GetFieldName(
    const int ind
  ) const
  {
    return mType->fields_.begin()[ind].mName;
  }

  void RRef::Delete()
  {
    if (!mObj) {
      return;
    }

    SCFA_ASSERT(mType->deleteFunc_);
    mType->deleteFunc_(mObj);
  }

  /**
   * Returns whether this object's dynamic reflected type is derived from one
   * requested target type lane.
   */
  bool RObject::IsA(
    RType* const type
  ) const
  {
    return GetClass()->IsDerivedFrom(type, nullptr);
  }

  /**
   * Initializes one reflection type descriptor to an empty, uninitialized state:
   * callback lanes cleared, vectors empty, and version/size reset to zero.
   */
  RType::RType()
    : finished_(false)
    , initFinished_(false)
    , size_(0)
    , version_(0)
    , serSaveConstructArgsFunc_(nullptr)
    , serSaveFunc_(nullptr)
    , serConstructFunc_(nullptr)
    , serLoadFunc_(nullptr)
    , v8(0)
    , v9(0)
    , bases_()
    , fields_()
    , newRefFunc_(nullptr)
    , cpyRefFunc_(nullptr)
    , deleteFunc_(nullptr)
    , ctorRefFunc_(nullptr)
    , movRefFunc_(nullptr)
    , dtrFunc_(nullptr)
    , v24(false)
  {}

  /**
   * Lazily resolves and caches the reflection descriptor for `RType`.
   */
  RType* RType::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::RTypeOf<RType>();
    }
    return sType;
  }

  /**
   * Lazily resolves and caches the family descriptor for `RType`.
   */
  RType* RType::GetClass() const
  {
    return StaticGetClass();
  }

  /**
   * Packs `{this, GetClass()}` into an `RRef` handle.
   */
  RRef RType::GetDerivedObjectRef()
  {
    RRef out{};
    out.mObj = this;
    out.mType = GetClass();
    return out;
  }

  /**
   * Invokes the registered default-constructor callback and returns the produced reference, or throws `BadRefCast` when
   * no constructor callback is registered for this type.
   */
  RRef RType::NewRef() const
  {
    if (!newRefFunc_) {
      throw BadRefCast("NewRef() needs a type with a registered constructor");
    }

    return newRefFunc_();
  }

  /**
   * Returns default lexical text in the form `"<name> at 0x<ptr>"`.
   */
  fa::string RType::GetLexical(
    const RRef& ref
  ) const
  {
    const auto name = GetName();
    return STR_Printf("%s at 0x%p", name, ref.mObj);
  }

  /**
   * Base implementation rejects lexical assignment and returns false.
   */
  bool RType::SetLexical(
    const RRef&,
    const char*
  ) const
  {
    return false;
  }

  /**
   * Base implementation reports non-indexed type.
   */
  const RIndexed* RType::IsIndexed() const
  {
    return nullptr;
  }

  /**
   * Base implementation reports non-pointer type.
   */
  const RIndexed* RType::IsPointer() const
  {
    return nullptr;
  }

  /**
   * Base implementation reports non-enum type.
   */
  const REnumType* RType::IsEnumType() const
  {
    return nullptr;
  }

  void RType::Init() {}

  /**
   * Finalization: builds indices over 20-byte member records. This is the real instantiation root for that header's
   * `scfa::RField` sort family: `_Sort`, `_Unguarded_partition`, `_Median`, `_Med3`, `iter_swap`, `_Insertion_sort`.
   */
  void RType::Finish()
  {
    SCFA_ASSERT(!initFinished_);

    RField* first = fields_.begin();
    if (!first) {
      return;
    }

    RField* last = fields_.end();
    if (first == last) {
      return;
    }

    fa::sort(first, last, [](const RField& a, const RField& b) {
      return std::strcmp(a.mName, b.mName) < 0;
    });
  }

  /**
   * Sets RTTI version once and asserts on conflicting subsequent writes.
   */
  void RType::Version(
    const int version
  )
  {
    SCFA_ASSERT(version_ == 0 || version_ == version);
    version_ = version;
  }

  /**
   * Appends one direct base descriptor and flattens all fields from the base
   * type into this type's field table with subobject-offset adjustment.
   */
  void RType::AddBase(
    const RField& field
  )
  {
    SCFA_ASSERT(!initFinished_);

    // Register the base link itself.
    bases_.push_back(field);

    // Flatten base fields into this->fields_ with offset adjustment.
    const RType* baseType = field.mType;
    if (!baseType) {
      return;
    }

    // Index by counter and re-read the base's field range every iteration.
    // Caching begin()/end() across the push_back below is only safe while
    // `baseType->fields_` and `fields_` are distinct buffers; the original
    // never assumes that, and a stale pointer here reads freed memory.
    for (std::size_t index = 0;; ++index) {
      const RField* const start = baseType->fields_.begin();
      if (!start) {
        // consistent with original early-exit when start==nullptr
        return;
      }
      if (index >= static_cast<std::size_t>(baseType->fields_.end() - start)) {
        return;
      }

      const RField& source = start[index];

      // Copy-by-value semantics;
      // strings/descriptions are pointer aliases in the original.
      RField out{
        // same literal pointer as in base
        source.mName,
        // same field type
        source.mType,
        // adjust offset by base field offset
        field.mOffset + source.mOffset
      };

      out.mFlags = source.mFlags;
      out.mDesc = source.mDesc;

      fields_.push_back(out);
    }
  }

  void RType::RegisterType()
  {
    // 1) Map name -> type
    const char* name = GetName();
    GetRTypeMap()[name] = this;

    // 2) Append `this` to the global type-index vector.
    //
    // Mirror that shape so the front-end emits that per-T `insert` symbol: fast
    // path when there is spare capacity, otherwise invoke `insert(end(), 1, this)`.
    TypeVec& typeVec = GetRTypeVec();
    if (typeVec.size() < typeVec.capacity()) {
      typeVec.push_back(this);
    } else {
      (void)typeVec.insert(typeVec.end(), 1uz, this);
    }
  }

  /**
   * Appends six float fields for one axis-aligned-box payload:
   * min xyz at offsets 0/4/8 and max xyz at offsets 12/16/20.
   */
  void RType::AddBlueprintAxisAlignedBox3f()
  {
    AddField<float>("min0", 0x00);
    AddField<float>("min1", 0x04);
    AddField<float>("min2", 0x08);
    AddField<float>("max0", 0x0C);
    AddField<float>("max1", 0x10);
    AddField<float>("max2", 0x14);
  }

  const RField* RType::GetFieldNamed(
    const char* name
  ) const
  {
    SCFA_ASSERT(initFinished_);

    const RField* start = fields_.begin();
    if (!start) {
      return nullptr;
    }

    const RField* finish = fields_.end();
    if (start == finish) {
      return nullptr;
    }

    // Classic binary search over [lo, hi)
    std::size_t lo = 0;
    std::size_t hi = static_cast<std::size_t>(finish - start);

    while (lo < hi) {
      const std::size_t mid = (lo + hi) >> 1;
      const RField* elem = &start[mid];

      const int cmp = std::strcmp(name, elem->mName);
      if (cmp < 0) {
        hi = mid;
      } else if (cmp > 0) {
        lo = mid + 1;
      } else {
        // exact match
        return elem;
      }
    }
    return nullptr;
  }

  bool RType::IsDerivedFrom(
    const RType* baseType,
    int32_t* outOffset
  ) const
  {
    if (this == baseType) {
      if (outOffset) {
        *outOffset = 0;
      }

      return true;
    }

    const RField* first = bases_.begin();
    if (!first) {
      return false;
    }

    const RField* last = bases_.end();
    if (first == last) {
      return false;
    }

    bool found = false;

    for (const RField* it = first; it != last; ++it) {
      if (it->mType->IsDerivedFrom(baseType, outOffset)) {
        if (found) {
          throw std::runtime_error("Unclear base classes");
        }

        if (!outOffset) {
          return true;
        }

        if (outOffset) {
          *outOffset += it->mOffset;
        }

        found = true;
      }
    }

    return found;
  }

  scfa::REnumType::REnumType()
    : scfa::RType()
    , mPrefix(nullptr)
    , mEnumNames()
  {}

  fa::string REnumType::GetLexical(
    const RRef& ref
  ) const
  {
    const int* enumValue = static_cast<const int*>(ref.mObj);
    const int value = enumValue ? *enumValue : 0;

    const ROptionValue* it = mEnumNames.begin();
    const ROptionValue* end = mEnumNames.end();
    for (; it != end; ++it) {
      if (it->mValue == value) {
        return fa::string(it->mName ? it->mName : "");
      }
    }

    return STR_Printf("%d", value);
  }

  const bool* REF_EnumNameCacheEnabled = nullptr;

  namespace
  {
    /**
     * REF_EnumNameCacheEnabled: one thread's recent names, by enum type and exact text.
     */
    struct SEnumNameMemo
    {
      const REnumType* type = nullptr;
      int value = 0;
      char text[40] = {};
    };
    thread_local SEnumNameMemo tEnumNameMemo[16];

    /**
     * The slot by the text alone: a name of another enum type in it is a miss (the type is checked).
     */
    [[nodiscard]] SEnumNameMemo& EnumNameMemoSlot(
      const char* const text,
      const std::size_t length
    ) noexcept
    {
      std::uint32_t hash = 2166136261u;
      for (std::size_t i = 0; i < length; ++i) {
        hash = (hash ^ static_cast<unsigned char>(text[i])) * 16777619u;
      }
      return tEnumNameMemo[hash & 15u];
    }
  } // namespace

  bool REnumType::SetLexical(
    const RRef& dest,
    const char* str
  ) const
  {
    if (!str || !dest.mObj) {
      return false;
    }

    // Added in our engine implementation (REF_EnumNameCacheEnabled): a name this thread parsed before gives the same
    // value without the scan; the options never change once registered.
    SEnumNameMemo* memoSlot = nullptr;
    if (REF_EnumNameCacheEnabled != nullptr && *REF_EnumNameCacheEnabled) {
      const std::size_t length = std::strlen(str);
      if (length < sizeof(SEnumNameMemo::text)) {
        memoSlot = &EnumNameMemoSlot(str, length);
        if (memoSlot->type == this && std::memcmp(memoSlot->text, str, length + 1u) == 0) {
          *static_cast<int*>(dest.mObj) = memoSlot->value;
          return true;
        }
      }
    }
    const char* const fullText = str;

    int acc = 0;

    while (true) {
      // Find next separator and define token range
      const char* sep = std::strchr(str, '|');
      const char* tokenEnd = sep ? sep : (str + std::strlen(str));

      // Optional, case-sensitive prefix stripping
      const char* tokenBegin = str;
      if (mPrefix) {
        const std::size_t pn = std::strlen(mPrefix);
        if (std::strncmp(str, mPrefix, pn) == 0) {
          tokenBegin = str + pn;
        }
      }

      const std::size_t n = static_cast<std::size_t>(tokenEnd - tokenBegin);

      int num = 0;
      bool matched = false;

      // Try case-insensitive exact name match
      for (const ROptionValue& opt : mEnumNames) {
        const char* name = opt.mName ? opt.mName : "";

        const bool eq = STR_EqualsNoCaseN(tokenBegin, name, n) && name[n] == '\0';

        if (eq) {
          num = opt.mValue;
          matched = true;
          break;
        }
      }

      // Fallback: numeric parse from span [tokenBegin, tokenEnd)
      if (!matched) {
        if (!ParseNum(tokenBegin, tokenEnd, &num)) {
          return false;
        }
      }

      // Accumulate OR
      acc |= num;

      // Commit on last token
      if (!sep) {
        *static_cast<int*>(dest.mObj) = acc;
        if (memoSlot != nullptr) {
          memoSlot->type = this;
          memoSlot->value = acc;
          std::memcpy(memoSlot->text, fullText, std::strlen(fullText) + 1u);
        }
        return true;
      }

      // Next token
      str = sep + 1;
    }
  }

  /**
   * Returns `name` advanced past the configured enum prefix when it matches,
   * otherwise returns `name` unchanged.
   */
  const char* REnumType::StripPrefix(
    const char* name
  ) const
  {
    // Fast path: no prefix configured
    if (!mPrefix || !*mPrefix) {
      return name;
    }

    // Compute prefix length once
    const std::size_t n = std::strlen(mPrefix);
    if (std::strncmp(name, mPrefix, n) == 0) {
      return name + n;
    }

    return name;
  }

  /**
   * Scans enum options and writes the matched integer value for a
   * case-insensitive enum token name.
   */
  bool REnumType::GetEnumValue(
    const char* name,
    int* outVal
  ) const
  {
    const ROptionValue* it = mEnumNames.begin();
    const ROptionValue* end = mEnumNames.end();
    for (; it != end; ++it) {
      if (STR_EqualsNoCase(it->mName, name)) {
        *outVal = it->mValue;
        return true;
      }
    }
    return false;
  }

  /**
   * Appends one `{value,name}` enum option entry to the reflected enum table.
   */
  void REnumType::AddEnum(
    char const* name,
    const int index
  )
  {
    const ROptionValue opt{index, name};
    (void)AppendEnumOptionValue(mEnumNames, opt);
  }
} // namespace scfa
