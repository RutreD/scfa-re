// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (dedicated-server plan WPL.4): the terrain
// resource class, moved unchanged out of moho/sim/CWldMap.h. It holds the sky,
// lighting, strata, water, normal maps and decals the renderer draws; the
// simulation reaches the map data through IWldTerrainRes (CWldMap.h).

#include "moho/sim/CWldMap.h"
#include "moho/render/Cartographic.h"
#include "moho/render/SkyDome.h"
#include "moho/terrain/StratumMaterial.h"
#include "moho/terrain/water/CWaterShaderProperties.h"
#include "moho/terrain/water/WaveSystem.h"

namespace moho
{
  /**
   * The terrain resource: every slot of `IWldTerrainRes` implemented, and the
   * sky, lighting, strata, water, normal maps and decals behind them.
   */
  class CWldTerrainRes final : public IWldTerrainRes
  {
  public:
    /**
     * Sets the lighting, sun, hypsometric and imager defaults and nulls the
     * owned buffers; every member with a constructor builds itself.
     */
    CWldTerrainRes();

    /**
     * Frees the raw owned buffers (decal manager, debug dirty bitmap, water masks, edit words); the members then
     * destroy themselves and `~IWldTerrainRes` deletes the map.
     */
    ~CWldTerrainRes() override;

    /**
     * Returns the terrain runtime boolean lane.
     */
    [[nodiscard]] bool GetBool() const override;

    /**
     * Returns read-only access to terrain cartographic runtime state.
     */
    [[nodiscard]] const Cartographic& GetCartographic() const override;

    /**
     * Returns mutable access to terrain cartographic runtime state.
     */
    [[nodiscard]] Cartographic& GetCartographic() override;

    /**
     * Returns read-only access to terrain skydome runtime state.
     */
    [[nodiscard]] const SkyDome& GetSkyDome() const override;

    /**
     * Returns mutable access to terrain skydome runtime state.
     */
    [[nodiscard]] SkyDome& GetSkyDome() override;

    /**
     * Stores terrain skycube texture path and resolves the corresponding D3D
     * texture resource handle.
     */
    void SetSkycube(const fa::string& texturePath) override;

    [[nodiscard]] const fa::string& GetSkycubeFile() const override;

    /**
     * Returns one retained shared texture handle for terrain skycube.
     */
    [[nodiscard]] std::shared_ptr<ID3DTextureSheet> GetSkycube() const override;

    /**
     * Stores terrain background texture path and resolves the corresponding D3D
     * texture resource handle.
     */
    void SetBackground(const fa::string& texturePath) override;

    /**
     * Returns the path `SetBackground` stored, by reference.
     */
    [[nodiscard]] const fa::string& GetBackgroundFile() const override;

    /**
     * Returns one retained shared texture handle for terrain background.
     */
    [[nodiscard]] std::shared_ptr<ID3DTextureSheet> GetBackground() const override;

    /**
     * Resolves one environment texture path and upserts it into the
     * terrain environment-lookup map keyed by environment id.
     */
    void AddEnvLookup(const fa::string& environmentKey, const fa::string& texturePath) override;

    /**
     * Removes one environment-lookup map entry by key when present.
     */
    void RemoveEnvLookup(const fa::string& environmentKey) override;

    /**
     * Returns one environment texture handle by key, with `<default>` fallback.
     */
    [[nodiscard]] std::shared_ptr<ID3DTextureSheet> GetEnvLookup(const fa::string& environmentKey) const override;

    /**
     * Rebuilds caller-provided list with all environment-key/name pairs in map order.
     */
    void EnumerateEnvLookup(TerrainEnvironmentLookupPairs& outPairs) const override;

    /**
     * Clears all environment-lookup entries and resets map head links to empty.
     */
    void ClearEnvLookup() override;

    /**
     * Sets the active topographic sample-count lane.
     */
    void SetTopographicSamples(std::int32_t sampleCount) override;

    /**
     * Returns the active topographic sample-count lane.
     */
    [[nodiscard]] std::int32_t GetTopographicSamples() const override;

    /**
     * Writes one indexed hypsometric color lane.
     */
    void SetHypsometricColor(std::int32_t colorIndex, std::uint32_t colorValue) override;

