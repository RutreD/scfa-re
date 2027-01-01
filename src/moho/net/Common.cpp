// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Common.h"
#include "platform/EnvNames.h"
#include "platform/NumberText.h"

#include <utility>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <new>
#include <stdexcept>
#include <tuple>
#include <vector>

#include "CHostManager.h"
#include "LauncherLink.h"
#include "CNetNullConnector.h"
#include "CNetTCPConnector.h"
#include "CNetUDPConnector.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "NetConVars.h"
using namespace moho;

namespace moho
{
  fa::vector<fa::string> sProtocols{};
} // namespace moho

/**
 * Initializes packet timing lane with zeroed source id and reset timer.
 */
NetPacketTime::NetPacketTime()
  : mSource(0)
  , mTime()
{}

NetSpeeds::NetSpeeds()
  : vals{}
  , head(0)
  , tail(0)
{}

/**
 * Walks any live ring span and resets ring cursors to empty.
 */
NetSpeeds::~NetSpeeds()
{
  if (head != tail) {
    do {
      head = (head + 1) % 25;
    } while (head != tail);
  }
  head = 0;
  tail = 0;
}

int NetSpeeds::Append(
  const float sample
) noexcept
{
  const int next = (tail + 1) % 25;
  if (next == head) {
    head = (head + 1) % 25;
  }
  vals[tail] = sample;
  const int wrapped = (tail + 1) / 25;
  tail = next;
  return wrapped;
}

float NetSpeeds::Median() const noexcept
{
  float tmp[25];
  int i = 0;
  int h = head;
  const int t = tail;
  while (h != t) {
    tmp[i++] = vals[h];
    h = (h + 1) % 25;
  }
  if (i == 0) {
    return 0.0f;
  }
  std::sort(tmp, tmp + i);
  return tmp[i / 2];
}

float NetSpeeds::Jitter(
  const float center
) const noexcept
{
  float tmp[25];
  int i = 0;
  int h = head;
  const int t = tail;
  while (h != t) {
    tmp[i++] = std::fabs(vals[h] - center);
    h = (h + 1) % 25;
  }
  if (i == 0) {
    return 0.0f;
  }
  std::sort(tmp, tmp + i);
  return tmp[i / 2];
}

/**
 * NOTE: Inlined
 *
 * Initializes a send-stamp view for the requested [start, end] time window.
 */
SSendStampWindow::SSendStampWindow(
  const uint64_t durationUs,
  const uint64_t endTimeUs
)
  : items{}
  , windowDurationUs(durationUs)
  , windowEndTimeUs(endTimeUs)
{}

uint32_t SSendStampWindow::StampCount() const noexcept
{
  return static_cast<uint32_t>(items.size());
}

void SSendStampWindow::ReserveStamps(
  const uint32_t count
)
{
  if (count <= static_cast<uint32_t>(items.capacity())) {
    return;
  }
  items.reserve(count);
}

void SSendStampWindow::AppendStamp(
  const SSendStamp& stamp
)
{
  items.push_back(stamp);
}

void moho::ENetworkPlayerStateToStr(
  const ENetworkPlayerState state,
  fa::string& out
)
{
  if (state >= ENetworkPlayerState::_Last) {
    out = scfa::STR_Printf("%d", std::to_underlying(state));
    return;
  }

  switch (state) {
  case ENetworkPlayerState::kUnknown:
    out = "Unknown";
    return;
  case ENetworkPlayerState::kConnecting:
    out = "Connecting";
    return;
  case ENetworkPlayerState::kConnected:
    out = "Connected";
    return;
  case ENetworkPlayerState::kPending:
    out = "Pending";
    return;
  case ENetworkPlayerState::kWaitingJoin:
    out = "WaitingJoin";
    return;
  case ENetworkPlayerState::kEstablished:
    out = "Established";
    return;
  case ENetworkPlayerState::kDisconnected:
    out = "Disconnected";
  default:;
  }
}

void moho::NetPacketTypeToStr(
  const EPacketType state,
  fa::string& out
)
{
  switch (state) {
  case PT_Connect:
    out = "CONNECT";
    return;
  case PT_Answer:
    out = "ANSWER";
    return;
  case PT_ResetSerial:
    out = "RESETSERIAL";
    return;
  case PT_SerialReset:
    out = "SERIALRESET";
    return;
  case PT_Data:
    out = "DATA";
    return;
  case PT_Ack:
    out = "ACK";
    return;
  case PT_KeepAlive:
    out = "KEEPALIVE";
    return;
  case PT_Goodbye:
    out = "GOODBYE";
    return;
  case PT_NATTraversal:
    out = "NATTRAVERSAL";
    return;
  default:
    out = scfa::STR_Printf("%02x", std::to_underlying(state));
  }
}

