// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/reflection/ReflectionPrivate.h"

namespace scfa
{
  /**
   * Writes one `scfa::RType` lifecycle callback lane set (`newRef`, `ctorRef`,
   * `delete`, `destruct`) into one destination type-info object.
   */
  [[nodiscard]] RType* BindRTypeLifecycleCallbacks(
    RType* const typeInfo,
    const RType::new_ref_func_t newRefFunc,
    const RType::ctor_ref_func_t ctorRefFunc,
    const RType::delete_func_t deleteFunc,
    const RType::dtr_func_t dtrFunc
  ) noexcept
  {
    if (typeInfo == nullptr) {
      return nullptr;
    }

    typeInfo->newRefFunc_ = newRefFunc;
    typeInfo->ctorRefFunc_ = ctorRefFunc;
    typeInfo->deleteFunc_ = deleteFunc;
    typeInfo->dtrFunc_ = dtrFunc;
    return typeInfo;
  }
} // namespace scfa

namespace
{

  void AddRect2IntField(
    RType* typeInfo,
    const char* fieldName,
    const int offset
  )
  {
    typeInfo->fields_.push_back(RField(fieldName, scfa::RTypeOf<int>(), offset));
  }

  void AddRect2FloatField(
    RType* typeInfo,
    const char* fieldName,
    const int offset
  )
  {
    typeInfo->fields_.push_back(RField(fieldName, scfa::RTypeOf<float>(), offset));
  }

  scfa::RPointerType<moho::CTaskThread> gCTaskThreadPointerType;
  scfa::RPointerType<moho::CLuaConOutputHandler> gCLuaConOutputHandlerPointerType;
  /**
   * Global storage slot for the reflected pointer-type descriptor
   * `scfa::RPointerType<moho::CScriptObject>`.
   */
  scfa::RPointerType<moho::CScriptObject> gCScriptObjectPointerType;

  /**
   * Startup-owned reflection descriptor for `std::vector<moho::SimArmy*>`.
   */
  scfa::RVectorType<moho::SimArmy*> gSimArmyVectorType;

  struct Rect2ReflectionRegistration
  {
    Rect2ReflectionRegistration()
    {
      register_Rect2iTypeInfo();
      register_Rect2fTypeInfo();
    }
  };

  Rect2ReflectionRegistration gRect2ReflectionRegistration;

  struct PointerTypeRegistration
  {
    PointerTypeRegistration()
    {
      (void)scfa::preregister_CAcquireTargetTaskPointerTypeStartup();
      (void)scfa::preregister_SimArmyPointerTypeStartup();
      (void)scfa::preregister_ShieldPointerTypeStartup();
      (void)scfa::preregister_CDecalHandlePointerTypeStartup();
      (void)scfa::preregister_SimArmyVectorTypeStartup();
      scfa::PreRegisterRType(typeid(moho::CLuaConOutputHandler*), &gCLuaConOutputHandlerPointerType);
      scfa::PreRegisterRType(typeid(moho::CScriptObject*), &gCScriptObjectPointerType);
    }
  };

  PointerTypeRegistration gPointerTypeRegistration;
} // namespace

namespace scfa
{
  /**
   * Reads `x0`, `z0`, `x1`, `z1`. Inlined into
   * `scfa::SerSaveLoadHelper<scfa::Rect2i>::Deserialize`.
   */
  template <>
  void Rect2<int>::MemberDeserialize(
    ReadArchive* const archive
  )
  {
    archive->ReadInt(&x0);
    archive->ReadInt(&z0);
    archive->ReadInt(&x1);
    archive->ReadInt(&z1);
  }

  /**
   * Writes `x0`, `z0`, `x1`, `z1`. Inlined into
   * `scfa::SerSaveLoadHelper<scfa::Rect2i>::Serialize`.
   */
  template <>
  void Rect2<int>::MemberSerialize(
    WriteArchive* const archive
  ) const
  {
    archive->WriteInt(x0);
    archive->WriteInt(z0);
    archive->WriteInt(x1);
    archive->WriteInt(z1);
  }

