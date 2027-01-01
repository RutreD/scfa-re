// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/net/GameLinks.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <utility>

#include "remote/net/Datagram.h"

namespace scfa::remote::net
{
  namespace
  {
    /**
     * Larger than any datagram either end sends: a bigger one is cut, and then fails its checks.
     */
    constexpr std::size_t kReceiveBuffer = 2048;
    /**
     * In one pass, so a flood can't keep the channels from being served.
     */
    constexpr int kMaxDatagramsPerPump = 4096;
  } // namespace

  CServerLinks::CServerLinks(
    const ChannelConfig& channel
  )
    : mChannelConfig(channel)
  {}

  std::expected<void, std::string> CServerLinks::Open(
    const SEndpoint& local
  )
  {
    if (!mCookies.Init() || !FillRandom(&mAddressSalt, sizeof(mAddressSalt))) {
      return std::unexpected("the system gave no random secret for the handshake");
    }
    return mSocket.Open(local);
  }

  void CServerLinks::AllowAddress(
    const IpAddress& address
  )
  {
    mAllowlistOn = true;
    mAllowed.insert(AddressPrefix(address));
  }

  void CServerLinks::DisallowAddress(
    const IpAddress& address
  )
  {
    mAllowlistOn = true;
    mAllowed.erase(AddressPrefix(address));
  }

  void CServerLinks::SetComingPlayers(
    const std::vector<SEndpoint>& players
  )
  {
    std::vector<SComing> next;
    for (const SEndpoint& at : players) {
      if (next.size() == kMostComing) {
        break;
      }
      if (std::ranges::find(next, at, &SComing::at) != next.end()) {
        continue;
      }
      const auto known = std::ranges::find(mComing, at, &SComing::at);
      next.push_back(known != mComing.end() ? *known : SComing{at});
    }
    mComing = std::move(next);
  }

  bool CServerLinks::TakeAddressBudget(
    const IpAddress& address,
    const std::uint64_t nowUs
  ) noexcept
  {
    // Salted, so a flood can't pick addresses that share a player's bucket. An IPv6 sender has its whole /64 to send
    // from, so the /64 is what has a bucket.
    const IpAddress prefix = AddressPrefix(address);
    std::uint64_t mixed = mAddressSalt;
    for (std::size_t half = 0; half < 2u; ++half) {
      std::uint64_t word = 0;
      for (std::size_t i = 0; i < 8u; ++i) {
        word = (word << 8) | prefix[half * 8u + i];
      }
      mixed = (mixed ^ word) * 0x9E3779B97F4A7C15ull;
      mixed ^= mixed >> 29;
    }
    mixed *= 0x9E3779B97F4A7C15ull;
    SAddressBucket& bucket = mAddressBuckets[static_cast<std::size_t>(mixed >> 52) % kAddressBuckets];
    if (nowUs > bucket.lastUs) {
      bucket.tokens = std::min(
        kHandshakeBurstPerAddress,
        bucket.tokens + static_cast<double>(nowUs - bucket.lastUs) * 1e-6 * kHandshakesPerAddressPerSecond
      );
      bucket.lastUs = nowUs;
    }
    if (bucket.tokens < 1.0) {
      ++mStats.addressLimited;
      return false;
    }
    bucket.tokens -= 1.0;
    return true;
  }

  bool CServerLinks::TakeUnlistedBudget(
    const std::uint64_t nowUs
  ) noexcept
  {
    if (nowUs > mUnlistedBudgetUs) {
      mUnlistedBudget = std::min(
        kUnlistedHandshakesPerSecond,
        mUnlistedBudget + static_cast<double>(nowUs - mUnlistedBudgetUs) * 1e-6 * kUnlistedHandshakesPerSecond
      );
      mUnlistedBudgetUs = nowUs;
    }
    if (mUnlistedBudget < 1.0) {
      ++mStats.unlistedDropped;
      return false;
    }
    mUnlistedBudget -= 1.0;
    return true;
  }

  void CServerLinks::AddPlayer(
    const std::int32_t uid,
    const Token& token
  )
  {
    mPlayers[uid].token = token;
  }

  void CServerLinks::RemovePlayer(
    const std::int32_t uid
  )
  {
    const auto found = mPlayers.find(uid);
    if (found == mPlayers.end()) {
      return;
    }
    if (found->second.channel) {
      mByAddress.erase(found->second.from);
    }
    RetireChannel(uid, found->second);
    mPlayers.erase(found);
  }

