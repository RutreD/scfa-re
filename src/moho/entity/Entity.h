// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <utility>

#include <memory>
#include "scfa/core/utils/SharedPtrUtils.h"
#include "../script/CScriptObject.h"
#include "../task/CTask.h"
#include "Coords.h"
#include "EntityId.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/containers/String.h"
#include "legacy/containers/AutoPtr.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/containers/TDatList.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/sim/CollisionShape.h"
#include "SSTIEntityVariableData.h"
#include "moho/resource/RResId.h"
#include "moho/math/Vector4f.h"
#include "REntityBlueprint.h"
#include "SEntAttachInfo.h"
#include "moho/math/AxisAlignedBox3.h"
#include "moho/math/Box3.h"
#include "moho/math/Quaternion.h"
#include "moho/math/Sphere3.h"
#include "moho/math/Vector2.h"
#include "moho/math/Vector3.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/unit/UnitTickStamps.h"

struct lua_State;

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
  class SerConstructResult;
  class SerSaveConstructArgsResult;
} // namespace scfa

namespace moho
{
  using EntId = int32_t;

  /**
   * The universe of an entity-id `BVSet` (a struct): an id is its own index, so
   * it carries no state. Copying it emits no code, which is why
   * `BVSet<EntId, EntIdUniverse>::begin`/`end` never store their iterator's
   * first lane.
   */
  struct EntIdUniverse
  {
    [[nodiscard]] EntId FromIndex(
      const unsigned int index
    ) const noexcept
    {
      return static_cast<EntId>(index);
    }
  };
  class Entity;
  class CollisionBeamEntity;
  class Projectile;
  class Prop;
  class RScmResource;
  class CTextureScroller;
  struct RMeshBlueprint;
  struct RUnitBlueprint;
  class ReconBlip;
  class Shield;
  class Sim;
  struct SPhysBody;
  class Unit;
  class CD3DBatchTexture;
  class VTransform;
  class CIntel;
  class Motor;
  class CColPrimitiveBase;
  class CArmyImpl;
  class CSndParams;
  class STIMap;
  struct CollisionResult;
  struct CollisionSegmentResult;
  enum EVisibilityMode : std::int32_t;
  struct PositionHistory;
  struct SCoordsVec2;
  struct SOCellPos;
  struct SScroller;
  struct SFootprint;
  struct SSyncData;

  struct EntityOccupationManager;

  /**
   * Builds a heading/pitch orientation quaternion from half-angle sine/cosine
   * products, using the engine's original lane ordering/sign convention.
   */
  [[nodiscard]] moho::math::Quaternionf COORDS_Orient(float heading, float pitch) noexcept;

  /**
   * Added in our engine implementation (server mode, plan WP9.3): the body of `Entity::GetBoneLocalTransform` over what
   * it reads, the entity's mesh resource and scale (`mVarDat.mScmResource`, `mVarDat.mScale`) and its blueprint.
   */
  [[nodiscard]] VTransform ENTITY_BoneLocalTransform(
    RScmResource* mesh,
    const moho::math::Vector3f& scale,
    const REntityBlueprint* blueprint,
    int boneIndex
  );

  [[nodiscard]] float COORDS_Pitch(const moho::math::Vector3f& velocity) noexcept;

  [[nodiscard]] float COORDS_Pitch(const moho::math::Quaternionf& orientation) noexcept;

  /**
   * Parses one layer-name string and returns the matching `ELayer` value,
   * defaulting to `LAYER_None` for unknown text.
   */
  [[nodiscard]] ELayer COORDS_StringToLayer(const char* layerName) noexcept;

  /**
   * Fills `result` with the axis-aligned integer grid rect occupied by a footprint of dimensions `sizeX × sizeZ`
   * centered at `centerXZ` (world coordinates).
   */
  scfa::Rect2i* COORDS_ToGridRect(scfa::Rect2i* result, const SCoordsVec2& centerXZ, int sizeX, int sizeZ);

  /**
   * Footprint-typed overload of `COORDS_ToGridRect` that delegates to the
   * raw integer overload using `footprint.mSizeX`/`mSizeZ`.
   */
  scfa::Rect2i* COORDS_ToGridRect(scfa::Rect2i* result, const SCoordsVec2& centerXZ, const SFootprint& footprint);

  /**
   * Converts one footprint-origin cell position into world center position and
   * samples terrain/water elevation by requested layer.
   */
  [[nodiscard]] moho::math::Vector3f
  COORDS_ToWorldPos(const STIMap* map, const SOCellPos& cellPos, ELayer layer, int sizeX, int sizeZ) noexcept;

  /**
   * Convenience overload that converts one cell position using a footprint's
   * layer and dimensions.
   */
  [[nodiscard]] moho::math::Vector3f
  COORDS_ToWorldPos(const STIMap* map, const SOCellPos& cellPos, const SFootprint& footprint) noexcept;

  /**
   * Builds one world-space vector from raw XZ coordinates and samples
   * elevation using footprint occupancy and water rules.
   */
  [[nodiscard]] moho::math::Vector3f
  COORDS_ToWorldPos(const STIMap* map, const SCoordsVec2& worldPos, const SFootprint& footprint) noexcept;

  /**
   * Snaps one world XZ center to footprint-origin cell coordinates and returns
   * the corresponding world-aligned snapped position.
   */
  [[nodiscard]] moho::math::Vector3f
  COORDS_GridSnap(const STIMap* map, const SCoordsVec2& worldPos, const SFootprint& footprint, ELayer layer) noexcept;

  struct SSyncWalkResult;
  class EntitySetBase;

  /**
   * Every entity set, whatever its `T`, stores `Entity*` in one sorted inline
   * vector and is a node of one ring: `EntityDB`'s registered sets,
   * which `EntityDB::Purge` walks as `EntitySetBase`s. The reflection agrees:
   * `EntitySetTemplate<Entity>` registers `EntitySetBase` at offset 0,
   * `WeakEntitySetTemplate<Entity>` registers `EntitySetTemplate<Entity>`, all
   * are the same size, and each set type saves itself as that base.
   */
  class EntitySetBase : public TDatList<EntitySetBase, void>
  {
  public:
    inline static scfa::RType* sType = nullptr;

    EntitySetBase() noexcept = default;

    /**
     * Copies `other`'s entities into a new set that is on no ring.
     */
    EntitySetBase(
      const EntitySetBase& other
    )
      : TDatList<EntitySetBase, void>()
      , mVec(other.mVec)
    {}

    /**
     * Replaces this set's entities with `other`'s and keeps this set's own place in its ring. Inlined into the element
     * loop of the unit-set vector's `_Copy_opt`.
     */
    EntitySetBase& operator=(
      const EntitySetBase& other
    )
    {
      (void)mVec.AddAll(&other.mVec);
      return *this;
    }

    /**
     * Nothing of its own: `mVec`'s destructor frees heap storage, then the
     * node's unlinks it from its ring.
     */
    ~EntitySetBase() = default;

    [[nodiscard]] bool Empty() const noexcept
    {
      return mVec.begin() == mVec.end();
    }

