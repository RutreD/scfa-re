// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "online/HostReach.h"

#include <algorithm>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include "remote/net/Handshake.h"
#include "remote/net/UdpSocket.h"

// Added in our engine implementation: see HostReach.h.

namespace scfa::online
{
  using remote::net::ParseStunBindingResponse;
  using remote::net::StunBindingRequest;
  using remote::net::StunTransactionId;

  std::vector<std::optional<FoundAddresses>> LookUpAll(
    const std::vector<std::string>& names,
    const std::chrono::milliseconds limit,
    const std::atomic<bool>* const stop,
    const StunLookup& lookup
  )
  {
    using Clock = std::chrono::steady_clock;
    // Each name is looked up on a thread of its own that this one doesn't wait for past its time or a stop: the
    // system's resolver can block for many seconds without a network, and the hosting game's stop waits for this.
    struct SLookups
    {
      std::mutex lock;
      std::condition_variable done;
      std::vector<std::optional<FoundAddresses>> found;
      std::size_t open = 0;
    };
    const auto lookups = std::make_shared<SLookups>();
    lookups->found.resize(names.size());
    lookups->open = names.size();
    for (std::size_t i = 0; i < names.size(); ++i) {
      std::thread([lookups, lookup, i, name = names[i]] {
        auto found = lookup(name);
        std::lock_guard<std::mutex> lock(lookups->lock);
        lookups->found[i] = std::move(found);
        --lookups->open;
        lookups->done.notify_all();
      }).detach();
    }
    const auto end = Clock::now() + limit;
    std::unique_lock<std::mutex> lock(lookups->lock);
    while (lookups->open > 0 && Clock::now() < end && (stop == nullptr || !stop->load())) {
      lookups->done.wait_for(lock, std::chrono::milliseconds(100));
    }
    return lookups->found;
  }

  std::vector<SStunAnswer> RunStunCheck(
    const std::vector<std::string>& servers,
    const std::chrono::milliseconds limit,
    const std::atomic<bool>* const stop,
    const StunLookup lookup
  )
  {
    using Clock = std::chrono::steady_clock;
    struct SAsk
    {
      remote::net::SEndpoint to;
      StunTransactionId id{};
      bool resolved = false;
    };
    std::vector<SStunAnswer> answers(servers.size());
    std::vector<SAsk> asks(servers.size());
    std::size_t waiting = 0;
    const auto deadline = Clock::now() + limit;
    const auto found = LookUpAll(servers, limit / 2, stop, lookup);
    for (std::size_t i = 0; i < servers.size(); ++i) {
      answers[i].server = servers[i];
      if (!found[i]) {
        answers[i].error = "the name lookup took too long";
        continue;
      }
      const auto& to = *found[i];
      if (!to) {
        answers[i].error = to.error();
        continue;
      }
      const auto v4 = std::ranges::find_if(*to, &remote::net::SEndpoint::IsIpv4);
      if (v4 == to->end()) {
        answers[i].error = "no IPv4 address";
        continue;
      }
      asks[i].to = *v4;
      if (!remote::net::FillRandom(asks[i].id.data(), asks[i].id.size())) {
        answers[i].error = "the system gave no random numbers";
        continue;
      }
      asks[i].resolved = true;
      ++waiting;
    }
    remote::net::CUdpSocket socket;
    if (waiting == 0) {
      return answers;
    }
    if (auto opened = socket.Open(remote::net::SEndpoint(0u, 0u)); !opened) {
      for (std::size_t i = 0; i < servers.size(); ++i) {
        if (asks[i].resolved) {
          answers[i].error = "no socket: " + opened.error();
        }
      }
      return answers;
    }
    auto nextSend = Clock::now();
    std::array<std::uint8_t, 1500> buffer{};
    while (waiting > 0 && Clock::now() < deadline && (stop == nullptr || !stop->load())) {
      if (Clock::now() >= nextSend) {
        for (std::size_t i = 0; i < servers.size(); ++i) {
          if (asks[i].resolved && !answers[i].answered) {
            const auto request = StunBindingRequest(asks[i].id);
            (void)socket.SendTo(request.data(), request.size(), asks[i].to);
          }
        }
        nextSend = Clock::now() + std::chrono::milliseconds(500);
      }
      socket.Wait(100);
      remote::net::SEndpoint from;
      for (int size = 0; (size = socket.ReceiveFrom(buffer.data(), buffer.size(), from)) >= 0;) {
        for (std::size_t i = 0; i < servers.size(); ++i) {
          if (!asks[i].resolved || answers[i].answered || !(from == asks[i].to)) {
            continue;
          }
          const auto mapped = ParseStunBindingResponse(
            std::span<const std::uint8_t>(buffer.data(), static_cast<std::size_t>(size)), asks[i].id
          );
          if (mapped) {
            answers[i].answered = true;
            answers[i].mapped = *mapped;
            --waiting;
          }
        }
      }
    }
    for (std::size_t i = 0; i < servers.size(); ++i) {
      if (asks[i].resolved && !answers[i].answered) {
        answers[i].error = "no answer";
      }
    }
    return answers;
  }