  /**
   * Reads `x0`, `x1`, `z0`, `z1`: both edges on one axis, then the other, unlike
   * `Rect2<int>`. Inlined into `scfa::SerSaveLoadHelper<scfa::Rect2f>::Deserialize`.
   */
  template <>
  void Rect2<float>::MemberDeserialize(
    ReadArchive* const archive
  )
  {
    archive->ReadFloat(&x0);
    archive->ReadFloat(&x1);
    archive->ReadFloat(&z0);
    archive->ReadFloat(&z1);
  }

  /**
   * Writes `x0`, `x1`, `z0`, `z1`. Inlined into
   * `scfa::SerSaveLoadHelper<scfa::Rect2f>::Serialize`.
   */
  template <>
  void Rect2<float>::MemberSerialize(
    WriteArchive* const archive
  ) const
  {
    archive->WriteFloat(x0);
    archive->WriteFloat(x1);
    archive->WriteFloat(z0);
    archive->WriteFloat(z1);
  }
} // namespace scfa

// Added in our engine implementation (dedicated-server plan WPL.4):
// `moho::sUIState` is defined here, in the file whose scfa::RRef::CurrentUIState
// the simulation reads it through, rather than in moho/ui/UiRuntimeTypes.cpp
// (user interface), so the simulation's objects link without the user
// interface. Constant-initialised; the user interface writes it as before.
moho::EUIState moho::sUIState = moho::UIS_none;
namespace scfa
{

  /**
   * Preregisters the startup-owned `std::vector<moho::SimArmy*>` reflection descriptor and returns it. Called from the
   * reflection registration aggregator, modeled at source level by the `PointerTypeRegistration` static-init block.
   */
  scfa::RType* preregister_SimArmyVectorTypeStartup()
  {
    scfa::PreRegisterRType(typeid(fa::vector<moho::SimArmy*>), &gSimArmyVectorType);
    return &gSimArmyVectorType;
  }

  /**
   * Resolves one preregistered RTTI-map node for `lookupTypeInfo` and returns
   * end-iterator when the lower-bound candidate is not an exact/equivalent key.
   */
  [[nodiscard]] static TypeInfoMap::iterator FindRTypePreregisteredNode(
    TypeInfoMap& preregistered,
    const std::type_info* const lookupTypeInfo
  )
  {
    const TypeInfoMap::iterator found = preregistered.lower_bound(lookupTypeInfo);
    if (found == preregistered.end()) {
      return found;
    }

    const std::type_info* const candidateTypeInfo = found->first;
    if (lookupTypeInfo != nullptr) {
      if (candidateTypeInfo == nullptr || !lookupTypeInfo->before(*candidateTypeInfo)) {
        return found;
      }
    } else if (candidateTypeInfo == nullptr) {
      return found;
    }

    return preregistered.end();
  }

  RType* LookupRType(
    const std::type_info& typeInfo
  )
  {
    TypeInfoMap& preregistered = GetRTypePreregisteredMap();
    const TypeInfoMap::iterator it = FindRTypePreregisteredNode(preregistered, &typeInfo);
    if (it == preregistered.end()) {
      const fa::string msg =
        STR_Printf("The RType for %s was requested before registration took place.", typeInfo.name());
      throw std::runtime_error(msg.c_str());
    }

    RType* type = it->second;
    if (!type->finished_) {
      type->finished_ = true;
      type->Init();
      type->RegisterType();
      type->initFinished_ = true;
    }

    return type;
  }

  /**
   * Performs the `TypeInfoLess` lower-bound red-black descent (keyed by `std::type_info::before`), inserts a fresh node
   * when the key is absent, and returns `{iterator, inserted?}`.
   */
  static std::pair<TypeInfoMap::iterator, bool> InsertRTypePreregisteredNode(
    TypeInfoMap& preregistered,
    const TypeInfoMap::value_type& entry
  )
  {
    return preregistered.insert(entry);
  }

  /**
   * Adds `{type_info*, RType*}` to the preregistration map used by lazy
   * reflection type finalization.
   */
  void PreRegisterRType(
    const std::type_info& typeInfo,
    RType* type
  )
  {
    InsertRTypePreregisteredNode(GetRTypePreregisteredMap(), TypeInfoMap::value_type(&typeInfo, type));
  }

