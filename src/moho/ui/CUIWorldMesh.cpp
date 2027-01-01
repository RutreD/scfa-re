// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CUIWorldMesh.h"

#include <memory>
#include <set>
#include <typeinfo>
#include <vector>

#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Logging.h"
#include "moho/lua/SCR_Color.h"
#include "moho/mesh/Mesh.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/resource/ResourceManager.h"
#include "moho/resource/RScmResource.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/unit/core/UserUnit.h"

namespace moho
{
  namespace
  {
    /**
     * Returns the lazily cached reflection descriptor for `CUIWorldMesh`.
     */
    [[nodiscard]] scfa::RType* CachedCUIWorldMeshTypeBridge()
    {
      if (CUIWorldMesh::sType == nullptr) {
        CUIWorldMesh::sType = scfa::LookupRType(typeid(CUIWorldMesh));
      }
      return CUIWorldMesh::sType;
    }

    [[nodiscard]] const char* LuaStringOrEmpty(
      const LuaPlus::LuaObject& object
    ) noexcept
    {
      const char* const value = object.GetString();
      return value != nullptr ? value : "";
    }
  } // namespace

  scfa::RType* CUIWorldMesh::sType = nullptr;

  /**
   * Returns cached reflection descriptor for `CUIWorldMesh`.
   */
  scfa::RType* CUIWorldMesh::GetClass() const
  {
    return CachedCUIWorldMeshTypeBridge();
  }

  /**
   * Packs `{this, GetClass()}` as a reflection reference handle.
   */
  scfa::RRef CUIWorldMesh::GetDerivedObjectRef()
  {
    return scfa::MakeSelfRef(this);
  }

  /**
   * Initializes one script-visible world-mesh owner and binds the provided
   * Lua object.
   */
  namespace
  {
    /**
     * Added in our engine implementation (CUIWorldMesh::DestroyAllOf): every live world mesh. Main
     * thread only, as the UI.
     */
    std::set<CUIWorldMesh*>& LiveWorldMeshes()
    {
      static auto* const live = new std::set<CUIWorldMesh*>();
      return *live;
    }
  } // namespace

  CUIWorldMesh::CUIWorldMesh(
    const LuaPlus::LuaObject& luaObject
  )
    : CScriptObject()
    , mMeshInstance(nullptr)
  {
    SetLuaObject(luaObject);
    LiveWorldMeshes().insert(this);
  }

