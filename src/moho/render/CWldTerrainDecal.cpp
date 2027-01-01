// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/CWldTerrainDecal.h"

#include <utility>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <vector>

#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/BinaryWriter.h"
#include "scfa/core/utils/Logging.h"
#include "moho/animation/CAnimTexture.h"
#include "moho/resource/IResources.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/MapFileLimits.h"
#include "moho/sim/STIMap.h"

namespace
{
  constexpr float kHeightWordScale = 0.0078125f;

  struct PlaneEquation
  {
    moho::math::Vector3f mNormal;
    float mDistance;
  };

  [[nodiscard]] const moho::CHeightField& GetTerrainHeightField(
    const moho::IWldTerrainRes& terrainRes
  ) noexcept
  {
    const auto* const map = terrainRes.mMap;
    return *map->GetHeightField();
  }

  [[nodiscard]] int ClampHeightSampleIndex(
    const int coordinate,
    const int extent
  ) noexcept
  {
    int clamped = extent - 1;
    if (coordinate < clamped) {
      clamped = coordinate;
    }
    if (clamped < 0) {
      clamped = 0;
    }
    return clamped;
  }

  [[nodiscard]] float SampleTerrainHeightWordScaled(
    const moho::CHeightField& field,
    const int x,
    const int z
  ) noexcept
  {
    const int clampedX = ClampHeightSampleIndex(x, field.width);
    const int clampedZ = ClampHeightSampleIndex(z, field.height);
    return static_cast<float>(field.data[clampedX + clampedZ * field.width]) * kHeightWordScale;
  }

  [[nodiscard]] PlaneEquation BuildPlaneFromAnchor(
    const moho::math::Vector3f& anchor,
    const moho::math::Vector3f& edgePointA,
    const moho::math::Vector3f& edgePointB
  ) noexcept
  {
    const moho::math::Vector3f edgeA = moho::math::Vector3f::Sub(edgePointA, anchor);
    const moho::math::Vector3f edgeB = moho::math::Vector3f::Sub(edgePointB, anchor);

    moho::math::Vector3f normal = moho::math::Vector3f::Cross(edgeA, edgeB);
    (void)moho::math::Vector3f::Normalize(normal);

    return {normal, moho::math::Vector3f::Dot(normal, anchor)};
  }

  [[nodiscard]] float SignedPlaneDistance(
    const PlaneEquation& plane,
    const float x,
    const float y,
    const float z
  ) noexcept
  {
    return plane.mNormal.x * x + plane.mNormal.y * y + plane.mNormal.z * z - plane.mDistance;
  }

  /**
   * Copies one 12-float terrain-decal quad lane (`4 x Vec3`) into the
   * destination slot and returns the destination pointer.
   */
  [[nodiscard]] moho::CWldTerrainDecal::Quad* CopyTerrainDecalQuad(
    moho::CWldTerrainDecal::Quad& destination,
    const moho::CWldTerrainDecal::Quad& source
  ) noexcept
  {
    destination.mCorner0 = source.mCorner0;
    destination.mCorner1 = source.mCorner1;
    destination.mCorner2 = source.mCorner2;
    destination.mCorner3 = source.mCorner3;
    return &destination;
  }

  void ReleaseTrackedCountedObjectPtr(
    moho::CountedPtr<moho::CountedObject>& ptr
  ) noexcept
  {
    if (ptr.tex != nullptr) {
      (void)ptr.tex->ReleaseReference();
      ptr.tex = nullptr;
    }
  }

  void SetTrackedCountedObjectPtr(
    moho::CountedPtr<moho::CountedObject>& slot,
    moho::CountedObject* const object
  ) noexcept
  {
    if (slot.tex == object) {
      return;
    }

    ReleaseTrackedCountedObjectPtr(slot);
    slot.tex = object;
    if (slot.tex != nullptr) {
      slot.tex->AddReference();
    }
  }

  [[nodiscard]] moho::VMatrix4 RotationAxisX(
    const float angle
  ) noexcept
  {
    const float c = std::cos(angle);
    const float s = std::sin(angle);

    moho::VMatrix4 out = moho::VMatrix4::Identity();
    out.r[1].y = c;
    out.r[1].z = s;
    out.r[2].y = -s;
    out.r[2].z = c;
    return out;
  }

