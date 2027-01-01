// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <cstddef>
#include "moho/sim/ManipulatorStartupRegistrations.h"

#include <algorithm>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/CAimManipulator.h"
#include "moho/ai/CAimManipulatorTypeInfo.h"
#include "moho/ai/CBuilderArmManipulator.h"
#include "moho/animation/CAnimationManipulator.h"
#include "moho/animation/CRotateManipulator.h"
#include "moho/animation/CSlaveManipulator.h"
#include "moho/animation/CThrustManipulator.h"
#include "moho/animation/IAniManipulator.h"
#include "moho/collision/CCollisionManipulator.h"
#include "moho/animation/CSlideManipulator.h"
#include "moho/animation/CStorageManipulator.h"
#include "moho/console/CConCommand.h"
#include "moho/containers/BitStorage32.h"
#include "legacy/containers/Vector.h"
#include "moho/lua/CScrLuaBaseClassSpec.h"
#include "moho/lua/CScrLuaClassBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/script/CUnitScriptTask.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  std::int32_t gRecoveredCScrLuaMetatableFactoryCAimManipulatorIndex = 0;
  std::int32_t gRecoveredCScrLuaMetatableFactoryIAniManipulatorIndex = 0;
  std::int32_t gRecoveredCScrLuaMetatableFactoryCBoneEntityManipulatorIndex = 0;
  std::int32_t gRecoveredCScrLuaMetatableFactoryCBuilderArmManipulatorIndex = 0;
  std::int32_t gRecoveredCScrLuaMetatableFactoryCCollisionManipulatorIndex = 0;
  std::int32_t gRecoveredCScrLuaMetatableFactoryCFootPlantManipulatorIndex = 0;
  std::int32_t gRecoveredCScrLuaMetatableFactoryCAnimationManipulatorIndex = 0;
  std::int32_t gRecoveredCScrLuaMetatableFactoryCRotateManipulatorIndex = 0;
  std::int32_t gRecoveredCScrLuaMetatableFactoryCSlaveManipulatorIndex = 0;
  std::int32_t gRecoveredCScrLuaMetatableFactoryCSlideManipulatorIndex = 0;
  std::int32_t gRecoveredCScrLuaMetatableFactoryCStorageManipulatorIndex = 0;
  std::int32_t gRecoveredCScrLuaMetatableFactoryCThrustManipulatorIndex = 0;

  /**
   * F59B34 (moho.manipulator_methods) is republished at a second list
   * position by register_sim_SimInits_mForms_off_F59B34_mFactory. The
   * CScrLuaClassBinder that owns that slot is already constructed (and
   * self-linked via its own ctor) by register_sim_SimInits_mForms_offVariant9
   * below, so this lane only needs to record/restore the prior list head -
   * relinking the anchor itself is deliberately suppressed, see
   * RegisterRecoveredSimInitLinkerLane.
   */
  moho::CScrLuaInitForm* gRecoveredSimLuaInitFormPrev_off_F59B34_mFactory = nullptr;
  moho::CScrLuaInitForm* gRecoveredSimLuaInitFormAnchor_off_F59B34_mFactory = nullptr;

  template <std::int32_t* TargetIndex>
  int RegisterRecoveredFactoryIndex() noexcept
  {
    const int index = moho::CScrLuaObjectFactory::AllocateFactoryObjectIndex();
    *TargetIndex = index;
    return index;
  }

  template <moho::CScrLuaInitForm** PrevLane, moho::CScrLuaInitForm** AnchorLane>
  [[nodiscard]] moho::CScrLuaInitForm* RegisterRecoveredSimInitLinkerLane() noexcept
  {
    moho::CScrLuaInitFormSet* const simSet = moho::SCR_FindLuaInitFormSet("Sim");
    if (simSet == nullptr) {
      *PrevLane = nullptr;
      return nullptr;
    }

    moho::CScrLuaInitForm* const result = simSet->mForms;
    *PrevLane = result;
    // Our equivalent is a real C++ object whose constructor already calls
    // AddInit, and re-doing it here published the address of a CScrLuaInitForm*
    // variable as the list head - a null vtable pointer that crashed
    // RunLuaInitFormSetIfPresent. See CPrefetchSet.cpp. simSet->mForms =
    // reinterpret_cast<moho::CScrLuaInitForm*>(AnchorLane);
    return result;
  }

  moho::TConVar<bool> gTConVar_dbg_Ballistics("dbg_Ballistics", "Draw ballistic debug stuff.", &moho::dbg_Ballistics);

  class RVectorTypeBool final : public scfa::RType, public scfa::RIndexed
  {
  public:
    ~RVectorTypeBool() override;

    [[nodiscard]] const char* GetName() const override;
    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;
    [[nodiscard]] const scfa::RIndexed* IsIndexed() const override;
    void Init() override;
    static void SerLoad(scfa::ReadArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);
    static void SerSave(scfa::WriteArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    /**
     * Builds one reflected proxy reference to the indexed legacy
     * `vector<bool>::reference` bit lane.
     */
    scfa::RRef SubscriptIndex(void* obj, int ind) const override;
    size_t GetCount(void* obj) const override;
    void SetCount(void* obj, int count) const override;
  };

  using VectorBoolStorage = moho::SBitStorage32;

  thread_local fa::detail::vector_bool_word_cursor gRecoveredRVectorTypeBoolSubscriptCursorScratch{};

  [[nodiscard]] RVectorTypeBool* AcquireRecoveredRVectorTypeBool()
  {
    static RVectorTypeBool sInstance;
    return &sInstance;
  }

  /**
   * Constructs/preregisters startup reflection metadata for `std::vector<bool>`
   * using the packed bit-storage runtime view.
   */
  [[nodiscard]] scfa::RType* preregister_RVectorType_bool()
  {
    RVectorTypeBool* const type = AcquireRecoveredRVectorTypeBool();
    scfa::PreRegisterRType(typeid(std::vector<bool>), type);
    return type;
  }

  RVectorTypeBool::~RVectorTypeBool() = default;

  /**
   * Builds `vector<bool>` once and returns it.
   */
  const char* RVectorTypeBool::GetName() const
  {
    static const fa::string sName = scfa::STR_Printf("vector<%s>", scfa::RTypeOf<bool>()->GetName());
    return sName.c_str();
  }

  /**
   * Formats inherited lexical text and appends current vector<bool> size.
   */
  fa::string RVectorTypeBool::GetLexical(
    const scfa::RRef& ref
  ) const
  {
    const fa::string base = scfa::RType::GetLexical(ref);
    return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
  }

  const scfa::RIndexed* RVectorTypeBool::IsIndexed() const
  {
    return this;
  }

  void RVectorTypeBool::Init()
  {
    size_ = sizeof(VectorBoolStorage);
    version_ = 1;
    serLoadFunc_ = &RVectorTypeBool::SerLoad;
    serSaveFunc_ = &RVectorTypeBool::SerSave;
  }

  /**
   * Packed bit-iterator cursor shape matching the legacy
   * `std::vector<bool>::iterator` tuple `(word_ptr, bit_offset_within_word)`.
   * Callers compute the cursor from a bit index via
   * `base + 4*(bitIndex >> 5)` and `bitIndex & 31`; the cursor is stable
   * across payload resizes only when re-derived from the `(bitIndex, baseWord)`
   * pair after each storage growth.
   */
  struct VectorBoolBitCursor
  {
    std::uint32_t* wordPtr;
    std::uint32_t bitOffset; // 0..31
  };

  /**
   * Ensures the packed-bit word array backing `VectorBoolStorage` has at least `wordCount` words of capacity. If the
   * requested capacity exceeds the half-machine-word limit (`0x3FFFFFFF`).
   */
  std::uint32_t VectorBoolReserveWordCapacity(
    VectorBoolStorage& storage,
    const std::uint32_t wordCount
  )
  {
    if (wordCount > 0x3FFFFFFFu) {
      // Legacy binary calls `std::_Xlen_string()` / length-error emitter here;
      // in code the normal STL length_error path serves the same role.
      throw std::length_error("VectorBoolReserveWordCapacity: wordCount overflows word-span limit");
    }

    std::uint32_t* const oldWords = storage.mWords;
    std::uint32_t* const oldWordsEnd = storage.mWordsEnd;
    std::uint32_t* const oldCapacityEnd = storage.mWordsCapacityEnd;

    const std::uint32_t currentCapacity =
      (oldWords != nullptr && oldCapacityEnd != nullptr) ? static_cast<std::uint32_t>(oldCapacityEnd - oldWords) : 0u;
    if (currentCapacity >= wordCount) {
      return currentCapacity;
    }

    auto* const grown = static_cast<std::uint32_t*>(::operator new(sizeof(std::uint32_t) * wordCount));

    // Move current live words into the new backing: zero-fill the new slab so
    // tail words beyond the live run are predictable.
    std::uint32_t copyWords = 0u;
    if (oldWords != nullptr) {
      copyWords = static_cast<std::uint32_t>(oldWordsEnd - oldWords);
      for (std::uint32_t i = 0u; i < copyWords; ++i) {
        grown[i] = oldWords[i];
      }
    }
    for (std::uint32_t i = copyWords; i < wordCount; ++i) {
      grown[i] = 0u;
    }

    if (oldWords != nullptr) {
      ::operator delete(oldWords);
    }

    storage.mWords = grown;
    storage.mWordsEnd = grown + copyWords;
    storage.mWordsCapacityEnd = grown + wordCount;
    return wordCount;
  }

  /**
   * Inserts one boolean bit into the `vector<bool>`-style bit storage at the
   * iterator cursor `(baseWord, bitOffset)` and returns the post-insert cursor.
   */
  VectorBoolBitCursor VectorBoolInsertOneBit(
    VectorBoolStorage& storage,
    const bool value,
    std::uint32_t* const iterBaseWord,
    const std::uint32_t iterBitOffset
  )
  {
    const std::uint32_t oldBitCount = storage.mBitCount;
    const std::uint32_t oldCapacity = (storage.mWords != nullptr && storage.mWordsCapacityEnd != nullptr)
      ? static_cast<std::uint32_t>(storage.mWordsCapacityEnd - storage.mWords)
      : 0u;
    const std::uint32_t requiredWords = ((oldBitCount + 1u) + 31u) >> 5u;

    std::uint32_t* const oldWordsBase = storage.mWords;

    // Grow capacity first if the current word window can't hold one more bit.
    if (requiredWords > oldCapacity) {
      const std::uint32_t newCapacity = std::max<std::uint32_t>(requiredWords, oldCapacity * 2u);
      auto* const grown = static_cast<std::uint32_t*>(::operator new(sizeof(std::uint32_t) * newCapacity));
      const std::uint32_t copyWords = (oldBitCount + 31u) >> 5u;
      for (std::uint32_t i = 0; i < copyWords; ++i) {
        grown[i] = oldWordsBase[i];
      }
      for (std::uint32_t i = copyWords; i < newCapacity; ++i) {
        grown[i] = 0u;
      }
      if (oldWordsBase != nullptr) {
        ::operator delete(oldWordsBase);
      }
      storage.mWords = grown;
      storage.mWordsCapacityEnd = grown + newCapacity;
    }

    storage.mBitCount = oldBitCount + 1u;
    storage.mWordsEnd = storage.mWords + requiredWords;

    const std::intptr_t wordDelta =
      (oldWordsBase != nullptr) ? (storage.mWords - oldWordsBase) : (storage.mWords - iterBaseWord);
    std::uint32_t* const translatedWord = iterBaseWord + wordDelta;

    VectorBoolBitCursor cursor{translatedWord, iterBitOffset};
    if (cursor.wordPtr != nullptr) {
      const std::uint32_t mask = 1u << cursor.bitOffset;
      if (value) {
        *cursor.wordPtr |= mask;
      } else {
        *cursor.wordPtr &= ~mask;
      }
    }

    return cursor;
  }

  /**
   * Reads packed boolean bit-count/value lanes from archive payload and
   * replaces destination `SBitStorage32` storage in one transfer.
   */
  void RVectorTypeBool::SerLoad(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const storage = static_cast<VectorBoolStorage*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(storage != nullptr);
    if (!archive || !storage) {
      return;
    }

    unsigned int bitCount = 0;
    archive->ReadCount(&bitCount);

    VectorBoolStorage loaded{};
    if (bitCount != 0u) {
      const std::uint32_t requiredWordCount = (bitCount + 31u) >> 5u;
      (void)VectorBoolReserveWordCapacity(loaded, requiredWordCount);
    }

    for (unsigned int bitIndex = 0; bitIndex < bitCount; ++bitIndex) {
      bool value = false;
      archive->ReadBool(&value);

      // Compute per-iteration cursor from current (baseWord, bitCount) pair.
      std::uint32_t* const baseWord = loaded.mWords;
      const std::uint32_t liveBitCount = loaded.mBitCount;
      std::uint32_t* const cursorWord = (baseWord != nullptr) ? (baseWord + (liveBitCount >> 5u)) : nullptr;
      const std::uint32_t cursorBit = liveBitCount & 31u;

      (void)VectorBoolInsertOneBit(loaded, value, cursorWord, cursorBit);
    }

    std::uint32_t* const oldWords = storage->mWords;
    storage->mBitCount = loaded.mBitCount;
    storage->mWords = loaded.mWords;
    storage->mWordsEnd = loaded.mWordsEnd;
    storage->mWordsCapacityEnd = loaded.mWordsCapacityEnd;
    if (oldWords != nullptr) {
      ::operator delete(oldWords);
    }
  }

  /**
   * Writes packed boolean bit-count/value lanes to archive payload in index
   * order from one `SBitStorage32` source.
   */
  void RVectorTypeBool::SerSave(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    const auto* const storage = static_cast<const VectorBoolStorage*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(storage != nullptr);
    if (!archive || !storage) {
      return;
    }

    const unsigned int bitCount = storage->mBitCount;
    archive->WriteUInt(bitCount);
    for (unsigned int bitIndex = 0; bitIndex < bitCount; ++bitIndex) {
      archive->WriteBool(storage->TestBit(bitIndex));
    }
  }

  /**
   * Builds one reflected proxy reference to the indexed legacy
   * `vector<bool>::reference` bit lane.
   */
  scfa::RRef RVectorTypeBool::SubscriptIndex(
    void* const obj,
    const int ind
  ) const
  {
    auto* const storage = static_cast<VectorBoolStorage*>(obj);
    SCFA_ASSERT(storage != nullptr);

    gRecoveredRVectorTypeBoolSubscriptCursorScratch.word = storage ? storage->mWords : nullptr;
    gRecoveredRVectorTypeBoolSubscriptCursorScratch.bit = 0;
    (void)fa::detail::AdvanceCursorBits(&gRecoveredRVectorTypeBoolSubscriptCursorScratch, ind);

    scfa::RRef out{};
    auto* const reference =
      reinterpret_cast<std::vector<bool>::reference*>(&gRecoveredRVectorTypeBoolSubscriptCursorScratch);
    out = scfa::MakeRRef<std::vector<bool>::reference>(reference);
    return out;
  }

  size_t RVectorTypeBool::GetCount(
    void* const obj
  ) const
  {
    const auto* const storage = static_cast<const VectorBoolStorage*>(obj);
    return storage ? static_cast<size_t>(storage->mBitCount) : 0u;
  }

  void RVectorTypeBool::SetCount(
    void* const obj,
    const int count
  ) const
  {
    auto* const storage = static_cast<VectorBoolStorage*>(obj);
    SCFA_ASSERT(storage != nullptr);
    SCFA_ASSERT(count >= 0);
    if (!storage || count < 0) {
      return;
    }

    storage->Resize(static_cast<std::uint32_t>(count), false);
  }
} // namespace