    /**
     * Returns one indexed hypsometric color lane.
     */
    [[nodiscard]] std::uint32_t GetHypsometricColor(std::int32_t colorIndex) const override;

    /**
     * Sets the terrain imager elevation offset lane.
     */
    void SetImagerElevationOffset(float elevationOffset) override;

    /**
     * Returns the terrain imager elevation offset lane.
     */
    [[nodiscard]] float GetImagerElevationOffset() const override;

    /**
     * Rebuilds every terrain-resource lane for a brand-new chart of the given size: replaces the owned `STIMap`,
     * reloads terrain types from Lua, refreshes the whole heightfield bound/error hierarchy.
     */
    bool Reset(SChartSize chartSize, LuaPlus::LuaState* state) override;

    /**
     * Returns terrain world-space bounds derived from the map heightfield.
     */
    [[nodiscard]] moho::math::AxisAlignedBox3f GetWorldBounds() const override;

    /**
     * Returns mutable access to the owned terrain stratum material set.
     */
    [[nodiscard]] StratumMaterial& GetStratumMaterial() override;

    /**
     * Returns the owned terrain wave-system object.
     */
    [[nodiscard]] WaveSystem* GetWaveSystem() override;

    /**
     * Forwards one camera/timestep update into terrain wave simulation.
     */
    void UpdateWaveSystem(const GeomCamera3& camera, float elapsedSeconds, std::int32_t tick) override;

    /**
     * Returns one retained shared texture handle for the terrain water map.
     */
    [[nodiscard]] std::shared_ptr<ID3DTextureSheet> GetWaterMap() const override;

    /**
     * Rebuilds one clipped rectangle of the half-resolution RGBA water-map
     * texture from terrain height samples and water mask lanes.
     */
    void UpdateWaterMap(const scfa::Rect2i& rect) override;

    /**
     * Rebuilds the full half-resolution RGBA water-map texture from terrain
     * height samples and water mask lanes.
     */
    void UpdateWaterMap() override;

    /**
     * Returns half-resolution terrain water-map dimensions derived from the
     * backing heightfield (`(width - 1) / 2`, `(height - 1) / 2`).
     */
    [[nodiscard]] moho::math::Vector2f GetWaterMapSize() const override;

    /**
     * Rebuilds one caller-provided rectangle of terrain normal-map data.
     */
    void UpdateNormalMap(const scfa::Rect2i& rect) override;

    /**
     * Routes one map-change rectangle through normal-map updates, then records
     * the affected half-resolution region in debug dirty masks.
     */
    void NotifyMapChange(const scfa::Rect2i& rect) override;

    /**
     * Added in our engine implementation: as `NotifyMapChange` for each rectangle in order, with one lock and upload of
     * each normal-map tile for all the rectangles the terrain takes after it is finalized.
     */
    void NotifyMapChanges(const scfa::Rect2i* rects, std::size_t count) override;

    /**
     * Returns debug dirty-region bitmask storage.
     */
    [[nodiscard]] scfa::BitArray2D* GetDebugDirtyTerrain() override;

    /**
     * Returns the debug dirty-rectangle list lane.
     */
    [[nodiscard]] const TerrainDirtyRectList& GetDebugDirtyRects() const override;

    /**
     * Returns number of active normal-map tile handles.
     */
    [[nodiscard]] std::int32_t GetNormalMapCount() override;

    /**
     * Builds shader-ready UV scale/offset lanes and texture ownership for one
     * normal-map tile index.
     */
    [[nodiscard]] SNormalMapInfo GetNormalMapInfo(std::int32_t index) const override;

    /**
     * Routes one stratum-byte mask update into the matching packed RGBA
     * channel lane of stratum-mask texture 0/1.
     */
    void UpdateStratumMask(
      std::int32_t stratumIndex,
      const std::uint8_t* sourceMask,
      std::int32_t columnStart,
      std::int32_t rowStart,
      std::int32_t columnEnd,
      std::int32_t rowEnd
    ) override;

    /**
     * Updates the whole stratum mask rather than a sub-rectangle: forwards to the six-argument overload with the
     * rectangle spanning (0, 0) to the mask texture's own size.
     */
    void UpdateStratumMask(std::int32_t stratumIndex, const std::uint8_t* sourceMask) override;

