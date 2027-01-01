// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "legacy/containers/String.h"
#include "moho/audio/CSndParams.h"
#include "moho/containers/TDatList.h"
#include "moho/entity/SSTIEntityVariableData.h"
#include "moho/mesh/Mesh.h"
#include "moho/misc/WeakObject.h"
#include "moho/render/camera/VTransform.h"
#include "moho/misc/WeakObject.h"
#include "moho/vision/VisionDB.h"
#include "moho/math/Box3.h"

namespace moho
{
  class CWldSession;
  class UserUnit;
  class UserCommandQueue;
  class CAniPose;
  class MeshInstance;
  class CD3DBatchTexture;
  class UserArmy;
  class CSndParams;
  struct REntityBlueprint;

  /**
   * While set, a unit's mesh stays hidden whatever its visibility mode. Drawing
   * only: nothing the sim reads.
   */
  extern bool ed_HideUserUnits;

  class UserEntity : public WeakObject
  {
  public:
    // Weak references use the WeakObject base, the entity's only one,
    // so `WeakPtr<UserEntity>` needs no `WeakBase`. The canonical inline
    // attachment vector supplies the original eight-byte alignment, leaving
    // As vfptr padding rather than a second weak-reference head.

    /**
     * Initializes runtime links/state, copies create params, seeds variable data,
     * derives owner army/category mask from entity id, then registers in session spatial DB.
     */
    UserEntity(CWldSession& session, const SCreateEntityParams& createParams);

    /**
     * Tears down mesh/pose/runtime links and detaches this user-entity from
     * spatial/auxiliary runtime systems.
     */
    virtual ~UserEntity();

    /**
     * Base user-entity tick hook; default implementation is a no-op.
     */
    virtual void Tick(std::int32_t seqNo);

    /**
     * Returns typed const unit view when this entity is a user-unit.
     */
    [[nodiscard]] virtual const UserUnit* IsUserUnit() const;

    /**
     * Returns typed mutable unit view when this entity is a user-unit.
     */
    [[nodiscard]] virtual UserUnit* IsUserUnit();

    /**
     * Returns model uniform-scale multiplier.
     */
    [[nodiscard]] virtual float GetUniformScale() const;

    /**
     * Returns read-only command queue for this entity.
     */
    [[nodiscard]] virtual const UserCommandQueue* GetCommandQueue() const;

    /**
     * Returns mutable command queue for this entity.
     */
    [[nodiscard]] virtual UserCommandQueue* GetCommandQueue();

    /**
     * Returns read-only factory command queue for this entity.
     */
    [[nodiscard]] virtual const UserCommandQueue* GetFactoryCommandQueue() const;

    /**
     * Returns mutable factory command queue for this entity.
     */
    [[nodiscard]] virtual UserCommandQueue* GetFactoryCommandQueue();

    /**
     * Applies replicated variable snapshot data to the user-entity.
     */
    virtual void UpdateEntityData(const SSTIEntityVariableData& variableData);
#if SCFA_ARCH_64BIT
    /**
     * sim_SyncEntityDelta: the whole record this short one stands for (the copy with `payload` over it), applied.
     */
    void UpdateEntityHotData(const SSTIEntityHotData& payload);
#endif

    /**
     * Added in our engine implementation: `UpdateEntityData` in three steps, so the sync apply
     * (`wld_ParallelSync`) can run the middle one on user workers. `UpdateEntityData` is exactly
     * Begin, Apply, Finish in that order.
     * - Begin works out what changed and does the steps that must precede the assignment: the
     *   focus-army damage notification (UI Lua) and the session's recon-visibility set.
     * - Apply assigns the snapshot and updates the mesh instance; for an update that
     *   `EntityDataUpdateIsLocal` accepts it writes only this entity and its mesh instance.
     * - Finish republishes the spatial bounds and updates visibility and the vision handle.
     */
    struct SEntityDataUpdate
    {
      bool mRequiresMeshRebuild = false;
      bool mScaleChanged = false;
      bool mStanceOrSpatialUpdateNeeded = false;
      bool mMeshBoundsDirty = false;
    };

    [[nodiscard]] SEntityDataUpdate BeginEntityDataUpdate(const SSTIEntityVariableData& variableData);
    void ApplyEntityDataUpdate(const SSTIEntityVariableData& variableData, SEntityDataUpdate& update);
    void FinishEntityDataUpdate(const SSTIEntityVariableData& variableData, const SEntityDataUpdate& update);
    /**
     * Works out, after Apply, the mesh bounds Finish reads (`wld_ParallelSyncPrep`); writes only the mesh instance.
     */
    void PrepareEntityDataFinish(const SEntityDataUpdate& update) const;

    /**
     * Added in our engine implementation: true when Begin and Apply for this snapshot touch nothing outside this
     * entity, its mesh instance and its own pose handles: no mesh rebuild, no change of recon-visibility mode.
     */
    [[nodiscard]] bool EntityDataUpdateIsLocal(const SSTIEntityVariableData& variableData) const;

    /**
     * Added in our engine implementation (wld_SyncPrefetch): asks for the cache lines the sync apply's
     * main-thread loops read first.
     */
    void PrefetchSync() const noexcept
    {
      __builtin_prefetch(this, 0, 1);
      __builtin_prefetch(&mVariableData.mHealth, 0, 1);
      __builtin_prefetch(&mArmy, 0, 1);
    }