  /**
   * Iterates the preregistered RTTI map, forces each type through lazy registration, aggregates initialization errors,
   * and throws one runtime error containing concatenated messages when any registration fails.
   */
  void REF_RegisterAllTypes()
  {
    // Binary-only wiring.
    std::stringstream errs;

    for (TypeInfoMap::const_iterator it = GetRTypePreregisteredMap().begin(); it != GetRTypePreregisteredMap().end();
         ++it) {
      try {
        (void)LookupRType(*it->first);
      } catch (const std::exception& ex) {
        errs << ex.what() << std::endl;
      }
    }

    const std::string aggregated = errs.str();
    if (!aggregated.empty()) {
      // Binary-only wiring.
      throw std::runtime_error(aggregated);
    }
  }

  /**
   * Returns the reflected type descriptor at one global type-vector index.
   */
  const RType* REF_GetTypeIndexed(
    const int index
  )
  {
    return GetRTypeVec()[index];
  }

  /**
   * Returns the number of reflected types currently present in the global
   * registration map.
   */
  std::size_t REF_GetTypeCount()
  {
    return GetRTypeMap().size();
  }

  namespace
  {
    /**
     * Added in our engine implementation (#422): `boost::shared_ptr<` / `boost::weak_ptr<` become `shared_ptr<` /
     * `weak_ptr<` wherever they start.
     */
    constexpr const char* kOldPointerPrefixes[] = {"boost::shared_ptr<", "boost::weak_ptr<"};
    constexpr std::size_t kBoostLength = 7; // "boost::"

    // Added in our engine implementation: types of the former `gpg` namespace are spelled `scfa::` now, wherever a
    // name starts with the old namespace.
    constexpr const char kOldNamespace[] = "gpg::";
    constexpr const char kCurrentNamespace[] = "scfa::";

    struct OldTypeName
    {
      const char* old;
      const char* current;
    };

    constexpr OldTypeName kOldWords[] = {
      {"std::string", "string"},
      {"TStr", "TString"},
      {"gpg::MemBuffer<const char>", "scfa::MemBuffer<char const>"},
      {"moho::CUnitCarrierRetrieve", "CUnitCarrierRetrieve"},
      {"moho::CUnitFireAtTask", "CUnitFireAtTask"},
      {"moho::CUnitPodAssist", "CUnitPodAssist"},
      {"moho::CUnitTeleportTask", "CUnitTeleportTask"},
      {"moho::CUnitWaitForFerryTask", "CUnitWaitForFerryTask"},
    };

    [[nodiscard]] bool IsNameChar(
      const char c
    )
    {
      return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == ':';
    }

    /**
     * Whether `name` holds anything REF_CurrentTypeName would rewrite (or a near miss of it); a cheap test so a name
     * without one is never copied.
     */
    [[nodiscard]] bool HasOldTypeName(
      const char* const name
    )
    {
      if (std::strstr(name, "boost::") != nullptr || std::strstr(name, kOldNamespace) != nullptr) {
        return true;
      }
      for (const OldTypeName& word : kOldWords) {
        if (std::strstr(name, word.old) != nullptr) {
          return true;
        }
      }
      return false;
    }
  } // namespace

  /**
   * Looks up one reflected type by exact name and returns null when the input
   * name is null or missing from the global RTTI map.
   */
  RType* REF_FindTypeNamed(
    const char* const name
  )
  {
    if (!name) {
      return nullptr;
    }

    TypeMap::const_iterator it = GetRTypeMap().find(name);
    if (it == GetRTypeMap().end()) {
      // Changed in our engine implementation (#422): the old names saves carry (see REF_CurrentTypeName). Any other
      // missing name returns at once, as it did before: lookups that expect a miss (a first spelling of two) stay as
      // cheap.
      if (!HasOldTypeName(name)) {
        return nullptr;
      }
      const fa::string current = REF_CurrentTypeName(name);
      if (std::strcmp(current.c_str(), name) == 0) {
        return nullptr;
      }
      it = GetRTypeMap().find(current.c_str());
      if (it == GetRTypeMap().end()) {
        return nullptr;
      }
    }

    return it->second;
  }