const char* moho::NetConnectionStateToStr(
  const ENetConnectionState state
)
{
  switch (state) {
  case kNetStatePending:
    return "PENDING";
  case kNetStateConnecting:
    return "CONNECTING";
  case kNetStateAnswering:
    return "ANSWERING";
  case kNetStateEstablishing:
    return "ESTABLISHING";
  case kNetStateTimedOut:
    return "TIMEDOUT";
  case kNetStateErrored:
    return "ERRORED";
  default:
    return "???";
  }
}

SSendStampWindow SSendStampBuffer::GetBetween(
  const uint64_t endTimeUs,
  const uint64_t startTimeUs
)
{
  // Binary computes and stores duration as (end - start).
  const uint64_t durationUs = endTimeUs - startTimeUs;

  // Logical count in [mOldestIndex .. mNextWriteIndex) with 4096-cap ring.
  const unsigned int len =
    (mOldestIndex > mNextWriteIndex) ? (mNextWriteIndex - mOldestIndex + cap) : (mNextWriteIndex - mOldestIndex);

  // Lower_bound over [0, len): first stamp with timestampUs >= durationUs.
  unsigned int lo = 0, hi = len;
  while (lo < hi) {
    const unsigned int mid = (lo + hi) >> 1;
    if (Get(mid).timestampUs >= durationUs) {
      hi = mid;
    } else {
      lo = mid + 1;
    }
  }

  SSendStampWindow out{durationUs, endTimeUs};

  // Reserve exactly the number of items we will push (len - lo)
  out.ReserveStamps(len - lo);

  // Emit tail [lo .. len)
  for (unsigned int i = lo; i < len; ++i) {
    out.AppendStamp(Get(i));
  }

  return out;
}

void SSendStampBuffer::Reset()
{
  mOldestIndex = 0;
  mNextWriteIndex = 0;
}

uint32_t SSendStampBuffer::Push(
  const int direction,
  const LONGLONG timeUs,
  const int payloadSizeBytes
) noexcept
{
  constexpr uint32_t kRingMask = cap - 1u;

  // If advancing write index collides with oldest, drop oldest first.
  const std::uint32_t nextWriteIndex = (mNextWriteIndex + 1u) & kRingMask;
  if (nextWriteIndex == mOldestIndex) {
    AdvanceOldestIndex();
  }

  SSendStamp stamp{};
  stamp.timestampUs = static_cast<uint64_t>(timeUs);
  stamp.direction = static_cast<uint32_t>(direction);
  stamp.payloadSizeBytes = static_cast<uint32_t>(payloadSizeBytes);

  return EmplaceAndAdvance(stamp);
}

void SSendStampBuffer::Add(
  const int direction,
  const LONGLONG timeUs,
  const int payloadSizeBytes
)
{
  (void)Push(direction, timeUs, payloadSizeBytes);
}

void SSendStampBuffer::Append(
  const SSendStamp* stamp
)
{
  EmplaceAndAdvance(*stamp);
}

bool SSendStampBuffer::empty() const noexcept
{
  return mNextWriteIndex == mOldestIndex;
}

uint32_t SSendStampBuffer::size() const noexcept
{
  return (mNextWriteIndex - mOldestIndex) & (cap - 1u);
}

void SSendStampBuffer::push(
  const SSendStamp& stamp
) noexcept
{
  constexpr uint32_t kRingMask = cap - 1u;
  mDat[mNextWriteIndex] = stamp;
  mNextWriteIndex = (mNextWriteIndex + 1u) & kRingMask;
  if (mNextWriteIndex == mOldestIndex) {
    AdvanceOldestIndex();
  }
}

SSendStamp& SSendStampBuffer::Get(
  const size_t logicalIndex
) noexcept
{
  constexpr uint32_t kRingMask = cap - 1u;
  return mDat[(mOldestIndex + static_cast<uint32_t>(logicalIndex)) & kRingMask];
}

uint32_t SSendStampBuffer::EmplaceAndAdvance(
  const SSendStamp& stamp
) noexcept
{
  constexpr uint32_t kRingMask = cap - 1u;
  mDat[mNextWriteIndex] = stamp;
  mNextWriteIndex = (mNextWriteIndex + 1u) & kRingMask;
  return mNextWriteIndex;
}

void SSendStampBuffer::AdvanceOldestIndex() noexcept
{
  mOldestIndex = (mOldestIndex + 1u) & (cap - 1u);
}

