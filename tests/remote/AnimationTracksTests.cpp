// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation, server mode (docs/servers/CLIENT_SERVER.md "Own units on the client"): the
// client's walk lead moves a looping track on a pose's bones (src/remote/AnimationTracks.h `ShiftLoopingTrack`). Moving
// it gives the bones the client's own playback gives at the new time, and it takes off only the track: whatever else
// the bone holds stays.

#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

#include "moho/animation/CAniSkel.h"
#include "moho/math/QuaternionMath.h"
#include "moho/resource/RScaResource.h"
#include "remote/AnimationTracks.h"

namespace
{
  using scfa::remote::PlayTracks;
  using scfa::remote::SAnimBinding;
  using scfa::remote::ShiftLoopingTrack;
  using scfa::remote::SPlayedTrack;

  constexpr std::uint32_t kFrames = 5;
  constexpr float kDuration = 1.0f;

  /**
   * A one-track clip, made in memory: the header the readers take (+0x08 frames, +0x0C length, +0x10 tracks), then
   * the animation section: a 28-byte root transform and per frame an 8-byte prefix and one 28-byte key.
   */
  struct SClipBytes
  {
    std::vector<char> header = std::vector<char>(0x20, 0);
    std::vector<char> section;
    std::shared_ptr<moho::RScaResource> resource = std::make_shared<moho::RScaResource>();

    SClipBytes()
    {
      const std::uint32_t frames = kFrames;
      const float duration = kDuration;
      const std::uint32_t tracks = 1;
      std::memcpy(header.data() + 0x08, &frames, sizeof(frames));
      std::memcpy(header.data() + 0x0C, &duration, sizeof(duration));
      std::memcpy(header.data() + 0x10, &tracks, sizeof(tracks));
      section.assign(sizeof(moho::SScaAnimDataHeader) + kFrames * (8u + sizeof(moho::SScaAnimKey)), 0);
      for (std::uint32_t frame = 0; frame < kFrames; ++frame) {
        // A step forward and a growing turn about Y each frame.
        moho::SScaAnimKey key{};
        key.position[0] = 0.1f * static_cast<float>(frame);
        key.position[1] = 0.05f * static_cast<float>(frame % 2u);
        key.position[2] = -0.2f * static_cast<float>(frame);
        const float half = 0.15f * static_cast<float>(frame);
        key.rotation = moho::math::Quaternionf(std::cos(half), 0.0f, std::sin(half), 0.0f);
        char* const at =
          section.data() + sizeof(moho::SScaAnimDataHeader) + frame * (8u + sizeof(moho::SScaAnimKey)) + 8u;
        std::memcpy(at, &key, sizeof(key));
      }
      resource->mStart = header.data();
      resource->mEnd = section.data();
    }
  };

  [[nodiscard]] SAnimBinding Bind(
    const SClipBytes& clip
  )
  {
    SAnimBinding binding;
    binding.resource = clip.resource;
    binding.trackBones = {0};
    binding.frames = kFrames;
    binding.duration = kDuration;
    return binding;
  }

  void ExpectNear(
    const moho::VTransform& a,
    const moho::VTransform& b
  )
  {
    constexpr float kTolerance = 2.0e-5f;
    EXPECT_NEAR(a.pos_.x, b.pos_.x, kTolerance);
    EXPECT_NEAR(a.pos_.y, b.pos_.y, kTolerance);
    EXPECT_NEAR(a.pos_.z, b.pos_.z, kTolerance);
    // q and -q are the same turn.
    const float dot =
      a.orient_.w * b.orient_.w + a.orient_.x * b.orient_.x + a.orient_.y * b.orient_.y + a.orient_.z * b.orient_.z;
    EXPECT_NEAR(std::fabs(dot), 1.0f, kTolerance);
  }

  [[nodiscard]] moho::VTransform Played(
    const moho::CAniSkel& skeleton,
    const SAnimBinding& binding,
    const float time
  )
  {
    const SPlayedTrack track{&binding, true, false, time};
    std::vector<moho::VTransform> bones(1);
    std::vector<std::uint8_t> written(1, 0u);
    PlayTracks(skeleton, 1.0f, std::span<const SPlayedTrack>(&track, 1), bones, written);
    EXPECT_EQ(written[0], 1u);
    return bones[0];
  }

  TEST(
    AnimationTracks,
    AShiftedTrackMatchesItsPlaybackAtTheNewTime
  )
  {
    const std::shared_ptr<const moho::CAniSkel> skeleton = moho::CAniSkel::GetDefaultSkeleton();
    ASSERT_TRUE(skeleton && skeleton->GetBone(0) != nullptr);
    const SClipBytes clip;
    const SAnimBinding binding = Bind(clip);
    // From standing bones (nothing to take off) to a time between frames.
    std::vector<moho::VTransform> bones = {skeleton->GetBone(0)->mLocalTransform};
    std::vector<std::uint8_t> written(1, 0u);
    ShiftLoopingTrack(*skeleton, 1.0f, binding, -1.0f, 0.3f, bones, written);
    EXPECT_EQ(written[0], 1u);
    ExpectNear(bones[0], Played(*skeleton, binding, 0.3f));
    // From one time to another, past the clip's end (looping).
    bones = {Played(*skeleton, binding, 0.3f)};
    ShiftLoopingTrack(*skeleton, 1.0f, binding, 0.3f, 1.65f, bones, written);
    ExpectNear(bones[0], Played(*skeleton, binding, 0.65f));
  }

  TEST(
    AnimationTracks,
    AShiftKeepsWhatTheBoneHoldsBesideTheTrack
  )
  {
    const std::shared_ptr<const moho::CAniSkel> skeleton = moho::CAniSkel::GetDefaultSkeleton();
    ASSERT_TRUE(skeleton && skeleton->GetBone(0) != nullptr);
    const SClipBytes clip;
    const SAnimBinding binding = Bind(clip);
    // A bone already turned and moved by something else (an aim), then the track laid on it.
    moho::VTransform other{};
    other.pos_ = moho::math::Vector3f(0.5f, 1.0f, -0.25f);
    other.orient_ = moho::math::Quaternionf(std::cos(0.4f), std::sin(0.4f), 0.0f, 0.0f);
    std::vector<moho::VTransform> laid = {other};
    std::vector<moho::VTransform> direct = {other};
    std::vector<std::uint8_t> written(1, 0u);
    ShiftLoopingTrack(*skeleton, 1.0f, binding, -1.0f, 0.2f, laid, written);
    ShiftLoopingTrack(*skeleton, 1.0f, binding, 0.2f, 0.7f, laid, written);
    ShiftLoopingTrack(*skeleton, 1.0f, binding, -1.0f, 0.7f, direct, written);
    ExpectNear(laid[0], direct[0]);
    // And taking it off again gives the bone back.
    ShiftLoopingTrack(*skeleton, 1.0f, binding, 0.7f, 0.0f, laid, written);
    std::vector<moho::VTransform> atZero = {other};
    ShiftLoopingTrack(*skeleton, 1.0f, binding, -1.0f, 0.0f, atZero, written);
    ExpectNear(laid[0], atZero[0]);
  }
} // namespace