  /**
   * Added in our engine implementation (#422), see the declaration.
   */
  fa::string REF_CurrentTypeName(
    const char* const name
  )
  {
    fa::string out;
    if (name == nullptr) {
      return out;
    }
    const char* cursor = name;
    while (*cursor != '\0') {
      bool replaced = false;
      for (const char* const prefix : kOldPointerPrefixes) {
        const std::size_t length = std::strlen(prefix);
        if (std::strncmp(cursor, prefix, length) == 0) {
          (void)out.append(prefix + kBoostLength, length - kBoostLength);
          cursor += length;
          replaced = true;
          break;
        }
      }
      if (!replaced && (cursor == name || !IsNameChar(cursor[-1]))) {
        for (const OldTypeName& word : kOldWords) {
          const std::size_t length = std::strlen(word.old);
          if (std::strncmp(cursor, word.old, length) == 0 && !IsNameChar(cursor[length])) {
            (void)out.append(word.current, std::strlen(word.current));
            cursor += length;
            replaced = true;
            break;
          }
        }
        const std::size_t namespaceLength = sizeof(kOldNamespace) - 1;
        if (!replaced && std::strncmp(cursor, kOldNamespace, namespaceLength) == 0) {
          (void)out.append(kCurrentNamespace, sizeof(kCurrentNamespace) - 1);
          cursor += namespaceLength;
          replaced = true;
        }
      }
      if (!replaced) {
        (void)out.append(cursor, 1);
        ++cursor;
      }
    }
    return out;
  }

  /**
   * Recursively traverses reflected base lanes to find one compatible base pointer
   * view and returns `{nullptr, targetType}` for null-object upcast lanes.
   */
  static RRef UpcastWalk(
    const RRef& source,
    const RType* const targetType
  )
  {
    if (source.mType == targetType) {
      return source;
    }

    if (!source.mObj) {
      return RRef{nullptr, const_cast<RType*>(targetType)};
    }

    if (!source.mType) {
      return {};
    }

    const RField* base = source.mType->bases_.begin();
    if (!base) {
      return {};
    }

    const RField* const baseEnd = source.mType->bases_.end();
    for (; base != baseEnd; ++base) {
      RRef baseRef{};
      baseRef.mObj = static_cast<std::byte*>(source.mObj) + base->mOffset;
      baseRef.mType = base->mType;

      const RRef upcast = UpcastWalk(baseRef, targetType);
      if (upcast.mObj) {
        return upcast;
      }
    }

    return {};
  }

  const bool* REF_UpcastCacheEnabled = nullptr;

  namespace
  {
    /**
     * Added in our engine implementation (REF_UpcastCacheEnabled): one thread's successful walks, as
     * the offset from the source object to its base. Base offsets are fixed per type, so a walk from
     * the same source type to the same target finds the same offset for any object.
     */
    struct UpcastCacheEntry
    {
      const RType* source = nullptr;
      const RType* target = nullptr;
      std::ptrdiff_t offset = 0;
    };
    constexpr std::size_t kUpcastCacheSlots = 128u;
    thread_local UpcastCacheEntry tUpcastCache[kUpcastCacheSlots];

    [[nodiscard]] std::size_t UpcastCacheSlot(
      const RType* const source,
      const RType* const target
    ) noexcept
    {
      const auto a = reinterpret_cast<std::uintptr_t>(source);
      const auto b = reinterpret_cast<std::uintptr_t>(target);
      const std::uintptr_t mixed = (a >> 4) ^ (b >> 3) ^ (a >> 11);
      return static_cast<std::size_t>(mixed) & (kUpcastCacheSlots - 1u);
    }
  } // namespace

