// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>

#include "scfa/core/algorithms/SHA256.h"

namespace scfa
{
  class Stream;
}

/**
 * Added in our engine implementation (issue #1488): what a match really recorded, told by its bytes. A file's name and
 * times say nothing about what stands in it later: another game of the same player writes its replay over the same
 * file. So whoever records a match keeps the seal of what it wrote, and a copy is that match's only when its bytes
 * have the seal.
 */
namespace moho
{
  struct SReplaySeal
  {
    std::uint64_t bytes = 0;
    scfa::SHA256::Digest digest{};

    [[nodiscard]] bool operator==(const SReplaySeal&) const = default;
  };

  /**
   * The seal of what went through so far.
   */
  class CReplaySealer
  {
  public:
    void Add(const void* data, std::size_t size) noexcept;
    [[nodiscard]] SReplaySeal Seal() const noexcept;

  private:
    scfa::SHA256 mHash;
    std::uint64_t mBytes = 0;
  };

  /**
   * Hears once what became of a recording: its seal when its writer closed it, none when it refused a write.
   */
  using ReplayEnd = std::function<void(const std::optional<SReplaySeal>& seal)>;

  /**
   * `sink`, sealed as it is written. One that refuses a write is given up, and what is written later goes nowhere:
   * nothing is thrown at whoever records. `where` names it in the log.
   */
  [[nodiscard]] std::unique_ptr<scfa::Stream>
  REPLAY_SealRecording(std::unique_ptr<scfa::Stream> sink, std::string where, ReplayEnd end);

  /**
   * The same for a program that records for another one: `sealFile` always has the seal of what is in the recording so
   * far, as the other one may end this program at any time. There is no such file once the recording is given up.
   */
  [[nodiscard]] std::unique_ptr<scfa::Stream>
  REPLAY_SealRecording(std::unique_ptr<scfa::Stream> sink, std::string where, std::filesystem::path sealFile);

  /**
   * What such a file says; none when there is no whole one.
   */
  [[nodiscard]] std::optional<SReplaySeal> REPLAY_ReadSeal(const std::filesystem::path& sealFile);

  /**
   * Copies as many bytes as `seal` has, read once. False when they aren't the sealed ones, or one can't be read or
   * written: then `to` holds no replay.
   */
  [[nodiscard]] bool REPLAY_CopySealed(std::istream& from, std::ostream& to, const SReplaySeal& seal);
} // namespace moho
