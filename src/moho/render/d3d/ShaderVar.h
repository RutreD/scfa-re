// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include <memory>
#include "legacy/containers/String.h"
#include "scfa/gal/Matrix.h"
#include "moho/render/d3d/CD3DEffectTechnique.h"

namespace scfa::gal
{
  class EffectVariable;
  class Texture;
} // namespace scfa::gal

namespace moho
{
  class CD3DDynamicTextureSheet;
  class ID3DTextureSheet;
  class ID3DRenderTarget;

  struct ShaderVar
  {
    /**
     * Releases the cached effect-variable handle, detaches from the owning
     * effect's attached-link list, and clears both cached strings.
     */
    ~ShaderVar();

    /**
     * Ensures this shader-var is attached to one loaded effect, resolves the
     * effect-variable lane on first attach, and reports availability.
     */
    [[nodiscard]] bool Exists();

    /**
     * Resolves this shader-var if needed, asks the sheet for its texture and pushes that handle into the bound
     * effect-variable lane. A null sheet binds an empty handle.
     */
    ShaderVar* GetTexture(const std::shared_ptr<ID3DTextureSheet>& textureSheet);

    /**
     * Resolves this shader-var if needed, asks the render target for its GAL surface and binds that surface to the
     * effect variable. A null render target binds an empty surface handle.
     */
    ShaderVar* SetRenderTargetTexture(const std::shared_ptr<ID3DRenderTarget>& renderTarget);

    /**
     * If the shader-var has a bound effect variable, writes one float value
     * into it through the effect-variable virtual dispatch.
     */
    ShaderVar* SetFloat(float value);

    /**
     * If the shader-var has a bound effect variable, writes one 4x4 matrix
     * pointer into it through the effect-variable virtual dispatch.
     */
    ShaderVar* SetMatrix4x4(const scfa::gal::Matrix* matrix);

  public:
    fa::string mVariableName{};
    fa::string mEffectFileName{};
    WeakPtr<CD3DEffect> mEffectLink{};
    std::shared_ptr<scfa::gal::EffectVariable> mEffectVariable{};
  };

  /**
   * Initializes one shader-var slot with variable/effect-file names and clears
   * effect/effect-variable link state.
   */
  ShaderVar* RegisterShaderVar(const char* variableName, ShaderVar* shaderVar, const char* effectFileName);

  /**
   * The prim-batcher `CompositeMatrix` shader-var.
   */
  extern ShaderVar shaderVarPrimBatcherCompositeMatrix;

  /**
   * The prim-batcher `Texture1` shader-var.
   */
  extern ShaderVar shaderVarPrimBatcherTexture1;

  /**
   * The prim-batcher `AlphaMultiplier` shader-var.
   */
  extern ShaderVar shaderVarPrimBatcherAlphaMultiplier;

  /**
   * The prim-batcher `time` shader-var.
   */
  extern ShaderVar shaderVarPrimBatcherTime;

  /**
   * Added in our engine implementation (issue #307).
   *
   * Screen pixels covered by an MSDF atlas's distance range at the text's size. The variable is in
   * the technique the engine appends to `primbatcher.fx`, so it's absent when that failed to compile.
   */
  extern ShaderVar shaderVarPrimBatcherMsdfPixelRange;

  /**
   * The terrain `HeightScale` shader-var bound by every TerrainCommon fidelity
   * class's per-frame tessellation-rebuild entry point ("Func3"): a direct
   * standalone symbol reference, not a `TerrainShaderVarSet` member.
   */
  extern ShaderVar shaderVarTerrainHeightScale;

  /**
   * The terrain `Time` shader-var, bound next to `shaderVarTerrainHeightScale`.
   */
  extern ShaderVar shaderVarTerrainTime;

  /**
   * Registers the prim-batcher `CompositeMatrix` shader-var.
   */
  void register_ShaderVarPrimBatcherCompositeMatrix();

  /**
   * Registers the prim-batcher `Texture1` shader-var.
   */
  void register_ShaderVarPrimBatcherTexture1();

  /**
   * Registers the prim-batcher `AlphaMultiplier` shader-var.
   */
  void register_ShaderVarPrimBatcherAlphaMultiplier();

  /**
   * Registers the prim-batcher `time` shader-var.
   */
  void register_ShaderVarPrimBatcherTime();

  /**
   * Added in our engine implementation (issue #307): registers `MsdfPixelRange`.
   */
  void register_ShaderVarPrimBatcherMsdfPixelRange();

  /**
   * Registers `shaderVarTerrainHeightScale` as `"HeightScale"` in `"terrain"`.
   */
  void register_ShaderVarTerrainHeightScale();

  /**
   * Registers `shaderVarTerrainTime` as `"Time"` in `"terrain"`.
   */
  void register_ShaderVarTerrainTime();

  /**
   * The glow-copy strength `CBloomRenderer::DoBloom` binds (then reads
   * `.effectVar.var`). Sits in the zero-fill tail of `.data`.
   */
  extern ShaderVar shaderVarFrameGlowCopyAdd;

  /**
   * Registers `shaderVarFrameGlowCopyAdd` under the HLSL name
   * `"GlowCopyAdd"` in the `"frame"` effect scope.
   */
  void register_ShaderVarFrameGlowCopyAdd();
} // namespace moho
