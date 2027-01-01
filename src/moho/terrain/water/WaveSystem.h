// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/FastVector.h"
#include "legacy/containers/Vector.h"
#include "moho/math/MathReflection.h"
#include "moho/mesh/Mesh.h"

namespace scfa
{
  class BinaryReader;
  class BinaryWriter;
} // namespace scfa

namespace LuaPlus
{
  class LuaObject;
}

namespace moho
{
  class CParticleTexture;

  /**
   * One water-wave particle-strip preset: a texture/ramp pair plus the
   * position, timing, scale, velocity-delta and frame-strip parameters that
   * drive one entry of a `WavePattern`'s `parameters` array. Polymorphic
   * (a single virtual-destructor vtable slot) so `fa::vector<WaveParameters>`
   * tears its elements down through the class's own vtable rather than a
   * statically-bound call -- see `WavePattern::~WavePattern` below.
   */
  class WaveParameters
  {
  public:
    /**
     * Default-initializes every scalar lane (position/period/speed/lifetime/ scale/velocityDelta zeroed,
     * frameCount/frameRate/stripCount defaulted to 1.0, frameRateVariance to 0.0) via the member initializers below.
     */
    explicit WaveParameters(LuaPlus::LuaObject& source);

    /**
     * Builds one preset directly from typed engine values (no Lua table involved).
     */
    WaveParameters(
      const fa::string& texturePath,
      const fa::string& rampPath,
      const moho::math::Vector3f& position,
      float period,
      float periodVariance,
      float speed,
      float speedVariance,
      float lifetime,
      float lifetimeVariance,
      const moho::math::Vector2f& scale,
      float scaleVariance,
      const moho::math::Vector3f& velocityDelta,
      float frameCount,
      float frameRate,
      float frameRateVariance,
      float stripCount
    );

    WaveParameters(const WaveParameters&) = default;
    WaveParameters& operator=(const WaveParameters&) = default;

    /**
     * Releases `mRampPath`'s and `mTexturePath`'s heap buffers (in that reverse-declaration order) when either grew
     * past the inline SSO capacity.
     */
    virtual ~WaveParameters();

  private:
    /**
     * Reads `texture`/`ramp` (strings), `position`/`velocityDelta` (1-based 3-element Lua arrays).
     */
    void PopulateFromLua(LuaPlus::LuaObject& source);

    fa::string mTexturePath;                          // "texture"
    fa::string mRampPath;                             // "ramp"
    moho::math::Vector3f mPosition{0.0f, 0.0f, 0.0f}; // "position", 1-based array
    float mPeriod = 0.0f;
    float mPeriodVariance = 0.0f;
    float mSpeed = 0.0f;
    float mSpeedVariance = 0.0f;
    float mLifetime = 0.0f;
    float mLifetimeVariance = 0.0f;
    moho::math::Vector2f mScale{0.0f, 0.0f}; // "scale[1]"/"scale[2]"
    float mScaleVariance = 0.0f;
    moho::math::Vector3f mVelocityDelta{0.0f, 0.0f, 0.0f}; // "velocityDelta", 1-based array
    float mFrameCount = 1.0f;                              // default 1.0 when nil
    float mFrameRate = 1.0f;                               // default 1.0 when nil
    float mFrameRateVariance = 0.0f;                       // default 0.0 when nil
    float mStripCount = 1.0f;                              // default 1.0 when nil
  };

  /**
   * A named, shareable collection of `WaveParameters` presets loaded from one
   * Lua table: `name`/`preview` identify the pattern, `parameters` is the
   * array of per-wave preset tables that populate `mWaves`. Polymorphic
   * (single virtual-destructor vtable slot) so `fa::vector<WaveParameters>`
   * -- `mWaves` -- destroys its polymorphic elements through their own
   * vtable slot 0 rather than a statically-bound call; see
   * `legacy/containers/Vector.h`'s `destroy_range`.
   *
   * What has *not* been found, despite an exhaustive search (full
   * `call_edges`/`data_refs` scan of the 67k-function/140k-edge namespace
   * index), is a caller of the Lua-table constructor itself -- the whole
   * construction-side API (both `WavePattern` constructors, `WaveParameters`'s
   * both constructors, and the `fa::vector<WaveParameters>::push_back` growth
   * path below) is evidenced, real, internally self-consistent engine code with
   * no currently-discoverable external invocation. The most likely explanation
   * is whole-TU linkage: this file's `WaveGenerator`/`WaveSystem` code is
   * definitely live, one live reference anywhere in the translation unit keeps
   * the whole object file, including this currently-unreached
   * Lua-pattern-library feature.
   */
  class WavePattern
  {
  public:
    WavePattern() = default;

    explicit WavePattern(LuaPlus::LuaObject& source);

    WavePattern(const WavePattern&) = delete;
    WavePattern& operator=(const WavePattern&) = delete;

    /**
     * Tidies `mPreview` then `mName` (reverse declaration order); `mWaves` tears down automatically via
     * `fa::vector<WaveParameters>::~vector()` since it is the last-declared member.
     */
    virtual ~WavePattern();

