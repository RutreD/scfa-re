// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/client/OwnUnitPredictor.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <utility>

#include "remote/client/PredictRoute.h"

namespace scfa::remote::client
{
  namespace
  {
    constexpr float kPi = std::numbers::pi_v<float>;
    /**
     * Beats a goal in the data may still steer a unit whose data doesn't show it acting on the order yet (a path
     * search, a turn starting): the prediction runs from the beat the order went in, not from the newest view.
     */
    constexpr std::int32_t kStartGraceBeats = 10;
    /**
     * The same for an approach, past the time orders take to show (ReactionBeats): its unit may not have to move at
     * all (a target in reach of another weapon, one it can't get to, an enemy near it on an attack-move), and steered
     * on for the whole grace it walked a second's way before the data took it back.
     */
    constexpr std::int32_t kApproachGraceBeats = 3;
    /**
     * An approach is predicted for a unit at least this far out of its reach (world units).
     */
    constexpr float kApproachMargin = 1.0f;
    /**
     * A Stop needs no path search: the sim's tick after the beat it goes in runs it, and that tick's view shows the
     * unit two braking steps on. From then it brakes one step a beat. Drawn so, a unit lurched on by nearly two steps
     * on the tick of the click; the prediction makes one braking step a beat from the same beat on, which shows the
     * unit a beat behind the sim's while it brakes and rests it at the same place.
     */
    constexpr std::int32_t kStopReactionBeats = 1;
    constexpr std::int32_t kStopFirstBrakeSteps = 2;
    /**
     * Steps `SteadyStep` takes the mean of, and how far apart two steps of a steady unit come off the wire.
     */
    constexpr std::int32_t kSteadySteps = 4;
    constexpr float kSteadyStepSpread = 2.1f / 64.0f;
    /**
     * The change in a unit's step per beat, as a part of its full-speed step, or in its facing, that shows the server
     * acting on an order.
     */
    constexpr float kReactedStep = 0.2f;
    constexpr float kReactedTurnRadians = 10.0f * (std::numbers::pi_v<float> / 180.0f);
    /**
     * The same, for the first beat the change began at (FirstChangedStep).
     */
    constexpr float kChangedStep = 0.05f;
    constexpr float kChangedTurnRadians = 2.0f * (std::numbers::pi_v<float> / 180.0f);
    /**
     * How many of the last orders ReactionBeats takes the median of.
     */
    constexpr std::size_t kReactionWindow = 9;
    /**
     * A goal is dropped this long after it went in, or once the unit stands this close to it.
     */
    constexpr std::int32_t kGoalLifeBeats = 300;
    constexpr float kArrived = 1.0f;
    /**
     * Most beats the prediction carries a unit on past the newest view.
     */
    constexpr std::int32_t kMostPredictedBeats = 32;
    /**
     * A hover aircraft's step into this many beats after an order goes in is the first the order shapes (measured on
     * gunships): the second beat from rest, the next beat when it is flying already.
     */
    constexpr std::int32_t kHoverReactionBeats = 2;
    constexpr std::int32_t kHoverUnderWayReactionBeats = 1;
    /**
     * A Stop shapes the step into the beat after it goes in. It is led for `kHoverStopLedBeats`: what the aircraft does
     * after braking (aircraft at rest drift apart) is the server's to show. The Stop's place stands for
     * `kHoverStopBeats`, for the steps flown while the lead shrinks.
     */
    constexpr std::int32_t kHoverStopReactionBeats = 1;
    constexpr std::int32_t kHoverStopLedBeats = 12;
    constexpr std::int32_t kHoverStopBeats = 32;
    /**
     * A stopping aircraft flies at the place this many seconds of its flight ahead of where the Stop found it.
     */
    constexpr float kHoverStopAheadSeconds = 1.0f;
    /**
     * Under way: flying at this share of its top speed or more. Slower, an aircraft given an order may be on the
     * ground, taking off or drifting to its place at rest, where the sim holds it back for a second or more: its lead
     * starts only once it is under way.
     */
    constexpr float kHoverSlowShare = 0.25f;
    /**
     * Slower than this (world units a second) on an order the data has held for a second, it has arrived or stopped.
     */
    constexpr float kHoverSettledSpeed = 0.5f;
    /**
     * How fast a hover aircraft's lead grows and shrinks, in beats a tick: its drawn pace changes by that share.
     */
    constexpr float kHoverLeadUp = 0.25f;
    constexpr float kHoverLeadDown = 0.25f;
    /**
     * A change of lead that moves the drawn place less than this (world units) is made at once: an aircraft come to
     * rest is back on the display's beat without the wait.
     */
    constexpr float kHoverLeadFree = 0.05f;
    /**
     * And turns it by less than this (radians): a unit turning on the spot was drawn turning back.
     */
    constexpr float kLeadFreeTurn = 2.0f * (kPi / 180.0f);
    /**
     * A correction still fading when the lead is back at 0 is let go below this (world units), and the aircraft is
     * the data's again.
     */
    constexpr float kHoverRestError = 0.01f;
    /**
     * The place a group's aircraft flies at is read from this many of its steps (issue #1240): places come rounded, and
     * fewer steps say too little about how it speeds up.
     */
    constexpr std::int32_t kHoverSlotBeats = 4;
    /**
     * The place stands still, so with a view missing from the last steps, steps up to this many beats older tell it
     * too.
     */
    constexpr std::int32_t kHoverSlotOldBeats = 6;
    /**
     * Wanting this share of its top speed or more, it may be further away than that speed tells: only the way is known.
     */
    constexpr float kHoverFullSpeedShare = 0.9f;
    /**
     * Two readings this many beats apart name the same place when they are less than half the way flown between them
     * apart, and this far (world units) for the rounding.
     */
    constexpr std::int32_t kHoverSlotCheckBeats = 5;
    constexpr float kHoverSlotSpread = 1.0f;
    /**
     * Below this share of its top speed it is taken at its word: it moves too little to compare two readings.
     */
    constexpr float kHoverLeastSpeedShare = 0.3f;
    /**
     * How much of an aircraft's climb goes on from beat to beat.
     */
    constexpr float kHoverClimbKept = 0.9f;
    /**
     * An aircraft's speed is read over at most this many beats between two views that came.
     */
    constexpr std::int32_t kHoverMostGap = 3;
    /**
     * World units between members of a group moved together, for the radius its shape is pulled into.
     */
    constexpr float kGroupSpacing = 2.5f;
    /**
     * How much a correction may lengthen the step a display tick draws: this share of the prediction's own step, and
     * at least `kLeastCorrectionStep` world units or `kCorrectionErrorShare` of the correction (a unit standing still
     * settles, a large correction doesn't linger).
     */
    constexpr float kCorrectionStepShare = 0.5f;
    constexpr float kLeastCorrectionStep = 0.03f;
    constexpr float kCorrectionErrorShare = 0.1f;
    /**
     * A unit on its way slows down on screen to no less than this share of the last tick's step while its order's
     * point is more than `kFloorGoalSteps` such steps away and the server's data still shows it going that way (a
     * unit turning to an order to its side or behind walks on in an arc first); the rest is drawn later through the
     * fading correction. Steps under `kLeastFlooredStep` world units aren't held.
     */
    constexpr float kStepFloorShare = 0.5f;
    constexpr float kFloorGoalSteps = 4.0f;
    constexpr float kLeastFlooredStep = 0.01f;
    /**
     * Issue #795: a drawn step at least this share of the unit's full-speed step turns its drawn facing with it.
     */
    constexpr float kFacingStepShare = 0.3f;
    /**
     * Issue #795: the most a drawn step on the move may point off the drawn facing (radians, 10 degrees), unless the
     * prediction's own step points further off its own facing; the server's units keep within 5 while they turn.
     */
    constexpr float kMostSlide = 0.1745329f;
    /**
     * How much faster than the prediction turns a unit its drawn facing may turn to catch up, as a share of its turn
     * rate.
     */
    constexpr float kFacingCatchUp = 0.5f;
    /**
     * Ahead of a prediction that turns its way by up to this many beats of its turn it waits for it: turning back, it
     * turned on again a tick later. (One that only drifts, by what the wire rounds, is no turn: under this share of the
     * turn rate.)
     */
    constexpr float kFacingWaits = 4.0f;
    constexpr float kFacingDrift = 0.05f;
    /**
     * It is turning when a beat turns it by more than this share of its turn rate.
     */
    constexpr float kNoseTurns = 0.25f;
    /**
     * Issue #795: what a held step leaves in the correction stays within this many seconds of the unit's full-speed
     * travel; the rest of the step is drawn as it comes (a unit pushed far off, a correction it would take long to turn
     * to).
     */
    constexpr float kMostHeldSeconds = 1.0f;
    /**
     * Issue #795: a unit this close to a corner of the server's route steers at the next one.
     */
    constexpr float kCornerReached = 1.5f;
    /**
     * The most runs of beats without game time kept apart (pauses; older ones are only counted).
     */
    constexpr std::size_t kMostStoodRuns = 64;
    /**
     * A unit this close to the end of a route stands on it (a step along the route stops there).
     */
    constexpr float kRouteEndReached = 0.05f;
    /**
     * Variant A (`perUnitLead`): per-unit lead ramp rates (beats/tick) and free-snap deltas (world units).
     */
    constexpr float kUnitLeadDown = 0.25f;
    constexpr float kUnitLeadUp = 0.5f;
    constexpr float kUnitLeadFree = 0.05f;
    constexpr float kFreshStandingFree = 0.25f;
    constexpr float kStandingStepShare = 0.25f;
    /**
     * Minimum window after a Move goes in before a single neighbor bump (`reactionSeen`) can collapse `freshMove`.
     */
    constexpr std::int32_t kMinFreshBeats = 3;

    /**
     * Matches `CAiPathSpline.cpp`: land steering allows `max(TurnRate * dt, speedPerTick / TurnRadius)` rad/tick.
     */
    [[nodiscard]] float EffectiveTurnLimit(
      const SPredictMotion& motion,
      const float speedPerTick,
      const float dt
    ) noexcept
    {
      const float rateLimit = motion.turnRateDegrees > 0.0f ? motion.turnRateDegrees * (kPi / 180.0f) * dt : 0.0f;
      const float radiusLimit = motion.turnRadius > 0.0f ? speedPerTick / motion.turnRadius : 0.0f;
      return std::max(rateLimit, radiusLimit);
    }
    /**
     * Variant C (`adaptiveCrowdHorizon`): uniform grid cell size, contact/approach radii, and hysteresis hold ticks.
     */
    constexpr float kCrowdCellSize = 6.0f;
    constexpr float kCrowdCloseDist = 2.5f;
    constexpr float kCrowdTightDist = 3.5f;
    constexpr float kCrowdScanDist = 6.0f;
    constexpr float kCrowdClosingSpeed = 0.05f; // world units per beat
    constexpr std::int32_t kCrowdHoldTicks = 5;
    /**
     * Variant E (`strictStepFloor`): cos(15 deg) alignment threshold and minimum speed share for cruising floor.
     */
    constexpr float kStrictFloorCos = 0.9659258f;
    constexpr float kStrictFloorSpeedShare = 0.5f;
    /**
     * A point further round than this from the unit's facing is behind it (the sim's cosine of -0.5).
     */
    constexpr float kBackUpAngle = kPi * 2.0f / 3.0f;
    /**
     * The server's steering is followed in the data (FollowSteering) until the unit steps this share of its full-speed
     * step elsewhere for that many beats in a row.
     */
    constexpr float kSteeringMiss = 0.5f;
    constexpr std::int32_t kSteeringMisses = 3;
    /**
     * The simulation starts a ground or naval unit on an order this many beats after the order went in, or later.
     */
    constexpr std::int32_t kLeastSteeredReaction = 2;
    /**
     * A steered unit's correction moves it by at most this share of the step the prediction takes, so it is never drawn
     * backwards or pushed aside. One going slower, or at rest, settles by `kSettlingShare` of what is left a beat: by
     * no less than `kSettlingStep` world units and no more than `kMostSettlingStep` of a full step.
     */
    constexpr float kSteeredCorrection = 1.0f;
    constexpr float kSettlingStep = 0.02f;
    constexpr float kSettlingShare = 0.1f;
    constexpr float kMostSettlingStep = 0.5f;
    /**
     * A unit on the move that is drawn to the side of its place steers back to it: at a point this many world units
     * ahead of its place, by this angle (radians) at most.
     */
    constexpr float kSteersBackAhead = 3.0f;
    constexpr float kSteersBackMost = 0.7f;
    /**
     * A steered unit is handed over to the views once the prediction was wrong for this many beats in a row, by more
     * than this many of the unit's full steps: something else moves it (others in its way, a path the client doesn't
     * know). It is taken back after this many beats within `kForetoldRight` steps.
     */
    constexpr std::int32_t kHandOverBeats = 2;
    constexpr float kForetoldWrong = 1.25f;
    constexpr std::int32_t kTakeBackBeats = 5;
    constexpr float kForetoldRight = 0.5f;
    /**
     * A tick that moves the beat shown on by a beat, and by this much more or less, is its lead changing.
     */
    constexpr float kMostPaceChange = 0.5f;
    /**
     * The step drawn changes by no more a tick than the prediction's own does there and this share of a full step: a
     * prediction that turned out to go another way is left in an arc, not in a step back.
     */
    constexpr float kMostVelocityChange = 0.1f;
    /**
     * It is drawn no faster than this many times its top speed: a correction and a growing lead together made it dash.
     */
    constexpr float kMostDrawnPace = 1.6f;
    /**
     * A unit whose way the client can't work out past its start (a group's place in its formation, a patrol, what an
     * attack-move meets, a point it passes) is led only until the views show it acting on the order. Its lead then goes
     * by this many beats a tick: it is drawn going on at half its pace or more, never back.
     */
    constexpr float kBridgeDown = 0.5f;
    /**
     * The same of a unit on its way with no order of the client's left: slow enough not to be seen as a slower unit.
     */
    constexpr float kNoOrderDown = 0.1f;
    /**
     * It is led for no longer than this many beats past the server's reaction, and not at all while it is drawn this
     * far (world units) off its place already: an order the server is slow to act on drew it away further each click.
     */
    constexpr std::int32_t kLedPastReaction = 2;
    constexpr float kTooFarOffToLead = 0.5f;
    /**
     * With such an order's point this far off its nose or more (degrees), which way it turns round is a guess too: it
     * is left to the views, and so it is for a unit under way sent off alone: the simulation's place and heading for it
     * are not the client's to the last degree. From earlier on where more is guessed: one standing in a crowd often
     * sets off late, and between buildings the side hangs on the gap the server takes.
     */
    constexpr float kAsternDegrees = 177.0f;
    constexpr float kAsternUnsureDegrees = 150.0f;
    /**
     * The server's navigator is done with a route once the unit stands in its end's cell: half a cell to each side.
     */
    constexpr float kEndCell = 0.5f;
    /**
     * A step in the data no longer than this (world units) is a unit at rest.
     */
    constexpr float kRestingStep = 0.01f;
    /**
     * A unit going slower than it is steered by this share of its full-speed step is held back by something.
     */
    constexpr float kHeldBack = 0.05f;
    /**
     * The most corners of a route kept (as many as the path lane carries).
     */
    constexpr std::size_t kMostRouteCorners = 16;

    struct SQuat
    {
      float w = 1.0f;
      float x = 0.0f;
      float y = 0.0f;
      float z = 0.0f;
    };

    [[nodiscard]] SQuat QuatOf(
      const SSynthTransform& t
    ) noexcept
    {
      return {t.qw, t.qx, t.qy, t.qz};
    }

    void SetQuat(
      SSynthTransform& t,
      const SQuat& q
    ) noexcept
    {
      t.qw = q.w;
      t.qx = q.x;
      t.qy = q.y;
      t.qz = q.z;
    }

    [[nodiscard]] SQuat Multiply(
      const SQuat& a,
      const SQuat& b
    ) noexcept
    {
      return {
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
      };
    }

    [[nodiscard]] SQuat Conjugate(
      const SQuat& q
    ) noexcept
    {
      return {q.w, -q.x, -q.y, -q.z};
    }

    [[nodiscard]] SQuat Normalized(
      const SQuat& q
    ) noexcept
    {
      const float length = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
      if (!(length > 1e-6f)) {
        return {};
      }
      return {q.w / length, q.x / length, q.y / length, q.z / length};
    }

    /**
     * `q` scaled towards no rotation: `fraction` 1 keeps it, 0 is none (normalised linear blend, short way).
     */
    [[nodiscard]] SQuat Fade(
      const SQuat& q,
      const float fraction
    ) noexcept
    {
      const float sign = q.w < 0.0f ? -1.0f : 1.0f;
      return Normalized(
        {1.0f - fraction + fraction * q.w * sign, fraction * q.x * sign, fraction * q.y * sign, fraction * q.z * sign}
      );
    }

    /**
     * A turn of `radians` about the world's up axis.
     */
    [[nodiscard]] SQuat AboutUp(
      const float radians
    ) noexcept
    {
      return {std::cos(radians * 0.5f), 0.0f, std::sin(radians * 0.5f), 0.0f};
    }

    /**
     * The heading of the transform's forward (+z) axis on the ground, radians from +z towards +x.
     */
    [[nodiscard]] float YawOf(
      const SQuat& q
    ) noexcept
    {
      // The rotated (0, 0, 1): its x and z.
      const float fx = 2.0f * (q.x * q.z + q.w * q.y);
      const float fz = 1.0f - 2.0f * (q.x * q.x + q.y * q.y);
      return std::atan2(fx, fz);
    }