  int CUIWorldMesh::DestroyAllOf(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr) {
      return 0;
    }
    LuaPlus::LuaState* const root = state->GetRootState();
    std::vector<CUIWorldMesh*> doomed;
    for (CUIWorldMesh* const mesh : LiveWorldMeshes()) {
      LuaPlus::LuaState* const owner = mesh->cObject.m_state;
      if (owner != nullptr && owner->GetRootState() == root) {
        doomed.push_back(mesh);
      }
    }
    for (CUIWorldMesh* const mesh : doomed) {
      delete mesh;
    }
    return static_cast<int>(doomed.size());
  }

  /**
   * Releases the owned mesh-instance lane when the mesh renderer runtime is
   * still available, then tears down base script-object storage.
   */
  CUIWorldMesh::~CUIWorldMesh()
  {
    LiveWorldMeshes().erase(this);
    if (mMeshInstance != nullptr && MeshRenderer::GetInstance() != nullptr) {
      delete mMeshInstance;
      mMeshInstance = nullptr;
    }
  }

  /**
   * Resolves one world-mesh descriptor table and updates the owned mesh
   * instance from either direct model/material lanes or unit blueprint data.
   */
  void CUIWorldMesh::SetMesh(
    const LuaPlus::LuaObject& meshDescriptor
  )
  {
    float uniformScale = 1.0f;
    int color = -1;
    float lodCutoff = 1000.0f;

    if (const LuaPlus::LuaObject uniformScaleObject = meshDescriptor["UniformScale"]; !uniformScaleObject.IsNil()) {
      uniformScale = uniformScaleObject.GetNumber();
    }

    if (const LuaPlus::LuaObject colorObject = meshDescriptor["Color"]; !colorObject.IsNil()) {
      fa::string encodedColor(LuaStringOrEmpty(colorObject));
      color = static_cast<int>(SCR_DecodeColor(encodedColor));
    }

    if (const LuaPlus::LuaObject lodCutoffObject = meshDescriptor["LODCutoff"]; !lodCutoffObject.IsNil()) {
      lodCutoff = lodCutoffObject.GetNumber();
    }

    MeshRenderer* const meshRenderer = MeshRenderer::GetInstance();
    if (const LuaPlus::LuaObject meshNameObject = meshDescriptor["MeshName"]; !meshNameObject.IsNil()) {
      const LuaPlus::LuaObject shaderNameObject = meshDescriptor["ShaderName"];
      const LuaPlus::LuaObject textureNameObject = meshDescriptor["TextureName"];
      if (shaderNameObject.IsNil() || textureNameObject.IsNil()) {
        scfa::Warnf("WorldMesh:SetMesh - a MeshName was given without ShaderName or TextureName");
        return;
      }

      // The shared `GetModel` lane, same as every other model consumer.
      const std::shared_ptr<RScmResource> modelResource = GetModel(LuaStringOrEmpty(meshNameObject), nullptr);
      const fa::string textureName(LuaStringOrEmpty(textureNameObject));
      const fa::string shaderName(LuaStringOrEmpty(shaderNameObject));
      const fa::string emptyTextureName{};
      const std::shared_ptr<MeshMaterial> material = MeshMaterial::Create(
        shaderName, textureName, emptyTextureName, emptyTextureName, emptyTextureName, emptyTextureName, nullptr
      );

      CWldSession* const worldSession = WLD_GetActiveSession();
      const int gameTick = worldSession != nullptr ? worldSession->mGameTick : 0;
      const moho::math::Vector3f scale{uniformScale, uniformScale, uniformScale};
      mMeshInstance = meshRenderer != nullptr
        ? meshRenderer->CreateMeshInstance(gameTick, color, modelResource, scale, false, material, lodCutoff)
        : nullptr;
    } else {
      const LuaPlus::LuaObject blueprintIdObject = meshDescriptor["BlueprintID"];
      if (blueprintIdObject.IsNil()) {
        scfa::Warnf("WorldMesh:SetMesh - no mesh given");
        return;
      }

      CWldSession* const worldSession = WLD_GetActiveSession();
      RMeshBlueprint* meshBlueprint = nullptr;
      float blueprintUniformScale = uniformScale;
      int gameTick = 0;
      if (worldSession != nullptr && worldSession->mRules != nullptr) {
        fa::string blueprintId(LuaStringOrEmpty(blueprintIdObject));
        RResId normalizedBlueprintId{};
        scfa::STR_CopyFilename(&normalizedBlueprintId.name, &blueprintId);

        if (
          RUnitBlueprint* const unitBlueprint = worldSession->mRules->GetUnitBlueprint(normalizedBlueprintId);
          unitBlueprint != nullptr
        ) {
          meshBlueprint = worldSession->mRules->GetMeshBlueprint(unitBlueprint->Display.MeshBlueprint);
          blueprintUniformScale = unitBlueprint->Display.UniformScale;
        }
        gameTick = worldSession->mGameTick;
      }

      std::shared_ptr<MeshMaterial> material;
      if (ui_TransportPreOrders) {
        const LuaPlus::LuaObject shaderNameObject = meshDescriptor["ShaderName"];
        if (
          !shaderNameObject.IsNil() && meshBlueprint != nullptr &&
          meshBlueprint->mLods.begin() != meshBlueprint->mLods.end()
        ) {
          const RMeshBlueprintLOD* const lod = meshBlueprint->mLods.begin();
          const fa::string shaderName(LuaStringOrEmpty(shaderNameObject));
          const fa::string emptyTextureName{};
          material = MeshMaterial::Create(
            shaderName,
            lod->mAlbedoName,
            lod->mNormalsName,
            lod->mSpecularName,
            emptyTextureName,
            emptyTextureName,
            nullptr
          );
        }
      }

      const moho::math::Vector3f scale{blueprintUniformScale, blueprintUniformScale, blueprintUniformScale};
      mMeshInstance = meshRenderer != nullptr
        ? meshRenderer->CreateMeshInstance(gameTick, color, meshBlueprint, scale, false, material)
        : nullptr;
    }

    if (mMeshInstance != nullptr) {
      mMeshInstance->isHidden = 1;
    } else {
      scfa::Warnf("WorldMesh:SetMesh - MeshInsance could not be created");
    }
  }

  /**
   * Refreshes the owned mesh instance's interpolated lanes and copies its current world-space bounding sphere into
   * `outSphere`. There is no null check on the output pointer.
   */
  moho::math::Sphere3f& CUIWorldMesh::GetWorldSphere(
    moho::math::Sphere3f& outSphere
  ) const
  {
    if (mMeshInstance != nullptr) {
      mMeshInstance->UpdateInterpolatedFields();
      outSphere = mMeshInstance->sphere;
    }
    return outSphere;
  }

  /**
   * Refreshes the owned mesh instance's interpolated lanes and copies its current world-space axis-aligned bounds into
   * `outBounds`.
   */
  moho::math::AxisAlignedBox3f& CUIWorldMesh::GetWorldBounds(
    moho::math::AxisAlignedBox3f& outBounds
  ) const
  {
    if (mMeshInstance != nullptr) {
      mMeshInstance->UpdateInterpolatedFields();
      outBounds.Min.x = mMeshInstance->xMin;
      outBounds.Min.y = mMeshInstance->yMin;
      outBounds.Min.z = mMeshInstance->zMin;
      outBounds.Max.x = mMeshInstance->xMax;
      outBounds.Max.y = mMeshInstance->yMax;
      outBounds.Max.z = mMeshInstance->zMax;
    }
    return outBounds;
  }
} // namespace moho