  void CServerLinks::RetireChannel(
    const std::int32_t uid,
    SPlayer& player
  )
  {
    if (player.channel) {
      SLinkTraffic& traffic = mTraffic[uid];
      traffic.datagramsSent += player.channel->Stats().datagramsSent;
      traffic.datagramBytesSent += player.channel->Stats().bytesSent;
    }
    player.channel.reset();
    player.compressor.reset();
    player.offerSeen = false;
  }

  void CServerLinks::TakeCompressOffer(
    const std::int32_t uid,
    SPlayer& player,
    const std::vector<std::uint8_t>& message
  )
  {
    // Plan WP10.13: the first offer on a channel starts its stream; a repeat can't, as the client's decoder is past it.
    const std::optional<int> windowLog = ReadCompressOffer(message.data(), message.size());
    if (!windowLog || player.offerSeen || mCompressionLevel <= 0) {
      ++mStats.compressOffersIgnored;
      return;
    }
    player.offerSeen = true;
    auto compressor =
      std::make_unique<CStreamCompressor>(mCompressionLevel, std::min(kCompressionWindowLog, *windowLog));
    if (!compressor->Ok()) {
      ++mStats.compressFailures;
      return;
    }
    player.compressor = std::move(compressor);
    ++mStats.compressOffers;
    ++mTraffic[uid].compressedChannels;
  }

  bool CServerLinks::TakeHandshakeBudget(
    const std::uint64_t nowUs
  ) noexcept
  {
    if (nowUs > mHandshakeBudgetUs) {
      mHandshakeBudget = std::min(
        kHandshakesPerSecond,
        mHandshakeBudget + static_cast<double>(nowUs - mHandshakeBudgetUs) * 1e-6 * kHandshakesPerSecond
      );
      mHandshakeBudgetUs = nowUs;
    }
    if (mHandshakeBudget < 1.0) {
      ++mStats.handshakesLimited;
      return false;
    }
    mHandshakeBudget -= 1.0;
    return true;
  }

  void CServerLinks::HandleConnect(
    const std::uint8_t* const data,
    const std::size_t size,
    const SEndpoint& from,
    const IpAddress& local,
    const std::uint64_t nowUs,
    IEvents& events
  )
  {
    SConnectRequest request;
    if (!ReadConnect(data, size, request)) {
      ++mStats.strangersDropped;
      return;
    }
    if (!mCookies.Check(request.cookie, from.Key(), nowUs)) {
      ++mStats.badCookies;
      return;
    }

    const auto found = mPlayers.find(request.uid);
    if (found == mPlayers.end()) {
      ++mStats.refused;
      const auto reject = WriteReject(EHandshakeRefusal::NotAdmitted);
      (void)mSocket.SendTo(reject.data(), reject.size(), from, &local);
      return;
    }
    SPlayer& player = found->second;

    // The Accept was lost: the same one again, as the keys behind it are already in use.
    if (player.channel && player.clientPublic == request.clientPublic && player.from == from) {
      (void)mSocket.SendTo(player.accept.data(), player.accept.size(), from, &local);
      return;
    }
    // An old Connect sent again by someone else must not knock out the live channel.
    if (
      std::find(player.usedPublics.begin(), player.usedPublics.end(), request.clientPublic) != player.usedPublics.end()
    ) {
      ++mStats.refused;
      return;
    }

    std::optional<SServerSession> session = AnswerConnect(request, player.token);
    if (!session) {
      ++mStats.refused;
      const auto reject = WriteReject(EHandshakeRefusal::NotAdmitted);
      (void)mSocket.SendTo(reject.data(), reject.size(), from, &local);
      return;
    }

    const bool returning = player.channel != nullptr;
    if (returning) {
      mByAddress.erase(player.from);
    }
    // A new channel starts a new compression stream, once its client offers (plan WP10.13).
    RetireChannel(request.uid, player);
    ++mTraffic[request.uid].channels;
    player.channel = std::make_unique<NetChannel>(mChannelConfig);
    (void)player.channel->SetKeys(session->keys);
    WipeKey(session->keys.send);
    WipeKey(session->keys.receive);
    player.from = from;
    player.local = local;
    player.clientPublic = request.clientPublic;
    player.usedPublics.push_back(request.clientPublic);
    player.accept = std::move(session->accept);
    player.lost = false;
    // A valid token lists its address (plan WPR.48): a player behind a VPN comes in once and then as any other.
    if (mAllowlistOn) {
      mAllowed.insert(AddressPrefix(from.address));
    }

    // Someone else's channel at this address, as when one machine restarts a game on the port another left.
    if (const auto other = mByAddress.find(from); other != mByAddress.end() && other->second != request.uid) {
      if (const auto otherPlayer = mPlayers.find(other->second); otherPlayer != mPlayers.end()) {
        RetireChannel(other->second, otherPlayer->second);
      }
    }
    mByAddress[from] = request.uid;

    (void)mSocket.SendTo(player.accept.data(), player.accept.size(), from, &local);
    events.OnJoined(request.uid, from, returning);
  }