namespace moho
{

  /**
   * Publishes `CUnitScriptTask`'s method table as `moho.ScriptTask_Methods`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_offVariant1()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.ScriptTask_Methods",
      &CScrLuaMetatableFactory<CUnitScriptTask>::Instance(),
      "CUnitScriptTask",
      ""
    );
    return &binder;
  }

  /**
   * Publishes `CAimManipulator`'s method table as `moho.AimManipulator`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_offVariant2()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.AimManipulator",
      &CScrLuaMetatableFactory<CAimManipulator>::Instance(),
      "CAimManipulator",
      ""
    );
    return &binder;
  }

  /**
   * Declares `CAimManipulator` as deriving from `IAniManipulator` for the Lua class system, so `moho.AimManipulator`
   * carries `moho.manipulator_methods` in its array part.
   */
  CScrLuaInitForm* register_CAimManipulatorLuaBaseClass()
  {
    static CScrLuaBaseClassSpec spec(
      moho::SCR_SimLuaInitSet(),
      &CScrLuaMetatableFactory<CAimManipulator>::Instance(),
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      "CAimManipulator",
      "derived from IAniManipulator"
    );
    return &spec;
  }

  /**
   * Allocates and stores the startup metatable-factory index for
   * `CAimManipulator`.
   */
  int register_CScrLuaMetatableFactory_CAimManipulator_Index()
  {
    return RegisterRecoveredFactoryIndex<&gRecoveredCScrLuaMetatableFactoryCAimManipulatorIndex>();
  }

