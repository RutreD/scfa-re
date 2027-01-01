// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "scfa/core/reflection/Reflection.h"
#include "moho/misc/ManyToOneBroadcaster.h"

namespace moho
{
  /**
   * enum lane used by projectile impact broadcaster/listener chains.
   *
   * Values follow `Projectile::Impact`: the projectile selects one of three
   * impact-event codes and notifies its single chained listener via its
   * `ManyToOneBroadcaster<EProjectileImpactEvent>`.
   *   - `didHit`                                         -> 0 (hit target)
   *   - projectile/underwater-projectile or a colliding
   *     entity whose id class == 0x40000000 (self/proj)  -> 2
   *   - otherwise                                        -> 1 (other/miss)
   */
  enum EProjectileImpactEvent : int
  {
    ProjectileImpactEvent_HitTarget = 0,
    /**
     * Retained 0-value alias for reflection/serializer startup lanes that
     * referenced the pre-reconstruction "none" enumerator.
     */
    ProjectileImpactEvent_None = ProjectileImpactEvent_HitTarget,
    ProjectileImpactEvent_Other = 1,
    ProjectileImpactEvent_SelfOrProjectile = 2
  };

  /**
   * Single-listener sink for projectile impact events, and the broadcaster node
   * that binds to it. Both come from the one template pair in
   * `moho/misc/ManyToOneBroadcaster.h`.
   *
   * The listener half used to be an explicit specialization spelled out here,
   * and a second, WeakObject-less copy of it in ProjectileStartupRegistrations.h
   * - an ODR violation that broke the build outright (C2766). The broadcaster
   * half was a third hand-written copy in that same header. All three were
   * layout-identical to what the template emits.
   */
  using ManyToOneListener_EProjectileImpactEvent = ManyToOneListener<EProjectileImpactEvent>;
  using ManyToOneBroadcaster_EProjectileImpactEvent = ManyToOneBroadcaster<EProjectileImpactEvent>;
} // namespace moho
