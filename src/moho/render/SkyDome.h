// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/resource/CResourceWatcher.h"
#include "moho/math/Vector3.h"

namespace scfa
{
  class BinaryReader;
  class BinaryWriter;
} // namespace scfa

namespace scfa::gal
{
  class Effect;
  class EffectTechnique;
  class EffectTechnique;
  class Texture;
  class IndexBuffer;
  class VertexBuffer;
} // namespace scfa::gal

namespace moho
{
  class CD3DEffect;
  class CD3DVertexFormat;
  class RD3DTextureResource;
  struct GeomCamera3;
  class WRenViewport;

  /**
   * The packed vertex block one cumulus decal uploads: four vertices the
   * decal draw memcpy's straight into its dynamic buffer.
   */
  struct SkyDomeDecalVertices
  {
    std::uint8_t mBytes[0x28];
  };

  /**
   * The pending decal uploads, an `fa::list`; the size guard the append
   * checks is 107374182 -- `0xFFFFFFFF / 0x28`, this list's own `max_size`.
   */
  using SkyDomeDecalUploadList = fa::list<SkyDomeDecalVertices>;

  static_assert(sizeof(SkyDomeDecalVertices) == 0x28, "SkyDomeDecalVertices size must be 0x28");

  /**
   * Manages the sky dome rendering state — atmosphere gradient, cumulus/cirrus
   * cloud layers, horizon lookup textures, and associated D3D vertex/index
   * buffers for the dome and decal geometry.
   */
  class SkyDome : public CResourceWatcher
  {
  public:
    /**
     * One per-cumulus-cloud instance record uploaded to the instanced cumulus
     * vertex stream (`mDecalVertBuf3`) by `RenderCumulus`.
     */
    struct CumulusVertex
    {
      std::uint8_t mPayload[0x3C];
    };

    static_assert(sizeof(CumulusVertex) == 0x3C, "SkyDome::CumulusVertex size must be 0x3C");

    /**
     * Initializes all sky dome rendering state to defaults — colors, texture
     * paths, inline vector storage, and null shared_ptr resource handles.
     */
    SkyDome();

    /**
     * The destructor is slot 1. Releases all D3D resource handles and resets rendering state, so the next render
     * reloads the textures.
     */
    void OnResourceChanged(scfa::StrArg resourcePath) override;

    /**
     * Vtable slot 1; the shipped slot holds the scalar-deleting thunk, which
     * calls this body.
     */
    virtual ~SkyDome();

    /**
     * Loads sky dome configuration from binary archive.
     */
    void Load(unsigned int version, scfa::BinaryReader& reader);

    /**
     * Saves sky dome configuration to binary archive.
     */
    void Save(scfa::BinaryWriter& writer);

    /**
     * Recreates all D3D resources from current configuration state.
     */
    void Reset();

    /**
     * Restores cirrus scalar/vector context lanes, releases the previous
     * cirrus texture handle, and stores the new texture path.
     */
    void SetCirrusContext(float speed, const moho::math::Vector3f& direction, const fa::string& texturePath);

    /**
     * Reconfigures the dome shape (origin/elevation/radius) and default tessellation, restores the horizon colour/size
     * and sky colour, restores the fixed cirrus colour/texture context.
     */
    void SetupHorizonAndCirrus(const moho::math::Vector3f& domeOrigin, float waterElevation, float domeRadius);

    /**
     * Initializes the dome vertex format and associated vertex/index buffers.
     */
    void CreateRenderAbility();

    /**
     * Looks up the sky dome shader effect from the active D3D device.
     */
    std::shared_ptr<scfa::gal::Effect> GetEffect();

    /**
     * Loads all dome textures from D3D device resources.
     */
    void CreateTextures();

    /**
     * Creates the vertex format descriptor for dome geometry.
     */
    void CreateDomeFormat();

    /**
     * Creates the two vertex-format descriptors used by sky decal geometry.
     */
    void CreateDecalFormat();

    /**
     * Builds dome vertex buffer with the specified spherical parameters.
     */
    void CreateDomeVertexBuffer(
      float verticalOffset,
      float domeRadius,
      float startAngleRadians,
      int widthSegments,
      int heightSegments
    );

    /**
     * Builds dome index buffer from segment counts.
     */
    void CreateDomeIndexBuffer(int widthSegments, int heightSegments);

    /**
     * Creates and initializes all sky decal vertex-buffer lanes.
     */
    void CreateDecalVertexBuffers();

    /**
     * Creates and initializes the sky decal index buffer.
     */
    void CreateDecalIndexBuffer();

    /**
     * Uploads queued sky-decal vertex records to the dynamic decal vertex
     * buffer and clears the pending rebuild latch.
     */
    void UpdateDecalBuffer();

  private:
    /**
     * The per-head sky render dispatcher compiles with a `this` that is
     * actually a WRenViewport, not a SkyDome (its body reads WRenViewport
     * fields mHead, mScreenPos, mScreenSize, mCam — all far beyond SkyDome's
     * 0x224 layout). It is modeled as moho::WRenViewport::RenderSkyDome, which
     * drives the private atmosphere/decal/cirrus/cumulus passes below. The
     * original private access of those passes is preserved by granting
     * WRenViewport friendship rather than widening them to public.
     */
    friend class WRenViewport;