  /**
   * scfa::gal::Math::rotationAxisY is D3DXMatrixRotationY: _13 = -sin, _31 = +sin. X/Z below already follow
   * D3DXMatrixRotationX/Z; Y must match.
   */
  [[nodiscard]] moho::VMatrix4 RotationAxisY(
    const float angle
  ) noexcept
  {
    const float c = std::cos(angle);
    const float s = std::sin(angle);

    moho::VMatrix4 out = moho::VMatrix4::Identity();
    out.r[0].x = c;
    out.r[0].z = -s;
    out.r[2].x = s;
    out.r[2].z = c;
    return out;
  }

  [[nodiscard]] moho::VMatrix4 RotationAxisZ(
    const float angle
  ) noexcept
  {
    const float c = std::cos(angle);
    const float s = std::sin(angle);

    moho::VMatrix4 out = moho::VMatrix4::Identity();
    out.r[0].x = c;
    out.r[0].y = s;
    out.r[1].x = -s;
    out.r[1].y = c;
    return out;
  }

  void ProjectDecalBoundsXZ(
    const moho::math::Vector3f& position,
    const moho::math::Vector3f& scale,
    const moho::math::Vector3f& orientation,
    float& outMaxX,
    float& outMaxZ,
    float& outMinX,
    float& outMinZ
  ) noexcept
  {
    const float c = std::cos(orientation.y);
    const float s = std::sin(orientation.y);

    const float xAxisX = scale.x * c;
    const float xAxisZ = scale.x * s;
    const float zAxisX = -(scale.z * s);
    const float zAxisZ = scale.z * c;

    const float minXOffset = std::min({0.0f, xAxisX, zAxisX, xAxisX + zAxisX});
    const float minZOffset = std::min({0.0f, xAxisZ, zAxisZ, xAxisZ + zAxisZ});
    const float maxXOffset = std::max({0.0f, xAxisX, zAxisX, xAxisX + zAxisX});
    const float maxZOffset = std::max({0.0f, xAxisZ, zAxisZ, xAxisZ + zAxisZ});

    outMinX = position.x + minXOffset;
    outMinZ = position.z + minZOffset;
    outMaxX = position.x + maxXOffset;
    outMaxZ = position.z + maxZOffset;
  }

  /**
   * Multiplies each XYZ axis lane in a 4x4 texture matrix by the provided
   * axis-scale vector.
   */
  void ApplyAxisScaleToTextureMatrix(
    moho::VMatrix4& matrix,
    const moho::math::Vector3f& axisScale
  ) noexcept
  {
    matrix.r[0].x *= axisScale.x;
    matrix.r[0].y *= axisScale.y;
    matrix.r[0].z *= axisScale.z;
    matrix.r[1].x *= axisScale.x;
    matrix.r[1].y *= axisScale.y;
    matrix.r[1].z *= axisScale.z;
    matrix.r[2].x *= axisScale.x;
    matrix.r[2].y *= axisScale.y;
    matrix.r[2].z *= axisScale.z;
    matrix.r[3].x *= axisScale.x;
    matrix.r[3].y *= axisScale.y;
    matrix.r[3].z *= axisScale.z;
  }

  void ApplyInverseScaleToTextureMatrix(
    moho::VMatrix4& matrix,
    const moho::math::Vector3f& scale
  ) noexcept
  {
    moho::math::Vector3f inverseScale{};
    inverseScale.x = 1.0f / scale.x;
    inverseScale.y = 1.0f / scale.y;
    inverseScale.z = 1.0f / scale.z;
    ApplyAxisScaleToTextureMatrix(matrix, inverseScale);
  }
} // namespace

namespace moho
{
  extern float ren_DecalAlbedoLodCutoff;
  extern float ren_DecalNormalLodCutoff;
  extern float ren_DecalFlatTol;
  extern float ren_DecalFadeFraction;

  fa::string CWldTerrainDecal::sTypeDesc[10] = {
    "Undefined",
    "Albedo",
    "Normals",
    "Water Mask",
    "Water Albedo",
    "Water Normals",
    "Glow",
    "Alpha Normals",
    "Glow Mask",
    "AlbedoXP",
  };