  /**
   * Allocates and stores the startup metatable-factory index for
   * `IAniManipulator`.
   */
  int register_CScrLuaMetatableFactory_IAniManipulator_Index()
  {
    return RegisterRecoveredFactoryIndex<&gRecoveredCScrLuaMetatableFactoryIAniManipulatorIndex>();
  }

  /**
   * Publishes `CBoneEntityManipulator`'s method table as `moho.BoneEntityManipulator`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_offVariant4()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.BoneEntityManipulator",
      &CScrLuaMetatableFactory<CBoneEntityManipulator>::Instance(),
      "CBoneEntityManipulator",
      ""
    );
    return &binder;
  }

  /**
   * Declares `CBoneEntityManipulator` as deriving from `IAniManipulator` for the Lua class system, so
   * `moho.BoneEntityManipulator` carries `moho.manipulator_methods` in its array part.
   */
  CScrLuaInitForm* register_CBoneEntityManipulatorLuaBaseClass()
  {
    static CScrLuaBaseClassSpec spec(
      moho::SCR_SimLuaInitSet(),
      &CScrLuaMetatableFactory<CBoneEntityManipulator>::Instance(),
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      "CBoneEntityManipulator",
      "derived from IAniManipulator"
    );
    return &spec;
  }

  /**
   * Allocates and stores the startup metatable-factory index for
   * `CBoneEntityManipulator`.
   */
  int register_CScrLuaMetatableFactory_CBoneEntityManipulator_Index()
  {
    return RegisterRecoveredFactoryIndex<&gRecoveredCScrLuaMetatableFactoryCBoneEntityManipulatorIndex>();
  }

