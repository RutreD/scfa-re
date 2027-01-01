// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/utils/SharedPtrUtils.h"
#include "legacy/containers/String.h"

namespace scfa
{
  class BinaryReader;
  class BinaryWriter;
} // namespace scfa

namespace moho
{
  class CD3DDynamicTextureSheet;
  class ID3DTextureSheet;

  /**
   * The `water2` effect's parameter block, held on `CWaterShaderProperties` and
   * bound lane-for-lane by `HighFidelityWater`/`LowFidelityWater`.
   *
   * Every name here is pinned by three independent sources that agree:
   *
   * - the effect-variable strings the renderers look each lane up by
   *   (`"waterColor"`, `"normalRepeatRate"`, `"SunDirection"`, ... -- see
   *   `WaterShaderVars.cpp`), and the float count each `SetShaderVarMem` call
   *   passes, which is what makes the array members arrays;
   * - the defaults the constructor seeds, which are the stock map water
   *   settings verbatim -- `SunDirection` normalises to (0.0999, -0.9626,
   *   0.2519) and `SunColor` to (0.8127, 0.4741, 0.3387);
   * - the archive order of `Save`/`Load`, which is the `.scmap`
   *   water-settings block field for field.
   *
   * `mSunStrength` is the one lane no render path binds: it round-trips
   * through the archive and is otherwise unread, which is why the earlier
   * placeholder layout had nothing to hang a name on.
   */
  struct WaterShaderNumericState
  {
    float mWaterColor[3]{};        // "waterColor",           3 floats
    float mWaterLerp[2]{};         // "waterLerp",            2 floats
    float mRefractionScale{};      // "refractionScale"
    float mFresnelBias{};          // "fresnelBias"
    float mFresnelPower{};         // "fresnelPower"
    float mUnitReflectionAmount{}; // "unitreflectionAmount"
    float mSkyReflectionAmount{};  // "skyreflectionAmount"
    float mNormalRepeatRate[4]{};  // "normalRepeatRate",     4 floats
    float mNormal1Movement[2]{};   // "normal1Movement",      2 floats
    float mNormal2Movement[2]{};   // "normal2Movement",      2 floats
    float mNormal3Movement[2]{};   // "normal3Movement",      2 floats
    float mNormal4Movement[2]{};   // "normal4Movement",      2 floats
    float mSunShininess{};         // "SunShininess"
    float mSunStrength{};          // archive-only, bound by nothing
    float mSunDirection[3]{};      // "SunDirection",         3 floats
    float mSunColor[3]{};          // "SunColor",             3 floats
    float mSunReflectionAmount{};  // "sunReflectionAmount"
    float mSunGlow{};              // "SunGlow"
  };

  /**
   * Water shader parameters and texture handles for the high-fidelity water
   * rendering path in Moho/ForgedAlliance.
   */
  class CWaterShaderProperties
  {
  public:
    /**
     * Seeds default water-shader numeric lanes, initializes wave/cubemap/ramp texture path strings, clears cached
     * texture handles, and normalizes the two direction vectors used by wave projection.
     */
    CWaterShaderProperties();

    /**
     * Constructs one water-shader payload from another instance, initializing
     * local string/shared-pointer lanes and then copying scalar + string state.
     */
    CWaterShaderProperties(const CWaterShaderProperties& rhs);

    /**
     * Resets the vtable pointer, releases all texture handles via releaseTextures(),
     * frees texture shared-ptr lanes, and destroys all string members.
     */
    virtual ~CWaterShaderProperties();

    /**
     * Persists one deterministic water-shader payload in the legacy terrain
     * archive order (float lanes + shader-name strings + ramp/cubemap paths).
     */
    void Save(scfa::BinaryWriter& writer) const;

    /**
     * Restores one water-shader payload from the legacy terrain archive lane,
     * including the interleaved `(float,float,string)` wave entries.
     */
    void Load(unsigned int version, scfa::BinaryReader& reader);

    /**
     * Clears all mTextures entries (sheet ptr + reference count) using the
     * atomic boost shared_ptr release pattern.
     */
    void releaseTextures();

    /**
     * Lazily resolves one water-ramp texture resource from the stored ramp-path string, caches it in mTextures[5], and
     * returns one retained shared texture-sheet handle.
     */
    [[nodiscard]] std::shared_ptr<ID3DTextureSheet> GetWaterRamp() const;

    /**
     * Lazily resolves one water-cubemap texture from mWaterCubemap, caches it in mTextures[4], and returns one retained
     * shared texture-sheet handle.
     */
    [[nodiscard]] std::shared_ptr<ID3DTextureSheet> GetCubeMap() const;

    /**
     * Lazily resolves one indexed normal-map texture from mShaderNames[index], caches it in mTextures[index], and
     * returns one retained shared texture sheet handle.
     */
    [[nodiscard]] std::shared_ptr<ID3DTextureSheet> GetNormalMap(int index) const;

    WaterShaderNumericState mNumericState{};

    /**
     * Shader parameter strings - array of 4.
     */
    fa::string mShaderNames[4]{};

    fa::string mWaterCubemap{};
    fa::string mWaterRamp{};

    /**
     * Six texture-sheet handles.
     * Confirmed by: releaseTextures() iterating mTextures[0..5].
     */
    mutable std::shared_ptr<ID3DTextureSheet> mTextures[6]{};

  private:
    /**
     * Releases resident texture handles, copies scalar shader lanes, and
     * assigns all shader/cubemap/ramp strings from rhs.
     */
    void copy(const CWaterShaderProperties& rhs);
  };
} // namespace moho
