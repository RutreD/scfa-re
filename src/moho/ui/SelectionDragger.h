// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/misc/WeakSet.h"
#include <cstddef>
#include <cstdint>

#include <memory>
#include <vector>

#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/gal/Matrix.h"
#include "moho/math/Vector3f.h"
#include "moho/misc/WeakPtr.h"
#include "moho/ui/GriffLasso.h"
#include "moho/ui/UiRuntimeTypes.h"

namespace moho
{
  class CameraImpl;
  class CD3DPrimBatcher;
  class CGeomSolid3;
  class CWldSession;
  class CWldTerrainDecal;
  class IDecalManager;
  class RD3DTextureResource;

  /**
   * Global selection-bracket weak-set, defined in moho/ui/UiRuntimeTypes.cpp.
   * SelectionDragger2D::~SelectionDragger2D() clears it as part of its
   * derived-destructor body.
   */
  extern WeakSet<UserEntity> sSelectionBrackets;

  /**
   * Added in our engine implementation (`ui_TransportPreOrders`): the entity ids, ascending, of carried units whose
   * drop hologram (`UserUnit::GetAllSelectionBracketPositionOverrides`) lies in `solid`.
   */
  [[nodiscard]] std::vector<std::uint32_t> CargoHologramsInSolid(const CGeomSolid3& solid);

  /**
   * Interface layer between `IMauiDragger` and the concrete selection
   * draggers: a dragger the world view is allowed to draw.
   *
   * The class is abstract; its destructor clears the base weak head and drains
   * the weak chain.
   */
  class ISelectionDragger : public IMauiDragger
  {
  public:
    /**
     * Draws the dragger's on-screen feedback through the shared prim batcher. `SelectionDragger2D` draws the selection
     * rectangle; `SelectionDragger3D`'s override is empty. Dispatched inside `moho::CUIWorldView::Draw`
     */
    virtual void Render(CD3DPrimBatcher* batcher) = 0;
  };

  /**
   * Base runtime state shared by 2D/3D selection draggers.
   *
   * `SelectionDragger::DragRelease` is a genuine override, in SelectionDragger.cpp. Its no-modifier branch drives a
   * per-priority `WeakSet<UserEntity>` bucket vector through the public `WeakSet<UserEntity>` API plus this file's
   * own `AddSelectionRange`/`DecodeSelectionEntity` helpers, and grows the `fa::vector<WeakSet<UserEntity>>`
   * through `resize()` plus a per-slot `InitializeLocalSelectionSet()` call.
   */
  class SelectionDragger : public ISelectionDragger
  {
  public:
    /**
     * Seeds dragger runtime state from current session cursor world/screen lanes, falling back to the global invalid
     * vector when world cursor data is not available.
     */
    SelectionDragger(CameraImpl* camera, CWldSession* session);

    ~SelectionDragger() override;

    /**
     * Runs dragger cleanup and conditionally frees this object when bit 0 of
     * `deleteFlags` is set.
     */
    SelectionDragger* DeleteWithFlag(std::uint8_t deleteFlags) noexcept;

    /**
     * Forwards the release event through this dragger's own `DragMove`, then either releases the click-selection path
     * (dragger inactive) or resolves a new session selection from the entities the drag volume covers: with Shift held.
     */
    void DragRelease(const SMauiEventData* eventData) override;

    [[nodiscard]] virtual CGeomSolid3 BuildSelectionSolid() const = 0;

    [[nodiscard]] virtual bool HasActiveSelectionDrag() const = 0;

    /**
     * Added in our engine implementation (issue #480): the line that selects what it goes around, in the camera's
     * screen, in place of the box around it (Griff Enhanced's lasso); null while the drag is a box's.
     */
    [[nodiscard]] virtual const griff::lasso::Line* Lasso() const
    {
      return nullptr;
    }

  public:
    /**
     * The `ISelectionDragger`/`IMauiDragger` bases hold the vptr and
     * `WeakObject::weakLinkHead_`; this class's own members start here.
     */
    CWldSession* mSess;
    CameraImpl* mCam;
    float mX0;
    float mY0;
    moho::math::Vector3f mPos;
  };

  /**
   * Rubber-band (screen-rectangle) selection dragger.
   */
  class SelectionDragger2D : public SelectionDragger
  {
  public:
    /**
     * Initializes 2D dragger tail state and seeds drag-end screen coordinates
     * to the global invalid-screen sentinel value.
     */
    SelectionDragger2D(CameraImpl* camera, CWldSession* session);

    /**
     * Derived-destructor body for the 2D selection dragger: clears the global `sSelectionBrackets` weak-set via the
     * full-range erase path.
     */
    ~SelectionDragger2D() override;

    /**
     * Scalar-deleting-destructor variant for `SelectionDragger2D` — delegates to the implicit base/derived destructor
     * chain and conditionally releases the object's heap storage when bit 0 of `deleteFlags` is set.
     */
    SelectionDragger2D* DeleteWithFlag(std::uint8_t deleteFlags) noexcept;

    /**
     * Tracks one pointer-drag step: stores the current cursor position as the drag-end corner, latches `mStretch` once
     * the drag exceeds the click threshold.
     */
    void DragMove(const SMauiEventData* eventData) override;

    /**
     * Draws the rubber-band rectangle: one translucent black fill quad over the canonicalized drag rectangle, then four
     * 2-pixel white border bars around it. Draws nothing until the drag has stretched past the click threshold.
     */
    void Render(CD3DPrimBatcher* batcher) override;

    /**
     * Builds one world-space selection solid by sorting current drag start/end screen coordinates into a canonical
     * rectangle and unprojecting it through the active camera view.
     */
    [[nodiscard]] CGeomSolid3 BuildSelectionSolid() const override;