    /**
     * Selects the "Atmosphere" technique and feeds the dome shader the camera view position/projection, horizon
     * begin/end/colors, sky color, and the horizon lookup texture, then renders the dome geometry.
     */
    void RenderAtmosphere(const GeomCamera3& cam);

    /**
     * Clears the retained dome vertex-buffer handle, writes the incoming dome origin/shape lanes, and restores default
     * tessellation lanes (`16x6`) plus the default start-angle lane (`1.2566371f`).
     */
    void ResetDomeShape(const moho::math::Vector3f& domeOrigin, float domeHeight, float domeRadius) noexcept;

    /**
     * Clears the retained horizon-lookup texture handle, writes the incoming horizon size lane, and stores the horizon
     * and sky colour vectors.
     */
    void ResetHorizonContext(
      const moho::math::Vector3f& skyColor,
      float horizonSize,
      const moho::math::Vector3f& horizonColor,
      const fa::string& horizonLookupPath
    ) noexcept;

    /**
     * Selects the "Cirrus" technique, feeds the tick/interpolant lanes plus the camera/cirrus parameters and cloud
     * texture, then renders the dome geometry.
     */
    void RenderCirrus(int tick, float interpolant, const GeomCamera3& cam);

    /**
     * Uploads the per-cloud cumulus instance records, selects the "Cumulus" technique, binds the instanced quad/index
     * streams plus cumulus textures, then issues one indexed draw per technique pass.
     */
    void
    RenderCumulus(int head, float deltaFrame, const GeomCamera3& cam, const fa::vector<CumulusVertex>& cumulusVertices);

    /**
     * When decal records and both decal textures exist, flushes the decal upload buffer, selects the "Decal" technique,
     * binds the decal streams and albedo/glow textures, then issues one indexed draw per technique pass.
     */
    void RenderDecals(const GeomCamera3& cam);

    /**
     * Binds the dome vertex format/vertex buffer/index buffer, then iterates the technique passes issuing one indexed
     * dome draw per pass.
     */
    void RenderDomeUsing(std::shared_ptr<scfa::gal::EffectTechnique> technique);

  public:
    // --- Layout from constructor ASM evidence ---
    // Is the `CResourceWatcher` base.
    moho::math::Vector3f mDomeOrigin{0.0f, 0.0f, 0.0f};
    moho::math::Vector3f mDomeShapeParams{0.0f, 512.0f, 1.2566371f}; // height/radius/start-angle
    std::int32_t mWidth = 16;
    std::int32_t mHeight = 6;
    float mHorizonSize = 44.0f;
    moho::math::Vector3f mHorizonColor{0.5608f, 0.6706f, 0.8857f};
    moho::math::Vector3f mSkyColor{0.1804f, 0.4039f, 0.7245f};
    fa::string mHorizonLookupPath;
    float mHorizonBlend = 0.1f;
    fa::string mAtmosphereTexPath;
    fa::string mAtmosphereTexPath2;
    SkyDomeDecalUploadList mDecalUploads;
    fa::string mDecalTexPath1;
    fa::string mDecalTexPath2;
    fa::string mDecalTexPath3;
    float mCirrusMultiplier = 1.8f;
    float mCirrusColor_R = 1.0f;
    float mCirrusColor_G = 1.0f;
    float mCirrusColor_B = 1.0f;
    fa::string mCirrusTexPath;
    std::uint8_t mCirrusData[0x50]; // copied from static
    std::int32_t mDomeVertexCount = 0;
    std::int32_t mDomeIndexCount = 0;
    std::shared_ptr<CD3DVertexFormat> mDomeFormat;
    std::shared_ptr<scfa::gal::VertexBuffer> mDomeVertBuf;
    std::shared_ptr<scfa::gal::IndexBuffer> mDomeIndexBuf;
    /**
     * They are GAL texture handles, not the owning resource wrappers.
     */
    std::shared_ptr<scfa::gal::Texture> mHorizonLookupTex;
    std::shared_ptr<scfa::gal::VertexBuffer> mDecalVertBuf1;
    std::shared_ptr<scfa::gal::IndexBuffer> mDecalIndexBuf;
    bool mNeedsRebuild = true;
    std::shared_ptr<scfa::gal::Texture> mAtmosphereTex;  // decal albedo lane
    std::shared_ptr<scfa::gal::Texture> mAtmosphereTex2; // decal glow lane
    std::shared_ptr<CD3DVertexFormat> mDecalFormat1;
    std::shared_ptr<scfa::gal::VertexBuffer> mDecalVertBuf2;
    std::shared_ptr<scfa::gal::Texture> mDecalTex1; // cumulus light ramp
    std::shared_ptr<scfa::gal::Texture> mDecalTex2; // cumulus dispersion ramp
    std::shared_ptr<scfa::gal::Texture> mDecalTex3; // cumulus texture
    std::shared_ptr<CD3DVertexFormat> mDecalFormat2;
    std::shared_ptr<scfa::gal::VertexBuffer> mDecalVertBuf3;
    std::shared_ptr<scfa::gal::Texture> mCirrusTex;
    std::shared_ptr<scfa::gal::Texture> mCloudsTexture;
  };

} // namespace moho