  /**
   * Seeds the terrain-decal defaults, registers the decal into the spatial
   * database, and initializes the default scale/position/orientation lanes.
   */
  CWldTerrainDecal::CWldTerrainDecal(
    SpatialDB<CWldTerrainDecal>* const spatialDbOwner,
    IWldTerrainRes* const terrainRes
  )
    : WeakObject{}
    , mTerrainRes(terrainRes)
    , mEntry{}
    , mVecIndex(0)
    , mIndex(0)
    , mType(WldTerrainDecalType_Undefined)
    , mFidelity(1)
    , mNames{}
    , mScale{8.0f, 8.0f, 8.0f}
    , mPosition{}
    , mOrientation{}
    , mCutoffLOD(0.0f)
    , mNearCutoff(0.0f)
    , mRemoveTick(0)
    , mCurrentAlpha(1.0f)
    , mFadeDistance(5.0f)
    , mDecalHandle(0)
    , mArmy(-1)
    , mResourceRefs{}
    , mTexMatrix{}
    , mTangentMatrix{}
    , mBoundsMinX(0.0f)
    , mBoundsMinZ(0.0f)
    , mBoundsMaxX(0.0f)
    , mBoundsMaxZ(0.0f)
    , mFlatOptimizationEnabled(1)
    , mFlatnessCacheValid(0)
    , mCachedFlatResult(0)
    , mCachedFlatQuad{}
  {
    mEntry.Register(spatialDbOwner, this, 0x800);
  }

  /**
   * Releases the counted runtime reference lanes, clears spatial-db
   * registration, and drops every weak observer still aimed at this decal.
   */
  CWldTerrainDecal::~CWldTerrainDecal()
  {
    for (std::size_t index = 2; index > 0; --index) {
      ReleaseTrackedCountedObjectPtr(mResourceRefs[index - 1]);
    }

    // No source line writes that call.

    // It is what leaves `ScriptedDecal`/`SelectionDragger3D`'s decal lanes
    // empty rather than dangling when the manager destroys a decal.
  }

  /**
   * Stores one per-decal flat-optimization enable flag.
   */
  void CWldTerrainDecal::EnableFlatOptimization(
    const bool enabled
  )
  {
    mFlatOptimizationEnabled = static_cast<std::uint8_t>(enabled ? 1u : 0u);
  }

  /**
   * Writes decal persistence payload in binary order: index, type, name-slot count + per-slot `(byteLen, bytes)`, then
   * scale/position/orientation, cutoff lanes, and terminal runtime token.
   */
  void CWldTerrainDecal::DecalSave(
    scfa::BinaryWriter& writer
  )
  {
    writer.Write(mIndex);

    const std::int32_t decalType = std::to_underlying(mType);
    writer.Write(decalType);

    constexpr std::int32_t kNameSlotCount = 2;
    writer.Write(kNameSlotCount);

    for (std::int32_t slot = 0; slot < kNameSlotCount; ++slot) {
      const fa::string& name = mNames[slot];
      const std::int32_t nameByteLength = static_cast<std::int32_t>(name.size());
      writer.Write(nameByteLength);
      writer.Write(name.raw_data_unsafe(), static_cast<std::size_t>(nameByteLength));
    }

    writer.WriteFloats(mScale);
    writer.WriteFloats(mPosition);
    writer.WriteFloats(mOrientation);
    writer.Write(mCutoffLOD);
    writer.Write(mNearCutoff);
    writer.Write(mArmy);
  }

