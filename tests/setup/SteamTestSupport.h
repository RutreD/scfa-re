// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// What the tests of src/steampipe (issue #1355) put in Steam's place: messages, file lists and parts packed as Steam
// packs them, its web API and a content server over TestServer.h, and a server that speaks Steam's packets over a
// WebSocket. All of it on 127.0.0.1.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <expected>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "SetupTestSupport.h"
#include "TestServer.h"
#include "mbedtls/aes.h"
#include "mbedtls/base64.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/rsa.h"
#include "online/Zip.h"
#include "online/link/LinkSocket.h"
#include "steampipe/Game.h"
#include "zlib.h"
#include "zstd.h"

namespace scfa::steam::test
{
  using scfa::setup::test::Request;
  using scfa::setup::test::Response;
  using scfa::setup::test::TestServer;

  /**
   * Why something failed; nothing when it worked.
   */
  template <typename Value>
  std::optional<Problem> Why(
    const std::expected<Value, Failure>& result
  )
  {
    return result ? std::nullopt : std::optional(result.error().problem);
  }

  /**
   * Far above what a busy computer needs, and below the 20 and 25 seconds that a wait which nothing ends takes.
   */
  constexpr std::chrono::seconds kSoon{12};

  class Stopwatch
  {
  public:
    [[nodiscard]] bool Soon() const
    {
      return std::chrono::steady_clock::now() - mStart < kSoon;
    }

  private:
    std::chrono::steady_clock::time_point mStart = std::chrono::steady_clock::now();
  };

  template <typename Condition>
  bool WaitUntil(
    Condition condition
  )
  {
    const Stopwatch watch;
    while (!condition()) {
      if (!watch.Soon()) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
  }

  // --- Packing ------------------------------------------------------------------------------------------------------

  inline std::string U32(
    const std::uint32_t value
  )
  {
    std::string out;
    for (int shift = 0; shift < 32; shift += 8) {
      out.push_back(static_cast<char>(value >> shift & 0xFFU));
    }
    return out;
  }

  inline std::uint32_t FloatBits(
    const float value
  )
  {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
  }

  /**
   * `size` bytes that no packer makes smaller, others for each `seed`.
   */
  inline std::string Noise(
    const std::uint32_t seed,
    const std::size_t size
  )
  {
    std::string out;
    out.reserve(size);
    std::uint32_t state = seed * 2654435761U + 1U;
    for (std::size_t i = 0; i < size; ++i) {
      state = state * 1664525U + 1013904223U;
      out.push_back(static_cast<char>(state >> 24));
    }
    return out;
  }

  inline std::string Gzip(
    const std::string& text
  )
  {
    z_stream stream{};
    EXPECT_EQ(deflateInit2(&stream, Z_BEST_SPEED, Z_DEFLATED, 31, 8, Z_DEFAULT_STRATEGY), Z_OK);
    std::string out(deflateBound(&stream, static_cast<uLong>(text.size())) + 32, '\0');
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(text.data()));
    stream.avail_in = static_cast<uInt>(text.size());
    stream.next_out = reinterpret_cast<Bytef*>(out.data());
    stream.avail_out = static_cast<uInt>(out.size());
    EXPECT_EQ(deflate(&stream, Z_FINISH), Z_STREAM_END);
    out.resize(stream.total_out);
    deflateEnd(&stream);
    return out;
  }

  inline std::string Base64(
    const std::string_view bytes
  )
  {
    std::string out(bytes.size() * 2 + 8, '\0');
    std::size_t size = 0;
    EXPECT_EQ(
      mbedtls_base64_encode(
        reinterpret_cast<unsigned char*>(out.data()),
        out.size(),
        &size,
        reinterpret_cast<const unsigned char*>(bytes.data()),
        bytes.size()
      ),
      0
    );
    out.resize(size);
    return out;
  }

  inline std::string FromBase64(
    const std::string_view text
  )
  {
    std::string out(text.size() + 4, '\0');
    std::size_t size = 0;
    EXPECT_EQ(
      mbedtls_base64_decode(
        reinterpret_cast<unsigned char*>(out.data()),
        out.size(),
        &size,
        reinterpret_cast<const unsigned char*>(text.data()),
        text.size()
      ),
      0
    );
    out.resize(size);
    return out;
  }

  inline DepotKey KeyFrom(
    const std::uint8_t seed
  )
  {
    DepotKey key{};
    for (std::size_t i = 0; i < key.size(); ++i) {
      key[i] = static_cast<std::uint8_t>(seed + i * 5);
    }
    return key;
  }

