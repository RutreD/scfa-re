// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_GroundInterface`): keeps the interface that lies on the ground readable
// under the modern looks. Range rings are drawn right after the terrain, so snow, ambient occlusion, grass and the
// clouds' shadows went over them; order lines are tested against the frame's depth, so grass tufts hid them.
//
// With one of those passes on, the rings draw after all of them, against the ground without its grass, and the units
// and trees standing on the ground are put back over them. The view's overlay (order lines, order marks) is tested
// against the same ground. Direct3D 12 and Vulkan; elsewhere, and with those passes off, nothing changes.

#include <cstdint>
#include <memory>

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
  class RenderTarget;
} // namespace scfa::gal

namespace moho
{
  class CD3DDepthStencil;
  class ID3DDepthStencil;
  struct GeomCamera3;

  class GroundInterface
  {
  public:
    [[nodiscard]] static GroundInterface& Get();

    /**
     * `ren_GroundInterface` is on and the renderer reads the bound depth in a dispatch.
     */
    [[nodiscard]] bool IsActive();

    /**
     * Starts a view on `head` at (`x`, `y`), `width` by `height`: nothing is kept from the last one.
     */
    void BeginView(int head, int x, int y, int width, int height);

    /**
     * The terrain is drawn and rings are wanted: keeps its depth. False: draw the rings now, as ever.
     */
    [[nodiscard]] bool KeepTerrain();

    /**
     * Units, buildings and trees are drawn, the grass is not: marks where they stand over the kept terrain.
     */
    void MarkUnits(const GeomCamera3& camera);

    /**
     * Just before the grass: the depth without it, for the rings and the overlay.
     */
    void KeepBelowGrass();

    /**
     * Puts `frame`, a copy of the view from before the rings, back where `MarkUnits` found something standing.
     */
    void RestoreUnits(scfa::gal::RenderTarget& frame);

    /**
     * The device's targets go (a reset, a new size): made again when next wanted.
     */
    void ReleaseTargets();

    /**
     * While it lives, the view draws against the depth below the grass; without grass, against the frame's own.
     */
    class DepthScope
    {
    public:
      DepthScope();
      ~DepthScope();
      DepthScope(const DepthScope&) = delete;
      DepthScope& operator=(const DepthScope&) = delete;

    private:
      std::shared_ptr<ID3DDepthStencil> mSaved;
    };

  private:
    [[nodiscard]] bool CopyDepth(std::shared_ptr<scfa::gal::GpuBuffer>& into, std::uint32_t& capacity);
    void BindView(ID3DDepthStencil* depth) const;

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::shared_ptr<scfa::gal::GpuProgram> mCopyProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mMarkProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mDepthProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mRestoreProgram;
    std::shared_ptr<scfa::gal::GpuBuffer> mTerrain; // the terrain's depth, then the units' marks
    std::shared_ptr<scfa::gal::GpuBuffer> mBelow;   // the depth just before the grass
    std::uint32_t mTerrainCapacity = 0U;
    std::uint32_t mBelowCapacity = 0U;
    std::shared_ptr<CD3DDepthStencil> mDepth; // the same depth as a target, as large as the head's
    std::uint32_t mDepthWidth = 0U;
    std::uint32_t mDepthHeight = 0U;
    int mHead = -1;
    int mView[4]{};
    bool mTerrainKept = false;
    bool mBelowKept = false;
  };
} // namespace moho
