// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

namespace moho
{
  struct WeakPtrNode;

  /**
   * The head of the chain of `WeakPtr`s aimed at an object. A class that can be
   * weakly referenced derives from this; `WeakPtr<T>` casts to it to find the
   * chain, and each node's `ownerLinkSlot` holds the address of this head.
   *
   * The chain is typed by `WeakPtrNode`, the data half every `WeakPtr<T>`
   * shares, and the slot by `WeakObject*` (type-safe node/owner typing after
   * 4z0t's `Rescfa::WeakObject`, FA-Binary-Patches). Unlike his CRTP
   * `WeakObject<T>`, this stays one non-template class: nodes hold the address
   * of a `WeakObject` sub-object, so a derived type references itself through
   * a base's head (`WeakPtr<Unit>` and `WeakPtr<IUnit>` share `IUnit`'s), and
   * an owner may carry several (`Unit`, `UserUnit`) or keep one as a member
   * (`UserArmy::mWeakRefs`).
   */
  class WeakObject
  {
  public:
    /**
     * Drops every weak reference still aimed at this object, blanking each node's owner slot and forward link as it
     * leaves the chain.
     */
    void DetachAllWeakReferences() noexcept;

    /**
     * Drops every weak reference still aimed at the object (`DetachAllWeakReferences`). Every owner runs the drain
     * where the compiler destroys a base or a member, after the owner's own body and after every member declared later.
     */
    ~WeakObject() noexcept;

    /**
     * The first `WeakPtr` aimed at this object, or null. Every node on the
     * chain holds this object's address in its `ownerLinkSlot`.
     */
    WeakPtrNode* weakLinkHead_;
  };

  static_assert(sizeof(WeakObject) == sizeof(void*), "WeakObject must be one pointer");
  /**
   * `WeakPtr` uses the object's address as its chain-head slot.
   */
  static_assert(offsetof(WeakObject, weakLinkHead_) == 0, "WeakObject::weakLinkHead_ must lead the object");
} // namespace moho

// The chain's nodes are `WeakPtr`s, and `DetachAllWeakReferences` is defined
// with them.
#include "moho/misc/WeakPtr.h"