  RRef REF_UpcastPtr(
    const RRef& source,
    const RType* const targetType
  )
  {
    if (
      source.mType == targetType || !source.mObj || !source.mType || REF_UpcastCacheEnabled == nullptr ||
      !*REF_UpcastCacheEnabled
    ) {
      return UpcastWalk(source, targetType);
    }
    UpcastCacheEntry& entry = tUpcastCache[UpcastCacheSlot(source.mType, targetType)];
    if (entry.source == source.mType && entry.target == targetType) {
      RRef out{};
      out.mObj = static_cast<std::byte*>(source.mObj) + entry.offset;
      out.mType = const_cast<RType*>(targetType);
      return out;
    }
    const RRef upcast = UpcastWalk(source, targetType);
    if (upcast.mObj != nullptr && upcast.mType == targetType) {
      entry.source = source.mType;
      entry.target = targetType;
      entry.offset = static_cast<std::byte*>(upcast.mObj) - static_cast<std::byte*>(source.mObj);
    }
    return upcast;
  }

  /**
   * Lazily creates the process-global pending-helper list root (`sNewHelpers`).
   */
  scfa::SerHelperBase::SerHelperBase()
  {
    if (sNewHelpers == nullptr) {
      sNewHelpers = new DList<SerHelperBase>();
    }

    // No null test on the list; unlink, then link before the head.
    sNewHelpers->push_back(this);
  }

  scfa::DList<scfa::SerHelperBase>* scfa::SerHelperBase::sNewHelpers = nullptr;

  /**
   * Drains the pending serializer-helper intrusive list in FIFO order (construction order), dispatching `Init()` on
   * each helper, then releases the list root.
   */
  void scfa::SerHelperBase::InitNewHelpers()
  {
    DList<SerHelperBase>* const root = sNewHelpers;
    if (root == nullptr) {
      return;
    }

    while (SerHelperBase* const helper = root->pop_front()) {
      helper->Init();
    }

    delete root;
    sNewHelpers = nullptr;
  }

/**
 * Returns the raw referenced object pointer lane.
 */
#ifdef GetObject
#undef GetObject
#endif

  /**
   * Orders two reflected references lexicographically by reflected type lane
   * and then by object pointer lane.
   */
  bool RRefCompare::operator()(
    const RRef& lhs,
    const RRef& rhs
  ) const noexcept
  {
    if (lhs.mType != rhs.mType) {
      return lhs.mType < rhs.mType;
    }

    return lhs.mObj < rhs.mObj;
  }

  /**
   * Registers one reflected base on `typeInfo`, skipping when `baseType` is null.
   */
  void AddBaseIfPresent(
    RType* const typeInfo,
    RType* const baseType,
    const std::int32_t offset
  )
  {
    if (baseType == nullptr) {
      return;
    }

    scfa::AddReflectedBaseType(typeInfo, baseType, offset);
  }

  /**
   * Returns the indexed child reference at `ind`.
   */
  RRef RRef::operator[](
    const unsigned int ind
  ) const
  {
    const RIndexed* indexed = mType->IsIndexed();
    return indexed->SubscriptIndex(mObj, static_cast<int>(ind));
  }

  /**
   * Base implementation rejects resize/count mutation for non-resizable indexed types.
   */
  void RIndexed::SetCount(
    void*,
    int
  ) const
  {
    throw std::bad_cast{};
  }

  /**
   * Base implementation rejects pointer assignment for non-pointer indexed types.
   */
  void RIndexed::AssignPointer(
    void*,
    const RRef&
  ) const
  {
    throw std::bad_cast{};
  }

  /**
   * Builds a reflected reference to the `ind`-th pointee in the array the pointer slot addresses. Verified strides per
   * citation: CTaskThread 0x1C, IFormationInstance 0x10, ReconBlip 0x4D0, CAcquireTargetTask 0x3C.
   */
  RRef scfa::RPointerTypeBase::SubscriptIndex(
    void* const obj,
    const int ind
  ) const
  {
    auto* const slot = static_cast<void**>(obj);
    RType* const pointeeType = GetPointeeType();

    RRef out{};
    out.mType = pointeeType;
    if (!slot || !pointeeType || !*slot) {
      out.mObj = nullptr;
      return out;
    }

    const std::ptrdiff_t byteOffset =
      static_cast<std::ptrdiff_t>(pointeeType->size_) * static_cast<std::ptrdiff_t>(ind);
    auto* const base = static_cast<std::uint8_t*>(*slot);
    out.mObj = static_cast<void*>(base + byteOffset);

    if (pointeeType->ctorRefFunc_) {
      return pointeeType->ctorRefFunc_(out.mObj);
    }

    return out;
  }