    /**
     * Added in our engine implementation: true when Begin would run the focus-army damage
     * notification (UI Lua).
     */
    [[nodiscard]] bool EntityDataUpdateRunsLua(const SSTIEntityVariableData& variableData) const;

    /**
     * Updates render visibility state against active intel/view rules.
     */
    virtual void UpdateVisibility();

    /**
     * Destroys this orphan entity when the focus-army lane is invalid/missing, when the entity is on underwater-only
     * layers, or when focus army vision can currently see its world position.
     */
    void OrphanUpdate();

    /**
     * Returns whether UI refresh is requested by replicated state.
     */
    [[nodiscard]] virtual bool RequiresUIRefresh() const;

    /**
     * Returns whether this entity belongs to the SELECTABLE category.
     */
    [[nodiscard]] virtual bool IsSelectable() const;

    /**
     * Returns replicated "being built" state.
     */
    [[nodiscard]] virtual bool IsBeingBuilt() const;

    /**
     * Hook fired when focused army unit damage is detected.
     */
    virtual void NotifyFocusArmyUnitDamaged();

    /**
     * Creates/initializes render mesh instance and animation pose chain.
     */
    virtual void CreateMeshInstance(bool forUnitPose);

    /**
     * Releases mesh instance and animation pose resources.
     */
    virtual void DestroyMeshInstance();

    /**
     * After a mesh rebuild, carries the old mesh's pose into the new mesh's pose when both use one
     * skeleton. Returns whether the skeletons matched.
     */
    [[nodiscard]] static bool
    RestorePoseAfterMeshRebuild(const std::shared_ptr<CAniPose>& destination, const std::shared_ptr<CAniPose>& source);

    /**
     * Returns the current mesh-instance pointer lane.
     */
    [[nodiscard]] MeshInstance* GetMeshInstance() const;

    /**
     * Selects UI selection-bracket texture lane from alliance relation and unit
     * intel-state flags.
     */
    [[nodiscard]] std::shared_ptr<CD3DBatchTexture> GetSelectionBracketTexture(const UserArmy* viewingArmy) const;

    /**
     * Resolves category bitset and tests membership for this entity category id.
     */
    [[nodiscard]] bool IsInCategory(const fa::string& category) const;

    /**
     * Updates cached interpolated transform for `interpolationAlpha` and
     * returns the cached transform by value.
     */
    [[nodiscard]] VTransform GetInterpolatedTransform(float interpolationAlpha) const;

    /**
     * Returns interpolated world-position lanes extracted from
     * `GetInterpolatedTransform(interpolationAlpha)`.
     */
    [[nodiscard]] moho::math::Vector3f GetInterpolatedPosition(float interpolationAlpha) const;

    /**
     * Applies one shared animation pose to both runtime pose lanes, ensures
     * static-pose mesh stance mode, and refreshes spatial-db bounds.
     */
    void SetPose(const std::shared_ptr<CAniPose>& pose);

    /**
     * Resolves the current attachment-parent entity id against the owning
     * session entity map and returns the live parent entity when present.
     */
    [[nodiscard]] UserEntity* GetAttachmentParent();

  public:
    CWldSession* mSession;
    /**
     * The entity's registration in the session's mesh spatial database. The
     * constructor registers it
     * (`SpatialDB_MeshInstance::Register`) with the category routing mask, and
     * `~SpatialDB_MeshInstance` unregisters it as an ordinary member
     * destructor.
     */
    SpatialDBEntry<UserEntity> mSpatialDbEntry;
    VisionDB::Handle* mVisionHandle;
    std::shared_ptr<CAniPose> mPosePrimary;
    std::shared_ptr<CAniPose> mPoseSecondary;
    MeshInstance* mMeshInstance;
    /**
     * The entity's own ambient sound loop, stored inline rather than behind a
     * pointer. `CUserSoundManager::UpdateSoundRequests` takes its address as
     * the `HSndEntityLoop*` argument to `StartEntityLoop` and reads
     * `mLoopIndex == -1` as "this entity's ambient loop is not currently
     * playing".
     *
     * The three lanes were previously modelled as separate fields
     * (`mRuntimeLinkHead` / `mRuntimeSelectionToken` / `mCachedAmbientSound`),
     * which is why the ambient loop had no way to be started: nothing could
     * form the `HSndEntityLoop*` the sound manager needs. They line up exactly:
     * `~UserEntity` drains the handle's weak chain, the
     * constructor seeds `mLoopIndex` with -1, and `UpdateEntityData`
     * refreshes `mParams` from the replicated ambient sound.
     */
    HSndEntityLoop mAmbientLoop;
    HSndEntityLoop* mRumbleLoopHandle;
    std::int32_t mLastFocusDamageGameTick;
    SCreateEntityParams mParams;
    SSTIEntityVariableData mVariableData;
    UserArmy* mArmy;
    VTransform mTransform;
    float mLastInterpAmt;
    std::uint8_t mHasInitialUpdate;
    /**
     * Set by `CWldSession::OrphanEntity` when the sim is done with the entity
     * but the client still has it on screen.
     */
    std::uint8_t mMarkedForDeletion;
  };
} // namespace moho
