// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "legacy/containers/HashMap.h"
#include "platform/NanSign.h"

namespace moho
{
  template <class T>
  [[nodiscard]] const T& Invalid();

  struct SOCellPos
  {
    static scfa::RType* sType;

    /**
     * Reads `x`, `z` as shorts. Inlined into
     * `scfa::SerSaveLoadHelper<SOCellPos>::Deserialize`.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Writes `x`, `z` as shorts. Inlined into
     * `scfa::SerSaveLoadHelper<SOCellPos>::Serialize`.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    int16_t x;
    int16_t z;
  };

  /**
   * Returns whether two cell-position lanes carry identical `(x, z)` values.
   */
  [[nodiscard]] bool operator==(const SOCellPos& lhs, const SOCellPos& rhs) noexcept;

  /**
   * Reinterprets one cell coordinate as the single 32-bit word the engine's hashed containers key on. The pathfinder's
   * node table hashes and orders cells by this packed value rather than field-by-field.
   */
  [[nodiscard]] inline std::uint32_t PackCellKey(
    const SOCellPos& cell
  ) noexcept
  {
    return static_cast<std::uint32_t>(static_cast<std::uint16_t>(cell.x)) |
      (static_cast<std::uint32_t>(static_cast<std::uint16_t>(cell.z)) << 16);
  }

  /**
   * Hashes one cell for `fa::hash_map`. Found by argument-dependent lookup,
   * which is how the container picks this up in place of the integral default.
   */
  [[nodiscard]] inline std::size_t hash_value(
    const SOCellPos& cell
  ) noexcept
  {
    return fa::hash_value(static_cast<std::int32_t>(PackCellKey(cell)));
  }

  /**
   * Owns reflected metadata for `SOCellPos`.
   */
  class SOCellPosTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Preregisters the `SOCellPos` RTTI descriptor with the reflection map.
     */
    SOCellPosTypeInfo();

    /**
     * Releases the reflected field and base vector storage. The vtable-slot body is identical to `scfa::RType`'s
     * teardown and is cited there (Reflection.h).
     */
    ~SOCellPosTypeInfo() override;

    /**
     * Returns the reflected type label for `SOCellPos`.
     */
    [[nodiscard]] const char* GetName() const override;

    /**
     * Sets the reflected size and finalizes the type.
     */
    void Init() override;
  };

  /**
   * Returns process-lifetime singleton invalid cell coordinates
   * (`x = z = 0x8000`).
   */
  template <>
  [[nodiscard]] const SOCellPos& Invalid<SOCellPos>();

  /**
   * Constructs the static `SOCellPosTypeInfo` instance, which preregisters it.
   */
  void register_SOCellPosTypeInfo();
} // namespace moho

// It holds whole numbers alone (platform/NanSign.h).
template <>
inline constexpr bool platform::kNoFloats<moho::SOCellPos> = true;
