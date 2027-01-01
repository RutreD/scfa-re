// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/client/PredictSteering.h"

#include <algorithm>
#include <cmath>
#include <numbers>

// Added in our engine implementation, server mode: see PredictSteering.h.

namespace scfa::remote::client
{
  namespace
  {
    constexpr float kPi = std::numbers::pi_v<float>;
    constexpr float kNoDistance = 0.001f;      // a target this near has no bearing
    constexpr float kStandingShare = 0.01f;    // of its top speed: slower, a unit counts as standing
    constexpr float kSlowShare = 0.5f;         // slower than this, it may back up to a target behind it
    constexpr float kBehind = -0.5f;           // cosine to a target it backs all the way to
    constexpr float kFacesIt = 0.866f;         // cosine to its target from which it no longer looks for room to turn
    constexpr float kTurnedEnough = 0.15f;     // cosine to its target at which it stops backing up
    constexpr float kOnTheSpotAligned = 0.98f; // cosine at which a unit turning on the spot drives off
    constexpr float kLeastPace = 0.001f;       // world units a beat: wanted slower, it rolls out
    constexpr float kRestsWithin = 0.5f;    // world units of its target, along each axis, a unit come to a stop rests
    constexpr float kUnsteeredKeeps = 0.8f; // what a unit nothing steers keeps of its motion a beat, before it brakes
    constexpr float kRollNewWay = 0.2f;     // rolling out, the share of its pace that turns to the new way a beat

    struct SFlat
    {
      float x = 0.0f;
      float z = 0.0f;
    };

    [[nodiscard]] float Length(
      const SFlat& v
    ) noexcept
    {
      return std::sqrt(v.x * v.x + v.z * v.z);
    }

    /**
     * `v` cut to at most `most` long.
     */
    [[nodiscard]] SFlat Within(
      const SFlat& v,
      const float most
    ) noexcept
    {
      const float length = Length(v);
      return length > most ? SFlat{v.x * (most / length), v.z * (most / length)} : v;
    }

    [[nodiscard]] SFlat Along(
      const float angle
    ) noexcept
    {
      return {std::sin(angle), std::cos(angle)};
    }

    [[nodiscard]] float Wrapped(
      float radians
    ) noexcept
    {
      while (radians > kPi) {
        radians -= 2.0f * kPi;
      }
      while (radians < -kPi) {
        radians += 2.0f * kPi;
      }
      return radians;
    }

    /**
     * `from` turned towards `to` by at most `most` (radians).
     */
    [[nodiscard]] float Turned(
      const float from,
      const float to,
      const float most
    ) noexcept
    {
      return Wrapped(from + std::clamp(Wrapped(to - from), -most, most));
    }

    /**
     * The cosine between the way a unit is steered and its target; `distance` to it.
     */
    [[nodiscard]] float Alignment(
      const float way,
      const SSteerTarget& target,
      const float distance
    ) noexcept
    {
      const SFlat ahead = Along(way);
      return distance > 0.0f ? (ahead.x * target.dx + ahead.z * target.dz) / distance : 1.0f;
    }

    /**
     * Its blueprint's top speed: a unit that sets off is slow or fast by that, slowed or not.
     */
    [[nodiscard]] float FullSpeed(
      const SPredictMotion& motion
    ) noexcept
    {
      return motion.fullSpeed > 0.0f ? motion.fullSpeed : motion.maxSpeed;
    }

    /**
     * The fastest a unit still turns onto its target, world units a beat (or its top speed).
     */
    [[nodiscard]] float TurningPace(
      const SPredictMotion& motion,
      const float topPace,
      const float turnPerBeat,
      const float share, // of its top speed it goes now
      const SFlat& ahead,
      const SSteerTarget& target,
      const float distance
    ) noexcept
    {
      if (motion.rotatesOnSpot && motion.rotateOnSpotBelow > share) {
        return (ahead.x * target.dx + ahead.z * target.dz) / distance < kOnTheSpotAligned ? 0.0f : topPace;
      }
      const float across = std::abs(ahead.z * target.dx - ahead.x * target.dz);
      if (across == 0.0f) {
        return topPace;
      }
      const float radius = distance * distance * 0.5f / across;
      // (A unit without a turn radius turns at its rate at any speed.)
      const float pace =
        motion.turnRadius > 0.0f && radius >= motion.turnRadius ? motion.turnRadius : turnPerBeat * radius * 0.5f;
      return std::min(pace, topPace);
    }
  } // namespace

