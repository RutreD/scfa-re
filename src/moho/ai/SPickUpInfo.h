// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

#include "scfa/core/reflection/Reflection.h"
#include "moho/misc/WeakPtr.h"

namespace scfa
{
  class RRef;
  class RType;
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class Unit;

  /**
   * Unit pickup candidate entry used by transport-load task selection.
   */
  struct SPickUpInfo
  {
    static scfa::RType* sType;

    SPickUpInfo() noexcept = default;

    /**
     * Links `mUnit` at the head of `unit`'s weak chain (`unit + 4`, or a null
     * slot for a null unit) and stores the squared distance.
     */
    SPickUpInfo(Unit* unit, float distanceSquared) noexcept;

    SPickUpInfo(const SPickUpInfo&) noexcept = default;

    SPickUpInfo& operator=(const SPickUpInfo&) noexcept = default;

    ~SPickUpInfo() = default;

    /**
     * Deserializes one pickup entry by reading weak-unit lane then distance.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Serializes one pickup entry by writing weak-unit lane then distance.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Out of line: decoding the weak link is the cast from the unit's
     * `WeakObject`, which needs `Unit` complete.
     */
    [[nodiscard]] Unit* GetUnit() const noexcept;

    WeakPtr<Unit> mUnit;
    float mDistanceSq = 0.0f;
  };
} // namespace moho

namespace scfa
{
} // namespace scfa