    [[nodiscard]] std::size_t Size() const noexcept
    {
      return static_cast<std::size_t>(mVec.end() - mVec.begin());
    }

    void Clear() noexcept
    {
      mVec.ResetStorageToInline();
    }

    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

  public:
    scfa::fastvector_n<Entity*, 4> mVec; // sorted by `Entity::id_`
  };

  /**
   * The set as `T*`s. Entries go in and come out through `static_cast`.
   */
  template <class T>
  class EntitySetTemplate : public EntitySetBase
  {
  public:
    inline static scfa::RType* sType = nullptr;

    class iterator
    {
    public:
      using iterator_category = std::random_access_iterator_tag;
      using value_type = T*;
      using difference_type = std::ptrdiff_t;
      using pointer = void;
      using reference = T*;

      iterator() noexcept = default;
      explicit iterator(
        Entity* const* const slot
      ) noexcept
        : mSlot(slot)
      {}

      [[nodiscard]] T* operator*() const noexcept
      {
        return static_cast<T*>(*mSlot);
      }

      [[nodiscard]] T* operator[](
        const difference_type offset
      ) const noexcept
      {
        return static_cast<T*>(mSlot[offset]);
      }

      iterator& operator++() noexcept
      {
        ++mSlot;
        return *this;
      }

      iterator operator++(
        int
      ) noexcept
      {
        iterator previous = *this;
        ++mSlot;
        return previous;
      }

      iterator& operator--() noexcept
      {
        --mSlot;
        return *this;
      }

      iterator& operator+=(
        const difference_type offset
      ) noexcept
      {
        mSlot += offset;
        return *this;
      }

      [[nodiscard]] iterator operator+(
        const difference_type offset
      ) const noexcept
      {
        return iterator(mSlot + offset);
      }

      [[nodiscard]] difference_type operator-(
        const iterator& other
      ) const noexcept
      {
        return mSlot - other.mSlot;
      }

      [[nodiscard]] bool operator==(const iterator& other) const noexcept = default;

      /**
       * The `Entity*` slot this iterator is on.
       */
      [[nodiscard]] Entity* const* slot() const noexcept
      {
        return mSlot;
      }

    private:
      Entity* const* mSlot = nullptr;
    };

    using const_iterator = iterator;

    EntitySetTemplate() noexcept = default;
    EntitySetTemplate(const EntitySetTemplate&) = default;
    EntitySetTemplate& operator=(const EntitySetTemplate&) = default;

    [[nodiscard]] iterator begin() const noexcept
    {
      return iterator(mVec.begin());
    }

    [[nodiscard]] iterator end() const noexcept
    {
      return iterator(mVec.end());
    }

    /**
     * Inserts `entity` at its id's sorted position unless it is already
     * there. A null entity is stored like any other (its key is 0).
     */
    std::pair<iterator, bool> Add(
      T* const entity
    )
    {
      Entity* const value = entity;
      Entity** const it = LowerBound(entity, mVec.begin(), mVec.end());
      if (it != mVec.end() && *it == value) {
        return {iterator(it), false};
      }

      const std::ptrdiff_t index = it - mVec.begin();
      mVec.InsertAt(it, &value, &value + 1);
      return {iterator(mVec.begin() + index), true};
    }

    /**
     * Removes `entity` when present, compacting the tail. Any entity may be asked for, also one that is no `T`.
     */
    bool Remove(
      const Entity* const entity
    ) noexcept
    {
      Entity** const it = LowerBound(entity, mVec.begin(), mVec.end());
      if (it == mVec.end() || *it != entity) {
        return false;
      }

      (void)mVec.erase(it, it + 1);
      return true;
    }

    /**
     * Returns the position of `entity`, or `end()`.
     */
    [[nodiscard]] iterator Find(
      const T* const entity
    ) const noexcept
    {
      const Entity* const value = entity;
      Entity* const* const it = LowerBound(entity, mVec.begin(), mVec.end());
      if (it != mVec.end() && *it == value) {
        return iterator(it);
      }
      return end();
    }

    [[nodiscard]] bool Contains(
      const T* const entity
    ) const noexcept
    {
      return Find(entity) != end();
    }

    /**
     * Loads the set as its `EntitySetBase`, with a fresh owner. Inlined into
     * `scfa::SerSaveLoadHelper<EntitySetTemplate<T>>::Deserialize`.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves the set as its `EntitySetBase`, with a fresh owner. Inlined into
     * `Serialize`.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * True when both sets hold the same entities: equal sizes, and every
     * entity of this set found in `other`.
     */
    [[nodiscard]] bool Same(
      const EntitySetTemplate& other
    ) const noexcept
    {
      if (Size() != other.Size()) {
        return false;
      }

      for (T* const entity : *this) {
        if (other.Find(entity) == other.end()) {
          return false;
        }
      }
      return true;
    }

    /**
     * `Add`s each entity of `[first, last)` as a `T`, with a plain
     * `static_cast` and no filtering.
     */
    void AddRange(
      Entity* const* first,
      Entity* const* const last
    )
    {
      for (; first != last; ++first) {
        (void)Add(static_cast<T*>(*first));
      }
    }

  private:
    /**
     * Lower bound of `needle`'s id over `[first, last)`; a null entry or
     * needle sorts as id 0.
     */
    template <class Slot>
    [[nodiscard]] static Slot* LowerBound(const Entity* needle, Slot* first, Slot* last) noexcept;
  };

  /**
   * An entity set the reflection keeps apart from `EntitySetTemplate<T>` and
   * saves as it.
   */
  template <class T>
  class WeakEntitySetTemplate : public EntitySetTemplate<T>
  {
  public:
    inline static scfa::RType* sType = nullptr;

    /**
     * Loads the set as its `EntitySetTemplate<T>`, with a fresh owner. Inlined
     * into `scfa::SerSaveLoadHelper<WeakEntitySetTemplate<T>>::Deserialize`.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves the set as its `EntitySetTemplate<T>`, with a fresh owner. Inlined
     * into `Serialize`.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };

  using UnitSet = EntitySetTemplate<Unit>;
  using WeakUnitSet = WeakEntitySetTemplate<Unit>;

  /**
   * Tag of the Sim's dirty-entity list, `Sim::mCoordEntities`: every entity
   * whose coordinates changed this tick is threaded on it through its
   * `TDatListItem<Entity, EntityDirtyList>` base.
   */
  struct EntityDirtyList
  {};

  /**
   * Bases in declaration order: `CScriptObject`, `CollisionShape<Entity>`,
   * `TDatListItem<Entity, EntityDirtyList>`, `CTask`, `InstanceCounter<Entity>`.
   * MSVC lays out bases that carry a vfptr first, so `CTask` comes right after
   * `CScriptObject`, then the collision shape, the dirty-list node and the
   * empty counter.
   *
   * `~Entity` runs it backwards: the count, `~CTask`, the node's unlink, the
   * shape's `Remove`. The node and the counter were members until 2026-09-24.
   */
#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (Entity.cpp): per-step checks read the hint bytes after
   * Entity's destroy flags.
   */
  extern bool sim_HotHints;
  /**
   * Added in our engine implementation (Entity.cpp): the task tick reads its scroller and attachment target
   * only after a hint bit.
   */
  extern bool sim_TaskTickHint;
  /**
   * Added in our engine implementation (Entity.cpp): the sync record reads attachments
   * only after hint bits.
   */
  extern bool sim_SyncAttachHint;
#endif

