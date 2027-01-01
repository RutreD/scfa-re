// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include "moho/math/VMatrix4.h"
#include "moho/math/Vector3.h"
#include "moho/render/UnitWetMath.h"

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
  class RenderTarget;
} // namespace scfa::gal

namespace moho
{
  class CWldSession;
  class MeshInstance;
  class MeshRenderer;
  class STIMap;
  struct GeomCamera3;

  extern int ren_UnitWet;

  /**
   * Added in our engine implementation (`ren_UnitWet`): units that come out of the water are wet and glossy up to where
   * it reached, water runs down their sides and falls from them, and the ground it falls on is damp for a while. It is
   * worked out from what the view draws and the game's time alone: nothing of it is in the sim, and a unit that isn't
   * drawn shows nothing. Direct3D 12 and Vulkan.
   */
  class UnitWet
  {
  public:
    [[nodiscard]] static UnitWet& Get();

    /**
     * `ren_UnitWet` is on and the renderer can draw it.
     */
    [[nodiscard]] bool IsActive();

    /**
     * A mesh goes: what is known of its water goes with it.
     */
    void Remove(const MeshInstance& unit);

    /**
     * Follows the units of this view in and out of the water, then draws the damp ground and the wet hulls into the
     * bound colour target, `frame`, and depth target. Call it after the opaque meshes, before what lights the frame.
     */
    void RenderHulls(
      const GeomCamera3& camera,
      const MeshRenderer& meshes,
      scfa::gal::RenderTarget* frame,
      int x,
      int y,
      int width,
      int height
    );

    /**
     * The water that falls from the units of the last RenderHulls. Call it after the water's surface is drawn.
     */
    void RenderDrops();

  private:
    /**
     * The shader's cbuffer (UnitWetShader.h).
     */
    struct Constants
    {
      VMatrix4 viewProjection;
      VMatrix4 inverseViewProjection;
      std::array<float, 4> viewRect;
      std::array<float, 4> eye;
      std::array<float, 4> field;
      std::array<float, 4> sun;
      std::array<float, 4> sunColor;
      std::array<float, 4> skyTint;
      std::array<float, 4> dayTint;
      std::array<float, 4> drying;
      std::array<float, 4> drops;
      std::array<float, 4> area;
    };

    /**
     * What is known of a unit that was in the water.
     */
    struct Record
    {
      unitwet::Wetness wetness;
      unitwet::DampTrail trail;
      math::Vector3f at{};
      math::Vector3f velocity{}; // world units per second, smoothed
      double seenAt = -1.0;
      float seed = 0.0f;
      std::uint32_t view = 0U; // the view it was last followed in
    };

    /**
     * Where the view looks from, for what is too small or out of it.
     */
    struct Seen
    {
      const GeomCamera3& camera;
      float pixelsPerUnit;

      /**
       * How far away a ball is; below 0 when it is out of the view or hardly `pixels` large in it.
       */
      [[nodiscard]] float Away(const math::Vector3f& middle, float radius, float pixels) const;
    };

    void Follow(const MeshRenderer& meshes, const STIMap& map, const Seen& seen, double now);
    void GatherDamp(const STIMap& map, const Seen& seen, double now);
    void DrawDamp();
    [[nodiscard]] bool DrawHulls(scfa::gal::RenderTarget& frame, std::uint32_t width, std::uint32_t height);

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::shared_ptr<scfa::gal::GpuProgram> mKeep;
    std::shared_ptr<scfa::gal::GpuProgram> mHull;
    std::shared_ptr<scfa::gal::GpuProgram> mDrop;
    std::shared_ptr<scfa::gal::GpuProgram> mDamp;
    std::shared_ptr<scfa::gal::GpuBuffer> mUnits;
    std::shared_ptr<scfa::gal::GpuBuffer> mSpots;
    std::shared_ptr<scfa::gal::GpuBuffer> mKept; // the depth and the colour of the view's pixels (WetKeepCS)
    std::uint32_t mKeptCapacity = 0U;
    std::unordered_map<const MeshInstance*, Record> mRecords;
    const CWldSession* mSession = nullptr;
    double mNow = 0.0;        // the game's time that the records stand at, seconds
    std::uint32_t mMade = 0U; // records made so far
    std::uint32_t mView = 0U;
    Constants mConstants{}; // of the last RenderHulls
    /**
     * Its units with drops, by the draw they are in.
     */
    std::array<std::uint32_t, unitwet::kDropClasses.size()> mDropUnits{};
  };
} // namespace moho
