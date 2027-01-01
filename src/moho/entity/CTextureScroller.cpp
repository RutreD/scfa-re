// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/entity/CTextureScroller.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "legacy/math/X87Math.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/utils/Global.h"
#include "moho/entity/Entity.h"
#include "moho/render/camera/VTransform.h"
#include "moho/ui/EScrollTypeTypeInfo.h"
#include "scfa/core/reflection/NewObjectRef.h"

namespace
{
  // Forward declaration: defined further down in this namespace; used by
  // SScrollerSerializer::Init() below.

  [[nodiscard]] scfa::RRef MakeTextureScrollerRef(
    moho::CTextureScroller* const object
  ) noexcept
  {
    scfa::RRef ref{};
    ref.mObj = object;
    ref.mType = moho::CTextureScroller::StaticGetClass();
    return ref;
  }

  /**
   * Allocates one `CTextureScroller` and returns a typed reflected reference.
   */
  scfa::RRef NewTextureScrollerRef()
  {
    return scfa::NewObjectRef<moho::CTextureScroller>(nullptr);
  }

  /**
   * Placement-constructs one `CTextureScroller` in caller-provided storage and
   * returns a typed reflected reference.
   */
  scfa::RRef CtrTextureScrollerRef(
    void* const objectPtr
  )
  {
    auto* const object = static_cast<moho::CTextureScroller*>(objectPtr);
    if (object != nullptr) {
      new (object) moho::CTextureScroller(nullptr);
    }
    return MakeTextureScrollerRef(object);
  }

  /**
   * Releases storage for one `CTextureScroller` object pointer.
   */
  void DeleteTextureScrollerObject(
    void* const objectPtr
  )
  {
    if (objectPtr != nullptr) {
      operator delete(objectPtr);
    }
  }

  /**
   * No-op destruct callback lane used by legacy texture-scroller type-info.
   */
  void DestructTextureScrollerObject(
    void* const
  )
  {}

  // The local AssignTextureScrollerTypeLifecycleCallbacks duplicate that
  // carried this false citation has been removed; Init calls the shared helper
  // directly with the four callbacks below.

} // namespace

namespace moho
{
  scfa::RType* SScroller::sType = nullptr;
  scfa::RType* CTextureScroller::sType = nullptr;

  /**
   * Returns cached reflected type metadata for `CTextureScroller`,
   * resolving it through RTTI lookup on first use.
   */
  scfa::RType* CTextureScroller::StaticGetClass()
  {
    scfa::RType* type = sType;
    if (!type) {
      type = scfa::LookupRType(typeid(CTextureScroller));
      sType = type;
    }

    return type;
  }

  CTextureScrollerTypeInfo::CTextureScrollerTypeInfo()
  {
    scfa::PreRegisterRType(typeid(CTextureScroller), this);
  }

  const char* CTextureScrollerTypeInfo::GetName() const
  {
    return "CTextureScroller";
  }

