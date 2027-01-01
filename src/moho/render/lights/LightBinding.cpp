// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/lights/LightBinding.h"

#include <algorithm>
#include <cstring>
#include <exception>

#include <memory>
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/D3D9Utils.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/EffectVariable.hpp"
#include "scfa/gal/RenderTarget.hpp"
#include "scfa/gal/Texture.hpp"
#include "scfa/gal/TextureContext.h"
#include "moho/console/CConCommand.h"
#include "moho/render/d3d/ShaderVar.h"
#include "moho/render/environment/Environment.h"
#include "moho/render/lighting/ModernLighting.h"
#include "moho/render/lights/LightFeeds.h"
#include "moho/render/lights/LightField.h"

namespace moho::lights
{
  /**
   * #512: the light pass of a faction's units shades the material FAF's PBR shader of that faction derives
   * (DynLightsFactionPS); 0 uses the one formula of DynLightsPS for every faction. Live (dynLightCamera.w).
   */
  static int ren_DynLightsMaterial = 1;
  static TConVar<int> gTConVar_ren_DynLightsMaterial(
    "ren_DynLightsMaterial",
    "Dynamic Lights on units: 1 (default) shades each faction's own material (albedo, metal, roughness as FAF's PBR "
    "shader of the faction derives them for the sun); 0 one formula for every faction; 2 paints each faction's light "
    "pass a flat colour (UEF blue, Aeon green, Cybran red, Seraphim yellow, the CZAR cyan) to show which it takes",
    &ren_DynLightsMaterial
  );

  /**
   * How a light sits on the ground (dynGround): its own brightness on the ground's colour, whatever the map's sun, and
   * the share of the room left between the lit ground and white that it may fill. Live.
   */
  static float ren_DynLightsGround = 2.0f;
  static TConVar<float> gTConVar_ren_DynLightsGround(
    "ren_DynLightsGround",
    "Dynamic Lights on the ground: how bright a light makes it, times the ground's own colour (2 by default). The "
    "map's sunlight does not scale it, so a flash shows most on dark ground and in shadow.",
    &ren_DynLightsGround
  );
  static float ren_DynLightsRoom = 0.7f;
  static TConVar<float> gTConVar_ren_DynLightsRoom(
    "ren_DynLightsRoom",
    "Dynamic Lights on the ground: the share of the room between the lit ground and white that a light may fill, 0 to "
    "1 "
    "(0.7 by default). Below 1 bright ground never turns white under a light, so the effect stays visible over it.",
    &ren_DynLightsRoom
  );
  static float ren_DynLightsRelative = 0.8f;
  static TConVar<float> gTConVar_ren_DynLightsRelative(
    "ren_DynLightsRelative",
    "Dynamic Lights on the ground: how much brighter than its lit colour a light may make the ground, 0.8 by default "
    "(up to 1.8 times as bright; dark ground in shadow counts as dim grey), 0.1 to 4. Keeps a "
    "light in step with the scene's brightness and the exposure instead of glowing toward white.",
    &ren_DynLightsRelative
  );
  static float ren_DynLightsWater = 0.4f;
  static TConVar<float> gTConVar_ren_DynLightsWater(
    "ren_DynLightsWater",
    "Dynamic Lights on water: the part of what ren_DynLightsRelative allows on the ground that a light may add to the "
    "colour of water by day, 0.4 by default, 0 to 1; by night all of it. Water scatters little light back, and what "
    "its "
    "waves mirror is not changed.",
    &ren_DynLightsWater
  );
  static float ren_DynLightsBright = 0.7f;
  static TConVar<float> gTConVar_ren_DynLightsBright(
    "ren_DynLightsBright",
    "Dynamic Lights with ren_Hdr: the brightness of the lit ground (display value, 1 white) at which a light may add "
    "half of what ren_DynLightsRelative allows, 0.2 to 4 (0.7 by default). Sand and snow in the sun take less light "
    "than dark ground, so many lights at once don't burn them to white; bright water the same. 0 turns it off.",
    &ren_DynLightsBright
  );
  static float ren_DynLightsUnits = 1.0f;
  static TConVar<float> gTConVar_ren_DynLightsUnits(
    "ren_DynLightsUnits",
    "Dynamic Lights on units and props: how much light a surface may take on, against its own colour (1 by default: "
    "at most about twice as bright, a mirrored highlight a little more), 0.2 to 4. Keeps a hull between many build "
    "beams or explosions from turning into one flat colour. 0: only what is over five times white is held back.",
    &ren_DynLightsUnits
  );
  static float ren_DynLightsNight = 1.0f;
  static TConVar<float> gTConVar_ren_DynLightsNight(
    "ren_DynLightsNight",
    "Dynamic Lights on the ground by night: how bright a light may make the dark ground, against the ground's own look "
    "at noon, 0 to 2 (1 by default). Fades in through dusk; 0 holds a light to the dark ground's own brightness, as by "
    "day.",
    &ren_DynLightsNight
  );

