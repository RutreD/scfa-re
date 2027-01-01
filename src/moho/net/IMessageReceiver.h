// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

#include "CMessage.h"
#include "scfa/core/containers/DList.h"

namespace moho
{
  class IMessageReceiver;
  struct SMsgReceiverLinkage;

  /**
   * Routes each message to the receiver registered for its type byte.
   *
   * Not polymorphic and with no bases, so the linkage ring is a member. It is a
   * `scfa::DList`, and its empty `noncopyable` keeps the connection's own
   * `DListItem` base from sharing its address.
   */
  class CMessageDispatcher
  {
  public:
    /**
     * Initializes receiver-linkage sentinel and clears 256-byte receiver table.
     */
    CMessageDispatcher();

    /**
     * Unlinks and deletes all receiver linkages owned by this dispatcher.
     */
    ~CMessageDispatcher();

    /**
     * @param lower
     * @param upper
     * @param rec
     */
    void PushReceiver(unsigned int lower, unsigned int upper, IMessageReceiver* rec);

    /**
     * @param linkage
     */
    void RemoveLinkage(SMsgReceiverLinkage* linkage);

    /**
     * Finds and removes one range receiver linkage matching `(lower, upper, rec)`.
     */
    void RemoveReceiver(unsigned int lower, unsigned int upper, IMessageReceiver* rec);

    /**
     * Added in our engine implementation: removes that linkage when it is there, and says whether it was.
     */
    bool DropReceiver(unsigned int lower, unsigned int upper, IMessageReceiver* rec);

    /**
     * @param msg
     * @return
     */
    bool Dispatch(CMessage* msg);

  public:
    /**
     * Every linkage pushed onto this dispatcher, oldest first.
     */
    scfa::DList<SMsgReceiverLinkage, CMessageDispatcher> mLinkages;
    /**
     * The receiver currently answering each message type.
     */
    IMessageReceiver* mReceivers[256];
  };

  /**
   * RTTI lists no base under `IMessageReceiver`, so the ring is a
   * member: the linkages that route messages to this receiver.
   */
  class IMessageReceiver
  {
  public:
    /**
     * Installs the interface vtable and self-links the linkage ring.
     */
    IMessageReceiver();

    virtual void ReceiveMessage(CMessage* message, CMessageDispatcher* dispatcher) = 0;

    /**
     * Removes all attached dispatch linkages registered under this receiver.
     */
    ~IMessageReceiver();

    /**
     * Added in our engine implementation: the body of `~IMessageReceiver`, which calls it, under a name. Removes every
     * linkage still routing to this receiver, through the dispatcher that owns it.
     */
    void RemoveAllLinkages();

  public:
    scfa::DList<SMsgReceiverLinkage, IMessageReceiver> mLinkages;
  };

  /**
   * One `[mLower, mUpper)` message-type range routed to `mReceiver`, linked
   * into both the dispatcher's ring (first base) and the receiver's
   * ring (second base).
   *
   * No vtable: neither the out-of-line ctor nor the one inlined in
   * `PushReceiver` stores a vptr. Both bases are `scfa::DListItem`s and each
   * carries a `noncopyable`.
   */
  struct SMsgReceiverLinkage :
    scfa::DListItem<SMsgReceiverLinkage, CMessageDispatcher>,
    scfa::DListItem<SMsgReceiverLinkage, IMessageReceiver>
  {
    using DispatcherLink = scfa::DListItem<SMsgReceiverLinkage, CMessageDispatcher>;
    using ReceiverLink = scfa::DListItem<SMsgReceiverLinkage, IMessageReceiver>;

    /**
     * @param lower
     * @param upper
     * @param rec
     * @param dispatcher
     */
    SMsgReceiverLinkage(unsigned int lower, unsigned int upper, IMessageReceiver* rec, CMessageDispatcher* dispatcher);

    /**
     * The two base destructors, the receiver link first. Both copies are reached from nowhere; `RemoveLinkage`
     * and `~CMessageDispatcher` inline it.
     */
    ~SMsgReceiverLinkage() = default;

    unsigned int mLower;
    unsigned int mUpper;
    IMessageReceiver* mReceiver;
    CMessageDispatcher* mDispatcher;
  };
} // namespace moho
