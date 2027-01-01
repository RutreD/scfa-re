// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/math/Quaternion.h"
#include "moho/math/Vector3.h"
#include "legacy/containers/String.h"
#include "moho/animation/IAniManipulator.h"
#include "moho/misc/WeakPtr.h"
#include "moho/lua/CScrLuaObjectFactory.h"

namespace scfa
{
  class ReadArchive;
  class RRef;
  class RType;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class Unit;

  /**
   * Tilts one watched bone so it points along the thrust its unit's motion is
   * producing, easing toward the new direction at a bounded turn rate, so a
   * hovering or flying unit's engine nozzles visibly swivel.
   *
   * The layout comes off the default constructor, which after chaining to
   * `IAniManipulator::IAniManipulator` writes both vftables, the two cap
   * vectors, and the two turn scalars. `sizeof` is pinned twice over: by
   * `CThrustManipulatorTypeInfo::Init`, and by `NewRef`, which passes 0xE8 to
   * `::operator new`.
   *
   * `mThrustBoneIndex`, `mRestDirection` and `mOrientation` are deliberately
   * absent from that list: neither constructor initializes them before the
   * watched bone is resolved, and the default constructor never does at all.
   *
   * This class previously existed only as reach-in views over an empty stub of
   * the same name -- `CThrustManipulatorSerializer` in this subsystem's .cpp
   * and a deleted overlay in `moho/sim/ManipulatorLuaFunctionThunks.cpp` --
   * with every use going through a `reinterpret_cast`. The stub inherited
   * `IAniManipulator::sType`; `sType` below is what separates them again.
   */
  class CThrustManipulator : public IAniManipulator
  {
  public:
    /**
     * Builds detached/default thrust-manipulator state for the reflection construction paths
     * (`CThrustManipulatorTypeInfo::NewRef`/`CtrRef`): no bound unit, empty label.
     */
    CThrustManipulator();

    /**
     * Builds a thrust manipulator bound to `unit`'s actor and sim, watching `thrustBoneIndex`.
     */
    CThrustManipulator(const char* label, Unit* unit, int thrustBoneIndex);

    /**
     * Nothing of its own.
     */
    ~CThrustManipulator() override = default;

    /**
     * Turns the unit's motion force plus its roll-induced bone displacement into a thrust direction, clamps it per-axis
     * into the configured caps, and rotates the watched bone toward it by at most `mTurnSpeed` radians.
     */
    bool ManipulatorUpdate() override;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): `mPoseWriteKind`
     * codes of this type.
     */
    static constexpr std::uint8_t kPoseWriteNone = 0u;
    static constexpr std::uint8_t kPoseWriteTurn = 1u;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): what this tick's update would write into the pose (a
     * code above, or `kPoseWriteUnknown`), and in `outSteady` whether it would leave this manipulator as it is.
     */
    [[nodiscard]] std::uint8_t EvaluatePoseStep(bool& outSteady) const;

  private:
    /**
     * Engine refactor: the turn of `ManipulatorUpdate` without its stores, from the thrust bone's world
     * position and the watched bone's composite orientation as the update reads them from the pose.
     */
    [[nodiscard]] moho::math::Quaternionf NextThrustOrientation(
      const Unit& unit,
      const moho::math::Vector3f& boneWorldPos,
      const moho::math::Quaternionf& compositeOrient
    ) const;

  public:
    /**
     * Reads the `IAniManipulator` base payload, the owning unit's weak pointer, the label, the watched bone index and
     * thrusting flag, both cap vectors, both turn scalars, the rest direction and the orientation.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Writes the same eleven payloads `MemberDeserialize` reads, in the same
     * order.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Resolves and caches this class's reflected type descriptor. Unlike `CStorageManipulator`, which carries this body
     * twice -- every such use was inlined, the serializer helper's included.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Pairs the complete object with its dynamic reflected type. The body dispatches `GetClass` through the subobject
     * vptr and then walks `this` back by the subobject offset.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Cached reflected type descriptor, filled from `scfa::LookupRType`.
     */
    static scfa::RType* sType;

    /**
     * The unit whose motion drives the thrust direction. Null on an instance
     * built by the reflection construction paths, until deserialization
     * binds one.
     */
    WeakPtr<Unit> mUnit;
    std::int32_t mThrustBoneIndex;
    bool mThrusting;
    moho::math::Vector3f mCapMin;
    moho::math::Vector3f mCapMax;
    float mTurnForceMult;
    float mTurnSpeed;
    moho::math::Vector3f mRestDirection;
    moho::math::Quaternionf mOrientation;
    /**
     * Name this manipulator was created under. Written by both constructors
     * and carried through save/load.
     */
    fa::string mLabel;
    /**
     * Bone this manipulator swivels, and the bone whose world transform the
     * roll correction is measured at.
     * Written `false` by both constructors and carried through save/load. Like
     * `mLabel` -- no code path outside the two serializers touches it.
     * Per-axis lower bound on the bone-local thrust direction.
     * Per-axis upper bound on the bone-local thrust direction.
     * Scales how much the roll-induced bone displacement adds to the thrust.
     * Largest orientation change allowed per tick, in radians.
     * The watched bone's local +Z axis at construction -- the direction the
     * nozzle points before any thrust is applied, and the `currentUp` every
     * shortest-arc delta is measured from.
     * The delta rotation applied to the watched bone last tick.
     */
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_PoseSteadySkip), never saved: what the last update read from the
     * pose -- the thrust bone's world position and the watched bone's composite orientation; `mSteadyValid`
     * false when it returned before reading them.
     */
    moho::math::Vector3f mSteadyBoneWorldPos{};
    moho::math::Quaternionf mSteadyCompositeOrient{};
    bool mSteadyValid = false;
#endif
  };

  /**
   * Metatable factory for `CThrustManipulator`. Declared beside the type so every
   * translation unit naming `CScrLuaMetatableFactory<CThrustManipulator>` uses this
   * specialization rather than instantiating the primary template.
   */
  template <>
  class CScrLuaMetatableFactory<CThrustManipulator> final : public CScrLuaObjectFactory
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