  void CTextureScrollerTypeInfo::Init()
  {
    size_ = sizeof(CTextureScroller);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this, &NewTextureScrollerRef, &CtrTextureScrollerRef, &DeleteTextureScrollerObject, &DestructTextureScrollerObject
    );
    scfa::RType::Init();
    Finish();
  }

  /**
   * Seeds one scroller payload with mode `None`, zero timing/scroll lanes,
   * and unit scale factors for both UV channels.
   */
  SScroller::SScroller() noexcept
    : mType(SCROLLTYPE_None)
    , mPingSpeed1(0.0f)
    , mPongSpeed1(0.0f)
    , mPingSpeed2(0.0f)
    , mPongSpeed2(0.0f)
    , mScroll1{0.0f, 0.0f}
    , mScroll2{0.0f, 0.0f}
    , mSideDist(1.0f)
    , mScrollMult(1.0f)
  {}

  /**
   * Binds one owning entity pointer and seeds one default "none" scroller
   * payload with zero direction/speed lanes.
   */
  CTextureScroller::CTextureScroller(
    Entity* const owner
  )
    : mEntity(owner)
  {
    mDir[0] = 0u;
    mDir[1] = 0u;
    mSpeed[0] = 0;
    mSpeed[1] = 0;
  }

  /**
   * Copies one scroller payload in, then applies the mode's reset: `None` snaps the owner's scroll lanes together,
   * `PingPong` clears its direction flags and phase countdowns.
   */
  void CTextureScroller::SetScroller(
    const SScroller& scroller
  ) noexcept
  {
    mScroller = scroller;

    if (mScroller.mType == SCROLLTYPE_None) {
      mEntity->StopScroll();
      return;
    }

    if (mScroller.mType == SCROLLTYPE_PingPong) {
      mDir[0] = 0u;
      mDir[1] = 0u;
      mSpeed[0] = 0;
      mSpeed[1] = 0;
    }
  }

  /**
   * Advances one texture-scroll lane according to configured mode:
   * ping-pong stepping, manual UV drift, or motion-derived UV projection.
   */
  void SCROLL_Advance(
    const SScroller& scroller,
    const VTransform& curTransform,
    const VTransform& lastTransform,
    SScrollState& state
  )
  {
    switch (scroller.mType) {
    case SCROLLTYPE_PingPong: {
      bool changed = false;

      for (std::int32_t axis = 0; axis < 2; ++axis) {
        --state.mSpeed[axis];
        if (state.mSpeed[axis] > 0) {
          continue;
        }

        changed = true;
        const bool wasForward = state.mDir[axis] != 0u;
        state.mDir[axis] = static_cast<std::uint8_t>(!wasForward);

        float phaseDuration = 0.0f;
        if (axis == 0) {
          phaseDuration = wasForward ? scroller.mPongSpeed1 : scroller.mPingSpeed1;
        } else {
          phaseDuration = wasForward ? scroller.mPongSpeed2 : scroller.mPingSpeed2;
        }

        state.mSpeed[axis] = fa::FloorToIntX87(phaseDuration * 10.0f);
      }

      if (!changed) {
        return;
      }

      const float scrollX = (state.mDir[0] != 0u) ? scroller.mScroll1.x : scroller.mScroll2.x;
      const float scrollY = (state.mDir[1] != 0u) ? scroller.mScroll1.y : scroller.mScroll2.y;
      state.mBeatStart.x = scrollX;
      state.mBeatStart.y = scrollY;
      state.mBeatEnd.x = scrollX;
      state.mBeatEnd.y = scrollY;
      return;
    }

    case SCROLLTYPE_Manual: {
      const float currentX = state.mBeatEnd.x;
      const float currentY = state.mBeatEnd.y;
      state.mBeatStart.x = currentX;
      state.mBeatStart.y = currentY;
      state.mBeatEnd.x = currentX + scroller.mPingSpeed1;
      state.mBeatEnd.y = currentY + scroller.mPongSpeed1;
      return;
    }

    case SCROLLTYPE_MotionDerived: {
      const bool positionChanged = curTransform.pos_ != lastTransform.pos_;
      if (!positionChanged && curTransform.orient_ == lastTransform.orient_) {
        return;
      }

      const auto& cur = curTransform.orient_;
      const auto& last = lastTransform.orient_;
      const float offset = scroller.mSideDist;

      // Column 0 of the rotation matrix - the local X axis - scalar-first:
      // (1-2(y*y+z*z), 2(xy+wz), 2(xz-wy)). The previous spelling had every
      // lane rotated one place, leaving a `w*w` diagonal term behind.
      const float curAxisX = 1.0f - (((cur.z * cur.z) + (cur.y * cur.y)) * 2.0f);
      const float curAxisY = ((cur.y * cur.x) + (cur.z * cur.w)) * 2.0f;
      const float curAxisZ = ((cur.z * cur.x) - (cur.y * cur.w)) * 2.0f;

      const float lastAxisX = 1.0f - (((last.z * last.z) + (last.y * last.y)) * 2.0f);
      const float lastAxisY = ((last.z * last.w) + (last.y * last.x)) * 2.0f;
      const float lastAxisZ = ((last.z * last.x) - (last.y * last.w)) * 2.0f;

      const float leadDeltaX =
        (curTransform.pos_.x + (curAxisX * offset)) - (lastTransform.pos_.x + (lastAxisX * offset));
      const float leadDeltaY =
        (curTransform.pos_.y + (curAxisY * offset)) - (lastTransform.pos_.y + (lastAxisY * offset));
      const float leadDeltaZ =
        (curTransform.pos_.z + (curAxisZ * offset)) - (lastTransform.pos_.z + (lastAxisZ * offset));

      const float trailDeltaX =
        (curTransform.pos_.x - (curAxisX * offset)) - (lastTransform.pos_.x - (lastAxisX * offset));
      const float trailDeltaY =
        (curTransform.pos_.y - (curAxisY * offset)) - (lastTransform.pos_.y - (lastAxisY * offset));
      const float trailDeltaZ =
        (curTransform.pos_.z - (curAxisZ * offset)) - (lastTransform.pos_.z - (lastAxisZ * offset));

      const float avgBasisX =
        ((((cur.z * cur.x) + (cur.w * cur.y)) * 2.0f) + (((last.z * last.x) + (last.w * last.y)) * 2.0f)) * 0.5f;
      const float avgBasisY = ((1.0f - (((cur.x * cur.x) + (cur.y * cur.y)) * 2.0f)) +
                               (1.0f - (((last.x * last.x) + (last.y * last.y)) * 2.0f))) *
        0.5f;
      const float avgBasisZ =
        ((((cur.y * cur.z) - (cur.w * cur.x)) * 2.0f) + (((last.y * last.z) - (last.w * last.x)) * 2.0f)) * 0.5f;

      const float scrollScale = scroller.mScrollMult;
      const float scrollDeltaX =
        ((avgBasisY * leadDeltaZ) + (avgBasisZ * leadDeltaY) + (avgBasisX * leadDeltaX)) * scrollScale;
      const float scrollDeltaY =
        ((avgBasisX * trailDeltaX) + (avgBasisY * trailDeltaZ) + (avgBasisZ * trailDeltaY)) * scrollScale;

      // Orientation-only motion can move the two tread contact points even
      // when the chassis center is fixed. Keep the old no-motion behavior if
      // that projection is zero (including q/-q) or cannot be used.
      if (
        !positionChanged &&
        ((!std::isfinite(scrollDeltaX) || !std::isfinite(scrollDeltaY)) ||
         (scrollDeltaX == 0.0f && scrollDeltaY == 0.0f))
      ) {
        return;
      }

      const float currentX = state.mBeatEnd.x;
      const float currentY = state.mBeatEnd.y;
      state.mBeatStart.x = currentX;
      state.mBeatStart.y = currentY;
      state.mBeatEnd.x = currentX + scrollDeltaX;
      state.mBeatEnd.y = currentY + scrollDeltaY;
      return;
    }

    default:
      return;
    }
  }

  /**
   * Runs `SCROLL_Advance` on this scroller and its entity.
   */
  void CTextureScroller::Tick()
  {
    if (mEntity == nullptr) {
      return;
    }

    SSTIEntityVariableData& entityData = mEntity->mVarDat;
    if (
      mScroller.mType == SCROLLTYPE_MotionDerived &&
      !(entityData.mCurTransform.pos_ != entityData.mLastTransform.pos_) &&
      entityData.mCurTransform.orient_ == entityData.mLastTransform.orient_
    ) {
      return; // as SCROLL_Advance does: most of them stand still
    }
    SScrollState state{
      {mDir[0], mDir[1]}, {mSpeed[0], mSpeed[1]}, entityData.mScrollBeatStart, entityData.mScrollBeatEnd
    };
    [[clang::always_inline]] SCROLL_Advance(mScroller, entityData.mCurTransform, entityData.mLastTransform, state);
    mDir[0] = state.mDir[0];
    mDir[1] = state.mDir[1];
    mSpeed[0] = state.mSpeed[0];
    mSpeed[1] = state.mSpeed[1];
    entityData.mScrollBeatStart = state.mBeatStart;
    entityData.mScrollBeatEnd = state.mBeatEnd;
  }

  /**
   * Deserializes owner entity pointer, scroller configuration payload, then
   * reads direction/speed lanes.
   */
  void CTextureScroller::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef nullOwner{};

    (void)archive->ReadPointer(&mEntity, &nullOwner);

    // A reflected object of its own.
    archive->Read(scfa::RTypeOf<SScroller>(), &mScroller, nullOwner);

    bool dir0 = false;
    bool dir1 = false;
    archive->ReadBool(&dir0);
    archive->ReadBool(&dir1);
    mDir[0] = static_cast<std::uint8_t>(dir0 ? 1u : 0u);
    mDir[1] = static_cast<std::uint8_t>(dir1 ? 1u : 0u);

    archive->ReadInt(&mSpeed[0]);
    archive->ReadInt(&mSpeed[1]);
  }

  // `DeserializeCTextureScrollerSerializerCallback` below (wired into
  // `CTextureScrollerSerializer`'s ctor) already forwards into
  // `CTextureScroller::MemberDeserialize` and is the real body.

  /**
   * Serializes owner entity pointer, scroller configuration payload, then
   * emits direction/speed lanes.
   */
  void CTextureScroller::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef nullOwner{};

    archive->WritePointer<moho::Entity>(mEntity, scfa::TrackedPointerState::Unowned, nullOwner);

    // A reflected object of its own.
    archive->Write(scfa::RTypeOf<SScroller>(), &mScroller, nullOwner);

    archive->WriteBool(mDir[0] != 0u);
    archive->WriteBool(mDir[1] != 0u);
    archive->WriteInt(mSpeed[0]);
    archive->WriteInt(mSpeed[1]);
  }

  // `SerializeCTextureScrollerSerializerCallback` below (wired into
  // `CTextureScrollerSerializer`'s ctor) already forwards into
  // `CTextureScroller::MemberSerialize` and is the real body.
} // namespace moho