  namespace
  {
    /**
     * The parameters of one effect. Never destroyed: the effect unlinks its shader-vars when it goes, and that may
     * happen after static destruction would have run (the same reason the bone palette's vars are leaked).
     */
    struct EffectVars
    {
      ShaderVar data{};
      ShaderVar grid{};
      ShaderVar params{};
      ShaderVar gridSize{};
      ShaderVar dataSize{};
      ShaderVar camera{};
      ShaderVar field{};
      ShaderVar fieldParams{};
      ShaderVar fieldParams2{};
      ShaderVar fieldLayerH{};
      ShaderVar fieldWater{};
      ShaderVar shadowInv{};
      ShaderVar sunInfo{};
      ShaderVar ground{};
      ShaderVar groundBright{};
      ShaderVar groundNoon{};
      ShaderVar waterOver{};
      ShaderVar meshOver{};

      explicit EffectVars(
        const char* effectFile
      )
      {
        RegisterShaderVar("dynLightData", &data, effectFile);
        RegisterShaderVar("dynLightGrid", &grid, effectFile);
        RegisterShaderVar("dynLightParams", &params, effectFile);
        RegisterShaderVar("dynLightGridSize", &gridSize, effectFile);
        RegisterShaderVar("dynLightDataSize", &dataSize, effectFile);
        RegisterShaderVar("dynLightCamera", &camera, effectFile);
        RegisterShaderVar("dynField", &field, effectFile);
        RegisterShaderVar("dynFieldParams", &fieldParams, effectFile);
        RegisterShaderVar("dynFieldParams2", &fieldParams2, effectFile);
        RegisterShaderVar("dynFieldLayerH", &fieldLayerH, effectFile);
        RegisterShaderVar("dynFieldWater", &fieldWater, effectFile);
        RegisterShaderVar("dynShadowInv", &shadowInv, effectFile);
        RegisterShaderVar("dynSunInfo", &sunInfo, effectFile);
        RegisterShaderVar("dynGround", &ground, effectFile);
        RegisterShaderVar("dynGroundBright", &groundBright, effectFile);
        RegisterShaderVar("dynGroundNoon", &groundNoon, effectFile);
        RegisterShaderVar("dynWater", &waterOver, effectFile);
        RegisterShaderVar("dynMesh", &meshOver, effectFile);
      }
    };

    struct State
    {
      EffectVars mesh{"mesh"};
      EffectVars terrain{"terrain"};
      EffectVars water{"water2"};

      std::shared_ptr<scfa::gal::Texture> dataTexture;
      std::shared_ptr<scfa::gal::Texture> gridTexture;
      std::uint32_t dataRows = 0;
      std::uint32_t gridWidth = 0;
      std::uint32_t gridHeight = 0;

      bool wasEmpty = true; // the last upload carried no light
      bool everUploaded = false;
      bool texturesFresh = false; // textures were (re)created: bind them again
      BindingStats stats;
      scfa::gal::Matrix sunShadowInverse{};
      bool sunShadowValid = false;
    };

    State& GetState()
    {
      static State* const state = new State();
      return *state;
    }

    std::shared_ptr<scfa::gal::Texture> CreateFloat4Texture(
      const std::uint32_t width,
      const std::uint32_t height
    )
    {
      scfa::gal::TextureContext context{};
      context.source_ = 2u; // no file data: an empty texture
      context.usage_ = 2u;  // dynamic
      context.format_ = scfa::gal::kTextureFormatFloat4;
      context.mipmapLevels_ = 1u;
      context.width_ = width;
      context.height_ = height;
      return scfa::gal::Device::GetInstance()->CreateTexture(&context);
    }