uint32_t SBandwidthUsageSeries::SampleCount() const noexcept
{
  return static_cast<uint32_t>(samples.size());
}

void SBandwidthUsageSeries::ResizeSamples(
  const uint32_t count
)
{
  samples.resize(count);
}

void SBandwidthUsageSeries::EnsureSampleCount(
  const uint32_t count
)
{
  ResizeSamples(count);
}

namespace
{
  template <typename T>
  [[nodiscard]] T* VectorData(
    fa::vector<T>& values
  ) noexcept
  {
    return values.empty() ? nullptr : &values[0];
  }

  template <typename T>
  [[nodiscard]] const T* VectorData(
    const fa::vector<T>& values
  ) noexcept
  {
    return values.empty() ? nullptr : &values[0];
  }

  template <typename T>
  [[nodiscard]] constexpr uint32_t MaxLegacyVectorCount() noexcept
  {
    return 0xFFFFFFFFu / static_cast<uint32_t>(sizeof(T));
  }

  template <typename T>
  [[nodiscard]] size_t ClampVectorIndexFromPointer(
    const fa::vector<T>& values,
    const T* pointer
  ) noexcept
  {
    const T* const base = VectorData(values);
    if (!base || !pointer) {
      return values.size();
    }
    if (pointer < base) {
      return values.size();
    }
    const size_t index = static_cast<size_t>(pointer - base);
    return (index <= values.size()) ? index : values.size();
  }

  template <typename T>
  [[nodiscard]] T* FillCopiesAndAdvance(
    T* destination,
    const uint32_t count,
    const T& value
  ) noexcept
  {
    if (!destination || count == 0u) {
      return destination;
    }
    for (uint32_t i = 0; i < count; ++i) {
      destination[i] = value;
    }
    return destination + count;
  }

  template <typename T>
  [[nodiscard]] T* CopyRangeAndAdvance(
    T* destination,
    const T* sourceBegin,
    const T* sourceEnd
  ) noexcept
  {
    const T* it = sourceBegin;
    while (it != sourceEnd) {
      if (destination) {
        *destination = *it;
      }
      ++it;
      ++destination;
    }
    return destination;
  }

  template <typename T>
  [[nodiscard]] T* FillRangeWithValue(
    T* first,
    T* const last,
    const T& value
  ) noexcept
  {
    while (first != last) {
      *first = value;
      ++first;
    }
    return first;
  }

  template <typename T>
  [[nodiscard]] T* CopyRangeBackward(
    T* destinationEnd,
    const T* const sourceBegin,
    const T* sourceEnd
  ) noexcept
  {
    return std::copy_backward(sourceBegin, sourceEnd, destinationEnd);
  }

  template <typename T>
  [[nodiscard]] T* EraseRangeShiftLeft(
    fa::vector<T>& values,
    T* const destination,
    const T* const source
  )
  {
    T* const base = VectorData(values);
    if (!base) {
      return destination;
    }

    T* const finish = base + values.size();
    if (!destination || !source || destination < base || destination > finish || source < base || source > finish) {
      return destination;
    }

    if (destination != source) {
      T* write = destination;
      const T* read = source;
      while (read != finish) {
        *write = *read;
        ++write;
        ++read;
      }
      values.resize(static_cast<size_t>(write - base));
    }

    return destination;
  }

  template <typename T>
  [[nodiscard]] T* InsertValueCopies(
    fa::vector<T>& values,
    T* const position,
    const uint32_t count,
    const T& value
  )
  {
    if (count == 0u) {
      return position;
    }

    const size_t index = ClampVectorIndexFromPointer(values, position);
    const size_t oldSize = values.size();
    values.resize(oldSize + static_cast<size_t>(count));

    T* const base = VectorData(values);
    for (size_t write = oldSize; write > index; --write) {
      base[(write - 1u) + count] = base[write - 1u];
    }

    for (uint32_t fill = 0; fill < count; ++fill) {
      base[index + static_cast<size_t>(fill)] = value;
    }

    return base + index;
  }

  template <typename T>
  [[nodiscard]] T** StorePointerOut(
    T** const result,
    T* const value
  ) noexcept
  {
    *result = value;
    return result;
  }

  [[nodiscard]] uint32_t FindFirstStampAtOrAfter(
    const SSendStampWindow& stamps,
    const uint64_t thresholdUs
  )
  {
    uint32_t index = 0;
    const uint32_t count = stamps.StampCount();
    while (index < count && stamps.items[index].timestampUs < thresholdUs) {
      ++index;
    }
    return index;
  }

