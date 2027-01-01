// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/PoseTracker.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <typeinfo>
#include <utility>
#include <cstring>
#include <mutex>

#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "moho/animation/CAnimationManipulator.h"
#include "moho/resource/RScaResource.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/animation/PoseJobs.h"
#include "moho/entity/Entity.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/render/camera/VTransform.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/unit/core/Unit.h"
#include "remote/VisibilityOracle.h"
#include "remote/wire/SessionTables.h"

// Added in our engine implementation, server mode: see PoseTracker.h.

namespace scfa::remote
{
  namespace
  {
    [[nodiscard]] CPoseTracker::SRawBone RawBone(
      const moho::CAniPoseBone& bone
    ) noexcept
    {
      CPoseTracker::SRawBone raw{};
      std::memcpy(raw.transform, &bone.mLocalTransform, sizeof(raw.transform));
      raw.flags = static_cast<std::uint32_t>(bone.mVisible) | (static_cast<std::uint32_t>(bone.mSkipNextInterp) << 8u);
      return raw;
    }

    [[nodiscard]] wire::SPoseBone ReadBone(
      const moho::CAniPoseBone& bone
    )
    {
      const moho::VTransform& local = bone.mLocalTransform;
      const float position[3] = {local.pos_.x, local.pos_.y, local.pos_.z};
      const float rotation[4] = {local.orient_.x, local.orient_.y, local.orient_.z, local.orient_.w};
      return wire::QuantizeBone(position, rotation, bone.mVisible != 0u, bone.mSkipNextInterp != 0u);
    }

    /**
     * Whether a client holding `held` should get `now`: moved by `kMoveSteps` quantiser steps (about M0.3's tolerance:
     * 0.001 in position, 0.0001 in a quaternion component), or other flags.
     */
    [[nodiscard]] bool Moved(
      const wire::SPoseBone& held,
      const wire::SPoseBone& now
    ) noexcept
    {
      constexpr std::int64_t kMoveSteps = 2;
      for (std::size_t i = 0; i < 3; ++i) {
        if (std::llabs(static_cast<std::int64_t>(now.position[i]) - held.position[i]) >= kMoveSteps) {
          return true;
        }
      }
      for (std::size_t i = 0; i < 4; ++i) {
        if (std::llabs(static_cast<std::int64_t>(now.rotation[i]) - held.rotation[i]) >= kMoveSteps) {
          return true;
        }
      }
      return now.visible != held.visible || now.skipInterp != held.skipInterp;
    }

    /**
     * `now - held`, component by component; the flags are `now`'s.
     */
    [[nodiscard]] wire::SPoseBone Difference(
      const wire::SPoseBone& held,
      const wire::SPoseBone& now
    ) noexcept
    {
      wire::SPoseBone out;
      for (std::size_t i = 0; i < 3; ++i) {
        out.position[i] = now.position[i] - held.position[i];
      }
      for (std::size_t i = 0; i < 4; ++i) {
        out.rotation[i] = now.rotation[i] - held.rotation[i];
      }
      out.visible = now.visible;
      out.skipInterp = now.skipInterp;
      return out;
    }
  } // namespace

  namespace
  {
    CPoseTracker* sHookTracker = nullptr; // `InstallHook`'s

    /**
     * `track` for a client told of it at `beat`: the same playback, within half a step of the wire's time, with its
     * clock started now. Since when the server plays it would tell more than the pose does: a building's animation
     * plays since the beat it was finished. A ramp can't start in its middle, so a track that is still ramping keeps
     * its origin, less than `kTrackRampBeats` ago.
     */
    [[nodiscard]] wire::SPoseTrack ClockedAt(
      const CPoseTracker::STrack& track,
      const std::uint32_t beat
    ) noexcept
    {
      wire::SPoseTrack out = track.sent;
      const std::uint32_t beats = beat - track.originBeat;
      if (out.ramp != 0.0f && beats < kTrackRampBeats) {
        out.beatsAgo = beats;
        return out;
      }
      out.time = TrackTimeAt(out.time, out.step, out.ramp, beats, out.looping, track.binding.duration);
      out.step += out.ramp * static_cast<float>(kTrackRampBeats);
      out.ramp = 0.0f;
      wire::QuantizeTrackTiming(out);
      return out;
    }
  } // namespace

  CPoseTracker::~CPoseTracker()
  {
    if (mHooked && sHookTracker == this) {
      moho::gAniPoseUpdatedHook = nullptr;
      sHookTracker = nullptr;
    }
  }

  void CPoseTracker::InstallHook()
  {
    sHookTracker = this;
    mHooked = true;
    moho::gAniPoseUpdatedHook = &OnPoseUpdated;
  }

  void CPoseTracker::OnPoseUpdated(
    const moho::CAniActor& actor
  )
  {
    // On a pose job's thread (or the sim thread), during the tick: the index doesn't change then, and each actor's
    // update runs once a tick, so only this unit's hook state (and one slot of the marked list) is written here.
    CPoseTracker* const tracker = sHookTracker;
    if (tracker == nullptr) {
      return;
    }
    const auto found = tracker->mByActor.find(&actor);
    if (found == tracker->mByActor.end()) {
      return; // a unit `Refresh` hasn't read whole yet
    }
    SHookState& state = *found->second;
    const moho::CAniPose* const pose = actor.mPose.get();
    if (pose == nullptr || pose->mBones.size() != state.raw.size() || pose->mSkeleton.get() != state.skeleton) {
      return; // something else changed: the sweep reads it the slow way
    }
    // Quantised and tested here, while the bones are in this thread's cache: a marked bone is one that goes.
    bool marked = false;
    std::size_t index = 0;
    for (const moho::CAniPoseBone& bone : pose->mBones) {
      const SRawBone raw = RawBone(bone);
      if (std::memcmp(&raw, &state.raw[index], sizeof(SRawBone)) != 0) {
        state.raw[index] = raw;
        const wire::SPoseBone now = ReadBone(bone);
        const std::uint64_t bit = std::uint64_t{1} << (index & 63u);
        if (Moved(state.mirror[index], now)) {
          state.pending[index] = now;
          state.dirty[index >> 6u] |= bit;
          marked = true;
        } else if ((state.dirty[index >> 6u] & bit) != 0u) {
          state.pending[index] = now; // marked earlier this beat: the newest value goes
        }
      }
      ++index;
    }
    if (marked && !state.queued && state.owner != nullptr) {
      state.queued = true;
      const std::size_t slot = tracker->mMarkedCount.fetch_add(1u, std::memory_order_relaxed);
      if (slot < tracker->mMarked.size()) {
        tracker->mMarked[slot] = state.owner;
      } else {
        state.queued = false; // no room (can't happen: a unit is listed once): the marks wait for its next listing
      }
    }
  }