  /**
   * Publishes `CBuilderArmManipulator`'s method table as `moho.BuilderArmManipulator`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_offVariant6()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.BuilderArmManipulator",
      &CScrLuaMetatableFactory<CBuilderArmManipulator>::Instance(),
      "CBuilderArmManipulator",
      ""
    );
    return &binder;
  }

  /**
   * Declares `CBuilderArmManipulator` as deriving from `IAniManipulator` for the Lua class system, so
   * `moho.BuilderArmManipulator` carries `moho.manipulator_methods` in its array part.
   */
  CScrLuaInitForm* register_CBuilderArmManipulatorLuaBaseClass()
  {
    static CScrLuaBaseClassSpec spec(
      moho::SCR_SimLuaInitSet(),
      &CScrLuaMetatableFactory<CBuilderArmManipulator>::Instance(),
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      "CBuilderArmManipulator",
      "derived from IAniManipulator"
    );
    return &spec;
  }

  /**
   * Allocates and stores the startup metatable-factory index for
   * `CBuilderArmManipulator`.
   */
  int register_CScrLuaMetatableFactory_CBuilderArmManipulator_Index()
  {
    return RegisterRecoveredFactoryIndex<&gRecoveredCScrLuaMetatableFactoryCBuilderArmManipulatorIndex>();
  }