  void CServerLinks::HandleDatagram(
    const std::uint8_t* const data,
    const std::size_t size,
    const SEndpoint& from,
    const IpAddress& local,
    const std::uint64_t nowUs,
    IEvents& events
  )
  {
    if (size == 0u) {
      ++mStats.strangersDropped;
      return;
    }
    if (data[0] == kDatagramTag) {
      const auto address = mByAddress.find(from);
      if (address == mByAddress.end()) {
        ++mStats.strangersDropped;
        return;
      }
      const auto player = mPlayers.find(address->second);
      if (player == mPlayers.end() || !player->second.channel) {
        ++mStats.strangersDropped;
        return;
      }
      player->second.local = local;
      (void)player->second.channel->Receive(data, size, nowUs);
      return;
    }
    if (mStun.Take(data, size, from, nowUs)) {
      return;
    }

    const std::optional<EHandshakeType> type = HandshakeTypeOf(data, size);
    if (type != EHandshakeType::Hello && type != EHandshakeType::Connect) {
      ++mStats.strangersDropped;
      return;
    }
    // An address off the allowlist shares one small budget, then its own; a listed one has its own. The global
    // budget last, so what one address sends can't spend it.
    const bool listed = !mAllowlistOn || mAllowed.contains(AddressPrefix(from.address));
    if (
      (!listed && !TakeUnlistedBudget(nowUs)) || !TakeAddressBudget(from.address, nowUs) || !TakeHandshakeBudget(nowUs)
    ) {
      return;
    }
    if (type == EHandshakeType::Hello) {
      const auto answer = AnswerHello(data, size, mCookies, from.Key(), nowUs);
      if (!answer.empty()) {
        (void)mSocket.SendTo(answer.data(), answer.size(), from, &local);
      }
    } else {
      HandleConnect(data, size, from, local, nowUs, events);
    }
  }

  void CServerLinks::Pump(
    const std::uint64_t nowUs,
    IEvents& events
  )
  {
    std::array<std::uint8_t, kReceiveBuffer> buffer{};
    SEndpoint from;
    IpAddress local{};
    for (int count = 0; count < kMaxDatagramsPerPump; ++count) {
      const int size = mSocket.ReceiveFrom(buffer.data(), buffer.size(), from, &local);
      if (size < 0) {
        break;
      }
      ++mStats.datagramsIn;
      HandleDatagram(buffer.data(), static_cast<std::size_t>(size), from, local, nowUs, events);
    }

    for (auto& [uid, player] : mPlayers) {
      if (!player.channel) {
        continue;
      }
      while (player.channel && player.channel->TakeReliable(mMessage)) {
        if (!mMessage.empty() && mMessage[0] == std::to_underlying(ESeatMessage::CompressOffer)) {
          TakeCompressOffer(uid, player, mMessage); // the links' own (plan WP10.13)
          continue;
        }
        events.OnMessage(uid, mMessage);
      }
      if (!player.channel) {
        continue;
      }
      mOut.clear();
      player.channel->Poll(nowUs, mOut);
      for (const std::vector<std::uint8_t>& datagram : mOut) {
        (void)mSocket.SendTo(datagram.data(), datagram.size(), player.from, &player.local);
      }
      const ChannelState state = player.channel->State();
      if (!player.lost && (state == ChannelState::TimedOut || state == ChannelState::Failed)) {
        player.lost = true;
        events.OnLost(uid);
      }
    }

    // Issue #802: the socket's outside address, and the way in for players this side's router would keep out.
    mStun.Poll(nowUs, [this](const std::vector<std::uint8_t>& datagram, const SEndpoint& to) {
      (void)mSocket.SendTo(datagram.data(), datagram.size(), to);
    });
    for (SComing& coming : mComing) {
      if (nowUs < coming.nextUs || mByAddress.contains(coming.at)) {
        continue;
      }
      const auto known = mKnocks.find(coming.at);
      if (known == mKnocks.end() ? mKnocks.size() >= kMostKnocked : known->second >= kMostKnocks) {
        continue;
      }
      ++mKnocks[coming.at];
      const std::vector<std::uint8_t> knock = WriteKnock();
      (void)mSocket.SendTo(knock.data(), knock.size(), coming.at);
      coming.nextUs = nowUs + kKnockUs;
    }
  }

