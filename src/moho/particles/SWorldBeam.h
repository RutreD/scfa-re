// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/math/Vector4f.h"
#include "moho/render/camera/VTransform.h"
#include "moho/particles/CParticleTextureCountedPtr.h"
#include "moho/math/Vector3.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
  class RType;
} // namespace scfa

namespace moho
{
  struct SWorldBeam
  {
    enum class BlendMode : std::int32_t
    {
      Mode0 = 0,
      Mode1 = 1,
      Mode2 = 2,
      Mode3 = 3,
    };

    inline static scfa::RType* sType = nullptr;
    inline static scfa::RType* sBlendModeType = nullptr;

    /**
     * Initializes the four endpoint transforms to identity rotation and zero
     * translation, and constructs both counted texture-pointer lanes.
     */
    SWorldBeam();

    moho::math::Vector3<float> mStart;
    moho::math::Vector3<float> mEnd;
    BlendMode mBlendMode = BlendMode::Mode0;
    VTransform mCurStart;
    VTransform mLastStart;
    bool mFromStart = false;
    VTransform mCurEnd;
    VTransform mLastEnd;
    float mLastInterpolation = 0.0f;
    float mWidth = 0.0f;
    Vector4f mStartColor;
    Vector4f mEndColor;
    CountedPtr_CParticleTexture mTexture1;
    CountedPtr_CParticleTexture mTexture2;
    float mUShift = 0.0f;
    float mVShift = 0.0f;
    float mRepeatRate = 0.0f;
    /**
     * Added in our engine implementation (efx_BeamCullAtDraw): whether the beam is tested against the camera on screen
     * when drawn (only CEfxBeam's are; waterfalls and previews add theirs whole), the fade depth of that test (0 = no
     * depth test), and whether the sim's cameras left it out. None is saved.
     */
    bool mTestOnScreen = false;
    float mMaxDepth = 0.0f;
    bool mOutsideSimCameras = false;

    /**
     * Loads one world-beam payload from archive in the original field order.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves one world-beam payload to archive in the original field order.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };
} // namespace moho
