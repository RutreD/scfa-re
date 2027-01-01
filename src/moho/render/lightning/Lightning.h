// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// `ren_Lightning`: the bolts of a storm (Weather.h), their light on the land, the water and the clouds
// (docs/modding/MAP_ENVIRONMENT.md, "Lightning"). A bolt's path is worked out once, as it strikes, and drawn as at most
// a few hundred small quads for about a second; its light on the ground is part of the weather's own surface pass. A
// frame without a strike costs neither a draw nor a line of shader. The sim never knows of any of it.
//
// Direct3D 12 and Vulkan draw it from a buffer; Direct3D 9 draws the same path through the primitive batcher, and its
// ground gets the light over the whole picture only.

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/lightning/LightningModel.h"

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
} // namespace scfa::gal

namespace moho
{
  struct GeomCamera3;

  extern int ren_Lightning;

  class Lightning
  {
  public:
    /**
     * What the surface pass needs of the strikes: each one's place and strength.
     */
    struct GroundLight
    {
      float place[4] = {0.0f, 0.0f, 0.0f, 0.0f}; // where it hit, then how strong its light is now (0: none)
    };
    static constexpr std::size_t kGroundLights = 2U;

    /**
     * The storm is over or another game began: no strike is left.
     */
    void Reset() noexcept;
    /**
     * Makes the program and the buffer for a renderer with vertex pulling; without them no bolt is drawn.
     */
    void Prepare(scfa::gal::Device& device);

    /**
     * Once a frame, before Watch: `wall` seconds passed and the game's clock reads `gameSeconds`.
     */
    void Advance(float wall, double gameSeconds);
    /**
     * The strikes a view sees begin now, while a storm is on: `storm` is how far it has set in, 0 to 1.
     */
    void Watch(const GeomCamera3& camera, float zoom, float storm, std::uint32_t seed);

    /**
     * The light over the whole picture now, 0 to 1.
     */
    [[nodiscard]] float SkyLight() const noexcept
    {
      return mSkyLight;
    }
    /**
     * The strongest strikes' light on the land; strength 0 where there is none.
     */
    [[nodiscard]] std::array<GroundLight, kGroundLights> LandLight() const noexcept;

    /**
     * The bolts of this view, tested against the bound depth, added to the bound colour.
     */
    void Render(const GeomCamera3& camera, float zoom, int width, int height, CD3DPrimBatcher* batcher);

  private:
    struct Bolt
    {
      std::uint32_t seed = 0U; // of the strike whose path this is; 0 none
      float groundY = 0.0f;
      std::vector<lightning::Point> points;
      bool uploaded = false;
    };

    /**
     * The path of every strike alight, worked out when it began.
     */
    void BuildPaths();
    void RenderQuads(const GeomCamera3& camera, float show, int height, CD3DPrimBatcher& batcher);

    lightning::Storm mStorm;
    std::array<Bolt, lightning::kMaxStrikes> mBolts;
    std::vector<CD3DPrimBatcher::Vertex> mQuads; // kept for its memory
    float mSkyLight = 0.0f;
    lightning::View mView;
    std::shared_ptr<scfa::gal::GpuProgram> mProgram;
    std::shared_ptr<scfa::gal::GpuBuffer> mPoints;
    scfa::gal::Device* mDevice = nullptr;
  };
} // namespace moho