  SHostReach DecideHostReach(
    const std::uint16_t port,
    const std::string& publicHost,
    const bool mappingOn,
    const SPortMappingResult& mapping,
    const std::vector<SStunAnswer>& stun
  )
  {
    SHostReach out;
    out.port = port;

    // The outside address the STUN servers report, when they agree and it is a public one.
    std::string seen;
    bool disagree = false;
    bool sawRouters = false; // one of them saw the router's own outside address
    for (const SStunAnswer& answer : stun) {
      if (!answer.answered || ClassifyAddress(answer.mapped.host) != EAddressKind::Public) {
        continue;
      }
      sawRouters = sawRouters || answer.mapped.host == mapping.externalHost;
      if (seen.empty()) {
        seen = answer.mapped.host;
      } else if (seen != answer.mapped.host) {
        disagree = true;
      }
    }
    // Seen, but not at the router's address: a NAT stands in front of the router. Two lines, one of them the router's,
    // also give two addresses, and there the forward works.
    const bool elsewhere = !seen.empty() && !sawRouters;
    if (disagree) {
      seen.clear(); // several outside addresses (a provider's NAT that picks one per destination): none is listed
    }

    const EAddressKind routerKind = ClassifyAddress(mapping.externalHost);
    if (mapping.state == EPortMapping::Mapped && mapping.externalPort != 0u) {
      out.port = mapping.externalPort;
    }
    if (!publicHost.empty()) {
      out.host = publicHost;
    } else if (mapping.state == EPortMapping::Mapped && routerKind == EAddressKind::CarrierGrade) {
      out.port = port; // no router changes the port of an IPv6 address
    } else if (!seen.empty()) {
      out.host = seen;
    } else if (
      (mapping.state == EPortMapping::Mapped || mapping.state == EPortMapping::Direct) &&
      routerKind == EAddressKind::Public && !(mapping.state == EPortMapping::Mapped && elsewhere)
    ) {
      out.host = mapping.externalHost;
    }
    out.protocol = mapping.protocol;

    switch (mapping.state) {
    case EPortMapping::Direct:
      out.reach = EHostReach::Open;
      out.cause = EReachCause::Direct;
      break;
    case EPortMapping::Mapped:
      if (routerKind == EAddressKind::CarrierGrade) {
        out.reach = EHostReach::Behind;
        out.cause = EReachCause::ForwardedCarrierNat;
      } else if (
        routerKind == EAddressKind::Private || routerKind == EAddressKind::LinkLocal ||
        (routerKind == EAddressKind::Public && elsewhere)
      ) {
        out.reach = EHostReach::Behind;
        out.cause = EReachCause::ForwardedDoubleNat;
      } else if (routerKind == EAddressKind::Public) {
        out.reach = EHostReach::Open;
        out.cause = EReachCause::Forwarded;
      } else {
        // The router didn't name a usable outside address (none, 0.0.0.0, IPv6): nothing to compare a second NAT with.
        out.reach = EHostReach::Unknown;
        out.cause = EReachCause::Forwarded;
      }
      break;
    case EPortMapping::Off:
      if (!mappingOn) {
        out.reach = EHostReach::Unknown;
        out.cause = EReachCause::MappingOff;
        break;
      }
      [[fallthrough]];
    case EPortMapping::Pending:
    case EPortMapping::Failed:
      // A forward made by hand works as well as the router's own: with the outside address known it is only "closed"
      // as far as the game can tell, which the text says.
      out.reach = seen.empty() ? EHostReach::Unknown : EHostReach::Closed;
      out.cause = mapping.state == EPortMapping::Pending ? EReachCause::NotYet : EReachCause::NotForwarded;
      break;
    }
    out.text = ReachText(out.cause, out.port, out.protocol);
    return out;
  }

