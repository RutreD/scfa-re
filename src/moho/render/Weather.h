// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// `ren_Weather`: rain, snow and storms drawn by the client on any map (WeatherShader.h): falling drops or flakes in
// a box round the camera, wet ground with puddles, snow on upward-facing ground, lightning (Lightning.h) and dimmer
// light in rain. All of it comes and goes over `ren_WeatherChangeSeconds` of wall-clock time, one part after the other,
// wetness and lying snow over `ren_WeatherRampSeconds`, and it stands while the game is paused (WeatherClock.h). How
// far each part has come is the clock's to say: a pass that went by the kind of weather alone would change in one
// frame. Nothing here changes the sim: its randomness comes from the particle index, the wall clock and, for lightning,
// the map and game time. Direct3D 12 and Vulkan with compute, or depth-tested geometry on Direct3D 9. Off by default.
// `ren_Weather` 4 and 5 take the kind from the map environment (Environment.h): the map's or its scripts' weather, or
// weather that changes by itself.

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "moho/render/WeatherClock.h"
#include "moho/render/environment/Glide.h"
#include "moho/render/environment/LowGround.h"
#include "moho/render/lightning/Lightning.h"

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
  class RenderTarget;
} // namespace scfa::gal

namespace moho
{
  struct GeomCamera3;
  class IWldTerrainRes;
  class Shadow;
  class TerrainCommon;
  class CD3DPrimBatcher;

  extern int ren_Weather;

  /**
   * The terrain effect was built with the ground's snow pass (`TWeatherSnow`, WeatherSnow.h), and with the one that
   * shares its noises (`quads`: `TWeatherSnowLean`); the effect loader sets it.
   */
  void SetSnowGroundBuilt(bool built, bool quads);
  [[nodiscard]] bool SnowGroundBuilt();
  /**
   * The lying snow of this view is drawn in blocks of 2x2 pixels where only it shows (ren_WeatherSnowRate).
   */
  [[nodiscard]] bool SnowInBlocks();

  class Weather
  {
  public:
    [[nodiscard]] static Weather& Get();

    /**
     * `ren_Weather` is on, or something of earlier weather is still fading; and the renderer can draw it.
     */
    [[nodiscard]] bool IsActive();
    /**
     * Whether enough rain falls to lay the dust.
     */
    [[nodiscard]] bool Raining() const;
    /**
     * Before a view's passes: the strikes due in what it shows begin, and their light on it is worked out.
     */
    void FollowStorm(const GeomCamera3& camera, float zoom);
    /**
     * How much snow lies, 0 to 1 (it builds up and melts over ren_WeatherRampSeconds).
     */
    [[nodiscard]] float SnowCover() const noexcept
    {
      return mClock.Snow();
    }

    /**
     * Wet ground is drawn from the frame's own colours this frame: `RenderSurface` wants the frame.
     */
    [[nodiscard]] bool WantsFrame() const noexcept
    {
      return mClock.Wetness() > 0.0f && !mUseQuads;
    }

    /**
     * How wet the rain made ground and units, 0 to 1.
     */
    [[nodiscard]] float Wetness() const noexcept
    {
      return mClock.Wetness();
    }

    /**
     * The light that wet units are drawn in: towards the sun, its colour and the sky's, as display values.
     */
    struct HullLight
    {
      std::array<float, 3> sun{};
      std::array<float, 3> sunColor{};
      std::array<float, 3> sky{};
    };
    [[nodiscard]] static HullLight LightOnHulls();

    /**
     * How much the weather has thickened the air now, 0 to 1: it comes before the first drops and goes after the last.
     */
    [[nodiscard]] float Overcast() const noexcept
    {
      return mClock.Overcast();
    }

    /**
     * How dark the clouds of rain or a storm are now, 0 to 1, and how much of a storm there is.
     */
    [[nodiscard]] float Gloom() const noexcept
    {
      return mClock.Gloom();
    }
    [[nodiscard]] float Storm() const noexcept
    {
      return mClock.Storm();
    }

    /**
     * The factor the sun's shadow puts on the frame's colour of lying snow, per colour. The snow has its own light, so
     * it is not the ground's (GroundLightInShadow).
     */
    [[nodiscard]] static std::array<float, 3> SnowInShadow(const IWldTerrainRes& terrain);

    /**
     * How far lying snow stands over the ground at most, in world units (WeatherSnowDepthAt in WeatherSnow.h).
     */
    [[nodiscard]] float SnowHeight() const noexcept
    {
      return mClock.Snow() * 0.155f;
    }

    /**
     * Where the snow covers the ground whole, but for steep land (WeatherSnowCoverAt).
     */
    struct SnowedGround
    {
      scfa::gal::GpuBuffer* heights = nullptr; ///< the map's heights, two 16-bit samples a word; null: nowhere
      std::int32_t width = 0;
      std::int32_t height = 0;
      float water = 0.0f;  ///< the water's level: a strip above it stays bare
      float amount = 0.0f; ///< how much snow lies, 0..1
    };
    /**
     * As the last frame drew it on `device`.
     */
    [[nodiscard]] SnowedGround GroundUnderSnow(const scfa::gal::Device& device) const;