  /**
   * Returns 1 when the pointer slot holds a non-null pointer, else 0 (a pointer
   * type indexes at most one element).
   */
  size_t scfa::RPointerTypeBase::GetCount(
    void* const obj
  ) const
  {
    auto* const slot = static_cast<void**>(obj);
    return (slot && *slot) ? 1u : 0u;
  }

  void scfa::RPointerTypeBase::SetCount(
    void* const obj,
    const int count
  ) const
  {
    auto* const slot = static_cast<void**>(obj);
    if (!slot) {
      throw std::bad_cast{};
    }

    if (count == 0) {
      *slot = nullptr;
      return;
    }
    if (count == 1) {
      return;
    }

    throw std::bad_cast{};
  }

  void scfa::RPointerTypeBase::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    auto* const slot = static_cast<void**>(obj);
    SCFA_ASSERT(slot != nullptr);
    if (!slot) {
      return;
    }

    if (!from.mObj) {
      *slot = nullptr;
      return;
    }

    const RRef upcast = REF_UpcastPtr(from, GetPointeeType());
    if (!upcast.mObj) {
      throw BadRefCast("wrong type");
    }

    *slot = upcast.mObj;
  }

  const RIndexed* scfa::RPointerTypeBase::AsIndexedSelf() const noexcept
  {
    return this;
  }

  const RIndexed* scfa::RVectorTypeBase::AsIndexedSelf() const noexcept
  {
    return this;
  }

  /**
   * Builds and caches `"vector<SimArmy*>"` from the element pointer-type name
   * (`moho::SimArmy::GetPointerType()->GetName()` = `"SimArmy*"`).
   */
  const char* scfa::RVectorType<moho::SimArmy*>::GetName() const
  {
    static const fa::string sName = STR_Printf("vector<%s>", GetPointeeType()->GetName());
    return sName.c_str();
  }

  /**
   * Renders the reflected vector as `"<base RType lexical>, size=<count>"`, where the base lexical comes from
   * `RType::GetLexical` and the count comes from the RIndexed subobject's `GetCount(ref.mObj)`.
   */
  fa::string scfa::RVectorType<moho::SimArmy*>::GetLexical(
    const RRef& ref
  ) const
  {
    const fa::string base = RType::GetLexical(ref);
    const size_t count = GetCount(ref.mObj);
    return STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(count));
  }

  /**
   * Returns the `RIndexed` subobject, or null for a null object. A vector is indexed but NOT a pointer, so only
   * IsIndexed is overridden; IsPointer keeps the RType base (returns nullptr).
   */
  const RIndexed* scfa::RVectorType<moho::SimArmy*>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  /**
   * Wraps `&vec[ind]` (a `moho::SimArmy**` slot inside the vector storage) as one
   * `scfa::RRef_SimArmy_P` reference.
   */
  RRef scfa::RVectorType<moho::SimArmy*>::SubscriptIndex(
    void* const obj,
    const int ind
  ) const
  {
    auto* const vec = static_cast<fa::vector<moho::SimArmy*>*>(obj);
    RRef out{};
    out = scfa::MakeRRef<moho::SimArmy*>(vec->ptr_at(static_cast<std::size_t>(ind)));
    return out;
  }

  /**
   * Returns the vector element count (`_Mylast - _Myfirst` divided by the 4-byte
   * pointer stride), or 0 when the storage is unallocated.
   */
  size_t scfa::RVectorType<moho::SimArmy*>::GetCount(
    void* const obj
  ) const
  {
    auto* const vec = static_cast<const fa::vector<moho::SimArmy*>*>(obj);
    return vec->size();
  }

  /**
   * Resizes the underlying `std::vector<SimArmy*>` storage to `count`.
   */
  void scfa::RVectorType<moho::SimArmy*>::SetCount(
    void* const obj,
    const int count
  ) const
  {
    auto* const vec = static_cast<fa::vector<moho::SimArmy*>*>(obj);
    vec->resize(static_cast<std::size_t>(count));
  }

  /**
   * Records the element byte-size (16 = `sizeof(std::vector<SimArmy*>)`),
   * version 1, and installs the element (de)serialize callbacks.
   */
  void scfa::RVectorType<moho::SimArmy*>::Init()
  {
    size_ = sizeof(fa::vector<moho::SimArmy*>);
    version_ = 1;
    serLoadFunc_ = &scfa::DeserializeSimArmyPtrVector;
    serSaveFunc_ = &scfa::SerializeSimArmyPtrVector;
  }

  RType* scfa::RVectorType<moho::SimArmy*>::GetPointeeType() const
  {
    return moho::SimArmy::GetPointerType();
  }

  /**
   * Reads the element count.
   */
  void DeserializeSimArmyPtrVector(
    ReadArchive* const archive,
    void* const vectorPtr,
    int /*version*/,
    RRef* /*ownerRef*/
  )
  {
    auto* const outVector = static_cast<fa::vector<moho::SimArmy*>*>(vectorPtr);

    unsigned int count = 0;
    archive->ReadCount(&count);

    fa::vector<moho::SimArmy*> loaded;
    loaded.reserve(count);

    const scfa::RRef emptyOwner{};
    for (unsigned int i = 0; i < count; ++i) {
      moho::SimArmy* element = nullptr;
      archive->ReadPointer(&element, &emptyOwner);
      loaded.push_back(element);
    }

    *outVector = std::move(loaded);
  }

  /**
   * Writes the element count, then writes each `moho::SimArmy*` element as one unowned tracked raw pointer
   * (`RRef_SimArmy` + `WriteRawPointer`). Bound as `RType::serSaveFunc_`; `version`/`ownerRef` are unused by this body.
   */
  void SerializeSimArmyPtrVector(
    WriteArchive* const archive,
    void* const vectorPtr,
    int /*version*/,
    RRef* /*ownerRef*/
  )
  {
    const auto* const vector = static_cast<const fa::vector<moho::SimArmy*>*>(vectorPtr);

    const std::size_t count = vector->size();
    archive->WriteUInt(static_cast<unsigned int>(count));

    for (std::size_t i = 0; i < count; ++i) {
      archive->WritePointer<moho::SimArmy>((*vector)[i], scfa::TrackedPointerState::Unowned, scfa::RRef{});
    }
  }

  /**
   * Constructs the Rect2<int> runtime type descriptor and preregisters it with
   * reflection registry using `typeid(Rect2i)`.
   */
  scfa::Rect2iTypeInfo::Rect2iTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(Rect2i), this);
  }

  const char* scfa::Rect2iTypeInfo::GetName() const
  {
    return "Rect2i";
  }

  /**
   * Constructs the Rect2<float> runtime type descriptor and preregisters it
   * with reflection registry using `typeid(Rect2f)`.
   */
  scfa::Rect2fTypeInfo::Rect2fTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(Rect2f), this);
  }

  const char* scfa::Rect2fTypeInfo::GetName() const
  {
    return "Rect2f";
  }

  /**
   * Sets reflected object size, registers int fields x0/y0/x1/y1, and finalizes indices.
   */
  void scfa::Rect2iTypeInfo::Init()
  {
    size_ = sizeof(Rect2i);
    scfa::RType::Init();
    AddRect2IntField(this, "x0", offsetof(Rect2i, x0));
    AddRect2IntField(this, "y0", offsetof(Rect2i, z0));
    AddRect2IntField(this, "x1", offsetof(Rect2i, x1));
    AddRect2IntField(this, "y1", offsetof(Rect2i, z1));
    Finish();
  }

  /**
   * Sets reflected object size, registers float fields x0/y0/x1/y1, and finalizes indices.
   */
  void scfa::Rect2fTypeInfo::Init()
  {
    size_ = sizeof(Rect2f);
    scfa::RType::Init();
    AddRect2FloatField(this, "x0", offsetof(Rect2f, x0));
    AddRect2FloatField(this, "y0", offsetof(Rect2f, z0));
    AddRect2FloatField(this, "x1", offsetof(Rect2f, x1));
    AddRect2FloatField(this, "y1", offsetof(Rect2f, z1));
    Finish();
  }

  /**
   * Appends one enum option lane into the backing `fa::vector` and returns
   * the inserted slot.
   */
  [[nodiscard]] REnumType::ROptionValue* AppendEnumOptionValue(
    fa::vector<REnumType::ROptionValue>& options,
    const REnumType::ROptionValue& value
  )
  {
    options.insert(options.end(), 1, value);
    return options.empty() ? nullptr : &options.back();
  }
} // namespace scfa

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_Rect2iTypeInfo_65cf11,
  register_Rect2iTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_Rect2fTypeInfo_65cf11,
  register_Rect2fTypeInfo
)