  void CPoseTracker::Unindex(
    SUnit& unit
  )
  {
    if (unit.hook == nullptr || unit.hook->indexedUnder == nullptr) {
      return;
    }
    if (
      const auto found = mByActor.find(unit.hook->indexedUnder);
      found != mByActor.end() && found->second == unit.hook.get()
    ) {
      mByActor.erase(found);
    }
    unit.hook->indexedUnder = nullptr;
  }

  void CPoseTracker::TakeMarks(
    SUnit& unit
  )
  {
    // #118: the hook quantised the marked bones and found them moved: their values only move over (no bone is read).
    SHookState& state = *unit.hook;
    state.queued = false;
    for (std::size_t word = 0; word < state.dirty.size(); ++word) {
      std::uint64_t bits = std::exchange(state.dirty[word], 0u);
      while (bits != 0u) {
        const std::size_t index = word * 64u + static_cast<std::size_t>(std::countr_zero(bits));
        bits &= bits - 1u;
        const wire::SPoseBone& now = state.pending[index];
        unit.differences.push_back(Difference(unit.sent[index], now));
        unit.sent[index] = now;
        state.mirror[index] = now;
        unit.changed.push_back(static_cast<std::uint16_t>(index));
      }
    }
  }

  void CPoseTracker::ReadWhole(
    SUnit& unit,
    const moho::CAniPose& pose
  )
  {
    SHookState& state = *unit.hook;
    const std::size_t bones = pose.mBones.size();
    const void* const skeleton = pose.mSkeleton.get();
    unit.skeleton = skeleton;
    unit.reset = true;
    unit.sent.clear();
    unit.sent.reserve(bones);
    state.raw.clear();
    state.raw.reserve(bones);
    for (const moho::CAniPoseBone& bone : pose.mBones) {
      unit.sent.push_back(ReadBone(bone));
      state.raw.push_back(RawBone(bone));
    }
    state.dirty.assign((bones + 63u) / 64u, 0u);
    state.mirror = unit.sent;
    state.pending.resize(bones);
    state.skeleton = skeleton;
    state.queued = false;
    unit.covered.clear(); // plan WP8.5: `ReadUnitTracks` sizes it for a unit it reads
  }

  void CPoseTracker::ReadUnit(
    SUnit& unit
  )
  {
    // The actor's current pose, not the unit's published one: a server keeps no client handles, so that one is null
    // for most units (`POSE_HoldClientHandles`), and the actor's poses are recycled in place (`sim_RecyclePose`), the
    // current one swapping objects from tick to tick. A new skeleton (`Unit::SetMesh`) is told by the skeleton itself.
    moho::CAniActor* const actor = unit.unit != nullptr ? unit.unit->AniActor : nullptr;
    unit.actor = actor; // `Unit::SetMesh` makes a new actor
    const moho::CAniPose* pose = nullptr;
    if (actor != nullptr) {
      moho::POSE_WaitFor(actor); // the beat's pose jobs (sim_ParallelPose), as `GetPoseShared` does, with no count
      pose = actor->mPose.get();
    }
    if (pose == nullptr) {
      unit.reset = !unit.sent.empty() || unit.skeleton != nullptr; // the clients drop theirs
      unit.sent.clear();
      unit.skeleton = nullptr;
      return;
    }
    if (unit.hook == nullptr) {
      unit.hook = std::make_unique<SHookState>();
    }
    SHookState& state = *unit.hook;
    const std::size_t bones = pose->mBones.size();
    const void* const skeleton = pose->mSkeleton.get();
    if (skeleton != unit.skeleton || bones != unit.sent.size()) {
      ReadWhole(unit, *pose); // new, or another skeleton: every bone, whole
      return;
    }
    std::size_t index = 0;
    for (const moho::CAniPoseBone& bone : pose->mBones) {
      // Bit for bit as last read: nothing to quantise (most bones of most units, most beats).
      const SRawBone raw = RawBone(bone);
      if (std::memcmp(&raw, &state.raw[index], sizeof(SRawBone)) == 0) {
        ++index;
        continue;
      }
      state.raw[index] = raw;
      const wire::SPoseBone now = ReadBone(bone);
      if (Moved(unit.sent[index], now)) {
        unit.differences.push_back(Difference(unit.sent[index], now));
        unit.sent[index] = now;
        state.mirror[index] = now;
        unit.changed.push_back(static_cast<std::uint16_t>(index));
      }
      ++index;
    }
  }

  namespace
  {
    /**
     * Plan WP8.5: whether a bone the clients play is close enough to the server's: within 16 position steps (about
     * 0.008 units) and 64 steps of each quaternion component (about 0.45 degrees).
     */
    [[nodiscard]] bool PlaybackClose(
      const wire::SPoseBone& played,
      const wire::SPoseBone& now
    ) noexcept
    {
      for (std::size_t i = 0; i < 3; ++i) {
        if (std::llabs(static_cast<std::int64_t>(now.position[i]) - played.position[i]) > 16) {
          return false;
        }
      }
      for (std::size_t i = 0; i < 4; ++i) {
        if (std::llabs(static_cast<std::int64_t>(now.rotation[i]) - played.rotation[i]) > 64) {
          return false;
        }
      }
      return true;
    }

    /**
     * Plan WP8.5: the step a new track starts with, the one `CAnimationManipulator`'s next update would take at the
     * unit's speed now (its `AdvancedAnimationTime`, CAnimationManipulator.cpp): rate x 0.1.
     */
    [[nodiscard]] float EstimateStep(
      const moho::CAnimationManipulator& animation,
      float& ramp
    )
    {
      ramp = 0.0f;
      if (animation.mIgnoreMotionScaling) {
        return 0.0f;
      }
      moho::Unit* const unit = animation.mGoal.GetObjectPtr();
      float rate = animation.mRate;
      if (unit == nullptr) {
        return rate * 0.1f;
      }
      const moho::math::Vector3f velocity = unit->GetVelocity();
      if (animation.mDirectionalAnim) {
        const moho::math::Quaternionf& q = unit->GetTransform().orient_;
        const float forwardX = 2.0f * (q.x * q.z + q.w * q.y);
        const float forwardY = 2.0f * (q.y * q.z - q.w * q.x);
        const float forwardZ = 1.0f - 2.0f * (q.x * q.x + q.y * q.y);
        if (0.0f > (((velocity.y * forwardY) + (velocity.z * forwardZ)) + (velocity.x * forwardX))) {
          rate = -rate;
        }
      }
      const float maxSpeed = unit->GetBlueprint()->Physics.MaxSpeed;
      if (!(maxSpeed > 0.0f)) {
        return rate * 0.1f;
      }
      const float speed = std::sqrt(velocity.x * velocity.x + velocity.y * velocity.y + velocity.z * velocity.z);
      float motionScale = speed / maxSpeed * 10.0f;
      const bool turning = !(unit->mVarDat.mCurTransform.orient_ == unit->mVarDat.mLastTransform.orient_);
      if (turning && !(motionScale > 0.25f)) {
        motionScale = 0.25f;
      }
      const float step = (motionScale * rate) * 0.1f;
      // Speeding up at the blueprint's acceleration: the motion scale grows by MaxAcceleration x 0.1 / MaxSpeed a
      // tick, until the top speed's step (rate x 0.1).
      const float acceleration = unit->GetBlueprint()->Physics.MaxAcceleration;
      const float top = rate * 0.1f;
      if (animation.mLooping && acceleration > 0.0f && std::fabs(step) < std::fabs(top) * 0.95f) {
        const float grow = top * (acceleration * 0.1f / maxSpeed);
        const float most = (top - step) / static_cast<float>(kTrackRampBeats);
        ramp = std::fabs(grow) < std::fabs(most) ? grow : most;
      }
      return step;
    }