    /**
     * Selects one stratum-mask texture/channel lane and exports unpacked mask
     * bytes through `GetTextureChannel`.
     */
    void GetStratumMask(std::int32_t stratumIndex, std::uint8_t* outMask) override;

    /**
     * Returns terrain lighting multiplier.
     */
    [[nodiscard]] float GetLightingMultiplier() const override;

    /**
     * Sets terrain lighting multiplier.
     */
    void SetLightingMultiplier(const float& multiplier) override;

    /**
     * Returns sun direction vector.
     */
    [[nodiscard]] moho::math::Vector3f GetSunDirection() const override;

    /**
     * Sets sun direction vector.
     */
    void SetSunDirection(const moho::math::Vector3f& direction) override;

    /**
     * Returns sun ambience vector.
     */
    [[nodiscard]] moho::math::Vector3f GetSunAmbience() const override;

    /**
     * Sets sun ambience vector.
     */
    void SetSunAmbience(const moho::math::Vector3f& ambience) override;

    /**
     * Returns sun color vector.
     */
    [[nodiscard]] moho::math::Vector3f GetSunColor() const override;

    /**
     * Sets sun color vector.
     */
    void SetSunColor(const moho::math::Vector3f& color) override;

    /**
     * Returns shadow-fill color vector.
     */
    [[nodiscard]] moho::math::Vector3f GetShadowFillColor() const override;

    /**
     * Sets shadow-fill color vector.
     */
    void SetShadowFillColor(const moho::math::Vector3f& color) override;

    /**
     * Returns terrain specular color vector.
     */
    [[nodiscard]] Vector4f GetSpecularColor() const override;

    /**
     * Sets terrain specular color vector.
     */
    void SetSpecularColor(const Vector4f& color) override;

    /**
     * Returns terrain bloom strength lane.
     */
    [[nodiscard]] float GetBloom() const override;

    /**
     * Sets terrain bloom strength lane.
     */
    void SetBloom(float bloom) override;

    /**
     * Returns read-only terrain fog parameter block.
     */
    [[nodiscard]] const SFogInfo& GetFogInfo() const override;

    /**
     * Updates primary terrain fog parameter lanes.
     */
    void SetFogInfo(const SFogInfo& fogInfo) override;

    /**
     * Toggles world-map water rendering/logic enabled flag.
     */
    void WaterEnabled(bool enabled) override;

    /**
     * Sets world-map surface water elevation.
     */
    void SetWaterElevation(float elevation) override;

    /**
     * Sets world-map deep-water threshold elevation.
     */
    void SetWaterElevationDeep(float elevation) override;

    /**
     * Sets world-map abyss-water threshold elevation.
     */
    void SetWaterElevationAbyss(float elevation) override;

    /**
     * Writes one playable-map rectangle through the owned terrain map and emits
     * warning text when bounds are invalid.
     */
    [[nodiscard]] bool SetPlayableMapRect(const scfa::Rect2i& rect) override;

    /**
     * Copies playable map bounds from terrain-res internal storage into `outRect`
     * and returns `&outRect`.
     */
    [[nodiscard]] const scfa::Rect2i* GetPlayableMapRect(scfa::Rect2i& outRect) const override;

    /**
     * Checks whether one world-space position lies inside the playable map
     * rectangle bounds.
     */
    [[nodiscard]] bool IsInPlayableRect(const moho::math::Vector3f& worldPos) override;

    /**
     * Copies one water-shader property block into terrain state.
     */
    void SetWaterShaderProperties(const CWaterShaderProperties& properties) override;

    /**
     * Returns mutable pointer to the owned water-shader property block.
     */
    [[nodiscard]] CWaterShaderProperties* GetWaterShaderProperties() override;

    /**
     * Returns terrain water-foam mask buffer.
     */
    [[nodiscard]] std::uint8_t* GetWaterFoam() override;

    /**
     * Returns terrain water-flatness mask buffer.
     */
    [[nodiscard]] std::uint8_t* GetWaterFlatness() override;

    /**
     * The third of the three water masks, the same shape as its two neighbours.
     */
    [[nodiscard]] std::uint8_t* GetWaterDepthBias() override;