SCFA_PREREGISTER_INIT(
  preregister_CAcquireTargetTaskPointerTypeStartup_65cf11,
  scfa::preregister_CAcquireTargetTaskPointerTypeStartup
)
SCFA_PREREGISTER_INIT(
  preregister_SimArmyPointerTypeStartup_65cf11,
  scfa::preregister_SimArmyPointerTypeStartup
)
SCFA_PREREGISTER_INIT(
  preregister_ShieldPointerTypeStartup_65cf11,
  scfa::preregister_ShieldPointerTypeStartup
)
SCFA_PREREGISTER_INIT(
  preregister_CDecalHandlePointerTypeStartup_65cf11,
  scfa::preregister_CDecalHandlePointerTypeStartup
)
SCFA_PREREGISTER_INIT(
  preregister_SimArmyVectorTypeStartup_65cf11,
  scfa::preregister_SimArmyVectorTypeStartup
)

namespace scfa
{
  struct Rect2iSerializer : scfa::SerSaveLoadHelper<Rect2i>
  {};
} // namespace scfa
namespace
{
  scfa::Rect2iSerializer gRect2iSerializer;
} // namespace

namespace scfa
{
  struct Rect2fSerializer : scfa::SerSaveLoadHelper<Rect2f>
  {};
} // namespace scfa