    [[nodiscard]] const moho::IAniManipulator* NodeManipulator(
      const moho::TDatListItem<moho::IAniManipulator, void>* const node
    )
    {
      // As CAniActor.cpp's `ListNodeToManipulator`: the list links each manipulator by its `mActorOrderLink`.
      return moho::TDatListItem<moho::IAniManipulator, void>::owner_from_member_node<
        moho::IAniManipulator,
        &moho::IAniManipulator::mActorOrderLink>(const_cast<moho::TDatListItem<moho::IAniManipulator, void>*>(node));
    }

    /**
     * An animation manipulator the clients can play: enabled, a clip with frames, every bone of the pose on.
     */
    struct SLiveTrack
    {
      const moho::CAnimationManipulator* manipulator = nullptr;
      float duration = 0.0f;
    };

    void LiveTracks(
      const moho::CAniActor& actor,
      const std::size_t bones,
      std::vector<SLiveTrack>& out,
      std::array<std::uint32_t, 3>& skipped // enabled animation manipulators left out: no frames, done, masked
    )
    {
      out.clear();
      skipped = {};
      auto* const head =
        static_cast<const moho::TDatListItem<moho::IAniManipulator, void>*>(&actor.mManipulatorsByPrecedence);
      for (auto* node = actor.mManipulatorsByPrecedence.mNext; node != head; node = node->mNext) {
        const moho::IAniManipulator* const manipulator = NodeManipulator(node);
        if (
          manipulator == nullptr || !manipulator->mEnabled ||
          typeid(*manipulator) != typeid(moho::CAnimationManipulator)
        ) {
          continue;
        }
        const auto* const animation = static_cast<const moho::CAnimationManipulator*>(manipulator);
        const moho::RScaResource* const resource = animation->mAnimationRef.get();
        if (resource == nullptr || resource->mStart == nullptr) {
          continue;
        }
        const float duration = AnimationDuration(resource);
        // `ManipulatorUpdate` writes nothing without frames, nor once signalled with `mDisableOnSignal`
        // (`UpdateTriggeredState`, or a clip not looping at its end).
        std::uint32_t frames = 0;
        std::memcpy(&frames, resource->mStart + 0x08, sizeof(frames));
        if (frames == 0u) {
          ++skipped[0];
          continue;
        }
        const float time = animation->mAnimationTime;
        const bool signalled = animation->mRate == 0.0f ||
          (!animation->mLooping &&
           ((animation->mRate < 0.0f && time == 0.0f) || (animation->mRate > 0.0f && time == duration)));
        if (signalled && animation->mDisableOnSignal) {
          ++skipped[1];
          continue;
        }
        bool everyBone = animation->mBoneMask.mBitCount >= bones;
        for (std::uint32_t bone = 0; everyBone && bone < bones; ++bone) {
          everyBone = animation->mBoneMask.TestBit(bone);
        }
        if (!everyBone) {
          ++skipped[2];
          continue; // its masked bones: as the lane's values
        }
        if (out.size() == wire::SUnitPose::kMaxTracks) {
          break;
        }
        out.push_back({animation, duration});
      }
    }
  } // namespace

  bool CPoseTracker::PlaybackStill(
    const std::span<const STrack> tracks
  ) noexcept
  {
    return std::all_of(tracks.begin(), tracks.end(), [](const STrack& track) {
      return track.sent.step == 0.0f && track.sent.ramp == 0.0f;
    });
  }

  bool CPoseTracker::WantsTracks(
    const SUnit& unit
  ) const noexcept
  {
    if (mNames == nullptr || unit.unit == nullptr) {
      return false;
    }
    if (!unit.tracks.empty()) {
      return true;
    }
    const moho::CAniActor* const actor = unit.unit->AniActor;
    if (actor == nullptr) {
      return false;
    }
    auto* const head =
      static_cast<const moho::TDatListItem<moho::IAniManipulator, void>*>(&actor->mManipulatorsByPrecedence);
    for (auto* node = actor->mManipulatorsByPrecedence.mNext; node != head; node = node->mNext) {
      const moho::IAniManipulator* const manipulator = NodeManipulator(node);
      if (
        manipulator != nullptr && manipulator->mEnabled && typeid(*manipulator) == typeid(moho::CAnimationManipulator)
      ) {
        return true;
      }
    }
    return false;
  }

