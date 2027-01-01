// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "moho/ui/EScrollTypeTypeInfo.h"
#include "moho/math/Vector2.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class Entity;
  class VTransform;

  /**
   * Runtime scroll-configuration payload stored by `CTextureScroller`.
   */
  struct SScroller
  {
    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    static scfa::RType* sType;

    /**
     * Seeds one scroller payload with mode `None`, zero timing/scroll lanes, and unit scale factors for both UV
     * channels.
     */
    SScroller() noexcept;

    EScrollType mType;
    /**
     * The `AddPingPongScroller` phase lengths; a manual scroller keeps its two speeds in the first two.
     */
    float mPingSpeed1;
    float mPongSpeed1;
    float mPingSpeed2;
    float mPongSpeed2;
    moho::math::Vector2f mScroll1;
    moho::math::Vector2f mScroll2;
    /**
     * `AddThreadScroller(sideDist, scrollMult)`.
     */
    float mSideDist;
    float mScrollMult;
  };

  class CTextureScroller
  {
  public:
    static scfa::RType* sType;

    /**
     * Returns cached reflected type metadata for `CTextureScroller`,
     * resolving it through RTTI lookup on first use.
     */
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Binds one owning entity pointer and seeds one default "none" scroller
     * payload with zero direction/speed lanes.
     */
    explicit CTextureScroller(Entity* owner);

    /**
     * Copies one scroller payload in, then applies the mode's reset: `None`
     * snaps the owning entity's scroll lanes together (i.e. `Entity::StopScroll`).
     */
    void SetScroller(const SScroller& scroller) noexcept;

    /**
     * Advances one texture-scroll lane according to configured mode:
     * ping-pong stepping, manual UV drift, or motion-derived UV projection.
     */
    void Tick();

    /**
     * Deserializes owner entity pointer, scroller configuration payload, then
     * reads direction/speed lanes.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Serializes owner entity pointer, scroller configuration payload, then
     * emits direction/speed lanes.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  public:
    Entity* mEntity;
    SScroller mScroller;
    std::uint8_t mDir[2];
    std::int32_t mSpeed[2];
  };

  /**
   * Added in our engine implementation (sim_UnitTicksAhead): what one tick changes of a scroller and its entity.
   */
  struct SScrollState
  {
    std::uint8_t mDir[2];
    std::int32_t mSpeed[2];
    moho::math::Vector2f mBeatStart;
    moho::math::Vector2f mBeatEnd;
  };

  /**
   * One tick of `scroller` on plain values, for an entity that went from `lastTransform` to `curTransform`.
   */
  void SCROLL_Advance(
    const SScroller& scroller,
    const VTransform& curTransform,
    const VTransform& lastTransform,
    SScrollState& state
  );

  /**
   * Owns reflected metadata for `CTextureScroller`. Standalone data payload
   * (no reflected base -- `Init` never calls `AddBase`).
   */
  class CTextureScrollerTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Preregisters the `CTextureScroller` RTTI descriptor during startup.
     */
    CTextureScrollerTypeInfo();

    /**
     * Defaulted in source: the compiler-generated `~RType()` reproduces this
     * behavior.
     */
    ~CTextureScrollerTypeInfo() override = default;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Sets `size_ = sizeof(CTextureScroller)`.
     */
    void Init() override;
  };

  /**
   * Constructs the startup-owned `CTextureScrollerTypeInfo` singleton and
   * installs process-exit cleanup.
   */
  void register_CTextureScrollerTypeInfo();
} // namespace moho