  void AddStampToDirectionTotals(
    const SSendStamp& stamp,
    int totals[2]
  )
  {
    SCFA_ASSERT(stamp.direction < 2u);
    if (stamp.direction < 2u) {
      totals[stamp.direction] += static_cast<int>(stamp.payloadSizeBytes);
    }
  }

  void RemoveStampFromDirectionTotals(
    const SSendStamp& stamp,
    int totals[2]
  )
  {
    SCFA_ASSERT(stamp.direction < 2u);
    if (stamp.direction < 2u) {
      totals[stamp.direction] -= static_cast<int>(stamp.payloadSizeBytes);
    }
  }
} // namespace

void moho::NET_BuildBandwidthUsageSeries(
  SBandwidthUsageSeries& outSeries,
  const SSendStampWindow& stamps,
  const int sampleCount,
  const uint64_t rangeStartUs,
  const uint64_t rangeEndUs,
  const uint64_t averagingWindowUs
)
{
  if (sampleCount <= 0 || averagingWindowUs == 0u) {
    outSeries.ResizeSamples(0u);
    return;
  }

  const uint32_t sampleCountU = static_cast<uint32_t>(sampleCount);
  outSeries.EnsureSampleCount(sampleCountU);

  const uint64_t sampleStepUs =
    static_cast<uint64_t>(static_cast<int64_t>(rangeEndUs - rangeStartUs) / static_cast<int64_t>(sampleCount));
  const float bytesToBytesPerSec = 1000000.0f / static_cast<float>(averagingWindowUs);

  uint32_t addIndex = FindFirstStampAtOrAfter(stamps, rangeStartUs - averagingWindowUs);
  uint32_t removeIndex = addIndex;

  int directionTotals[2]{0, 0};

  const uint32_t stampCount = stamps.StampCount();
  while (addIndex < stampCount && stamps.items[addIndex].timestampUs < rangeStartUs) {
    AddStampToDirectionTotals(stamps.items[addIndex], directionTotals);
    ++addIndex;
  }

  for (uint32_t i = 0; i < sampleCountU; ++i) {
    const uint64_t sliceEndUs = rangeStartUs + static_cast<uint64_t>(i) * sampleStepUs;
    while (addIndex < stampCount && stamps.items[addIndex].timestampUs < sliceEndUs) {
      AddStampToDirectionTotals(stamps.items[addIndex], directionTotals);
      ++addIndex;
    }

    const uint64_t sliceStartUs = sliceEndUs - averagingWindowUs;
    while (removeIndex < addIndex && stamps.items[removeIndex].timestampUs < sliceStartUs) {
      RemoveStampFromDirectionTotals(stamps.items[removeIndex], directionTotals);
      ++removeIndex;
    }

    SBandwidthUsageSample& sample = outSeries.samples[i];
    sample.outboundBytesPerSec = static_cast<float>(directionTotals[0]) * bytesToBytesPerSec;
    sample.inboundBytesPerSec = static_cast<float>(directionTotals[1]) * bytesToBytesPerSec;
  }

  // Preserve binary smoothing behavior: 3-point moving average over interior
  // points, using original-neighbor values while storing back in-place.
  if (outSeries.SampleCount() < 3u) {
    return;
  }

  SBandwidthUsageSample previousOriginal = outSeries.samples[0];
  for (uint32_t i = 1; (i + 1u) < outSeries.SampleCount(); ++i) {
    const SBandwidthUsageSample currentOriginal = outSeries.samples[i];
    const SBandwidthUsageSample nextOriginal = outSeries.samples[i + 1u];

    outSeries.samples[i].outboundBytesPerSec =
      (previousOriginal.outboundBytesPerSec + currentOriginal.outboundBytesPerSec + nextOriginal.outboundBytesPerSec) *
      (1.0f / 3.0f);
    outSeries.samples[i].inboundBytesPerSec =
      (previousOriginal.inboundBytesPerSec + currentOriginal.inboundBytesPerSec + nextOriginal.inboundBytesPerSec) *
      (1.0f / 3.0f);

    previousOriginal = currentOriginal;
  }
}

fa::string moho::NET_ReadLengthPrefixedArgPayload(
  scfa::BinaryReader& reader
)
{
  uint32_t payloadLen = 0;
  reader.ReadExact(payloadLen);

  fa::string payload;
  if (payloadLen != 0) {
    std::vector<char> payloadBuffer(payloadLen);
    reader.Read(payloadBuffer.data(), payloadLen);
    payload.assign(payloadBuffer.data(), payloadLen);
  }

  return payload;
}