  void CPoseTracker::ReadUnitTracks(
    SUnit& unit,
    const std::uint32_t beat
  )
  {
    // As `ReadUnit` up to the bones: a unit without a pose drops it, a new skeleton goes whole.
    const bool hadTracks = !unit.tracks.empty();
    unit.stillBefore = PlaybackStill(unit.tracks);
    moho::CAniActor* const actor = unit.unit != nullptr ? unit.unit->AniActor : nullptr;
    unit.actor = actor;
    const moho::CAniPose* pose = nullptr;
    if (actor != nullptr) {
      moho::POSE_WaitFor(actor);
      pose = actor->mPose.get();
    }
    const moho::CAniSkel* const skeleton = pose != nullptr ? pose->mSkeleton.get() : nullptr;
    if (pose == nullptr || skeleton == nullptr) {
      unit.reset = !unit.sent.empty() || unit.skeleton != nullptr;
      unit.sent.clear();
      unit.skeleton = nullptr;
      unit.tracks.clear();
      unit.covered.clear();
      return;
    }
    if (unit.hook == nullptr) {
      unit.hook = std::make_unique<SHookState>();
    }
    if (skeleton != unit.skeleton || pose->mBones.size() != unit.sent.size()) {
      ReadWhole(unit, *pose);
      unit.tracks.clear(); // a whole unit takes its tracks and covered bones as they are now
    }
    const std::size_t boneCount = unit.sent.size();
    if (unit.covered.size() != boneCount) {
      unit.covered.assign(boneCount, 0u);
    }

    // This beat's tracks: the actor's animation manipulators against the tracks the clients hold.
    thread_local std::vector<SLiveTrack> live;
    std::array<std::uint32_t, 3> skipped{};
    LiveTracks(*actor, boneCount, live, skipped);
    for (std::size_t i = 0; i < skipped.size(); ++i) {
      if (skipped[i] != 0u) {
        mSkippedTracks[i].fetch_add(skipped[i], std::memory_order_relaxed);
      }
    }
    bool same = live.size() == unit.tracks.size();
    for (std::size_t i = 0; same && i < live.size(); ++i) {
      const STrack& track = unit.tracks[i];
      same = track.binding.resource.get() == live[i].manipulator->mAnimationRef.get() &&
        track.sent.looping == live[i].manipulator->mLooping &&
        track.sent.overwrite == live[i].manipulator->mOverwriteMode;
    }
    bool changed = false;
    if (!same) {
      std::vector<STrack> next;
      next.reserve(live.size());
      for (const SLiveTrack& entry : live) {
        const moho::CAnimationManipulator& animation = *entry.manipulator;
        STrack& track = next.emplace_back();
        const auto reuse = std::find_if(unit.tracks.begin(), unit.tracks.end(), [&](const STrack& old) {
          return old.binding.resource.get() == animation.mAnimationRef.get();
        });
        track.binding = reuse != unit.tracks.end() ? reuse->binding : BindAnimation(animation.mAnimationRef, *skeleton);
        if (reuse != unit.tracks.end()) {
          track.sent.name = reuse->sent.name;
        } else {
          // The resource holds the file it was read from, on this machine's disk (a path into a mounted archive);
          // clients load an animation by its game path, as the sim's saves name it (`MemberSaveConstructArgs`,
          // through `FILE_ToMountedPath`).
          fa::string gamePath;
          (void)moho::FILE_ToMountedPath(&gamePath, animation.mAnimationRef->mFilename.c_str());
          // Not its id yet: this runs on the workers, and ids are given in the order names are first asked for.
          track.pendingName = gamePath.c_str();
          unit.namesPending = true;
        }
        track.sent.looping = animation.mLooping;
        track.sent.overwrite = animation.mOverwriteMode;
        track.sent.time = animation.mAnimationTime;
        // A track that played on in another list keeps its step (the list changed, not its pace); a new one starts
        // at the step its manipulator takes at the unit's speed now.
        if (reuse != unit.tracks.end()) {
          track.sent.step = reuse->sent.step;
          track.sent.ramp = reuse->sent.ramp;
        } else {
          track.sent.step = EstimateStep(animation, track.sent.ramp);
        }
        track.originBeat = beat;
        track.lastActual = animation.mAnimationTime;
        track.lastStep = track.sent.step;
        wire::QuantizeTrackTiming(track.sent);
      }
      unit.tracks.swap(next);
      changed = true;
    }
    const bool structural = changed;

    // Every bone as the clients' playback gives it, against the actor's pose this beat. A bone their playback gives
    // within the lane's tolerance (and with the flags they hold) is covered.
    thread_local std::vector<wire::SPoseBone> actual;
    actual.clear();
    actual.reserve(boneCount);
    for (const moho::CAniPoseBone& bone : pose->mBones) {
      if (actual.size() == boneCount) {
        break;
      }
      actual.push_back(ReadBone(bone));
    }
    thread_local std::vector<SPlayedTrack> played;
    thread_local std::vector<moho::VTransform> playedBones;
    thread_local std::vector<std::uint8_t> written;
    thread_local std::vector<std::uint8_t> cover;
    thread_local std::vector<wire::SPoseBone> quantised; // each written bone's playback, quantised (the last `play`)
    const auto play = [&](std::vector<std::uint8_t>& out) {
      played.clear();
      for (const STrack& track : unit.tracks) {
        played.push_back(
          {&track.binding,
           track.sent.looping,
           track.sent.overwrite,
           TrackTimeAt(
             track.sent.time,
             track.sent.step,
             track.sent.ramp,
             beat - track.originBeat,
             track.sent.looping,
             track.binding.duration
           )}
        );
      }
      playedBones.resize(boneCount);
      written.assign(boneCount, 0u);
      if (!played.empty()) {
        PlayTracks(*skeleton, pose->mScale, played, playedBones, written);
      }
      out.assign(boneCount, 0u);
      quantised.resize(boneCount);
      std::size_t count = 0;
      for (std::size_t i = 0; i < boneCount && i < actual.size(); ++i) {
        // A covered bone's flags on the clients are visible and interpolated: only such a bone is covered.
        const wire::SPoseBone& now = actual[i];
        if (written[i] == 0u || !now.visible || now.skipInterp) {
          continue;
        }
        const moho::VTransform& local = playedBones[i];
        const float position[3] = {local.pos_.x, local.pos_.y, local.pos_.z};
        const float rotation[4] = {local.orient_.x, local.orient_.y, local.orient_.z, local.orient_.w};
        quantised[i] = wire::QuantizeBone(position, rotation, true, false);
        if (PlaybackClose(quantised[i], now)) {
          out[i] = 1u;
          ++count;
        }
      }
      return count;
    };
    std::size_t covered = play(cover);
    // The tracks' timing is sent again only when the bones show it: when a bone their playback writes is off and
    // playing every track from its manipulator's time this beat (and its step since the last) covers more of them.
    // A clock the clients keep a little apart from the server's costs nothing while the bones agree.
    bool missed = false;
    for (std::size_t i = 0; i < boneCount && !missed; ++i) {
      missed = written[i] != 0u && cover[i] == 0u;
    }
    if (missed && !unit.tracks.empty() && !changed) {
      std::vector<STrack> kept = unit.tracks;
      for (std::size_t i = 0; i < live.size(); ++i) {
        STrack& track = unit.tracks[i];
        const float actualTime = live[i].manipulator->mAnimationTime;
        const float duration = live[i].duration;
        float step = actualTime - track.lastActual;
        if (track.sent.looping && duration > 0.0f) {
          if (step > duration * 0.5f) {
            step -= duration;
          } else if (step < -duration * 0.5f) {
            step += duration;
          }
        }
        // While the step keeps changing (the unit speeding up or slowing down), the clients ramp it too; a step that
        // only wobbles keeps none (a ramp there would carry the clock away).
        const float ramp = step - track.lastStep;
        track.sent.time = actualTime;
        track.sent.step = step;
        track.sent.ramp = std::fabs(ramp) > 0.02f ? ramp : 0.0f;
        track.originBeat = beat;
        wire::QuantizeTrackTiming(track.sent);
      }
      thread_local std::vector<std::uint8_t> retimed;
      const std::size_t retimedCovered = play(retimed);
      if (retimedCovered > covered) {
        cover.swap(retimed);
        covered = retimedCovered;
        changed = true;
      } else {
        unit.tracks.swap(kept);
        covered = play(cover); // the clients' playback (and its quantised bones) with the timing they keep
      }
    }
    for (std::size_t i = 0; i < live.size() && i < unit.tracks.size(); ++i) {
      STrack& track = unit.tracks[i];
      const float actualTime = live[i].manipulator->mAnimationTime;
      float step = actualTime - track.lastActual;
      if (track.sent.looping && live[i].duration > 0.0f) {
        if (step > live[i].duration * 0.5f) {
          step -= live[i].duration;
        } else if (step < -live[i].duration * 0.5f) {
          step += live[i].duration;
        }
      }
      if (!structural) {
        track.lastStep = step;
      }
      track.lastActual = actualTime;
    }
    unit.tracksChanged = changed && !unit.reset && (hadTracks || !unit.tracks.empty());
    unit.tracksTimingOnly = unit.tracksChanged && !structural;
    mTrackChanges.fetch_add(unit.tracksChanged ? 1u : 0u, std::memory_order_relaxed);

    // Every bone: covered, or sent when it moved from what the clients hold.
    SHookState& state = *unit.hook;
    std::size_t index = 0;
    for (const moho::CAniPoseBone& bone : pose->mBones) {
      if (index >= boneCount) {
        break;
      }
      state.raw[index] = RawBone(bone);
      const wire::SPoseBone& now = actual[index];
      wire::SPoseBone& held = unit.sent[index];
      const bool coverNow = cover[index] != 0u;
      const bool wasCovered = unit.covered[index] != 0u;
      if (coverNow != wasCovered && !unit.reset) {
        unit.flips.push_back(static_cast<std::uint16_t>(index));
      }
      unit.covered[index] = coverNow ? 1u : 0u;
      if (coverNow) {
        // What the clients hold of it this beat: their playback, quantised (a bone that stops being covered goes as
        // the difference from this).
        held = quantised[index];
      } else if (Moved(held, now) && !unit.reset) {
        unit.differences.push_back(Difference(held, now));
        held = now;
        unit.changed.push_back(static_cast<std::uint16_t>(index));
      } else if (unit.reset) {
        held = now;
      }
      state.mirror[index] = held;
      ++index;
    }
    std::fill(state.dirty.begin(), state.dirty.end(), 0u); // read whole: the hook's marks are taken
    mTrackedUnits.fetch_add(unit.tracks.empty() ? 0u : 1u, std::memory_order_relaxed);
    mCoveredBones.fetch_add(covered, std::memory_order_relaxed);
    if (unit.tracks.empty() && covered == 0u) {
      unit.covered.clear(); // nothing played: back to the plain lane
    }
  }