  class Entity :
    public CScriptObject,
    public CollisionShape<Entity>,
    public TDatListItem<Entity, EntityDirtyList>,
    public CTask,
    public InstanceCounter<Entity>
  {
  public:
    static void* operator new(std::size_t size);
    static void operator delete(void* ptr, std::size_t size) noexcept;

    static void* operator new[](std::size_t) = delete;
    static void operator delete[](void*) = delete;

    inline static scfa::RType* sType = nullptr;
    inline static scfa::RType* sPointerType = nullptr;

    [[nodiscard]]
    scfa::RType* GetClass() const override;

    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Lazily resolves and returns reflected pointer type descriptor for
     * `Entity*`.
     */
    [[nodiscard]] static scfa::RType* GetPointerType();

    /**
     * Reflection LOAD serializer - the exact mirror of `MemberSerialize`, reading every persisted lane back in the same
     * order and restoring each tracked pointer's OWNED/UNOWNED state.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Reflection SAVE serializer.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Releases runtime-owned entity resources, unlinks attach/shooter state, and then falls through to base/member
     * teardown. The vtable slot is unchanged (this dtor already has an out-of-line body).
     */
    virtual ~Entity();

    /**
     * Serialization constructor lane that seeds base entity storage directly
     * from `Sim` and collision-bucket flags without blueprint script binding.
     */
    Entity(Sim* sim, std::uint32_t collisionBucketFlags);

    /**
     * Initializes base entity storage from `(sim, entityId, bucketFlags)` and
     * then dispatches `StandardInit`.
     */
    Entity(Sim* sim, EntId entityId, std::uint32_t collisionBucketFlags);

    /**
     * Base entity constructor path used by derived classes (Unit/Prop/etc). Initializes collision span/list nodes,
     * default transform/state blocks, then executes `StandardInit`.
     */
    Entity(REntityBlueprint* blueprint, Sim* sim, EntId entityId, std::uint32_t collisionBucketFlags);

    /**
     * Initializes base entity state from a pre-created Lua object, seeds default collision grid bucket flags (`0x800`),
     * runs `StandardInit`, then binds the script object via `SetLuaObject`.
     */
    Entity(const LuaPlus::LuaObject& luaObject, Sim* sim, EntId entityId);

    /**
     * Saves construct payload (`Sim*`) as an unowned tracked-pointer lane.
     */
    void MemberSaveConstructArgs(
      scfa::WriteArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerSaveConstructArgsResult& result
    );

    /**
     * Reads construct payload (`Sim*`) and allocates one `Entity` with
     * default entity collision-bucket flags (`0x800`).
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Ticks texture-scroller/attach-follow lanes, prunes invalid shooters, and
     * returns this entity's per-frame task status.
     */
    int TaskTick();

    /**
     * (CTask secondary vtable Execute slot forwards to TaskTick path.)
     */
    int Execute() override;

    fa::string GetErrorDescription() override;

    virtual Unit* IsUnit();

    virtual Prop* IsProp();

    virtual Projectile* IsProjectile();

    virtual ReconBlip* IsReconBlip();

    virtual CollisionBeamEntity* IsCollisionBeam();

    virtual Shield* IsShield();

    virtual int GetBoneCount() const;

    /**
     * Tests current world position against map bounds using `STIMap::IsWithin`.
     */
    [[nodiscard]] bool IsInBounds(bool wholeMap, float border) const;

    /**
     * Returns owning army id for this entity, or `-1` when no army owner is
     * bound.
     */
    [[nodiscard]] int GetArmyIndex() const;

    /**
     * Resolves one bone name through the entity's current mesh/skeleton lane,
     * returning `-1` when no skeleton is available.
     */
    [[nodiscard]] int ResolveBoneIndex(const char* boneName) const;

    /**
     * Resolves one bone index through the current mesh skeleton and returns the corresponding bone-name pointer, or
     * `nullptr` when unavailable/out of range.
     */
    [[nodiscard]] const char* GetBoneName(std::uint32_t boneIndex) const;

    /**
     * Copies this entity's mesh shared-handle lanes and retains one shared
     * owner on the control block when present.
     */
    [[nodiscard]] std::shared_ptr<RScmResource> GetMesh() const;

    virtual bool IsBeingBuilt() const;

    virtual void Sync(SSyncData*);

    /**
     * Applies mesh resource id (usually from blueprint) and optional mesh override.
     */
    virtual void SetMesh(const RResId&, struct RMeshBlueprint*, bool);

    /**
     * Ensures one runtime texture-scroller instance exists, then applies a new
     * `SScroller` definition payload.
     */
    void ChangeScroller(const SScroller& definition);

    /**
     * Collapses scroll motion by snapping current lane to previous lane.
     */
    void StopScroll();

    virtual float GetUniformScale() const;

    virtual moho::math::Vector3f GetVelocity() const;

    virtual bool IsMobile() const;

    virtual void Warp(const VTransform&);

    /**
     * Writes pending transform payload + pending velocity scale and ensures
     * this entity is linked into the Sim coord update list.
     */
    void SetPendingTransform(const VTransform& transform, float pendingVelocityScale);

    /**
     * Updates intel manager probe position from current transform payload.
     */
    void UpdateIntel();

    /**
     * Calculates one attached-follow world transform from parent and child bone
     * lanes using current attach-relative payload.
     */
    [[nodiscard]] VTransform CalculateAttachedTransform();

    /**
     * Removes null, queued-for-destroy, and dead entries from the shooter set.
     */
    void ProcessEntitiesShootingAtMe();

    /**
     * Inserts one shooter entity pointer into this entity's shooter set when
     * non-null.
     */
    void AddShooter(Entity* shooter);

    /**
     * Removes `shooter` from this entity's shooter set when `shooter` is
     * non-null (push shooter).
     */
    void RemoveShooter(Entity* shooter);

    /**
     * Returns the current number of shooter entities tracked in `mShooters`.
     */
    [[nodiscard]] int GetNumShooters() const;

    /**
     * Returns cached physics-body state, lazily creating and initializing it
     * from blueprint + current transform lanes when absent.
     */
    [[nodiscard]] SPhysBody* GetPhysBody(bool unusedFlag = false);

    /**
     * Applies one world-space impulse at one world-space application point to
     * this entity's cached physics-body state when present.
     */
    void AddWorldImpulse(const moho::math::Vector3f& impulse, const moho::math::Vector3f& worldPoint);

    /**
     * Applies one local impulse payload to this entity's physics body when
     * the body lane exists.
     */
    void AddLocalImpulse(const moho::math::Vector3f& localImpulse, const moho::math::Vector3f& localPoint);

    virtual VTransform GetBoneWorldTransform(int) const;

    virtual VTransform GetBoneLocalTransform(int) const;

    virtual int MotionTick();

    /**
     * std::auto_ptr<moho::Motor>&
     */
    virtual void SetMotor(fa::auto_ptr<Motor>&);

    virtual fa::vector<Entity*>& GetAttachedEntities();

    /**
     * Validates parent attach chain, appends this entity to parent attached-list,
     * and applies attach-link/local-transform payload into `mAttachInfo`.
     */
    virtual bool AttachTo(const SEntAttachInfo&);

    /**
     * Removes this entity from the given parent attached-list and clears `mAttachInfo`.
     */
    virtual bool DetachFrom(Entity*, bool);

    virtual void AttachedEntityDestroyed(Entity*);

    virtual void AttachedEntityKilled(Entity*);

    virtual void ParentEntityDestroyed(Entity*);

    virtual void ParentEntityKilled(Entity*);

    virtual float Materialize(float);

    virtual void AdjustHealth(Entity*, float);

    virtual void Kill(Entity*, scfa::StrArg, float);

    /**
     * Marks destroy dispatch, queues this entity in Sim destroy tracking, notifies script,
     * detaches from parent, and notifies attached children.
     */
    virtual void OnDestroy();

    /**
     * Queues this entity once for Sim deletion processing, logs the queue event,
     * and relinks its coord-update node at the Sim coord tail.
     */
    void Destroy();

    /**
     * Applies current transform to collision primitive, relinks collision-cell
     * grid membership, and refreshes cached bounds.
     */
    virtual void UpdateCollision();

    /**
     * Reads one world-space bounds snapshot from the active collision primitive
     * and stores its min/max lanes.
     */
    void UpdateAABox();

    /**
     * Tests one world box against this entity's collision primitive and, on
     * hit, stamps this entity as the source lane in `outResult`.
     */
    [[nodiscard]] bool Intersects(const moho::math::Box3f& box, CollisionResult* outResult);

    /**
     * Tests one world sphere against this entity's collision primitive and, on
     * hit, stamps this entity as the source lane in `outResult`.
     */
    [[nodiscard]] bool Intersects(const moho::math::Sphere3f& sphere, CollisionResult* outResult);

    /**
     * Tests one world line segment against this entity's collision primitive
     * and, on hit, stamps this entity as the source lane in `outResult`.
     */
    [[nodiscard]] bool Intersects(
      const moho::math::Vector3f& lineStart,
      const moho::math::Vector3f& lineEnd,
      CollisionSegmentResult* outResult
    );

    /**
     * Installs a box collision primitive, applies current transform, relinks
     * collision-cell membership, and refreshes cached bounds.
     */
    void SetCollisionBoxShape(const moho::math::Box3f& localBox);

    /**
     * Installs a sphere collision primitive, applies current transform,
     * relinks collision-cell membership, and refreshes cached bounds.
     */
    void SetCollisionSphereShape(const moho::math::Vector3f& localCenter, float radius);

    /**
     * Deletes active collision primitive and clears collision-cell span.
     */
    void SetCollisionShapeNone();

    /**
     * Rebuilds the collision primitive from the blueprint's collision-shape fields -- "revert" as in "back to the
     * blueprint spec", which is what the `Unit:RevertCollisionShape()` binder's own help text says it does.
     */
    void RevertCollisionShape();

    /**
     * Queues the entity's create snapshot into the sync payload and marks the
     * interface lane as created.
     */
    virtual void CreateInterface(SSyncData*);

    virtual void DestroyInterface(SSyncData*);

    virtual void SyncInterface(SSyncData*);

    /**
     * The body of `Entity::SyncInterface`. `mayBeShort` false (recon blips, whose record the caller overwrites
     * from recon data) always queues the whole record (sim_SyncEntityDelta).
     */
    void SyncEntityRecord(SSyncData* syncData, bool mayBeShort);

    /**
     * Brings the ids of the entity it is attached to and of those attached to it up to date in `mVarDat`. Returns
     * whether any are attached to it.
     */
    bool RefreshAttachmentIds();

#if SCFA_ARCH_64BIT // sim_SyncWalkWide
    /**
     * Added in our engine implementation (`sim_SyncWalkWide`, on a sim worker): what `Entity::Sync` does to this entity
     * itself. For projectiles, shields and script entities; who leaves the dirty list is left to the caller.
     */
    void PrepareEntitySyncWalk(SSyncWalkResult& result);
#endif

    virtual void UpdateVisibility();

    /**
     * Updates focus-player visibility mode and requests coord-visibility refresh.
     */
    void SetVizToFocusPlayer(EVisibilityMode mode);

    /**
     * Updates enemy visibility mode and requests coord-visibility refresh.
     */
    void SetVizToEnemies(EVisibilityMode mode);

    /**
     * Updates ally visibility mode and requests coord-visibility refresh.
     */
    void SetVizToAllies(EVisibilityMode mode);

    /**
     * Updates neutral visibility mode and requests coord-visibility refresh.
     */
    void SetVizToNeutrals(EVisibilityMode mode);

    /**
     * Applies absolute health with 0.25-quantized callback thresholding.
     */
    void SetHealth(float newHealth);

    /**
     * Accumulates build/reclaim completion fraction with binary clamp rules and
     * returns applied fraction delta after health-floor enforcement.
     */
    float UpdateFractionComplete(float delta);

    void MarkNeedsSyncGameData() noexcept;

    /**
     * Returns active footprint (default or alt footprint).
     * Throws when blueprint pointer is missing.
     */
    [[nodiscard]] const SFootprint& GetFootprint() const;

    /**
     * Updates current layer and issues `OnLayerChange(new, old)` callback.
     */
    void SetCurrentLayer(const ELayer newLayer);

    /**
     * Resolves category expression via Sim rules and tests this blueprint bit.
     */
    [[nodiscard]] bool IsInCategory(const char* categoryName) const noexcept;

    /**
     * Applies one strategic underlay icon id by resolving the icon rest texture
     * path and re-queueing this entity in the coord update list.
     */
    void SetStrategicUnderlay(const RResId& underlayId);

    /**
     * Returns the cached intel manager pointer lane.
     */
    [[nodiscard]] CIntel* GetIntelManager() const noexcept;

    /**
     * Replaces strategic-underlay texture lanes from one by-value shared
     * texture handle only when the incoming raw texture pointer differs.
     */
    void SetStrategicUnderlay(std::shared_ptr<CD3DBatchTexture> underlayTexture);

    /**
     * Returns one retained shared strategic-underlay texture handle.
     */
    [[nodiscard]] std::shared_ptr<CD3DBatchTexture> GetStrategicUnderlay() const;

    [[nodiscard]] moho::math::Vector3f const& GetCurrentPosition() const noexcept;

    [[nodiscard]] VTransform const& GetCurrentTransform() const noexcept;

    /**
     * Rebuilds the rolling position-history ring with identity/default samples.
     */
    void InitPositionHistory();

    /**
     * Returns one position-history sample selected by reverse-tick ring lookup.
     */
    [[nodiscard]] const VTransform& GetPositionHistory(int tick) const;

    /**
     * Commits this frame transform into previous/history slots and processes coord-side effects.
     */
    void AdvanceCoords();

    /**
     * Added in our engine implementation (`sim_DirtyEntityOrder`): puts the entity at the end of the sim's dirty list
     * (also when it is in it already) and of its array; takes it out of both.
     */
    void LinkDirty(Sim& sim);
    void UnlinkDirty() noexcept;

    /**
     * Added in our engine implementation (`sim_SkipUnreadSync`): what `Sync` does for the simulation, without the
     * records it writes for a client: the entity leaves the dirty list when `Sync` would take it out.
     */
    void SettleUnsynced();
    /**
     * The list's own calls would leave the array behind.
     */
    void ListLinkBefore(TDatListItem<Entity, EntityDirtyList>* that) = delete;
    void ListLinkAfter(TDatListItem<Entity, EntityDirtyList>* that) = delete;
    void ListUnlink() = delete;

    /**
     * Added in our engine implementation (`sim_ParallelCoords`): `AdvanceCoords` in two halves.
     */
    void AdvanceCoordsOwn(CollisionShapeBase::DeferredRelink& relink);
    void AdvanceCoordsShared(const CollisionShapeBase::DeferredRelink& relink, bool withIntel = true);

    /**
     * Added in our engine implementation (`sim_ParallelIntel`): the intel refresh at the new position, the part of
     * `AdvanceCoordsShared` that writes only this entity's handles and intel grids.
     */
    void AdvanceCoordsIntel();

    /**
     * Added in our engine implementation (sim_DirtyWalkPrefetch): asks for the lines
     * AdvanceCoords reads first.
     */
    void PrefetchCoords() const noexcept
    {
      __builtin_prefetch(&mVarDat.mCurTransform);
      __builtin_prefetch(&mPendingTransform);
      __builtin_prefetch(&mPositionHistory);
    }

    /**
     * Finalizes runtime identity/state ownership in Sim lists and initializes
     * per-entity defaults after base construction.
     */
    void StandardInit(Sim* sim, EntId entityId);

    /**
     * Chooses initial simulation layer from footprint occupancy, category hints,
     * and current map water state.
     */
    [[nodiscard]] ELayer GetStartingLayer(const moho::math::Vector3f& worldPos, ELayer desiredLayer) const;

    /**
     * Returns the entity's unique runtime name string.
     */
    [[nodiscard]] fa::string GetUniqueName() const;

    /**
     * Returns whether per-entity realtime-stats accounting (shots fired, hit/miss,
     * fire-range stats) is currently enabled for this entity.
     */
    [[nodiscard]] bool IsRealtimeStatsEnabled() const noexcept;

    /**
     * Returns this entity blueprint id text lane; falls back to an empty
     * process-static string when no blueprint is bound.
     */
    [[nodiscard]] const char* GetBlueprintId() const noexcept;

  public:
    /**
     * Returns debug/script text for a single-layer enum value and falls back to
     * an empty string for bitmask combinations.
     */
    [[nodiscard]] static const char* LayerToString(const ELayer layer) noexcept;

    /**
     * Entity data begins after the CScriptObject (0x34), CTask (
     * 0x18), CollisionShape<Entity> (0x14) and dirty-list node (
     * 0x08) subobjects.
     */
    EntId id_;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_DirtyEntityOrder): this entity's place in `Sim::mDirtyOrder` plus one,
     * 0 while it is not in the dirty list. Fills the gap before the next pointer. Never saved.
     */
    std::uint32_t mDirtyPlace = 0u;
#endif
    REntityBlueprint* BluePrint;
    CArmyImpl* ArmyRef;
    Sim* SimulationRef;
    std::uint8_t mQueueRelinkBlocked;
    std::uint8_t DestroyQueuedFlag;
    std::uint8_t mOnDestroyDispatched;
    std::uint8_t mInterfaceCreated;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_HotHints, 64-bit): the padding after the flags above holds hints that
     * let per-step checks skip a cache line. Each is set by every writer that may add and cleared only where the set
     * was just seen empty.
     * Bit kHintShooters: mShooters may hold entries. sim_TaskTickHint: kHintScroller, mScroller may be set;
     * kHintAttached, the attachment may have a target. Other entities' tasks set bits: atomic_ref access.
     */
    std::uint8_t mShootersHint = 0u;
    std::uint8_t mGuardedByHint = 0u; // units: GuardedByList may hold entries
    std::uint8_t mAttrFlagsHint = 0u; // units: bit 0 valid, bit 1 reclaimable, bit 2 capturable (atomic_ref access)
    /**
     * Added in our engine implementation (sim_SyncEntityDelta): 1 once a whole entity record with no attachment
     * ids went out and none of the members a short record leaves out (mesh, underlay, sounds, intel attributes)
     * has been written since.
     */
    std::uint8_t mEntityColdSent = 0u;
    void NoteEntityColdChanged() noexcept
    {
      mEntityColdSent = 0u;
    }
    static constexpr std::uint8_t kHintShooters = 1u;
    static constexpr std::uint8_t kHintScroller = 2u;
    static constexpr std::uint8_t kHintAttached = 4u;
    static constexpr std::uint8_t kHintChildren =
      8u; // sim_SyncAttachHint: may have attached entities or attachment ids
    static constexpr std::uint8_t kHintAsleep = 16u; // sim_FallenTreeSleep: its task asked to sleep (SleepUntilInput)
    void SetTaskHint(
      const std::uint8_t bits
    ) noexcept
    {
      const std::uint8_t before =
        std::atomic_ref<std::uint8_t>(mShootersHint).fetch_or(bits, std::memory_order_relaxed);
      if ((before & kHintAsleep) != 0u) [[unlikely]] {
        WakeFromSleep();
      }
      if ((bits & ~kHintChildren) != 0) {
        UNIT_NoteOwnInput(*this); // the bit may have been set before, and what is behind it still changed
      }
    }
    void ClearTaskHint(
      const std::uint8_t bits
    ) noexcept
    {
      std::atomic_ref<std::uint8_t>(mShootersHint)
        .fetch_and(static_cast<std::uint8_t>(~bits), std::memory_order_relaxed);
    }
    /**
     * Added in our engine implementation (sim_FallenTreeSleep): this tick and every one after it, until an input of
     * the entity changes, does nothing but note its number, so the task leaves the walk.
     */
    void SleepUntilInput() noexcept;
    /**
     * Added in our engine implementation (sim_FallenTreeSleep): an input of the entity changes. Cheap when awake.
     */
    void WakeIfAsleep() noexcept
    {
      if ((std::atomic_ref<std::uint8_t>(mShootersHint).load(std::memory_order_relaxed) & kHintAsleep) != 0u)
        [[unlikely]] {
        WakeFromSleep();
      }
    }
    void WakeFromSleep() noexcept;
    /**
     * Added in our engine implementation (sim_FallenTreeSleep): the tick that `mLastTickProcessed` would hold had the
     * task never slept.
     */
    [[nodiscard]] std::uint32_t LastTickProcessed() const noexcept;
#endif
    SSTIEntityVariableData mVarDat;
    VTransform mPendingTransform;
    float mPendingVelocityScale;
    std::uint32_t mLastTickProcessed; // while kHintAsleep is set: that tick less its walk's number (LastTickProcessed)
    std::uint32_t mTickCreated;
    PositionHistory* mPositionHistory;
    CColPrimitiveBase* CollisionExtents;
    CIntel* mIntelManager;
    std::int32_t mVizToFocusPlayer;
    std::int32_t mVizToAllies;
    CTextureScroller* mScroller;
    moho::math::AxisAlignedBox3f mAABox;
    fa::vector<Entity*> mAttachedEntities;
    SEntAttachInfo mAttachInfo;
    std::uint8_t RealtimeStatsEnabled; // per-entity realtime-stats accounting gate
    fa::string mUniqueName;
    EntitySetTemplate<Entity> mShooters;  // Entity:AddShooter/RemoveShooter ownership set
    LuaPlus::LuaObject mLuaPositionCache; // cached `Entity:GetPosition()` vector table
    // Changed in our engine implementation: the owners, the destroy flags and the replicated
    // block's health, layer and mesh, which most per-unit walks read, sit side by side.
    std::int32_t mVizToEnemies;
    std::int32_t mVizToNeutrals;
    SPhysBody* mPhysBody;
    RResId mResId; // serialized resource id
    Motor* mMotor;
  };

  /**
   * Defined here rather than in the class: the body reads `Entity::id_`,
   * which needs `Entity` complete.
   */
  template <class T>
  template <class Slot>
  Slot* EntitySetTemplate<T>::LowerBound(
    const Entity* const needle,
    Slot* first,
    Slot* const last
  ) noexcept
  {
    const std::uint32_t key = needle ? static_cast<std::uint32_t>(needle->id_) : 0u;
    std::ptrdiff_t count = last - first;
    while (count > 0) {
      const std::ptrdiff_t step = count / 2;
      const Entity* const candidate = first[step];
      const std::uint32_t candidateKey = candidate ? static_cast<std::uint32_t>(candidate->id_) : 0u;
      if (candidateKey < key) {
        first += step + 1;
        count -= step + 1;
      } else {
        count = step;
      }
    }
    return first;
  }

  /**
   * Publishes the `Entity:CreateProjectile(proj_bp, [ox,oy,oz], [dx,dy,dz])`
   * Lua binder.
   */
  CScrLuaInitForm* func_EntityCreateProjectile_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntityCreateProjectileL`.
   */
  int cfunc_EntityCreateProjectile(lua_State* luaContext);

  /**
   * Spawns one projectile from `(entity, projectileBlueprint[, offset][,dir])`
   * and returns the spawned projectile Lua object.
   */
  int cfunc_EntityCreateProjectileL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:CreateProjectileAtBone(projectile_blueprint, bone)`
   * Lua binder.
   */
  CScrLuaInitForm* func_EntityCreateProjectileAtBone_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntityCreateProjectileAtBoneL`.
   */
  int cfunc_EntityCreateProjectileAtBone(lua_State* luaContext);

  /**
   * Spawns one projectile from a resolved entity bone, applies randomized
   * launch speed, and returns the spawned projectile Lua object.
   */
  int cfunc_EntityCreateProjectileAtBoneL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:ShakeCamera(radius, max, min, duration)` Lua binder.
   */
  CScrLuaInitForm* func_EntityShakeCamera_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityShakeCameraL`.
   */
  int cfunc_EntityShakeCamera(lua_State* luaContext);

  /**
   * Resolves `(entity, radius, max, min, duration)` and enqueues one camera
   * shake request centered on the entity world position.
   */
  int cfunc_EntityShakeCameraL(LuaPlus::LuaState* state);

  /**
   * Publishes global Lua function `GetBlueprint(entity)`.
   */
  CScrLuaInitForm* func_GetBlueprintSim_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_GetBlueprintSimL`.
   */
  int cfunc_GetBlueprintSim(lua_State* luaContext);

  /**
   * Resolves one entity arg and pushes that entity blueprint Lua table.
   */
  int cfunc_GetBlueprintSimL(LuaPlus::LuaState* state);

  /**
   * Publishes the `GetAIBrain(self)` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetAIBrain_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetAIBrainL`.
   */
  int cfunc_EntityGetAIBrain(lua_State* luaContext);

  /**
   * Resolves one entity and returns owning army brain Lua object when present.
   */
  int cfunc_EntityGetAIBrainL(LuaPlus::LuaState* state);

  /**
   * Publishes the `blueprint = Entity:GetBlueprint()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetBlueprint_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetBlueprintL`.
   */
  int cfunc_EntityGetBlueprint(lua_State* luaContext);

  /**
   * Resolves one optional entity and pushes its blueprint Lua table or nil.
   */
  int cfunc_EntityGetBlueprintL(LuaPlus::LuaState* state);

  /**
   * Publishes `Entity:GetArmy()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetArmy_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetArmyL`.
   */
  int cfunc_EntityGetArmy(lua_State* luaContext);

  /**
   * Returns one-based army index for this entity, or `-1` when unowned.
   */
  int cfunc_EntityGetArmyL(LuaPlus::LuaState* state);

  /**
   * Publishes `Entity:GetBoneDirection(bone_name)` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetBoneDirection_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetBoneDirectionL`.
   */
  int cfunc_EntityGetBoneDirection(lua_State* luaContext);

  /**
   * Resolves one bone transform and returns its forward direction vector.
   */
  int cfunc_EntityGetBoneDirectionL(LuaPlus::LuaState* state);

  /**
   * Publishes `Entity:IsValidBone(nameOrIndex,allowNil=false)` Lua binder.
   */
  CScrLuaInitForm* func_EntityIsValidBone_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityIsValidBoneL`.
   */
  int cfunc_EntityIsValidBone(lua_State* luaContext);

  /**
   * Validates one bone identifier (name/index) and returns boolean validity.
   */
  int cfunc_EntityIsValidBoneL(LuaPlus::LuaState* state);

  /**
   * Publishes `Entity:GetBoneCount()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetBoneCount_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetBoneCountL`.
   */
  int cfunc_EntityGetBoneCount(lua_State* luaContext);

  /**
   * Resolves one entity arg and pushes skeleton bone count.
   */
  int cfunc_EntityGetBoneCountL(LuaPlus::LuaState* state);

  /**
   * Publishes `Entity:GetBoneName(i)` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetBoneName_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetBoneNameL`.
   */
  int cfunc_EntityGetBoneName(lua_State* luaContext);

  /**
   * Resolves one bone index and pushes its name or nil.
   */
  int cfunc_EntityGetBoneNameL(LuaPlus::LuaState* state);

  /**
   * Publishes `Entity:RequestRefreshUI()` Lua binder.
   */
  CScrLuaInitForm* func_EntityRequestRefreshUI_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityRequestRefreshUIL`.
   */
  int cfunc_EntityRequestRefreshUI(lua_State* luaContext);

  /**
   * Resolves one entity and marks it dirty for downstream UI refresh.
   */
  int cfunc_EntityRequestRefreshUIL(LuaPlus::LuaState* state);

  /**
   * Publishes `Entity:AttachBoneTo(selfbone, entity, bone)` Lua binder.
   */
  CScrLuaInitForm* func_EntityAttachBoneTo_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityAttachBoneToL`.
   */
  int cfunc_EntityAttachBoneTo(lua_State* luaContext);

  /**
   * Publishes the `Entity:SetParentOffset(vector)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetParentOffset_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetParentOffsetL`.
   */
  int cfunc_EntitySetParentOffset(lua_State* luaContext);

  /**
   * Rewrites relative attach position/orientation for an already-attached child.
   */
  int cfunc_EntitySetParentOffsetL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:DetachFrom([skipBallistic])` Lua binder.
   */
  CScrLuaInitForm* func_EntityDetachFrom_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityDetachFromL`.
   */
  int cfunc_EntityDetachFrom(lua_State* luaContext);

  /**
   * Detaches this entity from its current parent and pushes success boolean.
   */
  int cfunc_EntityDetachFromL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:GetParent()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetParent_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetParentL`.
   */
  int cfunc_EntityGetParent(lua_State* luaContext);

  /**
   * Pushes attached parent entity Lua object, or `self` when detached.
   */
  int cfunc_EntityGetParentL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:GetCollisionExtents()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetCollisionExtents_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetCollisionExtentsL`.
   */
  int cfunc_EntityGetCollisionExtents(lua_State* luaContext);

  /**
   * Publishes the `Entity:PlaySound(params)` Lua binder.
   */
  CScrLuaInitForm* func_EntityPlaySound_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityPlaySoundL`.
   */
  int cfunc_EntityPlaySound(lua_State* luaContext);

  /**
   * Resolves `(entity, soundParams)` and queues one entity-bound sound request.
   */
  int cfunc_EntityPlaySoundL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:SetAmbientSound(paramTableDetail,paramTableRumble)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetAmbientSound_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetAmbientSoundL`.
   */
  int cfunc_EntitySetAmbientSound(lua_State* luaContext);

  /**
   * Resolves optional detail/rumble sound params and updates entity ambient sound lanes.
   */
  int cfunc_EntitySetAmbientSoundL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:GetFractionComplete()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetFractionComplete_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetFractionCompleteL`.
   */
  int cfunc_EntityGetFractionComplete(lua_State* luaContext);

  /**
   * Resolves `self` and returns current build fraction as one Lua number.
   */
  int cfunc_EntityGetFractionCompleteL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:AdjustHealth(instigator, delta)` Lua binder.
   */
  CScrLuaInitForm* func_EntityAdjustHealth_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityAdjustHealthL`.
   */
  int cfunc_EntityAdjustHealth(lua_State* luaContext);

  /**
   * Resolves `(entity, [instigator], delta)`, logs the delta, and applies one
   * `Entity::AdjustHealth` dispatch.
   */
  int cfunc_EntityAdjustHealthL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:GetHealth()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetHealth_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetHealthL`.
   */
  int cfunc_EntityGetHealth(lua_State* luaContext);

  /**
   * Resolves `self` and returns current entity health as one Lua number.
   */
  int cfunc_EntityGetHealthL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:GetMaxHealth()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetMaxHealth_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetMaxHealthL`.
   */
  int cfunc_EntityGetMaxHealth(lua_State* luaContext);

  /**
   * Resolves `self` and returns current entity max-health as one Lua number.
   */
  int cfunc_EntityGetMaxHealthL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:SetHealth(instigator,health)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetHealth_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetHealthL`.
   */
  int cfunc_EntitySetHealth(lua_State* luaContext);

  /**
   * Resolves `(entity, [instigator], health)` and applies delta through one
   * `Entity::AdjustHealth` call.
   */
  int cfunc_EntitySetHealthL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:SetMaxHealth(maxhealth)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetMaxHealth_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetMaxHealthL`.
   */
  int cfunc_EntitySetMaxHealth(lua_State* luaContext);

  /**
   * Resolves `(entity, maxhealth)` and writes one new max-health value.
   */
  int cfunc_EntitySetMaxHealthL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:SetVizToFocusPlayer(type)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetVizToFocusPlayer_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetVizToFocusPlayerL`.
   */
  int cfunc_EntitySetVizToFocusPlayer(lua_State* luaContext);

  /**
   * Resolves `(entity, visibilityMode)` and applies `Entity::SetVizToFocusPlayer`.
   */
  int cfunc_EntitySetVizToFocusPlayerL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:SetVizToEnemies(type)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetVizToEnemies_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetVizToEnemiesL`.
   */
  int cfunc_EntitySetVizToEnemies(lua_State* luaContext);

  /**
   * Resolves `(entity, visibilityMode)` and applies `Entity::SetVizToEnemies`.
   */
  int cfunc_EntitySetVizToEnemiesL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:SetVizToAllies(type)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetVizToAllies_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetVizToAlliesL`.
   */
  int cfunc_EntitySetVizToAllies(lua_State* luaContext);

  /**
   * Resolves `(entity, visibilityMode)` and applies `Entity::SetVizToAllies`.
   */
  int cfunc_EntitySetVizToAlliesL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:SetVizToNeutrals(type)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetVizToNeutrals_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetVizToNeutralsL`.
   */
  int cfunc_EntitySetVizToNeutrals(lua_State* luaContext);

  /**
   * Resolves `(entity, visibilityMode)` and applies `Entity::SetVizToNeutrals`.
   */
  int cfunc_EntitySetVizToNeutralsL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:GetEntityId()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetEntityId_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetEntityIdL`.
   */
  int cfunc_EntityGetEntityId(lua_State* luaContext);

  /**
   * Resolves `self` and pushes the numeric entity id as a Lua string.
   */
  int cfunc_EntityGetEntityIdL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:DetachAll(bone,[skipBallistic])` Lua binder.
   */
  CScrLuaInitForm* func_EntityDetachAll_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityDetachAllL`.
   */
  int cfunc_EntityDetachAll(lua_State* luaContext);

  /**
   * Detaches every child attached on one parent-bone lane and returns `self`.
   */
  int cfunc_EntityDetachAllL(LuaPlus::LuaState* state);

  /**
   * Validates `Entity:AttachBoneTo(selfbone, entity, bone)`, resolves child and parent entities with bone indices, and
   * dispatches one typed `AttachTo` operation.
   */
  int cfunc_EntityAttachBoneToL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:SetCollisionShape(...)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetCollisionShape_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetCollisionShapeL`.
   */
  int cfunc_EntitySetCollisionShape(lua_State* luaContext);

  /**
   * Applies collision-shape runtime override (`None`/`Box`/`Sphere`) from Lua args.
   */
  int cfunc_EntitySetCollisionShapeL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:ReachedMaxShooters()` Lua binder.
   */
  CScrLuaInitForm* func_EntityReachedMaxShooters_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntityReachedMaxShootersL`.
   */
  int cfunc_EntityReachedMaxShooters(lua_State* luaContext);

  /**
   * Returns whether the current shooter count has reached the blueprint cap.
   */
  int cfunc_EntityReachedMaxShootersL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:GetOrientation()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetOrientation_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetOrientationL`.
   */
  int cfunc_EntityGetOrientation(lua_State* luaContext);

  /**
   * Pushes the entity world orientation quaternion as one Lua object.
   */
  int cfunc_EntityGetOrientationL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:GetHeading()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetHeading_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetHeadingL`.
   */
  int cfunc_EntityGetHeading(lua_State* luaContext);

  /**
   * Computes one yaw heading from the entity world orientation quaternion.
   */
  int cfunc_EntityGetHeadingL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:GetScale()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetScale_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetScaleL`.
   */
  int cfunc_EntityGetScale(lua_State* luaContext);

  /**
   * Pushes the current draw scale as `(sx, sy, sz)`.
   */
  int cfunc_EntityGetScaleL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:Destroy()` Lua binder.
   */
  CScrLuaInitForm* func_EntityDestroy_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityDestroyL`.
   */
  int cfunc_EntityDestroy(lua_State* luaContext);

  /**
   * Resolves optional entity arg, logs script-side destroy request, and queues
   * entity destruction when present.
   */
  int cfunc_EntityDestroyL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:BeenDestroyed()` Lua binder.
   */
  CScrLuaInitForm* func_EntityBeenDestroyed_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityBeenDestroyedL`.
   */
  int cfunc_EntityBeenDestroyed(lua_State* luaContext);

  /**
   * Returns `true` when the entity handle is nil/invalid or destroy-queued.
   */
  int cfunc_EntityBeenDestroyedL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:Kill(instigator, type, excessDamageRatio)` Lua
   * binder.
   */
  CScrLuaInitForm* func_EntityKill_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityKillL`.
   */
  int cfunc_EntityKill(lua_State* luaContext);

  /**
   * Resolves `(self, [instigator], [killType], [excessDamageRatio])`, dispatches
   * `Entity::Kill`, and updates realtime kill stat lanes for army reporting.
   */
  int cfunc_EntityKillL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:AddLocalImpulse(...)` Lua binder.
   */
  CScrLuaInitForm* func_EntityAddLocalImpulse_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityAddLocalImpulseL`.
   */
  int cfunc_EntityAddLocalImpulse(lua_State* luaContext);

  /**
   * Converts local impulse+point into world space and applies it to entity
   * physics body state when present.
   */
  int cfunc_EntityAddLocalImpulseL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:AddWorldImpulse(...)` Lua binder.
   */
  CScrLuaInitForm* func_EntityAddWorldImpulse_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityAddWorldImpulseL`.
   */
  int cfunc_EntityAddWorldImpulse(lua_State* luaContext);

  /**
   * Applies one world-space impulse at one world-space point to entity physics
   * body state when present.
   */
  int cfunc_EntityAddWorldImpulseL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:SetMesh(meshBp, keepActor)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetMesh_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetMeshL`.
   */
  int cfunc_EntitySetMesh(lua_State* luaContext);

  /**
   * Resolves mesh id + keep-actor flag and dispatches to `Entity::SetMesh`.
   */
  int cfunc_EntitySetMeshL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:SetDrawScale(size)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetDrawScale_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetDrawScaleL`.
   */
  int cfunc_EntitySetDrawScale(lua_State* luaContext);

  /**
   * Resolves `(entity, size)`, updates uniform draw scale, and requeues the
   * entity in the sim coord-update list.
   */
  int cfunc_EntitySetDrawScaleL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:SetScale(s)` / `Entity:SetScale(sx,sy,sz)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetScale_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetScaleL`.
   */
  int cfunc_EntitySetScale(lua_State* luaContext);

  /**
   * Applies non-uniform draw scale override and returns `self`.
   */
  int cfunc_EntitySetScaleL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:AddManualScroller(scrollSpeed1, scrollSpeed2)` Lua
   * binder.
   */
  CScrLuaInitForm* func_EntityAddManualScroller_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntityAddManualScrollerL`.
   */
  int cfunc_EntityAddManualScroller(lua_State* luaContext);

  /**
   * Installs one manual texture-scroller definition on the entity and keeps
   * Lua stack shape compatible with original callback lane.
   */
  int cfunc_EntityAddManualScrollerL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:AddThreadScroller(sideDist, scrollMult)` Lua binder.
   */
  CScrLuaInitForm* func_EntityAddThreadScroller_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntityAddThreadScrollerL`.
   */
  int cfunc_EntityAddThreadScroller(lua_State* luaContext);

  /**
   * Installs one threaded texture-scroller definition on the entity.
   */
  int cfunc_EntityAddThreadScrollerL(LuaPlus::LuaState* state);

  /**
   * Publishes the eight-parameter ping-pong scroller Lua binder.
   */
  CScrLuaInitForm* func_EntityAddPingPongScroller_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntityAddPingPongScrollerL`.
   */
  int cfunc_EntityAddPingPongScroller(lua_State* luaContext);

  /**
   * Installs one ping-pong texture-scroller definition on the entity.
   */
  int cfunc_EntityAddPingPongScrollerL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:RemoveScroller()` Lua binder.
   */
  CScrLuaInitForm* func_EntityRemoveScroller_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityRemoveScrollerL`.
   */
  int cfunc_EntityRemoveScroller(lua_State* luaContext);

  /**
   * Replaces entity scroller state with one neutral/no-op definition.
   */
  int cfunc_EntityRemoveScrollerL(LuaPlus::LuaState* state);

  /**
   * Resolves one Lua bone identifier (integer index, string name, or optional
   * nil lane) into one validated entity bone index.
   */
  int ENTSCR_ResolveBoneIndex(Entity* entity, LuaPlus::LuaStackObject& boneIdentifier, bool allowNilAndSpecialIndices);

  /**
   * `SEntAttachInfo`'s weak link to its parent needs `Entity` complete: linking
   * and decoding are the casts to and from the entity's `WeakObject`.
   */
  inline SEntAttachInfo::SEntAttachInfo(
    Entity* const parent,
    const std::int32_t childBoneIndex,
    const std::int32_t parentBoneIndex,
    const VTransform& relativeTransform
  ) noexcept
    : mAttachTargetWeak(parent)
    , mParentBoneIndex(parentBoneIndex)
    , mChildBoneIndex(childBoneIndex)
    , mRelativeTransform(relativeTransform)
  {}

  inline Entity* SEntAttachInfo::GetAttachTargetEntity() const noexcept
  {
    return TargetWeakLink().GetObjectPtr();
  }
  // id_ sits right behind the 8-byte dirty-list node base.

  /**
   * Metatable factory for `Entity`. Declared beside the type so every
   * translation unit naming `CScrLuaMetatableFactory<Entity>` uses this
   * specialization rather than instantiating the primary template.
   */
  template <>
  class CScrLuaMetatableFactory<Entity> final : public CScrLuaObjectFactory
  {
  public:
    static CScrLuaMetatableFactory& Instance();

  protected:
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    CScrLuaMetatableFactory();
    static CScrLuaMetatableFactory sInstance;
  };
} // namespace moho
