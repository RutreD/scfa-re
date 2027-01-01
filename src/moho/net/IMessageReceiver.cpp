// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "IMessageReceiver.h"

#include <algorithm>
#include <cstddef>
#include <new>

#include "scfa/core/utils/Global.h"

using namespace moho;

/**
 * Initializes receiver-linkage sentinel and clears 256-byte receiver table.
 */
CMessageDispatcher::CMessageDispatcher()
{
  std::fill_n(mReceivers, std::size(mReceivers), nullptr);
}

/**
 * Deletes all receiver linkages owned by this dispatcher. The trailing unlink
 * is `mLinkages`' destructor.
 */
CMessageDispatcher::~CMessageDispatcher()
{
  while (!mLinkages.empty()) {
    delete mLinkages.mNext->Get();
  }
}

void CMessageDispatcher::PushReceiver(
  const unsigned int lower,
  const unsigned int upper,
  IMessageReceiver* rec
)
{
  auto* const linkage = new SMsgReceiverLinkage{lower, upper, rec, this};

  mLinkages.push_back(linkage);
  rec->mLinkages.push_back(linkage);

  if (lower < upper) {
    std::fill_n(&mReceivers[lower], upper - lower, rec);
  }
}

/**
 * Finds and removes one range receiver linkage matching `(lower, upper, rec)`, which must be there.
 */
void CMessageDispatcher::RemoveReceiver(
  const unsigned int lower,
  const unsigned int upper,
  IMessageReceiver* rec
)
{
  if (!DropReceiver(lower, upper, rec)) {
    scfa::HandleAssertFailure("invariant broken: Reached the supposably unreachable.", 241, __FILE__);
  }
}

/**
 * Added in our engine implementation: the same for a linkage that may not be there; says whether it was.
 */
bool CMessageDispatcher::DropReceiver(
  const unsigned int lower,
  const unsigned int upper,
  IMessageReceiver* rec
)
{
  for (SMsgReceiverLinkage* const linkage : mLinkages) {
    if (linkage->mLower == lower && linkage->mUpper == upper && linkage->mReceiver == rec) {
      RemoveLinkage(linkage);
      return true;
    }
  }
  return false;
}

/**
 * Hands each message type this linkage answered to the newest linkage pushed after it that also covers the type, or to
 * nobody, then deletes it. The scan starts at the linkage's own successor, so older linkages never win a slot back.
 */
void CMessageDispatcher::RemoveLinkage(
  SMsgReceiverLinkage* linkage
)
{
  using LinkageList = decltype(mLinkages);
  const LinkageList::iterator later{static_cast<SMsgReceiverLinkage::DispatcherLink*>(linkage)->mNext, &mLinkages};

  for (unsigned val = linkage->mLower; val < linkage->mUpper; ++val) {
    auto& receiverSlot = mReceivers[val];
    if (receiverSlot != linkage->mReceiver) {
      continue;
    }

    receiverSlot = nullptr;
    for (auto it = later; it != mLinkages.end(); ++it) {
      if (it->mLower <= val && val < it->mUpper) {
        receiverSlot = it->mReceiver;
      }
    }
  }

  delete linkage;
}

bool CMessageDispatcher::Dispatch(
  CMessage* msg
)
{
  const uint8_t idx = *msg->mBuff.start_;

  IMessageReceiver* rec = mReceivers[idx];
  if (!rec) {
    return false;
  }

  rec->ReceiveMessage(msg, this);
  return true;
}

/**
 * Installs the interface vtable; `mLinkages`' constructor self-links the ring.
 */
IMessageReceiver::IMessageReceiver() = default;

/**
 * Removes every linkage still routing to this receiver, through the dispatcher
 * that owns it. The trailing unlink is `mLinkages`' destructor.
 */
IMessageReceiver::~IMessageReceiver()
{
  RemoveAllLinkages();
}

/**
 * Added in our engine implementation: `~IMessageReceiver`'s loop, under a name.
 */
void IMessageReceiver::RemoveAllLinkages()
{
  while (!mLinkages.empty()) {
    SMsgReceiverLinkage* const linkage = mLinkages.mNext->Get();
    linkage->mDispatcher->RemoveLinkage(linkage);
  }
}

SMsgReceiverLinkage::SMsgReceiverLinkage(
  const unsigned int lower,
  const unsigned int upper,
  IMessageReceiver* rec,
  CMessageDispatcher* dispatcher
)
  : mLower(lower)
  , mUpper(upper)
  , mReceiver(rec)
  , mDispatcher(dispatcher)
{}