  void CPoseTracker::Refresh(
    const std::span<const std::uint32_t> ids,
    const std::span<moho::Entity* const> entities,
    const std::span<const SBlipSight> sights,
    const bool parallel
  )
  {
    // Last beat's changes leave first: the units holding them may leave the list below.
    for (SUnit* const unit : mTouched) {
      unit->changed.clear();
      unit->differences.clear();
      unit->reset = false;
      unit->tracksChanged = false;
      unit->tracksTimingOnly = false;
      unit->flips.clear();
    }
    mTouched.clear();
    TakeLostSights(sights);
    // Last beat's units merged with this beat's, both by id: a unit seen before keeps what its clients hold. Most
    // beats the units are last beat's: then the list stays as it is.
    bool same = ids.size() == mUnits.size();
    for (std::size_t i = 0; same && i < ids.size(); ++i) {
      same = mUnits[i]->id == ids[i] && mUnits[i]->entity == entities[i];
    }
    if (!same) {
      Merge(ids, entities);
      if (!mNext.empty()) {
        for (SBlip& blip : mBlips) {
          if (blip.unit != nullptr && blip.unit->dropped) {
            LoseSight(blip, blip.seeing);
            blip.unit = nullptr;
          }
        }
      }
    }
    TakeNewSights(sights);
    ReadAll(parallel);
    mNext.clear(); // the units that left, freed now that nothing of this beat points at them
  }

  const CPoseTracker::SLastSeen* CPoseTracker::SBlip::LastSeenBy(
    const std::size_t view
  ) const noexcept
  {
    const auto found = std::ranges::find_if(last, [view](const SLastSeen& entry) {
      return ((entry.views >> view) & 1u) != 0u;
    });
    return found != last.end() ? &*found : nullptr;
  }

  std::vector<CPoseTracker::SBlip>::iterator CPoseTracker::BlipAt(
    const std::uint32_t id
  )
  {
    return std::ranges::lower_bound(mBlips, id, {}, &SBlip::id);
  }

  const CPoseTracker::SUnit* CPoseTracker::FindUnit(
    const std::uint32_t id
  ) const noexcept
  {
    const auto found = std::ranges::lower_bound(mUnits, id, {}, [](const std::unique_ptr<SUnit>& unit) {
      return unit->id;
    });
    return found != mUnits.end() && (*found)->id == id ? found->get() : nullptr;
  }

  void CPoseTracker::LoseSight(
    SBlip& blip,
    const std::uint32_t views
  )
  {
    blip.seeing &= ~views;
    if (views == 0u || blip.unit == nullptr || blip.unit->sent.empty()) {
      return;
    }
    SLastSeen& last = blip.last.emplace_back();
    last.views = views;
    if (!blip.mobile) {
      last.bones = blip.unit->sent;
    }
    for (std::size_t i = 0; i < blip.unit->covered.size(); ++i) {
      if (blip.unit->covered[i] != 0u) {
        last.covered.push_back(static_cast<std::uint16_t>(i));
      }
    }
  }

  void CPoseTracker::TakeLostSights(
    const std::span<const SBlipSight> sights
  )
  {
    for (const SBlipSight& sight : sights) {
      const auto blip = BlipAt(sight.blip);
      if (blip == mBlips.end() || blip->id != sight.blip) {
        continue;
      }
      if (sight.gone) {
        mBlips.erase(blip);
      } else {
        LoseSight(*blip, blip->seeing & ~sight.views);
      }
    }
  }

  void CPoseTracker::TakeNewSights(
    const std::span<const SBlipSight> sights
  )
  {
    for (const SBlipSight& sight : sights) {
      const SUnit* const unit = sight.gone || sight.views == 0u ? nullptr : FindUnit(sight.unit);
      if (unit == nullptr) {
        continue;
      }
      auto blip = BlipAt(sight.blip);
      if (blip == mBlips.end() || blip->id != sight.blip) {
        blip = mBlips.emplace(blip);
        blip->id = sight.blip;
      }
      blip->unit = unit;
      blip->mobile = sight.mobile;
      blip->seeing = sight.views;
      for (SLastSeen& last : blip->last) {
        last.views &= ~sight.views;
      }
      std::erase_if(blip->last, [](const SLastSeen& last) {
        return last.views == 0u;
      });
    }
  }