SNetCommandArg moho::NET_DecodeSocketArg(
  scfa::BinaryReader& reader
)
{
  uint8_t typeCode = 0;
  reader.ReadExact(typeCode);

  const auto wireType = static_cast<SNetCommandArg::EType>(typeCode);
  switch (wireType) {
  case SNetCommandArg::NETARG_Num: {
    int32_t value = 0;
    reader.ReadExact(value);
    return SNetCommandArg(value);
  }
  case SNetCommandArg::NETARG_String:
    return SNetCommandArg(NET_ReadLengthPrefixedArgPayload(reader));
  case SNetCommandArg::NETARG_Data: {
    SNetCommandArg arg(NET_ReadLengthPrefixedArgPayload(reader));
    arg.mType = SNetCommandArg::NETARG_Data;
    return arg;
  }
  default:
    throw std::runtime_error("illegal arg typecode");
  }
}

namespace
{
  void AppendLittleEndian32(
    fa::string& out,
    const std::uint32_t value
  )
  {
    const char bytes[4] = {
      static_cast<char>(value & 0xFFu),
      static_cast<char>((value >> 8) & 0xFFu),
      static_cast<char>((value >> 16) & 0xFFu),
      static_cast<char>((value >> 24) & 0xFFu),
    };
    out.append(bytes, sizeof(bytes));
  }

  void AppendLengthPrefixed(
    fa::string& out,
    const char* const data,
    const std::size_t size
  )
  {
    AppendLittleEndian32(out, static_cast<std::uint32_t>(size));
    if (size != 0) {
      out.append(data, size);
    }
  }
} // namespace

fa::string moho::NET_EncodeSocketCommand(
  const char* const name,
  const fa::vector<SNetCommandArg>& args
)
{
  fa::string out;
  const char* const commandName = name != nullptr ? name : "";
  AppendLengthPrefixed(out, commandName, std::strlen(commandName));
  AppendLittleEndian32(out, static_cast<std::uint32_t>(args.size()));
  for (const SNetCommandArg& arg : args) {
    out.append(1u, static_cast<char>(static_cast<std::uint8_t>(arg.mType)));
    switch (arg.mType) {
    case SNetCommandArg::NETARG_Num:
      AppendLittleEndian32(out, static_cast<std::uint32_t>(arg.mNum));
      break;
    case SNetCommandArg::NETARG_String:
    case SNetCommandArg::NETARG_Data:
      AppendLengthPrefixed(out, arg.mStr.data(), arg.mStr.size());
      break;
    default:
      throw std::runtime_error("illegal arg typecode");
    }
  }
  return out;
}

bool moho::NET_ReadSocketCommand(
  scfa::Stream& stream,
  fa::string& name,
  fa::vector<SNetCommandArg>& args
)
{
  // The first byte tells a clean end (the other side closed between commands) from one inside a command.
  char first = 0;
  if (stream.Read(&first, 1) == 0) {
    return false;
  }
  scfa::BinaryReader reader(&stream);
  char rest[3] = {};
  reader.Read(rest, sizeof(rest));
  const std::uint32_t nameLength = static_cast<std::uint8_t>(first) |
    (static_cast<std::uint32_t>(static_cast<std::uint8_t>(rest[0])) << 8) |
    (static_cast<std::uint32_t>(static_cast<std::uint8_t>(rest[1])) << 16) |
    (static_cast<std::uint32_t>(static_cast<std::uint8_t>(rest[2])) << 24);

  name.clear();
  if (nameLength != 0) {
    std::vector<char> nameBuffer(nameLength);
    reader.Read(nameBuffer.data(), nameLength);
    name.assign(nameBuffer.data(), nameLength);
  }

  std::uint32_t argCount = 0;
  reader.ReadExact(argCount);
  args.clear();
  args.reserve(argCount);
  for (std::uint32_t index = 0; index < argCount; ++index) {
    args.push_back(NET_DecodeSocketArg(reader));
  }
  return true;
}

/**
 * Lazily initializes Winsock (WSA 1.1) once.
 */
bool moho::NET_Init()
{
  static bool sWinsockInitialized = false;
  if (!sWinsockInitialized) {
    if (platform::net::Startup()) {
      scfa::Logf("Net_Init(): WSAStartup errors: %s", NET_GetWinsockErrorString());
    } else {
      sWinsockInitialized = true;
    }
  }
  return sWinsockInitialized;
}

/**
 * Creates a non-blocking UDP socket bound to `port`, then constructs
 * `CNetUDPConnector`; returns null on any setup failure.
 */