    /**
     * Copies `rows` rows of `width` RGBA32F texels into a locked dynamic texture (its pitch may be wider than the
     * image).
     */
    bool Upload(
      scfa::gal::Texture& texture,
      const std::vector<float>& image,
      const std::uint32_t width,
      const std::uint32_t rows
    )
    {
      const RECT wholeLevel{};
      const scfa::gal::TextureLockRect lock =
        texture.Lock(0, wholeLevel, static_cast<int>(scfa::gal::MohoD3DLockFlags::Discard));
      if (lock.bits == nullptr) {
        return false;
      }
      const std::size_t rowBytes = static_cast<std::size_t>(width) * 4u * sizeof(float);
      auto* const destination = static_cast<std::uint8_t*>(lock.bits);
      const auto* const source = reinterpret_cast<const std::uint8_t*>(image.data());
      for (std::uint32_t row = 0; row < rows; ++row) {
        std::memcpy(
          destination + static_cast<std::size_t>(row) * static_cast<std::size_t>(lock.pitch),
          source + row * rowBytes,
          rowBytes
        );
      }
      (void)texture.Unlock(lock);
      return true;
    }

    /**
     * The light data texture in one lock (a Discard lock drops what an earlier one wrote): the rows of the lights at
     * row 0, the rows of the shadow casters at LightGridImage::OccluderFirstRow().
     */
    bool UploadData(
      scfa::gal::Texture& texture,
      const LightGridImage& image
    )
    {
      const RECT wholeLevel{};
      const scfa::gal::TextureLockRect lock =
        texture.Lock(0, wholeLevel, static_cast<int>(scfa::gal::MohoD3DLockFlags::Discard));
      if (lock.bits == nullptr) {
        return false;
      }
      const std::size_t rowBytes = static_cast<std::size_t>(kDataWidth) * 4u * sizeof(float);
      auto* const destination = static_cast<std::uint8_t*>(lock.bits);
      const std::uint32_t lightRows = std::min(image.DataRows(), LightGridImage::OccluderFirstRow());
      for (std::uint32_t row = 0; row < lightRows; ++row) {
        std::memcpy(
          destination + static_cast<std::size_t>(row) * static_cast<std::size_t>(lock.pitch),
          reinterpret_cast<const std::uint8_t*>(image.data.data()) + row * rowBytes,
          rowBytes
        );
      }
      const std::uint32_t occluderRows = std::min(image.OccluderRows(), kOccluderRows);
      for (std::uint32_t row = 0; row < occluderRows; ++row) {
        std::memcpy(
          destination +
            static_cast<std::size_t>(LightGridImage::OccluderFirstRow() + row) * static_cast<std::size_t>(lock.pitch),
          reinterpret_cast<const std::uint8_t*>(image.occluders.data()) + row * rowBytes,
          rowBytes
        );
      }
      (void)texture.Unlock(lock);
      return true;
    }

    bool SetVec(
      ShaderVar& var,
      const float (&v)[4]
    )
    {
      if (!var.Exists()) {
        return false;
      }
      var.mEffectVariable->SetVector(v);
      return true;
    }

    bool SetTex(
      ShaderVar& var,
      const std::shared_ptr<scfa::gal::Texture>& texture
    )
    {
      if (!var.Exists()) {
        return false;
      }
      var.mEffectVariable->SetTexture(texture);
      return true;
    }

    std::uint32_t Bind(
      EffectVars& vars,
      const LightGridImage& image,
      const std::shared_ptr<scfa::gal::Texture>& dataTexture,
      const std::shared_ptr<scfa::gal::Texture>& gridTexture,
      const bool bindTextures
    )
    {
      const GridLayout& l = image.layout;
      // the texture always has the rows of the largest light count: that is the height the shader divides by, not the
      // rows in use
      const float rows = static_cast<float>(LightGridImage::TextureRows());
      const float params[4] = {l.originX, l.originZ, 1.0f / l.cellSize, static_cast<float>(image.lightCount)};
      const float gridSize[4] = {
        static_cast<float>(l.cellsX),
        static_cast<float>(l.cellsZ),
        1.0f / static_cast<float>(kGridTexelWidth),
        1.0f / static_cast<float>(kGridRows)
      };
      const float dataSize[4] = {
        1.0f / static_cast<float>(kDataWidth), 1.0f / rows, static_cast<float>(kDataWidth), rows
      };

      std::uint32_t existing = 0;
      if (bindTextures) {
        existing += SetTex(vars.data, dataTexture) ? 1u : 0u;
        existing += SetTex(vars.grid, gridTexture) ? 1u : 0u;
      }
      existing += SetVec(vars.params, params) ? 1u : 0u;
      existing += SetVec(vars.gridSize, gridSize) ? 1u : 0u;
      existing += SetVec(vars.dataSize, dataSize) ? 1u : 0u;
      return existing;
    }
  } // namespace