  void CPoseTracker::Merge(
    const std::span<const std::uint32_t> ids,
    const std::span<moho::Entity* const> entities
  )
  {
    mNext.clear();
    std::vector<std::unique_ptr<SUnit>> merged;
    merged.reserve(ids.size());
    const auto drop = [this](std::unique_ptr<SUnit>& unit) {
      Unindex(*unit);
      unit->dropped = true; // a mark of the last tick may still point at it: freed after the read
      mNext.push_back(std::move(unit));
    };
    std::size_t old = 0;
    for (std::size_t i = 0; i < ids.size(); ++i) {
      while (old < mUnits.size() && mUnits[old]->id < ids[i]) {
        drop(mUnits[old++]); // gone
      }
      if (old < mUnits.size() && mUnits[old]->id == ids[i] && mUnits[old]->entity == entities[i]) {
        merged.push_back(std::move(mUnits[old++])); // a pointer: the unit and its hook state keep their addresses
        continue;
      }
      if (old < mUnits.size() && mUnits[old]->id == ids[i]) {
        drop(mUnits[old++]); // the id is another entity's now
      }
      auto unit = std::make_unique<SUnit>();
      unit->id = ids[i];
      unit->entity = entities[i];
      unit->unit = entities[i]->IsUnit();
      mNewUnits.push_back(unit.get());
      merged.push_back(std::move(unit));
    }
    while (old < mUnits.size()) {
      drop(mUnits[old++]);
    }
    mUnits.swap(merged);
  }

  void CPoseTracker::ReadAll(
    const bool parallel
  )
  {
    // #118: only the units the hook marked, the new ones and a sixteenth of all (the sweep: what the hook can't see,
    // such as a new actor or a bone a script hid between updates). The first beat reads every unit.
    const std::uint32_t beat = static_cast<std::uint32_t>(mBeats);
    const std::uint32_t stamp = beat + 1u;
    mWork.clear();
    const std::size_t marks = std::min(mMarkedCount.exchange(0u, std::memory_order_relaxed), mMarked.size());
    for (std::size_t i = 0; i < marks; ++i) {
      SUnit* const unit = mMarked[i];
      if (unit != nullptr && !unit->dropped && unit->visited != stamp) {
        unit->visited = stamp;
        mWork.push_back({unit, true});
      } else if (unit != nullptr && unit->hook != nullptr) {
        unit->hook->queued = false;
      }
    }
    for (SUnit* const unit : mNewUnits) {
      if (unit->visited != stamp) {
        unit->visited = stamp;
        mWork.push_back({unit, false});
      }
    }
    mNewUnits.clear();
    const std::size_t count = mUnits.size();
    const std::size_t share = mFirstRead ? 0u : beat % kSweepBeats;
    const std::size_t begin = mFirstRead ? 0u : count * share / kSweepBeats;
    const std::size_t end = mFirstRead ? count : count * (share + 1u) / kSweepBeats;
    mFirstRead = false;
    for (std::size_t i = begin; i < end; ++i) {
      SUnit* const unit = mUnits[i].get();
      if (unit->visited != stamp) {
        unit->visited = stamp;
        mWork.push_back({unit, false});
      }
    }
    if (mNames != nullptr) {
      // Plan WP8.5: a unit playing tracks is read every beat, also when no bone moved (its clients' playback did).
      for (const std::unique_ptr<SUnit>& unit : mUnits) {
        if ((!unit->tracks.empty() || !unit->covered.empty()) && unit->visited != stamp) {
          unit->visited = stamp;
          mWork.push_back({unit.get(), false});
        }
      }
    }
    mBeat = beat;

    std::atomic<std::size_t> changed{0};
    std::mutex lock;
    std::vector<SUnit*> reindex; // units whose index entry must follow their actor (few a beat)
    std::vector<SUnit*> naming;  // units with a track whose animation has no name id yet (few a game)
    const auto read = [this, &changed, &lock, &reindex, &naming, beat](const std::size_t from, const std::size_t to) {
      std::size_t chunkChanged = 0;
      thread_local std::vector<SUnit*> chunkTouched;
      thread_local std::vector<SUnit*> chunkReindex;
      thread_local std::vector<SUnit*> chunkNaming;
      chunkTouched.clear();
      chunkReindex.clear();
      chunkNaming.clear();
      for (std::size_t i = from; i < to; ++i) {
        SUnit& unit = *mWork[i].unit;
        if (mNames != nullptr && (WantsTracks(unit) || !unit.covered.empty())) {
          if (mWork[i].marked && unit.hook != nullptr) {
            unit.hook->queued = false;
          }
          ReadUnitTracks(unit, beat);
        } else if (mWork[i].marked) {
          TakeMarks(unit);
        } else {
          ReadUnit(unit);
        }
        if (unit.namesPending) {
          chunkNaming.push_back(&unit);
        }
        chunkChanged += unit.changed.size();
        if (!unit.changed.empty() || unit.reset || unit.tracksChanged || !unit.flips.empty()) {
          chunkTouched.push_back(&unit);
        }
        if (mHooked && unit.hook != nullptr && unit.hook->indexedUnder != (unit.sent.empty() ? nullptr : unit.actor)) {
          chunkReindex.push_back(&unit);
        }
      }
      changed.fetch_add(chunkChanged, std::memory_order_relaxed);
      if (!chunkTouched.empty() || !chunkReindex.empty() || !chunkNaming.empty()) {
        const std::lock_guard<std::mutex> guard(lock);
        mTouched.insert(mTouched.end(), chunkTouched.begin(), chunkTouched.end());
        reindex.insert(reindex.end(), chunkReindex.begin(), chunkReindex.end());
        naming.insert(naming.end(), chunkNaming.begin(), chunkNaming.end());
      }
    };
    constexpr std::size_t kGrain = 32;
    if (parallel && mWork.size() > kGrain) {
      moho::CSimWorkerPool::Get().ParallelFor(mWork.size(), kGrain, read);
    } else {
      read(0u, mWork.size());
    }
    // The beat's new animation names get their ids here, by unit id and then track: the same order on every machine,
    // whatever order the workers read the units in.
    std::ranges::sort(naming, {}, &SUnit::id);
    for (SUnit* const unit : naming) {
      for (STrack& track : unit->tracks) {
        if (!track.pendingName.empty()) {
          track.sent.name = mNames->Name(track.pendingName);
          track.pendingName.clear();
        }
      }
      unit->namesPending = false;
    }
    // Before the next tick, whose pose jobs read the index: new units in, changed actors moved, poseless ones out.
    for (SUnit* const unit : reindex) {
      Unindex(*unit);
      if (!unit->sent.empty() && unit->actor != nullptr) {
        mByActor[unit->actor] = unit->hook.get();
        unit->hook->indexedUnder = unit->actor;
        unit->hook->owner = unit;
      }
    }
    if (mMarked.size() < mUnits.size()) {
      mMarked.resize(mUnits.size()); // a unit is marked at most once a tick
    }
    mChangedBones = changed.load(std::memory_order_relaxed);
    mTotalChangedBones += mChangedBones;
    mTotalTrackedUnits += mTrackedUnits.exchange(0u, std::memory_order_relaxed);
    mTotalCoveredBones += mCoveredBones.exchange(0u, std::memory_order_relaxed);
    mTotalTrackChanges += mTrackChanges.exchange(0u, std::memory_order_relaxed);
    mTotalHookedUnits += marks;
    ++mBeats;
  }

