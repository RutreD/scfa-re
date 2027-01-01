// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>

namespace scfa::remote::client
{
  /**
   * Added in our engine implementation (docs/servers/CLIENT_SERVER.md "Own units on the client"): where a led own
   * unit's walk clip stands on the screen. The sim plays a walking unit's clip at `rate * speed / MaxSpeed` per tick
   * (`AdvancedAnimationTime`), so its time is the distance walked times `rate / MaxSpeed`. A led unit is shown beats
   * ahead of the view whose bones it carries: it starts walking on the screen while those bones still stand, and stops
   * while they still walk. This keeps the clip's time on the led distance in those windows, and eases it back to the
   * data's own time once the data walks too, so the legs never jump; when both agree it lets go and the data's bones
   * show as they are.
   */
  class CWalkPhase
  {
  public:
    struct SInput
    {
      float ledStep = 0.0f;         // the distance the led unit moved on the screen this tick
      bool dataWalking = false;     // the view whose bones are shown has the unit walking
      float dataTime = 0.0f;        // the clip time of those bones, when walking (not wrapped)
      float timePerDistance = 0.0f; // the clip's rate over the unit's MaxSpeed
    };

    /**
     * The shown clip time against the data's: `fromTime` < 0 when the data's bones hold no walk.
     */
    struct SShift
    {
      float fromTime = -1.0f;
      float toTime = 0.0f;
    };

    /**
     * A step in which the unit moves less than this stands.
     */
    static constexpr float kStandStep = 1.0e-4f;
    /**
     * While easing, the legs run at no less than half and no more than one and a half times their pace.
     */
    static constexpr float kEaseSlowest = 0.5f;
    static constexpr float kEaseFastest = 1.5f;
    /**
     * Clip times closer than this are the same pose.
     */
    static constexpr float kSameTime = 1.0e-3f;

    /**
     * One shown tick. Returns whether the shown bones differ from the data's, with the shift to apply in `shift`.
     */
    [[nodiscard]] bool Step(
      const SInput& in,
      SShift& shift
    )
    {
      const bool moving = in.ledStep > kStandStep;
      const float pace = in.ledStep * in.timePerDistance;
      if (!mActive) {
        if (moving && !in.dataWalking) {
          mActive = true; // started on the screen before the data: the clip starts at 0, as the sim's does
          mShown = pace;
        } else if (!moving && in.dataWalking) {
          mActive = true; // stopped on the screen while the data walks on: the legs stop where they are
          mShown = in.dataTime;
        } else {
          return false;
        }
      } else if (in.dataWalking) {
        if (moving) {
          const float free = mShown + pace;
          if (free > in.dataTime) {
            mShown = std::max(in.dataTime, mShown + pace * kEaseSlowest);
          } else {
            mShown = std::min(in.dataTime, mShown + pace * kEaseFastest);
          }
        }
        if (moving && std::fabs(mShown - in.dataTime) < kSameTime) {
          mActive = false; // in step with the data: its bones show as they are
          return false;
        }
      } else if (moving) {
        mShown += pace;
      } else {
        mActive = false; // standing on the screen and in the data
        return false;
      }
      shift.fromTime = in.dataWalking ? in.dataTime : -1.0f;
      shift.toTime = mShown;
      return true;
    }

    [[nodiscard]] bool Active() const noexcept
    {
      return mActive;
    }

  private:
    bool mActive = false;
    float mShown = 0.0f; // the clip time on the screen (not wrapped)
  };
} // namespace scfa::remote::client
