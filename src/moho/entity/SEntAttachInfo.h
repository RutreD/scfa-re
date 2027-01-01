// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/misc/WeakPtr.h"
#include "moho/render/camera/VTransform.h"

namespace scfa
{
  class RType;
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class Entity;

  /**
   * Stores current parent-attach linkage and local attach transform.
   *
   * - the first member is a `WeakPtr<Entity>` intrusive link: the owner slot
   *   stores an encoded pointer to the owner's weak-link head slot, the second
   *   word links this node into the owner's weak chain.
   * - the transform is one `VTransform`: the serializer moves it through
   *   `VTransform`'s RType.
   */
  struct SEntAttachInfo
  {
    inline static scfa::RType* sType = nullptr;

    WeakPtr<Entity> mAttachTargetWeak;

    std::int32_t mParentBoneIndex;
    std::int32_t mChildBoneIndex;
    VTransform mRelativeTransform;

    /**
     * Detached: no target, both bones -1, identity relative transform. Inlined
     * wherever an attach info is embedded.
     */
    SEntAttachInfo() noexcept
      : mParentBoneIndex(-1)
      , mChildBoneIndex(-1)
    {}

    /**
     * Links to `parent`'s weak chain (`parent ? parent + 4 : 0`, push-front), stores both bone indices and copies
     * `relativeTransform`.
     */
    SEntAttachInfo(
      Entity* parent,
      std::int32_t childBoneIndex,
      std::int32_t parentBoneIndex,
      const VTransform& relativeTransform
    ) noexcept;

    [[nodiscard]] WeakPtr<Entity>& TargetWeakLink() noexcept
    {
      return mAttachTargetWeak;
    }

    [[nodiscard]] const WeakPtr<Entity>& TargetWeakLink() const noexcept
    {
      return mAttachTargetWeak;
    }

    [[nodiscard]] bool HasAttachTarget() const noexcept
    {
      return TargetWeakLink().HasValue();
    }

    /**
     * Defined in Entity.h, where `Entity` is complete: decoding the weak link
     * is the downcast from the entity's `WeakObject`.
     */
    [[nodiscard]] Entity* GetAttachTargetEntity() const noexcept;

    /**
     * Deserializes weak-parent linkage, bone indices, and relative attach transform payload.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Serializes weak-parent linkage, bone indices, and relative attach transform payload.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };
} // namespace moho