    [[nodiscard]] float WrapAngle(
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

    [[nodiscard]] float Distance(
      const SSynthTransform& a,
      const SSynthTransform& b
    ) noexcept
    {
      const float dx = a.px - b.px;
      const float dy = a.py - b.py;
      const float dz = a.pz - b.pz;
      return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    /**
     * The length of (x, z). Not std::hypot, a libm call that the simulation's gate refuses (cmake/gates/MathCalls.h);
     * the square root is one instruction.
     */
    [[nodiscard]] float PlaneLength(
      const float x,
      const float z
    ) noexcept
    {
      return std::sqrt(x * x + z * z);
    }

    [[nodiscard]] float GroundDistance(
      const float ax,
      const float az,
      const float bx,
      const float bz
    ) noexcept
    {
      return PlaneLength(ax - bx, az - bz);
    }

    /**
     * The corner ending the leg of a route (from `from` through `along`) nearest to (x, z): where a unit standing there
     * goes on to.
     */
    [[nodiscard]] std::size_t NearestLeg(
      const std::array<float, 2>& from,
      const std::span<const std::array<float, 2>> along,
      const float x,
      const float z
    )
    {
      std::size_t best = 0;
      float bestDistance = std::numeric_limits<float>::max();
      std::array<float, 2> start = from;
      for (std::size_t at = 0; at < along.size(); ++at) {
        const float lx = along[at][0] - start[0];
        const float lz = along[at][1] - start[1];
        const float length2 = lx * lx + lz * lz;
        const float t =
          length2 > 1e-9f ? std::clamp(((x - start[0]) * lx + (z - start[1]) * lz) / length2, 0.0f, 1.0f) : 0.0f;
        const float distance = GroundDistance(x, z, start[0] + lx * t, start[1] + lz * t);
        if (distance <= bestDistance) {
          bestDistance = distance;
          best = at;
        }
        start = along[at];
      }
      return best;
    }

    /**
     * Where the prediction stands in its walk: place, speed (per second), facing and heading (radians).
     */
    struct SWalk
    {
      float x = 0.0f;
      float z = 0.0f;
      float speed = 0.0f;
      float facing = 0.0f;
      float heading = 0.0f;
    };

    /**
     * How far it is from (x, z) to corner `at` of a route and from there to its end.
     */
    [[nodiscard]] float RouteLeft(
      const std::span<const std::array<float, 2>> along,
      const std::size_t at,
      const float x,
      const float z
    ) noexcept
    {
      float left = GroundDistance(x, z, along[at][0], along[at][1]);
      for (std::size_t next = at; next + 1u < along.size(); ++next) {
        left += GroundDistance(along[next][0], along[next][1], along[next + 1u][0], along[next + 1u][1]);
      }
      return left;
    }

    /**
     * Whether the sim backs a unit up to a point `distance` away and `backOff` radians round from its facing: only one
     * that stands or already backs up. One on its way forward turns its front to the point (`CAiPathSpline::Generate`).
     */
    [[nodiscard]] inline bool BacksUp(
      const SPredictMotion& motion,
      const float distance,
      const float backOff,
      const float speed,
      const bool backwards
    ) noexcept
    {
      constexpr float kStandsBelow = 0.01f; // of its top speed
      return !motion.rotatesOnSpot && motion.maxSpeedReverse > 0.0f && distance < motion.backUpDistance &&
        backOff > kBackUpAngle && (backwards || speed <= motion.maxSpeed * kStandsBelow);
    }

    /**
     * Issue #795: one beat along a route, steered at its next corner as the prediction steers at a point, braking by
     * the distance left along the route. `dataSpeed` (per second, or negative for none): no faster than the data shows.
     * Always inlined: its math stays in `Raw`, where the Linux libm gate lists it (tests/linux/libm_allowlist.txt).
     */
    [[gnu::always_inline]] inline void StepAlong(
      SWalk& walk,
      const SPredictMotion& motion,
      const float brake,
      const float dt,
      const float dataSpeed,
      const std::span<const std::array<float, 2>> along,
      std::size_t& at
    )
    {
      while (at + 1u < along.size() && GroundDistance(walk.x, walk.z, along[at][0], along[at][1]) < kCornerReached) {
        ++at;
      }
      const bool last = at + 1u == along.size();
      const float dx = along[at][0] - walk.x;
      const float dz = along[at][1] - walk.z;
      const float distance = PlaneLength(dx, dz);
      const float left = RouteLeft(along, at, walk.x, walk.z);
      if (distance <= kRouteEndReached && last) {
        walk.speed = 0.0f;
        return;
      }
      const float wanted = std::atan2(dx, dz);
      const float backOff = std::abs(WrapAngle(wanted - walk.facing));
      const bool backwards = std::cos(WrapAngle(walk.facing - walk.heading)) < -0.5f;
      const bool reversing =
        (last || (backwards && walk.speed > 0.05f)) && BacksUp(motion, distance, backOff, walk.speed, backwards);
      const float alignTarget = reversing ? WrapAngle(wanted + kPi) : wanted;
      const float turn = WrapAngle(alignTarget - walk.facing);
      const float most = (motion.turnRateDegrees > 0.0f || motion.turnRadius > 0.0f)
        ? EffectiveTurnLimit(motion, walk.speed * dt, dt)
        : std::abs(turn);
      walk.facing = WrapAngle(walk.facing + std::clamp(turn, -most, most));
      const float desiredHeading = reversing ? WrapAngle(walk.facing + kPi) : walk.facing;
      const bool flippingGear = walk.speed > 0.05f && std::cos(WrapAngle(desiredHeading - walk.heading)) < 0.0f;
      if (!flippingGear) {
        walk.heading = desiredHeading;
      }
      const float topSpeed = reversing ? motion.maxSpeedReverse : motion.maxSpeed;
      float target = flippingGear ? 0.0f : (dataSpeed >= 0.0f ? std::min(topSpeed, dataSpeed) : topSpeed);
      if (brake > 0.0f) {
        target = std::min(target, std::sqrt(2.0f * brake * left));
      }
      if (!reversing && !flippingGear && std::abs(WrapAngle(wanted - walk.facing)) > kPi * 0.5f) {
        target = std::min(target, motion.maxSpeed * 0.1f);
      }
      const float up = motion.acceleration > 0.0f ? motion.acceleration * dt : target;
      const float down = brake > 0.0f ? brake * dt : walk.speed;
      walk.speed = std::max(std::clamp(target, walk.speed - down, walk.speed + up), 0.0f);
      const float move = last ? std::min(walk.speed * dt, distance) : walk.speed * dt;
      walk.x += std::sin(walk.heading) * move;
      walk.z += std::cos(walk.heading) * move;
    }
  } // namespace

  std::int32_t COwnUnitPredictor::LeadFromAnswers(
    const std::span<const std::int32_t> leads
  )
  {
    // Until answers come: a round trip of about a beat and the beat the server takes (the median of a quiet link).
    constexpr std::int32_t kFirstLead = 3;
    // An answer this late (2 seconds) waited out a stalled link: it says how long the stall was, not how long an order
    // takes now. Several orders given into one stall all come back so.
    constexpr std::int32_t kStalledLead = 20;
    std::vector<std::int32_t> sorted;
    sorted.reserve(leads.size() + 1u);
    for (const std::int32_t lead : leads) {
      if (lead <= kStalledLead) {
        sorted.push_back(lead);
      }
    }
    if (sorted.size() < 3u) {
      sorted.push_back(kFirstLead);
    }
    const auto middle = sorted.begin() + static_cast<std::ptrdiff_t>((sorted.size() - 1u) / 2u);
    std::nth_element(sorted.begin(), middle, sorted.end());
    return std::max<std::int32_t>(1, *middle);
  }

  void COwnUnitPredictor::SetConfig(
    const SPredictConfig& config
  ) noexcept
  {
    const bool leadModeChanged =
      mConfig.perUnitLead != config.perUnitLead || mConfig.adaptiveCrowdHorizon != config.adaptiveCrowdHorizon;
    const bool perUnitChanged = mConfig.perUnitLead != config.perUnitLead;
    mConfig = config;
    if (leadModeChanged) {
      for (auto& [id, unit] : mUnits) {
        (void)id;
        unit.crowdHoldTicks = 0;
        unit.crowdCapPast = 1;
        if (perUnitChanged) {
          unit.shown = false;
          unit.unitLead = 0.0f;
          unit.unitGap = 0;
          unit.rawFrac = 0.0f;
          unit.ex = unit.ey = unit.ez = 0.0f;
          unit.eq = SSynthTransform{};
        }
      }
    }
  }

  std::int32_t COwnUnitPredictor::Stood(
    const std::int32_t real
  ) const noexcept
  {
    std::int32_t count = mStoodBefore;
    for (const std::array<std::int32_t, 2>& run : mStood) {
      count += std::max(0, std::min(real, run[1]) - run[0] + 1);
    }
    return count;
  }

  std::int32_t COwnUnitPredictor::OrderTick(
    const std::int32_t real
  ) const noexcept
  {
    for (const std::array<std::int32_t, 2>& run : mStood) {
      if (real >= run[0] && real <= run[1]) {
        return Tick(real) + 1;
      }
    }
    return Tick(real);
  }

  void COwnUnitPredictor::OnServerTransform(
    const std::int32_t real,
    const std::uint32_t id,
    const SSynthTransform& at,
    const SPredictMotion& motion
  )
  {
    const std::int32_t beat = Tick(real); // a beat past the newest counts as ticking until `EndServerBeat` says
    SUnit& unit = mUnits[id];
    unit.id = id;
    unit.motion = motion;
    if (const auto waiting = mWaitingPaths.find(id); waiting != mWaitingPaths.end()) {
      // Its route came before the unit did.
      unit.pathBeat = waiting->second.first;
      unit.path = std::move(waiting->second.second);
      mWaitingPaths.erase(waiting);
    }
    if (!unit.history.empty() && unit.history.back().beat >= beat) {
      // The same beat again (a catch-up of one already held): the newer data wins.
      while (!unit.history.empty() && unit.history.back().beat >= beat) {
        unit.history.pop_back();
      }
    }
    unit.history.push_back({beat, at});
  }

  void COwnUnitPredictor::EndServerBeat(
    const std::int32_t real,
    const bool ticked
  )
  {
    const bool stood = real > mNewestReal && !ticked;
    const std::int32_t newestBefore = mNewestReal;
    if (stood) {
      if (!mStood.empty() && mStood.back()[1] == mNewestReal) {
        // The newest beat held had no game time either: nor had the beats between whose views never came.
        mStood.back()[1] = real;
      } else {
        mStood.push_back({real, real});
        if (mStood.size() > kMostStoodRuns) {
          // Kept few, as every beat's lookup walks them: a pause that old lies before anything asked about.
          mStoodBefore += mStood.front()[1] - mStood.front()[0] + 1;
          mStood.erase(mStood.begin());
        }
      }
    }
    mNewestReal = std::max(mNewestReal, real);
    mNewest = Tick(mNewestReal);
    if (stood) {
      // The beat took no game time: what it brought stands for the last beat that ticked, and an order due in it or
      // later goes in that much later in game time.
      for (auto& [id, unit] : mUnits) {
        (void)id;
        if (!unit.history.empty() && unit.history.back().beat > mNewest) {
          SSample kept = unit.history.back();
          kept.beat = mNewest;
          while (!unit.history.empty() && unit.history.back().beat >= mNewest) {
            unit.history.pop_back();
          }
          unit.history.push_back(kept);
        }
        for (SGoal& goal : unit.goals) {
          if (goal.real > newestBefore) {
            goal.beat = OrderTick(goal.real);
          }
        }
      }
    }
    std::erase_if(mWaitingPaths, [this](const auto& waiting) {
      return mNewest - waiting.second.first > kGoalLifeBeats; // its unit never came
    });
    for (auto& [id, unit] : mUnits) {
      (void)id;
      // Goals the data holds: only the newest of them stays (the destination the prediction stops at).
      std::int32_t newestHeld = -1;
      std::uint64_t newestHeldCommand = 0;
      for (const SGoal& goal : unit.goals) {
        if (goal.answered && LeadsFrom(unit, goal) <= mNewest && goal.command >= newestHeldCommand) {
          newestHeldCommand = goal.command;
          newestHeld = goal.beat;
        }
      }
      // The newest order in the data: once the unit acts on it there, how long that took (ReactionBeats).
      SGoal* held = nullptr;
      for (SGoal& goal : unit.goals) {
        if (goal.answered && LeadsFrom(unit, goal) <= mNewest && (held == nullptr || goal.command > held->command)) {
          held = &goal;
        }
      }
      if (
        held != nullptr && held->kind == EGoal::Move && !held->reactionSeen && unit.motion.maxSpeed > 0.0f &&
        !unit.motion.hover && // (an aircraft's start is its own: kHoverReactionBeats)
        SteersAsServer(unit) &&
        (!SteadyBefore(unit, held->beat) ||
         (mNewest >= held->beat + kLeastSteeredReaction - 1 && ReactedSince(unit, held->beat) &&
          FirstChangedStep(unit, held->beat) < held->beat + kLeastSteeredReaction))
      ) {
        // Turning, speeding up or braking when the order went in, it shows no beat the order's own motion begins at:
        // taken for that, the turn it was in measured no reaction at all, and every later order was started two beats
        // early. It is expected to act when the others did. (So is one whose motion changed sooner than the simulation
        // starts an order: a corner, a unit in its way, its place in a formation.)
        if (mNewest >= held->beat + mReactionBeats) {
          held->reactionSeen = true;
          held->actedFrom = held->beat + mReactionBeats;
        }
      } else if (
        held != nullptr && held->kind == EGoal::Move && !held->reactionSeen && unit.motion.maxSpeed > 0.0f &&
        !unit.motion.hover && mNewest - held->beat < kStartGraceBeats && ReactedSince(unit, held->beat)
      ) {
        held->reactionSeen = true;
        ++mStats.reactionsMeasured;
        held->actedFrom = FirstChangedStep(unit, held->beat);
        mReactions.push_back(std::max(0, held->actedFrom - held->beat));
        if (mReactions.size() > kReactionWindow) {
          mReactions.pop_front();
        }
        std::vector<std::int32_t> sorted(mReactions.begin(), mReactions.end());
        std::nth_element(
          sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2u), sorted.end()
        );
        mReactionBeats = sorted[sorted.size() / 2u];
      }
      if (held != nullptr && held->sideOpen && held->actedFrom >= 0 && held->actedFrom <= mNewest) {
        held->sideOpen = SideStillOpen(unit, *held);
      }
      if (held != nullptr && held->kind == EGoal::Move && held->actedFrom >= 0 && SteersAsServer(unit)) {
        FollowSteering(unit, *held);
      }
      if (SteersAsServer(unit)) {
        Foretold(unit);
      }
      SSynthTransform now;
      const bool known = AuthAt(unit, mNewest, now);
      // A Stop the data shows braking ends when the data's unit speeds up again: an order the client doesn't predict
      // (an attack, a patrol, a queued move), a script, a transport. Kept for its braking time, it held the unit at
      // the data's place without its lead and let it catch up when it ran out.
      SSynthTransform last;
      if (known && AuthAt(unit, mNewest - 1, last) && Distance(last, now) <= kMaxSynthStep) {
        const float step = PlaneLength(now.px - last.px, now.pz - last.pz);
        for (SGoal& goal : unit.goals) {
          if (goal.kind == EGoal::Stop && goal.answered && mNewest > StopShownFrom(goal)) {
            goal.slowest = std::min(goal.slowest, step);
            goal.movedOn = goal.movedOn || step > goal.slowest + kSteadyStepSpread;
          }
        }
      }
      if (unit.motion.hover) {
        // The place a Stop flies it at, while the data still holds the two beats that say it.
        for (SGoal& goal : unit.goals) {
          const std::int32_t before = goal.beat + kHoverStopReactionBeats - 1;
          SSynthTransform held;
          float vx = 0.0f;
          float vz = 0.0f;
          if (
            goal.kind == EGoal::Stop && goal.answered && !goal.anchored && before <= mNewest &&
            AuthAt(unit, before, held) && HoverStepAt(unit, before, vx, vz)
          ) {
            goal.x = held.px + vx * kHoverStopAheadSeconds;
            goal.z = held.pz + vz * kHoverStopAheadSeconds;
            goal.anchored = true;
          }
          if (
            goal.kind == EGoal::Move && goal.answered && goal.underWay == 0 && goal.beat <= mNewest &&
            HoverStepAt(unit, goal.beat, vx, vz)
          ) {
            goal.underWay = PlaneLength(vx, vz) > kHoverSettledSpeed ? 1 : -1;
          }
        }
      }
      std::erase_if(unit.goals, [&](const SGoal& goal) {
        if (!goal.answered || goal.beat > mNewest) {
          return false;
        }
        if (goal.command < newestHeldCommand) {
          return true;
        }
        if (goal.kind == EGoal::Stop && unit.motion.hover) {
          // A hover aircraft's Stop flies it at a place ahead: done once the data shows it settled, or after the
          // time that takes.
          if (mNewest - goal.beat >= kHoverStopBeats) {
            return true;
          }
          float vx = 0.0f;
          float vz = 0.0f;
          return mNewest - goal.beat >= kStartGraceBeats && HoverStepAt(unit, mNewest, vx, vz) &&
            PlaneLength(vx, vz) < kHoverSettledSpeed;
        }
        if (goal.kind == EGoal::Stop) {
          // A stop has no point to arrive at: it is done once the unit has had the time to brake from its full speed.
          // Kept longer, it would stand for the unit's order while the server moves the unit on something else.
          const float brake = unit.motion.brake > 0.0f ? unit.motion.brake : unit.motion.acceleration;
          const std::int32_t braking = brake > 0.0f && mConfig.beatSeconds > 0.0f
            ? static_cast<std::int32_t>(std::ceil(unit.motion.maxSpeed / (brake * mConfig.beatSeconds))) + 2
            : 0;
          return goal.movedOn || mNewest - goal.beat >= std::max(kStartGraceBeats, std::min(braking, kGoalLifeBeats));
        }
        if (goal.kind == EGoal::Other) {
          // Held while the data may still show the old order's motion; then the unit has no order of the client's.
          return mNewest - goal.beat >= kStartGraceBeats;
        }
        if (mNewest - goal.beat > kGoalLifeBeats) {
          return true;
        }
        if (
          unit.motion.hover && goal.kind == EGoal::Move && unit.lead > 0.0f && mNewest - goal.beat >= kStartGraceBeats
        ) {
          float vx = 0.0f;
          float vz = 0.0f;
          if (HoverStepAt(unit, mNewest, vx, vz) && PlaneLength(vx, vz) < kHoverSettledSpeed) {
            return true;
          }
        }
        if (!known || newestHeld < 0) {
          return false;
        }
        if (goal.actedFrom < 0 && unit.motion.idle && mNewest > goal.beat) {
          return true; // the sim took the order and let it go at once: it can't be carried out
        }
        const float away = GroundDistance(now.px, now.pz, goal.x, goal.z);
        if (away >= kArrived || !SteersAsServer(unit) || goal.guessed || goal.goesOn) {
          // (A hover aircraft may only pass the place guessed for it, on the way to its own: it is done when it rests.)
          return away < kArrived && !(goal.guessed && unit.motion.hover);
        }
        if (goal.actedFrom < 0) {
          return mNewest - goal.beat >= kStartGraceBeats; // it hasn't set off yet
        }
        // Steered as the server steers it, a unit is led to its point until the data has it at rest there or going
        // away again: let go of sooner, it was carried on past the point by its motion and drawn back.
        if (!AuthAt(unit, mNewest - 1, last)) {
          return true;
        }
        const float step = PlaneLength(now.px - last.px, now.pz - last.pz);
        return step < kRestingStep || GroundDistance(last.px, last.pz, goal.x, goal.z) + kRestingStep < away;
      });
      Trim(unit);
    }
  }

  void COwnUnitPredictor::Forget(
    const std::uint32_t id
  )
  {
    mUnits.erase(id);
    mWaitingPaths.erase(id);
  }

  void COwnUnitPredictor::OnServerPath(
    const std::int32_t real,
    const std::uint32_t id,
    const std::span<const std::array<float, 2>> corners
  )
  {
    const std::int32_t beat = Tick(real);
    ++mStats.paths;
    const std::size_t kept = std::min(corners.size(), kMostRouteCorners);
    const auto found = mUnits.find(id);
    if (found == mUnits.end()) {
      // The server sends a route once: it waits for its unit's first transform.
      ++mStats.pathsUnknown;
      if (kept == 0u) {
        mWaitingPaths.erase(id);
      } else {
        mWaitingPaths[id] = {beat, {corners.begin(), corners.begin() + static_cast<std::ptrdiff_t>(kept)}};
      }
      return;
    }
    SUnit& unit = found->second;
    if (kept == 0u && !unit.path.empty()) {
      unit.pathEnd = {unit.path.back()};
      unit.pathEndBeat = unit.pathBeat;
    }
    unit.path.assign(corners.begin(), corners.begin() + static_cast<std::ptrdiff_t>(kept));
    unit.pathBeat = beat;
  }

  void COwnUnitPredictor::ForgetPaths()
  {
    mWaitingPaths.clear();
    for (auto& [id, unit] : mUnits) {
      (void)id;
      unit.path.clear();
      unit.pathBeat = -1;
      unit.pathEndBeat = -1;
    }
  }

  void COwnUnitPredictor::AimApproach(
    const std::uint32_t id,
    const SUnit& unit,
    const SSynthTransform& at,
    const float x,
    const float y,
    const float z,
    const float reach,
    SGoal& goal
  )
  {
    const float dx = x - at.px;
    const float dz = z - at.pz;
    const float distance = PlaneLength(dx, dz);
    // (A hover aircraft circles what it attacks: no point to fly it to.)
    if (unit.motion.hover || reach < 0.0f || distance <= reach + kApproachMargin) {
      goal.kind = EGoal::Other;
      return;
    }
    goal.kind = EGoal::Move;
    goal.x = x - dx / distance * reach;
    goal.y = y;
    goal.z = z - dz / distance * reach;
    goal.guessed = true;
    goal.approach = true;
    if (mPlanner) {
      mPlanner(id, at.px, at.pz, goal.x, goal.z, goal.route);
      goal.routeFrom = {at.px, at.pz};
      if (goal.route.size() > kMostRouteCorners) {
        goal.route.resize(kMostRouteCorners);
      }
      mStats.routesGuessed += goal.route.empty() ? 0u : 1u;
    }
  }

  bool COwnUnitPredictor::StandsAt(
    const SUnit& unit,
    const SSynthTransform& at,
    const float x,
    const float z
  ) const
  {
    SSynthTransform before;
    return SteersAsServer(unit) && unit.motion.sizeX > 0 && unit.motion.sizeZ > 0 &&
      AuthAt(unit, mNewest - 1, before) && GroundDistance(before.px, before.pz, at.px, at.pz) <= kRestingStep &&
      SameOriginCell(unit.motion.sizeX, unit.motion.sizeZ, at.px, at.pz, x, z);
  }