INetConnector* moho::NET_MakeUDPConnector(
  const u_short port,
  std::weak_ptr<INetNATTraversalProvider> prov
)
{
  if (!NET_Init()) {
    return nullptr;
  }
  // Added in our engine implementation: the failures below are logged at any
  // net_DebugLevel (as the TCP connector does always). A game port that cannot
  // be bound makes InternalCreateLobby return nil, and without these lines
  // nothing said why the lobby never opened.
  platform::net::Socket sock = platform::net::OpenSocket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock == platform::net::kInvalidSocket) {
    scfa::Logf("NET_MakeUDPConnector: socket() errors: %s", NET_GetWinsockErrorString());
    return nullptr;
  }
  if (platform::net::SetNonBlocking(sock) == platform::net::kSocketError) {
    scfa::Logf("NET_MakeUDPConnector: ioctlsocket(FIONBIO) errors: %s", NET_GetWinsockErrorString());
    platform::net::CloseSocket(sock);
    return nullptr;
  }
  sockaddr_in name;
  name.sin_family = AF_INET;
  name.sin_port = htons(port);
  name.sin_addr.s_addr = NET_TestLocalAddress();
  if (platform::net::Bind(sock, name) == platform::net::kSocketError) {
    scfa::Logf("NET_MakeUDPConnector: bind(%d) errors: %s", port, NET_GetWinsockErrorString());
    platform::net::CloseSocket(sock);
    return nullptr;
  }
  // Added in our engine implementation (issue #236): socket buffer sizes, off
  // (0) by default. A large order burst is sent in one frame and can overflow
  // the system's default buffers on either side.
  for (const auto& [option, bytes, label] :
       {std::tuple{SO_RCVBUF, net_SocketRecvBuffer, "SO_RCVBUF"},
        std::tuple{SO_SNDBUF, net_SocketSendBuffer, "SO_SNDBUF"}}) {
    if (bytes > 0) {
      const int value = bytes;
      if (platform::net::SetOption(sock, SOL_SOCKET, option, &value, sizeof(value)) == platform::net::kSocketError) {
        scfa::Logf("NET_MakeUDPConnector: setsockopt(%s, %d) failed: %s", label, value, NET_GetWinsockErrorString());
      } else {
        scfa::Logf("NET_MakeUDPConnector: %s %d", label, value);
      }
    }
  }
  return new CNetUDPConnector{sock, prov};
}

/**
 * Creates non-blocking TCP listening connector bound to `port`.
 */
INetConnector* moho::NET_MakeTCPConnector(
  const u_short port
)
{
  if (!NET_Init()) {
    return nullptr;
  }

  const platform::net::Socket sock = platform::net::OpenSocket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (sock == platform::net::kInvalidSocket) {
    scfa::Logf("NET_MakeConnector: socket() errors: %s", NET_GetWinsockErrorString());
    return nullptr;
  }

  if (platform::net::SetNonBlocking(sock) == platform::net::kSocketError) {
    scfa::Logf("NET_MakeConnector: ioctlsocket(FIONBIO) errors: %s", NET_GetWinsockErrorString());
    platform::net::CloseSocket(sock);
    return nullptr;
  }

  sockaddr_in name{};
  name.sin_family = AF_INET;
  name.sin_port = htons(port);
  name.sin_addr.s_addr = NET_TestLocalAddress();
  if (platform::net::Bind(sock, name) == platform::net::kSocketError) {
    scfa::Logf("NET_MakeConnector: bind(%d) errors: %s", port, NET_GetWinsockErrorString());
    platform::net::CloseSocket(sock);
    return nullptr;
  }

  if (platform::net::Listen(sock, SOMAXCONN) == platform::net::kSocketError) {
    scfa::Logf("NET_MakeConnector: listen() errors: %s", NET_GetWinsockErrorString());
    platform::net::CloseSocket(sock);
    return nullptr;
  }

  return platform::net::SocketOwner(sock).GiveTo<CNetTCPConnector>();
}

/**
 * Returns process-global host-name cache manager, lazily initialized once.
 */
CHostManager* moho::NET_GetHostManager()
{
  static CHostManager manager;
  return &manager;
}

/**
 * uint32_t
 *
 * Resolves/caches a host-order IPv4 address through the global CHostManager cache.
 */
fa::string moho::NET_GetHostName(
  const u_long address
)
{
  const auto manager = NET_GetHostManager();
  return manager->GetHostName(address);
}

/**
 * Maps current `WSAGetLastError()` code to stable symbolic string.
 */
