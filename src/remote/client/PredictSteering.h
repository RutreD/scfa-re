// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>

// Added in our engine implementation, server mode (docs/servers/CLIENT_SERVER.md "Own units on the client"): the
// simulation's ground and naval steering, as the client's prediction plays it. The simulation's own is
// `CAiPathSpline::Generate` (moho/ai/CAiPathSpline.cpp); tests/sim/PredictSteeringTests.cpp runs both from the same
// starts and keeps them in step. What the client doesn't know is left out: the other units in the way, and a unit's
// place in a formation.

namespace scfa::remote::client
{
  /**
   * How a unit moves, from its blueprint's `Physics` (speeds per second, turn rates in degrees per second).
   */
  struct SPredictMotion
  {
    float maxSpeed = 0.0f;
    float acceleration = 0.0f;
    float brake = 0.0f; // 0: the blueprint has no MaxBrake, and the unit brakes at `acceleration` (as the engine does)
    float turnRateDegrees = 0.0f;
    bool groundFollow = false; // stands on the terrain (land units): heights from `SetHeights`
    bool onGround = false;     // in the land or seabed layer: its height changes as the terrain under it does
    bool floats = false;       // hovers or floats over water: there its height changes as the water's does
    bool leads = false;        // may be shown ahead at all (mobile, not winged, not attached)
    bool idle = false;         // no order in its queue in the newest view
    bool waits = false;        // the sim holds it where it is, whatever it is ordered (`SHeldView::waits`)
    /**
     * An aircraft that isn't winged: flown by the sim's hover rule, with its blueprint's `Air.KMove` and
     * `Air.KMoveDamping`; `maxSpeed` is its `Air.MaxAirspeed`. `airborne`: in the air layer in the newest view.
     */
    bool hover = false;
    bool airborne = false;
    float airMove = 0.0f;
    float airDamping = 0.0f;
    /**
     * A unit the simulation's steering drives (`StartSteering`, `StepSteering`): everything on the ground and on water.
     * False: the values below aren't given, and the unit is turned to its target and driven along its nose.
     */
    bool steered = false;
    bool facesSlowly = false; // a hovercraft: its body follows the way it is steered at `turnFacingDegrees`
    bool rotatesOnSpot = false;
    bool wideTurns = false;         // turns so wide that it slows down for its target's bearing
    float rotateOnSpotBelow = 0.0f; // with `rotatesOnSpot`: slower than this share of its top speed it turns standing
    float maxSpeedReverse = 0.0f;   // 0: it never backs up
    float steerForce = 0.0f;        // how fast it loses its sideways motion; 0: at `acceleration`
    float turnFacingDegrees = 0.0f;
    float turnRadius = 0.0f;      // 0: turns at `turnRateDegrees` at any speed
    float backUpDistance = -1.0f; // a target this near behind it is backed up to, with its back to it
    // Its blueprint's own, whatever slows it or speeds it up: how fast it counts as moving when it sets off, and how
    // near it starts to brake, go by these. 0: not given, by the values above.
    float fullSpeed = 0.0f;
    float hardestBrake = 0.0f;
    float wadesTo = 0.0f;   // it goes slower in water no deeper than this (`WadingShare`); 0: at any depth as fast
    float extent = 0.0f;    // its body's longer side: how far past where it comes to a stop it needs room
    std::int32_t sizeX = 0; // its footprint in cells; 0: not given
    std::int32_t sizeZ = 0;

    [[nodiscard]] bool operator==(const SPredictMotion& other) const noexcept = default;
  };

  /**
   * What a steered unit is doing.
   */
  enum class ESteering : std::uint8_t
  {
    Drive,        // forward, at its target
    Arrive,       // rolling out at its target
    StopForward,  // rolling out, to back up next
    BackUp,       // backwards
    StopBackward, // rolling out of backing up, to drive next
    Unsteered,    // braking since it was there (`SSteerTarget::reached`)
    Rest          // come to a stop where it was going; it sets off again only while its target is out of reach
  };

  /**
   * A steered unit's motion between two beats.
   */
  struct SSteering
  {
    float vx = 0.0f; // the last beat's step, world units
    float vz = 0.0f;
    float way = 0.0f;  // the way it is steered (radians); it moves along it, or against it backing up
    float body = 0.0f; // the way its body points: `way`, except for a hovercraft
    ESteering state = ESteering::Drive;
    bool backwards = false; // backs up all the way to its target, its back to it
    bool starts = false;    // no beat steered yet
  };

  /**
   * What `StepSteering` steers at: the way from the unit to it, and how far the unit still has to go in all.
   */
  struct SSteerTarget
  {
    float dx = 0.0f;
    float dz = 0.0f;
    float left = 0.0f;       // along the route, where the unit stops
    float mostSpeed = -1.0f; // no faster than this (world units a second); negative: its blueprint's speed
    bool reached = false;    // it is there: the unit isn't steered any more and brakes
    float wading = 1.0f;     // the share of its speed it has where it is (`WadingShare`)
  };

  /**
   * Whether the unit may stand (dx, dz) off the place it has before a step. Empty: it may anywhere.
   */
  using SteerFits = std::function<bool(float dx, float dz)>;

  /**
   * The share of its speed a unit has in water `depth` deep: a ship that can walk ashore slows down off the beach.
   */
  [[nodiscard]] float WadingShare(const SPredictMotion& motion, float depth) noexcept;

  /**
   * A new target for a unit moving as `steering` has it (`vx`, `vz`, and `body` for the way it points): whether it
   * drives there, backs up first, or backs up all the way.
   */
  void StartSteering(SSteering& steering, const SPredictMotion& motion, float beatSeconds, const SSteerTarget& target);
  /**
   * One beat on: `steering` gets the beat's step and turn, and what the unit does next. Turning to its target without
   * the room to come to a stop ahead (`fits`), it stops and backs up; without room behind it, it stops backing up.
   */
  void StepSteering(
    SSteering& steering,
    const SPredictMotion& motion,
    float beatSeconds,
    const SSteerTarget& target,
    const SteerFits& fits = {}
  );
} // namespace scfa::remote::client
