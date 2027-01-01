// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "online/SeatMeeting.h"

#include <algorithm>
#include <chrono>
#include <utility>

#include "online/HostReach.h"
#include "online/PortMapping.h"

// Added in our engine implementation: see SeatMeeting.h.

namespace scfa::online
{
  std::vector<remote::net::SEndpoint> MeetingEndpoints(
    const std::vector<std::string>& texts,
    const bool ownNetwork
  )
  {
    std::vector<remote::net::SEndpoint> out;
    for (const std::string& text : texts) {
      remote::net::SEndpoint at;
      if (!remote::net::ParseEndpoint(text, at) || at.port < 1024u || std::ranges::find(out, at) != out.end()) {
        continue;
      }
      const EAddressKind kind = ClassifyAddress(remote::net::AddressText(at.address));
      if (kind == EAddressKind::Public || kind == EAddressKind::Ipv6 || (ownNetwork && kind == EAddressKind::Private)) {
        out.push_back(at);
      }
    }
    return out;
  }

  std::unique_ptr<SeatMeeting> SeatMeeting::Start(
    const std::vector<std::string>& stunNames,
    const std::vector<std::string>& host,
    Claim claim
  )
  {
    std::unique_ptr<SeatMeeting> meeting(new SeatMeeting());
    meeting->mClaim = std::move(claim);
    meeting->TakeHost(host);
    meeting->mThread = std::thread([raw = meeting.get(), stunNames] {
      raw->Run(stunNames);
    });
    return meeting;
  }

  SeatMeeting::~SeatMeeting()
  {
    Finish();
    if (mThread.joinable()) {
      mThread.join();
    }
  }

  void SeatMeeting::Finish()
  {
    {
      const std::lock_guard<std::mutex> lock(mLock);
      mStop.store(true);
    }
    mChanged.notify_all();
  }

  std::vector<remote::net::SEndpoint> SeatMeeting::StunServers() const
  {
    const std::lock_guard<std::mutex> lock(mLock);
    return mStunServers;
  }

  std::vector<remote::net::SEndpoint> SeatMeeting::Host() const
  {
    const std::lock_guard<std::mutex> lock(mLock);
    return mHost;
  }

  void SeatMeeting::SetOutside(
    const std::vector<remote::net::SEndpoint>& outside
  )
  {
    {
      const std::lock_guard<std::mutex> lock(mLock);
      if (outside == mOutside) {
        return;
      }
      mOutside = outside;
    }
    mChanged.notify_all();
  }

  void SeatMeeting::TakeHost(
    const std::vector<std::string>& host
  )
  {
    std::vector<remote::net::SEndpoint> at = MeetingEndpoints(host, true);
    const std::lock_guard<std::mutex> lock(mLock);
    mHost = std::move(at);
  }

  void SeatMeeting::Run(
    const std::vector<std::string>& stunNames
  )
  {
    std::vector<remote::net::SEndpoint> servers;
    for (const auto& found : LookUpAll(stunNames, std::chrono::milliseconds(3000), &mStop)) {
      if (found && *found) {
        servers.insert(servers.end(), (*found)->begin(), (*found)->end());
      }
    }
    std::unique_lock<std::mutex> lock(mLock);
    mStunServers = std::move(servers);
    std::vector<remote::net::SEndpoint> told;
    while (!mStop.load()) {
      // An outside address not told yet goes out at once; after that the claim is repeated, which tells the host that
      // this player still waits and brings an address its server learned meanwhile.
      mChanged.wait_for(lock, kClaimEvery, [this, &told] {
        return mStop.load() || mOutside != told;
      });
      if (mStop.load()) {
        return;
      }
      told = mOutside;
      std::vector<std::string> texts;
      for (const remote::net::SEndpoint& at : told) {
        texts.push_back(at.Text());
      }
      lock.unlock();
      if (const auto host = mClaim(texts)) {
        TakeHost(*host);
      }
      lock.lock();
    }
  }
} // namespace scfa::online
