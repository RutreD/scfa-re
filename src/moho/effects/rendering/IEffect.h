// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <cstddef>

#include "legacy/containers/String.h"
#include "moho/containers/TDatList.h"
#include "moho/math/Vector4f.h"
#include "moho/script/CScriptObject.h"
#include "moho/math/Vector3.h"

namespace moho
{
  class CParticleTexture;
  class CEffectManagerImpl;
  class IEffectManager;
  class Entity;
  struct SEfxCurve;

  /**
   * Base of every sim effect (emitters, beams, trails).
   *
   * `CEffectImpl`'s bases are `CScriptObject`, `TDatListItem<IEffect, void>`
   * and the empty `InstanceCounter<IEffect>`. The list item is this effect's link in
   * its manager's `mActiveEffects` / `mDestroyedEffects` ring.
   */
  class IEffect : public CScriptObject, public TDatListItem<IEffect, void>, public InstanceCounter<IEffect>
  {
  public:
    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    static scfa::RType* sType;
    static scfa::RType* sPointerType;

    /**
     * Returns the reflection descriptor for `IEffect`, resolving it into
     * `sType` on first use. Inlined into every body that names the type (...).
     */
    [[nodiscard]]
    static scfa::RType* StaticGetClass();

    /**
     * Returns the reflection descriptor for `IEffect*`. The first call constructs the function-local
     * `scfa::RPointerType<IEffect>`, whose constructor pre-registers it under `typeid(IEffect*)`.
     */
    [[nodiscard]]
    static scfa::RType* GetPointerType();

    [[nodiscard]]
    scfa::RType* GetClass() const override;

    /**
     * Default-constructs the script object with no Lua binding, leaving the effect unowned (`mManager` null,
     * `mScriptObjectToken` -1). This is the serializer's construction path.
     */
    IEffect();

    /**
     * Binds the script object to the `IEffect` metatable in the manager's sim
     * Lua state, then records the owning manager and the script token.
     */
    IEffect(CEffectManagerImpl* manager, int scriptObjectToken);

    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Returns the manager that owns this effect.
     */
    [[nodiscard]]
    IEffectManager* GetManager() const noexcept;

    /**
     * Nothing of its own: the body is the base destructors, in reverse declaration order -- the instance count drops,
     * the manager-list link unlinks, then `CScriptObject` tears down.
     */
    ~IEffect() override;

    virtual void OnInit(std::int32_t paramIndex, const char* paramName);
    virtual fa::string* GetStringParam(std::int32_t paramIndex);
    virtual CParticleTexture** GetTextureParam(CParticleTexture** outTexture, std::int32_t paramIndex);
    virtual float GetFloatParam(std::int32_t paramIndex);
    virtual moho::math::Vector3f* GetVectorParam(moho::math::Vector3f* outValue, std::int32_t paramIndex);
    virtual Vector4f* GetQuatParam(Vector4f* outValue, std::int32_t paramIndex);
    virtual SEfxCurve* GetCurveParam(std::int32_t paramIndex);
    virtual void SetVectorParam(std::int32_t paramIndex, const moho::math::Vector3f* value);
    virtual void SetFloatParam(std::int32_t paramIndex, float value);
    virtual void SetNParam(std::int32_t paramIndex, const float* values, std::int32_t valueCount);
    virtual void SetCurveParam(std::int32_t paramIndex, const SEfxCurve* curve);
    virtual void SetEntity(Entity* entity);
    virtual void SetBone(Entity* entity, std::int32_t boneIndex);
    virtual void OnTick();

  public:
    IEffectManager* mManager;
    std::int32_t mScriptObjectToken;
    /**
     * Added in our engine implementation (sim_EffectSteps): where its manager's table keeps the place of this effect's
     * record. Only CEffectSteps reads and writes it; it is not saved.
     */
    std::uint32_t mStepSlot = 0xFFFFFFFFu;
  };

  /**
   * Returns cached `IEffect` metatable object from Lua object-factory storage.
   */
  LuaPlus::LuaObject* func_CreateLuaIEffect(LuaPlus::LuaObject* object, LuaPlus::LuaState* state);
} // namespace moho