  void COwnUnitPredictor::OnCommandSent(
    SSentCommand command
  )
  {
    ++mStats.commands;
    const std::uint64_t sequence = ++mSent;
    for (const std::uint32_t id : command.behind) {
      if (const auto found = mUnits.find(id); found != mUnits.end() && !found->second.goals.empty()) {
        found->second.goals.back().goesOn = true;
      }
    }
    if (command.move && mConfig.enabled) {
      ++mStats.moveCommands;
      // A group keeps its shape around the click (the sim forms it up there): each unit's goal is the target plus its
      // offset from the group's middle, pulled in to a radius that grows with the group.
      struct SMember
      {
        std::uint32_t id = 0;
        SUnit* unit = nullptr;
        SSynthTransform at;
        const SSentCommand::SFirstTarget* first = nullptr;
      };
      std::vector<SMember> group;
      float cx = 0.0f;
      float cz = 0.0f;
      for (std::size_t member = 0; member < command.ids.size(); ++member) {
        const std::uint32_t id = command.ids[member];
        const auto found = mUnits.find(id);
        SSynthTransform at;
        if (found == mUnits.end() || !found->second.motion.leads || !AuthAt(found->second, mNewest, at)) {
          continue;
        }
        if (command.queued && !found->second.goals.empty()) {
          found->second.goals.back().goesOn = true;
          continue; // it has an order of ours the views may not show yet: this one waits behind it
        }
        const bool hasFirst = member < command.first.size() && command.first[member].has_value();
        group.push_back({id, &found->second, at, hasFirst ? &*command.first[member] : nullptr});
        cx += at.px;
        cz += at.pz;
      }
      if (!group.empty()) {
        cx /= static_cast<float>(group.size());
        cz /= static_cast<float>(group.size());
      }
      const float radius = kGroupSpacing * std::sqrt(static_cast<float>(group.size()));
      for (auto& [id, unit, at, first] : group) {
        float ox = group.size() > 1u ? at.px - cx : 0.0f;
        float oz = group.size() > 1u ? at.pz - cz : 0.0f;
        const float length = PlaneLength(ox, oz);
        if (length > radius && length > 1e-6f) {
          ox *= radius / length;
          oz *= radius / length;
        }
        SGoal goal;
        goal.command = sequence;
        goal.order = command.order;
        goal.x = command.x + ox;
        goal.y = command.y;
        goal.z = command.z + oz;
        goal.real = command.expectedBeat;
        goal.beat = OrderTick(goal.real);
        goal.guessed = group.size() > 1u || command.guess || (command.engages && SteersAsServer(*unit));
        goal.approach = command.guess || command.engages;
        if (unit->motion.hover && (command.guess || command.engages || command.inFormation)) {
          // An aircraft on patrol turns back before its point, one on an attack-move circles what it meets, and one
          // in a formation follows its place in it: the data shows all three.
          goal.kind = EGoal::Other;
        } else if (first != nullptr) {
          // It goes for that first, and stands where it is when that is in reach (an engineer among trees, which was
          // drawn driving off towards the point for a second and then back).
          AimApproach(id, *unit, at, first->x, first->y, first->z, first->reach, goal);
        } else if (group.size() == 1u && StandsAt(*unit, at, goal.x, goal.z)) {
          // The server's unit is there already and stays: driven to the point itself it went out and slid back.
          goal.kind = EGoal::Other;
        } else if (mPlanner && !unit->motion.hover) {
          mPlanner(id, at.px, at.pz, goal.x, goal.z, goal.route);
          goal.routeFrom = {at.px, at.pz};
          if (goal.route.size() > kMostRouteCorners) {
            goal.route.resize(kMostRouteCorners);
          }
          mStats.routesGuessed += goal.route.empty() ? 0u : 1u;
          if (!goal.guessed && mWayUnsure) {
            goal.wayUnsure = goal.route.empty() ? mWayUnsure(id, at.px, at.pz, {{goal.x, goal.z}})
                                                : mWayUnsure(id, at.px, at.pz, goal.route);
          }
        }
        goal.slot = group.size() > 1u && first == nullptr && goal.route.empty();
        unit->goals.push_back(std::move(goal));
      }
    } else if ((command.approach || command.other) && mConfig.enabled) {
      // An order towards a target (an attack, a build, a reclaim) starts as a move does: the unit turns to the target
      // and gets going. Where it ends is the sim's to say (in range, at its place around a building), so the point is
      // only steered at until the data shows the unit on its way. A unit in reach already, and any other order that
      // replaces a unit's orders, takes the unit off what it was shown doing: it goes by the data's motion.
      mStats.approachCommands += command.approach ? 1u : 0u;
      mStats.otherCommands += command.other ? 1u : 0u;
      for (std::size_t member = 0; member < command.ids.size(); ++member) {
        const std::uint32_t id = command.ids[member];
        const auto found = mUnits.find(id);
        SSynthTransform at;
        if (found == mUnits.end() || !found->second.motion.leads || !AuthAt(found->second, mNewest, at)) {
          continue;
        }
        if (command.queued && !found->second.goals.empty()) {
          found->second.goals.back().goesOn = true;
          continue;
        }
        SGoal goal;
        goal.command = sequence;
        goal.order = command.order;
        goal.real = command.expectedBeat;
        goal.beat = OrderTick(goal.real);
        const float reach = command.approach && member < command.reach.size() ? command.reach[member] : -1.0f;
        AimApproach(id, found->second, at, command.x, command.y, command.z, reach, goal);
        found->second.goals.push_back(std::move(goal));
      }
    } else if (command.stop && mConfig.enabled) {
      // A stop brakes the unit where it goes: carried on instead, it ran past where the server rests it for a round
      // trip and then crept back.
      ++mStats.stopCommands;
      for (const std::uint32_t id : command.ids) {
        const auto found = mUnits.find(id);
        if (found == mUnits.end() || !found->second.motion.leads) {
          continue;
        }
        SGoal goal;
        goal.kind = EGoal::Stop;
        goal.command = sequence;
        goal.order = command.order;
        goal.real = command.expectedBeat;
        goal.beat = OrderTick(goal.real);
        if (mNewest >= 0) {
          goal.stopStart = mNewest;
        }
        found->second.goals.push_back(std::move(goal));
      }
    }
    mPending.push_back(
      {sequence, command.move || command.stop || command.approach || command.other, std::move(command.ids)}
    );
  }

  bool COwnUnitPredictor::ActsOn(
    const std::uint32_t id,
    const std::int32_t order,
    const bool firstInViews
  ) const
  {
    const auto found = mUnits.find(id);
    if (found != mUnits.end() && !found->second.goals.empty()) {
      const SGoal& last = found->second.goals.back();
      if (order != 0 && last.order == order) {
        return true;
      }
      if (last.actedFrom < 0) {
        return false; // it was given another since, which the views don't show it acting on yet
      }
    }
    return firstInViews;
  }

  void COwnUnitPredictor::OnCommandAnswered(
    const std::optional<std::int32_t> beat
  )
  {
    ++mStats.answered;
    if (mPending.empty()) {
      ++mStats.answerOrderLost;
      return;
    }
    const SPending pending = std::move(mPending.front());
    mPending.pop_front();
    if (!beat) {
      ++mStats.refused;
    }
    if (!pending.tracked) {
      return;
    }
    for (const std::uint32_t id : pending.ids) {
      const auto found = mUnits.find(id);
      if (found == mUnits.end()) {
        continue;
      }
      std::vector<SGoal>& goals = found->second.goals;
      if (!beat) {
        std::erase_if(goals, [&](const SGoal& goal) {
          return goal.command == pending.sequence;
        });
        continue;
      }
      for (SGoal& goal : goals) {
        if (goal.command == pending.sequence) {
          goal.real = *beat;
          goal.beat = OrderTick(goal.real);
          goal.answered = true;
        }
      }
    }
  }

  void COwnUnitPredictor::OnCommandsSentAgain(
    const std::size_t count
  )
  {
    // What they do to the units is known already: only their answers are to pair up.
    for (std::size_t index = 0; index < count; ++index) {
      mPending.push_front(SPending{});
    }
  }

  void COwnUnitPredictor::BeginDisplay(
    const std::int32_t displayBeat,
    const std::int32_t leadBeats,
    const bool advanced
  )
  {
    const std::int32_t lead = mConfig.enabled ? std::clamp(leadBeats, 0, std::max(0, mConfig.maxLeadBeats)) : 0;
    mLedReal = displayBeat + lead;
    mLowestReal = displayBeat;
    mDisplayBeat = Tick(mLedReal);
    mLowestDisplay = Tick(displayBeat);
    // Nothing moves on this tick when the beat own units are shown at went through beats without game time since the
    // last one, or lies past the newest view while the game stands there. The second holds a tick whose view is late
    // or lost too: counted as game time, each such tick in a pause drew the units a step on.
    const std::int32_t stood = Stood(mLedReal);
    mHeld = stood > mLedStood || (Standing() && mLedReal >= mNewestReal);
    mLedStood = stood;
    mAdvanced = advanced;

    if (mConfig.enabled && mConfig.perUnitLead && mConfig.adaptiveCrowdHorizon && mAdvanced && mNewest >= 0 && !mHeld) {
      const auto cellKey = [](const std::int32_t cx, const std::int32_t cz) -> std::int64_t {
        return (static_cast<std::int64_t>(cx) << 32) | static_cast<std::uint32_t>(cz);
      };
      const auto hashKey = [](std::uint64_t k) -> std::size_t {
        k ^= k >> 33;
        k *= 0xff51afd7ed558ccdULL;
        k ^= k >> 33;
        k *= 0xc4ceb9fe1a85ec53ULL;
        k ^= k >> 33;
        return static_cast<std::size_t>(k);
      };
      mCrowdEntries.clear();
      if (mCrowdEntries.capacity() < mUnits.size()) {
        mCrowdEntries.reserve(mUnits.size());
      }
      std::size_t tableSize = 16u;
      const std::size_t needed = mUnits.size() * 2u;
      while (tableSize < needed) {
        tableSize <<= 1u;
      }
      mCrowdBuckets.assign(tableSize, SCrowdBucket{});
      const std::size_t mask = tableSize - 1u;
      const auto findBucket = [&](const std::int64_t key) -> std::size_t {
        std::size_t slot = hashKey(static_cast<std::uint64_t>(key)) & mask;
        while (mCrowdBuckets[slot].occupied && mCrowdBuckets[slot].key != key) {
          slot = (slot + 1u) & mask;
        }
        return slot;
      };
      for (auto& [id, unit] : mUnits) {
        (void)id;
        if (!unit.motion.leads || unit.motion.maxSpeed <= 0.0f || unit.motion.hover) {
          unit.crowdHoldTicks = 0;
          continue;
        }
        SSynthTransform cur;
        if (!AuthAt(unit, mNewest, cur)) {
          unit.crowdHoldTicks = 0;
          continue;
        }
        float vx = 0.0f;
        float vz = 0.0f;
        SSynthTransform prv;
        if (AuthAt(unit, mNewest - 1, prv) && Distance(prv, cur) <= kMaxSynthStep) {
          vx = cur.px - prv.px;
          vz = cur.pz - prv.pz;
        }
        const auto cx = static_cast<std::int32_t>(std::floor(cur.px / kCrowdCellSize));
        const auto cz = static_cast<std::int32_t>(std::floor(cur.pz / kCrowdCellSize));
        const std::int64_t key = cellKey(cx, cz);
        const std::size_t slot = findBucket(key);
        SCrowdBucket& bucket = mCrowdBuckets[slot];
        if (!bucket.occupied) {
          bucket.occupied = true;
          bucket.key = key;
          bucket.head = -1;
        }
        const auto idx = static_cast<std::int32_t>(mCrowdEntries.size());
        mCrowdEntries.push_back({cur.px, cur.pz, vx, vz, &unit, cx, cz, bucket.head});
        bucket.head = idx;
      }
      for (std::size_t i = 0; i < mCrowdEntries.size(); ++i) {
        const SCrowdEntry& self = mCrowdEntries[i];
        bool clamped = false;
        std::int32_t cap = 1;
        for (std::int32_t dxCell = -1; dxCell <= 1 && cap > 0; ++dxCell) {
          for (std::int32_t dzCell = -1; dzCell <= 1 && cap > 0; ++dzCell) {
            const std::size_t slot = findBucket(cellKey(self.cx + dxCell, self.cz + dzCell));
            const SCrowdBucket& bucket = mCrowdBuckets[slot];
            if (!bucket.occupied) {
              continue;
            }
            for (std::int32_t j = bucket.head; j >= 0; j = mCrowdEntries[static_cast<std::size_t>(j)].next) {
              if (static_cast<std::size_t>(j) == i) {
                continue;
              }
              const SCrowdEntry& other = mCrowdEntries[static_cast<std::size_t>(j)];
              const float dx = other.x - self.x;
              const float dz = other.z - self.z;
              const float dist = PlaneLength(dx, dz);
              if (dist < kCrowdCloseDist) {
                clamped = true;
                cap = 0;
                break;
              }
              if (dist < kCrowdScanDist && dist > 1e-4f) {
                const float closing = ((self.vx - other.vx) * dx + (self.vz - other.vz) * dz) / dist;
                if (closing > kCrowdClosingSpeed) {
                  clamped = true;
                  cap = std::min(cap, dist < kCrowdTightDist ? 0 : 1);
                }
              }
            }
          }
        }
        if (clamped) {
          self.unit->crowdHoldTicks = kCrowdHoldTicks;
          self.unit->crowdCapPast = cap;
        } else if (self.unit->crowdHoldTicks > 0) {
          --self.unit->crowdHoldTicks;
        }
      }
    }
  }

  void COwnUnitPredictor::FaceDrawnStep(
    SUnit& unit,
    const std::int32_t beat,
    const float fracLead,
    const SSynthTransform& raw,
    SSynthTransform& shown
  )
  {
    // Issue #795: a correction fades as an offset of the place alone, so while it faded the unit was drawn moving
    // across its facing, sliding sideways. On the move, the drawn facing keeps to the drawn step the angle the
    // prediction's own facing keeps to its own step (none going forward, half a turn reversing), within the unit's turn
    // rate. The turn joins the rotation correction, so it fades with it once the unit stops or slows, never snapping
    // back. A tick that doesn't follow on from the last (the lead changed) has no step of the unit's own to go by.
    const float least = kFacingStepShare * unit.motion.maxSpeed * mConfig.beatSeconds;
    const float sx = shown.px - unit.shownAt.px;
    const float sz = shown.pz - unit.shownAt.pz;
    const float beatStep = mConfig.perUnitLead
      ? (static_cast<float>(beat) + fracLead) - (static_cast<float>(unit.rawBeat) + unit.rawFrac)
      : static_cast<float>(beat - unit.rawBeat);
    const bool stepFollows = mConfig.perUnitLead ? beatStep > 1e-3f : beat == unit.rawBeat + 1;
    // Prevent impossible single-tick yaw snaps past `TurnRate` when skipping the full facing/slide adjustment,
    // including ticks where `perUnitLead` drops `effLead` (`beatStep <= 0`, `stepFollows == false`).
    // Fixed 1-beat ceiling matches the main turn clamp below so per-display-call yaw changes never exceed one tick.
    const auto clampShownTurn = [&]() {
      if (unit.motion.turnRateDegrees <= 0.0f) {
        return;
      }
      const float drawnYaw = YawOf(QuatOf(unit.shownAt));
      const float turnSpeed = std::min(PlaneLength(sx, sz), unit.motion.maxSpeed * mConfig.beatSeconds);
      const float maxTurn = EffectiveTurnLimit(unit.motion, turnSpeed, mConfig.beatSeconds);
      const float rawTurn = WrapAngle(YawOf(QuatOf(shown)) - drawnYaw);
      if (std::abs(rawTurn) > maxTurn) {
        const float clamped = WrapAngle(drawnYaw + std::clamp(rawTurn, -maxTurn, maxTurn));
        SetQuat(shown, Normalized(Multiply(AboutUp(WrapAngle(clamped - YawOf(QuatOf(shown)))), QuatOf(shown))));
        SetQuat(unit.eq, Normalized(Multiply(QuatOf(shown), Conjugate(QuatOf(raw)))));
      }
    };
    if (least <= 0.0f || PlaneLength(sx, sz) < least || !stepFollows) {
      clampShownTurn();
      return;
    }
    // The prediction's facing against its own step, both from what the client holds now (the last tick's place as
    // shown then can hold data since corrected, a step that isn't the unit's).
    float offset = 0.0f;
    float slideMost = kMostSlide; // the data's own slide, when it shows more (a unit pushed in a crowd)
    bool moving = false;          // the prediction moves the unit this tick: only then is its step held
    SSynthTransform before;
    const bool gotBefore =
      mConfig.perUnitLead ? RawBetween(unit, unit.rawBeat, unit.rawFrac, before) : Raw(unit, unit.rawBeat, before);
    if (gotBefore) {
      const float rx = raw.px - before.px;
      const float rz = raw.pz - before.pz;
      if (PlaneLength(rx, rz) >= least) {
        // A step against the unit's own motion is a correction drawing it back: it doesn't turn the unit around.
        if (sx * rx + sz * rz < 0.0f) {
          clampShownTurn();
          return;
        }
        // A land unit drives forward or reverses: an angle in between is data that jumped, not the unit's motion.
        moving = true;
        const float off = std::abs(WrapAngle(YawOf(QuatOf(raw)) - std::atan2(rx, rz)));
        offset = off > kPi * 0.5f ? kPi : 0.0f;
        slideMost = std::max(slideMost, off > kPi * 0.5f ? kPi - off : off);
      }
    }
    const float drawnYaw = YawOf(QuatOf(unit.shownAt));
    float turn = WrapAngle(std::atan2(sx, sz) + offset - drawnYaw);
    if (unit.motion.turnRateDegrees > 0.0f) {
      const float turnSpeed = std::min(PlaneLength(sx, sz), unit.motion.maxSpeed * mConfig.beatSeconds);
      const float most = EffectiveTurnLimit(unit.motion, turnSpeed, mConfig.beatSeconds);
      turn = std::clamp(turn, -most, most);
    }
    float wanted = WrapAngle(drawnYaw + turn);
    // The step keeps to the facing as the unit turns: a new view can turn the drawn path faster than the unit turns,
    // and it then moved across its facing, sliding sideways. What it may not draw yet stays in the correction, drawn
    // once it faces that way.
    const float travel = wanted - offset;
    const float fx = std::sin(travel);
    const float fz = std::cos(travel);
    const float along = sx * fx + sz * fz;
    const float side = sx * fz - sz * fx; // across the facing, to its right
    // A step that goes back past the unit's side is left alone: held, the unit stood turning on the spot while what it
    // held grew, then went the whole way at once.
    const float sideMost = along * std::tan(std::min(slideMost, kPi * 0.49f));
    if (mConfig.stepKeepsFacing && moving && along > 0.0f && std::abs(side) > sideMost) {
      // The share of the side past `sideMost` held back: all of it, or what keeps the correction within its most.
      const float excess = side - std::clamp(side, -sideMost, sideMost);
      const float heldMost = kMostHeldSeconds * unit.motion.maxSpeed;
      const auto heldWith = [&](const float share) {
        return PlaneLength(unit.ex - share * excess * fz, unit.ez + share * excess * fx);
      };
      float share = 1.0f;
      if (heldWith(1.0f) > heldMost) {
        float low = 0.0f;
        float high = 1.0f;
        for (int i = 0; i < 12; ++i) {
          const float mid = 0.5f * (low + high);
          (heldWith(mid) > heldMost ? high : low) = mid;
        }
        share = heldWith(low) <= heldMost ? low : 0.0f;
      }
      if (share > 0.0f) {
        // The step loses that much of its side; the correction keeps it (the place is the data's plus the correction).
        unit.ex -= share * excess * fz;
        unit.ez += share * excess * fx;
        shown.px -= share * excess * fz;
        shown.pz += share * excess * fx;
        ++mStats.slidesHeld;
        // Re-clamp yaw to the final drawn step after holding back sideways motion so speed-dependent turnRadius
        // limits are never exceeded on the shortened step.
        if (unit.motion.turnRateDegrees > 0.0f && unit.motion.turnRadius > 0.0f) {
          const float finalStep = PlaneLength(shown.px - unit.shownAt.px, shown.pz - unit.shownAt.pz);
          const float finalTurnSpeed = std::min(finalStep, unit.motion.maxSpeed * mConfig.beatSeconds);
          const float finalMost = EffectiveTurnLimit(unit.motion, finalTurnSpeed, mConfig.beatSeconds);
          if (std::abs(turn) > finalMost) {
            turn = std::clamp(turn, -finalMost, finalMost);
            wanted = WrapAngle(drawnYaw + turn);
          }
        }
      }
    }
    SetQuat(shown, Normalized(Multiply(AboutUp(WrapAngle(wanted - YawOf(QuatOf(shown)))), QuatOf(shown))));
    SetQuat(unit.eq, Normalized(Multiply(QuatOf(shown), Conjugate(QuatOf(raw)))));
  }