namespace
{
  // Forward declarations: CTextureScrollerSerializer's constructor binds
  // these as its load/save callback pointers; bodies defined below.

} // namespace

namespace
{
  [[nodiscard]] moho::CTextureScrollerTypeInfo* AcquireCTextureScrollerTypeInfo()
  {
    static moho::CTextureScrollerTypeInfo sInstance;
    return &sInstance;
  }

} // namespace

namespace moho
{
  /**
   * Constructs the startup-owned `CTextureScrollerTypeInfo` singleton and installs process-exit cleanup. Dispatched
   * from `.CRT$XCL` (`__xc_a`), matching the guarded-singleton idiom used throughout this reflection family.
   */
  void register_CTextureScrollerTypeInfo()
  {
    (void)AcquireCTextureScrollerTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run this descriptor registration ahead of every
// consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CTextureScrollerTypeInfo_6b8f21,
  moho::register_CTextureScrollerTypeInfo
)

namespace moho
{
  struct CTextureScrollerSerializer : scfa::SerSaveLoadHelper<CTextureScroller>
  {};
} // namespace moho

namespace
{
  moho::CTextureScrollerSerializer gCTextureScrollerSerializer;
} // namespace

namespace moho
{
  /**
   * Deserializes one `SScroller` payload by loading its reflected
   * `EScrollType` lane followed by all ten float lanes in binary order.
   */
  void SScroller::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::EScrollType>(), &mType, ownerRef);
    archive->ReadFloat(&mPingSpeed1);
    archive->ReadFloat(&mPongSpeed1);
    archive->ReadFloat(&mPingSpeed2);
    archive->ReadFloat(&mPongSpeed2);
    archive->ReadFloat(&mScroll1.x);
    archive->ReadFloat(&mScroll1.y);
    archive->ReadFloat(&mScroll2.x);
    archive->ReadFloat(&mScroll2.y);
    archive->ReadFloat(&mSideDist);
    archive->ReadFloat(&mScrollMult);
  }

  /**
   * Serializes one `SScroller` payload by writing its reflected
   * `EScrollType` lane followed by all ten float lanes in binary order.
   */
  void SScroller::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::EScrollType>(), &mType, ownerRef);
    archive->WriteFloat(mPingSpeed1);
    archive->WriteFloat(mPongSpeed1);
    archive->WriteFloat(mPingSpeed2);
    archive->WriteFloat(mPongSpeed2);
    archive->WriteFloat(mScroll1.x);
    archive->WriteFloat(mScroll1.y);
    archive->WriteFloat(mScroll2.x);
    archive->WriteFloat(mScroll2.y);
    archive->WriteFloat(mSideDist);
    archive->WriteFloat(mScrollMult);
  }
} // namespace moho

namespace moho
{
  struct SScrollerSerializer : scfa::SerSaveLoadHelper<SScroller>
  {};
} // namespace moho

namespace
{
  moho::SScrollerSerializer gSScrollerSerializer;
} // namespace
