// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CWldMap.h"
#include "legacy/math/X87Math.h"
#include <cstdio>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "scfa/core/containers/BitArray2D.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/BinaryWriter.h"
#include "scfa/core/streams/Stream.h"
#include "lua/LuaObject.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/containers/Map.h"
#include "legacy/containers/Vector.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/math/Vector4f.h"
#include "moho/math/MathReflection.h"
#include "moho/math/QuaternionMath.h"
#include "moho/console/CVarAccess.h"
#include "moho/sim/CBackgroundTaskControl.h"
#include "moho/sim/MapFileLimits.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/WldSessionInfo.h"

namespace
{
  constexpr float kQuaternionNormalizeEpsilon = 0.000001f;

  constexpr std::uint32_t kWorldMapFileMagic = 0x1A70614DU; // 'Map' + 0x1A
  constexpr std::uint32_t kWorldMapFileVersion = 2U;

  /**
   * The two header lanes are staged adjacently on the stack and flushed by a
   * single 8-byte `BinaryWriter::Write`, so they are modelled as one record
   * rather than two separate scalar writes.
   */
  struct SWorldMapFileHeader
  {
    std::uint32_t mMagic;
    std::uint32_t mVersion;
  };

  struct TerrainNormalEncodeBlock
  {
    std::uint8_t mNormalX[16]{};
    std::uint8_t mNormalZ[16]{};
  };

  /**
   * Destroys one owned preview chunk pointer and frees its allocation when
   * the pointer is non-null.
   */
  void DestroyPreviewChunk(
    moho::RWldMapPreviewChunk* const chunk
  ) noexcept
  {
    if (chunk == nullptr) {
      return;
    }

    chunk->~RWldMapPreviewChunk();
    operator delete(chunk);
  }

  /**
   * Replaces one preview-chunk owner slot and destroys/frees the previous
   * chunk when it exists.
   */
  void ReplaceOwnedPreviewChunk(
    moho::RWldMapPreviewChunk** const slot,
    moho::RWldMapPreviewChunk* const replacement
  ) noexcept
  {
    moho::RWldMapPreviewChunk* const previous = *slot;
    *slot = replacement;
    if (previous != nullptr) {
      previous->~RWldMapPreviewChunk();
      operator delete(previous);
    }
  }

  void DestroyWldProps(
    moho::CWldProps* const props
  ) noexcept
  {
    delete props;
  }

  /**
   * The record `CWldProps::Load` grows its vector with: an empty blueprint
   * path, an identity orientation and a zero position.
   */
  [[nodiscard]] moho::CWldPropEntry MakeDefaultWldPropEntry()
  {
    moho::CWldPropEntry defaultEntry{};
    defaultEntry.mBlueprintPath.tidy(false, 0U);
    defaultEntry.mTransform.orient_ = moho::math::Quaternionf{1.0f, 0.0f, 0.0f, 0.0f};
    defaultEntry.mTransform.pos_ = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    return defaultEntry;
  }

  /**
   * Packs one blueprint path plus seven transform lanes into a prop-entry
   * storage record.
   */
  moho::CWldPropEntry* PackWldPropEntry(
    moho::CWldPropEntry& outEntry,
    const moho::VTransform& transform,
    const fa::string& path
  )
  {
    outEntry.mBlueprintPath.assign_owned(path.c_str());
    outEntry.mTransform = transform;
    return &outEntry;
  }

  void TickLoadingProgress(
    moho::CBackgroundTaskControl& loadControl
  )
  {
    if (loadControl.mHandle != nullptr) {
      loadControl.mHandle->UpdateLoadingProgress();
    }
  }
} // namespace

namespace moho
{
  /**
   * Allocates one `CWldProps` object and initializes entry-storage pointer lanes
   * to null.
   */
  CWldProps* WLD_CreateProps()
  {
    return new CWldProps();
  }

  /**
   * Heap-allocates one value-initialized `CWldMap` (zero-init of the three owned pointer lanes), runs `MapLoad` in
   * preview-only mode, and returns the auto_ptr.
   */
  fa::auto_ptr<CWldMap> WLD_LoadMapPreview(
    scfa::StrArg mapPath
  )
  {
    fa::auto_ptr<CWldMap> map(new CWldMap());

    CBackgroundTaskControl loadControl{};
    (void)map->MapLoad(mapPath, nullptr, true, loadControl);

    if (map->mMapPreviewChunk == nullptr) {
      map.reset();
    }

    return map;
  }

