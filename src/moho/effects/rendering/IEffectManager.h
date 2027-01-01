// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "scfa/core/containers/String.h"
#include "moho/math/Vector3.h"

namespace scfa
{
  class RType;
} // namespace scfa

namespace moho
{
  class CHostedEffectManager;
  class Entity;
  class IEffect;
  struct RBeamBlueprint;
  class Sim;

  /**
   * Stores beam endpoint transform defaults used by beam-spawn payload lanes.
   */
  struct SCreateBeamTransform
  {
    std::array<float, 4> mOrientation;
    moho::math::Vector3<float> mPosition;
  };

  /**
   * Carries one beam-spawn request from sim-console command parsing into
   * `IEffectManager::CreateBeam`.
   */
  struct SCreateBeamParams
  {
    /**
     * Initializes one beam create payload with default attachment, geometry,
     * texture, transform, and blend-mode lanes.
     */
    SCreateBeamParams();

    Entity* mAttachEntity;
    std::int32_t mAttachBoneIndex;
    std::int32_t mAttachArmyIndex;
    moho::math::Vector3<float> mStart;
    moho::math::Vector3<float> mEnd;
    float mLifetime;
    float mWidth;
    float mTextureScale;
    fa::string mTexture;
    SCreateBeamTransform mSpawnTransform;
    std::int32_t mBlendMode;
  };

  class IEffectManager
  {
  public:
    static scfa::RType* sType;

    [[nodiscard]]
    static scfa::RType* StaticGetClass();

  protected:
    /**
     * Initializes the interface base vtable for effect-manager ownership.
     */
    IEffectManager();

  public:
    virtual ~IEffectManager();

    [[nodiscard]]
    virtual Sim* GetSim() const = 0;

    virtual IEffect* CreateEmitter(moho::math::Vector3<float> position, const char* blueprintName, int armyIndex) = 0;

    virtual IEffect* CreateAttachedEmitter(
      Entity* entity,
      int boneIndex,
      const char* blueprintName,
      int armyIndex,
      bool movement = false
    ) = 0;

    virtual IEffect* CreateEmitterAtBone(Entity* entity, int boneIndex, const char* blueprintName, int armyIndex) = 0;

    virtual IEffect* CreateEmitterAtEntity(Entity* entity, const char* blueprintName, int armyIndex) = 0;

    virtual IEffect* CreateEmitterOnEntity(Entity* entity, const char* blueprintName, int armyIndex) = 0;

    virtual IEffect* CreateBeam(const RBeamBlueprint* beamBlueprint, int armyIndex) = 0;

    /**
     * Creates one beam from the packed request contract. Concrete binary
     * ownership belongs to the `CEffectManagerImpl` override.
     */
    virtual IEffect* CreateBeam(const SCreateBeamParams& params) = 0;

    virtual IEffect* CreateBeamEntityToEntity(
      Entity* sourceEntity,
      int sourceBoneIndex,
      Entity* targetEntity,
      int targetBoneIndex,
      const RBeamBlueprint* beamBlueprint,
      int armyIndex
    ) = 0;

    virtual IEffect* AttachBeamEntityToEntity(
      Entity* sourceEntity,
      int sourceBoneIndex,
      Entity* targetEntity,
      int targetBoneIndex,
      const RBeamBlueprint* beamBlueprint,
      int armyIndex
    ) = 0;

    virtual IEffect* CreateTrail(Entity* entity, int boneIndex, const char* blueprintName, int armyIndex) = 0;

    virtual void CreateLightParticle(
      moho::math::Vector3<float> position,
      const fa::string& texturePrimary,
      const fa::string& textureSecondary,
      float size,
      float lifetime,
      int armyIndex
    ) = 0;

    virtual void Tick() = 0;

    virtual void DestroyEffect(IEffect* effect) = 0;

    virtual void PurgeDestroyedEffects() = 0;

    /**
     * Added in our engine implementation (server mode, plan WP9.3), after its slots: the manager that hosts effects
     * outside a `Sim` (the server-mode client, moho/effects/rendering/CHostedEffectManager.h), or null for the sim's.
     */
    [[nodiscard]] virtual const CHostedEffectManager* AsHosted() const noexcept;
  };

  static_assert(std::is_polymorphic<IEffectManager>::value, "IEffectManager must remain polymorphic");
} // namespace moho