  private:
    /**
     * Reads `name`/`preview` (strings) then iterates the `parameters` array table, constructing one `WaveParameters`
     * per entry from the Lua sub-table and appending it to `mWaves`.
     */
    void LoadParametersFromLua(LuaPlus::LuaObject& source);

    fa::string mName;                  // "name"
    fa::string mPreview;               // "preview"
    fa::vector<WaveParameters> mWaves; // "parameters"
  };

  class WaveGenerator
  {
  public:
    /**
     * Initializes one wave generator, loads serialized lanes from reader, and
     * rebuilds texture/schedule/bounds runtime state.
     */
    WaveGenerator(SpatialDB<WaveGenerator>* spatialStorage, std::int32_t formatVersion, scfa::BinaryReader& reader);

    /**
     * Initializes one wave generator directly from runtime parameter lanes,
     * then rebuilds texture handles, schedule timing, and spatial bounds.
     */
    WaveGenerator(
      SpatialDB<WaveGenerator>* spatialStorage,
      const fa::string& primaryTexturePath,
      const fa::string& rampTexturePath,
      const moho::math::Vector3f& position,
      float angle,
      const moho::math::Vector3f& direction,
      const moho::math::Vector2f& lifetimeRange,
      const moho::math::Vector2f& updateIntervalRange,
      const moho::math::Vector2f& sizeRange,
      float rampValueScale,
      const moho::math::Vector2f& framerateRange,
      float textureSelectionRange
    );

    /**
     * Releases texture references, resets texture paths, and clears spatial-db
     * registration state for this generator.
     */
    virtual ~WaveGenerator();

    void Save(scfa::BinaryWriter& writer) const;

    void Save(
      scfa::BinaryWriter* writer
    ) const
    {
      if (writer != nullptr) {
        Save(*writer);
      }
    }

    /**
     * Emits one world particle when the generator's randomized update interval has elapsed: seeds a `SWorldParticle`
     * from the generator's texture/scalar lanes, picks a random texture selection under the global random mutex.
     */
    void Update(double time);

  private:
    void LoadSerializedState(scfa::BinaryReader& reader, std::int32_t formatVersion);

    /**
     * Rebuilds texture handles from stored path lanes, and refreshes spatial
     * bounds.
     */
    void RefreshTextureHandlesAndSchedule();

    /**
     * Recomputes spatial AABB/basis payload from wave-generator scalar lanes
     * and updates the attached spatial-db entry bounds.
     */
    void RebuildSpatialBounds();

  private:
    SpatialDBEntry<WaveGenerator> mSpatialEntry;
    moho::math::AxisAlignedBox3f mBounds;
    moho::math::Vector3f mBoundsCenter;
    VAxes3 mBoundsAxes;
    moho::math::Vector3f mBoundsHalfExtents;
    double mCurrentTime;
    double mUpdateInterval;
    fa::string mPrimaryTexturePath;
    CParticleTexture* mPrimaryTexture;
    fa::string mRampTexturePath;
    CParticleTexture* mRampTexture;
    moho::math::Vector3f mPosition;
    float mAngle;
    moho::math::Vector3f mDirection;
    float mMinLifetime;
    float mMaxLifetime;
    float mMinUpdateInterval;
    float mMaxUpdateInterval;
    float mBeginSize;
    float mEndSize;
    float mRampValueScale;
    float mMinFramerate;
    float mMaxFramerate;
    float mTextureSelectionRange;
  };

  class WaveSystem
  {
  public:
    /**
     * Initializes wave runtime lanes, spatial registration entry, and the
     * inline generator-cache storage window.
     */
    WaveSystem();

    /**
     * Releases owned wave generators and restores generator cache storage to
     * inline state before member teardown.
     */
    virtual ~WaveSystem();

    /**
     * Deletes all owned wave-generator objects and resets both generator
     * storage lanes to empty runtime state.
     */
    void ClearWaveGeneratorState();

    /**
     * Clears existing generators, resizes embedded spatial storage for current
     * map dimensions, then loads and appends serialized wave generators.
     */
    void Load(std::int32_t formatVersion, std::int32_t mapHeight, std::int32_t mapWidth, scfa::BinaryReader& reader);

    /**
     * Writes generator count and each wave-generator payload in save order.
     */
    void Save(scfa::BinaryWriter& writer) const;

    /**
     * Advances the wave simulation for one frame. No-ops when no generators are registered or the frame-delta guard
     * (`elapsedSeconds <= 200`) fails.
     */
    void Update(const GeomCamera3& camera, float elapsedSeconds, std::int32_t tick);

  public:
    /**
     * Is the hole MSVC leaves after the vfptr of an 8-aligned class.
     * The wave system's own spatial database. It used to
     * be an 8-byte handle plus an opaque mRuntimeBlock10[0x8C] tail -- the
     * same split the mesh renderer carried, because one flat type had to
     * serve as both the database and the per-object entry.
     */
    SpatialDB<WaveGenerator> mSpatialMeshInstance;
    scfa::core::FastVector<WaveGenerator*> mWaveGenerators;
    scfa::fastvector_n<WaveGenerator*, 100> mGeneratorCache;
  };
} // namespace moho
