// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/AnimationTracks.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

#include "moho/animation/CAniSkel.h"
#include "moho/animation/CAnimTexture.h"
#include "moho/math/QuaternionMath.h"
#include "moho/resource/RScaResource.h"

// Added in our engine implementation, server mode: see AnimationTracks.h.

namespace scfa::remote
{
  namespace
  {
    /**
     * The SCA header fields `CAnimationManipulator` reads (its `AnimationClipHeader`, CAnimationManipulator.cpp):
     * the frame count, the length, the track count and the bone name table's offset, read out of the loaded file's
     * bytes.
     */
    struct SClip
    {
      std::uint32_t frames = 0;
      float duration = 0.0f;
      std::uint32_t tracks = 0;
      std::uint32_t namesOffset = 0;
    };

    [[nodiscard]] SClip ReadClip(
      const moho::RScaResource& resource
    ) noexcept
    {
      SClip clip;
      if (resource.mStart == nullptr) {
        return clip;
      }
      std::memcpy(&clip.frames, resource.mStart + 0x08, sizeof(clip.frames));
      std::memcpy(&clip.duration, resource.mStart + 0x0C, sizeof(clip.duration));
      std::memcpy(&clip.tracks, resource.mStart + 0x10, sizeof(clip.tracks));
      std::memcpy(&clip.namesOffset, resource.mStart + 0x14, sizeof(clip.namesOffset));
      return clip;
    }

    /**
     * Frame `index`'s keys, as `CAnimationManipulator`'s `AnimationFrameKeys`: after the 28-byte root transform,
     * each frame is an 8-byte prefix and one 28-byte key per track.
     */
    [[nodiscard]] const moho::SScaAnimKey* FrameKeys(
      const moho::RScaResource& resource,
      const std::uint32_t tracks,
      const std::int32_t index
    ) noexcept
    {
      const std::size_t stride = sizeof(moho::SScaAnimKey) * static_cast<std::size_t>(tracks) + 8u;
      const char* const frame =
        resource.mEnd + sizeof(moho::SScaAnimDataHeader) + static_cast<std::size_t>(index) * stride;
      return reinterpret_cast<const moho::SScaAnimKey*>(frame + 8);
    }
    /**
     * The two frames around `time` and the blend between them, as
     * `ManipulatorUpdate` picks them.
     */
    struct SFramePick
    {
      const moho::SScaAnimKey* keys0 = nullptr;
      const moho::SScaAnimKey* keys1 = nullptr;
      float frac = 0.0f;
    };

    [[nodiscard]] SFramePick PickFrames(
      const SAnimBinding& binding,
      const bool looping,
      const float time
    ) noexcept
    {
      const std::uint32_t frameCount = binding.frames;
      const float duration = binding.duration;
      const float framePosition = (static_cast<float>(frameCount - 1u) / duration) * time;
      std::int32_t frameIndex = 0;
      if (duration != 0.0f) {
        const float rounded = std::nearbyint(framePosition);
        frameIndex = static_cast<std::int32_t>(rounded) + (framePosition < rounded ? -1 : 0);
      }
      std::int32_t nextFrameIndex = frameIndex + 1;
      if (looping) {
        nextFrameIndex = nextFrameIndex % static_cast<std::int32_t>(frameCount);
      } else if (nextFrameIndex >= static_cast<std::int32_t>(frameCount) - 1) {
        nextFrameIndex = static_cast<std::int32_t>(frameCount) - 1;
      }
      const auto trackCount = static_cast<std::uint32_t>(binding.trackBones.size());
      SFramePick pick;
      pick.keys0 = FrameKeys(*binding.resource, trackCount, frameIndex);
      pick.keys1 = FrameKeys(*binding.resource, trackCount, nextFrameIndex);
      pick.frac = framePosition - static_cast<float>(frameIndex);
      return pick;
    }