namespace
{
  scfa::Rect2fSerializer gRect2fSerializer;
} // namespace

namespace scfa
{
  RObject::RObject() noexcept = default;

  /**
   * Owns deleting-dtor lane for RObject base and conditionally frees `this`.
   */
  RObject::~RObject() noexcept = default;

  scfa::RPointerType<moho::CTaskThread>::~RPointerType() = default;

  scfa::RPointerType<moho::CAcquireTargetTask>::~RPointerType() = default;

  scfa::RPointerType<moho::SimArmy>::~RPointerType() = default;

  /**
   * Scalar-deleting dtor. The compiler-generated `~RType()` reproduces this
   * exactly, so the source dtor is defaulted.
   */
  scfa::RVectorType<moho::SimArmy*>::~RVectorType() = default;

  scfa::RPointerType<moho::Shield>::~RPointerType() = default;

  scfa::RPointerType<moho::CDecalHandle>::~RPointerType() = default;

  scfa::RPointerType<moho::RBlueprint>::~RPointerType() = default;

  scfa::RPointerType<moho::UnitWeapon>::~RPointerType() = default;

  scfa::RPointerType<moho::IAniManipulator>::~RPointerType() = default;

  scfa::RPointerType<moho::IEffect>::~RPointerType() = default;

  scfa::RPointerType<moho::CUnitCommand>::~RPointerType() = default;

  scfa::RPointerType<moho::Entity>::~RPointerType() = default;

  scfa::RPointerType<moho::CEconomyEvent>::~RPointerType() = default;

  scfa::RPointerType<moho::CLuaConOutputHandler>::~RPointerType() = default;

  scfa::RPointerType<moho::CScriptObject>::~RPointerType() = default;

  scfa::RPointerType<moho::CSndParams>::~RPointerType() = default;

  scfa::RPointerType<moho::IFormationInstance>::~RPointerType() = default;

  scfa::RPointerType<moho::RUnitBlueprint>::~RPointerType() = default;

  scfa::RPointerType<moho::ReconBlip>::~RPointerType() = default;

  scfa::RPointerType<moho::CArmyStatItem>::~RPointerType() = default;

  RType::~RType() = default;

  scfa::REnumType::~REnumType() = default;
} // namespace scfa