  /**
   * Publishes `CCollisionManipulator`'s method table as `moho.CollisionManipulator`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_offVariant7()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.CollisionManipulator",
      &CScrLuaMetatableFactory<CCollisionManipulator>::Instance(),
      "CCollisionManipulator",
      ""
    );
    return &binder;
  }

  /**
   * Declares `CCollisionManipulator` as deriving from `IAniManipulator` for the Lua class system, so
   * `moho.CollisionManipulator` carries `moho.manipulator_methods` in its array part.
   */
  CScrLuaInitForm* register_CCollisionManipulatorLuaBaseClass()
  {
    static CScrLuaBaseClassSpec spec(
      moho::SCR_SimLuaInitSet(),
      &CScrLuaMetatableFactory<CCollisionManipulator>::Instance(),
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      "CCollisionManipulator",
      "derived from IAniManipulator"
    );
    return &spec;
  }

  /**
   * Allocates and stores the startup metatable-factory index for
   * `CCollisionManipulator`.
   */
  int register_CScrLuaMetatableFactory_CCollisionManipulator_Index()
  {
    return RegisterRecoveredFactoryIndex<&gRecoveredCScrLuaMetatableFactoryCCollisionManipulatorIndex>();
  }

  /**
   * Publishes `CFootPlantManipulator`'s method table as `moho.FootPlantManipulator`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_offVariant8()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.FootPlantManipulator",
      &CScrLuaMetatableFactory<CFootPlantManipulator>::Instance(),
      "CFootPlantManipulator",
      ""
    );
    return &binder;
  }

  /**
   * Declares `CFootPlantManipulator` as deriving from `IAniManipulator` for the Lua class system, so
   * `moho.FootPlantManipulator` carries `moho.manipulator_methods` in its array part.
   */
  CScrLuaInitForm* register_CFootPlantManipulatorLuaBaseClass()
  {
    static CScrLuaBaseClassSpec spec(
      moho::SCR_SimLuaInitSet(),
      &CScrLuaMetatableFactory<CFootPlantManipulator>::Instance(),
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      "CFootPlantManipulator",
      "derived from IAniManipulator"
    );
    return &spec;
  }

