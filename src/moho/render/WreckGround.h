// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
} // namespace scfa::gal

namespace moho
{
  class STIMap;
  class UserEntity;
  struct GeomCamera3;

  /**
   * Added in our engine implementation (`ren_WreckGround`, with `ren_WreckGlow`): the scorched ground under a wreck,
   * the melted flecks in it while the wreck is hot, and torn pieces of metal round it. Drawn from the wreck's place and
   * size alone, so nothing of it is in the sim. The wrecks a map places have none. Direct3D 12 and Vulkan.
   */
  class WreckGround
  {
  public:
    [[nodiscard]] static WreckGround& Get();

    [[nodiscard]] bool IsActive();

    /**
     * Whether an entity's mesh is a wreck's, by its shader.
     */
    [[nodiscard]] static bool IsWreck(const UserEntity& entity);

    /**
     * A wreck's mesh came (UserEntity::CreateMeshInstance) or goes; what is no wreck is left out.
     */
    void Add(const UserEntity& entity, std::int32_t madeAt);
    void Remove(const UserEntity& entity);

    /**
     * Draws into the bound colour and depth targets, on the lit ground and before the grass (which takes the ground's
     * colour). `sunOnGround` is SkySim's, or null.
     */
    void Render(
      const GeomCamera3& camera,
      const STIMap& map,
      scfa::gal::GpuBuffer* sunOnGround,
      int x,
      int y,
      int width,
      int height
    );

  private:
    struct Record
    {
      const UserEntity* entity = nullptr; // null once the wreck is gone and its scorch fades
      std::int32_t madeAt = 0;
      bool placed = false;
      float at[3]{};
      float radius = 0.0f;
      float seed = 0.0f;
      std::array<float, 4> scatter{}; // half width, half depth, heading, geometric mean half span
      double goneAt = 0.0;            // seconds
    };

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::shared_ptr<scfa::gal::GpuProgram> mScorch;
    std::shared_ptr<scfa::gal::GpuProgram> mEmber;
    std::shared_ptr<scfa::gal::GpuProgram> mPiece;
    std::shared_ptr<scfa::gal::GpuBuffer> mWrecks;
    std::vector<Record> mRecords;
    const void* mSession = nullptr;
  };
} // namespace moho
