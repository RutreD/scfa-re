// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

#include "moho/misc/WeakObject.h"
#include "moho/misc/WeakPtr.h"

namespace scfa
{
  class RType;
}

namespace moho
{
  /**
   * One-to-one counterpart of `moho::Listener<TEvent>` (moho/misc/Listener.h).
   *
   * Where `Listener<TEvent>` links into a ring shared by many listeners, a
   * `ManyToOneListener<TEvent>` is the single sink a `ManyToOneBroadcaster<TEvent>`
   * points at: the listener owns a weak-link chain head and the broadcaster is
   * one node in it, so the broadcaster observes the listener's lifetime rather
   * than owning it.
   *
   * The layout is a vptr and `WeakObject::weakLinkHead_`.
   *
   * This used to be three separate explicit specializations - one per event in
   * `EProjectileImpactEvent.h`, `ECollisionBeamEvent.h` and
   * `CAcquireTargetTask.h` - whose bodies were identical apart from the name of
   * the slot-0 virtual (`OnEvent` in one, `HandleCollisionBeamListenerState` in
   * another, for the same one-int-argument dispatch). One template emits both.
   */
  template <class TEvent>
  class ManyToOneListener : public WeakObject
  {
  public:
    inline static scfa::RType* sType = nullptr;

    /**
     * Starts the listener with an empty weak-link chain, so a broadcaster that
     * binds before any other node does becomes the head.
     */
    ManyToOneListener() noexcept
      : WeakObject()
    {
      weakLinkHead_ = nullptr;
    }

    virtual int OnEvent(TEvent event) = 0;
  };

  /**
   * The broadcaster half: one intrusive weak node aimed at the single
   * `ManyToOneListener<TEvent>` currently bound, or at nothing.
   *
   * RTTI declares it a base rather than a member of both owners -
   * `moho::Projectile` and `moho::CollisionBeamEntity`. Both are modelled as a
   * member here.
   *
   * The node itself is `WeakPtr<ManyToOneListener<TEvent>>` - the same
   * `{ownerLinkSlot, nextInOwner}` pair, the same head-insert on bind,
   * the same chain-walk on unbind, and the same `slot - kOwnerLinkOffset` decode
   * back to the owner. Three hand-written copies of those fields - a
   * `void* ownerLinkSlot` / `void* nextInOwner` pair plus an open-coded
   * `GetListener` in each of `ECollisionBeamEvent.h` and
   * `ProjectileStartupRegistrations.h`, and a `reinterpret_cast<WeakPtr<void>&>`
   * reach-in named `BindManyToOneListener` in `CAiAttackerImpl.cpp` - were
   * collapsed into this template on 2026-09-21.
   */
  template <class TEvent>
  class ManyToOneBroadcaster
  {
  public:
    inline static scfa::RType* sType = nullptr;

    /**
     * `ownerLinkSlot`, then `nextInOwner`. Null slot = unbound.
     */
    WeakPtr<ManyToOneListener<TEvent>> mListener;

    /**
     * Binds this broadcaster to `listener`, or unbinds it when `listener` is null. On the name: the body dispatches no
     * event, so `BroadcastEvent` is at best a badly chosen one.
     */
    void SetListener(
      ManyToOneListener<TEvent>* const listener
    ) noexcept
    {
      mListener.Set(listener);
    }

    /**
     * The intrusive link -> owner decode, i.e. `WeakPtr<T>::GetObjectPtr()`: `ownerLinkSlot` points at the bound
     * listener's `weakLinkHead_`, so the listener is that slot minus the member's offset.
     */
    [[nodiscard]] ManyToOneListener<TEvent>* GetListener() const noexcept
    {
      return mListener.GetObjectPtr();
    }
  };
} // namespace moho