  void UpdateBinding(
    const LightGridImage& image,
    const bool uploadGrid,
    const bool uploadData
  )
  {
    State& s = GetState();
    const bool empty = image.lightCount == 0;
    if (empty && s.wasEmpty && s.everUploaded) {
      return; // nothing changed since the last (empty) upload
    }

    try {
      const std::uint32_t rows = LightGridImage::TextureRows();
      // The grid texture has a fixed size (a table texel per cell, then the lists); an upload copies the rows in use.
      const std::uint32_t gridWidth = kGridTexelWidth;
      const std::uint32_t gridHeight = kGridRows;

      if (!s.dataTexture || s.dataRows != rows) {
        s.dataTexture = CreateFloat4Texture(kDataWidth, rows);
        s.dataRows = rows;
        s.texturesFresh = true;
        ++s.stats.creates;
        scfa::Logf("DynLights: light data texture %ux%u", kDataWidth, rows);
      }
      if (!s.gridTexture || s.gridWidth != gridWidth || s.gridHeight != gridHeight) {
        s.gridTexture = CreateFloat4Texture(gridWidth, gridHeight);
        s.gridWidth = gridWidth;
        s.gridHeight = gridHeight;
        s.texturesFresh = true;
        ++s.stats.creates;
        scfa::Logf("DynLights: light grid texture %ux%u (cell %.1f)", gridWidth, gridHeight, image.layout.cellSize);
      }
      if (!s.dataTexture || !s.gridTexture) {
        ++s.stats.failures;
        return;
      }

      // The data texture is a fixed size (room for kMaxGridLights); the image carries only the rows it needs, the rest
      // stays as it was (never read: the shader indexes below lightCount).
      const bool dataOk = (!uploadData && s.everUploaded) || UploadData(*s.dataTexture, image);
      const bool gridOk =
        !uploadGrid || Upload(*s.gridTexture, image.grid, gridWidth, std::min(image.GridRows(), gridHeight));
      if (!dataOk || !gridOk) {
        ++s.stats.failures;
        return;
      }
      ++s.stats.uploads;
      s.wasEmpty = empty;
      s.everUploaded = true;

      // Textures are bound when they are new or when an effect (re)appeared; a ShaderVar whose effect is not loaded yet
      // reports Exists() == false, so keep trying to bind until one effect has them. Every frame: an effect that was
      // rebuilt (a device reset, a reload) has lost what was set on its variables.
      const bool bindTextures = true;
      const std::uint32_t existing = Bind(s.mesh, image, s.dataTexture, s.gridTexture, bindTextures) +
        Bind(s.terrain, image, s.dataTexture, s.gridTexture, bindTextures);
      s.stats.boundVariables = existing;
      if (existing > 0) {
        s.texturesFresh = false;
      }
    } catch (const std::exception& e) {
      ++s.stats.failures;
      scfa::Logf("DynLights: light texture upload failed: %s", e.what());
    }
  }