  float WadingShare(
    const SPredictMotion& motion,
    const float depth
  ) noexcept
  {
    return depth > 0.0f && depth < motion.wadesTo ? std::max(depth / motion.wadesTo, 0.5f) : 1.0f;
  }

  void StartSteering(
    SSteering& steering,
    const SPredictMotion& motion,
    const float beatSeconds,
    const SSteerTarget& target
  )
  {
    steering.way = steering.body;
    steering.state = ESteering::Drive;
    steering.backwards = false;
    steering.starts = true;
    const float distance = Length({target.dx, target.dz});
    if (motion.maxSpeedReverse <= 0.0f || motion.rotatesOnSpot || motion.maxSpeed <= 0.0f || distance < kNoDistance) {
      return;
    }
    const float alignment = Alignment(steering.way, target, distance);
    const float share = Length({steering.vx, steering.vz}) / (FullSpeed(motion) * beatSeconds);
    const SFlat ahead = Along(steering.way);
    const bool movingBack = steering.vx * ahead.x + steering.vz * ahead.z < 0.0f;
    if (alignment < 0.0f && (share < kSlowShare || motion.wideTurns)) {
      steering.state = share > kStandingShare && !movingBack ? ESteering::StopForward : ESteering::BackUp;
    } else if (movingBack) {
      steering.state = alignment >= 0.0f ? ESteering::StopBackward : ESteering::BackUp;
    }
    steering.backwards = steering.state == ESteering::BackUp && motion.backUpDistance > distance && alignment < kBehind;
  }