  bool CServerLinks::SendReliable(
    const std::int32_t uid,
    const void* const data,
    const std::size_t size,
    std::size_t* const streamBytes
  )
  {
    const auto found = mPlayers.find(uid);
    if (found == mPlayers.end() || !found->second.channel) {
      return false;
    }
    SPlayer& player = found->second;
    SLinkTraffic& traffic = mTraffic[uid];
    const void* sent = data;
    std::size_t sentSize = size;
    bool compressed = false;
    // Plan WP10.13: into the channel's stream, in the order sent; a resend sends these bytes again. A message the
    // channel couldn't take compressed (its bound past the largest message) goes as it is.
    if (player.compressor && size >= kCompressMinBytes && size + size / 128u + 64u <= mChannelConfig.maxMessageSize) {
      const auto start = std::chrono::steady_clock::now();
      const bool packed = player.compressor->Compress(data, size, mCompressed);
      traffic.compressNs += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count()
      );
      if (packed) {
        sent = mCompressed.data();
        sentSize = mCompressed.size();
        compressed = true;
      } else {
        // Its state may hold what never went out: nothing more is compressed on this channel.
        ++mStats.compressFailures;
        player.compressor.reset();
      }
    }
    if (!player.channel->SendReliable(sent, sentSize)) {
      if (compressed) {
        player.compressor.reset(); // the client's decoder never saw it; the stream can't go on
      }
      return false;
    }
    ++traffic.messages;
    traffic.messageBytes += size;
    traffic.streamBytes += sentSize;
    if (compressed) {
      ++traffic.compressedMessages;
      traffic.compressedMessageBytes += size;
      traffic.compressedStreamBytes += sentSize;
    }
    if (streamBytes != nullptr) {
      *streamBytes = sentSize;
    }
    return true;
  }

  SLinkTraffic CServerLinks::TrafficOf(
    const std::int32_t uid
  ) const
  {
    SLinkTraffic traffic;
    if (const auto found = mTraffic.find(uid); found != mTraffic.end()) {
      traffic = found->second;
    }
    if (const auto player = mPlayers.find(uid); player != mPlayers.end() && player->second.channel) {
      traffic.datagramsSent += player->second.channel->Stats().datagramsSent;
      traffic.datagramBytesSent += player->second.channel->Stats().bytesSent;
      traffic.compressorBytes = player->second.compressor ? player->second.compressor->MemoryBytes() : 0u;
    }
    return traffic;
  }

  bool CServerLinks::Compresses(
    const std::int32_t uid
  ) const
  {
    const auto found = mPlayers.find(uid);
    return found != mPlayers.end() && found->second.channel && found->second.compressor;
  }

  void CServerLinks::SendUnreliableToAll(
    const void* const data,
    const std::size_t size
  )
  {
    for (auto& [uid, player] : mPlayers) {
      if (player.channel && !player.lost) {
        (void)player.channel->SendUnreliable(data, size);
      }
    }
  }

  const ChannelStats* CServerLinks::StatsOf(
    const std::int32_t uid
  ) const
  {
    const auto found = mPlayers.find(uid);
    return found != mPlayers.end() && found->second.channel ? &found->second.channel->Stats() : nullptr;
  }

  std::uint64_t CServerLinks::ReliableUnacked(
    const std::int32_t uid
  ) const
  {
    const auto found = mPlayers.find(uid);
    return found != mPlayers.end() && found->second.channel ? found->second.channel->ReliableUnacked() : 0u;
  }

  std::uint64_t CServerLinks::SilentUs(
    const std::int32_t uid,
    const std::uint64_t nowUs
  ) const
  {
    const auto found = mPlayers.find(uid);
    return found != mPlayers.end() && found->second.channel ? found->second.channel->SinceLastReceivedUs(nowUs) : 0u;
  }

  CClientLink::CClientLink(
    const std::int32_t uid,
    const Token& token,
    const SEndpoint& server,
    const ChannelConfig& channel
  )
    : mUid(uid)
    , mToken(token)
    , mServer(server)
    , mChannelConfig(channel)
    , mHandshake(std::make_unique<CClientHandshake>(uid, token))
  {}

  CClientLink::~CClientLink()
  {
    StopPumpThread();
  }

  std::expected<void, std::string> CClientLink::Open(
    const SEndpoint& local
  )
  {
    const std::scoped_lock lock(mLock);
    return mSocket.Open(local);
  }

  void CClientLink::AddServerAddresses(
    const std::vector<SEndpoint>& addresses
  )
  {
    const std::scoped_lock lock(mLock);
    for (const SEndpoint& address : addresses) {
      mMeeting = true;
      AddAddressLocked(address);
    }
  }

  void CClientLink::SetStunServers(
    const std::vector<SEndpoint>& servers
  )
  {
    const std::scoped_lock lock(mLock);
    if (!mHadChannel) {
      mMeeting = mMeeting || !servers.empty();
      mStun.SetServers(servers);
    }
  }

  void CClientLink::AddAddressLocked(
    const SEndpoint& address
  )
  {
    if (
      mHadChannel || mState != EState::Connecting || address == mServer || mOthers.size() >= kMostAddresses ||
      std::ranges::find(mOthers, address) != mOthers.end()
    ) {
      return;
    }
    mOthers.push_back(address);
    if (mConnect.empty()) {
      mNextSendUs = 0; // asked at once
    }
  }

  void CClientLink::NextAddressLocked(
    const bool keep
  )
  {
    const SEndpoint before = mServer;
    mServer = mOthers.front();
    mOthers.erase(mOthers.begin());
    if (keep) {
      mOthers.push_back(before);
    }
    mHandshake = std::make_unique<CClientHandshake>(mUid, mToken);
    mConnect.clear();
    mAnsweredUs = 0;
    mNextSendUs = 0;
  }

  bool CClientLink::MeetLocked(
    const EHandshakeType type,
    const SEndpoint& from,
    const std::uint64_t nowUs
  )
  {
    if (mHadChannel || mState != EState::Connecting) {
      return false;
    }
    const auto known = std::ranges::find(mOthers, from);
    if (type == EHandshakeType::Knock) {
      // The server sends from there, so its router lets answers in there: a port it gave this end alone is known no
      // other way. Only while this end is meeting its server: otherwise nobody has reason to knock.
      if (mMeeting && known == mOthers.end()) {
        AddAddressLocked(from);
      }
      return false;
    }
    if (known == mOthers.end()) {
      return false;
    }
    if (type == EHandshakeType::Challenge && mConnect.empty()) {
      *known = mServer;
      mServer = from;
      mAnsweredUs = std::max<std::uint64_t>(nowUs, 1u);
      return true;
    }
    if (type == EHandshakeType::Reject) {
      mOthers.erase(known); // another game's server, or one that has no seat for this player
    }
    return false;
  }

  void CClientLink::StartPumpThread(
    std::function<std::uint64_t()> now,
    const std::uint64_t ownerSilenceUs,
    std::function<void()> placeThisThread
  )
  {
    if (mPumpThread.joinable()) {
      return;
    }
    mStopPump.store(false);
    mPumpThread =
      std::thread([this, now = std::move(now), ownerSilenceUs, placeThisThread = std::move(placeThisThread)] {
      if (placeThisThread) {
        placeThisThread();
      }
      while (!mStopPump.load(std::memory_order_relaxed)) {
        mSocket.Wait(1);
        const std::uint64_t nowUs = now();
        const std::scoped_lock lock(mLock);
        // A caller that stopped pumping (a hung game) is let go after the given time, as the server should see it.
        if (ownerSilenceUs != 0u && mOwnerPumpUs != 0u && nowUs - mOwnerPumpUs > ownerSilenceUs) {
          continue;
        }
        PumpLocked(nowUs);
      }
    });
  }

  void CClientLink::StopPumpThread()
  {
    mStopPump.store(true);
    if (mPumpThread.joinable()) {
      mPumpThread.join();
    }
  }

  void CClientLink::Reconnect()
  {
    const std::scoped_lock lock(mLock);
    ReconnectLocked();
  }

  void CClientLink::MoveTo(
    const SEndpoint& server,
    const std::uint64_t nowUs
  )
  {
    const std::scoped_lock lock(mLock);
    if (mGaveUp) {
      return;
    }
    mServer = server;
    // The pump thread may hold a time read before this one: from here on the link's clock is no older than the window's
    // start, or the window would count as over at once.
    mLastPumpUs = std::max(mLastPumpUs, nowUs);
    // The window to get a session back runs from the first loss, so going from one silent server to another and
    // back ends as a lost link. Without a window the link keeps trying, as it does for one server.
    if (mReconnectWindowUs != 0u && mReconnectSinceUs == 0u) {
      mReconnectSinceUs = std::max<std::uint64_t>(nowUs, 1u);
    }
    ++mReconnects;
    mLastReconnectForAddress = false;
    mReliableSendsAtLoss = mReliableSends;
    ReconnectLocked();
  }

  void CClientLink::ReconnectLocked()
  {
    mHandshake = std::make_unique<CClientHandshake>(mUid, mToken);
    mChannel.reset();
    mDecompressor.reset(); // the new channel's stream starts again (plan WP10.13)
    mConnect.clear();
    mState = EState::Connecting;
    mRefusal.reset();
    mNextSendUs = 0;
    mNextProbeUs = 0;
    mAnsweredAtUs = 0;
  }

  void CClientLink::LoseChannel(
    const std::uint64_t nowUs,
    const bool forAddress
  )
  {
    if (mReconnectWindowUs == 0u || mGaveUp) {
      mState = EState::Lost;
      return;
    }
    if (mReconnectSinceUs == 0u) {
      mReconnectSinceUs = std::max<std::uint64_t>(nowUs, 1u);
    }
    ++mReconnects;
    mLastReconnectForAddress = forAddress;
    mReliableSendsAtLoss = mReliableSends;
    ReconnectLocked();
  }

  void CClientLink::Pump(
    const std::uint64_t nowUs
  )
  {
    const std::scoped_lock lock(mLock);
    mOwnerPumpUs = std::max<std::uint64_t>(nowUs, 1u);
    PumpLocked(nowUs);
  }

  void CClientLink::SetTestLoss(
    const double share,
    const double meanRun
  )
  {
    const std::lock_guard<std::mutex> lock(mLock);
    mTestLoss = std::clamp(share, 0.0, 0.95);
    mTestLossRun = std::max(1.0, meanRun);
    mTestLossInRun = false;
  }

  void CClientLink::SetTestDelay(
    const std::uint64_t delayUs,
    const std::uint64_t jitterUs
  )
  {
    const std::lock_guard<std::mutex> lock(mLock);
    mTestDelayUs = delayUs;
    mTestJitterUs = jitterUs;
  }

  void CClientLink::PumpLocked(
    const std::uint64_t askedUs
  )
  {
    // With the pump thread, a caller's time may be from before the thread's last pass (read before a long decode):
    // the channel's clock never goes back, or a silence would look as long as the clock is big.
    const std::uint64_t nowUs = std::max(askedUs, mLastPumpUs);
    mPumpGapUs = nowUs - mLastPumpUs;
    mLastPumpUs = nowUs;
    // Issue #529, tests only: the held channel datagrams whose delay is over (SetTestDelay).
    while (!mTestHeld.empty() && mTestHeld.begin()->first <= nowUs) {
      auto held = mTestHeld.extract(mTestHeld.begin());
      if (mChannel) {
        const ReceiveResult result = mChannel->Receive(held.mapped().data(), held.mapped().size(), nowUs);
        if (result == ReceiveResult::Accepted || result == ReceiveResult::Duplicate) {
          mLastHeardUs = std::max<std::uint64_t>(nowUs, 1u);
        }
      }
    }
    std::array<std::uint8_t, kReceiveBuffer> buffer{};
    SEndpoint from;
    for (int count = 0; count < kMaxDatagramsPerPump; ++count) {
      const int received = mSocket.ReceiveFrom(buffer.data(), buffer.size(), from);
      if (received < 0) {
        break;
      }
      const auto size = static_cast<std::size_t>(received);
      if (size == 0u) {
        continue;
      }
      if (!(from == mServer)) {
        // Issue #802: a STUN server's answer, or the server at another of its addresses.
        const std::optional<EHandshakeType> strange = HandshakeTypeOf(buffer.data(), size);
        if (mStun.Take(buffer.data(), size, from, nowUs) || !strange || !MeetLocked(*strange, from, nowUs)) {
          continue;
        }
      }
      if (buffer[0] == kDatagramTag) {
        if (mTestLoss > 0.0) {
          // Issue #529, tests only: a two-state loss chain (Gilbert): in a run, the next is lost with 1 - 1 / run;
          // out of one, a run starts with share / (run (1 - share)), so the share and the mean run come out as asked.
          mTestLossRng ^= mTestLossRng << 13u;
          mTestLossRng ^= mTestLossRng >> 7u;
          mTestLossRng ^= mTestLossRng << 17u;
          const double draw = static_cast<double>(mTestLossRng >> 11u) / 9007199254740992.0;
          const double p = mTestLossInRun ? 1.0 - 1.0 / mTestLossRun : mTestLoss / (mTestLossRun * (1.0 - mTestLoss));
          mTestLossInRun = draw < p;
          if (mTestLossInRun) {
            continue;
          }
        }
        if (mTestDelayUs > 0u || mTestJitterUs > 0u) {
          mTestLossRng ^= mTestLossRng << 13u;
          mTestLossRng ^= mTestLossRng >> 7u;
          mTestLossRng ^= mTestLossRng << 17u;
          const std::uint64_t extra = mTestJitterUs > 0u ? (mTestLossRng >> 11u) % (mTestJitterUs + 1u) : 0u;
          mTestHeld.emplace(
            nowUs + mTestDelayUs + extra, std::vector<std::uint8_t>(buffer.data(), buffer.data() + size)
          );
          continue;
        }
        if (mChannel) {
          const ReceiveResult result = mChannel->Receive(buffer.data(), size, nowUs);
          if (result == ReceiveResult::Accepted || result == ReceiveResult::Duplicate) {
            mLastHeardUs = std::max<std::uint64_t>(nowUs, 1u);
          }
        }
        continue;
      }
      if (mState != EState::Connecting) {
        // Issue #529: the server's answer to this end's cookie request while its channel is silent (below).
        if (
          mState == EState::Connected && mNextProbeUs != 0u && mAnsweredAtUs == 0u &&
          HandshakeTypeOf(buffer.data(), size) == EHandshakeType::Challenge
        ) {
          mAnsweredAtUs = std::max<std::uint64_t>(nowUs, 1u);
        }
        continue;
      }
      const std::optional<EHandshakeType> type = HandshakeTypeOf(buffer.data(), size);
      if (type == EHandshakeType::Challenge) {
        std::vector<std::uint8_t> connect = mHandshake->OnChallenge(buffer.data(), size);
        if (!connect.empty()) {
          if (mConnect.empty()) {
            mAnsweredUs = std::max<std::uint64_t>(nowUs, 1u);
          }
          mConnect = std::move(connect);
          (void)mSocket.SendTo(mConnect.data(), mConnect.size(), mServer);
          mNextSendUs = nowUs + kRetryUs;
        }
      } else if (type == EHandshakeType::Accept) {
        std::optional<ChannelKeys> keys = mHandshake->OnAccept(buffer.data(), size);
        if (keys) {
          mChannel = std::make_unique<NetChannel>(mChannelConfig);
          (void)mChannel->SetKeys(*keys);
          WipeKey(keys->send);
          WipeKey(keys->receive);
          mState = EState::Connected;
          mHadChannel = true;
          mOthers.clear(); // issue #802: found
          mStun.SetServers({});
          // Plan WP10.13: the channel's first message, so the server may compress what it sends from its next on.
          mDecompressor.reset();
          if (mOfferCompression) {
            auto decompressor = std::make_unique<CStreamDecompressor>(kDecompressionWindowLogMax);
            const std::vector<std::uint8_t> offer = WriteCompressOffer(kDecompressionWindowLogMax);
            if (decompressor->Ok() && mChannel->SendReliable(offer.data(), offer.size())) {
              mDecompressor = std::move(decompressor);
            }
          }
          // Issue #529: back; what was sent while away goes out in its order.
          mReconnectSinceUs = 0;
          for (const std::vector<std::uint8_t>& held : mHeld) {
            (void)mChannel->SendReliable(held.data(), held.size());
          }
          mHeld.clear();
        }
      } else if (type == EHandshakeType::Reject && size == kRejectSize) {
        mRefusal = static_cast<EHandshakeRefusal>(buffer[2]);
        if (!mOthers.empty()) {
          NextAddressLocked(false); // issue #802: that one isn't the server, or won't have this player
          continue;
        }
        mState = EState::Refused;
        mHeld.clear();
      }
    }

    // Issue #529: a silent channel asks the server for a cookie. The server answering while the channel stays silent
    // past the grace means it can reach this end's new address but sends the channel to the old one.
    if (mState == EState::Connected && mReconnectWindowUs != 0u && mChannel) {
      if (mChannel->SinceLastReceivedUs(nowUs) < kProbeSilenceUs) {
        mNextProbeUs = 0;
        mAnsweredAtUs = 0;
      } else if (mAnsweredAtUs != 0u) {
        if (nowUs - mAnsweredAtUs >= kProbeGraceUs) {
          LoseChannel(nowUs, true);
        }
      } else if (nowUs >= mNextProbeUs) {
        const std::vector<std::uint8_t> hello = WriteHello();
        (void)mSocket.SendTo(hello.data(), hello.size(), mServer);
        mNextProbeUs = nowUs + kRetryUs;
      }
    }

    // The window from the loss passed without a new session: lost for good, as without one.
    if (mState == EState::Connecting && mReconnectSinceUs != 0u && nowUs - mReconnectSinceUs >= mReconnectWindowUs) {
      mGaveUp = true;
      mHeld.clear();
      mState = EState::Lost;
    }

    if (mState == EState::Connecting && !mHadChannel) {
      // Issue #802: an address that answered the first question but not the second gives way to the next.
      if (!mConnect.empty() && !mOthers.empty() && mAnsweredUs != 0u && nowUs - mAnsweredUs >= kAnswerLimitUs) {
        NextAddressLocked(true);
      }
      mStun.Poll(nowUs, [this](const std::vector<std::uint8_t>& datagram, const SEndpoint& to) {
        (void)mSocket.SendTo(datagram.data(), datagram.size(), to);
      });
    }

    if (mState == EState::Connecting && nowUs >= mNextSendUs) {
      const std::vector<std::uint8_t> hello = WriteHello();
      // A cookie goes stale, so it's asked for again until an Accept comes.
      if (mConnect.empty()) {
        (void)mSocket.SendTo(hello.data(), hello.size(), mServer);
        for (const SEndpoint& other : mOthers) {
          (void)mSocket.SendTo(hello.data(), hello.size(), other);
        }
      } else {
        (void)mSocket.SendTo(mConnect.data(), mConnect.size(), mServer);
        (void)mSocket.SendTo(hello.data(), hello.size(), mServer);
      }
      mNextSendUs = nowUs + kRetryUs;
    }

    if (mChannel) {
      mOut.clear();
      mChannel->Poll(nowUs, mOut);
      for (const std::vector<std::uint8_t>& datagram : mOut) {
        (void)mSocket.SendTo(datagram.data(), datagram.size(), mServer);
      }
      if (
        mState == EState::Connected &&
        (mChannel->State() == ChannelState::TimedOut || mChannel->State() == ChannelState::Failed)
      ) {
        LoseChannel(nowUs, false);
      }
    }
    DrainLocked(nowUs);
  }

  void CClientLink::DrainLocked(
    const std::uint64_t nowUs
  )
  {
    std::vector<std::uint8_t> out;
    while (mChannel && mChannel->TakeReliable(out)) {
      if (!out.empty() && out[0] == std::to_underlying(ESeatMessage::Compressed)) {
        // Plan WP10.13: the stream hands the pieces out in the order they were compressed, so each decodes now.
        if (
          !mDecompressor || !mDecompressor->Decompress(out.data(), out.size(), mChannelConfig.maxMessageSize, mPacked)
        ) {
          // Nothing after it can be read: the link is lost, and a new channel starts both streams again.
          ++mCompression.failures;
          mChannel.reset();
          mDecompressor.reset();
          LoseChannel(nowUs, false);
          return;
        }
        ++mCompression.messages;
        mCompression.compressedBytes += out.size();
        mCompression.messageBytes += mPacked.size();
        mCompression.decompressorBytes = mDecompressor->MemoryBytes();
        out.swap(mPacked);
      }
      mReady.push_back(SReady{std::move(out), nowUs, mPumpGapUs, mReconnects});
      out = {};
    }
  }

  bool CClientLink::SendReliable(
    const void* const data,
    const std::size_t size
  )
  {
    const std::scoped_lock lock(mLock);
    return SendReliableLocked(data, size);
  }

  bool CClientLink::SendReliableIn(
    const std::uint32_t session,
    const void* const data,
    const std::size_t size
  )
  {
    const std::scoped_lock lock(mLock);
    return mChannel && session == mReconnects && SendReliableLocked(data, size);
  }

  bool CClientLink::SendReliableLocked(
    const void* const data,
    const std::size_t size
  )
  {
    if (mChannel) {
      const bool sent = mChannel->SendReliable(data, size);
      mReliableSends += sent ? 1u : 0u;
      return sent;
    }
    // Issue #529: a new session is under way; this goes out once it's up.
    if (mReconnectSinceUs != 0u && mState == EState::Connecting && mHeld.size() < kMostHeld) {
      const auto* const bytes = static_cast<const std::uint8_t*>(data);
      mHeld.emplace_back(bytes, bytes + size);
      ++mReliableSends;
      return true;
    }
    return false;
  }

  bool CClientLink::TakeUnreliable(
    std::vector<std::uint8_t>& out
  )
  {
    const std::scoped_lock lock(mLock);
    return mChannel && mChannel->TakeUnreliable(out);
  }

  bool CClientLink::TakeReliable(
    std::vector<std::uint8_t>& out
  )
  {
    const std::scoped_lock lock(mLock);
    DrainLocked(mLastPumpUs); // what a caller that doesn't pump first would find too
    if (mReady.empty()) {
      return false;
    }
    out = std::move(mReady.front().message);
    mLastReadyUs = mReady.front().atUs;
    mLastReadyGapUs = mReady.front().gapUs;
    mLastReadySession = mReady.front().session;
    mReady.pop_front();
    return true;
  }
} // namespace scfa::remote::net
