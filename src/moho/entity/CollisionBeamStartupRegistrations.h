// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "scfa/core/reflection/Reflection.h"
#include "moho/entity/ECollisionBeamEvent.h"

namespace moho
{
  /**
   * Address-backed collision-beam debug toggle convar payload.
   */
  extern bool dbg_CollisionBeam;

  /**
   * Address-backed collision-beam startup trigonometric cache values.
   */
  extern float gCollisionBeamConeCosine;
  extern float gCollisionBeamConeAxisScaleX;
  extern float gCollisionBeamConeSine;
  extern float gCollisionBeamConeAxisScaleY;

  class ECollisionBeamEventTypeInfo final : public scfa::REnumType
  {
  public:
    ECollisionBeamEventTypeInfo();

    ~ECollisionBeamEventTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;

    /**
     * Registers enumerator literals for the reflected enum when available.
     */
    static void AddEnums(scfa::REnumType* typeInfo);
  };

  /**
   * Precomputes sin/cos constants for the collision-beam startup cone angle.
   */
  void initialize_CollisionBeamTrigConstants();

  /**
   * Constructs/preregisters `ECollisionBeamEventTypeInfo`.
   */
  void register_ECollisionBeamEventTypeInfo();

  /**
   * Constructs/preregisters startup type-info for
   * `ManyToOneBroadcaster<ECollisionBeamEvent>`.
   */
  void register_ManyToOneBroadcaster_ECollisionBeamEvent_TypeInfo();

  /**
   * Constructs/preregisters startup type-info for
   * `ManyToOneListener<ECollisionBeamEvent>`.
   */
  void register_ManyToOneListener_ECollisionBeamEvent_TypeInfo();
} // namespace moho