  /**
   * Reads decal persistence payload in binary order (inverse of DecalSave): index, type, a per-slot name count with
   * each name deserialized and applied via SetName, then scale/position/orientation vectors, cutoff lanes.
   */
  void CWldTerrainDecal::DecalLoad(
    scfa::BinaryReader& reader
  )
  {
    mFlatOptimizationEnabled = 1;
    mFlatnessCacheValid = 0;
    mCachedFlatResult = 0;

    std::int32_t indexValue = 0;
    reader.Read(&indexValue, sizeof(indexValue));
    mIndex = indexValue;

    std::int32_t typeValue = 0;
    reader.Read(&typeValue, sizeof(typeValue));
    mType = static_cast<EWldTerrainDecalType>(typeValue);

    mFidelity = 1;

    std::int32_t nameCount = 0;
    reader.Read(&nameCount, sizeof(nameCount));

    for (std::int32_t slot = 0; slot < nameCount; ++slot) {
      std::int32_t nameLength = 0;
      reader.Read(&nameLength, sizeof(nameLength));

      nameLength = std::max(nameLength, 0);
      MAP_RequireBytes(reader, static_cast<std::uint64_t>(nameLength));
      std::vector<char> nameBytes(static_cast<std::size_t>(nameLength));
      if (nameLength > 0) {
        reader.Read(nameBytes.data(), static_cast<std::size_t>(nameLength));
      }

      fa::string name;
      name.assign(nameBytes.data(), static_cast<std::size_t>(nameLength));

      if (slot < static_cast<std::int32_t>(std::size(mNames))) {
        SetName(name, slot);
      }
    }

    mScale = reader.ReadFloats<moho::math::Vector3f>();

    mPosition = reader.ReadFloats<moho::math::Vector3f>();

    mOrientation = reader.ReadFloats<moho::math::Vector3f>();

    reader.ReadExact(mCutoffLOD);

    reader.ReadExact(mNearCutoff);

    std::int32_t armyIndex = 0;
    reader.Read(&armyIndex, sizeof(armyIndex));
    mArmy = armyIndex;

    Update();
  }

  /**
   * Resolves one decal type enum from static descriptor text and warns when
   * caller input does not match any known descriptor lane.
   */
  EWldTerrainDecalType CWldTerrainDecal::LookupDecalType(
    const fa::string& typeDescription
  )
  {
    fa::string* const begin = &sTypeDesc[0];
    fa::string* const end = begin + 10;
    fa::string* const found = SearchStringArrayFor(begin, end, &typeDescription);
    if (found != end) {
      return static_cast<EWldTerrainDecalType>(found - begin);
    }

    scfa::Warnf("unrecognized decal type: %s", typeDescription.c_str());
    return WldTerrainDecalType_Undefined;
  }

  /**
   * Writes one name lane and refreshes the matching counted texture reference.
   */
  void CWldTerrainDecal::SetName(
    const fa::string& name,
    const int slot
  )
  {
    mNames[slot] = name;

    if (!mNames[slot].empty()) {
      CAnimTexture* const texture = CAnimTexture::FindOrCreate(mNames[slot].c_str());
      SetTrackedCountedObjectPtr(mResourceRefs[slot], texture);
      if (texture != nullptr) {
        (void)texture->ReleaseReference();
      }
      return;
    }

    ReleaseTrackedCountedObjectPtr(mResourceRefs[slot]);
  }

  /**
   * Stores scale lanes and tail-calls `Update` via the vtable slot.
   */
  void CWldTerrainDecal::SetScale(
    const moho::math::Vector3f& scale
  )
  {
    mScale = scale;
    Update();
  }

  /**
   * Stores world-position lanes and tail-calls `Update` via the vtable slot.
   */
  void CWldTerrainDecal::SetPosition(
    const moho::math::Vector3f& position
  )
  {
    mPosition = position;
    Update();
  }

  /**
   * Stores orientation lanes and tail-calls `Update` via the vtable slot.
   */
  void CWldTerrainDecal::SetOrientation(
    const moho::math::Vector3f& orientation
  )
  {
    mOrientation = orientation;
    Update();
  }

  /**
   * Stores all transform lanes (scale/position/orientation) and tail-calls `Update`.
   */
  void CWldTerrainDecal::SetParameters(
    const moho::math::Vector3f& orientation,
    const moho::math::Vector3f& position,
    const moho::math::Vector3f& scale
  )
  {
    mScale = scale;
    mPosition = position;
    mOrientation = orientation;
    Update();
  }