  void StepSteering(
    SSteering& steering,
    const SPredictMotion& motion,
    const float beatSeconds,
    const SSteerTarget& target,
    const SteerFits& fits
  )
  {
    const float distance = Length({target.dx, target.dz});
    if (distance < kNoDistance || motion.maxSpeed <= 0.0f) {
      steering.vx = 0.0f;
      steering.vz = 0.0f;
      return;
    }
    if (steering.state == ESteering::Rest) {
      if (std::abs(target.dx) <= kRestsWithin && std::abs(target.dz) <= kRestsWithin) {
        steering.vx = 0.0f;
        steering.vz = 0.0f;
        return;
      }
      StartSteering(steering, motion, beatSeconds, target); // short of its target it sets off again
    }
    if (target.reached || steering.state == ESteering::Unsteered) {
      const float most = (motion.brake > 0.0f ? motion.brake : motion.acceleration) * beatSeconds * beatSeconds;
      const SFlat was{steering.vx, steering.vz};
      const SFlat off = Within(was, most);
      const bool stops = Length(was) <= most;
      steering.vx = stops ? 0.0f : was.x * kUnsteeredKeeps - off.x;
      steering.vz = stops ? 0.0f : was.z * kUnsteeredKeeps - off.z;
      steering.state = stops ? ESteering::Rest : ESteering::Unsteered;
      return;
    }
    // Everything a beat: paces in world units, what changes them in world units a beat.
    const float dt = beatSeconds;
    const float topPace = motion.maxSpeed * target.wading * dt;
    const float drivePace = target.mostSpeed >= 0.0f ? std::min(topPace, target.mostSpeed * dt) : topPace;
    const float backPace = std::min(motion.maxSpeedReverse * dt, topPace);
    const float speedUp = motion.acceleration * dt * dt;
    const float slowDown = motion.brake > 0.0f ? motion.brake * dt * dt : speedUp;
    const float sideMost = motion.steerForce > 0.0f ? motion.steerForce * dt * dt : speedUp;
    const float turnPerBeat = motion.turnRateDegrees * (kPi / 180.0f) * dt;
    const SFlat was{steering.vx, steering.vz};
    const float pace = Length(was);
    const float turnMost = motion.turnRadius > 0.0f ? std::max(turnPerBeat, pace / motion.turnRadius) : turnPerBeat;

    // The turn: the nose towards the target, or away from it when the unit backs up all the way.
    const SFlat wayBefore = Along(steering.way);
    const float bearing = std::atan2(target.dx, target.dz);
    steering.way = Turned(steering.way, steering.backwards ? bearing + kPi : bearing, turnMost);
    const bool back = steering.state == ESteering::BackUp || steering.state == ESteering::StopBackward;
    SFlat drive = Along(steering.way);
    if (back) {
      drive = {-drive.x, -drive.z};
    }

    // What of its motion lies across the new way goes off by a little a beat: the unit slides through its turn.
    const float along = was.x * drive.x + was.z * drive.z;
    const SFlat side = Within({was.x - along * drive.x, was.z - along * drive.z}, sideMost);
    SFlat kept{was.x - side.x, was.z - side.z};

    float want = 0.0f;
    bool rolls = steering.state != ESteering::Drive && steering.state != ESteering::BackUp;
    if (!rolls) {
      const float share = pace / (steering.starts ? FullSpeed(motion) * dt : topPace);
      want = TurningPace(motion, topPace, turnPerBeat, share, wayBefore, target, distance);
      want = std::min(want, steering.state == ESteering::BackUp ? backPace : drivePace);
      want = std::min(want, slowDown < target.left ? std::sqrt(2.0f * target.left * slowDown) : target.left);
      if (motion.wideTurns) {
        const float cosine = (wayBefore.x * target.dx + wayBefore.z * target.dz) / distance;
        want *= (std::max(steering.backwards ? -cosine : cosine, -0.5f) + 1.0f) * 0.5f;
      }
      rolls = want < kLeastPace;
    }
    if (rolls) {
      const float length = Length(kept);
      kept = {
        drive.x * length * kRollNewWay + kept.x * (1.0f - kRollNewWay),
        drive.z * length * kRollNewWay + kept.z * (1.0f - kRollNewWay)
      };
    }
    SFlat change{drive.x * want - kept.x, drive.z * want - kept.z};
    change = Within(change, change.x * kept.x + change.z * kept.z <= 0.0f ? slowDown : speedUp);
    const SFlat step = Within({kept.x + change.x, kept.z + change.z}, back ? backPace : topPace);
    steering.vx = step.x;
    steering.vz = step.z;
    if (motion.facesSlowly) {
      steering.body = Turned(steering.body, steering.way, motion.turnFacingDegrees * (kPi / 180.0f) * dt);
    } else {
      steering.body = steering.way;
    }

    steering.starts = false;

    // What the unit does next, from where this beat took it.
    const float stepLength = Length(step);
    const bool standing = stepLength <= kStandingShare * topPace;
    const SSteerTarget next{target.dx - step.x, target.dz - step.z, 0.0f, 0.0f};
    const float nextDistance = Length({next.dx, next.dz});
    const float left = std::max(target.left - (distance - nextDistance), 0.0f);
    const float hardest =
      motion.hardestBrake > 0.0f ? motion.hardestBrake : std::max(motion.acceleration, motion.brake);
    const float speed = stepLength / dt;
    const float braking = hardest > 0.0f ? speed * speed / (2.0f * hardest) : 0.0f;
    // Whether it may stand where it would come to a stop, its own length on.
    const auto hasRoom = [&] {
      const float on = stepLength > 0.0f ? (motion.extent + braking) / stepLength : 0.0f;
      return !fits || fits(step.x + step.x * on, step.z + step.z * on);
    };
    switch (steering.state) {
    case ESteering::Drive:
      if (braking > left) {
        steering.state = ESteering::Arrive;
      }
      if (Alignment(steering.way, next, nextDistance) < kFacesIt && !hasRoom()) {
        steering.state = ESteering::StopForward;
      }
      break;
    case ESteering::Arrive:
      if (standing) {
        steering.state = ESteering::Rest;
      }
      break;
    case ESteering::StopForward:
      if (standing) {
        steering.state = motion.maxSpeedReverse > 0.0f && !motion.rotatesOnSpot ? ESteering::BackUp : ESteering::Drive;
      }
      break;
    case ESteering::BackUp:
      if (
        !hasRoom() ||
        (steering.backwards ? braking > nextDistance : Alignment(steering.way, next, nextDistance) > kTurnedEnough)
      ) {
        steering.state = ESteering::StopBackward;
      }
      break;
    case ESteering::StopBackward:
      if (standing) {
        steering.state = steering.backwards ? ESteering::Rest : ESteering::Drive;
        steering.backwards = false;
      }
      break;
    case ESteering::Unsteered:
    case ESteering::Rest:
      break;
    }
  }
} // namespace scfa::remote::client