    /**
     * Returns true when terrain-resource edit mode is enabled.
     */
    [[nodiscard]] bool IsInEditMode() const override;

    /**
     * Enables terrain edit mode, prepares packed edit-word lanes, and clones
     * dynamic map/stratum textures into edit-safe instances.
     */
    void EnterEditMode(CBackgroundTaskControl& loadControl) override;

    /**
     * Flushes packed edit-word lanes into water-map texture and restores
     * runtime texture instances after edit mode.
     */
    void ExitEditMode() override;

    /**
     * Applies queued dirty terrain rectangles from one source heightfield into the live map heightfield for
     * camera-visible regions, then clears synced dirty lanes and refreshes terrain error bounds.
     */
    void SyncTerrain(const CHeightField* source) override;

    /**
     * Loads terrain map data from stream payload and initializes runtime
     * terrain state for the active world map.
     */
    [[nodiscard]]
    bool Load(scfa::BinaryReader& reader, LuaPlus::LuaState* state, CBackgroundTaskControl& loadControl) override;

    /**
     * i.e. the slot immediately after `Load` (slot 73). Writes the complete terrain payload of a `.scmap` in save
     * order: format version 60, heightfield extents/scale/samples.
     */
    bool Save(scfa::BinaryWriter& writer) override;

    /**
     * Finalizes terrain runtime resources and returns whether the pass
     * completed without requiring deferred map-change handling.
     */
    [[nodiscard]] bool Finalize() override;

    /**
     * Returns terrain decal-manager lane.
     */
    [[nodiscard]] IDecalManager* GetDecalManager() override;

    /**
     * Loads the terrain strata/texturing state from the map stream. For map versions >= 54 it delegates to LoadLayer
     * for each stratum layer; for legacy versions it reads the historical flat layout.
     */
    void LoadTexturing(scfa::BinaryReader& reader, std::uint32_t version);

    /**
     * Deserializes one terrain stratum layer descriptor (path + size) into the
     * provided layer from the map stream.
     */
    void LoadLayer(CStratumMaterial& outLayer, scfa::BinaryReader& reader);

    /**
     * Reallocates terrain water mask lanes for foam/flatness/depth-bias and
     * initializes each lane with its runtime default fill.
     */
    void CreateWaterMasks(std::int32_t width, std::int32_t height);

    /**
     * Rebuilds one clipped rectangle of water-map texels and uploads the
     * result into the dynamic terrain water-map texture.
     */
    void UpdateWaterMap(CBackgroundTaskControl& loadControl, const scfa::Rect2i& rect);

    /**
     * Copies a packed RGBA texel buffer row-by-row into one dynamic texture
     * sheet lock.
     */
    void UpdateTexture(std::shared_ptr<CD3DDynamicTextureSheet> textureSheet, const std::uint32_t* sourcePixels);

    /**
     * Clears one lockable terrain texture sheet to zero over all rows.
     */
    void ClearTexture(std::shared_ptr<CD3DDynamicTextureSheet> textureSheet);

    /**
     * Updates one channel lane in a dynamic RGBA terrain texture from source
     * byte-mask rows over the caller-provided rectangle.
     */
    void UpdateTextureChannel(
      std::int32_t rowStart,
      std::int32_t columnEnd,
      std::shared_ptr<CD3DDynamicTextureSheet> textureSheet,
      std::int32_t columnStart,
      std::int32_t rowEnd,
      std::uint32_t channelMask,
      std::uint32_t channelShift,
      const std::uint8_t* sourceMask
    );

    /**
     * Reads one packed channel lane from a locked RGBA terrain texture and
     * writes unpacked bytes to caller-provided destination rows.
     */
    void GetTextureChannel(
      std::shared_ptr<CD3DDynamicTextureSheet> textureSheet,
      std::uint32_t channelMask,
      std::uint32_t channelShift,
      std::uint8_t* outChannelData
    );

    /**
     * Saves stratum-layer texture path/size lanes in terrain save order, then
     * delegates decal-manager persistence.
     */
    void SaveTexturing(scfa::BinaryWriter& writer);

    /**
     * Rebuilds terrain strata with default layer descriptors and reapplies map
     * size scaling to each configured layer.
     */
    void SetStratumDefaults();

