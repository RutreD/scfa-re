// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "legacy/containers/String.h"
#include "moho/math/VMatrix4.h"
#include "moho/mesh/Mesh.h"
#include "moho/misc/CountedObject.h"
#include "moho/misc/WeakObject.h"
#include "moho/render/CWldTerrainDecalTYPETypeInfo.h"
#include "moho/math/Vector2.h"
#include "moho/math/Vector3.h"

namespace moho
{
  class ID3DTextureSheet;
  class IWldTerrainRes;
} // namespace moho

namespace scfa
{
  class BinaryReader;
  class BinaryWriter;
} // namespace scfa

namespace moho
{

  /**
   * Terrain-decal base object from the Moho render runtime.
   *
   * The `WeakObject` base is what every observer of a decal binds to: the
   * holders (`SelectionDragger3D`'s two highlight lanes, `ScriptedDecal`'s
   * decal lane) all decode it with the downcast `moho::WeakPtr<T>` emits.
   * Because the manager owns decals and
   * hands them out, that weak head is how `~CWldTerrainDecal` blanks the
   * observers it leaves behind.
   */
  class CWldTerrainDecal : public WeakObject
  {
  public:
    /**
     * Resolves one decal type enum from the static decal-type descriptor table
     * and warns when the descriptor text is unknown.
     */
    [[nodiscard]] static EWldTerrainDecalType LookupDecalType(const fa::string& typeDescription);

    struct Quad
    {
      moho::math::Vector3f mCorner0;
      moho::math::Vector3f mCorner1;
      moho::math::Vector3f mCorner2;
      moho::math::Vector3f mCorner3;
    };

    /**
     * Seeds the terrain-decal defaults, registers the decal into the spatial
     * database, and initializes the default scale/position/orientation lanes.
     */
    CWldTerrainDecal(SpatialDB<CWldTerrainDecal>* spatialDbOwner, IWldTerrainRes* terrainRes);

    /**
     * Releases the counted runtime reference lanes and clears spatial-db
     * registration before object teardown.
     */
    virtual ~CWldTerrainDecal();

    void DecalSave(scfa::BinaryWriter& writer);

    /**
     * Inverse of DecalSave: reads index/type, a per-slot name count with each name deserialized and applied via
     * SetName, then scale/position/orientation vectors, cutoff lanes, and the terminal runtime token.
     */
    void DecalLoad(scfa::BinaryReader& reader);

    /**
     * Updates the decal's named texture lanes and per-slot name metadata.
     */
    virtual void SetName(const fa::string& name, int slot);

    /**
     * Updates world scale and immediately refreshes derived bounds/transforms.
     */
    void SetScale(const moho::math::Vector3f& scale);

    /**
     * Updates world position and immediately refreshes derived bounds/transforms.
     */
    void SetPosition(const moho::math::Vector3f& position);

    /**
     * Updates orientation euler lanes and immediately refreshes derived transforms.
     */
    void SetOrientation(const moho::math::Vector3f& orientation);

    /**
     * Stores orientation/position/scale lanes in one pass, then refreshes decal state.
     */
    void SetParameters(
      const moho::math::Vector3f& orientation,
      const moho::math::Vector3f& position,
      const moho::math::Vector3f& scale
    );

    /**
     * Resolves one animated decal texture lane by slot using frame phase `(frameSeed + phaseOffset) * mFadeDistance *
     * 0.1`, and returns one retained texture-sheet handle.
     */
    [[nodiscard]] std::shared_ptr<ID3DTextureSheet> GetTexture(int slot, float phaseOffset, int frameSeed) const;

    /**
     * Projects one decal corner in world space.
     */
    virtual moho::math::Vector2f ComputeCorner(const moho::math::Vector2f& corner) const;

    /**
     * Toggles flatness optimization for this decal lane.
     */
    virtual void EnableFlatOptimization(bool enabled);

    /**
     * Evaluates whether one quad is flat enough to keep the current LOD.
     */
    virtual bool ComputeFlatness(Quad& quad);

    /**
     * Computes the distance-based cutoff LOD for the decal.
     */
    virtual float ComputeCutoffLOD(float distance) const;
    /**
     * Computes distance-fade alpha against either near-cutoff or far-cutoff
     * lanes using `ren_DecalFadeFraction`.
     */
    [[nodiscard]] float GetLODAlpha(float distance) const;

    /**
     * Stores one explicit cutoff-lod scalar and updates spatial-db dissolve sort key.
     */
    void SetCutoffLOD(float cutoffLod);

    /**
     * Advances runtime decal state for the current frame.
     */
    virtual void Update();

    static fa::string sTypeDesc[10];

  public:
    /**
     * Is the `WeakObject` base's `weakLinkHead_`.
     */
    IWldTerrainRes* mTerrainRes;
    SpatialDBEntry<CWldTerrainDecal> mEntry;
    std::uint32_t mVecIndex;
    std::int32_t mIndex;
    EWldTerrainDecalType mType;
    /**
     * Graphics-fidelity band this decal belongs to. A full dword, whose
     * default is likewise 1.
     */
    std::int32_t mFidelity;
    fa::string mNames[2];
    moho::math::Vector3f mScale;
    moho::math::Vector3f mPosition;
    moho::math::Vector3f mOrientation;
    float mCutoffLOD;
    float mNearCutoff;
    std::int32_t mRemoveTick;
    float mCurrentAlpha;
    float mFadeDistance;
    std::int32_t mDecalHandle;
    /**
     * Owning army, or -1 for a decal that came off the map rather than out of
     * the sim. `CDecalManager::AddDecals` copies `SDecalInfo::mArmy` here, and
     * the constructor seeds -1.
     */
    std::int32_t mArmy;
    CountedPtr<CountedObject> mResourceRefs[2];
    VMatrix4 mTexMatrix;
    VMatrix4 mTangentMatrix;
    float mBoundsMinX;
    float mBoundsMinZ;
    float mBoundsMaxX;
    float mBoundsMaxZ;
    std::uint8_t mFlatOptimizationEnabled;
    std::uint8_t mFlatnessCacheValid;
    std::uint8_t mCachedFlatResult;
    Quad mCachedFlatQuad;
  };
} // namespace moho