  void BindField(
    const FieldFrame& frame
  )
  {
    State& s = GetState();
    // mode 0 (no field this frame): the shaders take the grid path; the atlas is dropped so the effect does not keep a
    // stale target
    const float off[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (EffectVars* vars : {&s.mesh, &s.terrain, &s.water}) {
      if (!vars->fieldParams2.Exists()) {
        continue;
      }
      if (frame.valid) {
        // a variable the effect does not use is compiled away: each one may be missing on its own
        if (vars->field.Exists()) {
          vars->field.mEffectVariable->SetRenderTarget(frame.atlas);
        }
        if (vars->fieldParams.Exists()) {
          vars->fieldParams.mEffectVariable->SetVector(frame.params);
        }
        vars->fieldParams2.mEffectVariable->SetVector(frame.params2);
        if (vars->shadowInv.Exists()) {
          vars->shadowInv.SetMatrix4x4(&s.sunShadowInverse);
        }
        if (vars->sunInfo.Exists()) {
          const float info[4] = {s.sunShadowValid ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
          vars->sunInfo.mEffectVariable->SetVector(info);
        }
        if (vars->fieldLayerH.Exists()) {
          vars->fieldLayerH.mEffectVariable->SetVector(frame.layerHeights);
        }
        if (vars->fieldWater.Exists()) {
          vars->fieldWater.mEffectVariable->SetVector(frame.water);
        }
      } else {
        vars->fieldParams2.mEffectVariable->SetVector(off);
      }
    }
  }

  float RelativeLimit() noexcept
  {
    return std::clamp(ren_DynLightsRelative, 0.1f, 4.0f);
  }

  float BrightFalloff(
    const bool hdrCurve
  ) noexcept
  {
    if (!hdrCurve || !(ren_DynLightsBright > 0.0f)) {
      return 0.0f;
    }
    const float half = std::clamp(ren_DynLightsBright, 0.2f, 4.0f);
    return 1.0f / (half * half);
  }

  void NightGain(
    float* const gain
  ) noexcept
  {
    const float* const tint = Environment::Get().DisplayTint();
    for (int k = 0; k < 3; ++k) {
      gain[k] = environment::NoonGain(tint[k]) * std::clamp(ren_DynLightsNight, 0.0f, 2.0f);
    }
  }

  void BindGround(
    const bool hdrCurve
  )
  {
    // the white the room of a light ends at: 1 on a frame that clips there, above it when the HDR pass maps the frame
    // with a curve of its own (bright ground then rolls off instead of clipping)
    const float ground[4] = {
      std::max(ren_DynLightsGround, 0.0f),
      std::clamp(ren_DynLightsRoom, 0.0f, 1.0f),
      hdrCurve ? 1.6f : 1.0f,
      RelativeLimit(),
    };
    (void)SetVec(GetState().terrain.ground, ground);
    const float dark = std::clamp(Environment::Get().NightShare(), 0.0f, 1.0f);
    const float onWater = std::lerp(std::clamp(ren_DynLightsWater, 0.0f, 1.0f), 1.0f, dark);
    const float water[4] = {ground[3] * onWater, BrightFalloff(hdrCurve), ground[2], 0.5f};
    (void)SetVec(GetState().water.waterOver, water);
    const float units = ren_DynLightsUnits > 0.0f ? std::clamp(ren_DynLightsUnits, 0.2f, 4.0f) : 0.0f;
    const float mesh[4] = {0.8f * units, 0.3f * units, 0.0f, 0.0f};
    (void)SetVec(GetState().mesh.meshOver, mesh);
    const float night = std::clamp(ren_DynLightsNight, 0.0f, 2.0f);
    const float* const noon = Environment::Get().NightGround();
    const float bright[4] = {BrightFalloff(hdrCurve), night * noon[0], night * noon[1], night * noon[2]};
    (void)SetVec(GetState().terrain.groundBright, bright);
    // Modern lighting only: the classic composites add the map's colours up as their division does.
    float own[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float share = Environment::Get().NightShare();
    if (share > 0.0f && lighting::ModernGroundLit()) {
      const float* const tint = Environment::Get().DisplayTint();
      for (int k = 0; k < 3; ++k) {
        own[k] = share / (std::max(noon[k], 0.05f * share) * std::clamp(tint[k], 0.1f, 1.0f));
      }
      own[3] = share * std::min(night, 1.0f);
    }
    (void)SetVec(GetState().terrain.groundNoon, own);
  }

  void SetSunShadowCamera(
    const scfa::gal::Matrix& inverseViewProjection,
    const bool valid
  )
  {
    State& s = GetState();
    s.sunShadowInverse = inverseViewProjection;
    s.sunShadowValid = valid;
  }

  void SetCameraPosition(
    const float x,
    const float y,
    const float z
  )
  {
    // w: the faction materials of the light pass (ren_DynLightsMaterial)
    const float position[4] = {x, y, z, static_cast<float>(std::clamp(ren_DynLightsMaterial, 0, 2))};
    State& s = GetState();
    (void)SetVec(s.mesh.camera, position); // only the mesh effect declares it
  }

  void ReleaseBinding()
  {
    FinishFrameWork();
    State& s = GetState();
    // The effects hold references of their own: unbind first.
    const std::shared_ptr<scfa::gal::Texture> none;
    for (EffectVars* vars : {&s.mesh, &s.terrain, &s.water}) {
      if (vars->data.mEffectVariable && vars->data.Exists()) {
        vars->data.mEffectVariable->SetTexture(none);
      }
      if (vars->grid.mEffectVariable && vars->grid.Exists()) {
        vars->grid.mEffectVariable->SetTexture(none);
      }
    }
    for (EffectVars* vars : {&s.mesh, &s.terrain, &s.water}) {
      if (vars->field.mEffectVariable && vars->field.Exists()) {
        vars->field.mEffectVariable->SetRenderTarget(std::shared_ptr<scfa::gal::RenderTarget>());
      }
    }
    ReleaseField();
    s.dataTexture.reset();
    s.gridTexture.reset();
    s.dataRows = s.gridWidth = s.gridHeight = 0;
    s.wasEmpty = true;
    s.everUploaded = false;
    s.texturesFresh = true;
    s.stats.boundVariables = 0;
  }

  const BindingStats& GetBindingStats()
  {
    return GetState().stats;
  }
} // namespace moho::lights
