// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiRuntimeTypes.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <typeinfo>

#include "scfa/core/containers/Rect2.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/mesh/MeshThumbnailRenderer.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/ID3DTextureSheet.h"
#include "moho/render/textures/CD3DDynamicTextureSheet.h"
#include "moho/resource/RResId.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/math/Quaternion.h"
#include "moho/math/Vector3.h"
#include "moho/ui/UiPlacement.h"

namespace moho
{
  namespace
  {
    /**
     * Format the thumbnail sheet is created with: gal format 2 is
     * D3DFMT_A8R8G8B8.
     */
    constexpr int kThumbnailSheetFormat = 2;
  } // namespace

  scfa::RType* CMauiMesh::sType = nullptr;

  /**
   * Returns the cached reflection descriptor for `CMauiMesh`, looked up by RTTI
   * on first use.
   */
  scfa::RType* CMauiMesh::GetClass() const
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(CMauiMesh));
    }
    return sType;
  }

  /**
   * Packs `{this, GetClass()}` into a reflection reference handle.
   */
  scfa::RRef CMauiMesh::GetDerivedObjectRef()
  {
    return scfa::MakeSelfRef(this);
  }

  /**
   * Constructs a "Mesh" control with no sheet, no mesh, the identity
   * orientation and color 0xFFFFFFFF, and asks for per-frame updates.
   */
  CMauiMesh::CMauiMesh(
    LuaPlus::LuaObject* const luaObject,
    CMauiControl* const parent
  )
    : CMauiControl(luaObject, parent, "Mesh")
    , mThumbnailSheet()
    , mThumbnailDirty(false)
    , mMeshBlueprint(nullptr)
    , mOrientation(moho::math::Quaternionf::Identity())
    , mThumbnailColor(0xFFFFFFFFu)
  {
    SetNeedsFrameUpdate(true);
  }

  /**
   * Releases the thumbnail sheet (the member's own destructor) and continues
   * into `~CMauiControl`.
   */
  CMauiMesh::~CMauiMesh() = default;

  /**
   * Resolves the mesh blueprint by name from the active session's rules and
   * marks the thumbnail dirty.
   */
  void CMauiMesh::SetMesh(
    const char* const meshBlueprintName
  )
  {
    CWldSession* const worldSession = WLD_GetActiveSession();
    if (worldSession == nullptr) {
      return;
    }

    RResId meshId{};
    scfa::STR_InitFilename(&meshId.name, meshBlueprintName != nullptr ? meshBlueprintName : "");
    mMeshBlueprint = worldSession->mRules->GetMeshBlueprint(meshId);
    mThumbnailDirty = true;
  }

  /**
   * Locks the thumbnail sheet, zeroes `GetTextureSizeInBytes()` bytes of it
   * and unlocks it, so a new thumbnail starts from a transparent sheet.
   */
  void CMauiMesh::ClearThumbnailSheet()
  {
    if (!mThumbnailSheet) {
      return;
    }

    std::uint32_t pitch = 0;
    void* bits = nullptr;
    if (mThumbnailSheet->Lock(&pitch, &bits)) {
      std::memset(bits, 0, static_cast<std::size_t>(mThumbnailSheet->GetTextureSizeInBytes()));
      (void)mThumbnailSheet->Unlock();
    }
  }

  /**
   * Keeps the thumbnail sheet the size of the control: creates it on the first frame, and releases and recreates it
   * (marking the thumbnail dirty) when the control's width or height no longer match the sheet's dimensions.
   */
  void CMauiMesh::Frame(
    const float deltaSeconds
  )
  {
    (void)deltaSeconds;

    // Changed in our engine implementation (UiPlacement.h): the size in the window's pixels, so that it is sharp there.
    const float scale = UI_PlacementInUnits(this).mScale * UI_WindowPixelsPerUnit();
    const int width = static_cast<int>(Layout(kLayoutWidth) * scale);
    const int height = static_cast<int>(Layout(kLayoutHeight) * scale);
    const auto newThumbnailSheet = [width, height] {
      ID3DDeviceResources::DynamicTextureSheetHandle sheet;
      (void)D3D_GetDevice()->GetResources()->NewDynamicTextureSheet(sheet, width, height, kThumbnailSheetFormat);
      return sheet;
    };

    if (mThumbnailSheet) {
      moho::math::Vector3f dimensions{};
      (void)mThumbnailSheet->GetDimensions(&dimensions);
      if (dimensions.x != static_cast<float>(width) || dimensions.y != static_cast<float>(height)) {
        mThumbnailSheet.reset();
        mThumbnailSheet = newThumbnailSheet();
        mThumbnailDirty = true;
      }
    } else {
      mThumbnailSheet = newThumbnailSheet();
    }

    if (mThumbnailDirty && mMeshBlueprint != nullptr) {
      ClearThumbnailSheet();
      (void)REN_RequestThumbnail(
        mMeshBlueprint,
        mOrientation,
        mThumbnailColor,
        moho::math::Vector3f{1.0f, 1.0f, 1.0f},
        mThumbnailSheet,
        scfa::Rect2f{0.0f, 0.0f, 1.0f, 1.0f}
      );
      mThumbnailDirty = false;
    }
  }

  /**
   * Binds the thumbnail sheet (the `shared_ptr<ID3DTextureSheet>` overload of `SetTexture`) and draws it as one quad
   * over the control's rectangle with 0..1 UVs.
   */
  void CMauiMesh::DoRender(
    CD3DPrimBatcher* const primBatcher,
    const std::int32_t drawMask
  )
  {
    (void)drawMask;

    const float left = Layout(kLayoutLeft);
    const float top = Layout(kLayoutTop);
    const float right = Layout(kLayoutRight);
    const float bottom = Layout(kLayoutBottom);

    primBatcher->SetTexture(mThumbnailSheet);

    const auto corner = [](const float x, const float y, const float u, const float v) {
      CD3DPrimBatcher::Vertex vertex{};
      vertex.mX = x;
      vertex.mY = y;
      vertex.mZ = 0.0f;
      vertex.mColor = 0xFFFFFFFFu;
      vertex.mU = u;
      vertex.mV = v;
      return vertex;
    };
    primBatcher->DrawQuad(
      corner(left, top, 0.0f, 0.0f),
      corner(right, top, 1.0f, 0.0f),
      corner(right, bottom, 1.0f, 1.0f),
      corner(left, bottom, 0.0f, 1.0f)
    );
  }

  /**
   * Nothing; the mesh control's dump override is empty.
   */
  void CMauiMesh::Dump() {}

  void CMauiMesh::SetOrientation(
    const moho::math::Quaternionf& orientation
  )
  {
    mOrientation = orientation;
    mThumbnailDirty = true;
  }
} // namespace moho