  namespace
  {
    /**
     * The prediction can ease a stationary unit to a new position or pull a
     * moving one back. Compare the drawn displacement with the drive step
     * evaluated against the same history. Never pass those positions to FX.
     */
    struct SDriveStep
    {
      float x = 0.f, z = 0.f;
      bool snap = false;

      bool Correction(
        float dx,
        float dz,
        float fullStep
      ) const
      {
        // A discontinuity can itself be extrapolated for a frame.
        const float reach = .16f + 1.8f * fullStep;
        return snap || (fullStep > 0.f && x * x + z * z > reach * reach) ||
          (dx * dx + dz * dz > 1e-6f && (x * x + z * z <= 1e-6f || dx * x + dz * z <= 0.f));
      }
    };
  } // namespace

  bool COwnUnitPredictor::Display(
    const std::uint32_t id,
    SSynthTransform& last,
    SSynthTransform& cur
  )
  {
    SDriveStep drive;
    mDisplayCorrection = false;
    const auto found = mUnits.find(id);
    if (found == mUnits.end()) {
      return false;
    }
    SUnit& unit = found->second;
    if (!unit.motion.leads || !mConfig.enabled) {
      mDisplayCorrection = unit.shown;
      unit.shown = false; // shown with everything else from here on
      return false;
    }
    if (unit.motion.hover) {
      return DisplayHover(unit, last, cur);
    }
    if (SteersAsServer(unit)) {
      return DisplaySteered(unit, last, cur);
    }
    if (!mAdvanced || mHeld) {
      // A beat with no display time, or beats that come without game time (a pause, the game over): hold what the
      // screen shows. Carried on from a unit the data holds still, a led unit rolled back to the server's place when
      // the game paused and ran to catch up when it went on.
      if (!unit.shown) {
        return false;
      }
      mStats.heldUnticked += mAdvanced ? 1u : 0u;
      last = unit.shownAt;
      cur = unit.shownAt;
      return true;
    }
    const bool usePerUnit = mConfig.perUnitLead;
    std::int32_t beat = mDisplayBeat;
    float fracLead = 0.0f;
    float chosenLead = static_cast<float>(std::max(mDisplayBeat - mLowestDisplay, 0));
    std::int32_t gap = 0;
    SSynthTransform raw;
    if (usePerUnit) {
      const float full = static_cast<float>(std::max(mDisplayBeat - mLowestDisplay, 0));
      const float behind = static_cast<float>(std::max(mNewest - mLowestDisplay, 0));
      // With `adaptiveCrowdHorizon` (Variant C), isolated units keep `full` (matching vanilla Move & Stop latency
      // with zero extrapolation error in open space), while close/approaching units clamp down to `behind + 0..1`.
      const float base = mConfig.adaptiveCrowdHorizon
        ? full
        : std::min(full, behind + static_cast<float>(std::max(0, mConfig.basePastNewest)));
      bool freshMove = false;
      bool activeStop = false;
      const SGoal* newestGoal = nullptr;
      for (const SGoal& goal : unit.goals) {
        if (newestGoal == nullptr || goal.command > newestGoal->command) {
          newestGoal = &goal;
        }
      }
      if (newestGoal != nullptr) {
        if (newestGoal->kind == EGoal::Stop) {
          activeStop = !newestGoal->answered || (mNewest - newestGoal->beat < kStartGraceBeats && !newestGoal->movedOn);
        } else if (newestGoal->kind == EGoal::Move) {
          freshMove = !newestGoal->answered || (mNewest - newestGoal->beat < kMinFreshBeats) ||
            (mNewest - newestGoal->beat < kStartGraceBeats && !newestGoal->reactionSeen);
        }
      }
      gap = (mLedReal - mLowestReal) - (mDisplayBeat - mLowestDisplay);
      const float before = unit.shown ? std::max(unit.unitLead - static_cast<float>(gap - unit.unitGap), 0.0f) : base;
      // On a Stop, never ramp `unitLead` upward (which shifts time forward and creates a +45% forward surge).
      float wanted = freshMove ? full : (activeStop ? std::min(before, std::max(base, 0.0f)) : base);
      // Do not choke a fresh player click (`freshMove`) in a tight spawn grid or formation.
      if (mConfig.adaptiveCrowdHorizon && unit.crowdHoldTicks > 0 && !freshMove) {
        const float crowdCap = std::min(full, behind + static_cast<float>(std::max(0, unit.crowdCapPast)));
        wanted = std::min(wanted, crowdCap);
      }
      chosenLead = wanted;
      if (std::abs(wanted - before) > 1e-4f) {
        SSynthTransform kept;
        SSynthTransform changed;
        const float keptWhole = std::floor(before);
        const float wantedWhole = std::floor(wanted);
        const bool standingStart = freshMove && wanted > before &&
          (!unit.shown ||
           PlaneLength(unit.stepX, unit.stepZ) <= kStandingStepShare * unit.motion.maxSpeed * mConfig.beatSeconds);
        const float freeLimit = standingStart ? kFreshStandingFree : kUnitLeadFree;
        const bool free =
          RawBetween(unit, mLowestDisplay + static_cast<std::int32_t>(keptWhole), before - keptWhole, kept) &&
          RawBetween(unit, mLowestDisplay + static_cast<std::int32_t>(wantedWhole), wanted - wantedWhole, changed) &&
          Distance(kept, changed) <= freeLimit;
        if (!free) {
          chosenLead = std::clamp(wanted, before - kUnitLeadDown, before + kUnitLeadUp);
        }
      }
      const float wholeLead = std::floor(chosenLead);
      beat = mLowestDisplay + static_cast<std::int32_t>(wholeLead);
      fracLead = chosenLead - wholeLead;
      if (!RawBetween(unit, beat, fracLead, raw)) {
        return false;
      }
    } else if (!Raw(unit, beat, raw)) {
      return false;
    }
    if (unit.shown) {
      // What the client learned since the last tick, as a correction of that tick's place.
      SSynthTransform again;
      const bool gotAgain =
        usePerUnit ? RawBetween(unit, unit.rawBeat, unit.rawFrac, again) : Raw(unit, unit.rawBeat, again);
      if (gotAgain) {
        drive = {raw.px - again.px, raw.pz - again.pz};
        const float dx = unit.rawAt.px - again.px;
        const float dy = unit.rawAt.py - again.py;
        const float dz = unit.rawAt.pz - again.pz;
        const float length = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (length > 1e-4f) {
          ++mStats.corrections;
          mStats.correctionSum += length;
          mStats.correctionMost = std::max(mStats.correctionMost, static_cast<double>(length));
        }
        unit.ex += dx;
        unit.ey += dy;
        unit.ez += dz;
        SetQuat(unit.eq, Normalized(Multiply(Multiply(QuatOf(unit.rawAt), Conjugate(QuatOf(again))), QuatOf(unit.eq))));
      }
      // A tick that doesn't follow on from the last (the lead changed): the screen keeps going from where it was.
      if (!usePerUnit && beat != unit.rawBeat + 1) {
        SSynthTransform next;
        if (Raw(unit, unit.rawBeat + 1, next)) {
          if (gotAgain)
            drive = {next.px - again.px, next.pz - again.pz};
          unit.ex += next.px - raw.px;
          unit.ey += next.py - raw.py;
          unit.ez += next.pz - raw.pz;
          SetQuat(unit.eq, Normalized(Multiply(Multiply(QuatOf(next), Conjugate(QuatOf(raw))), QuatOf(unit.eq))));
        }
      }
      const float error = std::sqrt(unit.ex * unit.ex + unit.ey * unit.ey + unit.ez * unit.ez);
      if (error > mConfig.snapDistance) {
        drive.snap = true;
        ++mStats.snaps;
        unit.ex = unit.ey = unit.ez = 0.0f;
        unit.eq = SSynthTransform{};
      } else {
        const float keep = mConfig.smoothSeconds > 0.0f ? std::exp(-mConfig.beatSeconds / mConfig.smoothSeconds) : 0.0f;
        // A large correction faded this way drew half of itself in one tick: where it went the way the unit moves (the
        // prediction switching from an order's start to the data's motion, two views in one) that tick showed as a
        // jump. The share that lengthens the drawn step is held to half of the step the prediction takes (and a little
        // more, so a unit standing still settles); a share that shortens it is drawn as before, as holding that back
        // too stopped units that were getting going or braking.
        float release = 1.0f - keep; // the share of the correction this tick draws
        if (release > 0.0f) {
          const float sx = raw.px + unit.ex - unit.shownAt.px; // the step drawn with none of it
          const float sz = raw.pz + unit.ez - unit.shownAt.pz;
          const float step = PlaneLength(sx, sz);
          const float errorFlat = PlaneLength(unit.ex, unit.ez);
          float most = std::max(
            (1.0f + kCorrectionStepShare) * step,
            step + std::max(kLeastCorrectionStep, kCorrectionErrorShare * errorFlat)
          );
          // When a correction pulls a ground unit forward along its own drawn facing (catching up after a turn or
          // detour), allow a faster longitudinal catch-up without relaxing the sideways slide limit. Only while the
          // prediction drives it forward: a unit that backed up too far is eased back, not pulled. Only with leads of
          // their own, whose changes leave units behind: with one lead it made jumps and brought them no nearer.
          if (mConfig.perUnitLead && unit.motion.maxSpeed > 0.0f && unit.motion.groundFollow) {
            const float drawnYaw = YawOf(QuatOf(unit.shownAt));
            const float fx = std::sin(drawnYaw);
            const float fz = std::cos(drawnYaw);
            const float fwdCorr = -(unit.ex * fx + unit.ez * fz);
            const float driven = (raw.px - again.px) * fx + (raw.pz - again.pz) * fz;
            if (gotAgain && fwdCorr > 0.0f && driven > 1e-3f) {
              const float catchUp = std::min(1.5f * unit.motion.maxSpeed * mConfig.beatSeconds, step + fwdCorr);
              most = std::max(most, catchUp);
            }
          }
          const float dx = sx - release * unit.ex;
          const float dz = sz - release * unit.ez;
          if (errorFlat > 1e-6f && PlaneLength(dx, dz) > most) {
            // The largest share whose drawn step stays within `most`: |s - t e| = most, the root above 0.
            const float ee = errorFlat * errorFlat;
            const float se = sx * unit.ex + sz * unit.ez;
            const float rest = step * step - most * most; // <= 0
            const float t = (se + std::sqrt(std::max(0.0f, se * se - ee * rest))) / ee;
            release = std::clamp(t, 0.0f, release);
          }
        }
        float keepPlace = 1.0f - release;
        if (mConfig.strictStepFloor) {
          const float rdx = raw.px - unit.rawAt.px;
          const float rdz = raw.pz - unit.rawAt.pz;
          // Variant E: decay real overshoot corrections (`e · r > 0`, where `rawAt` ran ahead of the server) faster,
          // capping the *total* correction step at 0.20u/tick when acceleration applies (if the baseline release
          // already removes >= 0.20u, no extra decay is added).
          if (unit.ex * rdx + unit.ez * rdz > 0.0f && PlaneLength(rdx, rdz) > 0.02f) {
            const float errLen = PlaneLength(unit.ex, unit.ez);
            const float faster = keepPlace * 0.5f;
            const float capped = errLen > 1e-4f ? 1.0f - std::min(1.0f, 0.20f / errLen) : faster;
            keepPlace = std::min(keepPlace, std::max(faster, capped));
          }
        }
        unit.ex *= keepPlace;
        unit.ey *= keepPlace;
        unit.ez *= keepPlace;
        SetQuat(unit.eq, Fade(QuatOf(unit.eq), keep));
        // Running ahead of the newest view, the prediction carries the data's last change of pace on: a unit the server
        // slows for a few beats on a new order (0.175 a beat down to 0.015 and back) was drawn stopping dead, stepping
        // back and then rushing on, a stall on screen where the server's own motion showed none.
        // The step held is no longer than the unit's own at full speed: a snap or a fast correction drew more.
        const float drawnStep = PlaneLength(unit.stepX, unit.stepZ);
        const float lastStep = std::min(drawnStep, unit.motion.maxSpeed * mConfig.beatSeconds);
        if (lastStep > kLeastFlooredStep && !unit.goals.empty() && unit.goals.back().kind == EGoal::Move) {
          const SGoal& goal = unit.goals.back();
          const float ux = unit.stepX / drawnStep;
          const float uz = unit.stepZ / drawnStep;
          const float goalAway = PlaneLength(goal.x - unit.shownAt.px, goal.z - unit.shownAt.pz);
          SSynthTransform newest;
          SSynthTransform beforeNewest;
          bool serverGoesOn = false;
          if (AuthAt(unit, mNewest, newest) && AuthAt(unit, mNewest - 1, beforeNewest)) {
            const float svx = newest.px - beforeNewest.px;
            const float svz = newest.pz - beforeNewest.pz;
            const float sdot = svx * ux + svz * uz;
            if (mConfig.strictStepFloor) {
              const float slen = PlaneLength(svx, svz);
              serverGoesOn = slen >= kStrictFloorSpeedShare * lastStep && sdot > kStrictFloorCos * slen;
            } else {
              serverGoesOn = sdot > 0.0f;
            }
          }
          if (goalAway > kFloorGoalSteps * lastStep && serverGoesOn) {
            const float along = (raw.px + unit.ex - unit.shownAt.px) * ux + (raw.pz + unit.ez - unit.shownAt.pz) * uz;
            const float least = kStepFloorShare * lastStep;
            if (along < least) {
              unit.ex += (least - along) * ux;
              unit.ez += (least - along) * uz;
            }
          }
        }
      }
    }
    SSynthTransform shown = raw;
    shown.px += unit.ex;
    shown.py += unit.ey;
    shown.pz += unit.ez;
    SetQuat(shown, Normalized(Multiply(QuatOf(unit.eq), QuatOf(raw))));
    if (unit.shown) {
      FaceDrawnStep(unit, beat, fracLead, raw, shown);
    }

    last = unit.shown ? unit.shownAt : shown;
    unit.stepX = shown.px - last.px;
    unit.stepZ = shown.pz - last.pz;
    mDisplayCorrection =
      !unit.shown || drive.Correction(unit.stepX, unit.stepZ, unit.motion.maxSpeed * mConfig.beatSeconds);
    cur = shown;
    unit.shown = true;
    unit.shownAt = shown;
    unit.rawAt = raw;
    unit.rawBeat = beat;
    if (usePerUnit) {
      unit.unitLead = chosenLead;
      unit.unitGap = gap;
      unit.rawFrac = fracLead;
    }
    ++mStats.displayed;
    mStats.ledDisplayed += beat > mLowestDisplay || fracLead > 0.0f ? 1u : 0u;
    mStats.predictedDisplayed += static_cast<float>(beat) + fracLead > static_cast<float>(mNewest) ? 1u : 0u;
    return true;
  }

  void COwnUnitPredictor::ForEachUnit(
    const std::function<void(std::uint32_t)>& visit
  ) const
  {
    for (const auto& [id, unit] : mUnits) {
      (void)unit;
      visit(id);
    }
  }

  bool COwnUnitPredictor::RawAt(
    const std::uint32_t id,
    const std::int32_t real,
    SSynthTransform& out
  ) const
  {
    const auto found = mUnits.find(id);
    return found != mUnits.end() && Raw(found->second, Tick(real), out);
  }

  float COwnUnitPredictor::ShownLeadOf(
    const std::uint32_t id
  ) const
  {
    const auto found = mUnits.find(id);
    if (found != mUnits.end() && LeadsAlone(found->second)) {
      return found->second.lead;
    }
    if (found != mUnits.end() && mConfig.perUnitLead) {
      return found->second.unitLead;
    }
    return static_cast<float>(ShownLead());
  }

  bool COwnUnitPredictor::LeadAt(
    const std::uint32_t id,
    const std::int32_t real,
    SSynthTransform& out
  ) const
  {
    const std::int32_t beat = Tick(real);
    const auto found = mUnits.find(id);
    if (found == mUnits.end() || !mConfig.enabled) {
      return false;
    }
    const SUnit& unit = found->second;
    if (!unit.motion.leads || !unit.shown) {
      return false;
    }
    // `unit.ex/ey/ez` and `unit.eq` are the correction on `mDisplayBeat`; for a future beat they will have faded over
    // the ticks until that beat is displayed.
    const std::int32_t ticksAhead = std::max(0, beat - mDisplayBeat);
    const float decay = ticksAhead == 0
      ? 1.0f
      : (mConfig.smoothSeconds > 0.0f
           ? std::exp(-static_cast<float>(ticksAhead) * mConfig.beatSeconds / mConfig.smoothSeconds)
           : 0.0f);
    // Hold `unit.shownAt` only while the display itself is held at the pause holding `mLedReal` and `real` is at or
    // past that pause's start; when the display lags behind a new pause (`mHeld == false`), fall through to `Raw`.
    bool held = mHeld;
    if (held) {
      for (auto it = mStood.rbegin(); it != mStood.rend(); ++it) {
        if ((*it)[0] <= mLedReal) {
          held = real >= (*it)[0];
          break;
        }
      }
    }
    if (LeadsAlone(unit)) {
      // Match `DisplayHover` and `DisplaySteered`: while held in a pause with a non-zero hover lead, keep
      // `unit.shownAt` even if `full == 0`.
      if (held && unit.lead > 0.0f) {
        out = unit.shownAt;
        return true;
      }
      // Where it is drawn with the lead it has now (a part of the full one while that grows or shrinks).
      // Remove the real-beat lead before converting to game time so a pause inside the lead window doesn't shift `at`.
      const std::int32_t baseReal = real - (mLedReal - mLowestReal);
      const std::int32_t baseTick = Tick(baseReal);
      const float full = static_cast<float>(std::max(beat - baseTick, 0));
      const float lead = std::min(unit.lead, full);
      if (lead <= 0.0f) {
        return false;
      }
      const float at = static_cast<float>(baseTick) + lead;
      const float whole = std::floor(at);
      if (!RawSteered(unit, static_cast<std::int32_t>(whole), at - whole, out)) {
        return false;
      }
      out.px += unit.ex * decay;
      out.py += unit.ey * decay;
      out.pz += unit.ez * decay;
      if (!unit.motion.hover) {
        SetQuat(out, Normalized(Multiply(Fade(QuatOf(unit.eq), decay), QuatOf(out))));
      }
      return true;
    }
    if (held) {
      out = unit.shownAt; // the screen holds it there for as long as the game stands
      return true;
    }
    if (mConfig.perUnitLead) {
      const std::int32_t baseReal = real - (mLedReal - mLowestReal);
      const std::int32_t baseTick = Tick(baseReal);
      const float full = static_cast<float>(std::max(beat - baseTick, 0));
      const float lead = std::min(unit.unitLead, full);
      const float at = static_cast<float>(baseTick) + lead;
      const float whole = std::floor(at);
      if (!RawBetween(unit, static_cast<std::int32_t>(whole), at - whole, out)) {
        return false;
      }
      out.px += unit.ex * decay;
      out.py += unit.ey * decay;
      out.pz += unit.ez * decay;
      SetQuat(out, Normalized(Multiply(Fade(QuatOf(unit.eq), decay), QuatOf(out))));
      return true;
    }
    SSynthTransform raw;
    if (!Raw(unit, beat, raw)) {
      return false;
    }
    out = raw;
    out.px += unit.ex * decay;
    out.py += unit.ey * decay;
    out.pz += unit.ez * decay;
    SetQuat(out, Normalized(Multiply(Fade(QuatOf(unit.eq), decay), QuatOf(raw))));
    return true;
  }

  bool COwnUnitPredictor::AuthAt(
    const SUnit& unit,
    const std::int32_t beat,
    SSynthTransform& out
  )
  {
    const SSample* best = nullptr;
    for (auto it = unit.history.rbegin(); it != unit.history.rend(); ++it) {
      if (it->beat <= beat) {
        best = &*it;
        break;
      }
    }
    if (best == nullptr) {
      // Older than anything held: the oldest is the best guess (a unit first seen after that beat).
      if (unit.history.empty()) {
        return false;
      }
      best = &unit.history.front();
    }
    out = best->at;
    return true;
  }

