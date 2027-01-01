// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/utils/Global.h"
#include "moho/effects/rendering/CEffectImpl.h"
#include "moho/entity/SEntAttachInfo.h"
#include "moho/math/VMatrix4.h"
#include "moho/misc/CountedObject.h"
#include "moho/resource/CParticleTexture.h"
#include "scfa/core/reflection/Reflection.h"

namespace
{
  scfa::RType* gFastVectorCountedParticleTextureType = nullptr;

  [[nodiscard]] scfa::RType* ResolveFastVectorCountedParticleTextureType()
  {
    return scfa::CachedLookup<scfa::fastvector<moho::CountedPtr<moho::CParticleTexture>>>(
      gFastVectorCountedParticleTextureType
    );
  }

} // namespace

namespace moho
{
  /**
   * Reads `CEffectImpl` base lane and member payload lanes into the object.
   */
  void CEffectImpl::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    archive->Read(moho::IEffect::StaticGetClass(), this, scfa::RRef{});
    archive->Read(scfa::RTypeOf<scfa::fastvector<float>>(), &mParams, scfa::RRef{});
    archive->Read(ResolveFastVectorCountedParticleTextureType(), &mParticleTextures, scfa::RRef{});
    archive->Read(scfa::RTypeOf<scfa::fastvector<fa::string>>(), &mStrings, scfa::RRef{});
    archive->Read(scfa::CachedLookup<moho::SEntAttachInfo>(moho::SEntAttachInfo::sType), &mEntityInfo, scfa::RRef{});
    bool newAttachment = (mNewAttachment != 0);
    archive->ReadBool(&newAttachment);
    mNewAttachment = newAttachment ? 1u : 0u;
    archive->Read(scfa::CachedLookup<moho::VMatrix4>(moho::VMatrix4::sType), &mMatrix, scfa::RRef{});
  }

  /**
   * Writes `CEffectImpl` base lane and member payload lanes from the object.
   */
  void CEffectImpl::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    NeedInputs(); // sim_EffectInputsOnDemand: a save holds the textures and curves
    archive->Write(moho::IEffect::StaticGetClass(), this, scfa::RRef{});
    archive->Write(scfa::RTypeOf<scfa::fastvector<float>>(), &mParams, scfa::RRef{});
    archive->Write(ResolveFastVectorCountedParticleTextureType(), &mParticleTextures, scfa::RRef{});
    archive->Write(scfa::RTypeOf<scfa::fastvector<fa::string>>(), &mStrings, scfa::RRef{});
    archive->Write(scfa::CachedLookup<moho::SEntAttachInfo>(moho::SEntAttachInfo::sType), &mEntityInfo, scfa::RRef{});
    archive->WriteBool(mNewAttachment != 0);
    archive->Write(scfa::CachedLookup<moho::VMatrix4>(moho::VMatrix4::sType), &mMatrix, scfa::RRef{});
  }
} // namespace moho

namespace moho
{
  struct CEffectImplSerializer : scfa::SerSaveLoadHelper<CEffectImpl>
  {};
} // namespace moho

namespace
{
  moho::CEffectImplSerializer gCEffectImplSerializer;
} // namespace