    /**
     * One track's key between the picked frames: either frame within 0.001 of it, else the
     * blend.
     */
    [[nodiscard]] moho::VTransform KeyAt(
      const SFramePick& pick,
      const std::uint32_t t
    ) noexcept
    {
      const moho::SScaAnimKey& key0 = pick.keys0[t];
      const moho::SScaAnimKey& key1 = pick.keys1[t];
      const float frac = pick.frac;
      const float invFrac = 1.0f - frac;
      moho::VTransform key{};
      if (!(0.001f > frac)) {
        if (!(0.001f > invFrac)) {
          key.pos_.x = key0.position[0] + (key1.position[0] - key0.position[0]) * frac;
          key.pos_.y = key0.position[1] + (key1.position[1] - key0.position[1]) * frac;
          key.pos_.z = key0.position[2] + (key1.position[2] - key0.position[2]) * frac;
          moho::math::Quaternionf blended{};
          (void)moho::QuatLERP(&key1.rotation, &key0.rotation, &blended, frac);
          key.orient_ = blended;
        } else {
          std::memcpy(static_cast<void*>(&key.pos_), &key1.position, sizeof(key.pos_));
          std::memcpy(static_cast<void*>(&key.orient_), &key1.rotation, sizeof(key.orient_));
        }
      } else {
        std::memcpy(static_cast<void*>(&key.pos_), &key0.position, sizeof(key.pos_));
        std::memcpy(static_cast<void*>(&key.orient_), &key0.rotation, sizeof(key.orient_));
      }
      return key;
    }

    /**
     * A relative track's key against the bone's rest transform, its offset at the pose's scale.
     */
    [[nodiscard]] moho::VTransform RelativeKey(
      const moho::SAniSkelBone& skeletonBone,
      const moho::VTransform& key,
      const float scale
    ) noexcept
    {
      const moho::VTransform restInverse = skeletonBone.mLocalTransform.Inverse();
      moho::VTransform relative = moho::VTransform::Compose(key, restInverse);
      relative.pos_.x *= scale;
      relative.pos_.y *= scale;
      relative.pos_.z *= scale;
      return relative;
    }

    bool sPoseTracks = true;                 // `srv_PoseTracks`
    std::atomic<bool> sPoseStillFirst{true}; // `srv_PoseStillFirst`
  } // namespace

  bool PoseStillFirstSwitch() noexcept
  {
    return sPoseStillFirst.load(std::memory_order_relaxed);
  }

  void SetPoseStillFirstSwitch(
    const bool on
  ) noexcept
  {
    sPoseStillFirst.store(on, std::memory_order_relaxed);
  }

  bool PoseTracksSwitch() noexcept
  {
    return sPoseTracks;
  }

  void SetPoseTracksSwitch(
    const bool on
  ) noexcept
  {
    sPoseTracks = on;
  }

  SAnimBinding BindAnimation(
    std::shared_ptr<moho::RScaResource> resource,
    const moho::CAniSkel& skeleton
  )
  {
    SAnimBinding binding;
    if (resource == nullptr || resource->mStart == nullptr || resource->mEnd == nullptr) {
      return binding;
    }
    const SClip clip = ReadClip(*resource);
    binding.frames = clip.frames;
    binding.duration = clip.duration;
    // `SetAnimationResource`: each track's bone by its name in the clip's
    // NUL-separated table.
    const char* name = resource->mStart + clip.namesOffset;
    binding.trackBones.reserve(clip.tracks);
    for (std::uint32_t track = 0; track < clip.tracks; ++track) {
      binding.trackBones.push_back(skeleton.FindBoneIndex(name));
      name += std::strlen(name) + 1u;
    }
    binding.resource = std::move(resource);
    return binding;
  }

  float AnimationDuration(
    const moho::RScaResource* const resource
  ) noexcept
  {
    return resource != nullptr && resource->mStart != nullptr ? ReadClip(*resource).duration : 0.0f;
  }

  float TrackTimeAt(
    const float time,
    const float step,
    const float ramp,
    const std::uint32_t beats,
    const bool looping,
    const float duration
  ) noexcept
  {
    const std::uint32_t ramped = std::min(beats, kTrackRampBeats);
    const float rampSum = static_cast<float>(ramped * (ramped + 1u) / 2u + (beats - ramped) * ramped);
    const float advanced = time + step * static_cast<float>(beats) + ramp * rampSum;
    if (looping) {
      return duration != 0.0f ? moho::WrapPositiveModulo(advanced, duration) : 0.0f;
    }
    const float clamped = std::min(duration, advanced);
    return clamped < 0.0f ? 0.0f : clamped;
  }