const char* moho::NET_GetWinsockErrorString() noexcept
{
  // platform::net reports Winsock's numbers on every platform.
  namespace error = platform::net::error;
  const int e = platform::net::LastError();
  if (e == 0) {
    return "NOERROR";
  }

  // DNS/host resolution extended codes first (match original control flow)
  switch (e) {
  case error::kHostNotFound:
    return "WSAHOST_NOT_FOUND"; // 11001
  case error::kTryAgain:
    return "WSATRY_AGAIN"; // 11002
  case error::kNoRecovery:
    return "WSANO_RECOVERY"; // 11003
  case error::kNoData:
    return "WSANO_DATA"; // 11004
  }

  // Core Winsock error set mirrored from the original switch
  switch (e) {
  case error::kInterrupted:
    return "WSAEINTR"; // 10004 (0x2714)
  case error::kBadFile:
    return "WSAEBADF"; // 10009 (0x2719)
  case error::kAccess:
    return "WSAEACCES"; // 10013 (0x271D)
  case error::kFault:
    return "WSAEFAULT"; // 10014 (0x271E)
  case error::kInvalid:
    return "WSAEINVAL"; // 10022 (0x2726)
  case error::kTooManyFiles:
    return "WSAEMFILE"; // 10024 (0x2728)
  case error::kWouldBlock:
    return "WSAEWOULDBLOCK"; // 10035 (0x2733)
  case error::kInProgress:
    return "WSAEINPROGRESS"; // 10036 (0x2734)
  case error::kAlready:
    return "WSAEALREADY"; // 10037 (0x2735)
  case error::kNotSocket:
    return "WSAENOTSOCK"; // 10038 (0x2736)
  case error::kDestinationRequired:
    return "WSAEDESTADDRREQ"; // 10039 (0x2737)
  case error::kMessageSize:
    return "WSAEMSGSIZE"; // 10040 (0x2738)
  case error::kProtocolType:
    return "WSAEPROTOTYPE"; // 10041 (0x2739)
  case error::kNoProtocolOption:
    return "WSAENOPROTOOPT"; // 10042 (0x273A)
  case error::kProtocolNotSupported:
    return "WSAEPROTONOSUPPORT"; // 10043 (0x273B)
  case error::kSocketTypeNotSupported:
    return "WSAESOCKTNOSUPPORT"; // 10044 (0x273C)
  case error::kOperationNotSupported:
    return "WSAEOPNOTSUPP"; // 10045 (0x273D)
  case error::kFamilyNotSupported:
    return "WSAEPFNOSUPPORT"; // 10046 (0x273E)
  case error::kAddressFamily:
    return "WSAEAFNOSUPPORT"; // 10047 (0x273F)
  case error::kAddressInUse:
    return "WSAEADDRINUSE"; // 10048 (0x2740)
  case error::kAddressNotAvailable:
    return "WSAEADDRNOTAVAIL"; // 10049 (0x2741)
  case error::kNetworkDown:
    return "WSAENETDOWN"; // 10050 (0x2742)
  case error::kNetworkUnreachable:
    return "WSAENETUNREACH"; // 10051 (0x2743)
  case error::kNetworkReset:
    return "WSAENETRESET"; // 10052 (0x2744)
  case error::kConnectionAborted:
    return "WSAECONNABORTED"; // 10053 (0x2745)
  case error::kConnectionReset:
    return "WSAECONNRESET"; // 10054 (0x2746)
  case error::kNoBuffers:
    return "WSAENOBUFS"; // 10055 (0x2747)
  case error::kIsConnected:
    return "WSAEISCONN"; // 10056 (0x2748)
  case error::kNotConnected:
    return "WSAENOTCONN"; // 10057 (0x2749)
  case error::kShutdown:
    return "WSAESHUTDOWN"; // 10058 (0x274A)
  case error::kTooManyReferences:
    return "WSAETOOMANYREFS"; // 10059 (0x274B)
  case error::kTimedOut:
    return "WSAETIMEDOUT"; // 10060 (0x274C)
  case error::kConnectionRefused:
    return "WSAECONNREFUSED"; // 10061 (0x274D)
  case error::kLoop:
    return "WSAELOOP"; // 10062 (0x274E)
  case error::kNameTooLong:
    return "WSAENAMETOOLONG"; // 10063 (0x274F)
  case error::kHostDown:
    return "WSAEHOSTDOWN"; // 10064 (0x2750)
  case error::kHostUnreachable:
    return "WSAEHOSTUNREACH"; // 10065 (0x2751)
  case error::kNotEmpty:
    return "WSAENOTEMPTY"; // 10066 (0x2752)
  case error::kProcessLimit:
    return "WSAEPROCLIM"; // 10067 (0x2753)
  case error::kUsers:
    return "WSAEUSERS"; // 10068 (0x2754)
  case error::kDiskQuota:
    return "WSAEDQUOT"; // 10069 (0x2755)
  case error::kStale:
    return "WSAESTALE"; // 10070 (0x2756)
  case error::kRemote:
    return "WSAEREMOTE"; // 10071 (0x2757)
  case error::kSystemNotReady:
    return "WSASYSNOTREADY"; // 10091 (0x276B)
  case error::kVersionNotSupported:
    return "WSAVERNOTSUPPORTED"; // 10092 (0x276C)
  case error::kNotInitialised:
    return "WSANOTINITIALISED"; // 10093 (0x276D)
  case error::kDisconnected:
    return "WSAEDISCON"; // 10101 (0x2775)
  default:
    return "UNKNOWN";
  }
}

