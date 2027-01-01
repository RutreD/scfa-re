// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/DList.h"
#include "moho/misc/Listener.h"

namespace scfa
{
  class RType;
}

namespace moho
{
  enum EAiAttackerEvent : std::int32_t;
  enum ECommandEvent : int;
  enum EFormationdStatus : std::int32_t;
  enum EUnitCommandQueueStatus : int;
  struct SDiskWatchEvent;
  struct SNavPath;

  /**
   * The publishing side of `Listener<TEvent>`: a ring of subscribed
   * listeners, notified in ring order by `BroadcastEvent`.
   *
   * The ring head is a member, not a `scfa::DList` base.
   */
  template <class TEvent>
  class Broadcaster
  {
  public:
    using listener_type = Listener<TEvent>;

    /**
     * Moves `listener` to the back of this broadcaster's ring, unlinking it
     * from any ring it is on first.
     */
    void AddListener(
      listener_type* const listener
    ) noexcept
    {
      mListeners.push_back(listener);
    }

    /**
     * A listener may unlink or relink itself from inside its callback, so the ring is not walked in place: the whole
     * ring moves onto a local head, and each listener goes back onto this ring *before* it is told the event.
     */
    void BroadcastEvent(
      TEvent event
    )
    {
      scfa::DList<listener_type> pending;
      mListeners.move_nodes_to(pending);

      while (!pending.empty()) {
        listener_type* const listener = pending.pop_front();
        mListeners.push_back(listener);
        listener->OnEvent(event);
      }
    }

    /**
     * Cached reflection descriptor for this instantiation.
     */
    inline static scfa::RType* sType = nullptr;

    scfa::DList<listener_type> mListeners;
  };

  /**
   * Initializes/preregisters reflection type metadata for the
   * `Broadcaster< EUnitCommandQueueStatus >` event-link family.
   */
  scfa::RType* register_Broadcaster_EUnitCommandQueueStatus_RType();

  /**
   * Initializes/preregisters reflection type metadata for the
   * `Listener< EUnitCommandQueueStatus >` event-link family.
   */
  scfa::RType* register_Listener_EUnitCommandQueueStatus_RType();

  /**
   * Initializes/preregisters reflection type metadata for the
   * `Broadcaster< ECommandEvent >` event-link family.
   */
  scfa::RType* register_Broadcaster_ECommandEvent_RType();

  /**
   * Initializes/preregisters reflection type metadata for the
   * `Listener< ECommandEvent >` event-link family.
   */
  scfa::RType* register_Listener_ECommandEvent_RType();

  /**
   * Runs broadcaster command-event type registration.
   */
  void register_Broadcaster_ECommandEvent_RTypeStartup();

} // namespace moho