  /**
   * Allocates and constructs one `CWldTerrainRes`, returned as the interface. Used by world-map load/new
   * flows.
   */
  IWldTerrainRes* WLD_CreateTerrainRes()
  {
    return sTerrainResFactory != nullptr ? sTerrainResFactory() : WLD_CreateHeadlessTerrainRes();
  }

  TerrainResFactoryHook sTerrainResFactory = nullptr;

  /**
   * Reads world-prop entries from stream, converts matrix orientation to a normalized quaternion lane, and stores
   * packed 7-float transform data for each entry.
   */
  bool CWldProps::Load(
    scfa::BinaryReader& reader,
    CBackgroundTaskControl& loadControl
  )
  {
    (void)loadControl;
    const scfa::RefusalEndsGame refusals; // Added in our engine implementation (issue #1415): as for the terrain

    std::uint32_t entryCount = 0;
    reader.ReadExact(entryCount);

    // A prop is its path, up to the NUL, and 15 floats.
    MAP_RequireBytes(reader, entryCount, 1u + 15u * sizeof(float));
    mEntries.resize(entryCount, MakeDefaultWldPropEntry());

    for (std::uint32_t index = 0; index < entryCount; ++index) {
      fa::string blueprintPath;
      blueprintPath.tidy(false, 0U);
      reader.ReadString(&blueprintPath);

      VTransform transform{};
      reader.ReadExact(transform.pos_.x);
      reader.ReadExact(transform.pos_.y);
      reader.ReadExact(transform.pos_.z);

      moho::math::Vector3f matrixRows[3]{};
      for (moho::math::Vector3f& row : matrixRows) {
        reader.ReadExact(row.x);
        reader.ReadExact(row.y);
        reader.ReadExact(row.z);
      }

      float ignoredLane0 = 0.0f;
      float ignoredLane1 = 0.0f;
      float ignoredLane2 = 0.0f;
      reader.ReadExact(ignoredLane0);
      reader.ReadExact(ignoredLane1);
      reader.ReadExact(ignoredLane2);

      MatrixToQuat(matrixRows, &transform.orient_);
      moho::math::Quaternionf& orientation = transform.orient_;
      // This map-loader normalization sums z/y/x/w, unlike the shared
      // NormalizeQuatInPlace path. Keep the original rounding order.
      const float magnitude = std::sqrt(
        ((orientation.z * orientation.z + orientation.y * orientation.y) + orientation.x * orientation.x) +
        orientation.w * orientation.w
      );
      if (magnitude > kQuaternionNormalizeEpsilon) {
        const float inverseMagnitude = 1.0f / magnitude;
        orientation.w *= inverseMagnitude;
        orientation.x *= inverseMagnitude;
        orientation.y *= inverseMagnitude;
        orientation.z *= inverseMagnitude;
      } else {
        orientation = moho::math::Quaternionf{0.0f, 0.0f, 0.0f, 0.0f};
      }

      PackWldPropEntry(mEntries[index], transform, blueprintPath);
    }

    return true;
  }

  /**
   * Saves all prop entries as blueprint path + position + rotation matrix
   * lanes in the world-map binary format.
   */
  bool CWldProps::Save(
    scfa::BinaryWriter& writer
  ) const
  {
    const auto propCount = static_cast<std::int32_t>(mEntries.size());
    writer.Write(propCount);

    for (std::int32_t index = 0; index < propCount; ++index) {
      const CWldPropEntry& entry = mEntries[static_cast<std::size_t>(index)];
      writer.Write(entry.mBlueprintPath.c_str(), entry.mBlueprintPath.size() + 1u);

      writer.Write(entry.mTransform.pos_.x);
      writer.Write(entry.mTransform.pos_.y);
      writer.Write(entry.mTransform.pos_.z);

      const VAxes3 matrix(entry.mTransform.orient_);
      writer.Write(matrix.vX.x);
      writer.Write(matrix.vX.y);
      writer.Write(matrix.vX.z);
      writer.Write(matrix.vY.x);
      writer.Write(matrix.vY.y);
      writer.Write(matrix.vY.z);
      writer.Write(matrix.vZ.x);
      writer.Write(matrix.vZ.y);
      writer.Write(matrix.vZ.z);

      constexpr float kScaleIdentity = 1.0f;
      writer.Write(kScaleIdentity);
      writer.Write(kScaleIdentity);
      writer.Write(kScaleIdentity);
    }

    return true;
  }

