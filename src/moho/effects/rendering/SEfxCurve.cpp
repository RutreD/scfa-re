// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/effects/rendering/SEfxCurve.h"
#include "moho/effects/rendering/EffectTickObserver.h"

#include <cstddef>
#include <limits>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/math/MathReflection.h"
#include "moho/resource/blueprints/REmitterBlueprint.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace scfa
{
  template <class T>
  class RFastVectorType;

  template <>
  class RFastVectorType<moho::SEfxCurve> final : public scfa::RType, public scfa::RIndexed
  {
  public:
    [[nodiscard]] const char* GetName() const override;

    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;

    [[nodiscard]] const scfa::RIndexed* IsIndexed() const override;

    void Init() override;

    scfa::RRef SubscriptIndex(void* obj, int ind) const override;

    size_t GetCount(void* obj) const override;

    void SetCount(void* obj, int count) const override;

    ~RFastVectorType() override;

  private:
    static void SerLoad(scfa::ReadArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    static void SerSave(scfa::WriteArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);
  };
} // namespace scfa

namespace
{
  using FastVectorSEfxCurveType = scfa::RFastVectorType<moho::SEfxCurve>;

  [[nodiscard]] FastVectorSEfxCurveType* AcquireFastVectorSEfxCurveType()
  {
    static FastVectorSEfxCurveType sInstance;
    return &sInstance;
  }

  [[nodiscard]] scfa::RType* CachedSEfxCurveType()
  {
    return moho::SEfxCurve::StaticGetClass();
  }
} // namespace

namespace scfa
{
  /**
   * Reads vector length, resizes payload storage with default `SEfxCurve`
   * fill, then deserializes each element with the archived owner reference.
   */
  void RFastVectorType<moho::SEfxCurve>::SerLoad(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int /*version*/,
    scfa::RRef* const ownerRef
  )
  {
    auto& vec = *static_cast<scfa::core::FastVectorInline<moho::SEfxCurve>*>(objectPtr);

    unsigned int count = 0;
    archive->ReadCount(&count);

    const moho::SEfxCurve fill{};
    vec.resize(count, fill);

    for (unsigned int i = 0; i < count; ++i) {
      scfa::RType* elementType = CachedSEfxCurveType();
      archive->Read(elementType, &vec[i], *ownerRef);
    }
  }

  /**
   * Writes current vector length, then serializes each `SEfxCurve` element.
   */
  void RFastVectorType<moho::SEfxCurve>::SerSave(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int /*version*/,
    scfa::RRef* const ownerRef
  )
  {
    auto& vec = *static_cast<scfa::core::FastVectorInline<moho::SEfxCurve>*>(objectPtr);
    const unsigned int count = static_cast<unsigned int>(vec.size());
    archive->WriteUInt(count);

    for (unsigned int i = 0; i < count; ++i) {
      scfa::RType* elementType = CachedSEfxCurveType();
      archive->Write(elementType, &vec[i], *ownerRef);
    }
  }

  /**
   * Builds `fastvector<SEfxCurve>` once and returns it.
   */
  const char* RFastVectorType<moho::SEfxCurve>::GetName() const
  {
    static const fa::string sName = scfa::STR_Printf("fastvector<%s>", CachedSEfxCurveType()->GetName());
    return sName.c_str();
  }

  /**
   * Appends `size=<count>` to the base reflection lexical dump string.
   */
  fa::string RFastVectorType<moho::SEfxCurve>::GetLexical(
    const scfa::RRef& ref
  ) const
  {
    const fa::string base = scfa::RType::GetLexical(ref);
    return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
  }

  /**
   * Exposes indexed reflection interface for fastvector element lookup.
   */
  const scfa::RIndexed* RFastVectorType<moho::SEfxCurve>::IsIndexed() const
  {
    return this;
  }

  /**
   * Initializes runtime layout/version metadata and archive callbacks.
   */
  void RFastVectorType<moho::SEfxCurve>::Init()
  {
    size_ = sizeof(scfa::core::FastVectorInline<moho::SEfxCurve>);
    version_ = 1;
    serLoadFunc_ = &RFastVectorType<moho::SEfxCurve>::SerLoad;
    serSaveFunc_ = &RFastVectorType<moho::SEfxCurve>::SerSave;
  }

  /**
   * Returns reflected element reference for index `ind` in raw vector storage.
   */
  scfa::RRef RFastVectorType<moho::SEfxCurve>::SubscriptIndex(
    void* obj,
    const int ind
  ) const
  {
    scfa::RRef out{};
    auto& vec = *static_cast<scfa::core::FastVectorInline<moho::SEfxCurve>*>(obj);
    out = scfa::MakeRRef<moho::SEfxCurve>(vec.Data() + ind);
    return out;
  }

  /**
   * Returns number of `SEfxCurve` elements in raw fastvector storage.
   */
  size_t RFastVectorType<moho::SEfxCurve>::GetCount(
    void* obj
  ) const
  {
    return static_cast<const scfa::fastvector<moho::SEfxCurve>*>(obj)->size();
  }

  /**
   * Resizes raw fastvector storage to `count`, default-constructing fill values.
   */
  void RFastVectorType<moho::SEfxCurve>::SetCount(
    void* obj,
    const int count
  ) const
  {
    auto& vec = *static_cast<scfa::core::FastVectorInline<moho::SEfxCurve>*>(obj);
    const moho::SEfxCurve fill{};
    vec.resize(static_cast<std::size_t>(count), fill);
  }

  /**
   * Destroys vector/reflection owned buffers through `RType` base teardown.
   */
  RFastVectorType<moho::SEfxCurve>::~RFastVectorType() = default;
} // namespace scfa

namespace moho
{
  /**
   * Returns the key nearest `point` in curve space, measuring plain Euclidean distance over `(time, value)` and
   * ignoring the tangent lane.
   */
  moho::math::Vector3f* FindNearestCurveKey(
    SEfxCurve& curve,
    const moho::math::Vector2f& point
  )
  {
    moho::math::Vector3f* const keysEnd = curve.mKeys.end();
    moho::math::Vector3f* nearest = keysEnd;
    float nearestDistance = scfa::pInf;

    for (moho::math::Vector3f* key = curve.mKeys.begin(); key != keysEnd; ++key) {
      const float deltaTime = point.x - key->x;
      const float deltaValue = point.y - key->y;
      const float distance = std::sqrt(deltaTime * deltaTime + deltaValue * deltaValue);
      if (nearestDistance > distance) {
        nearestDistance = distance;
        nearest = key;
      }
    }

    return nearest;
  }

  /**
   * Erases `[first, last)` from the key vector by shifting the trailing keys down over the hole and pulling the end
   * lane back. Matches `std::vector::erase(first, last)` semantics for the 12-byte key stride.
   */
  moho::math::Vector3f* EraseEmitterCurveKeyRange(
    moho::math::Vector3f* const first,
    moho::math::Vector3f* const last,
    SEfxCurve& curve
  )
  {
    if (first == last) {
      return first;
    }

    // Shift the survivors down over [first, last) and rebase mLast -- the
    // container's Erase(first, last) is exactly this loop.
    return curve.mKeys.erase(first, last);
  }

  /**
   * Recomputes Y min/max bounds from the current key vector by scanning every `(x,y,z)` key lane.
   */
  void RecomputeEmitterCurveYBounds(
    SEfxCurve& curve
  )
  {
    curve.mBoundsMin.y = scfa::pInf;
    curve.mBoundsMax.y = -scfa::pInf;

    for (moho::math::Vector3f* key = curve.mKeys.begin(); key != curve.mKeys.end(); ++key) {
      if (curve.mBoundsMin.y > key->y) {
        curve.mBoundsMin.y = key->y;
      }
      if (key->y > curve.mBoundsMax.y) {
        curve.mBoundsMax.y = key->y;
      }
    }
  }

  SEfxCurve::SEfxCurve(
    const SEfxCurve& other
  )
    : mBoundsMin(other.mBoundsMin)
    , mBoundsMax(other.mBoundsMax)
    , mKeys()
  {
    mKeys.ResetFrom(other.mKeys);
  }

  SEfxCurve& SEfxCurve::operator=(
    const SEfxCurve& other
  )
  {
    if (this == &other) {
      return *this;
    }

    mBoundsMin = other.mBoundsMin;
    mBoundsMax = other.mBoundsMax;
    mKeys.ResetFrom(other.mKeys);
    return *this;
  }

  /**
   * Evaluates one interpolated curve sample at `interp` and applies per-key
   * random spread (Z lane) through the process-global random helper.
   */
  float SEfxCurve::GetValue(
    const float interp
  ) const
  {
    const moho::math::Vector3f* const keysBegin = mKeys.begin();
    const moho::math::Vector3f* const keysEnd = mKeys.end();
    if (keysBegin == keysEnd) {
      return 0.0f;
    }

    const auto RandomizedValue = [](const float center, const float spread) {
      // Plan WPR.10: headless's `--effect-dump-centred` holds the spread at its centre (EffectTickObserver.h); false
      // in the game, which draws as before.
      const double randomUnit = gEffectCurveSpreadCentred ? 0.5 : moho::MathGlobalRandomUnitSafe();
      return static_cast<float>((randomUnit - 0.5) * spread + center);
    };

    const moho::math::Vector3f* key = keysBegin;
    while (key != keysEnd && key->x <= interp) {
      ++key;
    }

    if (key == keysEnd) {
      const moho::math::Vector3f& lastKey = keysEnd[-1];
      return RandomizedValue(lastKey.y, lastKey.z);
    }

    if (key == keysBegin) {
      return RandomizedValue(key->y, key->z);
    }

    const moho::math::Vector3f& currentKey = *key;
    const moho::math::Vector3f& previousKey = key[-1];
    const float interpolation = (interp - previousKey.x) / (currentKey.x - previousKey.x);
    const float yCenter = previousKey.y + (currentKey.y - previousKey.y) * interpolation;
    const float zSpread = previousKey.z + (currentKey.z - previousKey.z) * interpolation;
    return RandomizedValue(yCenter, zSpread);
  }

  /**
   * Rescales the curve key X lanes to a new X range, updates stored X bounds,
   * then recomputes Y min/max bounds from all retained keys.
   */
  SEfxCurve* RescaleEmitterCurveXRange(
    SEfxCurve* const curve,
    const float minX,
    const float maxX
  )
  {
    if (curve == nullptr) {
      return nullptr;
    }

    const float scale = (maxX - minX) / (curve->mBoundsMax.x - curve->mBoundsMin.x);
    for (moho::math::Vector3f* key = curve->mKeys.begin(); key != curve->mKeys.end(); ++key) {
      key->x = key->x * scale;
    }

    curve->mBoundsMax.x = maxX;
    curve->mBoundsMin.x = minX;
    RecomputeEmitterCurveYBounds(*curve);
    return curve;
  }

  /**
   * Inserts one key into ascending-X order and refreshes Y bounds from all
   * retained keys.
   */
  void InsertEmitterCurveKey(
    SEfxCurve& curve,
    const moho::math::Vector3f& key
  )
  {
    moho::math::Vector3f* insertPosition = curve.mKeys.begin();
    while (insertPosition != curve.mKeys.end() && insertPosition->x <= key.x) {
      ++insertPosition;
    }

    curve.mKeys.InsertAt(insertPosition, &key, &key + 1);
    RecomputeEmitterCurveYBounds(curve);
  }

  /**
   * Clears runtime key storage, imports all blueprint keys in ascending-X
   * order, and assigns default bounds/key when source keys are empty.
   */
  void BuildEmitterCurveFromBlueprint(
    SEfxCurve& destination,
    const REmitterBlueprintCurve& source
  )
  {
    destination.mKeys.ResetStorageToInline();

    if (!source.Keys.empty()) {
      for (const REmitterCurveKey* key = source.Keys.begin(); key != source.Keys.end(); ++key) {
        InsertEmitterCurveKey(destination, moho::math::Vector3f(key->X, key->Y, key->Z));
      }

      destination.mBoundsMin.x = 0.0f;
      destination.mBoundsMax.x = source.XRange;
      return;
    }

    destination.mBoundsMin.x = 0.0f;
    destination.mBoundsMax.x = 10.0f;
    InsertEmitterCurveKey(destination, moho::math::Vector3f(5.0f, 0.0f, 0.0f));
  }

  scfa::RType* SEfxCurve::sType = nullptr;

  scfa::RType* SEfxCurve::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(SEfxCurve));
    }
    return sType;
  }

  void SEfxCurve::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef nullOwner{};
    scfa::RType* const vector2Type = scfa::LookupRType(typeid(moho::math::Vector2f));
    scfa::RType* const keyVectorType = scfa::LookupRType(typeid(scfa::fastvector<moho::math::Vector3f>));

    archive->Read(vector2Type, &mBoundsMin, nullOwner);
    archive->Read(vector2Type, &mBoundsMax, nullOwner);
    archive->Read(keyVectorType, &mKeys, nullOwner);
  }

  void SEfxCurve::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef nullOwner{};
    scfa::RType* const vector2Type = scfa::LookupRType(typeid(moho::math::Vector2f));
    scfa::RType* const keyVectorType = scfa::LookupRType(typeid(scfa::fastvector<moho::math::Vector3f>));

    archive->Write(vector2Type, &mBoundsMin, nullOwner);
    archive->Write(vector2Type, &mBoundsMax, nullOwner);
    archive->Write(keyVectorType, &mKeys, nullOwner);
  }

  /**
   * Constructs/preregisters RTTI metadata for `scfa::fastvector<SEfxCurve>`.
   */
  scfa::RType* preregister_FastVectorSEfxCurveType()
  {
    FastVectorSEfxCurveType* const type = AcquireFastVectorSEfxCurveType();
    scfa::PreRegisterRType(typeid(scfa::fastvector<SEfxCurve>), type);
    return type;
  }

  /**
   * Registers `fastvector<SEfxCurve>` reflection and installs process-exit teardown.
   */
  void register_FastVectorSEfxCurveType()
  {
    (void)preregister_FastVectorSEfxCurveType();
  }
} // namespace moho

namespace
{
  struct SEfxCurveFastVectorReflectionBootstrap
  {
    SEfxCurveFastVectorReflectionBootstrap()
    {
      (void)moho::register_FastVectorSEfxCurveType();
    }
  };

  [[maybe_unused]] SEfxCurveFastVectorReflectionBootstrap gSEfxCurveFastVectorReflectionBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_FastVectorSEfxCurveType_a4fe50,
  moho::preregister_FastVectorSEfxCurveType
)
SCFA_PREREGISTER_INIT(
  register_FastVectorSEfxCurveType_a4fe50,
  moho::register_FastVectorSEfxCurveType
)

namespace moho
{
  struct SEfxCurveSerializer : scfa::SerSaveLoadHelper<SEfxCurve>
  {};
} // namespace moho

namespace
{
  moho::SEfxCurveSerializer gSEfxCurveSerializer;
} // namespace