    /**
     * The snow on the ground (WeatherSnow.h), on the terrain mesh. Call it after the opaque meshes and before the
     * passes that light or shade the frame (ambient occlusion, dynamic lights, cloud shadows), so they fall on the
     * snow.
     */
    void RenderGroundSnow(const GeomCamera3& camera, TerrainCommon& terrainMesh);

    /**
     * Wet ground, puddles, snow cover, the flash and the dimmer light, over the bound colour target from the bound
     * depth. Call it with the view's viewport set, after the opaque meshes and before effects and water. With
     * `shadow`, this frame's sun shadow falls on the snow on units. `frame` is the bound colour target, whose colour
     * wet ground is worked out from before anything is drawn into it; null leaves the ground's colour as it is.
     */
    void RenderSurface(
      const GeomCamera3& camera,
      int x,
      int y,
      int width,
      int height,
      TerrainCommon& terrainMesh,
      const Shadow* shadow,
      scfa::gal::RenderTarget* frame
    );

    /**
     * The rain on the sea and lakes: ripples up close, glitter further out, added over the water. Call it after the
     * water with the same view as `RenderSurface` this frame.
     */
    void RenderWaterRain(const GeomCamera3& camera);

    /**
     * The falling rain or snow, depth-tested against the scene. `zoom` is the camera's distance to its focus.
     */
    void RenderPrecipitation(
      const GeomCamera3& camera,
      float zoom,
      int x,
      int y,
      int width,
      int height,
      CD3DPrimBatcher* batcher
    );

    /**
     * The bolts of the lightning alight, after the rain; they fade out by themselves when the storm is over.
     */
    void RenderLightning(const GeomCamera3& camera, float zoom, int width, int height, CD3DPrimBatcher* batcher);

  private:
    [[nodiscard]] bool IsSupported();
    /**
     * Moves the weather on by this frame's time, once per frame.
     */
    void Advance();
    /**
     * The program of `ren_WeatherSurfaceTiles` that marks the tiles with something to draw, run for this frame's
     * surface; false when the whole view has to be worked out instead.
     */
    [[nodiscard]] bool MarkTiles(const void* constants, std::uint32_t constantBytes, int width, int height);
    /**
     * The map's heights packed two per element, uploaded when the heightfield changes; false when there is none.
     */
    void PrepareHeights();

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    bool mUseQuads = false;
    std::shared_ptr<scfa::gal::GpuProgram> mSurface;
    std::shared_ptr<scfa::gal::GpuProgram> mSurfaceRain; // the same for rain alone, with no snow and no lightning
    std::shared_ptr<scfa::gal::GpuProgram> mWaterRain;
    std::shared_ptr<scfa::gal::GpuProgram> mWaterRainAlone; // without lightning
    std::shared_ptr<scfa::gal::GpuProgram> mComposite;
    std::shared_ptr<scfa::gal::GpuProgram> mSpecular; // the wet surface's reflected light, added
    std::shared_ptr<scfa::gal::GpuProgram> mPrecipitation;
    /**
     * ren_WeatherSurfaceTiles: what stands over the ground and the tiles to draw, the surface there, and its one draw
     */
    std::shared_ptr<scfa::gal::GpuProgram> mMarkTiles;
    std::shared_ptr<scfa::gal::GpuProgram> mSurfaceMarked;
    std::shared_ptr<scfa::gal::GpuProgram> mTiles;
    std::shared_ptr<scfa::gal::GpuProgram> mTilesInDraw; // the last two in one (ren_WeatherSurfaceInDraw)
    std::shared_ptr<scfa::gal::GpuBuffer> mMarks;
    std::uint32_t mMarksCapacity = 0U;
    std::shared_ptr<scfa::gal::GpuBuffer> mSurfaceBuffer;
    std::uint32_t mSurfaceCapacity = 0U;
    alignas(16) std::uint8_t mLastSurface[608]{}; // this frame's surface constants, for RenderWaterRain
    bool mLastSurfaceValid = false;
    bool mGroundSnowDrawn = false; // this frame's ground snow pass drew, so RenderSurface leaves the ground to it
    bool mGroundSnowed = false;    // the last view drew that pass (GroundUnderSnow)
    std::shared_ptr<scfa::gal::GpuBuffer> mHeights;
    std::shared_ptr<scfa::gal::GpuProgram> mFieldInfoProgram;
    std::shared_ptr<scfa::gal::GpuBuffer> mFieldInfo; // slope and hollowness per 2 units (WeatherShader.h FieldInfoCS)
    LowGround mLowGround;                             // tells RenderWaterRain when a view holds no water
    const void* mHeightsField = nullptr;
    std::uint64_t mHeightsRevision = ~0ULL;
    std::int32_t mFieldWidth = 1;
    std::int32_t mFieldHeight = 1;

    WeatherClock mClock;
    environment::Glide mAmount; // how much falls, as the environment asks
    int mHold = -1;       // ren_WeatherHold as last seen
    int mKind = 0;        // the weather as last seen
    bool mPicked = false; // that weather came or went by a pick in the game
    Lightning mLightning;
  };
} // namespace moho
