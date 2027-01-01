// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_SettledShaders`): most of a shader's constants are switches that keep the
// value 0 or 1 for a whole game, and what they turn off stays in its code all the same. A shader whose switches have
// settled is compiled once more with those values written into it, on a worker thread. A draw takes that version only
// while its constants hold exactly those values, and the shader as it was written otherwise, so both draw the same.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scfa::gal::effects
{
  /**
   * A scalar or vector constant that a compiled shader reads.
   */
  struct ConstantVector
  {
    enum class Kind : std::uint8_t
    {
      Float,
      Uint,
      Int,
      Bool,
    };

    std::string name;
    std::uint32_t offset = 0; // bytes from the start of its buffer
    std::uint32_t columns = 1;
    Kind kind = Kind::Float;
  };

  /**
   * One component of a constant and the bits it has kept.
   */
  struct SettledScalar
  {
    std::uint32_t vector = 0; // index into the shader's ConstantVectors
    std::uint32_t column = 0;
    std::uint32_t word = 0; // its place in the buffer, in 32-bit words
    std::uint32_t bits = 0;

    [[nodiscard]] bool operator==(const SettledScalar&) const noexcept = default;
  };

  /**
   * `hlsl` with the settled components written into it. A constant keeps its place in the buffer under another name,
   * and a global of its old name holds what is known of it. `buffer` names the cbuffer the constants are declared in,
   * empty for globals. Empty when the declaration of none of them is found.
   */
  [[nodiscard]] std::string WriteSettled(
    std::string_view hlsl,
    std::string_view buffer,
    std::span<const ConstantVector> vectors,
    std::span<const SettledScalar> settled
  );

  /**
   * Which of a shader's versions a draw's constants allow, and when another one is worth making. Used under the
   * device's lock.
   */
  class SettledChoice
  {
  public:
    static constexpr std::size_t kMostVersions = 12;     // each a compile and a pipeline, kept until the shader goes
    static constexpr std::uint32_t kFramesToSettle = 90; // frames drawn with the same values
    static constexpr std::uint32_t kFramesToGiveUp = 4U * kFramesToSettle; // the draws watched may have stopped
    static constexpr std::uint32_t kFramesBetween = 240; // from one look for a better version to the next
    static constexpr std::size_t kFewestScalars = 2;
    static constexpr std::size_t kWorthAnother = 4; // more settled than the version in use has

    void SetVectors(std::vector<ConstantVector> vectors);

    [[nodiscard]] bool HasVectors() const noexcept
    {
      return mVectors.has_value();
    }
    [[nodiscard]] std::span<const ConstantVector> Vectors() const noexcept
    {
      return mVectors.has_value() ? std::span<const ConstantVector>(*mVectors) : std::span<const ConstantVector>();
    }

    /**
     * The finished version with the most settled values whose values `constants` has, or -1.
     */
    [[nodiscard]] int Look(std::span<const std::uint8_t> constants, std::uint64_t frame);

    /**
     * A version the last looks found worth making, once; -1 when there is none.
     */
    [[nodiscard]] int TakeDue() noexcept
    {
      return std::exchange(mDue, -1);
    }

    void SetFinished(
      const std::size_t version
    ) noexcept
    {
      mVersions[version].finished = true;
    }

    [[nodiscard]] std::span<const SettledScalar> Scalars(
      const std::size_t version
    ) const noexcept
    {
      return mVersions[version].scalars;
    }

  private:
    struct Version
    {
      std::vector<SettledScalar> scalars;
      bool finished = false;
    };

    void Watch(std::span<const std::uint8_t> constants);

    std::optional<std::vector<ConstantVector>> mVectors;
    std::deque<Version> mVersions;
    std::vector<std::size_t> mOrder;     // the versions, the one with the most settled values first
    std::vector<SettledScalar> mWatched; // what no draw that got `mWatchedFor` has changed yet
    int mWatchedFor = -1;
    bool mTriedUnfitted = false; // the last look was for draws no version fits, and found nothing to write in
    int mDue = -1;
    std::uint64_t mWatchedFrom = 0; // the frame it began
    std::uint64_t mLastFrame = 0;
    std::uint64_t mNextWatch = 0;
    std::uint32_t mFrames = 0; // frames with such a draw; 0: nothing is watched
  };
} // namespace scfa::gal::effects