  /**
   * Samples one animated decal texture for `slot` using binary-equivalent frame
   * phase math and returns one retained texture-sheet handle.
   */
  std::shared_ptr<ID3DTextureSheet> CWldTerrainDecal::GetTexture(
    const int slot,
    const float phaseOffset,
    const int frameSeed
  ) const
  {
    CountedObject* const resource = mResourceRefs[slot].tex;
    if (resource == nullptr) {
      return {};
    }

    CAnimTexture::FrameRef frame{};
    const float framePhase = (static_cast<float>(frameSeed) + phaseOffset) * mFadeDistance * 0.1f;
    static_cast<const CAnimTexture*>(resource)->GetFrameAt(frame, framePhase);
    // GetFrameAt's copy is the one reference the result owns.
    return frame;
  }

  /**
   * Projects one local corner into XZ world space using current yaw/scale.
   */
  moho::math::Vector2f CWldTerrainDecal::ComputeCorner(
    const moho::math::Vector2f& corner
  ) const
  {
    const float angle = mOrientation.y;
    const float cosAngle = static_cast<float>(std::cos(angle));
    const float sinAngle = static_cast<float>(std::sin(angle));

    moho::math::Vector2f out{};
    out.x = (mPosition.x + (corner.y * (-mScale.z * sinAngle))) + (corner.x * (mScale.x * cosAngle));
    out.y = (mPosition.z + (corner.y * (mScale.z * cosAngle))) + (corner.x * (mScale.x * sinAngle));
    return out;
  }

  /**
   * Reuses or rebuilds one cached terrain-sampled corner quad and tests all
   * covered heightfield samples against the fitted plane tolerance.
   */
  bool CWldTerrainDecal::ComputeFlatness(
    Quad& quad
  )
  {
    if (mFlatOptimizationEnabled == 0) {
      return false;
    }

    (void)CopyTerrainDecalQuad(quad, mCachedFlatQuad);

    if (mFlatnessCacheValid == 0 && mTerrainRes != nullptr) {
      const CHeightField& field = GetTerrainHeightField(*mTerrainRes);
      const float flatToleranceSquared = ren_DecalFlatTol * ren_DecalFlatTol;

      const int minX = static_cast<int>(std::floor(mBoundsMinX));
      const int minZ = static_cast<int>(std::floor(mBoundsMinZ));
      const int maxX = static_cast<int>(std::ceil(mBoundsMaxX));
      const int maxZ = static_cast<int>(std::ceil(mBoundsMaxZ));

      mCachedFlatQuad.mCorner0 = {
        static_cast<float>(minX), SampleTerrainHeightWordScaled(field, minX, maxZ), static_cast<float>(maxZ)
      };
      mCachedFlatQuad.mCorner1 = {
        static_cast<float>(minX), SampleTerrainHeightWordScaled(field, minX, minZ), static_cast<float>(minZ)
      };
      mCachedFlatQuad.mCorner2 = {
        static_cast<float>(maxX), SampleTerrainHeightWordScaled(field, maxX, maxZ), static_cast<float>(maxZ)
      };
      mCachedFlatQuad.mCorner3 = {
        static_cast<float>(maxX), SampleTerrainHeightWordScaled(field, maxX, minZ), static_cast<float>(minZ)
      };

      const PlaneEquation plane =
        BuildPlaneFromAnchor(mCachedFlatQuad.mCorner0, mCachedFlatQuad.mCorner2, mCachedFlatQuad.mCorner1);

      const auto isInsideTolerance = [&](const float x, const float y, const float z) noexcept -> bool {
        const float signedDistance = SignedPlaneDistance(plane, x, y, z);
        return flatToleranceSquared > (signedDistance * signedDistance);
      };

      bool isFlat =
        isInsideTolerance(mCachedFlatQuad.mCorner3.x, mCachedFlatQuad.mCorner3.y, mCachedFlatQuad.mCorner3.z);

      for (int sampleX = minX; isFlat && sampleX <= maxX; ++sampleX) {
        for (int sampleZ = minZ; isFlat && sampleZ <= maxZ; ++sampleZ) {
          const float sampleHeight = SampleTerrainHeightWordScaled(field, sampleX, sampleZ);
          isFlat = isInsideTolerance(static_cast<float>(sampleX), sampleHeight, static_cast<float>(sampleZ));
        }
      }

      mCachedFlatResult = static_cast<std::uint8_t>(isFlat ? 1u : 0u);

      mCachedFlatQuad.mCorner0.y += ren_DecalFlatTol;
      mCachedFlatQuad.mCorner1.y += ren_DecalFlatTol;
      mCachedFlatQuad.mCorner2.y += ren_DecalFlatTol;
      mCachedFlatQuad.mCorner3.y += ren_DecalFlatTol;

      (void)CopyTerrainDecalQuad(quad, mCachedFlatQuad);
      mFlatnessCacheValid = 1;
    }

    return mCachedFlatResult != 0;
  }

