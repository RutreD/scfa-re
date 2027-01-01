// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/effects/rendering/CEffectImpl.h"
#include "moho/effects/rendering/EffectSteps.h"
#include "moho/effects/rendering/CEffectManagerImpl.h"

#include <algorithm>
#include <cstring>
#include <new>
#include <typeinfo>

#include "scfa/core/utils/Global.h"
#include "moho/console/CConCommand.h"
#include "moho/entity/Entity.h"
#include "moho/resource/CParticleTexture.h"

namespace
{
  void ReleaseParticleTextureRef(
    moho::CParticleTexture*& texture
  ) noexcept
  {
    if (texture == nullptr) {
      return;
    }

    auto* const counted = static_cast<moho::CountedObject*>(texture);
    (void)counted->ReleaseReferenceAtomic();
    texture = nullptr;
  }

  void RetainParticleTextureRef(
    moho::CParticleTexture* const texture
  ) noexcept
  {
    if (texture == nullptr) {
      return;
    }

    auto* const counted = static_cast<moho::CountedObject*>(texture);
    counted->AddReferenceAtomic();
  }

  void AssignParticleTextureRef(
    moho::CParticleTexture*& slot,
    moho::CParticleTexture* const newTexture
  ) noexcept
  {
    if (newTexture != nullptr) {
      RetainParticleTextureRef(newTexture);
    }
    ReleaseParticleTextureRef(slot);
    slot = newTexture;
  }

  /**
   * Releases every intrusive-counted texture pointer in `[begin, end)` and
   * clears each slot after release.
   */
  void ReleaseCountedTexturePointerRangeAndClear(
    moho::CParticleTexture** begin,
    moho::CParticleTexture** const end
  ) noexcept
  {
    while (begin != end) {
      moho::CParticleTexture* const texture = *begin;
      if (texture != nullptr) {
        (void)static_cast<moho::CountedObject*>(texture)->ReleaseReferenceAtomic();
      }
      *begin = nullptr;
      ++begin;
    }
  }
} // namespace

namespace moho
{
  scfa::RType* CEffectImpl::sType = nullptr;

  bool sim_EffectInputsOnDemand = true;
  TConVar<bool> gTConVar_sim_EffectInputsOnDemand(
    "sim_EffectInputsOnDemand",
    "An emitter or trail makes its textures and curves when it is first drawn, read by a script or saved, instead of "
    "when it is created (same effects).",
    &sim_EffectInputsOnDemand
  );

  /**
   * Initializes effect parameter inline vectors, detached entity attachment
   * state, and identity matrix defaults.
   */
  CEffectImpl::CEffectImpl()
    : IEffect()
    , mParams()
    , mParticleTextures()
    , mStrings()
    , mNewAttachment(0)
    , mMatrix(VMatrix4::Identity())
  {}

  /**
   * Initializes one manager-bound effect lane while preserving the same member
   * default state used by the no-arg constructor.
   */
  CEffectImpl::CEffectImpl(
    CEffectManagerImpl* const manager,
    const int scriptObjectToken
  )
    : IEffect(manager, scriptObjectToken)
    , mParams()
    , mParticleTextures()
    , mStrings()
    , mNewAttachment(0)
    , mMatrix(VMatrix4::Identity())
  {}

  CEffectImpl::~CEffectImpl()
  {
    mEntityInfo.mAttachTargetWeak.UnlinkFromOwnerChain();

    mStrings.clear();
    mStrings.ResetStorageToInline();

    ReleaseCountedTexturePointerRangeAndClear(mParticleTextures.start_, mParticleTextures.end_);
    mParticleTextures.ResetStorageToInline();

    mParams.ResetStorageToInline();
  }

  void CEffectImpl::MakeInputs()
  {
    mInputs = EInputs::Made;
  }

  void CEffectImpl::LeaveInputs()
  {
    mInputs = EFFECT_LifetimeOnly(mManager) ? EInputs::NoCurves : EInputs::All;
    if (!sim_EffectInputsOnDemand) {
      NeedInputs();
    }
  }

  void CEffectImpl::OnInit(
    const std::int32_t paramIndex,
    const char* const paramName
  )
  {
    NeedInputs();
    if (paramName != nullptr && *paramName != '\0') {
      mStrings.start_[paramIndex].assign_owned(paramName);

      // The fresh texture is handed straight to the slot and NOT released
      // afterwards. `CountedObject` starts at `mRefCount == 0`, so
      // `AssignParticleTextureRef`'s retain is the slot's one and only
      // reference; dropping a second one here deleted the texture the instant
      // it was stored and left `mParticleTextures[paramIndex]` dangling.
      // `~CEffectImpl` then released that dangling pointer, which is the
      // `delete this` through a zeroed vptr seen in
      // `ReleaseCountedTexturePointerRangeAndClear`.
      //
      // No release lane is called on this path, which is the `else` below.
      CParticleTexture* const texture = new CParticleTexture(paramName);
      AssignParticleTextureRef(mParticleTextures.start_[paramIndex], texture);
      return;
    }

    ReleaseParticleTextureRef(mParticleTextures.start_[paramIndex]);
  }