  std::size_t CPoseTracker::PosedUnits() const noexcept
  {
    std::size_t posed = 0;
    for (const std::unique_ptr<SUnit>& unit : mUnits) {
      posed += unit->sent.empty() ? 0u : 1u;
    }
    return posed;
  }

  bool CPoseTracker::FillPose(
    const SUnit& unit,
    const bool whole,
    wire::SUnitPose& pose
  ) const
  {
    pose.whole = whole;
    const auto addTracks = [&]() {
      pose.hasTracks = true;
      pose.tracks.reserve(unit.tracks.size());
      for (const STrack& track : unit.tracks) {
        pose.tracks.push_back(ClockedAt(track, mBeat));
      }
    };
    if (whole) {
      pose.bones = unit.sent; // empty: the client drops the unit's poses
      if (!unit.sent.empty() && (!unit.tracks.empty() || !unit.covered.empty())) {
        addTracks();
        for (std::size_t i = 0; i < unit.covered.size(); ++i) {
          if (unit.covered[i] != 0u) {
            pose.covered.push_back(static_cast<std::uint16_t>(i));
          }
        }
        if (pose.tracks.empty() && pose.covered.empty()) {
          pose.hasTracks = false;
        }
      }
      return true;
    }
    if (unit.changed.empty() && !unit.tracksChanged && unit.flips.empty()) {
      return false;
    }
    pose.indices = unit.changed;
    pose.bones = unit.differences;
    if (unit.tracksChanged) {
      addTracks();
      pose.timingOnly = unit.tracksTimingOnly;
    }
    pose.covered = unit.flips;
    return true;
  }

  CPoseTracker::SPoseSource CPoseTracker::SourceOf(
    const std::size_t view,
    const SHeldPose& held
  ) const noexcept
  {
    if (held.simId < moho::ToRaw(moho::EEntityIdSentinel::FirstNonUnitFamily)) {
      return {FindUnit(held.simId), nullptr};
    }
    const auto blip = std::ranges::lower_bound(mBlips, held.simId, {}, &SBlip::id);
    if (blip == mBlips.end() || blip->id != held.simId) {
      return {};
    }
    return held.seen ? SPoseSource{blip->unit, nullptr} : SPoseSource{nullptr, blip->LastSeenBy(view)};
  }

  CPoseTracker::SPoseSource CPoseTracker::NextSourceOf(
    const std::size_t view,
    const SHeldPose& held,
    std::size_t& unitAt
  ) const noexcept
  {
    if (held.simId >= moho::ToRaw(moho::EEntityIdSentinel::FirstNonUnitFamily)) {
      return SourceOf(view, held);
    }
    while (unitAt < mUnits.size() && mUnits[unitAt]->id < held.simId) {
      ++unitAt;
    }
    return {unitAt < mUnits.size() && mUnits[unitAt]->id == held.simId ? mUnits[unitAt].get() : nullptr, nullptr};
  }

  CPoseTracker::ESend CPoseTracker::FillEntry(
    const SPoseSource& source,
    const SHeldPose& held,
    const SHeldPose* const before,
    const bool owed,
    wire::SUnitPose& pose
  ) const
  {
    pose.id = held.id;
    const bool inStep = before != nullptr && before->seen && !owed; // it holds the unit as last beat left it
    if (source.unit != nullptr) {
      const SUnit& unit = *source.unit;
      if (inStep && !unit.reset) {
        return FillPose(unit, false, pose) ? ESend::Pose : ESend::Nothing;
      }
      if (!unit.sent.empty()) {
        (void)FillPose(unit, true, pose);
        return ESend::Pose;
      }
      if (before == nullptr || (before->seen && !unit.reset)) {
        return ESend::Nothing; // no pose, nor does the client hold one
      }
      pose.whole = true;
      return ESend::Drop;
    }
    if (source.last == nullptr) {
      return ESend::Nothing;
    }
    if (inStep) {
      // Its client holds what it saw last; only the bones it plays would go on moving.
      pose.covered = source.last->covered;
      return pose.covered.empty() ? ESend::Nothing : ESend::Stop;
    }
    if ((before != nullptr && !owed) || source.last->bones.empty()) {
      return ESend::Nothing;
    }
    pose.whole = true;
    pose.bones = source.last->bones;
    return ESend::Pose;
  }

  namespace
  {
    /**
     * `id`'s entry in what a client held last beat, for ascending ids: `at` starts at 0 and stays between calls.
     */
    [[nodiscard]] const CPoseTracker::SHeldPose* HeldBefore(
      const std::span<const CPoseTracker::SHeldPose> heldBefore,
      std::size_t& at,
      const std::uint32_t id
    ) noexcept
    {
      while (at < heldBefore.size() && heldBefore[at].id < id) {
        ++at;
      }
      return at < heldBefore.size() && heldBefore[at].id == id ? &heldBefore[at] : nullptr;
    }
  } // namespace

  bool CPoseTracker::EncodeView(
    const std::size_t view,
    const std::span<const SHeldPose> held,
    const std::span<const SHeldPose> heldBefore,
    const bool fresh,
    wire::BitWriter& out,
    wire::CClientTables* const tables
  ) const
  {
    thread_local std::vector<wire::SUnitPose> lane;
    lane.clear();
    std::size_t unitAt = 0;
    std::size_t beforeAt = 0;
    for (const SHeldPose& entry : held) {
      const SHeldPose* const before = fresh ? nullptr : HeldBefore(heldBefore, beforeAt, entry.id);
      wire::SUnitPose pose;
      if (FillEntry(NextSourceOf(view, entry, unitAt), entry, before, false, pose) != ESend::Nothing) {
        lane.push_back(std::move(pose));
      }
    }
    return wire::EncodePoseLane(lane, out, tables);
  }

