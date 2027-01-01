// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
namespace moho
{
  bool ren_Terrain = true;
  bool ren_Skirt = true;
  bool ren_Water = true;
  bool ren_Reflection = true;
  bool ren_SkyDome = true;
  bool ren_Fx = true;
  bool ren_ErrorCache = true;
  bool fog_DistanceFog = true;
  bool snd_SpewSound = false;
  bool snd_CheckDistance = true;
  bool snd_CheckLOS = true;
  bool debug_movie = false;

  /**
   * Frame-driver debug toggles read by WRenViewport::RenderAllHeads /
   * WRenViewport::Render.
   */
  bool ren_RenderNothing = false;
  bool ren_ShowWireframe = false;
  bool ren_OnlyFirstView = false;

  /**
   * Shadow-map tuning latched by Shadow::Init.
   */
  bool ren_ShadowBlur = true;
  int ren_ShadowSize = 1024;

  /**
   * Two more of the same never-defined kind, and the worst placed of the lot.
   * `ren_Shadows` is the first thing WRenViewport::RenderShadows tests, and
   * `ren_UnitSilhouette` gates the silhouette pass inside WRenViewport::Render
   * - so every frame read both of them through a /FORCE'd null and faulted
   * before drawing anything.
   */
  bool ren_Shadows = true;
  bool ren_UnitSilhouette = false;

  /**
   * Render/UI/editor toggles that were declared extern all over the tree but
   * never defined anywhere. The link runs with /FORCE, so each one resolved to
   * the image base instead of failing - and the first byte there is 'M' from
   * the MZ header, so every one of these bools read back as true. That is how
   * the frame-time bar HUD came to draw during startup and take an access
   * violation in CD3DPrimBatcher::SetTexture.
   *
   * These start at zero.
   */
  bool ren_Ui = true;
  bool ren_NormalDecals = true;
  bool ren_Splats = true;
  bool ren_GenerateMesh = true;
  bool ren_Decals = true;
  bool ren_ClipDecals = true;
  /**
   * Added in our engine implementation: 4 (was 2) clips fewer decals away, and ren_DecalFadeFraction 0.25 (was 0.5)
   * fades them in instead of popping them up. FAF's interface sets the same values in a game.
   */
  int ren_ClipDecalLevel = 4;
  bool ren_IgnoreDecalLOD = false;
  int ren_DecalFidelity = 0;
  bool ren_bicubicnormals = true;
  float ren_ShadowCoeff = 3.0f;
  float ren_ShadowLOD = 250.0f;
  bool ren_glowingDecals = true;
  bool ren_ForceUpdateMinimapTerrain = true;
  bool ren_Bloom = true;
  bool ed_EnableHook = true;
  bool ren_Oblivion = false;
  bool ren_ShowNormals = false;
  /**
   * Gates the terrain dirty-rect debug overlay, read.
   */
  bool ren_ShowDirtyTerrain = false;
  bool ren_DecalOverDraw = false;
  bool ren_ShowFrameTimes = false;
  bool ren_ShowNetworkStats = false;
  bool ren_ShowBandwidthUsage = false;
  bool UI_ShowControlUnderMouse = false;

  /**
   * Save/restore triple read and cleared by WRenViewport::RenderPreviewImage
   * around the strategic-map preview render pass, alongside the
   * ren_Ui/ren_Fx/fog_DistanceFog/ren_Shadows toggles above.
   */
  bool ren_WorldBorder = true;
  bool ren_Select = true;
  bool ren_fog = true;

  int ren_BloomBlurCount = 2;
  float ren_BandwidthDisplaySeconds = 10.0f;
  float ren_BandwidthDisplayKernel = 1.0f;

  /**
   * Session-beat toggles read by `CWldSession::DoBeat` / `SessionFrame`.
   * `ren_FogOfWar` starts true; the other two start false.
   */
  bool ren_FogOfWar = true;
  /**
   * Added in our engine implementation: the map editor's "Hide the fog". The renderer leaves
   * the fog-of-war overlay out while it is set; `ren_FogOfWar` itself is the sim's, rewritten
   * from each beat.
   */
  bool ren_FogOfWarHidden = false;
  /**
   * Gates the playable-boundary pass in WRenViewport::Render, read.
   */
  bool ren_PlayableBoundary = true;
  bool dbg_Metronome = false;
  /**
   * Free-runs the beat drain: the frame loop stops waiting for the tick clock
   * and consumes every packet the sim has queued.
   */
  bool wld_RunWithTheWind = false;

  int snd_index = 0;

  /**
   * Every value here is the initialiser read straight out of that block; the
   * ones that were wrong are why the world view sat at a shallow, oblique angle
   * instead of looking down the way the original does.
   */
  float cam_NearZoom = 5.0f;
  float cam_NearPitch = 40.0f;
  float cam_ZoomAmount = 0.4f;
  float cam_ZoomSpeedLarge = 5.0f;
  float cam_ZoomSpeedSmall = 0.5f;
  float cam_NearFOV = 65.0f;
  float cam_FarFOV = 60.0f;
  /**
   * 89.9 degrees, i.e. all but straight down. At the 60 this carried, the
   * zoomed-out view stayed steeply oblique and the map read as tilted.
   */
  float cam_FarPitch = 89.9f;
  float cam_SpinSpeed = 360.0f;
  /**
   * zero, so a spin cannot drop the camera through the horizon.
   */
  float cam_MinSpinPitch = 0.1f;
  float cam_ShakeMult = 1.0f;
  float cam_PanSpeed = 1.0f;
  float cam_EntityBoxExpand = 20.0f;
  float ren_BorderSize = 5.0f;
  float ren_SyncTerrainLOD = 128.0f;
  float ren_FrameTimeSeconds = 1.0f;
  float wld_SkewRateAdjustBase = 1.03f;
  /**
   * With wld_SkewCorrection on, 15% gives back a stall of a few hundred ms in a few
   * seconds.
   */
  float wld_SkewRateAdjustMax = 1.15f;
  float fog_OffsetMultiplier = 1.01f;
  float ren_ShoreErrorCoeff = 0.4f;
  float ren_DecalAlbedoLodCutoff = 15.0f;
  float ren_DecalNormalLodCutoff = 6.0f;
  float ren_DecalFlatTol = 0.05f;
  float ren_DecalFadeFraction = 0.25f;
  /**
   * This is the screen-error threshold
   * `CTesselator::GetIntersectionResult` scales the view-space depth by:
   * maxAllowedError = shoreErrorCoeff * projectedDepth * ren_maxViewError
   * return (tierMaxError < maxAllowedError) ? kAccept : kSplit; With 1.0f and a
   * camera ~900 units from the terrain the threshold came out around 900, which
   * no real tier error ever exceeds, so EVERY quadtree node returned kAccept
   * and the entire map tessellated to a single quad - `mSkirtStartIndex == 6`,
   * i.e. 2 triangles, measured live. The terrain draw then "succeeded"
   * (DrawNormals returned true) while emitting nothing, which is why the 3D
   * viewport rendered empty while the HUD drew normally.
   */
  float ren_maxViewError = 0.003f;
} // namespace moho