  void PlayTracks(
    const moho::CAniSkel& skeleton,
    const float scale,
    const std::span<const SPlayedTrack> tracks,
    const std::span<moho::VTransform> bones,
    const std::span<std::uint8_t> written
  )
  {
    // `CAniPose::UpdateBones`: each bone's rest transform, its position scaled.
    const std::size_t restCount = std::min(bones.size(), static_cast<std::size_t>(skeleton.mBones.size()));
    const moho::SAniSkelBone* const skeletonBones = skeleton.mBones.begin();
    for (std::size_t i = 0; i < restCount; ++i) {
      const moho::VTransform& rest = skeletonBones[i].mLocalTransform;
      moho::VTransform& bone = bones[i];
      if (scale == 1.0f) {
        bone = rest;
      } else {
        bone.pos_.x = rest.pos_.x * scale;
        bone.pos_.y = rest.pos_.y * scale;
        bone.pos_.z = rest.pos_.z * scale;
        bone.orient_ = rest.orient_;
      }
    }
    for (std::size_t i = restCount; i < bones.size(); ++i) {
      bones[i] = moho::VTransform{};
    }

    // Each track as `CAnimationManipulator::ManipulatorUpdate` samples it at
    // its time.
    for (const SPlayedTrack& track : tracks) {
      if (track.binding == nullptr || !track.binding->Plays()) {
        continue;
      }
      const SFramePick pick = PickFrames(*track.binding, track.looping, track.time);
      const std::uint32_t trackCount = static_cast<std::uint32_t>(track.binding->trackBones.size());
      for (std::uint32_t t = 0; t < trackCount; ++t) {
        const std::int32_t boneIndex = track.binding->trackBones[t];
        if (boneIndex < 0 || static_cast<std::size_t>(boneIndex) >= bones.size()) {
          continue;
        }
        moho::VTransform key = KeyAt(pick, t);
        moho::VTransform& bone = bones[static_cast<std::size_t>(boneIndex)];
        if (!track.overwrite) {
          // Relative: the key against the skeleton's rest transform, layered over the bone as it stands.
          const moho::SAniSkelBone* const skeletonBone = skeleton.GetBone(static_cast<std::uint32_t>(boneIndex));
          if (skeletonBone == nullptr) {
            continue;
          }
          bone = moho::VTransform::Compose(RelativeKey(*skeletonBone, key, scale), bone);
        } else {
          key.pos_.x *= scale;
          key.pos_.y *= scale;
          key.pos_.z *= scale;
          bone = key;
        }
        if (static_cast<std::size_t>(boneIndex) < written.size()) {
          written[static_cast<std::size_t>(boneIndex)] = 1u;
        }
      }
    }
  }

  void ShiftLoopingTrack(
    const moho::CAniSkel& skeleton,
    const float scale,
    const SAnimBinding& binding,
    const float fromTime,
    const float toTime,
    const std::span<moho::VTransform> bones,
    const std::span<std::uint8_t> written
  )
  {
    if (!binding.Plays()) {
      return;
    }
    const auto wrap = [&binding](const float time) {
      return binding.duration != 0.0f ? moho::WrapPositiveModulo(time, binding.duration) : 0.0f;
    };
    const bool strip = fromTime >= 0.0f;
    const SFramePick from = strip ? PickFrames(binding, true, wrap(fromTime)) : SFramePick{};
    const SFramePick to = PickFrames(binding, true, wrap(toTime));
    const auto trackCount = static_cast<std::uint32_t>(binding.trackBones.size());
    for (std::uint32_t t = 0; t < trackCount; ++t) {
      const std::int32_t boneIndex = binding.trackBones[t];
      if (boneIndex < 0 || static_cast<std::size_t>(boneIndex) >= bones.size()) {
        continue;
      }
      const moho::SAniSkelBone* const skeletonBone = skeleton.GetBone(static_cast<std::uint32_t>(boneIndex));
      if (skeletonBone == nullptr) {
        continue;
      }
      moho::VTransform& bone = bones[static_cast<std::size_t>(boneIndex)];
      if (strip) {
        bone = moho::VTransform::Compose(RelativeKey(*skeletonBone, KeyAt(from, t), scale).Inverse(), bone);
      }
      bone = moho::VTransform::Compose(RelativeKey(*skeletonBone, KeyAt(to, t), scale), bone);
      if (static_cast<std::size_t>(boneIndex) < written.size()) {
        written[static_cast<std::size_t>(boneIndex)] = 1u;
      }
    }
  }
} // namespace scfa::remote