  /**
   * Initializes preview texture ownership, preview size metadata, and preview name to
   * an empty state.
   */
  RWldMapPreviewChunk::RWldMapPreviewChunk()
    : mPreviewTexture()
    , mPreviewSize(0.0f, 0.0f)
    , mPreviewName()
  {
    mPreviewName.tidy(false, 0U);
  }

  /**
   * Captures the provided texture-sheet handle, preview size, and preview
   * display name into this chunk.
   */
  RWldMapPreviewChunk::RWldMapPreviewChunk(
    std::shared_ptr<ID3DTextureSheet> textureSheet,
    const moho::math::Vector2f& previewSize,
    const char* const previewName
  )
    : mPreviewTexture(textureSheet)
    , mPreviewSize(previewSize)
    , mPreviewName()
  {
    mPreviewName.tidy(false, 0U);
    mPreviewName.assign_owned(previewName);
  }

  /**
   * Releases owned preview-name storage and drops preview texture ownership.
   */
  RWldMapPreviewChunk::~RWldMapPreviewChunk()
  {
    mPreviewName.tidy(true, 0U);
  }

  /**
   * Returns one retained shared texture-sheet handle for this preview chunk.
   */
  std::shared_ptr<ID3DTextureSheet> RWldMapPreviewChunk::GetTextureSheet()
  {
    return mPreviewTexture;
  }

  /**
   * Loads optional preview metadata header (version/size/name), then loads the
   * remaining preview texture payload and resolves runtime texture ownership.
   */
  bool RWldMapPreviewChunk::Load(
    scfa::BinaryReader& reader,
    CBackgroundTaskControl& loadControl
  )
  {
    constexpr std::uint32_t kPreviewHeaderMagic = 0xBEEFFEEDU;

    scfa::Stream* const stream = reader.stream();
    std::uint32_t previewChunkVersion = 0U;

    std::uint32_t maybeMagic = 0U;
    reader.ReadExact(maybeMagic);

    if (maybeMagic == kPreviewHeaderMagic) {
      reader.ReadExact(previewChunkVersion);

      if (previewChunkVersion >= 1U) {
        reader.ReadExact(mPreviewSize.x);
        reader.ReadExact(mPreviewSize.y);

        std::u16string previewNameWide;
        while (true) {
          std::uint16_t wideChar = 0U;
          reader.ReadExact(wideChar);
          if (wideChar == 0U) {
            break;
          }
          previewNameWide.push_back(static_cast<char16_t>(wideChar));
        }

        const fa::string previewNameUtf8 = scfa::STR_UnitsToUtf8(previewNameWide.c_str());
        mPreviewName.assign_owned(previewNameUtf8.c_str());

        std::uint32_t metadataEntryCount = 0U;
        reader.ReadExact(metadataEntryCount);
        for (std::uint32_t i = 0; i < metadataEntryCount; ++i) {
          std::uint32_t metadataTag = 0U;
          std::uint32_t metadataValue = 0U;
          reader.ReadExact(metadataTag);
          reader.ReadExact(metadataValue);
        }
      }
    } else {
      stream->VirtSeek(scfa::Stream::ModeReceive, scfa::Stream::OriginCurr, -4);
    }

    TickLoadingProgress(loadControl);

    const std::uint64_t payloadStart = stream->VirtTell(scfa::Stream::ModeReceive);
    const std::uint64_t payloadEnd = stream->VirtSeek(scfa::Stream::ModeReceive, scfa::Stream::OriginEnd, 0);
    stream->VirtSeek(scfa::Stream::ModeReceive, scfa::Stream::OriginBegin, static_cast<std::int64_t>(payloadStart));

    const std::size_t remainingBytes =
      payloadEnd >= payloadStart ? static_cast<std::size_t>(payloadEnd - payloadStart) : 0U;

    std::size_t payloadSize = remainingBytes;
    if (previewChunkVersion >= 2U) {
      std::uint32_t explicitPayloadSize = 0U;
      reader.ReadExact(explicitPayloadSize);
      payloadSize = static_cast<std::size_t>(explicitPayloadSize);
      if (payloadSize > remainingBytes) {
        return false;
      }
    }

    // Added in our engine implementation (dedicated-server plan WPL.4): the
    // preview texture is the client's (sPreviewTextureLoad, CWldMap.h): the device
    // resources' texture sheet `_mappreview.dds` from the payload, or the fallback
    // texture when there is none. Without a client the preview has no texture and
    // still loads.
    if (payloadSize != 0U) {
      std::vector<char> payloadBytes(payloadSize);
      reader.Read(payloadBytes.data(), payloadBytes.size());

      TickLoadingProgress(loadControl);

      if (sPreviewTextureLoad == nullptr) {
        return true;
      }
      mPreviewTexture = sPreviewTextureLoad(payloadBytes.data(), payloadBytes.size());
    } else {
      if (sPreviewTextureLoad == nullptr) {
        return true;
      }
      mPreviewTexture = sPreviewTextureLoad(nullptr, 0U);
    }

    return mPreviewTexture.get() != nullptr;
  }

