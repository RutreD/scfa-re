// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include <memory>
#include "scfa/core/containers/FastVector.h"
#include "scfa/gal/VertexBuffer.hpp"
#include "legacy/containers/Map.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/entity/EntityCategoryLookupResolver.h"
#include "moho/misc/RangeExtractor.h"
#include "moho/misc/WeakPtr.h"
#include "moho/render/CRenFrame.h"
#include "moho/render/RangeField.h"
#include "moho/render/RenderGeometryBuffers.h"

namespace moho
{
  class CWldSession;
  class ScreenCover;
  class CameraImpl;

  struct RangeRingColor
  {
    float r;
    float g;
    float b;
    float a;
  };

  struct RangeRingRadiusParams
  {
    float radius;
    float thicknessScalar;
  };

  /**
   * Allied range-ring group a profile participates in (`None` for own-army-only profiles).
   */
  enum class EAlliedRangeGroup : std::uint8_t
  {
    None = 0,
    Intel,
  };

  /**
   * Profile payload consumed by the three ring-render passes
   * (build/selected/highlighted) and by extract/submit chains.
   *
   * The implicit copy assignment MSVC emits for this record: the extractor
   * name's `_Tidy`-then-assign, the category filter's word-vector rebind, and
   * a straight copy of the three colours and two radius pairs. No source line
   * of its own - `mRangeProfiles[name] = profile` is what reaches it.
   */
  struct SRangeRenderProfile
  {
    fa::string mExtractorName;
    EntityCategorySet mCategoryFilter;
    RangeRingColor mBuildRingColor;
    RangeRingColor mSelectedRingColor;
    RangeRingColor mHighlightedRingColor;
    RangeRingRadiusParams mInnerRingParams;
    RangeRingRadiusParams mOuterRingParams;
    EAlliedRangeGroup mAlliedGroup = EAlliedRangeGroup::None;
  };

  /**
   * The registry of range profiles, keyed on the extractor name the profile
   * was registered under.
   */
  using SRangeRenderProfileMap = fa::map<fa::string, SRangeRenderProfile>;

  struct RangeFieldView; // moho/render/RangeFieldRenderer.h

  class RangeRenderer
  {
  public:
    /**
     * Initializes range-render profile containers and render resource ownership lanes.
     */
    RangeRenderer();

    /**
     * Tears down render resources and range-profile tree ownership state.
     */
    virtual ~RangeRenderer();

    /**
     * Builds static ring geometry buffers and uploads range ring index topology.
     */
    void Init();

    /**
     * Added in our engine implementation (`ren_GpuRanges`): counts the ring templates `Init` has written. The GPU path
     * keeps its own copy of the template and compares this count.
     */
    [[nodiscard]] static std::uint64_t TemplateGeneration() noexcept;

    /**
     * The camera parameter is `CameraImpl`, not `Cartographic`.
     */
    void Render(CWldSession* worldSession, CameraImpl* camera, unsigned int viewportHeadIndex, float alpha);

    /**
     * Added in our engine implementation (`ren_RangeOnePass`): Render for a world view whose terrain is in the bound
     * depth; its rings are drawn in one pass where that is on.
     */
    void RenderInView(
      CWldSession* worldSession,
      CameraImpl* camera,
      unsigned int viewportHeadIndex,
      float alpha,
      const RangeFieldView& view
    );

    /**
     * Added in our engine implementation: false when no ring's line crosses the ground in view, so the passes around
     * the rings aren't needed. The rings it gathers are kept for the view's `RenderInView`.
     */
    [[nodiscard]] bool
    GatherInView(CWldSession* worldSession, CameraImpl* camera, unsigned int viewportHeadIndex, float alpha);

    /**
     * Added in our engine implementation (`ren_HdrUiRect`): adds what the next `RenderInView` can colour to `cover`,
     * the whole view when `GatherInView` didn't look at the rings.
     */
    void CoverInView(ScreenCover& cover) const;

    /**
     * Rebuilds the visible-profile vector from category-name keys using the
     * profile map tree.
     */
    void MoveCategories(const fa::vector<fa::string>& categories);

    /**
     * Releases dynamic/static ring geometry resources and resets runtime counters.
     */
    void ResetRenderResources() noexcept;

  private:
  public:
    SRangeRenderProfileMap mRangeProfiles;
    fa::vector<SRangeRenderProfile> mVisibleProfiles;
    std::uint32_t mIndexCount;
    std::uint32_t mVertexCount;
    RenderGeometryBuffers mGeometry;
    std::uint32_t mDynamicRingVertexCount;
    std::shared_ptr<scfa::gal::VertexBuffer> mDynamicVertexBuffer;
    CRenFrame mFrame;
    RangeFieldBounds mGatheredBounds; // the ground GatherInView gathered over
    bool mGathered = false;           // for the next RenderInView
    int mShowsFor = 0;                // views GatherInView takes the rings to show for without looking
  };

  /**
   * Finds-or-inserts one range-profile map entry by extractor name, copies one category-filter payload, and stores
   * packed build/selected/highlight colors plus inner/outer ring radius parameters.
   */
  void ApplyRangeProfileFilterToRenderer(
    std::uint32_t highlightedColorPacked,
    const EntityCategorySet* categoryFilter,
    RangeRenderer* rangeRenderer,
    std::string_view extractorName,
    std::uint32_t buildColorPacked,
    std::uint32_t selectedColorPacked,
    const RangeRingRadiusParams& innerRingParams,
    const RangeRingRadiusParams& outerRingParams
  );

  /**
   * Output ring extraction payload vector accepted by `func_ExtractRanges`.
   */
  using SRangeExtractionPayloadVector = fa::vector<SRangeExtractionPayload>;

  /**
   * Controls which allied units contribute rings to range overlays.
   */
  enum class EAlliedRangeMode : int
  {
    Off = 0,
    BuildingsOnly = 1,
    AllUnits = 2,
  };

  /**
   * Returns which allied range-ring group `extractorName` belongs to
   * (`Intel` for `Radar`, `Sonar`, `Omni`, `CounterIntel`, `AllIntel`; `None` otherwise).
   */
  [[nodiscard]] EAlliedRangeGroup AlliedRangeGroupForProfile(std::string_view extractorName) noexcept;

  /**
   * Returns whether an allied unit with `blueprint` is included under `alliedMode`.
   */
  [[nodiscard]] bool
  ShouldIncludeAlliedBlueprint(const RUnitBlueprint& blueprint, EAlliedRangeMode alliedMode) noexcept;

  /**
   * Per-visible-profile extraction pass: resolves the registered range extractor for the profile's extractor name,
   * iterates over a pre-collected pool of candidate selection weak-refs to user entities.
   */
  void func_ExtractRanges(
    const scfa::fastvector<WeakPtr<UserEntity>>& candidatePool,
    float interpolationAlpha,
    const SRangeRenderProfile& profile,
    SRangeExtractionPayloadVector& outRingPayloadVector,
    const std::vector<const UserEntity*>* skippedUnits = nullptr
  );
} // namespace moho