/**
 * uint32_t
 *
 * Formats host-order IPv4 as "A.B.C.D".
 */
fa::string moho::NET_GetDottedOctetFromUInt32(
  const uint32_t number
)
{
  return scfa::STR_Printf(
    "%d.%d.%d.%d", (number >> 24) & 0xFF, (number >> 16) & 0xFF, (number >> 8) & 0xFF, number & 0xFF
  );
}

/**
 * Splits dotted IPv4 text by '.' and folds tokens using (acc << 8) | atoi(token).
 */
uint32_t moho::NET_GetUInt32FromDottedOcted(
  const fa::string& host
)
{
  uint32_t value = 0;
  const char* cursor = host.c_str();
  fa::string token;

  while (scfa::STR_GetToken(cursor, ".", token)) {
    value = (value << 8) | static_cast<uint32_t>(platform::ReadInt(token.c_str()));
  }

  return value;
}

/**
 * Converts `ENetProtocolType` to canonical display text.
 * Unsupported enum values throw `std::domain_error`.
 */
fa::string moho::NET_GetProtocolName(
  const ENetProtocolType protocol
)
{
  switch (protocol) {
  case ENetProtocolType::kNone:
    return fa::string("None");
  case ENetProtocolType::kTcp:
    return fa::string("TCP");
  case ENetProtocolType::kUdp:
    return fa::string("UDP");
  default:
    break;
  }

  const fa::string msg = scfa::STR_Printf("illegal protocol (%d)", std::to_underlying(protocol));
  throw std::domain_error(msg.c_str());
}

/**
 * Parses case-insensitive protocol names into enum values.
 * Unsupported values throw `std::domain_error`.
 */
ENetProtocolType moho::NET_ProtocolFromString(
  const char* str
)
{
  if (_stricmp(str, "None") == 0) {
    return ENetProtocolType::kNone;
  }
  if (_stricmp(str, "TCP") == 0) {
    return ENetProtocolType::kTcp;
  }
  if (_stricmp(str, "UDP") == 0) {
    return ENetProtocolType::kUdp;
  }

  const fa::string msg = scfa::STR_Printf("illegal protocol (\"%s\")", str);
  throw std::domain_error(msg.c_str());
}

std::uint32_t moho::NET_TestLocalAddress()
{
  static const std::uint32_t address = [] {
    const char* const text = std::getenv(SCFA_ENV("NET_LOCAL_ADDRESS"));
    if (text == nullptr || *text == 0) {
      return std::uint32_t{0};
    }
    std::uint32_t value = 0;
    const char* at = text;
    const char* const end = text + std::strlen(text);
    for (int part = 0; part < 4; ++part) {
      if (part > 0) {
        if (at == end || *at != '.') {
          scfa::Warnf("SCFA_NET_LOCAL_ADDRESS isn't an IPv4 address: %s", text);
          return std::uint32_t{0};
        }
        ++at;
      }
      unsigned octet = 0;
      const auto read = std::from_chars(at, end, octet);
      if (read.ec != std::errc{} || octet > 255u) {
        scfa::Warnf("SCFA_NET_LOCAL_ADDRESS isn't an IPv4 address: %s", text);
        return std::uint32_t{0};
      }
      value = (value << 8u) | octet;
      at = read.ptr;
    }
    if (at != end) {
      scfa::Warnf("SCFA_NET_LOCAL_ADDRESS isn't an IPv4 address: %s", text);
      return std::uint32_t{0};
    }
    scfa::Logf("NET: lobby and discovery sockets on %s (SCFA_NET_LOCAL_ADDRESS, a test hook)", text);
    return static_cast<std::uint32_t>(htonl(value));
  }();
  return address;
}