  PreviewTextureLoadHook sPreviewTextureLoad = nullptr;

  /**
   * see the header - resolves the active map's heightfield
   * through the terrain runtime view's `mMap` lane.
   */
  CHeightField* IWldTerrainRes::GetHeightField() const
  {
    return mMap->mHeightField.get();
  }

  /**
   * see the header - reads the active map's water-enabled flag
   * through the terrain runtime view's `mMap` lane.
   */
  bool IWldTerrainRes::IsWaterEnabled() const
  {
    return mMap->mWaterEnabled != 0;
  }

  /**
   * see the header - reads the active map's water elevation
   * through the terrain runtime view's `mMap` lane.
   */
  float IWldTerrainRes::GetWaterElevation() const
  {
    return mMap->mWaterElevation;
  }

  /**
   * Returns one clamped terrain height sample converted into world-space
   * height units (`heightWord * 1/128`).
   */
  float IWldTerrainRes::GetHeightAt(
    const std::int32_t x,
    const std::int32_t z
  ) const
  {
    const CHeightField* const field = mMap->mHeightField.get();
    return static_cast<float>(field->GetHeightAt(x, z)) * 0.0078125f;
  }

  /**
   * Initializes one terrain-resource interface base and clears playable-rect
   * source ownership to null.
   */
  IWldTerrainRes::IWldTerrainRes()
    : mMap(nullptr)
  {}

  /**
   * Releases the owned `mMap` before the base object is torn down.
   */
  IWldTerrainRes::~IWldTerrainRes()
  {
    delete mMap;
  }

  void IWldTerrainRes::NotifyMapChanges(
    const scfa::Rect2i* const rects,
    const std::size_t count
  )
  {
    for (std::size_t i = 0; i < count; ++i) {
      NotifyMapChange(rects[i]);
    }
  }

  /**
   * Captures one environment lookup key plus one terrain texture resource
   * handle in one terrain environment entry object.
   */
  TerrainEnvironmentLookupEntry::TerrainEnvironmentLookupEntry(
    const fa::string& environmentName,
    std::shared_ptr<RD3DTextureResource> texture
  )
  {
    mEnvironmentName.assign(environmentName, 0u, 0xFFFFFFFFu);
    mTexture = texture;
  }

  /**
   * Releases preview chunk, terrain resource, and world props in-place and
   * nulls each owning pointer.
   */
  void CWldMap::Reset()
  {
    RWldMapPreviewChunk* const previewChunk = mMapPreviewChunk;
    mMapPreviewChunk = nullptr;
    DestroyPreviewChunk(previewChunk);

    IWldTerrainRes* const terrainRes = mTerrainRes;
    mTerrainRes = nullptr;
    delete terrainRes;

    CWldProps* const props = mProps;
    mProps = nullptr;
    DestroyWldProps(props);
  }

  /**
   * Performs standard map reset.
   */
  CWldMap::~CWldMap()
  {
    Reset();

    DestroyWldProps(mProps);
    delete mTerrainRes;
    DestroyPreviewChunk(mMapPreviewChunk);
  }