  std::int32_t COwnUnitPredictor::AuthBefore(
    const SUnit& unit,
    const std::int32_t beat,
    SSynthTransform& out
  )
  {
    for (auto it = unit.history.rbegin(); it != unit.history.rend(); ++it) {
      if (it->beat < beat) {
        out = it->at;
        return beat - it->beat;
      }
    }
    return 0;
  }

  bool COwnUnitPredictor::HoverStepAt(
    const SUnit& unit,
    const std::int32_t beat,
    float& vx,
    float& vz
  ) const
  {
    // Views can be missing (lost, or a link cut for seconds): the way between two that came is flown over the beats
    // between them, and over more than a few the data doesn't say how fast it flies now.
    SSynthTransform at;
    SSynthTransform earlier;
    const std::int32_t stale = AuthBefore(unit, beat + 1, at);
    const std::int32_t back = stale == 1 ? AuthBefore(unit, beat, earlier) : 0;
    if (back < 1 || back > kHoverMostGap || Distance(earlier, at) > kMaxSynthStep * static_cast<float>(back)) {
      return false;
    }
    const float time = mConfig.beatSeconds * static_cast<float>(back);
    vx = (at.px - earlier.px) / time;
    vz = (at.pz - earlier.pz) / time;
    return true;
  }

  const COwnUnitPredictor::SGoal* COwnUnitPredictor::GoalAt(
    const SUnit& unit,
    const std::int32_t beat
  ) const
  {
    std::uint64_t newestCommand = 0;
    for (const SGoal& goal : unit.goals) {
      newestCommand = std::max(newestCommand, goal.command);
    }
    const SGoal* best = nullptr;
    for (const SGoal& goal : unit.goals) {
      if (goal.sideOpen) {
        continue;
      }
      // The unit acts on an order `reaction` beats after it goes in, as the server's data shows it does; a goal the
      // server hasn't answered isn't in the data at any beat the client holds.
      const std::int32_t reaction = goal.kind == EGoal::Stop ? kStopReactionBeats : mReactionBeats;
      std::int32_t from = goal.answered ? goal.beat + reaction : std::max(goal.beat + reaction, mNewest + 1);
      if (mConfig.perUnitLead && goal.kind == EGoal::Stop && goal.command >= newestCommand) {
        // In per-unit lead mode, only clamp the newest Stop so a stale Stop never brakes a newer Move.
        // In crowded/mode-1 states, rewind to `stopStart + 1` for immediate local braking; for isolated units in
        // `adaptiveCrowdHorizon` (mode 2, kept at full lead), clamp at `mNewest + 1` so braking starts immediately
        // ahead of `mNewest` without rewinding `Raw()`.
        const bool allowLocalStop = !mConfig.adaptiveCrowdHorizon || unit.crowdHoldTicks > 0;
        const bool localBraking =
          allowLocalStop && goal.stopStart >= 0 && (!goal.answered || mNewest < StopShownFrom(goal));
        const std::int32_t clampTo = localBraking ? goal.stopStart + 1 : mNewest + 1;
        from = std::min(from, clampTo);
      }
      if (from <= beat && (best == nullptr || goal.command > best->command)) {
        best = &goal;
      }
    }
    return best;
  }

  std::int32_t COwnUnitPredictor::StopShownFrom(
    const SGoal& stop
  ) const noexcept
  {
    const std::int32_t from = stop.beat + kStopReactionBeats;
    return stop.answered ? from : std::max(from, mNewest + 1);
  }

  float COwnUnitPredictor::SteadyStep(
    const SUnit& unit,
    const std::int32_t beat
  ) const
  {
    SSynthTransform later;
    if (!AuthAt(unit, beat, later)) {
      return 0.0f;
    }
    float newest = 0.0f;
    float sum = 0.0f;
    std::int32_t count = 0;
    for (std::int32_t back = 1; back <= kSteadySteps; ++back) {
      SSynthTransform earlier;
      if (!AuthAt(unit, beat - back, earlier) || Distance(earlier, later) > kMaxSynthStep) {
        break;
      }
      const float length = PlaneLength(later.px - earlier.px, later.pz - earlier.pz);
      if (count == 0) {
        newest = length;
      } else if (std::abs(length - newest) > kSteadyStepSpread) {
        break; // a change of pace, not the wire's rounding
      }
      sum += length;
      ++count;
      later = earlier;
    }
    return count > 0 ? sum / static_cast<float>(count) : 0.0f;
  }

  bool COwnUnitPredictor::ReactedSince(
    const SUnit& unit,
    const std::int32_t beat
  ) const
  {
    SSynthTransform a0;
    SSynthTransform a1;
    SSynthTransform n0;
    SSynthTransform n1;
    if (
      !AuthAt(unit, beat - 2, a0) || !AuthAt(unit, beat - 1, a1) || !AuthAt(unit, mNewest - 1, n0) ||
      !AuthAt(unit, mNewest, n1)
    ) {
      return true;
    }
    const float dx = (n1.px - n0.px) - (a1.px - a0.px);
    const float dz = (n1.pz - n0.pz) - (a1.pz - a0.pz);
    const float fullStep = unit.motion.maxSpeed * mConfig.beatSeconds;
    if (PlaneLength(dx, dz) > kReactedStep * fullStep) {
      return true;
    }
    return std::abs(WrapAngle(YawOf(QuatOf(n1)) - YawOf(QuatOf(a1)))) > kReactedTurnRadians;
  }

  bool COwnUnitPredictor::SteadyBefore(
    const SUnit& unit,
    const std::int32_t beat
  ) const
  {
    SSynthTransform a0;
    SSynthTransform a1;
    SSynthTransform a2;
    if (!AuthAt(unit, beat - 3, a0) || !AuthAt(unit, beat - 2, a1) || !AuthAt(unit, beat - 1, a2)) {
      return false;
    }
    const float dx = (a2.px - a1.px) - (a1.px - a0.px);
    const float dz = (a2.pz - a1.pz) - (a1.pz - a0.pz);
    return PlaneLength(dx, dz) <= kChangedStep * unit.motion.maxSpeed * mConfig.beatSeconds &&
      std::abs(WrapAngle(YawOf(QuatOf(a2)) - YawOf(QuatOf(a1)))) <= kChangedTurnRadians;
  }

  bool COwnUnitPredictor::SideStillOpen(
    const SUnit& unit,
    const SGoal& goal
  ) const
  {
    SSynthTransform at;
    if (mNewest - goal.beat >= kStartGraceBeats || !AuthAt(unit, mNewest, at)) {
      return mNewest - goal.beat < kStartGraceBeats;
    }
    const SSteerTarget target = SteersAt(unit, goal, mNewest + 1, at.px, at.pz);
    return std::abs(WrapAngle(std::atan2(target.dx, target.dz) - YawOf(QuatOf(at)))) > kAsternDegrees * (kPi / 180.0f);
  }

  std::int32_t COwnUnitPredictor::LeadsFrom(
    const SUnit& unit,
    const SGoal& goal
  ) const
  {
    const bool steered = goal.kind == EGoal::Move && SteersAsServer(unit);
    return steered ? goal.beat + std::max(mReactionBeats - 1, 0) : goal.beat;
  }

  std::int32_t COwnUnitPredictor::FirstChangedStep(
    const SUnit& unit,
    const std::int32_t beat
  ) const
  {
    SSynthTransform a0;
    SSynthTransform a1;
    if (!AuthAt(unit, beat - 2, a0) || !AuthAt(unit, beat - 1, a1)) {
      return mNewest;
    }
    const float fullStep = unit.motion.maxSpeed * mConfig.beatSeconds;
    const float yaw = YawOf(QuatOf(a1));
    SSynthTransform previous = a1;
    for (std::int32_t at = beat; at <= mNewest; ++at) {
      SSynthTransform here;
      if (!AuthAt(unit, at, here)) {
        return mNewest;
      }
      const float dx = (here.px - previous.px) - (a1.px - a0.px);
      const float dz = (here.pz - previous.pz) - (a1.pz - a0.pz);
      if (
        PlaneLength(dx, dz) > kChangedStep * fullStep ||
        std::abs(WrapAngle(YawOf(QuatOf(here)) - yaw)) > kChangedTurnRadians
      ) {
        return at;
      }
      previous = here;
    }
    return mNewest;
  }

  std::span<const std::array<float, 2>> COwnUnitPredictor::RouteFor(
    const SUnit& unit,
    const SGoal& goal
  ) const
  {
    // (The first view that has the route has it as it was searched, from a corner where the unit stood. The unit is
    // steered by what is left of it a beat later: turned to that corner for a tick, it was predicted the other way.)
    if (SteersAsServer(unit) && goal.kind == EGoal::Move && !goal.reactionSeen) {
      return {};
    }
    if (!unit.path.empty()) {
      return unit.pathBeat >= goal.beat ? std::span<const std::array<float, 2>>(unit.path)
                                        : std::span<const std::array<float, 2>>{};
    }
    // Its route ended: it rolls out there, a little short of the order's point, and isn't sent on to that.
    const bool ended = SteersAsServer(unit) && unit.pathEndBeat >= goal.beat;
    return ended ? std::span<const std::array<float, 2>>(unit.pathEnd) : std::span<const std::array<float, 2>>{};
  }

  bool COwnUnitPredictor::RouteReached(
    const SGoal& goal,
    const std::span<const std::array<float, 2>> along,
    const std::size_t at,
    const float x,
    const float z
  )
  {
    if (at + 1u != along.size() || GroundDistance(along[at][0], along[at][1], goal.x, goal.z) > kArrived) {
      return false; // (a route cut short goes on from its last corner)
    }
    const bool inCell = std::abs(along[at][0] - x) <= kEndCell && std::abs(along[at][1] - z) <= kEndCell;
    return inCell;
  }

  bool COwnUnitPredictor::Replaced(
    const SUnit& unit,
    const SGoal& goal,
    const std::int32_t beat
  )
  {
    return std::ranges::any_of(unit.goals, [&](const SGoal& other) {
      return other.command > goal.command && other.beat + 1 < beat;
    });
  }

  SSteerTarget COwnUnitPredictor::SteersAt(
    const SUnit& unit,
    const SGoal& goal,
    const std::int32_t beat,
    const float x,
    const float z
  ) const
  {
    std::span<const std::array<float, 2>> along = RouteFor(unit, goal);
    std::size_t at = 0;
    const bool sent = !along.empty();
    if (sent) {
      while (at + 1u < along.size() && GroundDistance(x, z, along[at][0], along[at][1]) < kCornerReached) {
        ++at;
      }
    } else if (!goal.route.empty()) {
      along = goal.route;
      at = NearestLeg(goal.routeFrom, goal.route, x, z);
    } else {
      return {goal.x - x, goal.z - z, GroundDistance(x, z, goal.x, goal.z)};
    }
    SSteerTarget target{along[at][0] - x, along[at][1] - z, RouteLeft(along, at, x, z)};
    target.reached = sent && !goal.goesOn && RouteReached(goal, along, at, x, z) && !Replaced(unit, goal, beat);
    return target;
  }

  float COwnUnitPredictor::WadingAt(
    const SPredictMotion& motion,
    const float x,
    const float z
  ) const
  {
    return motion.wadesTo > 0.0f && mHeights && mWater ? WadingShare(motion, mWater(x, z) - mHeights(x, z)) : 1.0f;
  }

  bool COwnUnitPredictor::MayStand(
    const SUnit& unit,
    const float x,
    const float z
  ) const
  {
    if (mPlayable) {
      const auto [minX, minZ, maxX, maxZ] = mPlayable();
      if (x < minX || z < minZ || x > maxX || z > maxZ) {
        return false;
      }
    }
    return !mStands || mStands(unit.id, x, z);
  }

  void COwnUnitPredictor::FollowSteering(
    SUnit& unit,
    const SGoal& goal
  ) const
  {
    const float fullStep = unit.motion.maxSpeed * mConfig.beatSeconds;
    if (unit.steeringOf != goal.command) {
      unit.steeringOf = goal.command;
      unit.steeringBeat = goal.actedFrom - 1;
      unit.steeringMisses = 0;
      unit.steering = {};
    } else if (unit.steeringMisses >= kSteeringMisses) {
      return;
    }
    const std::int32_t started = goal.actedFrom - 1;
    for (; unit.steeringBeat < mNewest; ++unit.steeringBeat) {
      SSynthTransform before;
      SSynthTransform here;
      SSynthTransform next;
      if (!AuthAt(unit, unit.steeringBeat, here) || !AuthAt(unit, unit.steeringBeat + 1, next)) {
        continue;
      }
      if (!AuthAt(unit, unit.steeringBeat - 1, before) || Distance(before, here) > kMaxSynthStep) {
        before = here;
      }
      SSteering& steering = unit.steering;
      steering.vx = here.px - before.px;
      steering.vz = here.pz - before.pz;
      steering.body = YawOf(QuatOf(here));
      SSteerTarget target = SteersAt(unit, goal, unit.steeringBeat + 1, here.px, here.pz);
      target.wading = WadingAt(unit.motion, here.px, here.pz);
      if (unit.steeringBeat == started) {
        StartSteering(steering, unit.motion, mConfig.beatSeconds, target);
      } else if (!unit.motion.facesSlowly) {
        steering.way = steering.body;
      }
      StepSteering(steering, unit.motion, mConfig.beatSeconds, target, [&](const float dx, const float dz) {
        return MayStand(unit, here.px + dx, here.pz + dz);
      });
      // What the data did instead, beat after beat, says something else moves the unit (a crowd, a formation).
      const bool missed =
        GroundDistance(here.px + steering.vx, here.pz + steering.vz, next.px, next.pz) > kSteeringMiss * fullStep;
      unit.steeringMisses = missed ? unit.steeringMisses + 1 : 0;
      unit.heldBack = PlaneLength(next.px - here.px, next.pz - here.pz) <
        PlaneLength(steering.vx, steering.vz) - kHeldBack * fullStep;
      if (unit.steeringMisses >= kSteeringMisses) {
        unit.steeringBeat = -1; // not followed any more for this order
        return;
      }
    }
  }