  /**
   * Allocates and stores the startup metatable-factory index for
   * `CFootPlantManipulator`.
   */
  int register_CScrLuaMetatableFactory_CFootPlantManipulator_Index()
  {
    return RegisterRecoveredFactoryIndex<&gRecoveredCScrLuaMetatableFactoryCFootPlantManipulatorIndex>();
  }

  CScrLuaInitForm* register_sim_SimInits_mForms_offVariant9()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.manipulator_methods",
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      "IAniManipulator",
      ""
    );
    return &binder;
  }

  CScrLuaInitForm* register_sim_SimInits_mForms_off_F59B34_mFactory()
  {
    return RegisterRecoveredSimInitLinkerLane<
      &gRecoveredSimLuaInitFormPrev_off_F59B34_mFactory,
      &gRecoveredSimLuaInitFormAnchor_off_F59B34_mFactory>();
  }

  CScrLuaInitForm* register_moho_AnimationManipulator_ClassBinder()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.AnimationManipulator",
      &CScrLuaMetatableFactory<CAnimationManipulator>::Instance(),
      "CAnimationManipulator",
      ""
    );
    return &binder;
  }

  /**
   * Declares `CAnimationManipulator` as deriving from `IAniManipulator` for the Lua class system, so
   * `moho.AnimationManipulator` carries `moho.manipulator_methods` in its array part.
   */
  CScrLuaInitForm* register_CAnimationManipulatorLuaBaseClass()
  {
    static CScrLuaBaseClassSpec spec(
      moho::SCR_SimLuaInitSet(),
      &CScrLuaMetatableFactory<CAnimationManipulator>::Instance(),
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      "CAnimationManipulator",
      "derived from IAniManipulator"
    );
    return &spec;
  }

  /**
   * Registers startup reflection metadata for `std::vector<bool>` and installs
   * process-exit cleanup.
   */
  void register_RVectorType_bool()
  {
    (void)preregister_RVectorType_bool();
  }

  /**
   * Allocates/stores the startup Lua metatable-factory index lane for
   * `CAnimationManipulator`.
   */
  int register_CScrLuaMetatableFactory_CAnimationManipulator_Index()
  {
    return RegisterRecoveredFactoryIndex<&gRecoveredCScrLuaMetatableFactoryCAnimationManipulatorIndex>();
  }

  /**
   * Publishes `CRotateManipulator`'s method table as `moho.RotateManipulator`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_offVariant11()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.RotateManipulator",
      &CScrLuaMetatableFactory<CRotateManipulator>::Instance(),
      "CRotateManipulator",
      ""
    );
    return &binder;
  }

  /**
   * Declares `CRotateManipulator` as deriving from `IAniManipulator` for the Lua class system, so
   * `moho.RotateManipulator` carries `moho.manipulator_methods` in its array part.
   */
  CScrLuaInitForm* register_CRotateManipulatorLuaBaseClass()
  {
    static CScrLuaBaseClassSpec spec(
      moho::SCR_SimLuaInitSet(),
      &CScrLuaMetatableFactory<CRotateManipulator>::Instance(),
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      "CRotateManipulator",
      "derived from IAniManipulator"
    );
    return &spec;
  }

  /**
   * Allocates/stores the startup Lua metatable-factory index lane for
   * `CRotateManipulator`.
   */
  int register_CScrLuaMetatableFactory_CRotateManipulator_Index()
  {
    return RegisterRecoveredFactoryIndex<&gRecoveredCScrLuaMetatableFactoryCRotateManipulatorIndex>();
  }

  /**
   * Publishes `CSlaveManipulator`'s method table as `moho.SlaveManipulator`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_offVariant13()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.SlaveManipulator",
      &CScrLuaMetatableFactory<CSlaveManipulator>::Instance(),
      "CSlaveManipulator",
      ""
    );
    return &binder;
  }

  /**
   * Declares `CSlaveManipulator` as deriving from `IAniManipulator` for the Lua class system, so
   * `moho.SlaveManipulator` carries `moho.manipulator_methods` in its array part.
   */
  CScrLuaInitForm* register_CSlaveManipulatorLuaBaseClass()
  {
    static CScrLuaBaseClassSpec spec(
      moho::SCR_SimLuaInitSet(),
      &CScrLuaMetatableFactory<CSlaveManipulator>::Instance(),
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      "CSlaveManipulator",
      "derived from IAniManipulator"
    );
    return &spec;
  }

  /**
   * Allocates/stores the startup Lua metatable-factory index lane for
   * `CSlaveManipulator`.
   */
  int register_CScrLuaMetatableFactory_CSlaveManipulator_Index()
  {
    return RegisterRecoveredFactoryIndex<&gRecoveredCScrLuaMetatableFactoryCSlaveManipulatorIndex>();
  }

  /**
   * Publishes `CSlideManipulator`'s method table as `moho.SlideManipulator`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_offVariant15()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.SlideManipulator",
      &CScrLuaMetatableFactory<CSlideManipulator>::Instance(),
      "CSlideManipulator",
      ""
    );
    return &binder;
  }

  /**
   * Declares `CSlideManipulator` as deriving from `IAniManipulator` for the Lua class system, so
   * `moho.SlideManipulator` carries `moho.manipulator_methods` in its array part.
   */
  CScrLuaInitForm* register_CSlideManipulatorLuaBaseClass()
  {
    static CScrLuaBaseClassSpec spec(
      moho::SCR_SimLuaInitSet(),
      &CScrLuaMetatableFactory<CSlideManipulator>::Instance(),
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      "CSlideManipulator",
      "derived from IAniManipulator"
    );
    return &spec;
  }

  /**
   * Allocates/stores the startup Lua metatable-factory index lane for
   * `CSlideManipulator`.
   */
  int register_CScrLuaMetatableFactory_CSlideManipulator_Index()
  {
    const int index = RegisterRecoveredFactoryIndex<&gRecoveredCScrLuaMetatableFactoryCSlideManipulatorIndex>();
    CScrLuaMetatableFactory<CSlideManipulator>::Instance().SetFactoryObjectIndexForRecovery(index);
    return index;
  }

  /**
   * Publishes `CStorageManipulator`'s method table as `moho.StorageManipulator`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_offVariant17()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.StorageManipulator",
      &CScrLuaMetatableFactory<CStorageManipulator>::Instance(),
      "CStorageManipulator",
      ""
    );
    return &binder;
  }

  /**
   * Declares `CStorageManipulator` as deriving from `IAniManipulator` for the Lua class system, so
   * `moho.StorageManipulator` carries `moho.manipulator_methods` in its array part.
   */
  CScrLuaInitForm* register_CStorageManipulatorLuaBaseClass()
  {
    static CScrLuaBaseClassSpec spec(
      moho::SCR_SimLuaInitSet(),
      &CScrLuaMetatableFactory<CStorageManipulator>::Instance(),
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      "CStorageManipulator",
      "derived from IAniManipulator"
    );
    return &spec;
  }

  /**
   * Allocates/stores the startup Lua metatable-factory index lane for
   * `CStorageManipulator`.
   */
  int register_CScrLuaMetatableFactory_CStorageManipulator_Index()
  {
    return RegisterRecoveredFactoryIndex<&gRecoveredCScrLuaMetatableFactoryCStorageManipulatorIndex>();
  }

  /**
   * Publishes `CThrustManipulator`'s method table as `moho.ThrustManipulator`.
   */
  CScrLuaInitForm* register_sim_SimInits_mForms_offVariant19()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.ThrustManipulator",
      &CScrLuaMetatableFactory<CThrustManipulator>::Instance(),
      "CThrustManipulator",
      ""
    );
    return &binder;
  }

  /**
   * Declares `CThrustManipulator` as deriving from `IAniManipulator` for the Lua class system, so
   * `moho.ThrustManipulator` carries `moho.manipulator_methods` in its array part.
   */
  CScrLuaInitForm* register_CThrustManipulatorLuaBaseClass()
  {
    static CScrLuaBaseClassSpec spec(
      moho::SCR_SimLuaInitSet(),
      &CScrLuaMetatableFactory<CThrustManipulator>::Instance(),
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      "CThrustManipulator",
      "derived from IAniManipulator"
    );
    return &spec;
  }

  /**
   * Allocates/stores the startup Lua metatable-factory index lane for
   * `CThrustManipulator`.
   */
  int register_CScrLuaMetatableFactory_CThrustManipulator_Index()
  {
    return RegisterRecoveredFactoryIndex<&gRecoveredCScrLuaMetatableFactoryCThrustManipulatorIndex>();
  }
} // namespace moho