  bool OneOutsideAddress(
    const std::vector<SStunAnswer>& stun
  )
  {
    const SStunMapped* first = nullptr;
    int same = 0;
    for (const SStunAnswer& answer : stun) {
      if (!answer.answered || ClassifyAddress(answer.mapped.host) != EAddressKind::Public) {
        continue;
      }
      if (first == nullptr) {
        first = &answer.mapped;
      } else if (first->host != answer.mapped.host || first->port != answer.mapped.port) {
        return false;
      }
      ++same;
    }
    return same >= 2;
  }

  std::vector<SStunAnswer> WithoutUnneededSpare(
    std::vector<SStunAnswer> stun,
    const std::string& spare
  )
  {
    const auto others = std::ranges::count_if(stun, [&spare](const SStunAnswer& answer) {
      return answer.answered && answer.server != spare;
    });
    if (others >= 2) {
      std::erase_if(stun, [&spare](const SStunAnswer& answer) {
        return answer.server == spare;
      });
    }
    return stun;
  }

  SHostReach WithMeeting(
    SHostReach reach,
    const std::vector<SStunAnswer>& stun
  )
  {
    if (reach.reach != EHostReach::Open && reach.cause != EReachCause::Forwarded && OneOutsideAddress(stun)) {
      reach.reach = EHostReach::Through;
      reach.cause = EReachCause::Meeting;
      reach.text = ReachText(reach.cause, reach.port, reach.protocol);
    }
    return reach;
  }

  std::string JoinHostPort(
    const std::string& host,
    const std::uint16_t port
  )
  {
    const bool bare = host.find(':') != std::string::npos && host.front() != '[';
    return (bare ? "[" + host + "]" : host) + ":" + std::to_string(port);
  }

  std::string ReachText(
    const EReachCause cause,
    const std::uint16_t port,
    const std::string& protocol
  )
  {
    const std::string p = std::to_string(port);
    switch (cause) {
    case EReachCause::Direct:
      return "this computer has a public address: players should be able to join on UDP port " + p;
    case EReachCause::Forwarded:
      return "the router forwards UDP port " + p + " (" + protocol + "): players should be able to join";
    case EReachCause::ForwardedCarrierNat:
      return "the router forwards UDP port " + p +
        ", but your provider shares one outside address between customers: players can't join; host the game on our "
        "servers instead";
    case EReachCause::ForwardedDoubleNat:
      return "the router forwards UDP port " + p +
        ", but another router stands in front of it: forward the port there too, or host the game on our servers";
    case EReachCause::NotForwarded:
      return "the router didn't open UDP port " + p +
        " by itself: unless you forwarded it to this computer, players "
        "can't join";
    case EReachCause::NotYet:
      return "the router hasn't answered yet: unless UDP port " + p +
        " is forwarded to this computer, players can't "
        "join";
    case EReachCause::MappingOff:
      return "opening the port by the game is off (net_PortMapping 0): forward UDP port " + p + " to this computer";
    case EReachCause::Meeting:
      return "your network lets nobody in by itself, but the game gets most players through; if someone still can't "
             "join, host the game on our servers instead";
    case EReachCause::None:
      break;
    }
    return {};
  }
} // namespace scfa::online