  /**
   * Whole blocks encrypted as Steam does it: the start value in ECB, then the blocks in CBC.
   */
  inline std::string SealBlocks(
    const std::string& blocks,
    const DepotKey& key
  )
  {
    EXPECT_EQ(blocks.size() % 16, 0U);
    unsigned char start[16];
    for (int i = 0; i < 16; ++i) {
      start[i] = static_cast<unsigned char>(200 - i * 7);
    }
    std::string out(16 + blocks.size(), '\0');
    auto* const to = reinterpret_cast<unsigned char*>(out.data());
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    EXPECT_EQ(mbedtls_aes_setkey_enc(&aes, key.data(), 256), 0);
    EXPECT_EQ(mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_ENCRYPT, start, to), 0);
    EXPECT_EQ(
      mbedtls_aes_crypt_cbc(
        &aes, MBEDTLS_AES_ENCRYPT, blocks.size(), start, reinterpret_cast<const unsigned char*>(blocks.data()), to + 16
      ),
      0
    );
    mbedtls_aes_free(&aes);
    return out;
  }

  inline std::string Seal(
    std::string plain,
    const DepotKey& key
  )
  {
    const std::size_t fill = 16 - plain.size() % 16;
    plain.append(fill, static_cast<char>(fill));
    return SealBlocks(plain, key);
  }

  inline std::string AsZip(
    const std::string& bytes
  )
  {
    return scfa::online::WriteZip({{"z", bytes}}).value_or(std::string());
  }

  /**
   * The "VSZa" packing: a mark and a checksum, Zstandard, then a checksum, the size, four bytes and "zsv".
   */
  inline std::string AsVzstd(
    const std::string& bytes
  )
  {
    std::string packed(ZSTD_compressBound(bytes.size()), '\0');
    const std::size_t size = ZSTD_compress(packed.data(), packed.size(), bytes.data(), bytes.size(), 3);
    EXPECT_EQ(ZSTD_isError(size), 0U);
    packed.resize(size);
    return "VSZa" + U32(1) + packed + U32(1) + U32(static_cast<std::uint32_t>(bytes.size())) + U32(0) + "zsv";
  }

  /**
   * The "VZa" packing around an LZMA stream: `properties` are LZMA's own five bytes.
   */
  inline std::string AsVzip(
    const std::string& properties,
    const std::string& stream,
    const std::uint32_t size
  )
  {
    return "VZa" + U32(1) + properties + stream + U32(1) + U32(size) + "zv";
  }

  inline ManifestChunk ChunkOf(
    const std::string& bytes,
    const std::uint64_t offset = 0
  )
  {
    ManifestChunk chunk;
    chunk.sha = Sha1Of(bytes);
    chunk.offset = offset;
    chunk.size = static_cast<std::uint32_t>(bytes.size());
    return chunk;
  }

  inline std::string ChunkMessage(
    const ManifestChunk& chunk
  )
  {
    return ProtoWriter()
      .Bytes(1, std::string_view(reinterpret_cast<const char*>(chunk.sha.data()), chunk.sha.size()))
      .Fixed32(2, 0x12345678)
      .Number(3, chunk.offset)
      .Number(4, chunk.size)
      .Number(5, chunk.packed)
      .Text();
  }

  /**
   * A file as a manifest lists it.
   */
  struct Listed
  {
    std::string name;
    std::uint64_t size = 0;
    std::vector<ManifestChunk> chunks;
    std::uint64_t flags = 0;
  };

  inline std::string ListedMessage(
    const Listed& file
  )
  {
    ProtoWriter message;
    message.Bytes(1, file.name).Number(2, file.size).Number(3, file.flags).Bytes(4, std::string(20, 'n'));
    for (const ManifestChunk& chunk : file.chunks) {
      message.Bytes(6, ChunkMessage(chunk));
    }
    return message.Text();
  }

  inline std::string ManifestPart(
    const std::uint32_t mark,
    const std::string& bytes
  )
  {
    return U32(mark) + U32(static_cast<std::uint32_t>(bytes.size())) + bytes;
  }

  /**
   * A manifest as a content server has it before the zip, from the messages of its files.
   */
  inline std::string ManifestOf(
    const std::vector<std::string>& files,
    const bool sealedNames = false
  )
  {
    ProtoWriter list;
    for (const std::string& file : files) {
      list.Bytes(1, file);
    }
    const std::string about = ProtoWriter()
                                .Number(1, 9421)
                                .Number(2, 7654321987654321ULL)
                                .Number(3, 1700000000)
                                .Number(4, sealedNames ? 1 : 0)
                                .Text();
    return ManifestPart(0x71F617D0U, list.Text()) + ManifestPart(0x1F4812BEU, about) +
      ManifestPart(0x1B81B817U, ProtoWriter().Bytes(1, "signature").Text()) + U32(0x32C415ABU);
  }

  // --- Steam's web API ----------------------------------------------------------------------------------------------

  /**
   * A message's fields, for a look at what was sent: the last value of each.
   */
  struct Fields
  {
    explicit Fields(
      const std::string& message
    )
    {
      ProtoReader reader(message);
      ProtoField field;
      while (reader.Next(field)) {
        numbers[field.field] = field.number;
        texts[field.field] = field.bytes;
      }
      EXPECT_FALSE(reader.Broken());
    }

    std::map<std::uint32_t, std::uint64_t> numbers;
    std::map<std::uint32_t, std::string> texts;
  };

  /**
   * Steam's web API: each method answers what the test put in `answers`, the last answer again and again.
   */
  class WebApi
  {
  public:
    struct Asked
    {
      std::string http; ///< GET or POST
      std::string method;
      std::string message;
    };

    WebApi()
      : mServer([this](const Request& request) {
        return Answer(request);
      })
    {}

    [[nodiscard]] std::string Url() const
    {
      return mServer.Url();
    }

    void Add(
      const std::string& method,
      Response response
    )
    {
      const std::lock_guard<std::mutex> guard(mLock);
      mAnswers[method].push_back(std::move(response));
    }
    /**
     * An answer with Steam's result in its header, as the real API gives it.
     */
    void Add(
      const std::string& method,
      const std::string& message,
      const int result = 1
    )
    {
      Add(method, Response{200, message, "X-eresult: " + std::to_string(result) + "\r\n"});
    }

    [[nodiscard]] std::vector<Asked> Got()
    {
      const std::lock_guard<std::mutex> guard(mLock);
      return mGot;
    }
    /**
     * The message last sent to `method`.
     */
    [[nodiscard]] Fields Last(
      const std::string& method
    )
    {
      const auto got = Got();
      for (std::size_t i = got.size(); i-- > 0;) {
        if (got[i].method == method) {
          return Fields(got[i].message);
        }
      }
      ADD_FAILURE() << method << " was never called";
      return Fields(std::string());
    }

  private:
    static std::string Unescape(
      const std::string& text
    )
    {
      std::string out;
      for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size()) {
          out += static_cast<char>(std::stoi(text.substr(i + 1, 2), nullptr, 16));
          i += 2;
        } else {
          out += text[i];
        }
      }
      return out;
    }

    Response Answer(
      const Request& request
    )
    {
      constexpr std::string_view kBefore = "/IAuthenticationService/";
      constexpr std::string_view kAfter = "/v1/";
      constexpr std::string_view kArgument = "input_protobuf_encoded=";
      const std::string& argument = request.method == "GET" ? request.query : request.body;
      if (!request.path.starts_with(kBefore) || !request.path.ends_with(kAfter) || !argument.starts_with(kArgument)) {
        return Response{404, ""};
      }
      const std::string method =
        request.path.substr(kBefore.size(), request.path.size() - kBefore.size() - kAfter.size());
      const std::lock_guard<std::mutex> guard(mLock);
      mGot.push_back({request.method, method, FromBase64(Unescape(argument.substr(kArgument.size())))});
      auto& left = mAnswers[method];
      if (left.empty()) {
        return Response{404, ""};
      }
      Response response = left.front();
      if (left.size() > 1) {
        left.erase(left.begin());
      }
      return response;
    }

    std::mutex mLock;
    std::map<std::string, std::vector<Response>> mAnswers;
    std::vector<Asked> mGot;
    TestServer mServer;
  };

  /**
   * An RSA key as Steam has one for each account.
   */
  class RsaKey
  {
  public:
    explicit RsaKey(
      const unsigned bits
    )
    {
      mbedtls_entropy_init(&mEntropy);
      mbedtls_ctr_drbg_init(&mRandom);
      mbedtls_rsa_init(&mRsa);
      EXPECT_EQ(mbedtls_ctr_drbg_seed(&mRandom, mbedtls_entropy_func, &mEntropy, nullptr, 0), 0);
      EXPECT_EQ(mbedtls_rsa_gen_key(&mRsa, mbedtls_ctr_drbg_random, &mRandom, bits, 65537), 0);
    }
    ~RsaKey()
    {
      mbedtls_rsa_free(&mRsa);
      mbedtls_ctr_drbg_free(&mRandom);
      mbedtls_entropy_free(&mEntropy);
    }
    RsaKey(const RsaKey&) = delete;
    RsaKey& operator=(const RsaKey&) = delete;

    [[nodiscard]] std::string Modulus() const
    {
      std::string bytes(mbedtls_rsa_get_len(&mRsa), '\0');
      EXPECT_EQ(
        mbedtls_rsa_export_raw(
          &mRsa,
          reinterpret_cast<unsigned char*>(bytes.data()),
          bytes.size(),
          nullptr,
          0,
          nullptr,
          0,
          nullptr,
          0,
          nullptr,
          0
        ),
        0
      );
      return Hex(bytes);
    }

    [[nodiscard]] std::string Open(
      const std::string& sealed
    )
    {
      if (sealed.size() != mbedtls_rsa_get_len(&mRsa)) {
        return "(not of the key's length)";
      }
      std::string plain(sealed.size(), '\0');
      std::size_t size = 0;
      const int result = mbedtls_rsa_pkcs1_decrypt(
        &mRsa,
        mbedtls_ctr_drbg_random,
        &mRandom,
        &size,
        reinterpret_cast<const unsigned char*>(sealed.data()),
        reinterpret_cast<unsigned char*>(plain.data()),
        plain.size()
      );
      plain.resize(size);
      return result == 0 ? plain : "(the key doesn't open it)";
    }

  private:
    mbedtls_entropy_context mEntropy;
    mbedtls_ctr_drbg_context mRandom;
    mbedtls_rsa_context mRsa;
  };

  // --- Steam's packet connection ------------------------------------------------------------------------------------

  /**
   * One of Steam's servers for one client: answers each packet with the WebSocket messages the test's `answer` gives.
   */
  class PacketServer
  {
  public:
    using Answer = std::function<std::vector<std::string>(const Packet&)>;
    enum class Upgrade
    {
      Takes,
      Refuses,      ///< with 403
      NeverAnswers, ///< it takes the connection and says nothing
    };

    explicit PacketServer(
      Answer answer,
      const Upgrade upgrade = Upgrade::Takes
    )
      : mAnswer(std::move(answer))
      , mUpgrade(upgrade)
    {
      namespace net = scfa::online::link;
      mListener = scfa::setup::test::ListenLocal();
      mPort = net::LocalPort(mListener);
      mThread = std::thread([this] {
        Serve();
      });
    }

    ~PacketServer()
    {
      namespace net = scfa::online::link;
      // A connection of its own ends the wait in accept when no client came: closing the listener doesn't on Linux.
      net::SocketHandle wake = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
      if (!came) {
        const sockaddr_in address = net::MakeAddress("127.0.0.1", mPort);
        (void)::connect(wake, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
        ::shutdown(wake, 2);
      }
      Drop();
      mThread.join();
      net::CloseSocket(wake);
      net::CloseSocket(mListener);
    }

    PacketServer(const PacketServer&) = delete;
    PacketServer& operator=(const PacketServer&) = delete;

    [[nodiscard]] std::string Url() const
    {
      return "ws://127.0.0.1:" + std::to_string(mPort) + "/cmsocket/";
    }

    /**
     * Ends the connection without a goodbye, as a lost network does. Also from inside `answer`.
     */
    void Drop()
    {
      const std::lock_guard<std::mutex> guard(mLock);
      mEnds = true;
      if (mClient != scfa::online::link::kInvalidSocket) {
        ::shutdown(mClient, 2);
      }
    }

    [[nodiscard]] std::vector<Packet> Got()
    {
      const std::lock_guard<std::mutex> guard(mLock);
      return mGot;
    }
    [[nodiscard]] bool Has(
      const std::uint32_t kind
    )
    {
      const auto got = Got();
      return std::ranges::find(got, kind, &Packet::kind) != got.end();
    }
    [[nodiscard]] Packet Last(
      const std::uint32_t kind
    )
    {
      Packet last;
      for (const Packet& packet : Got()) {
        if (packet.kind == kind) {
          last = packet;
        }
      }
      EXPECT_EQ(last.kind, kind) << "no such packet came";
      return last;
    }

    std::atomic<bool> came{false}; ///< a client's request has come

  private:
    void Serve()
    {
      namespace net = scfa::online::link;
      net::SocketHandle client = ::accept(mListener, nullptr, nullptr);
      if (client == net::kInvalidSocket) {
        return;
      }
      net::NoSigPipe(client);
      {
        const std::lock_guard<std::mutex> guard(mLock);
        mClient = client;
        if (mEnds) {
          ::shutdown(client, 2);
        }
      }
      Talk(client);
      const std::lock_guard<std::mutex> guard(mLock);
      net::CloseSocket(mClient);
    }

    void Talk(
      const scfa::online::link::SocketHandle client
    )
    {
      namespace net = scfa::online::link;
      std::string head;
      char c = 0;
      while (!head.ends_with("\r\n\r\n")) {
        if (::recv(client, &c, 1, 0) != 1) {
          return;
        }
        head += c;
      }
      came = true;
      if (mUpgrade == Upgrade::NeverAnswers) {
        while (::recv(client, &c, 1, 0) == 1) {}
        return;
      }
      if (mUpgrade == Upgrade::Refuses) {
        const std::string no = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        (void)net::SendAll(client, no.data(), no.size());
        return;
      }
      std::string key;
      for (std::size_t at = 0; at < head.size();) {
        const std::size_t end = head.find("\r\n", at);
        const std::string line = head.substr(at, end - at);
        const std::size_t colon = line.find(':');
        std::string name = line.substr(0, colon);
        std::ranges::transform(name, name.begin(), [](const char letter) {
          return static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
        });
        if (name == "sec-websocket-key") {
          key = line.substr(line.find_first_not_of(' ', colon + 1));
        }
        at = end + 2;
      }
      const Sha1 sha = Sha1Of(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
      const std::string yes =
        "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
        Base64(std::string_view(reinterpret_cast<const char*>(sha.data()), sha.size())) + "\r\n\r\n";
      (void)net::SendAll(client, yes.data(), yes.size());
      std::string message;
      while (ReadMessage(client, message)) {
        std::vector<Packet> packets;
        EXPECT_TRUE(DecodePackets(message, packets));
        for (const Packet& packet : packets) {
          {
            const std::lock_guard<std::mutex> guard(mLock);
            mGot.push_back(packet);
          }
          for (const std::string& answer : mAnswer(packet)) {
            SendFrame(client, 0x2, answer);
          }
        }
      }
    }

    static bool ReadExactly(
      const scfa::online::link::SocketHandle client,
      char* out,
      std::size_t size
    )
    {
      while (size > 0) {
        const auto got = ::recv(client, out, static_cast<int>(size), 0);
        if (got <= 0) {
          return false;
        }
        out += got;
        size -= static_cast<std::size_t>(got);
      }
      return true;
    }

    /**
     * The next binary message; false once the client closed or the connection ended.
     */
    static bool ReadMessage(
      const scfa::online::link::SocketHandle client,
      std::string& message
    )
    {
      for (;;) {
        unsigned char start[2];
        if (!ReadExactly(client, reinterpret_cast<char*>(start), 2)) {
          return false;
        }
        std::uint64_t size = start[1] & 0x7FU;
        if (size >= 126) {
          unsigned char more[8];
          const std::size_t count = size == 126 ? 2 : 8;
          if (!ReadExactly(client, reinterpret_cast<char*>(more), count)) {
            return false;
          }
          size = 0;
          for (std::size_t i = 0; i < count; ++i) {
            size = size << 8 | more[i];
          }
        }
        char mask[4];
        if (!ReadExactly(client, mask, 4)) {
          return false;
        }
        message.resize(static_cast<std::size_t>(size));
        if (!ReadExactly(client, message.data(), message.size())) {
          return false;
        }
        for (std::size_t i = 0; i < message.size(); ++i) {
          message[i] = static_cast<char>(message[i] ^ mask[i % 4]);
        }
        const int kind = start[0] & 0x0F;
        if (kind == 0x8) {
          SendFrame(client, 0x8, message);
          return false;
        }
        if (kind == 0x2) {
          return true;
        }
      }
    }

    static void SendFrame(
      const scfa::online::link::SocketHandle client,
      const int kind,
      const std::string& bytes
    )
    {
      std::string frame(1, static_cast<char>(0x80 | kind));
      if (bytes.size() < 126) {
        frame += static_cast<char>(bytes.size());
      } else {
        // The shortest form that holds the length; WinHTTP takes no other.
        const bool two = bytes.size() <= 0xFFFFU;
        frame += static_cast<char>(two ? 126 : 127);
        for (int shift = two ? 8 : 56; shift >= 0; shift -= 8) {
          frame += static_cast<char>(static_cast<std::uint64_t>(bytes.size()) >> shift & 0xFFU);
        }
      }
      frame += bytes;
      (void)scfa::online::link::SendAll(client, frame.data(), frame.size());
    }

    Answer mAnswer;
    Upgrade mUpgrade;
    std::mutex mLock;
    std::vector<Packet> mGot;
    scfa::online::link::SocketHandle mClient = scfa::online::link::kInvalidSocket;
    bool mEnds = false;
    scfa::online::link::SocketHandle mListener = scfa::online::link::kInvalidSocket;
    std::uint16_t mPort = 0;
    std::thread mThread;
  };

  // --- A depot and its content server -------------------------------------------------------------------------------

  /**
   * A depot being filled by a test: its file list, and its parts as a content server holds them.
   */
  struct TestDepot
  {
    explicit TestDepot(
      const std::uint32_t id
    )
    {
      depot.id = id;
      depot.key = KeyFrom(static_cast<std::uint8_t>(id));
      manifest.depot = id;
    }

    /**
     * A file made of `parts`; each one is packed another way.
     */
    void Add(
      const std::string& path,
      const std::vector<std::string>& parts
    )
    {
      ManifestFile file;
      file.path = path;
      for (const std::string& part : parts) {
        file.chunks.push_back(ChunkOf(part, file.size));
        file.size += part.size();
        const std::string packed = sent.size() % 3 == 0 ? AsZip(part) : sent.size() % 3 == 1 ? AsVzstd(part) : part;
        sent.try_emplace(PathOf(part), Seal(packed, depot.key));
      }
      manifest.files.push_back(std::move(file));
    }

    [[nodiscard]] std::string PathOf(
      const std::string& part
    ) const
    {
      return "/depot/" + std::to_string(depot.id) + "/chunk/" + Hex(Sha1Of(part));
    }

    PlannedDepot depot;
    Manifest manifest;
    std::map<std::string, std::string> sent; ///< path -> what the server sends
  };

  /**
   * A content server on 127.0.0.1.
   */
  class ContentServer
  {
  public:
    explicit ContentServer(
      std::map<std::string, std::string> parts
    )
      : mParts(std::move(parts))
      , mServer([this](const Request& request) {
        return Answer(request);
      })
    {}
    ~ContentServer()
    {
      LetGo();
    }

    [[nodiscard]] std::string Url() const
    {
      return mServer.Url();
    }

    /**
     * What each path was asked for.
     */
    [[nodiscard]] std::map<std::string, int> Asked()
    {
      const std::lock_guard<std::mutex> guard(mLock);
      return mAsked;
    }
    [[nodiscard]] int AskedInAll()
    {
      int all = 0;
      for (const auto& [path, times] : Asked()) {
        all += times;
      }
      return all;
    }

    /**
     * Ends the wait of a server that `holds`.
     */
    void LetGo()
    {
      const std::lock_guard<std::mutex> guard(mLock);
      holds = false;
      mChanged.notify_all();
    }

    std::atomic<bool> holds{false}; ///< it takes requests and answers none, until LetGo
    std::atomic<int> status{200};   ///< of every answer
    std::atomic<int> damaged{0};    ///< so many answers have a byte changed
    std::atomic<int> cut{0};        ///< so many answers end in their middle

  private:
    Response Answer(
      const Request& request
    )
    {
      std::unique_lock<std::mutex> lock(mLock);
      ++mAsked[request.path];
      mChanged.wait(lock, [this] {
        return !holds.load();
      });
      const auto found = mParts.find(request.path);
      if (status != 200 || found == mParts.end()) {
        return Response{status != 200 ? status.load() : 404, "no"};
      }
      Response response{200, found->second};
      if (damaged > 0) {
        --damaged;
        response.body[response.body.size() / 2] ^= 0x10;
      } else if (cut > 0) {
        --cut;
        response.cutAfter = response.body.size() / 2;
      }
      return response;
    }

    std::mutex mLock;
    std::condition_variable mChanged;
    std::map<std::string, std::string> mParts;
    std::map<std::string, int> mAsked;
    TestServer mServer;
  };
} // namespace scfa::steam::test