  bool COwnUnitPredictor::Raw(
    const SUnit& unit,
    const std::int32_t beat,
    SSynthTransform& out
  ) const
  {
    if (mNewest < 0) {
      return AuthAt(unit, beat, out);
    }
    if (unit.motion.hover) {
      return RawHover(unit, beat, out);
    }
    // The destination the data's last order goes to: carrying on stops there.
    const SGoal* destination = nullptr;
    for (const SGoal& goal : unit.goals) {
      if (
        goal.answered && LeadsFrom(unit, goal) <= mNewest &&
        (destination == nullptr || goal.command > destination->command)
      ) {
        destination = &goal;
      }
    }
    // The server took the order, but its data doesn't show the unit acting on it yet (the sim starts a move a few
    // beats after the order goes in): the prediction runs on from the beat before it, as the unit stood then, instead
    // of carrying the unit straight on from the newest view. Carried on, a unit already walking showed its turn only
    // once the server's came, as late as with no prediction at all.
    std::int32_t from = mNewest;
    bool localStop = false;
    const bool allowLocalStop = !mConfig.adaptiveCrowdHorizon || unit.crowdHoldTicks > 0;
    if (mConfig.perUnitLead && allowLocalStop && unit.motion.maxSpeed > 0.0f && !unit.goals.empty()) {
      const SGoal* newestGoal = nullptr;
      for (const SGoal& goal : unit.goals) {
        if (newestGoal == nullptr || goal.command > newestGoal->command) {
          newestGoal = &goal;
        }
      }
      if (
        newestGoal->kind == EGoal::Stop && newestGoal->stopStart >= 0 && newestGoal->stopStart <= mNewest &&
        (!newestGoal->answered || mNewest < StopShownFrom(*newestGoal))
      ) {
        from = newestGoal->stopStart;
        localStop = true;
      }
    }
    // A group's unit turns into its formation slowly, and its data's small changes of pace and heading crossed the
    // reaction thresholds one beat and not the next: the prediction switched between running from the order's beat and
    // carrying the data on every few ticks. For it, the first beat the data showed it acting (`reactionSeen`) holds.
    // (For a unit steered as the server steers it too: turning on its last order, it differs from its motion before
    // this one without having acted on it.)
    const bool reacted = destination != nullptr &&
      (destination->guessed || SteersAsServer(unit) ? destination->reactionSeen
                                                    : ReactedSince(unit, destination->beat));
    // Whether the data's last order has a point the unit goes to.
    const bool toPoint = destination != nullptr && destination->kind == EGoal::Move;
    const std::int32_t grace = toPoint && destination->approach
      ? std::min(kStartGraceBeats, mReactionBeats + kApproachGraceBeats)
      : kStartGraceBeats;
    // (Steered as the server steers, it answers the click: it is led only until the views show it on its way.)
    bool movingNow = false;
    if (!localStop && !SteersAsServer(unit) && unit.motion.maxSpeed > 0.0f) {
      SSynthTransform curAt;
      SSynthTransform prevAt;
      if (
        AuthAt(unit, mNewest, curAt) && AuthAt(unit, mNewest - 1, prevAt) && Distance(prevAt, curAt) <= kMaxSynthStep
      ) {
        movingNow =
          PlaneLength(curAt.px - prevAt.px, curAt.pz - prevAt.pz) >= 0.3f * unit.motion.maxSpeed * mConfig.beatSeconds;
      }
    }
    // With leads of their own, units under way whose group is sent on keep their heading until the server's route
    // comes: steering at the guessed places in the formation bent their courses. With one lead that answers late.
    const auto keepsHeading = [&](const SGoal& goal) {
      return mConfig.perUnitLead && movingNow && goal.slot;
    };
    // (A unit left to the views goes on from the newest of them: the prediction it was taken off had it elsewhere.)
    const bool sinceOrder = !localStop && !unit.handedOver && toPoint && !keepsHeading(*destination) &&
      unit.motion.maxSpeed > 0.0f && mNewest - destination->beat < grace && !reacted;
    if (sinceOrder) {
      from = SteersAsServer(unit) ? LeadsFrom(unit, *destination) : destination->beat - 1;
    }
    if (beat <= from) {
      return AuthAt(unit, beat, out);
    }
    SSynthTransform now;
    if (!AuthAt(unit, from, now)) {
      return false;
    }
    SSynthTransform before = now;
    (void)AuthAt(unit, from - 1, before);
    if (Distance(before, now) > kMaxSynthStep) {
      before = now; // a teleport: no motion to carry on
    }

    const float dt = mConfig.beatSeconds;
    const SPredictMotion& motion = unit.motion;
    // A blueprint without MaxBrake brakes at MaxAcceleration, as the engine's steering does (SteeringParams,
    // else the acceleration stays). Without this the commanders, which have none, stopped dead in the
    // prediction when sent the other way.
    const float brake = motion.brake > 0.0f ? motion.brake : motion.acceleration;
    float x = now.px;
    float y = now.py;
    float z = now.pz;
    const float vx = now.px - before.px; // per beat
    const float vy = now.py - before.py;
    const float vz = now.pz - before.pz;
    float speed = PlaneLength(vx, vz) / dt; // per second
    const float baseYaw = YawOf(QuatOf(now));
    const float turnPerBeat = WrapAngle(baseYaw - YawOf(QuatOf(before)));
    float heading = speed > 0.05f ? std::atan2(vx, vz) : baseYaw;
    float facing = baseYaw; // where the model points (moving backwards it differs from the heading)
    // Carrying on keeps the last beat's turn of the step and change of its length too (constant turn rate and
    // acceleration), held to the blueprint's turn rate and speed: a unit turning round on an order the data holds
    // keeps turning instead of going straight on until the next view.
    float stepTurn = 0.0f;
    float stepGain = 0.0f;
    bool setsOff = false; // it stood the beat before: its pace is no pace it holds
    {
      SSynthTransform before2 = before;
      const bool hasBefore2 = AuthBefore(unit, from - 1, before2) == 1 && Distance(before2, before) <= kMaxSynthStep;
      const float ux = before.px - before2.px;
      const float uz = before.pz - before2.pz;
      const float stepLength = PlaneLength(vx, vz);
      const float lastLength = PlaneLength(ux, uz);
      setsOff = SteersAsServer(unit) && lastLength <= 1e-3f;
      if (hasBefore2 && stepLength > 1e-3f && lastLength > 1e-3f) {
        const float most = (motion.turnRateDegrees > 0.0f || motion.turnRadius > 0.0f)
          ? EffectiveTurnLimit(motion, stepLength, dt)
          : kPi;
        const float stepHeading = std::atan2(vx, vz);
        const float lastHeading = std::atan2(ux, uz);
        stepTurn = std::clamp(WrapAngle(stepHeading - lastHeading), -most, most);
        stepGain = stepLength - lastLength;
        SSynthTransform before3 = before2;
        const bool hasEarlier = AuthBefore(unit, from - 2, before3) == 1 && Distance(before3, before2) <= kMaxSynthStep;
        const float tx = before2.px - before3.px;
        const float tz = before2.pz - before3.pz;
        const float earlierLength = PlaneLength(tx, tz);
        if (destination != nullptr && destination->guessed) {
          // A unit moving in a formation changes its pace a little from beat to beat to keep its place: carried on
          // every beat ahead, one beat's change moved the prediction back and forth by several steps. A change counts
          // when the beat before changed the pace the same way (braking, getting going).
          if (!hasEarlier || stepGain * (lastLength - earlierLength) <= 0.0f) {
            stepGain = 0.0f;
          }
        } else if (mConfig.dampCrowdOscillation && hasEarlier && stepGain * (lastLength - earlierLength) < -1e-6f) {
          // An alternating speed bounce (a collision shove) is not extrapolated.
          stepGain = 0.0f;
        }
        // A single-beat turn that reverses direction (a crowd bump) or shoves a ground unit sideways off its body
        // axis within normal speed is not steering and must not be extrapolated across the lead window. Hover units
        // (`!groundFollow`) drift sideways legitimately while turning, so only land/biped units check `offAxis`.
        if (mConfig.dampCrowdOscillation) {
          const float offAxis = std::abs(WrapAngle(stepHeading - baseYaw));
          const bool sidewaysShove = motion.groundFollow && stepLength <= std::max(motion.maxSpeed * dt * 1.5f, 0.0f) &&
            std::min(offAxis, kPi - offAxis) > kPi * 0.25f;
          if (
            sidewaysShove ||
            (hasEarlier && earlierLength > 1e-3f && stepTurn * WrapAngle(lastHeading - std::atan2(tx, tz)) < -1e-6f)
          ) {
            stepTurn = 0.0f;
          }
        }
      }
    }
    float carryX = vx;
    float carryZ = vz;
    bool stopShown = false;  // the data shows the unit braking on a Stop
    float stopBrake = brake; // what a Stop brakes the unit at
    {
      // A unit with a Stop brakes from its pace before it, which one step off the wire gives only roughly (SteadyStep).
      const SGoal* stop = nullptr;
      for (const SGoal& goal : unit.goals) {
        if (goal.kind == EGoal::Stop && (stop == nullptr || goal.command > stop->command)) {
          stop = &goal;
        }
      }
      const float stepLength = PlaneLength(vx, vz);
      if (stop != nullptr && stop == destination && mNewest >= StopShownFrom(*stop)) {
        // The data shows the stop: the unit is as many braking steps on as the sim made since, from where the data
        // has it, and is shown a beat behind (kStopReactionBeats). A unit the data rests has stopped, whatever
        // stopped it.
        stopShown = true;
        const std::int32_t shownFrom = StopShownFrom(*stop);
        const float before = SteadyStep(unit, shownFrom - 1) / dt;
        float steps = static_cast<float>(mNewest - shownFrom + kStopFirstBrakeSteps);
        // A unit with another in its way when the Stop comes (a group's, mostly) is braked twice as hard by the sim,
        // and comes to rest in half the way. The first view after the Stop tells the two apart: it holds one step of
        // the hard braking, shorter than the pace before, where the usual stop's holds two steps.
        SSynthTransform first;
        SSynthTransform start;
        // (Only from the two views themselves: with one of them missing, the step between the places held is not the
        // stop's first.)
        const auto heldAt = [&unit](const std::int32_t at) {
          for (auto it = unit.history.rbegin(); it != unit.history.rend() && it->beat >= at; ++it) {
            if (it->beat == at) {
              return true;
            }
          }
          return false;
        };
        if (
          brake > 0.0f && heldAt(shownFrom) && heldAt(shownFrom - 1) && AuthAt(unit, shownFrom, first) &&
          AuthAt(unit, shownFrom - 1, start)
        ) {
          const float pace = before * dt;
          const float slowed = brake * dt * dt;
          const float hard = std::max(pace - 2.0f * slowed, 0.0f);
          if (PlaneLength(first.px - start.px, first.pz - start.pz) < hard + 0.5f * std::max(pace - slowed, 0.0f)) {
            stopBrake = 2.0f * brake;
            steps = static_cast<float>(mNewest - shownFrom + 1);
          }
        }
        speed = stepLength > 1e-3f && brake > 0.0f ? std::max(before - stopBrake * dt * steps, 0.0f) : 0.0f;
        carryX = std::sin(heading) * speed * dt;
        carryZ = std::cos(heading) * speed * dt;
      } else if (stop != nullptr && stepLength > 1e-3f) {
        const float steady = SteadyStep(unit, from);
        speed = steady / dt;
        carryX = vx * (steady / stepLength);
        carryZ = vz * (steady / stepLength);
      }
    }
    // Whether the data shows the unit going for its order's target: slow (getting going, for a while after the order),
    // heading within 45 degrees of it, or turning towards it. Then the model steers it there, as the sim's steering
    // does; a unit the data shows going elsewhere (a path around something) is carried on instead.
    bool forDestination = false;
    // Heading at it at a steady speed: what holds it below its blueprint's speed (a slope, a crowd) goes on.
    bool cruising = false;
    if (toPoint) {
      const float stepLength = PlaneLength(vx, vz);
      if (stepLength > 1e-3f) {
        const float off = WrapAngle(std::atan2(destination->x - now.px, destination->z - now.pz) - std::atan2(vx, vz));
        forDestination = std::abs(off) < kPi * 0.25f || off * stepTurn > 0.0f;
        cruising = !setsOff && stepLength >= 0.3f * motion.maxSpeed * dt && std::abs(off) < kPi * 0.25f &&
          stepGain <= 0.01f * motion.maxSpeed * dt;
      }
      if (stepLength < 0.3f * motion.maxSpeed * dt && mNewest - destination->beat < grace) {
        forDestination = true; // getting going: a path search, a turn on the spot
      }
    }
    // The server's steering of the order the data holds, followed up to the newest view.
    const bool steersAsServer = SteersAsServer(unit);
    const bool followed = steersAsServer && !sinceOrder && destination != nullptr &&
      unit.steeringOf == destination->command && unit.steeringBeat == from;
    // Going as that steering has it, the unit is on its order whatever way it goes now: backing up, rolling out, or
    // standing for a beat before it sets off the other way.
    const bool onItsOrder = followed && toPoint && unit.steeringMisses == 0;
    if (onItsOrder) {
      forDestination = true;
      cruising = unit.heldBack && unit.steering.state == ESteering::Drive;
    }

    // Issue #795: the server's route for the order the data holds (a route it sent after that order went in), or for
    // whatever moves the unit when no order of this client's does. Then the unit steers from corner to corner, as the
    // server's navigator does, instead of straight at the order's point through what stands in the way; a route cut
    // short ends at the order's point.
    std::array<std::array<float, 2>, kMostRouteCorners + 1u> routeAt{};
    std::size_t routeSize = 0;
    // An order the client doesn't predict has the route the server sent after it, with no point of the client's.
    std::span<const std::array<float, 2>> sent;
    if (destination == nullptr) {
      sent = unit.goals.empty() ? std::span<const std::array<float, 2>>(unit.path) : sent;
    } else if (toPoint || destination->kind == EGoal::Other) {
      sent = RouteFor(unit, *destination);
    }
    if (motion.maxSpeed > 0.0f && !sent.empty()) {
      for (const std::array<float, 2>& point : sent) {
        routeAt[routeSize++] = point; // `OnServerPath` keeps at most kMostRouteCorners
      }
      const std::array<float, 2>& end = routeAt[routeSize - 1u];
      // (A guessed point isn't where the unit ends: the server's route is.)
      if (
        toPoint && !destination->guessed && GroundDistance(end[0], end[1], destination->x, destination->z) > kArrived
      ) {
        routeAt[routeSize++] = {destination->x, destination->z};
      }
    }
    const std::span<const std::array<float, 2>> route(routeAt.data(), routeSize);
    std::size_t corner = 0;
    bool routeCruising = false; // as `cruising`, towards its first corner
    bool forRoute = true;       // as `forDestination`, towards its next corner (with `routeWhileFollowed`)
    if (!route.empty()) {
      while (corner + 1u < route.size() && GroundDistance(x, z, route[corner][0], route[corner][1]) < kCornerReached) {
        ++corner;
      }
      const float stepLength = PlaneLength(vx, vz);
      float off = 0.0f;
      if (stepLength > 1e-3f) {
        off = WrapAngle(std::atan2(route[corner][0] - now.px, route[corner][1] - now.pz) - std::atan2(vx, vz));
        routeCruising = !setsOff && stepLength >= 0.3f * motion.maxSpeed * dt && std::abs(off) < kPi * 0.25f &&
          stepGain <= 0.01f * motion.maxSpeed * dt;
        if (onItsOrder) {
          routeCruising = cruising;
        }
      }
      // Not judged before the data shows the unit acting on its order (its motion is the old one), while it gets going,
      // nor just past a corner whose next leg bends away before the unit has turned. A unit the data holds still gets
      // going only on a fresh order of ours or a fresh route; on an older one it is held (blocked, waiting in a crowd)
      // and isn't walked along the route.
      if (mConfig.routeWhileFollowed && !sinceOrder) {
        const bool still = stepLength <= 1e-3f;
        const bool slow = stepLength < 0.3f * motion.maxSpeed * dt;
        const bool freshOrder = destination != nullptr && mNewest - destination->beat < kStartGraceBeats;
        const bool freshRoute = mNewest - unit.pathBeat < kStartGraceBeats;
        const bool gettingGoing = still ? (freshOrder || freshRoute) : slow && (destination == nullptr || freshOrder);
        const bool atCorner =
          corner > 0u && GroundDistance(x, z, route[corner - 1u][0], route[corner - 1u][1]) < 2.0f * kCornerReached;
        const bool heading = !still && (std::abs(off) < kPi * 0.25f || off * stepTurn > 0.0f);
        // Standing on the route's end there is no way to it to judge the heading by: the unit has arrived, and carried
        // on it went past the end by the beats it is led.
        const bool atEnd =
          corner + 1u == route.size() && GroundDistance(x, z, route[corner][0], route[corner][1]) <= kRouteEndReached;
        forRoute = gettingGoing || atCorner || heading || atEnd || onItsOrder;
      }
    }

    // Issue #795: a goal steered at goes by the route the client guessed for it round what it knows stands in the way
    // (PredictRoute.h), until the server's route for the order takes over above.
    const SGoal* guessGoal = nullptr;
    std::size_t guessCorner = 0;
    bool carried = false; // the last step was carried on: `speed` and `heading` are behind `carryX`, `carryZ`

    // One beat by the simulation's steering, towards (toX, toZ) with `left` to go in all: `of` is the order (null: the
    // server's route for none of ours) and `leg` the corner, a new one of either starting the steering anew.
    SSteering steering;
    const SteerFits fits = [&](const float dx, const float dz) {
      return MayStand(unit, x + dx, z + dz);
    };
    const void* steeringFor = nullptr;
    std::size_t steeringLeg = 0;
    // (Inlined, as StepAlong: the Linux libm gate lists this function's math.)
    const auto steerStep = [&] [[gnu::always_inline]] (
                             const SGoal* const of,
                             const std::size_t leg,
                             const float toX,
                             const float toZ,
                             const float left,
                             const float mostSpeed,
                             const bool reached
                           ) {
      const SSteerTarget target{toX - x, toZ - z, left, mostSpeed, reached, WadingAt(motion, x, z)};
      const void* const key = of != nullptr ? static_cast<const void*>(of) : static_cast<const void*>(&unit);
      if (steeringFor != key || steeringLeg != leg || carried) {
        const bool first = steeringFor == nullptr;
        steering.vx = carried ? carryX : std::sin(heading) * speed * dt;
        steering.vz = carried ? carryZ : std::cos(heading) * speed * dt;
        steering.body = facing;
        StartSteering(steering, motion, dt, target);
        if (first && followed && of == destination && !carried) {
          // It goes on as the data has it.
          steering.state = unit.steering.state;
          steering.backwards = unit.steering.backwards;
          steering.way = motion.facesSlowly ? unit.steering.way : facing;
        }
        steeringFor = key;
        steeringLeg = leg;
        carried = false;
      }
      StepSteering(steering, motion, dt, target, fits);
      x += steering.vx;
      z += steering.vz;
      const float length = PlaneLength(steering.vx, steering.vz);
      speed = length / dt;
      heading = length > 1e-6f ? std::atan2(steering.vx, steering.vz) : heading;
      facing = steering.body;
    };
    // The same along a route (`StepAlong`).
    const auto steerAlong = [&] [[gnu::always_inline]] (
                              const SGoal* const of,
                              const std::int32_t beatAt,
                              const std::span<const std::array<float, 2>> along,
                              std::size_t& at,
                              const float most
                            ) {
      while (at + 1u < along.size() && GroundDistance(x, z, along[at][0], along[at][1]) < kCornerReached) {
        ++at;
      }
      const bool reached = of != nullptr && of == destination && along.data() == route.data() && !of->goesOn &&
        along.size() == sent.size() && RouteReached(*of, along, at, x, z) && !Replaced(unit, *of, beatAt);
      steerStep(of, at, along[at][0], along[at][1], RouteLeft(along, at, x, z), most, reached);
    };

    const std::int32_t steps = std::min(beat - from - (stopShown ? 1 : 0), kMostPredictedBeats);
    for (std::int32_t step = 1; step <= steps; ++step) {
      const std::int32_t at = from + step;
      const SGoal* goal = GoalAt(unit, at);
      // On the route: the order it is for is the one the unit follows at this beat (none: no order of ours).
      const bool alongRoute = !route.empty() && goal == destination && forRoute;
      if (alongRoute && steersAsServer) {
        steerAlong(goal, at, route, corner, routeCruising ? PlaneLength(vx, vz) / dt : -1.0f);
        continue;
      }
      if (alongRoute) {
        SWalk walk{x, z, speed, facing, heading};
        StepAlong(walk, motion, brake, dt, routeCruising ? PlaneLength(vx, vz) / dt : -1.0f, route, corner);
        x = walk.x;
        z = walk.z;
        speed = walk.speed;
        facing = walk.facing;
        heading = walk.heading;
        continue;
      }
      if (goal != nullptr && goal->kind == EGoal::Stop) {
        // A Stop: the unit brakes along the way it goes, as the sim's steering does once its order is gone, in the
        // data's view of it too. The data's own steps aren't carried on: the first one after a stop is two braking
        // steps long, which read as the unit speeding up.
        if (carried) {
          const float length = PlaneLength(carryX, carryZ);
          speed = length / dt;
          heading = length > 1e-6f ? std::atan2(carryX, carryZ) : heading;
          carried = false;
        }
        speed = std::max(speed - (stopBrake > 0.0f ? stopBrake * dt : speed), 0.0f);
        carryX = std::sin(heading) * speed * dt;
        carryZ = std::cos(heading) * speed * dt;
        stepTurn = 0.0f;
        stepGain = 0.0f;
        x += carryX;
        z += carryZ;
        continue;
      }
      bool steer = false;
      bool following = false; // an order the data holds, and shows the unit acting on
      if (goal != nullptr && goal->kind == EGoal::Move && motion.maxSpeed > 0.0f) {
        const bool inData = goal->answered && LeadsFrom(unit, *goal) <= mNewest;
        const float distance = GroundDistance(x, z, goal->x, goal->z);
        // An order the data doesn't hold yet, one it holds that the unit doesn't act on in it yet, or one it holds
        // that the data shows the unit going for.
        // A group's guessed point isn't steered at once the data shows the unit on its way: the sim sends it to its
        // own place in the formation, and the data's motion goes there. (While that motion is the one towards the
        // guess, it is: carried on, a fast turn went on past the point.)
        // (Steered as the server steers, it goes on until the steering has it at rest.)
        const float arrived = steersAsServer && !goal->goesOn ? 0.0f : kArrived;
        following = inData && !(sinceOrder && goal == destination) && goal == destination && forDestination &&
          distance > arrived && (!goal->guessed || onItsOrder);
        steer = !inData || (sinceOrder && goal == destination) || following;
        if (keepsHeading(*goal)) {
          steer = false;
        }
        if (!route.empty() && goal == destination && !forRoute) {
          steer =
            false; // off the server's route by the data: carried on, not back to the guess or straight at the point
        }
      }
      if (steer && !goal->route.empty()) {
        if (guessGoal != goal) {
          // Where the prediction starts the unit may be past a corner already (the data's unit went on): it goes on
          // from the leg of the route nearest to it, not back to the first corner.
          guessGoal = goal;
          guessCorner = NearestLeg(goal->routeFrom, goal->route, x, z);
        }
        if (steersAsServer) {
          steerAlong(goal, at, goal->route, guessCorner, following && cruising ? PlaneLength(vx, vz) / dt : -1.0f);
          continue;
        }
        SWalk walk{x, z, speed, facing, heading};
        StepAlong(
          walk, motion, brake, dt, following && cruising ? PlaneLength(vx, vz) / dt : -1.0f, goal->route, guessCorner
        );
        x = walk.x;
        z = walk.z;
        speed = walk.speed;
        facing = walk.facing;
        heading = walk.heading;
        continue;
      }
      if (steer) {
        const float dx = goal->x - x;
        const float dz = goal->z - z;
        const float distance = PlaneLength(dx, dz);
        if (steersAsServer) {
          const float most = following && cruising ? PlaneLength(vx, vz) / dt : -1.0f;
          steerStep(goal, 0u, goal->x, goal->z, distance, most, false);
        } else if (distance > 0.05f) {
          const float wanted = std::atan2(dx, dz);
          const float backOff = std::abs(WrapAngle(wanted - facing));
          const bool reversing =
            BacksUp(motion, distance, backOff, speed, std::cos(WrapAngle(facing - heading)) < -0.5f);
          const float alignTarget = reversing ? WrapAngle(wanted + kPi) : wanted;
          const float turn = WrapAngle(alignTarget - facing);
          const float most = (motion.turnRateDegrees > 0.0f || motion.turnRadius > 0.0f)
            ? EffectiveTurnLimit(motion, speed * dt, dt)
            : std::abs(turn);
          facing = WrapAngle(facing + std::clamp(turn, -most, most));
          const float desiredHeading = reversing ? WrapAngle(facing + kPi) : facing;
          const bool flippingGear = speed > 0.05f && std::cos(WrapAngle(desiredHeading - heading)) < 0.0f;
          if (!flippingGear) {
            heading = desiredHeading;
          }
          // Slow enough to stop at the target; barely moving while facing away from it. Following an order the data
          // holds, no faster than the data shows unless it shows the unit speeding up (a slope or a crowd holds a unit
          // below its blueprint's speed).
          float target = flippingGear ? 0.0f : (reversing ? motion.maxSpeedReverse : motion.maxSpeed);
          if (following && cruising) {
            target = std::min(target, PlaneLength(vx, vz) / dt);
          }
          if (brake > 0.0f) {
            target = std::min(target, std::sqrt(2.0f * brake * distance));
          }
          const float off = std::abs(WrapAngle(wanted - facing));
          if (!reversing && !flippingGear && off > kPi * 0.5f) {
            target = std::min(target, motion.maxSpeed * 0.1f);
          }
          const float up = motion.acceleration > 0.0f ? motion.acceleration * dt : target;
          const float down = brake > 0.0f ? brake * dt : speed;
          speed = std::clamp(target, speed - down, speed + up);
          speed = std::max(speed, 0.0f);
          const float move = std::min(speed * dt, distance);
          x += std::sin(heading) * move;
          z += std::cos(heading) * move;
        } else {
          speed = 0.0f;
        }
      } else {
        // Carried on by the last beat's motion, stopping at the data's destination when that is a move's point.
        const bool atPoint = toPoint && !destination->guessed;
        carried = true;
        const float carriedLength = PlaneLength(carryX, carryZ);
        if (carriedLength > 1e-6f) {
          const float current = std::atan2(carryX, carryZ);
          float turned = current + stepTurn;
          if (atPoint) {
            // A turn towards the destination ends once the step points at it (the end of a turn on an order).
            const float toward = WrapAngle(std::atan2(destination->x - x, destination->z - z) - current);
            if (toward * stepTurn > 0.0f && std::abs(stepTurn) > std::abs(toward)) {
              turned = current + toward;
            }
          }
          const float length =
            std::clamp(carriedLength + stepGain, 0.0f, std::max(motion.maxSpeed * dt, carriedLength));
          carryX = std::sin(turned) * length;
          carryZ = std::cos(turned) * length;
        }
        float sx = carryX;
        float sz = carryZ;
        if (atPoint) {
          const float distance = GroundDistance(x, z, destination->x, destination->z);
          const float stepLength = PlaneLength(sx, sz);
          if (stepLength > distance && stepLength > 1e-6f) {
            sx *= distance / stepLength;
            sz *= distance / stepLength;
          }
          if (distance < 0.05f) {
            sx = 0.0f;
            sz = 0.0f;
          }
        }
        x += sx;
        z += sz;
        y += motion.groundFollow || motion.onGround ? 0.0f : vy;
        // (A unit the server steers turns only as it goes: come to rest, it doesn't turn on.)
        if (!steersAsServer || motion.rotatesOnSpot || PlaneLength(sx, sz) > kRestingStep) {
          facing = WrapAngle(facing + turnPerBeat);
        }
      }
    }

    if (mPlayable) {
      // No further out than the border, or than the server already has it.
      const auto [minX, minZ, maxX, maxZ] = mPlayable();
      x = std::clamp(x, std::min(minX, now.px), std::max(maxX, now.px));
      z = std::clamp(z, std::min(minZ, now.pz), std::max(maxZ, now.pz));
    }
    out = now;
    out.px = x;
    out.pz = z;
    out.py = y;
    if (mHeights && motion.groundFollow) {
      out.py = mHeights(x, z);
    } else if (mHeights && motion.onGround) {
      const auto under = [&](const float atX, const float atZ) {
        const float ground = mHeights(atX, atZ);
        return motion.floats && mWater ? std::max(ground, mWater(atX, atZ)) : ground;
      };
      out.py = now.py + under(x, z) - under(now.px, now.pz); // (a hovercraft or a floater stands above it)
    }
    SetQuat(out, Normalized(Multiply(AboutUp(WrapAngle(facing - baseYaw)), QuatOf(now))));
    return true;
  }

