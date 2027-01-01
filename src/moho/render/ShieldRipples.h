// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "moho/render/ShieldRippleMath.h"

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
} // namespace scfa::gal

namespace moho
{
  struct GeomCamera3;
  class UserEntity;

  extern int ren_ShieldRipples;

  /**
   * Added in our engine implementation (`ren_ShieldRipples`): a hit on a shield dome sends one ring over the whole
   * dome, wider and brighter the more damage the hit did, drawn as electric arcs (1), lightning (2), bolts from the hit
   * (3) or light (4). Rings add up where they cross and cancel where one runs into another's trough, and a ring carries
   * on into the allied domes that overlap the one hit, as the game shares the hit's damage with them. Client only: the
   * hits are read from the impact entities the sim sends anyway, their damage from the health the dome lost. Direct3D
   * 11, 12 and Vulkan.
   */
  class ShieldRipples
  {
  public:
    [[nodiscard]] static ShieldRipples& Get();

    [[nodiscard]] bool IsActive();

    /**
     * An entity got its mesh (UserEntity::CreateMeshInstance): kept when it is a shield dome or a hit on one.
     */
    void Add(const UserEntity& entity);

    /**
     * An entity's mesh is going away.
     */
    void Remove(const UserEntity& entity);

    /**
     * Draws the waves over the domes, into the bound colour and depth targets, after the shields themselves.
     */
    void Render(const GeomCamera3& camera, float waterLevel);

  private:
    struct Dome
    {
      const UserEntity* entity;
      float health = -1.0f;            // when last looked at, or below 0: not looked at yet
      shieldripple::LostHealth lost{}; // what no hit has taken as its damage yet
      std::int8_t shares = -1;         // the game shares hits with it (1) or not (0); below 0: not looked up yet
    };

    struct Hit
    {
      const UserEntity* dome; // the dome hit, while it stands
      float from[3];          // the hit's direction from the dome's middle
      float center[3];        // of the dome hit
      float radius;
      float damage; // the health its dome lost to it; below 0: not known
      float madeAt; // game ticks
      float lasts;  // seconds
      std::int32_t army;
      bool told; // its first wave on another dome is in the log (ren_ShieldRipplesDebug)
    };

    /**
     * Turns the impact entities that came since the last frame into hits.
     */
    void Settle(float tick);

    /**
     * The game shares another shield's hits with this dome: its unit is of the kinds the game asks for.
     */
    [[nodiscard]] static bool TakesSharedHits(Dome& dome);

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::shared_ptr<scfa::gal::GpuProgram> mProgram;
    std::shared_ptr<scfa::gal::GpuBuffer> mDomeBuffer;
    std::shared_ptr<scfa::gal::GpuBuffer> mWaveBuffer;
    std::vector<Dome> mDomes;
    std::vector<const UserEntity*> mFresh;
    std::vector<Hit> mHits;
    const void* mSession = nullptr;
    std::int32_t mSettledAt = -1; // the game tick the domes' health was last looked at; below 0: not in this game
  };
} // namespace moho