    /**
     * Returns whether the drag stretched far enough to produce a selection
     * volume.
     */
    [[nodiscard]] bool HasActiveSelectionDrag() const override;

    [[nodiscard]] const griff::lasso::Line* Lasso() const override;

  private:
    /**
     * Added in our engine implementation (issue #480): the drag's line and the box's first corner go with the map they
     * were drawn on while the camera moves (Griff Enhanced's scroll at the view's edges, a pan's glide). The original's
     * box keeps its corner on the glass, as every drag does that has no line.
     */
    void FollowCamera();

  public:
    std::uint8_t mStretch;
    float mX1;
    float mY1;
    /**
     * Added in our engine implementation (issue #480): the way the drag went; null where every drag is a box's.
     */
    std::unique_ptr<griff::lasso::Line> mLine;
    /**
     * Where on the map the line went, and the camera's view that it is on the screen by; empty where there is no line,
     * or where it began on no map.
     */
    std::vector<moho::math::Vector3f> mPlaces;
    scfa::gal::Matrix mSeenBy;
  };

  /**
   * Volumetric (world-space) selection dragger, used whenever
   * `moho::ui_DragSelect2D` is false. Where `SelectionDragger2D` drags a
   * screen-space rectangle, this class drags a capsule/box between two
   * world-space points and highlights it with terrain decals instead of a
   * screen-space rubber band.
   *
   * The two `WeakPtr<CWldTerrainDecal>` lanes below hold the highlight decals;
   * `SetTextures` relinks them through `moho::WeakPtr<T>::ResetFromOwnerLinkSlot`,
   * whose owner link is `CWldTerrainDecal::mLinkHead`.
   *
   * Its only programmer-written statements are the two decal hand-backs and the
   * `sSelectionBrackets` clear; the weak lanes drain on their own.
   */
  class SelectionDragger3D : public SelectionDragger
  {
  public:
    /**
     * Chains the `SelectionDragger` base constructor, installs this class's own vtable, clears the stretch/active latch
     * and the pending drag-end world position (seeded to the shared invalid-vector sentinel).
     */
    SelectionDragger3D(CameraImpl* camera, CWldSession* session);

    /**
     * Derived-destructor body for the 3D selection dragger: hands both highlight decals back to the cached decal
     * manager (the land `WldTerrainDecalType_Albedo` lane first, then the water `WldTerrainDecalType_WaterAlbedo`.
     */
    ~SelectionDragger3D() override;

    /**
     * Scalar-deleting-destructor variant for `SelectionDragger3D` — delegates to the base/derived destructor chain and
     * conditionally releases the object's heap storage when bit 0 of `deleteFlags` is set.
     */
    SelectionDragger3D* DeleteWithFlag(std::uint8_t deleteFlags) noexcept;

    /**
     * Tracks one pointer-drag step of the volumetric selection dragger: latches `mStretch` once the cursor passes the
     * click threshold, unprojects the cursor onto the terrain surface, and - on the first valid sample.
     */
    void DragMove(const SMauiEventData* eventData) override;

    /**
     * Lazily creates this dragger's two terrain highlight decals - one `WldTerrainDecalType_Albedo` for land and one
     * `WldTerrainDecalType_WaterAlbedo` for water, so the highlight paints on both surfaces.
     */
    void SetTextures();

    /**
     * Empty override - the 3D dragger draws its highlight through terrain
     * decals updated by `DragMove`, not through the shared prim batcher.
     */
    void Render(CD3DPrimBatcher* batcher) override;

    /**
     * Builds one oriented world-space capsule/box between the inherited `mPos` and `mDragEndPos`, aligned to the active
     * camera's heading via `COORDS_Orient`/`MultQuadVec`, and wraps it in a `CGeomSolid3`.
     */
    [[nodiscard]] CGeomSolid3 BuildSelectionSolid() const override;

    /**
     * Returns whether the drag latched active (`mStretch`) and the current
     * cursor world position is valid.
     */
    [[nodiscard]] bool HasActiveSelectionDrag() const override;

  public:
    std::uint8_t mStretch;
    moho::math::Vector3f mDragEndPos;

    /**
     * The land-surface highlight decal (`WldTerrainDecalType_Albedo`), held
     * weakly: the decal is owned by the decal manager, and this lane is only
     * an observer that the decal's own teardown can blank.
     */
    WeakPtr<CWldTerrainDecal> mAlbedoDecal;

    /**
     * The water-surface highlight decal (`WldTerrainDecalType_WaterAlbedo`).
     * Both decals carry the same texture and the same transform; only `mType`
     * differs, so the highlight paints over land and water alike.
     */
    WeakPtr<CWldTerrainDecal> mWaterAlbedoDecal;

    /**
     * Highlight texture shared-pointer lane, owned by this dragger.
     *
     * The earlier `SharedPtrRaw<CD3DDynamicTextureSheet>` model predates that
     * evidence; `GetTexture`'s return type is
     * `boost::shared_ptr<RD3DTextureResource>`
     * (`ID3DDeviceResources:: TextureResourceHandle`). Both models are 8 bytes,
     * so the layout is unchanged.
     */
    std::shared_ptr<RD3DTextureResource> mHighlightTexture;

    /**
     * Cached decal manager for this dragger's owning terrain resource
     * (`session->mWldMap->mTerrainRes->GetDecalManager()`), populated once by
     * the constructor and used by `DragMove` and the derived destructor to
     * create/update/destroy the highlight decals above.
     */
    IDecalManager* mDecalManager;
  };

  /**
   * Builds the selectable user-entity weak-set currently covered by one active
   * selection dragger.
   */
  void CollectSelectionDraggerEntities(WeakSet<UserEntity>& outSelection, SelectionDragger& dragger);
} // namespace moho
