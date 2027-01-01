// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "Angle.h"
#include "platform/Platform.h"
#include "legacy/containers/String.h"
#include <cstdint>
#include <cmath>

#include "Vector3f.h"

// --- Feature switches ---
// SSE2 is the baseline of both x86 targets (/arch:SSE2 on x86). Elsewhere (ARM64) the scalar
// kernels below run: the same IEEE multiplies and adds in the same order per lane, so the same
// bits, which the compiler vectorizes itself.
// GUARDED(sim-parity):
// https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/simd.md#intrinsics-beside-the-owner
#ifndef MOHO_USE_SSE2
#if SCFA_ARCH_X86 || SCFA_ARCH_X64
#define MOHO_USE_SSE2 1
#else
#define MOHO_USE_SSE2 0
#endif
#endif

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  /**
   * 4D vector (also used as a SIMD row).
   *
   * Binary-layout note: This type is stored inline in ABI-facing engine objects
   * (for example Entity). Keep default x86-style 4-byte alignment to preserve
   * offsets.
   */
  struct Vector4f
  {
    float x{}, y{}, z{}, w{};

    Vector4f() noexcept = default;
    Vector4f(const Vector4f&) noexcept = default;

    /**
     * float,float,float,float
     *
     * Initializes all four scalar lanes in-order.
     */
    Vector4f(float xValue, float yValue, float zValue, float wValue) noexcept;

    /**
     * Returns one scalar lane by unchecked index.
     */
    [[nodiscard]] float operator[](std::uint32_t index) const noexcept;

    /**
     * Returns x lane.
     */
    [[nodiscard]] float X() const noexcept;

    /**
     * Returns y lane.
     */
    [[nodiscard]] float Y() const noexcept;

    /**
     * Returns z lane.
     */
    [[nodiscard]] float Z() const noexcept;

    /**
     * Copies all four scalar lanes from rhs.
     */
    Vector4f& operator=(const Vector4f& rhs) noexcept;

    /**
     * Multiplies all scalar lanes by one uniform scalar.
     */
    Vector4f& operator*=(float scalar) noexcept;

    /**
     * Reads `x`, `y`, `z`, `w`. Inlined into
     * `scfa::SerSaveLoadHelper<Vector4f>::Deserialize`.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Writes `x`, `y`, `z`, `w`. Inlined into
     * `scfa::SerSaveLoadHelper<Vector4f>::Serialize`.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

#if MOHO_USE_SSE2 // math/simd#intrinsics-beside-the-owner
    // Unaligned load/store keeps ABI alignment at 4 bytes.
    MOHO_FORCEINLINE __m128 load() const
    {
      return _mm_loadu_ps(&x);
    }
    MOHO_FORCEINLINE void store(
      __m128 v
    )
    {
      _mm_storeu_ps(&x, v);
    }

    /**
     * Compile-time splat: Lane is template immediate -> valid for _mm_shuffle_ps.
     */
    template <int Lane>
    static MOHO_FORCEINLINE __m128 splat(
      __m128 v
    )
    {
      static_assert(Lane >= 0 && Lane <= 3, "Lane out of range");
      return _mm_shuffle_ps(v, v, _MM_SHUFFLE(Lane, Lane, Lane, Lane));
    }

    /**
     * Runtime splat wrapper: dispatches to compile-time variants (keeps imm8 constant).
     */
    static MOHO_FORCEINLINE __m128 splat_lane(
      __m128 v,
      int i
    )
    {
      switch (i & 3) {
      case 0:
        return splat<0>(v);
      case 1:
        return splat<1>(v);
      case 2:
        return splat<2>(v);
      default:
        return splat<3>(v);
      }
    }
#endif
  };

  static_assert(sizeof(Vector4f) == 0x10, "Vector4f size must be 0x10");
  static_assert(alignof(Vector4f) == 0x4, "Vector4f alignment must be 4");

  /**
   * Formats one `Vector4f` lane set as `x=%f,y=%f,z=%f,w=%f`.
   */
  [[nodiscard]] fa::string ToString(const Vector4f& value);
} // namespace moho