  bool COwnUnitPredictor::HoverWantAt(
    const SUnit& unit,
    const std::int32_t last,
    SHoverWant& out
  ) const
  {
    const SPredictMotion& motion = unit.motion;
    const std::int32_t first = last - kHoverSlotBeats;
    SSynthTransform from;
    SSynthTransform to;
    float ax = 0.0f;
    float az = 0.0f;
    float bx = 0.0f;
    float bz = 0.0f;
    if (
      AuthBefore(unit, first + 1, from) != 1 || AuthBefore(unit, last + 1, to) != 1 ||
      !HoverStepAt(unit, first + 1, ax, az) || !HoverStepAt(unit, last, bx, bz)
    ) {
      return false;
    }
    // The rule of `RawHover` the other way round, for the middle of those steps: from how fast the aircraft goes and
    // speeds up to the velocity it wants, which points to its place and is as long as the way there.
    const float beats = static_cast<float>(kHoverSlotBeats);
    const float vx = (to.px - from.px) / (beats * mConfig.beatSeconds);
    const float vz = (to.pz - from.pz) / (beats * mConfig.beatSeconds);
    const float gainX = (bx - ax) / ((beats - 1.0f) * mConfig.beatSeconds);
    const float gainZ = (bz - az) / ((beats - 1.0f) * mConfig.beatSeconds);
    out.atX = (from.px + to.px) * 0.5f;
    out.atZ = (from.pz + to.pz) * 0.5f;
    out.x = gainX / motion.airMove + vx;
    out.z = gainZ / motion.airMove + vz;
    out.full = PlaneLength(out.x, out.z) >= kHoverFullSpeedShare * motion.maxSpeed;
    if (out.full) {
      return true;
    }
    // The damping depends on the speed that is looked for, so it is looked for in rounds. Each goes half the way: as
    // the aircraft brakes, a whole one goes further past the answer than it was before it.
    for (int round = 0; round < 8; ++round) {
      const float over = std::max(PlaneLength(out.x, out.z), 1.0f);
      const float damping =
        motion.maxSpeed <= over ? motion.airMove : std::min(motion.maxSpeed / over, motion.airDamping);
      out.x = (out.x + (gainX + damping * vx) / motion.airMove) * 0.5f;
      out.z = (out.z + (gainZ + damping * vz) / motion.airMove) * 0.5f;
    }
    return true;
  }

  bool COwnUnitPredictor::HoverSlot(
    const SUnit& unit,
    const SGoal& goal,
    const std::int32_t acts,
    float& x,
    float& z
  ) const
  {
    const float top = unit.motion.maxSpeed;
    if (goal.kind != EGoal::Move || !goal.guessed || !(unit.motion.airMove > 0.0f) || !(top > 0.0f)) {
      return false;
    }
    const auto whole = [&](const std::int32_t last, SHoverWant& want) {
      return acts <= last - kHoverSlotBeats && HoverWantAt(unit, last, want);
    };
    for (std::int32_t last = mNewest; last >= mNewest - kHoverSlotOldBeats; --last) {
      SHoverWant want;
      if (!whole(last, want)) {
        continue;
      }
      // An aircraft that wants less than its top speed is that near to its place, or held back before rising ground.
      // Its place stands still, and what a held one wants moves along with it.
      if (!want.full) {
        x = want.atX + want.x;
        z = want.atZ + want.z;
        SHoverWant before;
        if (PlaneLength(want.x, want.z) <= kHoverLeastSpeedShare * top || !whole(last - kHoverSlotCheckBeats, before)) {
          return true;
        }
        const float flown = PlaneLength(want.atX - before.atX, want.atZ - before.atZ);
        const bool still = before.full
          ? GroundDistance(x, z, before.atX, before.atZ) >= kHoverFullSpeedShare * top - kHoverSlotSpread
          : GroundDistance(x, z, before.atX + before.x, before.atZ + before.z) <= flown * 0.5f + kHoverSlotSpread;
        if (still) {
          return true;
        }
      }
      // Else only the way is known, and the guess says how far.
      const float reach =
        std::max(PlaneLength(goal.x - want.atX, goal.z - want.atZ), top) / PlaneLength(want.x, want.z);
      x = want.atX + want.x * reach;
      z = want.atZ + want.z * reach;
      return true;
    }
    return false;
  }

  bool COwnUnitPredictor::RawHover(
    const SUnit& unit,
    const std::int32_t beat,
    SSynthTransform& out
  ) const
  {
    SSynthTransform now;
    if (beat <= mNewest || !AuthAt(unit, mNewest, now)) {
      return AuthAt(unit, beat, out);
    }
    const SPredictMotion& motion = unit.motion;
    const float dt = mConfig.beatSeconds;
    const float top = motion.maxSpeed;
    // The sim flies an aircraft that isn't winged at a point: it wants the velocity towards the point whose length is
    // the distance, at most its top speed, and accelerates by `KMove` times that less the velocity times a damping
    // (`KMove` at top speed, more as the wanted speed drops, at most `KMoveDamping`). The place moves by the mean of
    // the beat's two velocities.
    struct STarget
    {
      bool has = false;
      float x = 0.0f;
      float z = 0.0f;
    };
    // (Whether it flies now stands for an order the data doesn't hold yet.)
    float stepX = 0.0f; // the velocity of its last step
    float stepZ = 0.0f;
    if (!HoverStepAt(unit, mNewest, stepX, stepZ)) {
      // The data doesn't say how it flies now (its views were missing for more than a few beats): where the newest
      // has it, until the next view tells.
      out = now;
      return true;
    }
    const bool fliesNow = PlaneLength(stepX, stepZ) > kHoverSettledSpeed;
    const auto actsFrom = [this, fliesNow](const SGoal& goal) {
      const bool underWay = goal.underWay != 0 ? goal.underWay > 0 : fliesNow;
      const std::int32_t from = goal.beat +
        (goal.kind == EGoal::Stop ? kHoverStopReactionBeats
           : underWay             ? kHoverUnderWayReactionBeats
                                  : kHoverReactionBeats);
      return goal.answered ? from : std::max(from, mNewest + 1);
    };
    const SGoal* flown = nullptr; // the order the newest view has it flying on
    for (const SGoal& candidate : unit.goals) {
      if (actsFrom(candidate) <= mNewest && (flown == nullptr || candidate.command > flown->command)) {
        flown = &candidate;
      }
    }
    STarget slot;
    slot.has = flown != nullptr && HoverSlot(unit, *flown, actsFrom(*flown), slot.x, slot.z);
    // A Stop flies the aircraft at the place a second of its flight ahead of where it was when the Stop went in.
    // (`sx`, `sz`: the velocity of its last step.)
    std::uint64_t anchorOf = 0;
    bool anchorKnown = false;
    float anchorX = 0.0f;
    float anchorZ = 0.0f;
    const auto targetAt = [&](const std::int32_t at, const float x, const float z, const float sx, const float sz) {
      const SGoal* goal = nullptr;
      for (const SGoal& candidate : unit.goals) {
        if (actsFrom(candidate) <= at && (goal == nullptr || candidate.command > goal->command)) {
          goal = &candidate;
        }
      }
      STarget target;
      if (goal != nullptr && goal == flown && slot.has) {
        target = slot;
      } else if (goal != nullptr && goal->kind == EGoal::Move) {
        target = {true, goal->x, goal->z};
      } else if (goal != nullptr && goal->kind == EGoal::Stop && goal->anchored) {
        target = {true, goal->x, goal->z};
      } else if (goal != nullptr && goal->kind == EGoal::Stop) {
        // Not in the data yet (or the data of that beat is gone): from the flight as predicted so far.
        if (anchorOf != goal->command) {
          anchorOf = goal->command;
          SSynthTransform held;
          float hx = 0.0f;
          float hz = 0.0f;
          const std::int32_t before = actsFrom(*goal) - 1;
          const bool inData = before <= mNewest && AuthAt(unit, before, held) && HoverStepAt(unit, before, hx, hz);
          anchorKnown = inData || before > mNewest;
          anchorX = inData ? held.px + hx * kHoverStopAheadSeconds : x + sx * kHoverStopAheadSeconds;
          anchorZ = inData ? held.pz + hz * kHoverStopAheadSeconds : z + sz * kHoverStopAheadSeconds;
        }
        target = {anchorKnown, anchorX, anchorZ};
      }
      return target;
    };
    const auto fly = [&](const STarget& target, const float x, const float z, float& vx, float& vz, const float time) {
      if (!target.has) {
        return; // no order of ours: as it goes
      }
      const float dx = target.x - x;
      const float dz = target.z - z;
      const float distance = PlaneLength(dx, dz);
      const float wanted = std::min(distance, top);
      const float over = std::max(wanted, 1.0f);
      const float damping = top <= over ? motion.airMove : std::min(top / over, motion.airDamping);
      const float scale = distance > 1e-6f ? wanted / distance : 0.0f;
      const float ax = dx * scale * motion.airMove - vx * damping;
      const float az = dz * scale * motion.airMove - vz * damping;
      vx += ax * time;
      vz += az * time;
    };

    // Its velocity at the newest view. A step is the mean of the velocities at its ends, and places come rounded to
    // the wire's 1/64 unit: the last two steps give the velocity a beat ago, flown on one beat.
    // With a view missing among the last three, its last step's velocity stands for it.
    SSynthTransform before;
    SSynthTransform before2;
    float vx = stepX;
    float vz = stepZ;
    float sx = stepX;
    float sz = stepZ;
    float px = 0.0f;
    float pz = 0.0f;
    if (
      AuthBefore(unit, mNewest, before) == 1 && AuthBefore(unit, mNewest - 1, before2) == 1 &&
      HoverStepAt(unit, mNewest - 1, px, pz)
    ) {
      vx = (now.px - before2.px) / (2.0f * dt);
      vz = (now.pz - before2.pz) / (2.0f * dt);
      fly(targetAt(mNewest, before.px, before.pz, px, pz), before.px, before.pz, vx, vz, dt);
    }
    float x = now.px;
    float z = now.pz;
    const std::int32_t steps = std::min(beat - mNewest, kMostPredictedBeats);
    for (std::int32_t step = 1; step <= steps; ++step) {
      const float ux = vx;
      const float uz = vz;
      fly(targetAt(mNewest + step, x, z, sx, sz), x, z, vx, vz, dt);
      sx = (ux + vx) * 0.5f;
      sz = (uz + vz) * 0.5f;
      x += sx * dt;
      z += sz * dt;
    }
    out = now; // the way it points: the newest the data has
    if (const std::int32_t back = AuthBefore(unit, mNewest, before); back >= 1 && back <= kHoverMostGap) {
      // It follows the ground at its height, and goes on for a while as it climbs or sinks now.
      float climb = (now.py - before.py) / static_cast<float>(back);
      for (std::int32_t step = 1; step <= steps; ++step) {
        climb *= kHoverClimbKept;
        out.py += climb;
      }
    }
    out.px = x;
    out.pz = z;
    return true;
  }

  bool COwnUnitPredictor::RawBetween(
    const SUnit& unit,
    const std::int32_t beat,
    const float part,
    SSynthTransform& out
  ) const
  {
    if (!Raw(unit, beat, out)) {
      return false;
    }
    SSynthTransform next;
    if (part > 1e-3f && Raw(unit, beat + 1, next)) {
      out.px += (next.px - out.px) * part;
      out.py += (next.py - out.py) * part;
      out.pz += (next.pz - out.pz) * part;
      const SQuat q0 = QuatOf(out);
      const SQuat rel = Multiply(QuatOf(next), Conjugate(q0));
      SetQuat(out, Normalized(Multiply(Fade(rel, part), q0)));
    }
    return true;
  }

  bool COwnUnitPredictor::HoverLed(
    const SUnit& unit
  ) const
  {
    if (!mConfig.leadAircraft || !unit.motion.airborne || unit.goals.empty() || mNewest < 0) {
      return false;
    }
    float vx = 0.0f;
    float vz = 0.0f;
    if (!HoverStepAt(unit, mNewest, vx, vz)) {
      return unit.lead > 0.0f; // views missing: as it was, until the data says how it flies
    }
    const float speed = PlaneLength(vx, vz);
    const SGoal* newest = nullptr;
    for (const SGoal& goal : unit.goals) {
      if (newest == nullptr || goal.command > newest->command) {
        newest = &goal;
      }
    }
    if (newest->kind == EGoal::Other) {
      return false;
    }
    if (newest->kind == EGoal::Stop && newest->answered && mNewest - newest->beat >= kHoverStopLedBeats) {
      return false;
    }
    if (unit.lead <= 0.0f) {
      // Its lead starts once it is under way on a move (a braking aircraft isn't sped up to be led).
      return newest->kind == EGoal::Move && speed >= kHoverSlowShare * unit.motion.maxSpeed;
    }
    // Arrived, or come to rest on a Stop: led or not it is drawn at the same place, and the next order starts fresh.
    return !(newest->answered && mNewest - newest->beat >= kStartGraceBeats && speed < kHoverSettledSpeed);
  }

  float COwnUnitPredictor::LeadTowards(
    const SUnit& unit,
    const float wanted,
    const std::int32_t gap
  ) const
  {
    float lead = wanted;
    // As beats without game time come between the display's beat and the one shown ahead (a pause begins or ends), the
    // beat the aircraft is drawn at still goes on one a tick: its share of the lead changes by as many at once.
    const float before = unit.shown ? std::max(unit.lead - static_cast<float>(gap - unit.leadGap), 0.0f) : 0.0f;
    if (wanted != before) {
      SSynthTransform kept;
      SSynthTransform changed;
      const float keptWhole = std::floor(before);
      const float wantedWhole = std::floor(wanted);
      const bool free =
        RawBetween(unit, mLowestDisplay + static_cast<std::int32_t>(keptWhole), before - keptWhole, kept) &&
        RawBetween(unit, mLowestDisplay + static_cast<std::int32_t>(wantedWhole), wanted - wantedWhole, changed) &&
        Distance(kept, changed) <= kHoverLeadFree &&
        std::abs(WrapAngle(YawOf(QuatOf(kept)) - YawOf(QuatOf(changed)))) <= kLeadFreeTurn;
      if (!free) {
        lead = std::clamp(wanted, before - kHoverLeadDown, before + kHoverLeadUp);
      }
    }
    return lead;
  }

  bool COwnUnitPredictor::RawSteered(
    const SUnit& unit,
    const std::int32_t beat,
    const float part,
    SSynthTransform& out
  ) const
  {
    if (!RawBetween(unit, beat, part, out)) {
      return false;
    }
    SSynthTransform next;
    if (part > 1e-3f && Raw(unit, beat + 1, next)) {
      const float turn = WrapAngle(YawOf(QuatOf(next)) - YawOf(QuatOf(out)));
      SetQuat(out, Normalized(Multiply(AboutUp(turn * part), QuatOf(out))));
    }
    return true;
  }

  float COwnUnitPredictor::SteeredLead(
    SUnit& unit,
    const float full,
    const std::int32_t gap,
    bool& bridges
  ) const
  {
    bridges = false;
    SGoal* newest = nullptr;
    for (SGoal& goal : unit.goals) {
      if (newest == nullptr || goal.command > newest->command) {
        newest = &goal;
      }
    }
    bool answers = false; // a new order to show it acting on this tick, whatever lead it has
    if (newest != nullptr && newest->command > unit.ledOf) {
      unit.ledOf = newest->command;
      unit.followsViews = false;
      answers = newest->kind == EGoal::Move;
      const bool guesses = newest->guessed || newest->wayUnsure;
      // Of a unit alone, as the client has it when the order starts: it may still be turning.
      const std::int32_t starts = std::max(newest->beat + mReactionBeats - 1, mNewest);
      SSynthTransform held;
      if (answers && (guesses ? AuthAt(unit, mNewest, held) : Raw(unit, starts, held))) {
        const SSteerTarget target = SteersAt(unit, *newest, mNewest + 1, held.px, held.pz);
        const float yaw = YawOf(QuatOf(held));
        const float off = WrapAngle(std::atan2(target.dx, target.dz) - yaw);
        SSynthTransform before;
        const bool stands = (guesses ? AuthAt(unit, mNewest - 1, before) : Raw(unit, starts - 1, before))
          ? PlaneLength(held.px - before.px, held.pz - before.pz) <= kRestingStep
          : true;
        float astern = kAsternDegrees * (kPi / 180.0f);
        if (guesses && (stands || newest->wayUnsure)) {
          astern = kAsternUnsureDegrees * (kPi / 180.0f);
        } else if (stands) {
          astern = kPi; // alone and standing it points the very way the client has it
        }
        answers = std::abs(off) <= astern;
        if (!answers && !guesses && !stands) {
          // Near enough it backs up all the way, whichever side the point is on.
          SSteering starting;
          starting.body = yaw;
          starting.vx = held.px - before.px;
          starting.vz = held.pz - before.pz;
          StartSteering(starting, unit.motion, mConfig.beatSeconds, target);
          answers = starting.state != ESteering::Drive &&
            BacksUp(unit.motion, PlaneLength(target.dx, target.dz), std::abs(off), 0.0f, true); // once it stands
        }
        newest->sideOpen = !answers && !guesses;
        if (answers && newest->wayUnsure) {
          // The corner it is steered to first may not be the server's: the point itself has to lie on the same side.
          const float whole = WrapAngle(std::atan2(newest->x - held.px, newest->z - held.pz) - yaw);
          answers = std::abs(whole) <= astern && (whole * off >= 0.0f || std::abs(whole) + std::abs(off) < kPi * 0.5f);
        }
      }
      // A unit the sim holds in place takes the order and doesn't act on it yet: shown acting, it slid back.
      answers = answers && !unit.motion.waits;
      const bool guessedWay = newest->guessed || newest->wayUnsure || newest->goesOn;
      answers = answers && (unit.bridging || !guessedWay || PlaneLength(unit.ex, unit.ez) < kTooFarOffToLead);
      unit.bridged = answers;
      // (Clicked again while it is led on the last order, it is led for no longer than from the first.)
      if (answers && !unit.bridging) {
        unit.bridgedAt = mNewest;
      }
      if (answers) {
        unit.handedOver = false;
        unit.wrongBeats = 0;
        unit.foretold.clear();
      }
    }
    const float views =
      mConfig.viewsAtNewest ? std::min(full, static_cast<float>(std::max(mNewest - mLowestDisplay, 0))) : 0.0f;
    float wanted = unit.handedOver ? views : full;
    if (newest != nullptr) {
      unit.followsViews = unit.followsViews || newest->guessed || newest->wayUnsure || newest->goesOn ||
        newest->sideOpen || newest->kind == EGoal::Other;
      bridges = unit.followsViews && unit.bridged && newest->kind == EGoal::Move &&
        (newest->actedFrom < 0 || mNewest < newest->actedFrom) &&
        (!newest->answered || mNewest - newest->beat < std::min(kStartGraceBeats, mReactionBeats + kLedPastReaction)) &&
        mNewest - unit.bridgedAt < kStartGraceBeats;
    }
    if (unit.motion.waits || (unit.followsViews && !bridges)) {
      bridges = false;
      wanted = views;
    }
    // Without an order of the client's there is nothing to answer, and what the server moves the unit for (a patrol, a
    // shove, a formation) isn't known here: drawn ahead, it was put back with every change of its way.
    const bool noOrder = newest == nullptr && wanted > views;
    if (noOrder) {
      wanted = views;
    }
    if (!unit.shown || answers) {
      return wanted;
    }
    const float lead = LeadTowards(unit, wanted, gap);
    if (noOrder && lead > wanted) {
      return std::max(wanted, lead + kHoverLeadDown - kNoOrderDown);
    }
    return (unit.motion.waits || unit.followsViews) && lead > wanted
      ? std::max(wanted, lead + kHoverLeadDown - kBridgeDown)
      : lead;
  }