  std::span<const wire::SPoseBone> CPoseTracker::SentPose(
    const std::size_t view,
    const SHeldPose& held
  ) const noexcept
  {
    const SPoseSource source = SourceOf(view, held);
    if (source.unit != nullptr) {
      return source.unit->sent;
    }
    return source.last != nullptr ? source.last->bones : std::span<const wire::SPoseBone>();
  }

  std::span<const std::uint8_t> CPoseTracker::SentCovered(
    const std::size_t view,
    const SHeldPose& held
  ) const noexcept
  {
    const SPoseSource source = SourceOf(view, held);
    return source.unit != nullptr ? source.unit->covered : std::span<const std::uint8_t>();
  }

  bool CPoseTracker::EncodeViewBudgeted(
    const std::size_t view,
    const std::span<const SHeldPose> held,
    const std::span<const SHeldPose> heldBefore,
    const bool fresh,
    const std::size_t budgetBytes,
    const std::span<const float> priority,
    const std::uint32_t beat,
    std::vector<SOwedPose>& owed,
    wire::BitWriter& out,
    wire::CClientTables* const tables
  ) const
  {
    if (budgetBytes == 0u) {
      owed.clear();
      return EncodeView(view, held, heldBefore, fresh, out, tables);
    }
    // One candidate per held unit with something to send: its pose (whole or the changed bones), what it costs, and
    // where it goes in the order.
    struct SCandidate
    {
      wire::SUnitPose pose;
      std::size_t bytes = 0;
      /**
       * 0: the client must drop the unit's pose, or stop playing it; 1: it plays tracks while its client plays none of
       * it; 2: owed past kOwedMaxBeats; 3: the rest
       */
      int rank = 3;
      float key = 0.0f; // rank 2: -age; ranks 1 and 3: the camera order
      std::uint32_t since = 0;
      bool wasOwed = false;
      bool clientStill = false; // its client's playback of it moves no bone (before this send)
    };
    // Plan WP8.5: a unit whose client's playback moves none of its bones shows its limbs still until it goes (in a
    // crowd, a walker that stops and starts again gets new tracks each time, or its tracks a step of 0 while it
    // pauses), while one its client plays on only drifts a little without its changes: under `srv_PoseStillFirst`
    // such units go first.
    const bool stillFirst = PoseStillFirstSwitch();
    thread_local std::vector<SCandidate> candidates;
    thread_local std::vector<SOwedPose> owedNext;
    candidates.clear();
    owedNext.clear();
    std::size_t unitAt = 0;
    std::size_t beforeAt = 0;
    std::size_t owedAt = 0;
    for (std::size_t heldIndex = 0; heldIndex < held.size(); ++heldIndex) {
      const SHeldPose& entry = held[heldIndex];
      const std::uint32_t id = entry.id;
      while (owedAt < owed.size() && owed[owedAt].id < id) {
        ++owedAt; // owed units the client no longer holds leave the list
      }
      const bool wasOwed = owedAt < owed.size() && owed[owedAt].id == id;
      const std::uint32_t since = wasOwed ? owed[owedAt].since : beat;
      const bool wasStill = wasOwed && owed[owedAt].still;
      const SPoseSource source = NextSourceOf(view, entry, unitAt);
      const SHeldPose* const before = fresh ? nullptr : HeldBefore(heldBefore, beforeAt, id);
      SCandidate candidate;
      const ESend send = FillEntry(source, entry, before, wasOwed, candidate.pose);
      if (send == ESend::Nothing) {
        continue;
      }
      candidate.since = since;
      candidate.wasOwed = wasOwed;
      // What its client plays now: as it last held it for an owed unit; nothing for one new to it or not in sight last
      // beat; else last beat's.
      candidate.clientStill = before == nullptr ||
        (wasOwed ? wasStill : !before->seen || (source.unit != nullptr && source.unit->stillBefore));
      if (send != ESend::Pose) {
        candidate.rank = 0; // a few bytes: always goes
      } else {
        const std::uint32_t age = beat - since;
        const bool starts = candidate.clientStill && source.unit != nullptr && !PlaybackStill(source.unit->tracks);
        candidate.rank = starts && stillFirst ? 1 : (wasOwed && age >= kOwedMaxBeats ? 2 : 3);
        candidate.key =
          candidate.rank == 2 ? -static_cast<float>(age) : (heldIndex < priority.size() ? priority[heldIndex] : 0.0f);
      }
      wire::BitWriter alone;
      if (!wire::EncodePoseLane(std::span<const wire::SUnitPose>(&candidate.pose, 1u), alone)) {
        return false;
      }
      candidate.bytes = alone.Bytes().size();
      candidates.push_back(std::move(candidate));
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const SCandidate& a, const SCandidate& b) {
      return a.rank != b.rank ? a.rank < b.rank : a.key < b.key;
    });
    thread_local std::vector<wire::SUnitPose> lane;
    lane.clear();
    std::size_t spent = 0;
    for (SCandidate& candidate : candidates) {
      if (candidate.rank == 0 || lane.empty() || spent + candidate.bytes <= budgetBytes) {
        spent += candidate.bytes;
        lane.push_back(std::move(candidate.pose));
      } else {
        // Its changes wait; it goes whole later.
        owedNext.push_back(SOwedPose{candidate.pose.id, candidate.since, candidate.clientStill});
      }
    }
    // Owed units with no change this beat stay owed (still held, still a unit with a pose).
    std::size_t candidateOwed = 0;
    std::sort(owedNext.begin(), owedNext.end(), [](const SOwedPose& a, const SOwedPose& b) {
      return a.id < b.id;
    });
    thread_local std::vector<std::uint32_t> considered;
    considered.clear();
    for (const SCandidate& candidate : candidates) {
      considered.push_back(candidate.pose.id);
    }
    std::sort(considered.begin(), considered.end());
    std::size_t heldAt = 0;
    for (const SOwedPose& entry : owed) {
      heldAt = static_cast<std::size_t>(std::ranges::lower_bound(held, entry.id, {}, &SHeldPose::id) - held.begin());
      const bool stillHeld = heldAt < held.size() && held[heldAt].id == entry.id;
      if (stillHeld && !std::binary_search(considered.begin(), considered.end(), entry.id)) {
        owedNext.push_back(entry); // not a candidate (no pose this beat): still owed
        ++candidateOwed;
      }
    }
    if (candidateOwed != 0u) {
      std::sort(owedNext.begin(), owedNext.end(), [](const SOwedPose& a, const SOwedPose& b) {
        return a.id < b.id;
      });
    }
    owed.swap(owedNext);
    std::sort(lane.begin(), lane.end(), [](const wire::SUnitPose& a, const wire::SUnitPose& b) {
      return a.id < b.id;
    });
    return wire::EncodePoseLane(lane, out, tables);
  }
} // namespace scfa::remote