  private:
    /**
     * Replaces the active water-shader property payload with a freshly
     * default-constructed property block.
     */
    void SetWaterDefaults();

    /**
     * Recomputes normal-map tile layout and allocates one dynamic normal-map
     * texture per tile before rebuilding full terrain coverage.
     */
    void InitNormalMap(CBackgroundTaskControl& loadControl);

    /**
     * Rebuilds one clipped normal-map rectangle across all normal-map tiles and
     * encodes per-texel normal lanes into DXT payload blocks.
     */
    void UpdateNormalMap(CBackgroundTaskControl& loadControl, const scfa::Rect2i& rect);

    /**
     * Added in our engine implementation (`NotifyMapChanges`): `UpdateNormalMap(rect)` for each rectangle, each tile
     * locked once over the rectangles that reach it.
     */
    void UpdateNormalMapRects(const scfa::Rect2i* rects, std::size_t count);

    void LoadEnvironmentLookups(scfa::BinaryReader& reader, std::uint32_t version);
    /**
     * Added in our engine implementation (ren_EnvPrefilter): the lookup's cubes pre-filtered for mesh.fx's GGX
     * reads (EnvPrefilter.h).
     */
    void PrefilterEnvLookups();
    void LoadLightingAndFog(scfa::BinaryReader& reader);
    void LoadMapPalette(scfa::BinaryReader& reader, std::uint32_t version);
    void LoadStratumMasks(
      scfa::BinaryReader& reader,
      std::uint32_t version,
      ID3DDeviceResources* maskResources,
      CBackgroundTaskControl& loadControl
    );
    void LoadWaterMapSheets(scfa::BinaryReader& reader, CBackgroundTaskControl& loadControl);
    void LoadOrDeriveSkyDome(scfa::BinaryReader& reader, std::uint32_t version);

  public:
    std::uint8_t mBool;
    std::uint8_t mEditMode;
    Cartographic mCartographic;
    SkyDome mSkyDome;
    float mLightingMultiplier;
    moho::math::Vector3f mSunDirection;
    moho::math::Vector3f mSunAmbience;
    moho::math::Vector3f mSunColor;
    moho::math::Vector3f mShadowFillColor;
    Vector4f mSpecularColor;
    float mBloom;

    /**
     * The fog block the reflected `SFogInfo` type serializes as one unit, and
     * the lanes behind it that `SetTopographicSamples`, `SetHypsometricColor`
     * and `SetImagerElevationOffset` write one at a time. Same bytes either
     * way, which is why those accessors reach those lanes directly.
     */
    union
    {
      SFogInfo mFogInfo;
      struct
      {
        float mFogStartDistance;
        float mFogCutoffDistance;
        float mFogMinClamp;
        float mFogMaxClamp;
        float mFogCurveExponent;
        std::int32_t mTopographicSamples;
        std::uint32_t mHypsometricColor[5];
        float mImagerElevationOffset;
      };
    };

    CWaterShaderProperties mWaterShaderProperties;
    StratumMaterial mStrata;
    TerrainNormalMapHandleArray mNormalMap;
    std::int32_t mNormalMapWidth;
    std::int32_t mNormalMapHeight;
    fa::string mBackgroundFile;
    ID3DDeviceResources::TextureResourceHandle mBackgroundTexture;
    fa::string mSkycubeFile;
    ID3DDeviceResources::TextureResourceHandle mSkycubeTexture;
    TerrainEnvironmentLookupMap mEnvLookup;
    TerrainEditWordBuffer mEditWordBuffer;
    ID3DDeviceResources::DynamicTextureSheetHandle mWaterMapTexture;
    /**
     * The water map as the map file has it, until `Finalize` copies it into `mWaterMapTexture`. Not a dynamic sheet: a
     * call through that type would go to the wrong class where the linker calls a class's only override directly.
     */
    std::shared_ptr<ID3DTextureSheet> mLoadedWaterMap;
    std::uint8_t* mWaterFoam;
    std::uint8_t* mWaterFlatness;
    std::uint8_t* mWaterDepthBias;
    scfa::BitArray2D* mDebugDirtyTerrain;
    TerrainDirtyRectList mDebugDirtyRects;
    WaveSystem mWaveSystem;
    CDecalManager* mDecalManager;
  };

} // namespace moho