  void COwnUnitPredictor::KeepTravel(
    const SUnit& unit,
    const float beforeX,
    const float beforeZ,
    const float stepX,
    const float stepZ,
    const float stepYaw,
    const SSynthTransform& raw,
    SSynthTransform& shown
  ) const
  {
    float x = shown.px - unit.shownAt.px;
    float z = shown.pz - unit.shownAt.pz;
    const float changeX = x - unit.stepX;
    const float changeZ = z - unit.stepZ;
    const float change = PlaneLength(changeX, changeZ);
    const float most =
      PlaneLength(stepX - beforeX, stepZ - beforeZ) + kMostVelocityChange * unit.motion.maxSpeed * mConfig.beatSeconds;
    if (change > most) {
      x = unit.stepX + changeX * (most / change);
      z = unit.stepZ + changeZ * (most / change);
    }
    // (A prediction's own longer step is a change of mind, not motion; one past `snapDistance` is a teleport.)
    const float ahead = PlaneLength(stepX, stepZ);
    const float fastest = kMostDrawnPace * unit.motion.maxSpeed * mConfig.beatSeconds;
    const float longest = ahead > mConfig.snapDistance ? ahead : fastest;
    if (const float step = PlaneLength(x, z); step > longest) {
      x *= longest / step;
      z *= longest / step;
    }
    // Issue #795: a unit whose body points the way it goes isn't drawn sliding across it, more than the prediction has
    // it slide. What is held back stays in the correction, up to `kMostHeldSeconds` of the unit's way.
    if (!unit.motion.facesSlowly) {
      float slides = kMostSlide;
      if (ahead > kRestingStep) {
        const float off = std::abs(WrapAngle(std::atan2(stepX, stepZ) - stepYaw));
        slides = std::max(slides, std::min(off, kPi - off));
      }
      const float yaw = YawOf(QuatOf(shown));
      const float sideX = std::cos(yaw);
      const float sideZ = -std::sin(yaw);
      const float side = x * sideX + z * sideZ;
      const float along = std::abs(x * sideZ - z * sideX);
      const float sideMost = std::max(along * std::tan(std::min(slides, kPi * 0.49f)), kSettlingStep);
      const float held = side - std::clamp(side, -sideMost, sideMost);
      const float left =
        PlaneLength(unit.shownAt.px + x - held * sideX - raw.px, unit.shownAt.pz + z - held * sideZ - raw.pz);
      if (held != 0.0f && left <= kMostHeldSeconds * unit.motion.maxSpeed) {
        x -= held * sideX;
        z -= held * sideZ;
      }
    }
    const float drawn = PlaneLength(unit.stepX, unit.stepZ);
    if (drawn > kRestingStep && stepX * beforeX + stepZ * beforeZ >= 0.0f) {
      const float ux = unit.stepX / drawn;
      const float uz = unit.stepZ / drawn;
      const float back = std::min(x * ux + z * uz, 0.0f);
      x -= back * ux;
      z -= back * uz;
    }
    shown.px = unit.shownAt.px + x;
    shown.pz = unit.shownAt.pz + z;
  }

  bool COwnUnitPredictor::DisplaySteered(
    SUnit& unit,
    SSynthTransform& last,
    SSynthTransform& cur
  )
  {
    SDriveStep drive;
    if (!mAdvanced || (mHeld && unit.lead > 0.0f)) {
      if (!unit.shown) {
        return false;
      }
      mStats.heldUnticked += mAdvanced ? 1u : 0u;
      last = unit.shownAt;
      cur = unit.shownAt;
      return true;
    }
    // What the prediction says of the beats to come, for the views to be held against when they are here (Foretold).
    // Of a unit left to the views too: that is how it is taken back.
    SSynthTransform coming;
    const bool handedOver = std::exchange(unit.handedOver, false);
    const bool foretells = mDisplayBeat > mNewest && Raw(unit, mDisplayBeat, coming);
    unit.handedOver = handedOver;
    if (foretells) {
      while (!unit.foretold.empty() && unit.foretold.back().beat >= mDisplayBeat) {
        unit.foretold.pop_back();
      }
      unit.foretold.push_back({mDisplayBeat, coming});
      if (unit.foretold.size() > static_cast<std::size_t>(kMostPredictedBeats)) {
        unit.foretold.pop_front();
      }
    }
    const float full = static_cast<float>(std::max(mDisplayBeat - mLowestDisplay, 0));
    const std::int32_t gap = (mLedReal - mLowestReal) - (mDisplayBeat - mLowestDisplay);
    bool bridges = false;
    const float lead = SteeredLead(unit, full, gap, bridges);
    unit.bridging = bridges;
    const float whole = std::floor(lead);
    const std::int32_t beat = mLowestDisplay + static_cast<std::int32_t>(whole);
    const float part = lead - whole;
    SSynthTransform raw;
    if (!RawSteered(unit, beat, part, raw)) {
      return false;
    }
    SSynthTransform shown = raw;
    if (unit.shown) {
      // A unit that stood goes off at the click with its new lead: the beat before is where it stands at that one too.
      if (
        SSynthTransform stood; lead > unit.lead && PlaneLength(unit.stepX, unit.stepZ) < kRestingStep &&
        RawSteered(unit, beat - 1, part, stood) && Distance(stood, unit.rawAt) < kRestingStep
      ) {
        unit.rawBeat = beat - 1;
        unit.rawPart = part;
      }
      // What the client learned since the last tick, as a correction of that tick's place.
      SSynthTransform again;
      if (!RawSteered(unit, unit.rawBeat, unit.rawPart, again)) {
        again = unit.rawAt;
      }
      float dx = unit.rawAt.px - again.px;
      float dy = unit.rawAt.py - again.py;
      float dz = unit.rawAt.pz - again.pz;
      if (const float length = std::sqrt(dx * dx + dy * dy + dz * dz); length > 1e-4f) {
        ++mStats.corrections;
        mStats.correctionSum += length;
        mStats.correctionMost = std::max(mStats.correctionMost, static_cast<double>(length));
      }
      // A tick that isn't about a beat on from the last (the display caught up): the screen goes on from where it was.
      const float ticks = static_cast<float>(beat - unit.rawBeat) + part - unit.rawPart;
      SSynthTransform next;
      if (std::abs(ticks - 1.0f) > kMostPaceChange && RawSteered(unit, unit.rawBeat + 1, unit.rawPart, next)) {
        dx += next.px - raw.px;
        dy += next.py - raw.py;
        dz += next.pz - raw.pz;
        unit.bridgeAhead = std::max(unit.bridgeAhead, PlaneLength(next.px - raw.px, next.pz - raw.pz));
      } else {
        next = raw;
      }
      unit.bridgeAhead = bridges ? unit.bridgeAhead : 0.0f;
      unit.ex += dx;
      unit.ey += dy;
      unit.ez += dz;
      const float stepX = next.px - again.px;
      const float stepZ = next.pz - again.pz;
      drive = {stepX, stepZ};
      const float error = std::sqrt(unit.ex * unit.ex + unit.ey * unit.ey + unit.ez * unit.ez);
      if (error > mConfig.snapDistance) {
        drive.snap = true;
        ++mStats.snaps;
        unit.ex = unit.ey = unit.ez = 0.0f;
      } else {
        const float keep = mConfig.smoothSeconds > 0.0f ? std::exp(-mConfig.beatSeconds / mConfig.smoothSeconds) : 0.0f;
        // The correction moves the unit by its own step at most, and by no more than it can lose again on the way
        // there (KeepTravel): taken faster, it overshot its place and swung about it.
        const float flat = PlaneLength(unit.ex, unit.ez);
        const float fullStep = unit.motion.maxSpeed * mConfig.beatSeconds;
        const float settling = std::max(std::min(kSettlingShare * flat, kMostSettlingStep * fullStep), kSettlingStep);
        // (Led on a guess, what the lead put it ahead by is left: the lead takes that back itself.)
        const float most = std::min(
          {std::max(kSteeredCorrection * PlaneLength(stepX, stepZ), settling),
           std::sqrt(2.0f * kMostVelocityChange * fullStep * flat),
           std::max(flat - unit.bridgeAhead, 0.0f)}
        );
        const float kept = flat > 1e-6f ? std::max(keep, 1.0f - most / flat) : keep;
        unit.ex *= kept;
        unit.ey *= keep;
        unit.ez *= kept;
        // The facing follows the predicted one: a few beats ahead of it, it waits there instead of turning back.
        const float rawTurn = WrapAngle(YawOf(QuatOf(next)) - YawOf(QuatOf(again)));
        const float rate = unit.motion.facesSlowly ? unit.motion.turnFacingDegrees : unit.motion.turnRateDegrees;
        const float turnStep = rate * (kPi / 180.0f) * mConfig.beatSeconds;
        const float drawnYaw = YawOf(QuatOf(unit.shownAt));
        const float rawYaw = YawOf(QuatOf(raw));
        float wantedYaw = rawYaw;
        if (!unit.motion.facesSlowly && !bridges && PlaneLength(stepX, stepZ) > kRestingStep) {
          const float side = unit.ez * std::sin(rawYaw) - unit.ex * std::cos(rawYaw);
          const float way = stepX * std::sin(rawYaw) + stepZ * std::cos(rawYaw) < 0.0f ? -1.0f : 1.0f;
          wantedYaw += way * std::clamp(std::atan2(side, kSteersBackAhead), -kSteersBackMost, kSteersBackMost);
        }
        float turn = WrapAngle(wantedYaw - drawnYaw);
        // (Nor does steering back to its place turn it against a turn it hasn't drawn to the end.)
        if (
          turn * rawTurn < 0.0f &&
          ((std::abs(rawTurn) > kFacingDrift * turnStep && std::abs(turn) <= kFacingWaits * turnStep) ||
           (std::abs(rawTurn) > kNoseTurns * turnStep && WrapAngle(rawYaw - drawnYaw) * rawTurn > 0.0f))
        ) {
          turn = 0.0f;
        }
        // (And turned no faster than the unit can turn at that pace, or twice that where the server's turns so.)
        const float turnLimit = unit.motion.facesSlowly
          ? turnStep
          : EffectiveTurnLimit(unit.motion, std::min(PlaneLength(stepX, stepZ), fullStep), mConfig.beatSeconds);
        const float turnMost = turnLimit > 0.0f
          ? std::min(
              std::abs(rawTurn) + kFacingCatchUp * turnStep, std::clamp(std::abs(rawTurn), turnLimit, 2.0f * turnLimit)
            )
          : std::abs(rawTurn);
        turn = std::clamp(turn, -turnMost, turnMost);
        SetQuat(shown, Normalized(Multiply(AboutUp(WrapAngle(drawnYaw + turn - YawOf(QuatOf(raw)))), QuatOf(raw))));
      }
      shown.px += unit.ex;
      shown.py += unit.ey;
      shown.pz += unit.ez;
      if (
        SSynthTransform earlier;
        error <= mConfig.snapDistance && RawSteered(unit, unit.rawBeat - 1, unit.rawPart, earlier)
      ) {
        KeepTravel(unit, again.px - earlier.px, again.pz - earlier.pz, stepX, stepZ, YawOf(QuatOf(next)), raw, shown);
        unit.ex = shown.px - raw.px;
        unit.ez = shown.pz - raw.pz;
      }
    }
    SetQuat(unit.eq, Normalized(Multiply(QuatOf(shown), Conjugate(QuatOf(raw)))));
    last = unit.shown ? unit.shownAt : shown;
    unit.stepX = shown.px - last.px;
    unit.stepZ = shown.pz - last.pz;
    mDisplayCorrection =
      !unit.shown || drive.Correction(unit.stepX, unit.stepZ, unit.motion.maxSpeed * mConfig.beatSeconds);
    cur = shown;
    unit.shown = true;
    unit.shownAt = shown;
    unit.rawAt = raw;
    unit.rawBeat = beat;
    unit.rawPart = part;
    unit.lead = lead;
    unit.leadGap = gap;
    ++mStats.displayed;
    mStats.ledDisplayed += lead > 0.0f ? 1u : 0u;
    mStats.predictedDisplayed += static_cast<float>(mLowestDisplay) + lead > static_cast<float>(mNewest) ? 1u : 0u;
    return true;
  }

  void COwnUnitPredictor::Foretold(
    SUnit& unit
  )
  {
    while (!unit.foretold.empty() && unit.foretold.front().beat < mNewest) {
      unit.foretold.pop_front();
    }
    SSynthTransform now;
    SSynthTransform before;
    if (!AuthAt(unit, mNewest, now) || !AuthAt(unit, mNewest - 1, before)) {
      return;
    }
    if (!unit.foretold.empty() && unit.foretold.front().beat == mNewest) {
      const SSynthTransform& said = unit.foretold.front().at;
      const float off = GroundDistance(said.px, said.pz, now.px, now.pz);
      const float fullStep = unit.motion.maxSpeed * mConfig.beatSeconds;
      unit.wrongBeats = off > kForetoldWrong * fullStep ? unit.wrongBeats + 1 : 0;
      unit.rightBeats = off <= kForetoldRight * fullStep ? unit.rightBeats + 1 : 0;
    }
    if (unit.wrongBeats >= kHandOverBeats) {
      mStats.handedOver += unit.handedOver ? 0u : 1u;
      unit.handedOver = true;
    } else if (unit.handedOver) {
      // Taken back once the prediction has been right for a while, or for an order given to it at rest, where both
      // draw it at the same place.
      const bool rests = PlaneLength(now.px - before.px, now.pz - before.pz) < kRestingStep;
      const bool newOrder = std::ranges::any_of(unit.goals, [](const SGoal& goal) {
        return !goal.answered && goal.kind == EGoal::Move;
      });
      if (unit.rightBeats >= kTakeBackBeats || (rests && newOrder)) {
        unit.handedOver = false;
        unit.wrongBeats = 0;
      }
    }
  }

  bool COwnUnitPredictor::DisplayHover(
    SUnit& unit,
    SSynthTransform& last,
    SSynthTransform& cur
  )
  {
    SDriveStep drive;
    // Held as every led unit is through beats without game time, while it is shown ahead; shown on the display's beat
    // it stands with the data.
    if (!mAdvanced || (mHeld && unit.lead > 0.0f)) {
      if (!unit.shown) {
        return false;
      }
      mStats.heldUnticked += mAdvanced ? 1u : 0u;
      last = unit.shownAt;
      cur = unit.shownAt;
      return true;
    }
    const float full = static_cast<float>(std::max(mDisplayBeat - mLowestDisplay, 0));
    const float wanted = HoverLed(unit) ? full : 0.0f;
    const std::int32_t gap = (mLedReal - mLowestReal) - (mDisplayBeat - mLowestDisplay);
    const float lead = LeadTowards(unit, wanted, gap);
    if (lead <= 0.0f && wanted <= 0.0f) {
      // On the display's beat since the tick before, with nothing left to fade, it is the data's unit, drawn as one
      // that is never led.
      const float left = std::sqrt(unit.ex * unit.ex + unit.ey * unit.ey + unit.ez * unit.ez);
      if (!unit.shown || (unit.lead <= 0.0f && left < kHoverRestError)) {
        unit.shown = false;
        unit.lead = 0.0f;
        unit.ex = unit.ey = unit.ez = 0.0f;
        return false;
      }
    }
    const float wholeLead = std::floor(lead);
    const std::int32_t beat = mLowestDisplay + static_cast<std::int32_t>(wholeLead);
    SSynthTransform raw;
    if (!RawBetween(unit, beat, lead - wholeLead, raw)) {
      return false;
    }
    if (unit.shown) {
      // What the client learned since the last tick, as a correction of that tick's place, faded as any other.
      SSynthTransform again;
      const float lastWhole = std::floor(unit.lead);
      if (RawBetween(unit, unit.rawBeat, unit.lead - lastWhole, again)) {
        drive = {raw.px - again.px, raw.pz - again.pz};
        const float dx = unit.rawAt.px - again.px;
        const float dy = unit.rawAt.py - again.py;
        const float dz = unit.rawAt.pz - again.pz;
        const float length = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (length > 1e-4f) {
          ++mStats.corrections;
          mStats.correctionSum += length;
          mStats.correctionMost = std::max(mStats.correctionMost, static_cast<double>(length));
        }
        unit.ex += dx;
        unit.ey += dy;
        unit.ez += dz;
      }
      const float error = std::sqrt(unit.ex * unit.ex + unit.ey * unit.ey + unit.ez * unit.ez);
      if (error > mConfig.snapDistance) {
        drive.snap = true;
        ++mStats.snaps;
        unit.ex = unit.ey = unit.ez = 0.0f;
      } else {
        const float keep = mConfig.smoothSeconds > 0.0f ? std::exp(-mConfig.beatSeconds / mConfig.smoothSeconds) : 0.0f;
        unit.ex *= keep;
        unit.ey *= keep;
        unit.ez *= keep;
      }
    }
    SSynthTransform shown = raw;
    shown.px += unit.ex;
    shown.py += unit.ey;
    shown.pz += unit.ez;
    // Its first tick ahead starts where the data had it a beat ago, as it was drawn until now.
    SSynthTransform dataBefore;
    last = unit.shown ? unit.shownAt : AuthAt(unit, mLowestDisplay - 1, dataBefore) ? dataBefore : shown;
    unit.stepX = shown.px - last.px;
    unit.stepZ = shown.pz - last.pz;
    mDisplayCorrection =
      !unit.shown || drive.Correction(unit.stepX, unit.stepZ, unit.motion.maxSpeed * mConfig.beatSeconds);
    cur = shown;
    unit.shown = true;
    unit.shownAt = shown;
    unit.rawAt = raw;
    unit.rawBeat = beat;
    unit.lead = lead;
    unit.leadGap = gap;
    unit.eq = SSynthTransform{};
    ++mStats.displayed;
    ++mStats.hoverDisplayed;
    mStats.ledDisplayed += lead > 0.0f ? 1u : 0u;
    mStats.hoverLedDisplayed += lead > 0.0f ? 1u : 0u;
    mStats.predictedDisplayed += static_cast<float>(mLowestDisplay) + lead > static_cast<float>(mNewest) ? 1u : 0u;
    return true;
  }

  void COwnUnitPredictor::Trim(
    SUnit& unit
  ) const
  {
    // Keep what the display may still ask for: from just before the lowest display beat on, and at least two; and
    // what an order may still be predicted from (ReactedSince, Raw: the two beats before it went in).
    const std::int32_t keepFrom = std::min(mLowestDisplay, mNewest - kStartGraceBeats) - 3;
    while (unit.history.size() > 2u && unit.history[1].beat <= keepFrom) {
      unit.history.pop_front();
    }
  }
} // namespace scfa::remote::client