  /**
   * Returns one distance-scaled cutoff metric using decal extents and type lane.
   */
  float CWldTerrainDecal::ComputeCutoffLOD(
    const float distance
  ) const
  {
    const float extentX = mBoundsMaxX - mBoundsMinX;
    const float extentY = mBoundsMaxZ - mBoundsMinZ;
    const float diagonal = static_cast<float>(std::sqrt((extentX * extentX) + (extentY * extentY)));

    if (distance > 0.0f) {
      return diagonal * distance;
    }

    if (
      mType == WldTerrainDecalType_Albedo || mType == WldTerrainDecalType_WaterAlbedo ||
      mType == WldTerrainDecalType_GlowMask
    ) {
      return diagonal * ren_DecalAlbedoLodCutoff;
    }

    return diagonal * ren_DecalNormalLodCutoff;
  }

  /**
   * Computes one normalized alpha in `[0,1]` from either near-cutoff or
   * far-cutoff fade lanes.
   */
  float CWldTerrainDecal::GetLODAlpha(
    const float distance
  ) const
  {
    if (mNearCutoff > 0.0f) {
      const float fadeBegin = mNearCutoff * ren_DecalFadeFraction;
      const float clampedDistance = std::clamp(distance, fadeBegin, mNearCutoff);
      return (clampedDistance - fadeBegin) / (mNearCutoff - fadeBegin);
    }

    const float fadeBegin = mCutoffLOD * ren_DecalFadeFraction;
    const float clampedDistance = std::clamp(distance, fadeBegin, mCutoffLOD);
    return 1.0f - ((clampedDistance - fadeBegin) / (mCutoffLOD - fadeBegin));
  }

  /**
   * Stores one explicit cutoff-lod scalar and updates spatial-db dissolve sort key.
   */
  void CWldTerrainDecal::SetCutoffLOD(
    const float cutoffLod
  )
  {
    mCutoffLOD = cutoffLod;
    mEntry.UpdateDissolveCutoff(cutoffLod);
  }

  /**
   * Recomputes texture/tangent transforms, refreshes projected world bounds, and
   * updates spatial-db dissolve/bounds lanes for this decal frame.
   */
  void CWldTerrainDecal::Update()
  {
    ProjectDecalBoundsXZ(mPosition, mScale, mOrientation, mBoundsMaxX, mBoundsMaxZ, mBoundsMinX, mBoundsMinZ);

    mTexMatrix = VMatrix4::Identity();
    mTexMatrix.r[3].x = -mPosition.x;
    mTexMatrix.r[3].y = -mPosition.y;
    mTexMatrix.r[3].z = -mPosition.z;

    mTexMatrix = VMatrix4::Multiply(mTexMatrix, RotationAxisY(mOrientation.y));
    mTexMatrix = VMatrix4::Multiply(mTexMatrix, RotationAxisX(mOrientation.x));
    mTexMatrix = VMatrix4::Multiply(mTexMatrix, RotationAxisZ(mOrientation.z));

    ApplyInverseScaleToTextureMatrix(mTexMatrix, mScale);

    mTangentMatrix = RotationAxisY(mOrientation.y);

    moho::math::AxisAlignedBox3f bounds{};
    bounds.Min.x = mBoundsMinX;
    bounds.Max.x = mBoundsMaxX;
    bounds.Min.y = 0.0f;
    bounds.Max.y = 128.0f;
    bounds.Min.z = mBoundsMinZ;
    bounds.Max.z = mBoundsMaxZ;

    mEntry.UpdateDissolveCutoff(mCutoffLOD);
    mEntry.UpdateBounds(bounds);

    mFlatnessCacheValid = 0;
    mCachedFlatResult = 0;
  }
} // namespace moho
