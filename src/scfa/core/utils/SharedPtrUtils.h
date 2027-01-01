// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <type_traits>
#include <utility>
#include <cstdint>
#include <typeinfo>
#include <new>

#include <memory>
#include <memory>
#include <memory>

namespace moho
{
  /**
   * The bodies live in boost 1.34.1's function_template.hpp; no engine
   * source line maps to them beyond the `boost::function<void(A)>` members
   * that instantiate the template.
   */
  class RScmResource;
  class RScaResource;
  class CHeightField;
  class CMauiFrame;
  class CIntelGrid;
  class CAniPose;
  class CDebugCanvas;
  class CLauncherLink;
  class ISimResources;
  class PathPreviewFinder;
  class MeshMaterial;
  class Mesh;
  struct RMeshBlueprintLOD;
  class MeshBatch;
  class IRenTerrain;
  class CD3DTextureBatcher;
  class CD3DPrimBatcher;
  class ID3DVertexSheet;
  class ShoreCell;
  class MeshInstance;
  class CAniDefaultSkel;
  class LaunchInfoNew;
  class LaunchInfoLoad;
  struct SSessionSaveData;
  class UICommandGraph;
  struct SFileStarCloser;
  struct SParticleBuffer;
  class StatItem;
  template <class T>
  class Stats;
  using Stats_StatItem = Stats<StatItem>;
  struct STrigger;
} // namespace moho

namespace scfa::gal
{
  class TextureD3D9;
  class RenderTargetD3D9;
  class CubeRenderTargetD3D9;
  class DepthStencilTargetD3D9;
  class VertexFormatD3D9;
  class VertexBufferD3D9;
  class IndexBufferD3D9;
  class EffectD3D9;
  class PipelineStateD3D9;
  class EffectD3D10;
  class TextureD3D10;
  class RenderTargetD3D10;
  class CubeRenderTargetD3D10;
  class DepthStencilTargetD3D10;
  class VertexFormatD3D10;
  class VertexBufferD3D10;
  class IndexBufferD3D10;
  class PipelineStateD3D10;
  class EffectTechniqueD3D9;
  class EffectVariableD3D9;
  class EffectTechniqueD3D10;
  class EffectVariableD3D10;
} // namespace scfa::gal

namespace scfa
{
  /**
   * Nothing in the engine catches them by type.
   */
  class BadPtrContainerOperation : public std::exception
  {
  public:
    explicit BadPtrContainerOperation(
      const char* const what
    ) noexcept
      : mWhat(what)
    {}

    [[nodiscard]] const char* what() const noexcept override
    {
      return mWhat;
    }

  private:
    const char* mWhat;
  };

  class BadPointer : public BadPtrContainerOperation
  {
  public:
    BadPointer() noexcept
      : BadPtrContainerOperation("Null pointer not allowed in a pointer container!")
    {}
  };

  /**
   * The null guard boost's pointer containers put in front of `push_back`. Throws `boost::bad_pointer` carrying "Null
   * pointer in 'push_back()'" rather than letting a null element into the container.
   */
  void EnsurePtrContainerPushBackInputNotNull(const void* inputPointer);
} // namespace scfa