namespace
{
  struct ManipulatorStartupRegistrationsBootstrap
  {
    ManipulatorStartupRegistrationsBootstrap()
    {
      (void)moho::register_sim_SimInits_mForms_offVariant1();
      (void)moho::register_sim_SimInits_mForms_offVariant2();
      (void)moho::register_CAimManipulatorLuaBaseClass();
      moho::register_CAimManipulatorTypeInfo();
      (void)moho::register_CScrLuaMetatableFactory_CAimManipulator_Index();
      (void)moho::register_CScrLuaMetatableFactory_IAniManipulator_Index();
      (void)moho::register_sim_SimInits_mForms_offVariant4();
      (void)moho::register_CBoneEntityManipulatorLuaBaseClass();
      (void)moho::register_CScrLuaMetatableFactory_CBoneEntityManipulator_Index();
      (void)moho::register_sim_SimInits_mForms_offVariant6();
      (void)moho::register_CBuilderArmManipulatorLuaBaseClass();
      (void)moho::register_CScrLuaMetatableFactory_CBuilderArmManipulator_Index();
      (void)moho::register_sim_SimInits_mForms_offVariant7();
      (void)moho::register_CCollisionManipulatorLuaBaseClass();
      (void)moho::register_CScrLuaMetatableFactory_CCollisionManipulator_Index();
      (void)moho::register_sim_SimInits_mForms_offVariant8();
      (void)moho::register_CFootPlantManipulatorLuaBaseClass();
      (void)moho::register_CScrLuaMetatableFactory_CFootPlantManipulator_Index();
      (void)moho::register_sim_SimInits_mForms_offVariant9();
      (void)moho::register_sim_SimInits_mForms_off_F59B34_mFactory();
      (void)moho::register_moho_AnimationManipulator_ClassBinder();
      (void)moho::register_CAnimationManipulatorLuaBaseClass();
      (void)moho::register_RVectorType_bool();
      (void)moho::register_CScrLuaMetatableFactory_CAnimationManipulator_Index();
      (void)moho::register_sim_SimInits_mForms_offVariant11();
      (void)moho::register_CRotateManipulatorLuaBaseClass();
      (void)moho::register_CScrLuaMetatableFactory_CRotateManipulator_Index();
      (void)moho::register_sim_SimInits_mForms_offVariant13();
      (void)moho::register_CSlaveManipulatorLuaBaseClass();
      (void)moho::register_CScrLuaMetatableFactory_CSlaveManipulator_Index();
      (void)moho::register_sim_SimInits_mForms_offVariant15();
      (void)moho::register_CSlideManipulatorLuaBaseClass();
      (void)moho::register_CScrLuaMetatableFactory_CSlideManipulator_Index();
      (void)moho::register_sim_SimInits_mForms_offVariant17();
      (void)moho::register_CStorageManipulatorLuaBaseClass();
      (void)moho::register_CScrLuaMetatableFactory_CStorageManipulator_Index();
      (void)moho::register_sim_SimInits_mForms_offVariant19();
      (void)moho::register_CThrustManipulatorLuaBaseClass();
      (void)moho::register_CScrLuaMetatableFactory_CThrustManipulator_Index();
    }
  };

  [[maybe_unused]] ManipulatorStartupRegistrationsBootstrap gManipulatorStartupRegistrationsBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_RVectorType_bool_324744,
  preregister_RVectorType_bool
)
