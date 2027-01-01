// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ui_KeptBlocks): a draw pass visits every shown control though most look the same
// frame after frame. Neighbours in draw order that have not changed for a while are kept together as a block, which is
// drawn again whole without visiting its controls.
//
// A control says when its look changes (CMauiControl::LookChanged), which makes its block stale: the pass then visits
// that block's controls and keeps those before and after the changed one as new blocks. What a block was made under
// beyond its controls is in UiKeptKey; when that changes every block goes. Used on the main thread only.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace moho
{
  /**
   * What a block's drawing is held in; the renderer's (MsdfKeptQuads), or a test's.
   */
  struct UiKeptContent
  {
    virtual ~UiKeptContent() = default;
  };

  /**
   * Draws and records for UiKeptPlan. The control in question is the one last visited.
   */
  class UiKeptClient
  {
  public:
    virtual ~UiKeptClient() = default;
    [[nodiscard]] virtual std::unique_ptr<UiKeptContent> Make() = 0;
    /**
     * Adds the control's drawing; false when it can't follow what `content` holds in one draw.
     */
    [[nodiscard]] virtual bool Append(UiKeptContent& content) = 0;
    /**
     * Whether what a block reads is still there; Draw is only asked for a block that is Usable.
     */
    [[nodiscard]] virtual bool Usable(const UiKeptContent& content) = 0;
    /**
     * Draws a block again.
     */
    virtual void Draw(const UiKeptContent& content) = 0;
    /**
     * ui_KeptBlocksVerify: the control drew what `content` holds from its place `at` on, which moves past it.
     */
    [[nodiscard]] virtual bool Matches(const UiKeptContent& content, std::size_t& at) = 0;
    /**
     * ui_KeptBlocksVerify: `content` holds nothing from its place `at` on, which the controls should have drawn.
     */
    [[nodiscard]] virtual bool Complete(const UiKeptContent& content, std::size_t at) = 0;
  };

  struct UiKeptKey
  {
    std::uint64_t generation = 0u; // the shown list's (UI_ShownListGeneration)
    std::uint64_t switches = 0u;   // the settings the drawing depends on
    std::size_t firstShown = 0u;   // the first control not under a cover (ui_CoverCull)
    std::uint32_t epoch = 0u;      // UI_KeptEpoch
    [[nodiscard]] bool operator==(const UiKeptKey&) const = default;
  };

  /**
   * The blocks of one root's draw pass.
   */
  class UiKeptPlan
  {
  public:
    /**
     * Frames a control must have looked the same to be kept: what changes each second stays out for its frames.
     */
    static constexpr std::uint32_t kSettledFrames = 60u;
    /**
     * Fewer controls than this aren't worth a block.
     */
    static constexpr std::size_t kLeastControls = 4u;
    /**
     * Frames between two tries at keeping the controls that were visited one by one.
     */
    static constexpr std::uint32_t kRebuildFrames = 120u;

    UiKeptPlan() = default;
    ~UiKeptPlan();
    UiKeptPlan(const UiKeptPlan&) = delete;
    UiKeptPlan& operator=(const UiKeptPlan&) = delete;

    /**
     * Starts a pass over the shown controls. With `verify` every block's controls are visited and compared.
     */
    void Begin(const UiKeptKey& key, std::uint32_t frame, bool verify);
    /**
     * Before control `index`: draws the block that starts there and returns the index after it, else `index`.
     */
    [[nodiscard]] std::size_t Next(std::size_t index, UiKeptClient& client);
    /**
     * Whether Visited wants the drawing of control `index` recorded.
     */
    [[nodiscard]] bool Records(
      const std::size_t index
    ) const noexcept
    {
      return index < mRecordUntil || mChecked != nullptr;
    }
    /**
     * After control `index` was drawn. `block` is the control's block id, `changed` the frame it last changed.
     */
    void Visited(std::size_t index, std::uint32_t& block, std::uint32_t changed, bool keepable, UiKeptClient& client);
    void End(UiKeptClient& client);
    /**
     * The frame Begin was given.
     */
    [[nodiscard]] std::uint32_t Frame() const noexcept
    {
      return mFrame;
    }
    void Clear();

    [[nodiscard]] std::size_t BlockCount() const noexcept
    {
      return mBlocks.size();
    }
    /**
     * Verify mode: controls whose drawing equalled their block's since Begin.
     */
    [[nodiscard]] std::uint32_t Compared() const noexcept
    {
      return mCompared;
    }
    /**
     * Blocks that did not match their controls (`verify`).
     */
    [[nodiscard]] std::uint32_t Mismatches() const noexcept
    {
      return mMismatches;
    }

  private:
    void Mismatched();
    void EndCheck(UiKeptClient& client);

    struct Block
    {
      std::size_t begin = 0u;
      std::size_t end = 0u;
      std::size_t controls = 0u;
      std::uint32_t id = 0u;
      std::unique_ptr<UiKeptContent> content;
    };
    static void Release(Block& block);
    void Close();

    UiKeptKey mKey{};
    std::vector<Block> mBlocks; // of the last pass, by `begin`
    std::vector<Block> mNew;    // of this one
    std::size_t mCursor = 0u;   // the next of mBlocks
    Block mOpen;
    std::size_t mRecordUntil = 0u; // controls before this are recorded into new blocks
    std::uint32_t mFrame = 0u;
    std::uint32_t mKeySince = 0u;
    std::uint32_t mBuiltFrame = 0u;
    bool mBuilt = false;
    bool mLoose = false; // a settled control was visited outside a block
    bool mVerify = false;
    const UiKeptContent* mChecked = nullptr;
    std::size_t mCheckedAt = 0u;
    std::size_t mCheckedEnd = 0u;
    std::uint32_t mCheckedId = 0u;
    std::uint32_t mMismatches = 0u;
    std::uint32_t mCompared = 0u;
  };

  /**
   * The frame count starts here, so a control that never changed (0) is settled in the first frame.
   */
  inline constexpr std::uint32_t kUiKeptFirstFrame = UiKeptPlan::kSettledFrames;

  /**
   * Interface frames counted so far; what CMauiControl::LookChanged notes.
   */
  extern std::uint32_t gUiKeptFrame;

  /**
   * A control of block `id` changed; ids of blocks gone since are ignored or cost another block one rebuild.
   */
  void UI_KeptBlockStale(std::uint32_t id) noexcept;

  /**
   * Something every block depends on changed (a clip, a texture atlas started over).
   */
  void UI_KeptBlocksStale() noexcept;
  [[nodiscard]] std::uint32_t UI_KeptEpoch() noexcept;
} // namespace moho