  /**
   * Drops every currently owned map resource, then builds an empty chart of the requested size: a fresh terrain
   * resource reset to `width x height` and a fresh, empty prop set.
   */
  bool CWldMap::MapNew(
    const std::int32_t width,
    const std::int32_t height,
    LuaPlus::LuaState* const state
  )
  {
    Reset();

    // Swap in the new terrain resource, destroy the old.
    IWldTerrainRes* const newTerrainRes = WLD_CreateTerrainRes();
    IWldTerrainRes* const previousTerrainRes = mTerrainRes;
    mTerrainRes = newTerrainRes;
    delete previousTerrainRes;

    const SChartSize chartSize{width, height};
    (void)mTerrainRes->Reset(chartSize, state);

    // Same swap-then-destroy shape for the prop set.
    CWldProps* const newProps = WLD_CreateProps();
    CWldProps* const previousProps = mProps;
    mProps = newProps;
    DestroyWldProps(previousProps);

    return true;
  }

  /**
   * Resets current world-map resources, opens map stream data, and loads
   * preview/terrain/props stages with background progress updates.
   */
  bool CWldMap::MapLoad(
    const scfa::StrArg mapName,
    LuaPlus::LuaState* const state,
    const bool previewOnly,
    CBackgroundTaskControl& loadControl
  )
  {
    // Added in our engine implementation: a file cut short, or whose sizes are wrong, is a map that doesn't load.
    try {
      return LoadFile(mapName, state, previewOnly, loadControl);
    } catch (const scfa::BinaryReader::PrematureEOF&) {
      scfa::Warnf("The map %s is damaged: it ends early or says a wrong size.", mapName != nullptr ? mapName : "");
      return false;
    }
  }

  bool CWldMap::LoadFile(
    const scfa::StrArg mapName,
    LuaPlus::LuaState* const state,
    const bool previewOnly,
    CBackgroundTaskControl& loadControl
  )
  {
    // Added in our engine implementation (issue #1415): the load of a game asks for no more than the file holds, so a
    // refusal is no fault of the map. A preview may be left out.
    std::optional<scfa::RefusalEndsGame> refusals;
    if (!previewOnly) {
      refusals.emplace();
    }
    Reset();

    fa::string resolvedPath;
    resolvedPath.tidy(false, 0U);
    const char* openPath = mapName != nullptr ? mapName : "";

    FWaitHandleSet* const waitHandleSet = FILE_GetWaitHandleSet();
    if (waitHandleSet != nullptr && waitHandleSet->mHandle != nullptr) {
      (void)waitHandleSet->mHandle->FindFile(&resolvedPath, openPath, nullptr);
      openPath = resolvedPath.c_str();
    }

    fa::auto_ptr<scfa::Stream> stream = DISK_OpenFileRead(openPath);
    if (!stream.get()) {
      return false;
    }

    scfa::BinaryReader reader(stream.get());
    TickLoadingProgress(loadControl);

    std::uint32_t fileMagic = 0;
    std::uint32_t fileVersion = 0;
    reader.ReadExact(fileMagic);
    reader.ReadExact(fileVersion);
    if (fileMagic != kWorldMapFileMagic || fileVersion != kWorldMapFileVersion) {
      return false;
    }

    ReplaceOwnedPreviewChunk(&mMapPreviewChunk, new RWldMapPreviewChunk());
    if (!mMapPreviewChunk->Load(reader, loadControl)) {
      return false;
    }

    if (previewOnly) {
      return true;
    }

    TickLoadingProgress(loadControl);
    IWldTerrainRes* const newTerrainRes = WLD_CreateTerrainRes();
    IWldTerrainRes* const previousTerrainRes = mTerrainRes;
    mTerrainRes = newTerrainRes;
    delete previousTerrainRes;
    if (mTerrainRes == nullptr || !mTerrainRes->Load(reader, state, loadControl)) {
      return false;
    }

    TickLoadingProgress(loadControl);
    CWldProps* const newProps = WLD_CreateProps();
    CWldProps* const previousProps = mProps;
    mProps = newProps;
    DestroyWldProps(previousProps);
    if (mProps == nullptr || !mProps->Load(reader, loadControl)) {
      return false;
    }

    return true;
  }

} // namespace moho
