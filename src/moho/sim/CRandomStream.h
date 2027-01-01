// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/sim/CMersenneTwister.h"

namespace scfa
{
  struct MD5Context;
  class RType;
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  /**
   * Reflection type init for `CRandomStream` (`sizeof = 0x9CC`).
   */
  class CRandomStream
  {
  public:
    static scfa::RType* sType;

    /**
     * MT19937 reference seed the default constructor uses (0x1571).
     */
    static constexpr std::uint32_t kDefaultSeed = 5489u;

    /**
     * Seeds the embedded twister with `kDefaultSeed` and clears the cached
     * gaussian sample state.
     */
    CRandomStream() noexcept;

    /**
     * Seeds the embedded twister state and clears cached gaussian sample state.
     */
    explicit CRandomStream(std::uint32_t seed) noexcept;

    CMersenneTwister twister; // mTwister
    float marsagliaPair;      // mMarsagliaPair
    bool hasMarsagliaPair;    // mHasMarsagliaPair

    /**
     * Returns one uniform random sample in [0,1) from the embedded twister.
     */
    float FRand() noexcept;

    /**
     * Returns one uniform random sample in [lower, upper) from the embedded twister.
     */
    float FRand(float lower, float upper) noexcept;

    /**
     * Hashes twister state words plus gaussian-cache lanes into MD5.
     */
    void Checksum(scfa::MD5Context& md5) const;

    /**
     * Generates a standard-normal random value using Marsaglia polar method
     * with one-value cache in `marsagliaPair/hasMarsagliaPair`.
     */
    float FRandGaussian() noexcept;

    /**
     * Deserializes the embedded MT state, cached gaussian sample, and cache flag.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Serializes the embedded MT state, cached gaussian sample, and cache flag.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };
} // namespace moho