  fa::string* CEffectImpl::GetStringParam(
    const std::int32_t paramIndex
  )
  {
    NeedInputs();
    return &mStrings.start_[paramIndex];
  }

  CParticleTexture** CEffectImpl::GetTextureParam(
    CParticleTexture** const outTexture,
    const std::int32_t paramIndex
  )
  {
    NeedInputs();
    CParticleTexture* const texture = mParticleTextures.start_[paramIndex];
    *outTexture = texture;
    RetainParticleTextureRef(texture);
    return outTexture;
  }

  float CEffectImpl::GetFloatParam(
    const std::int32_t paramIndex
  )
  {
    EFFECT_StepTouched(this); // sim_EffectSteps: the record is written back first
    return mParams.start_[paramIndex];
  }

  moho::math::Vector3f* CEffectImpl::GetVectorParam(
    moho::math::Vector3f* const outValue,
    const std::int32_t paramIndex
  )
  {
    EFFECT_StepTouched(this); // sim_EffectSteps: the record is written back first
    outValue->x = mParams.start_[paramIndex + 0];
    outValue->y = mParams.start_[paramIndex + 1];
    outValue->z = mParams.start_[paramIndex + 2];
    return outValue;
  }

  Vector4f* CEffectImpl::GetQuatParam(
    Vector4f* const outValue,
    const std::int32_t paramIndex
  )
  {
    EFFECT_StepTouched(this); // sim_EffectSteps: the record is written back first
    outValue->x = mParams.start_[paramIndex + 0];
    outValue->y = mParams.start_[paramIndex + 1];
    outValue->z = mParams.start_[paramIndex + 2];
    outValue->w = mParams.start_[paramIndex + 3];
    return outValue;
  }

  SEfxCurve* CEffectImpl::GetCurveParam(
    const std::int32_t
  )
  {
    return nullptr;
  }

  void CEffectImpl::SetFloatParam(
    const std::int32_t paramIndex,
    const float value
  )
  {
    EFFECT_StepTouched(this); // sim_EffectSteps: the record is written back first
    mParams.start_[paramIndex] = value;
    Invalidate(paramIndex, 1);
  }

  void CEffectImpl::SetVectorParam(
    const std::int32_t paramIndex,
    const moho::math::Vector3f* const value
  )
  {
    EFFECT_StepTouched(this); // sim_EffectSteps: the record is written back first
    mParams.start_[paramIndex + 0] = value->x;
    mParams.start_[paramIndex + 1] = value->y;
    mParams.start_[paramIndex + 2] = value->z;
    Invalidate(paramIndex, 3);
  }

  void CEffectImpl::SetNParam(
    const std::int32_t paramIndex,
    const float* const values,
    const std::int32_t valueCount
  )
  {
    EFFECT_StepTouched(this); // sim_EffectSteps: the record is written back first
    // Raw float-lane blob write into the effect parameter array slice.
    std::copy_n(values, static_cast<std::size_t>(valueCount), &mParams.start_[paramIndex]);
    Invalidate(paramIndex, valueCount);
  }

  void CEffectImpl::SetCurveParam(
    const std::int32_t,
    const SEfxCurve*
  )
  {}

  void CEffectImpl::SetEntity(
    Entity* const entity
  )
  {
    EFFECT_StepTouched(this); // sim_EffectSteps: the record is written back first
    mNewAttachment = 1;
    mEntityInfo.mAttachTargetWeak.ResetFromObject(entity);
    if (!EFFECT_LifetimeOnly(mManager)) { // nothing else reads the history
      entity->InitPositionHistory();
    }
    Interpolate();
  }

  void CEffectImpl::SetBone(
    Entity* const entity,
    const std::int32_t boneIndex
  )
  {
    EFFECT_StepTouched(this); // sim_EffectSteps: the record is written back first
    mNewAttachment = 1;
    mEntityInfo.mParentBoneIndex = boneIndex < 0 ? 0 : boneIndex;
    mEntityInfo.mAttachTargetWeak.ResetFromObject(entity);
    if (!EFFECT_LifetimeOnly(mManager)) { // nothing else reads the history
      entity->InitPositionHistory();
    }
    Interpolate();
  }

  void CEffectImpl::Invalidate(
    const std::int32_t,
    const std::int32_t
  )
  {}

  void CEffectImpl::Invalidate2(
    const std::int32_t
  )
  {}

  void CEffectImpl::Interpolate() {}

  scfa::RType* CEffectImpl::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(CEffectImpl));
    }
    return sType;
  }
} // namespace moho
