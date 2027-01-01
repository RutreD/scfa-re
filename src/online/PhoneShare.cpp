// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see PhoneShare.h.
#include "online/PhoneShare.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <condition_variable>
#include <fstream>
#include <list>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>

#include "online/Json.h"
#include "online/OwnNetworks.h"
#include "online/Url.h"
#include "online/link/LinkSocket.h"
#include "platform/PlatformDefines.h"

#if !SCFA_PLATFORM_WINDOWS
#include <sys/time.h>
#endif

namespace
{
  namespace link = scfa::online::link;
  using scfa::online::PhoneShareFile;

  /**
   * Forged Alliance's folders the game reads (src/update/FaArchive.h, GameFiles.FA_FOLDERS in the app).
   */
  constexpr std::array<std::string_view, 5> kGameFolders = {"gamedata", "fonts", "sounds", "movies", "maps"};
  /**
   * FAF's packages the app downloads (FafFiles.PACKAGES in the app).
   */
  constexpr std::array<std::string_view, 10> kFafPackages =
    {"effects", "env", "etc", "loc", "lua", "meshes", "mods", "projectiles", "textures", "units"};
  constexpr std::size_t kMaxHead = 8 * 1024;
  /**
   * The app takes eight files at once (PcShare.AT_ONCE); a phone whose Wi-Fi dropped comes back while its lost
   * connections still wait for their timeout here.
   */
  constexpr std::size_t kMaxConnections = 32;
  /**
   * Of one address: a phone that showed the PIN (eight files at once after two drops, and a few connections that
   * have their answer and are about to end), and anybody else (a browser opens a few at once).
   */
  constexpr std::size_t kMaxFromPhone = 28;
  constexpr std::size_t kMaxFromStranger = 6;
  /**
   * Threads that serve connections, those included that take no place any more but whose last bytes still go out.
   */
  constexpr std::size_t kMaxThreads = 64;
  constexpr std::size_t kChunk = 1 << 20;
  /**
   * The Android app's package (android/app/build.gradle), which the page's link opens.
   */
  constexpr std::string_view kAppPackage = "dev.draiget.scfare";

  std::string Lower(
    std::string text
  )
  {
    for (char& c : text) {
      if (c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
      }
    }
    return text;
  }

  std::string Utf8(
    const std::filesystem::path& path
  )
  {
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
  }

  std::string Text(
    const in_addr& address
  )
  {
    char text[INET_ADDRSTRLEN] = {};
    return inet_ntop(AF_INET, &address, text, sizeof(text)) != nullptr ? std::string(text) : std::string();
  }

  /**
   * The address the default route leaves from: a UDP socket "connected" to an outside address, which sends nothing.
   */
  std::string DefaultRouteAddress()
  {
    link::SocketHandle s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == link::kInvalidSocket) {
      return {};
    }
    const sockaddr_in outside = link::MakeAddress("192.0.2.1", 9); // TEST-NET-1: only the route is looked up
    std::string address;
    if (connect(s, reinterpret_cast<const sockaddr*>(&outside), sizeof(outside)) == 0) {
      sockaddr_in local{};
      socklen_t length = sizeof(local);
      if (getsockname(s, reinterpret_cast<sockaddr*>(&local), &length) == 0) {
        address = Text(local.sin_addr);
      }
    }
    link::CloseSocket(s);
    return address;
  }

  std::string RandomHex(
    const std::size_t bytes
  )
  {
    std::random_device device;
    std::uniform_int_distribution<int> nibble(0, 15);
    std::string text;
    for (std::size_t i = 0; i < bytes * 2; ++i) {
      text += "0123456789abcdef"[nibble(device)];
    }
    return text;
  }

  std::string RandomPin()
  {
    std::random_device device;
    std::uniform_int_distribution<int> digit(0, 9);
    std::string pin;
    for (int i = 0; i < 6; ++i) {
      pin += static_cast<char>('0' + digit(device));
    }
    return pin;
  }

  int HexValue(
    const char c
  )
  {
    if (c >= '0' && c <= '9') {
      return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
      return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
      return c - 'A' + 10;
    }
    return -1;
  }

  /**
   * A query part with its %XX and + undone; a % without two hex digits stays as it is.
   */
  std::string PercentDecode(
    const std::string_view text
  )
  {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '+') {
        out += ' ';
      } else if (text[i] == '%' && i + 2 < text.size() && HexValue(text[i + 1]) >= 0 && HexValue(text[i + 2]) >= 0) {
        out += static_cast<char>(HexValue(text[i + 1]) * 16 + HexValue(text[i + 2]));
        i += 2;
      } else {
        out += text[i];
      }
    }
    return out;
  }

  std::string_view Trim(
    std::string_view text
  )
  {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
      text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
      text.remove_suffix(1);
    }
    return text;
  }

  std::string HtmlEscape(
    const std::string& text
  )
  {
    std::string out;
    for (const char c : text) {
      switch (c) {
      case '&':
        out += "&amp;";
        break;
      case '<':
        out += "&lt;";
        break;
      case '>':
        out += "&gt;";
        break;
      case '"':
        out += "&quot;";
        break;
      default:
        out += c;
      }
    }
    return out;
  }

  bool Send(
    const link::SocketHandle s,
    const std::string& text
  )
  {
    return link::SendAll(s, text.data(), text.size());
  }

  std::string Head(
    const int status,
    const std::string_view reason,
    const std::string_view type,
    const std::uint64_t length,
    const std::string& extra = {},
    const bool keep = false
  )
  {
    // HTTP/1.1 keeps a connection unless one side says it won't.
    return "HTTP/1.1 " + std::to_string(status) + " " + std::string(reason) + "\r\nContent-Type: " + std::string(type) +
      "\r\nContent-Length: " + std::to_string(length) + "\r\n" + extra + "Cache-Control: no-store\r\n" +
      (keep ? "" : "Connection: close\r\n") + "\r\n";
  }

  void Respond(
    const link::SocketHandle s,
    const int status,
    const std::string_view reason,
    const std::string_view type,
    const std::string& body
  )
  {
    if (Send(s, Head(status, reason, type, body.size()))) {
      (void)Send(s, body);
    }
  }

  void SetTimeouts(
    const link::SocketHandle s,
    const int receiveSeconds,
    const int sendSeconds
  )
  {
#if SCFA_PLATFORM_WINDOWS
    const DWORD receive = static_cast<DWORD>(receiveSeconds) * 1000;
    const DWORD send = static_cast<DWORD>(sendSeconds) * 1000;
#else
    const timeval receive{receiveSeconds, 0};
    const timeval send{sendSeconds, 0};
#endif
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&receive), sizeof(receive));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&send), sizeof(send));
  }

  /**
   * Sends go out at once: a small file goes after its answer's head, and would else wait until the phone acknowledged
   * the head.
   */
  void NoDelay(
    const link::SocketHandle s
  )
  {
    const int on = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
  }

  std::int64_t NowMs()
  {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
  }

  /**
   * Ends a connection: `sending` lets the peer read the answer to its end, otherwise both ways stop at once.
   */
  void ShutDown(
    const link::SocketHandle s,
    const bool sending
  )
  {
#if SCFA_PLATFORM_WINDOWS
    shutdown(s, sending ? SD_SEND : SD_BOTH);
    if (!sending) {
      // Here shutdown leaves a recv or send that waits on another thread waiting until its timeout.
      (void)::CancelIoEx(reinterpret_cast<HANDLE>(s), nullptr);
    }
#else
    shutdown(s, sending ? SHUT_WR : SHUT_RDWR);
#endif
  }
} // namespace

std::expected<std::vector<PhoneShareFile>, std::string> scfa::online::PhoneShareFiles(
  const std::filesystem::path& game,
  const std::filesystem::path& faf
)
{
  std::vector<PhoneShareFile> files;
  std::error_code error;
  const auto failed = [&](const std::filesystem::path& where) {
    return std::unexpected("can't read " + Utf8(where) + ": " + error.message());
  };
  if (!game.empty()) {
    std::filesystem::directory_iterator top(game, error);
    if (error) {
      return failed(game);
    }
    for (; top != std::filesystem::directory_iterator(); top.increment(error)) {
      if (error) {
        return failed(game);
      }
      const std::string folder = Lower(Utf8(top->path().filename()));
      if (std::find(kGameFolders.begin(), kGameFolders.end(), folder) == kGameFolders.end() || !top->is_directory()) {
        continue;
      }
      std::filesystem::recursive_directory_iterator below(top->path(), error);
      for (; !error && below != std::filesystem::recursive_directory_iterator(); below.increment(error)) {
        if (!below->is_regular_file()) {
          continue;
        }
        const std::uint64_t size = below->file_size(error);
        if (error) {
          return failed(below->path());
        }
        files.push_back(
          {"fa/" + folder + "/" + Utf8(below->path().lexically_relative(top->path())), below->path(), size}
        );
      }
      if (error) {
        return failed(top->path());
      }
    }
  }
  if (!faf.empty()) {
    const auto add = [&](const std::string& name, const std::filesystem::path& path) {
      if (std::filesystem::is_regular_file(path, error)) {
        const std::uint64_t size = std::filesystem::file_size(path, error);
        if (!error) {
          files.push_back({name, path, size});
        }
      }
    };
    add("faf/bin/init_faf.lua", faf / "bin" / "init_faf.lua");
    for (const std::string_view package : kFafPackages) {
      const std::string file = std::string(package) + ".nx2";
      add("faf/gamedata/" + file, faf / "gamedata" / file);
    }
  }
  std::sort(files.begin(), files.end(), [](const PhoneShareFile& a, const PhoneShareFile& b) {
    return a.name < b.name;
  });
  return files;
}

scfa::online::PhoneShareModFiles scfa::online::PhoneShareMods(
  const std::vector<std::filesystem::path>& folders,
  std::string list
)
{
  PhoneShareModFiles mods;
  for (const std::filesystem::path& folder : folders) {
    const std::string name = Utf8(folder.filename());
    std::error_code error;
    if (!std::filesystem::is_directory(folder, error)) {
      mods.leftOut.push_back(name + ": " + (error ? error.message() : "it is no folder"));
      continue;
    }
    const std::string root = "mods/" + name + "/";
    std::vector<PhoneShareFile> files;
    std::filesystem::recursive_directory_iterator below(folder, error);
    for (; !error && below != std::filesystem::recursive_directory_iterator(); below.increment(error)) {
      if (Utf8(below->path().filename()).starts_with('.')) {
        below.disable_recursion_pending();
        continue;
      }
      if (!below->is_regular_file()) {
        continue;
      }
      const std::uint64_t size = below->file_size(error);
      if (error) {
        break;
      }
      files.push_back({root + Utf8(below->path().lexically_relative(folder)), below->path(), size});
    }
    if (error) {
      mods.leftOut.push_back(name + ": " + error.message());
    } else {
      std::ranges::move(files, std::back_inserter(mods.files));
    }
  }
  std::ranges::sort(mods.files, {}, &PhoneShareFile::name);
  const std::uint64_t size = list.size();
  mods.files.push_back({"mods/list.json", {}, size, std::move(list)});
  return mods;
}

std::vector<std::string> scfa::online::OrderPhoneShareAddresses(
  const std::span<const OwnNetwork> networks,
  const std::string_view primary
)
{
  struct Entry
  {
    std::string address;
    bool gateway = false;
    bool virtualAdapter = false;
  };
  std::vector<Entry> found;
  found.reserve(networks.size());
  for (const OwnNetwork& network : networks) {
    in_addr address{};
    address.s_addr = htonl(network.address);
    found.push_back({Text(address), network.gateway, network.virtualAdapter});
  }
  std::erase_if(found, [](const Entry& entry) {
    return entry.address.empty() || entry.address.starts_with("127.") || entry.address.starts_with("169.254.");
  });
  // Physical LAN/Wi-Fi adapters first, then the default route's address, then those on a network with a gateway.
  std::stable_sort(found.begin(), found.end(), [&](const Entry& a, const Entry& b) {
    return std::make_tuple(!a.virtualAdapter, a.address == primary, a.gateway) >
      std::make_tuple(!b.virtualAdapter, b.address == primary, b.gateway);
  });
  std::vector<std::string> addresses;
  for (const Entry& entry : found) {
    if (std::find(addresses.begin(), addresses.end(), entry.address) == addresses.end()) {
      addresses.push_back(entry.address);
    }
  }
  return addresses;
}

std::vector<std::string> scfa::online::PhoneShareAddresses()
{
  return OrderPhoneShareAddresses(OwnNetworks(), DefaultRouteAddress());
}

std::optional<scfa::online::PhoneShareRequest> scfa::online::ParsePhoneShareRequest(
  const std::string_view head
)
{
  const std::size_t lineEnd = head.find("\r\n");
  const std::string_view line = head.substr(0, lineEnd);
  const std::size_t first = line.find(' ');
  const std::size_t second = first == std::string_view::npos ? first : line.find(' ', first + 1);
  if (second == std::string_view::npos || !line.substr(second + 1).starts_with("HTTP/1.")) {
    return std::nullopt;
  }
  PhoneShareRequest request;
  request.keepAlive = line.substr(second + 1) == "HTTP/1.1";
  request.method = std::string(line.substr(0, first));
  const std::string_view target = line.substr(first + 1, second - first - 1);
  if (request.method.empty() || target.empty() || target.front() != '/') {
    return std::nullopt;
  }
  const std::size_t question = target.find('?');
  request.path = std::string(target.substr(0, question));
  if (question != std::string_view::npos) {
    std::string_view query = target.substr(question + 1);
    while (!query.empty()) {
      const std::size_t amp = query.find('&');
      const std::string_view pair = query.substr(0, amp);
      const std::size_t equals = pair.find('=');
      if (!pair.empty()) {
        request.query[PercentDecode(pair.substr(0, equals))] =
          equals == std::string_view::npos ? std::string() : PercentDecode(pair.substr(equals + 1));
      }
      query = amp == std::string_view::npos ? std::string_view() : query.substr(amp + 1);
    }
  }
  std::string_view rest = lineEnd == std::string_view::npos ? std::string_view() : head.substr(lineEnd + 2);
  while (!rest.empty()) {
    const std::size_t end = rest.find("\r\n");
    const std::string_view header = rest.substr(0, end);
    rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 2);
    if (header.empty()) {
      break;
    }
    const std::size_t colon = header.find(':');
    if (colon == std::string_view::npos) {
      continue;
    }
    const std::string name = Lower(std::string(Trim(header.substr(0, colon))));
    const std::string_view value = Trim(header.substr(colon + 1));
    if (name == "host" && !value.empty()) {
      // "[::1]:53318" keeps its brackets; "198.51.100.20:53318" loses its port.
      request.host =
        std::string(value.front() == '[' ? value.substr(0, value.find(']') + 1) : value.substr(0, value.find(':')));
    } else if (name == "user-agent") {
      request.userAgent = std::string(value);
    } else if (name == "connection" && Lower(std::string(value)) == "close") {
      request.keepAlive = false;
    } else if (name == "range" && value.starts_with("bytes=") && value.ends_with("-") && value.size() > 7) {
      const std::string_view digits = value.substr(6, value.size() - 7);
      if (digits.size() <= 18 && std::all_of(digits.begin(), digits.end(), [](const char c) {
        return c >= '0' && c <= '9';
      })) {
        request.rangeFrom = std::stoull(std::string(digits));
      }
    }
  }
  return request;
}

struct scfa::online::PhoneShare::Impl
{
  PhoneShareSettings settings;
  std::uint64_t total = 0;
  /**
   * Random for each start, as LocalSend's is over HTTP: the app tells two computers of one name apart by it.
   */
  std::string fingerprint;
  link::SocketHandle listener = link::kInvalidSocket;
  std::uint16_t port = 0;
  std::atomic<bool> stop{false};
  std::thread acceptThread;
  std::thread announceThread;
  std::mutex wakeLock;
  std::condition_variable wake;

  struct Connection
  {
    std::thread thread;
    link::SocketHandle socket = link::kInvalidSocket;
    std::string address;
    /**
     * It showed the PIN or a session.
     */
    std::atomic<bool> phone{false};
    /**
     * It has to end: another connection needs its place.
     */
    std::atomic<bool> dropped{false};
    /**
     * Its last answer goes out. Set before the peer can see that answer's end, as the peer may open its next connection
     * at once, while this one's thread still ends.
     */
    std::atomic<bool> leaving{false};
    std::atomic<bool> done{false};

    /**
     * Whether it counts among those that an address, and the share, may hold.
     */
    bool TakesAPlace() const
    {
      return !dropped.load() && !leaving.load();
    }
  };
  /**
   * Only the accept thread changes it, and Stop once that thread has ended.
   */
  std::list<Connection> connections;

  struct SessionState
  {
    std::string address;
    /**
     * Its address began a newer one: it ends with its last running download, unless its phone goes on with it.
     */
    bool replaced = false;
    bool hasPlan = false;
    std::uint64_t plannedTotal = 0;
    int plannedFiles = 0;
    std::uint64_t sent = 0;
    int activeDownloads = 0;
    bool done = false;
    bool cancelled = false;
  };

  mutable std::mutex stateLock;
  std::map<std::string, SessionState> sessions;
  /**
   * Wrong PINs, by address and in all; the same one again is no new try.
   */
  std::map<std::string, std::set<std::string>> wrongPins;
  int wrongPinsInAll = 0;
  /**
   * The addresses that showed the PIN.
   */
  std::set<std::string> phones;
  /**
   * Those that took the app and are still to ask for the files: the share waits for them.
   */
  std::set<std::string> newPhones;
  std::string stopped;
  std::string phone;
  /**
   * When a request came or a connection ended: the idle time counts from there, and not while a file goes out.
   */
  std::chrono::steady_clock::time_point lastActive;
  std::atomic<std::uint64_t> sent{0};
  /**
   * Per file, whether it went out to its last byte; a resumed file counts once its rest has gone.
   */
  std::vector<bool> whole;
  int filesSent = 0;
  std::uint64_t apkSize = 0;
  std::atomic<std::uint64_t> apkSent{0};
  std::atomic<std::uint64_t> apkReached{0}; ///< bytes from offset 0 that were handed to a socket
  std::atomic<bool> apkDownloaded{false};
  std::atomic<bool> announcing{false};
  std::atomic<std::int64_t> lastTransferMs{0};

  /**
   * Whether a phone said it has everything, and no other one still downloads, is open or is to come; `stateLock` is
   * held.
   */
  bool AllEnded() const
  {
    if (!newPhones.empty()) {
      return false;
    }
    bool anyDone = false;
    for (const auto& [_, session] : sessions) {
      if (session.activeDownloads > 0 || (!session.done && !session.cancelled)) {
        return false;
      }
      anyDone |= session.done;
    }
    return anyDone;
  }

  /**
   * Counts a download of `session` that ended, whole or not.
   */
  void EndDownload(
    const std::string& session
  )
  {
    bool ended = false;
    {
      std::lock_guard<std::mutex> guard(stateLock);
      const auto it = sessions.find(session);
      if (it == sessions.end() || --it->second.activeDownloads > 0) {
        return;
      }
      it->second.cancelled |= it->second.replaced && !it->second.done;
      ended = (it->second.replaced || it->second.done) && AllEnded();
    }
    if (ended) {
      StopBySelf("Transfer complete");
    }
  }

  void StopBySelf(
    std::string why
  )
  {
    {
      std::lock_guard<std::mutex> guard(stateLock);
      if (stopped.empty()) {
        stopped = std::move(why);
      }
    }
    std::lock_guard<std::mutex> guard(wakeLock);
    stop = true;
    wake.notify_all();
  }

  /**
   * Joins the connections that ended, or all of them after shutting their sockets.
   */
  void Reap(
    const bool all
  )
  {
    if (all) {
      for (Connection& connection : connections) {
        ShutDown(connection.socket, false);
      }
    }
    for (auto it = connections.begin(); it != connections.end();) {
      if (!all && !it->done.load()) {
        ++it;
        continue;
      }
      it->thread.join();
      link::CloseSocket(it->socket);
      it = connections.erase(it);
    }
  }

  /**
   * Whether a new connection from `address` gets a place. When all are taken, the oldest one that hasn't shown the PIN
   * has to go: strangers' connections never keep a phone out.
   */
  bool MakeRoom(
    const std::string& address
  )
  {
    if (connections.size() >= kMaxThreads) {
      return false;
    }
    bool known = false;
    {
      std::lock_guard<std::mutex> guard(stateLock);
      known = phones.contains(address);
    }
    const auto fromIt = static_cast<std::size_t>(std::ranges::count_if(connections, [&](const Connection& connection) {
      return connection.TakesAPlace() && connection.address == address;
    }));
    if (fromIt >= (known ? kMaxFromPhone : kMaxFromStranger)) {
      return false;
    }
    const auto free = [this] {
      return static_cast<std::size_t>(std::ranges::count_if(connections, [](const Connection& connection) {
        return connection.TakesAPlace();
      })) < kMaxConnections;
    };
    if (free()) {
      return true;
    }
    for (Connection& connection : connections) {
      if (!connection.phone.load() && connection.TakesAPlace()) {
        connection.dropped = true;
        ShutDown(connection.socket, false);
        return true;
      }
    }
    return free(); // the last stranger may have given its place up since the count
  }

  void Accept()
  {
    while (!stop.load()) {
      const int ready = link::WaitReadable(listener, 100); // Stop waits this long at most, on the game's thread
      Reap(false);
      bool idle = false;
      if (std::ranges::none_of(connections, [](const Connection& connection) {
        return connection.phone.load();
      })) {
        std::lock_guard<std::mutex> guard(stateLock);
        idle = std::chrono::steady_clock::now() - lastActive > settings.idle;
      }
      if (idle) {
        StopBySelf("No phone asked for " + std::to_string(settings.idle.count() / 60) + " minutes");
      }
      if (ready <= 0 || stop.load()) {
        continue;
      }
      sockaddr_in peer{};
      socklen_t length = sizeof(peer);
      const link::SocketHandle socket = ::accept(listener, reinterpret_cast<sockaddr*>(&peer), &length);
      if (socket == link::kInvalidSocket) {
        continue;
      }
      link::NoSigPipe(socket);
      const std::string address = Text(peer.sin_addr);
      if (settings.admits && !settings.admits(address)) {
        link::SocketHandle closing = socket;
        link::CloseSocket(closing);
        continue;
      }
      if (!MakeRoom(address)) {
        // Whoever fills the share must not hold it up: a peer that doesn't read is not waited for.
        SetTimeouts(socket, 1, 1);
        Respond(socket, 503, "Service Unavailable", "text/plain", "too many connections at once\n");
        link::SocketHandle closing = socket;
        link::CloseSocket(closing);
        continue;
      }
      Connection& connection = connections.emplace_back();
      connection.socket = socket;
      connection.address = address;
      connection.thread = std::thread([this, &connection] {
        const bool fromPhone = Serve(connection);
        if (settings.ending) {
          settings.ending(false);
        }
        // The answer's end now; the socket closes when the accept thread reaps it.
        connection.leaving = true;
        ShutDown(connection.socket, true);
        if (settings.ending) {
          settings.ending(true);
        }
        if (fromPhone) {
          std::lock_guard<std::mutex> guard(stateLock);
          lastActive = std::chrono::steady_clock::now();
        }
        connection.done = true;
      });
    }
    // A share that ended by itself stays until Stop: its port must not take connections that nobody answers.
    link::CloseSocket(listener);
  }

  void Announce()
  {
    link::SocketHandle s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == link::kInvalidSocket) {
      return;
    }
    // One hop: the phone is on this network.
#if SCFA_PLATFORM_WINDOWS
    const DWORD ttl = 1;
#else
    const unsigned char ttl = 1;
#endif
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, reinterpret_cast<const char*>(&ttl), sizeof(ttl));
    const std::string message = ToJson(JsonObject({
      {"alias", JsonString(settings.alias)},
      {"version", JsonString("2.0")},
      {"deviceModel", JsonString("scfa-re")},
      {"deviceType", JsonString("desktop")},
      {"fingerprint", JsonString(fingerprint)},
      {"port", JsonNumber(port)},
      {"protocol", JsonString("http")},
      {"download", JsonBool(true)},
      {"announce", JsonBool(true)},
    }));
    const sockaddr_in group = link::MakeAddress(kPhoneShareGroup, kPhoneSharePort);
    while (!stop.load()) {
      // On every network each time: one may come up while the share runs (Wi-Fi joined late).
      bool any = false;
      for (const std::string& address : PhoneShareAddresses()) {
        in_addr local{};
        inet_pton(AF_INET, address.c_str(), &local);
        setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&local), sizeof(local));
        any = sendto(
                s,
                message.data(),
                static_cast<int>(message.size()),
                link::kSendFlags,
                reinterpret_cast<const sockaddr*>(&group),
                sizeof(group)
              ) >= 0 ||
          any;
      }
      announcing = any;
      std::unique_lock<std::mutex> lock(wakeLock);
      wake.wait_for(lock, std::chrono::seconds(1), [this] {
        return stop.load();
      });
    }
    link::CloseSocket(s);
  }

  enum class EPin
  {
    Right,
    Wrong,
    Refused, ///< too many wrong ones came from the address
  };

  /**
   * Whether `pin` is the share's, from `peer`. A wrong one counts against its address, which is refused after a few so
   * that it can't stop the share for everyone; the last one allowed from everywhere stops the share. The same one again
   * doesn't count: a browser may ask for the APK over and over with the PIN of a share that has ended.
   */
  EPin CheckPin(
    const std::string& pin,
    const std::string& peer
  )
  {
    bool stopNow = false;
    {
      std::lock_guard<std::mutex> guard(stateLock);
      const auto wrong = wrongPins.find(peer);
      if (wrong != wrongPins.end() && wrong->second.size() >= kPhoneShareWrongPins) {
        return EPin::Refused;
      }
      if (pin == settings.pin) {
        return EPin::Right;
      }
      if (wrongPins[peer].insert(pin).second) {
        stopNow = ++wrongPinsInAll >= kPhoneShareWrongPinsInAll;
      }
    }
    if (stopNow) {
      StopBySelf("Stopped after " + std::to_string(kPhoneShareWrongPinsInAll) + " wrong PINs");
    }
    return EPin::Wrong;
  }

  /**
   * A connection's last answer.
   */
  void Answer(
    Connection& connection,
    const int status,
    const std::string_view reason,
    const std::string_view type,
    const std::string& body
  )
  {
    connection.leaving = true;
    Respond(connection.socket, status, reason, type, body);
  }

  /**
   * A connection's last answer, one without a body.
   */
  void AnswerHead(
    Connection& connection,
    const std::string& head
  )
  {
    connection.leaving = true;
    (void)Send(connection.socket, head);
  }

  /**
   * Answers a connection's requests: a file sent whole leaves it open for the next one, as most of the game's files are
   * small and a new connection costs each more time than its bytes; every other answer ends it. True when a request
   * came with the PIN or a session, the only kind that holds off the idle stop.
   */
  bool Serve(
    Connection& connection
  )
  {
    const link::SocketHandle socket = connection.socket;
    SetTimeouts(socket, 10, 30);
    NoDelay(socket);
    std::string received;
    bool fromPhone = false;
    for (bool keep = true; keep;) {
      keep = false;
      const std::optional<PhoneShareRequest> request = ReadRequest(connection, received);
      if (!request || stop.load()) {
        break;
      }
      if (request->method == "POST" && request->path == "/api/localsend/v2/prepare-download") {
        fromPhone |= PrepareDownload(connection, *request);
      } else if (request->method == "GET" && request->path == "/api/localsend/v2/download") {
        fromPhone |= Download(connection, *request, keep);
      } else if (request->method == "POST" && request->path == "/api/localsend/v2/done") {
        fromPhone |= TransferNotice(connection, *request, true);
      } else if (request->method == "POST" && request->path == "/api/localsend/v2/cancel") {
        fromPhone |= TransferNotice(connection, *request, false);
      } else if (request->method == "POST" && request->path == "/api/localsend/v2/plan") {
        fromPhone |= TransferPlan(connection, *request);
      } else if (request->method == "GET" && request->path == "/apk") {
        fromPhone |= ServeApk(connection, *request);
      } else if (request->method == "GET" && request->path == "/" && settings.page) {
        fromPhone |= Page(connection, *request);
      } else {
        Answer(connection, 404, "Not Found", "text/plain", "nothing here\n");
      }
    }
    return fromPhone;
  }

  /**
   * The connection's next request, from `received` on, which keeps what came after it; nothing when none comes. The
   * time is for the whole head, so one sent a byte at a time doesn't hold a connection.
   */
  std::optional<PhoneShareRequest> ReadRequest(
    Connection& connection,
    std::string& received
  )
  {
    const link::SocketHandle socket = connection.socket;
    const auto until = std::chrono::steady_clock::now() + settings.requestTime;
    char buffer[2048];
    std::size_t end = 0;
    while ((end = received.find("\r\n\r\n")) == std::string::npos) {
      if (received.size() > kMaxHead) {
        Answer(connection, 431, "Request Header Fields Too Large", "text/plain", "the request's head is too long\n");
        return std::nullopt;
      }
      const auto left =
        std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
      if (left <= 0 || stop.load() || connection.dropped.load()) {
        return std::nullopt;
      }
      const int ready = link::WaitReadable(socket, static_cast<int>(std::min<long long>(left, 250)));
      if (ready == 0) {
        continue;
      }
      if (ready < 0) {
        return std::nullopt;
      }
      const int got = static_cast<int>(::recv(socket, buffer, sizeof(buffer), 0));
      if (got <= 0) {
        return std::nullopt;
      }
      received.append(buffer, static_cast<std::size_t>(got));
    }
    std::optional<PhoneShareRequest> request = ParsePhoneShareRequest(std::string_view(received).substr(0, end + 4));
    received.erase(0, end + 4);
    if (!request) {
      Answer(connection, 400, "Bad Request", "text/plain", "not an HTTP request\n");
    }
    return request;
  }

  JsonNode Info() const
  {
    return JsonObject({
      {"alias", JsonString(settings.alias)},
      {"version", JsonString("2.0")},
      {"deviceModel", JsonString("scfa-re")},
      {"deviceType", JsonString("desktop")},
      {"fingerprint", JsonString(fingerprint)},
      {"download", JsonBool(true)},
    });
  }

  /**
   * A request from the phone, one that knew the PIN or holds a session: the launcher names it, and the idle time
   * starts again.
   */
  void Seen(
    Connection& connection
  )
  {
    connection.phone = true;
    std::lock_guard<std::mutex> guard(stateLock);
    phone = connection.address;
    phones.insert(connection.address);
    lastActive = std::chrono::steady_clock::now();
  }

  bool PrepareDownload(
    Connection& connection,
    const PhoneShareRequest& request
  )
  {
    const auto pin = request.query.find("pin");
    if (pin == request.query.end() || pin->second.empty()) {
      Answer(connection, 401, "Unauthorized", "application/json", R"({"message":"PIN required"})");
      return false;
    }
    switch (CheckPin(pin->second, connection.address)) {
    case EPin::Right:
      break;
    case EPin::Wrong:
      Answer(connection, 401, "Unauthorized", "application/json", R"({"message":"wrong PIN"})");
      return false;
    case EPin::Refused:
      Answer(
        connection,
        429,
        "Too Many Requests",
        "application/json",
        R"({"message":"too many wrong PINs from this phone: start sharing again on the computer"})"
      );
      return false;
    }
    Seen(connection);
    const std::string session = RandomHex(16);
    {
      std::lock_guard<std::mutex> guard(stateLock);
      // A phone that lost its connection, had too little room or was closed says nothing: its next try ends the last.
      for (auto& [_, older] : sessions) {
        if (older.address == connection.address && !older.done) {
          older.replaced = true;
          older.cancelled |= older.activeDownloads == 0;
        }
      }
      sessions[session].address = connection.address;
      newPhones.erase(connection.address);
      lastTransferMs = NowMs();
    }
    std::vector<std::pair<std::string, JsonNode>> files;
    for (std::size_t i = 0; i < settings.files.size(); ++i) {
      const PhoneShareFile& file = settings.files[i];
      const std::string id = std::to_string(i);
      files.emplace_back(
        id,
        JsonObject({
          {"id", JsonString(id)},
          {"fileName", JsonString(file.name)},
          {"size", JsonDigits(std::to_string(file.size))},
          {"fileType", JsonString("application/octet-stream")},
        })
      );
    }
    Answer(
      connection,
      200,
      "OK",
      "application/json",
      ToJson(
        JsonObject({{"info", Info()}, {"sessionId", JsonString(session)}, {"files", JsonObject(std::move(files))}})
      )
    );
    return true;
  }

  /**
   * Sends a file; `keep` once all of it went out and the connection can take the next request.
   */
  bool Download(
    Connection& connection,
    const PhoneShareRequest& request,
    bool& keep
  )
  {
    const link::SocketHandle socket = connection.socket;
    const auto session = request.query.find("sessionId");
    std::string sessionId;
    bool open = false;
    {
      std::lock_guard<std::mutex> guard(stateLock);
      if (session != request.query.end()) {
        if (auto it = sessions.find(session->second); it != sessions.end()) {
          open = true;
          sessionId = it->first;
          it->second.done = false;
          it->second.cancelled = false;
          it->second.replaced = false; // another phone of that address: a router can stand between it and this computer
        }
      }
    }
    if (!open) {
      Answer(connection, 403, "Forbidden", "text/plain", "no such session: ask with the PIN first\n");
      return false;
    }
    Seen(connection);
    const auto id = request.query.find("fileId");
    const std::string digits = id == request.query.end() ? std::string() : id->second;
    if (
      digits.empty() || digits.size() > 9 ||
      !std::all_of(
        digits.begin(),
        digits.end(),
        [](const char c) {
      return c >= '0' && c <= '9';
    }
      ) ||
      std::stoul(digits) >= settings.files.size()
    ) {
      Answer(connection, 404, "Not Found", "text/plain", "no such file\n");
      return true;
    }
    const std::size_t index = std::stoul(digits);
    const PhoneShareFile& file = settings.files[index];
    std::ifstream onDisk;
    std::istringstream held;
    if (file.text) {
      held.str(*file.text);
    } else {
      onDisk.open(file.path, std::ios::binary);
    }
    std::istream& in = file.text ? static_cast<std::istream&>(held) : onDisk;
    if (!in) {
      Answer(connection, 500, "Internal Server Error", "text/plain", "can't read " + file.name + "\n");
      return true;
    }
    const std::uint64_t from = request.rangeFrom.value_or(0);
    // A range from the end on holds no byte (RFC 9110 15.5.17): the app asks only for a file's rest.
    if (request.rangeFrom && from >= file.size) {
      AnswerHead(
        connection,
        Head(
          416, "Range Not Satisfiable", "text/plain", 0, "Content-Range: bytes */" + std::to_string(file.size) + "\r\n"
        )
      );
      return true;
    }
    const std::string range = request.rangeFrom ? "Content-Range: bytes " + std::to_string(from) + "-" +
        std::to_string(file.size - 1) + "/" + std::to_string(file.size) + "\r\n"
                                                : std::string();
    // Only a phone that showed the PIN gets here: nobody else can keep a connection that takes no place by not reading
    // its last piece.
    connection.leaving = !request.keepAlive && file.size == from;
    if (!Send(
          socket,
          Head(
            request.rangeFrom ? 206 : 200,
            request.rangeFrom ? "Partial Content" : "OK",
            "application/octet-stream",
            file.size - from,
            range,
            request.keepAlive
          )
        )) {
      return true;
    }
    in.seekg(static_cast<std::streamoff>(from));
    struct ActiveGuard
    {
      Impl& share;
      const std::string& sessionId;
      ActiveGuard(
        Impl& of,
        const std::string& id
      )
        : share(of)
        , sessionId(id)
      {
        std::lock_guard<std::mutex> guard(share.stateLock);
        SessionState& session = share.sessions[sessionId];
        ++session.activeDownloads;
        session.done = false;
        session.cancelled = false;
      }
      ~ActiveGuard()
      {
        share.EndDownload(sessionId);
      }
    } activeGuard(*this, sessionId);
    lastTransferMs = NowMs();
    std::vector<char> chunk(kChunk);
    std::uint64_t left = file.size - from;
    while (left > 0 && !stop.load()) {
      in.read(chunk.data(), static_cast<std::streamsize>(std::min<std::uint64_t>(left, chunk.size())));
      const auto read = static_cast<std::size_t>(in.gcount());
      if (!request.keepAlive && read == left) {
        connection.leaving = true;
      }
      // A file shorter than listed ends early: the phone sees fewer bytes than the length and tries again.
      if (read == 0 || !link::SendAll(socket, chunk.data(), read)) {
        return true;
      }
      left -= read;
      sent += read;
      lastTransferMs = NowMs();
      std::lock_guard<std::mutex> guard(stateLock);
      sessions[sessionId].sent += read;
    }
    if (left == 0) {
      keep = request.keepAlive;
      std::lock_guard<std::mutex> guard(stateLock);
      if (!whole[index]) {
        whole[index] = true;
        ++filesSent;
      }
    }
    return true;
  }

  /**
   * Records the phone's actual planned download bytes and file count after incremental verification.
   */
  bool TransferPlan(
    Connection& connection,
    const PhoneShareRequest& request
  )
  {
    const auto session = request.query.find("sessionId");
    bool open = false;
    {
      std::lock_guard<std::mutex> guard(stateLock);
      open = session != request.query.end() && sessions.contains(session->second);
    }
    if (!open) {
      Answer(connection, 403, "Forbidden", "text/plain", "unknown session\n");
      return false;
    }
    Seen(connection);
    const auto bytesIt = request.query.find("bytes");
    if (bytesIt == request.query.end() || bytesIt->second.empty()) {
      Answer(connection, 400, "Bad Request", "text/plain", "invalid plan parameters\n");
      return true;
    }
    std::uint64_t bytes = 0;
    {
      const char* begin = bytesIt->second.data();
      const char* end = begin + bytesIt->second.size();
      const auto res = std::from_chars(begin, end, bytes);
      if (res.ec != std::errc() || res.ptr != end) {
        Answer(connection, 400, "Bad Request", "text/plain", "invalid plan parameters\n");
        return true;
      }
    }
    int files = 0;
    if (const auto it = request.query.find("files"); it != request.query.end()) {
      const char* begin = it->second.data();
      const char* end = begin + it->second.size();
      int parsed = 0;
      const auto res = std::from_chars(begin, end, parsed);
      if (it->second.empty() || res.ec != std::errc() || res.ptr != end || parsed < 0) {
        Answer(connection, 400, "Bad Request", "text/plain", "invalid plan parameters\n");
        return true;
      }
      files = parsed;
    }
    {
      std::lock_guard<std::mutex> guard(stateLock);
      if (auto it = sessions.find(session->second); it != sessions.end()) {
        it->second.plannedTotal = bytes;
        it->second.plannedFiles = files;
        it->second.hasPlan = true;
        it->second.done = false;
        it->second.cancelled = false;
        it->second.replaced = false;
      }
    }
    Answer(connection, 200, "OK", "text/plain", "ok\n");
    return true;
  }

  /**
   * Marks an active transfer session as cleanly finished (`done=true`) or cancelled (`done=false`).
   */
  bool TransferNotice(
    Connection& connection,
    const PhoneShareRequest& request,
    const bool done
  )
  {
    const auto session = request.query.find("sessionId");
    bool open = false;
    bool shouldStop = false;
    {
      std::lock_guard<std::mutex> guard(stateLock);
      if (session != request.query.end()) {
        if (auto it = sessions.find(session->second); it != sessions.end()) {
          open = true;
          it->second.done = done;
          it->second.cancelled = !done;
          shouldStop = done && AllEnded();
        }
      }
    }
    if (!open) {
      Answer(connection, 403, "Forbidden", "text/plain", "unknown session\n");
      return false;
    }
    Seen(connection);
    Answer(connection, 200, "OK", "text/plain", "ok\n");
    if (shouldStop) {
      StopBySelf("Transfer complete");
    }
    return true;
  }

  /**
   * Sends the optional APK at GET /apk?pin=<PIN>, supporting Range requests.
   */
  bool ServeApk(
    Connection& connection,
    const PhoneShareRequest& request
  )
  {
    const link::SocketHandle socket = connection.socket;
    if (apkSize == 0) {
      Answer(connection, 404, "Not Found", "text/plain", "no APK available\n");
      return false;
    }
    const auto pin = request.query.find("pin");
    if (pin == request.query.end() || pin->second.empty()) {
      Answer(connection, 401, "Unauthorized", "text/plain", "PIN required\n");
      return false;
    }
    switch (CheckPin(pin->second, connection.address)) {
    case EPin::Right:
      break;
    case EPin::Wrong:
      Answer(connection, 401, "Unauthorized", "text/plain", "wrong PIN\n");
      return false;
    case EPin::Refused:
      Answer(
        connection,
        429,
        "Too Many Requests",
        "text/plain",
        "too many wrong PINs from this phone: start sharing again on the computer\n"
      );
      return false;
    }
    Seen(connection);
    {
      std::lock_guard<std::mutex> guard(stateLock);
      newPhones.insert(connection.address);
    }
    std::ifstream in(settings.apkPath, std::ios::binary);
    if (!in) {
      Answer(connection, 500, "Internal Server Error", "text/plain", "can't read APK\n");
      return true;
    }
    const std::uint64_t from = request.rangeFrom.value_or(0);
    if (request.rangeFrom && from >= apkSize) {
      AnswerHead(
        connection,
        Head(
          416, "Range Not Satisfiable", "text/plain", 0, "Content-Range: bytes */" + std::to_string(apkSize) + "\r\n"
        )
      );
      return true;
    }
    std::string extra = "Content-Disposition: attachment; filename=\"scfa-re.apk\"\r\n";
    if (request.rangeFrom) {
      extra += "Content-Range: bytes " + std::to_string(from) + "-" + std::to_string(apkSize - 1) + "/" +
        std::to_string(apkSize) + "\r\n";
    }
    if (!Send(
          socket,
          Head(
            request.rangeFrom ? 206 : 200,
            request.rangeFrom ? "Partial Content" : "OK",
            "application/vnd.android.package-archive",
            apkSize - from,
            extra,
            false
          )
        )) {
      return true;
    }
    in.seekg(static_cast<std::streamoff>(from));
    std::vector<char> chunk(kChunk);
    std::uint64_t pos = from;
    std::uint64_t left = apkSize - from;
    // A phone asks to go on from the last byte it got. Every byte before it was handed to a socket here, or the phone
    // has them from elsewhere and this is no whole download.
    const bool joined = from <= apkReached.load();
    while (left > 0 && !stop.load()) {
      in.read(chunk.data(), static_cast<std::streamsize>(std::min<std::uint64_t>(left, chunk.size())));
      const auto read = static_cast<std::size_t>(in.gcount());
      if (read == left) {
        connection.leaving = true;
      }
      // Noted before it is sent: of a piece that breaks off, the phone may still have got a part, and goes on inside
      // it.
      const std::uint64_t end = pos + read;
      std::uint64_t reached = apkReached.load();
      while (pos <= reached && end > reached && !apkReached.compare_exchange_weak(reached, end)) {}
      if (read == 0 || !link::SendAll(socket, chunk.data(), read)) {
        return true;
      }
      pos = end;
      left -= read;
      apkSent += read;
    }
    if (joined && left == 0) {
      apkDownloaded = true;
    }
    return true;
  }

  /**
   * The page a phone's camera opens from the QR code: with the PIN in its address, the link into the app.
   */
  bool Page(
    Connection& connection,
    const PhoneShareRequest& request
  )
  {
    const auto pin = request.query.find("pin");
    const bool asked = pin != request.query.end() && !pin->second.empty();
    const EPin checked = asked ? CheckPin(pin->second, connection.address) : EPin::Wrong;
    const bool right = checked == EPin::Right;
    if (right) {
      Seen(connection);
    }
    std::string body =
      "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width, "
      "initial-scale=1\"><title>Forged Alliance from " +
      HtmlEscape(settings.alias) +
      "</title><style>body{background:#060b10;color:#e8f2f7;font-family:sans-serif;margin:0;padding:32px "
      "24px;line-height:1.5}a.open{display:block;background:#0f4c66;color:#e8f2f7;text-align:center;padding:16px;"
      "text-decoration:none;font-weight:bold;letter-spacing:2px;margin:28px 0}.muted{color:#9fb4c1}</style></head>"
      "<body><h2>Forged Alliance from " +
      HtmlEscape(settings.alias) + "</h2>";
    // The address the phone reached this page on is the one the app can reach too.
    if (right && !request.host.empty()) {
      const std::string& host = request.host;
      if (settings.files.empty() && apkSize > 0) {
        const std::string apkUrl = "/apk?pin=" + UrlEncode(settings.pin);
        body += "<a class=\"open\" href=\"" + HtmlEscape(apkUrl) +
          "\">DOWNLOAD APK</a><p class=\"muted\">Install the scfa-re app, then transfer the game files from this "
          "computer.</p>";
      } else {
        const std::string page =
          "http://" + host + ":" + std::to_string(port) + "/?pin=" + UrlEncode(settings.pin) + "&page";
        const std::string link = "intent://share?host=" + UrlEncode(host) + "&port=" + std::to_string(port) +
          "&pin=" + UrlEncode(settings.pin) + "&name=" + UrlEncode(settings.alias) +
          "#Intent;scheme=scfare;package=" + std::string(kAppPackage) + ";S.browser_fallback_url=" + UrlEncode(page) +
          ";end";
        // On Android the code's address goes on into the app at once: the browser follows a redirect to an intent://
        // link in a page another app (the camera) opened, and without the app it opens the fallback, this page.
        const bool fallback = request.query.contains("page");
        if (!fallback && request.userAgent.find("Android") != std::string::npos) {
          AnswerHead(connection, Head(302, "Found", "text/plain", 0, "Location: " + link + "\r\n"));
          return true;
        }
        const char* const note = fallback
          ? "The scfa-re app isn't on this phone yet. Install it, then press the button or scan the code again."
          : "The scfa-re app takes Forged Alliance's files and FAF's game files from this computer. If the button does "
            "nothing, install the app first.";
        body +=
          "<a class=\"open\" href=\"" + HtmlEscape(link) + "\">OPEN IN THE APP</a><p class=\"muted\">" + note + "</p>";
        if (apkSize > 0) {
          const std::string apkUrl = "/apk?pin=" + UrlEncode(settings.pin);
          body += "<a class=\"open\" href=\"" + HtmlEscape(apkUrl) + "\">DOWNLOAD APK</a>";
        }
      }
    } else if (checked == EPin::Refused) {
      body += "<p>Too many wrong PINs came from this phone. Start sharing again on the computer.</p>";
    } else if (asked && !right) {
      body += "<p>The PIN in this address is wrong. Scan the code on the computer's screen again.</p>";
    } else {
      body += "<p>Open the scfa-re app, choose <b>From computer</b> and pick this computer, or scan the code on its "
              "screen with the phone's camera.</p>";
    }
    body += "</body></html>";
    Answer(connection, 200, "OK", "text/html; charset=utf-8", body);
    return right;
  }
};

scfa::online::PhoneShare::PhoneShare() = default;

scfa::online::PhoneShare::~PhoneShare()
{
  Stop();
}

std::expected<void, std::string> scfa::online::PhoneShare::Start(
  PhoneShareSettings settings
)
{
  Stop();
  if (!link::SocketsInit()) {
    return std::unexpected(std::string("the network didn't start"));
  }
  auto impl = std::make_unique<Impl>();
  if (settings.pin.empty()) {
    settings.pin = RandomPin();
  }
  for (const PhoneShareFile& file : settings.files) {
    impl->total += file.size;
  }
  if (!settings.apkPath.empty()) {
    std::error_code error;
    if (std::filesystem::is_regular_file(settings.apkPath, error)) {
      impl->apkSize = std::filesystem::file_size(settings.apkPath, error);
      if (error) {
        impl->apkSize = 0;
      }
    }
  }
  impl->fingerprint = RandomHex(16);
  // A long queue: with a short one, a burst of connections leaves the phone's to be tried again seconds later.
  impl->listener = link::ListenTcp(settings.address.c_str(), settings.port, SOMAXCONN);
  if (impl->listener == link::kInvalidSocket && settings.port != 0) {
    // Another program has it, or Windows keeps it: Hyper-V and WSL reserve blocks of ports up here at each start.
    impl->listener = link::ListenTcp(settings.address.c_str(), 0, SOMAXCONN);
  }
  if (impl->listener == link::kInvalidSocket) {
    return std::unexpected(
      "port " + std::to_string(settings.port) +
      " can't be opened: another program or a second copy of the game may share on it"
    );
  }
  impl->port = link::LocalPort(impl->listener);
  impl->lastActive = std::chrono::steady_clock::now();
  impl->whole.assign(settings.files.size(), false);
  impl->settings = std::move(settings);
  impl->acceptThread = std::thread([raw = impl.get()] {
    raw->Accept();
  });
  if (impl->settings.announce) {
    impl->announceThread = std::thread([raw = impl.get()] {
      raw->Announce();
    });
  }
  mImpl = std::move(impl);
  return {};
}

void scfa::online::PhoneShare::Stop()
{
  if (!mImpl) {
    return;
  }
  {
    std::lock_guard<std::mutex> guard(mImpl->wakeLock);
    mImpl->stop = true;
    mImpl->wake.notify_all();
  }
  if (mImpl->acceptThread.joinable()) {
    mImpl->acceptThread.join();
  }
  if (mImpl->announceThread.joinable()) {
    mImpl->announceThread.join();
  }
  mImpl->Reap(true);
  link::CloseSocket(mImpl->listener);
  mImpl.reset();
}

scfa::online::PhoneShareState scfa::online::PhoneShare::State() const
{
  PhoneShareState state;
  if (!mImpl) {
    return state;
  }
  std::lock_guard<std::mutex> guard(mImpl->stateLock);
  state.running = !mImpl->stop.load();
  state.stopped = mImpl->stopped;
  state.port = mImpl->port;
  state.pin = mImpl->settings.pin;
  state.phone = mImpl->phone;
  state.sent = mImpl->sent.load();
  state.filesSent = mImpl->filesSent;
  state.total = mImpl->total;
  state.files = static_cast<int>(mImpl->settings.files.size());
  state.hasApk = mImpl->apkSize > 0;
  state.apkSize = mImpl->apkSize;
  state.apkSent = mImpl->apkSent.load();
  state.apkDownloaded = mImpl->apkDownloaded.load();
  state.announcing = mImpl->announcing.load();
  // The plans that run, else the cancelled ones. What a newer try replaced counts no more: that one brings its files.
  std::array<PhoneShareState, 2> plans;
  int activeDownloads = 0;
  bool anyDone = false;
  bool anyCancelled = false;
  bool anyOpen = false;
  for (const auto& [_, session] : mImpl->sessions) {
    activeDownloads += session.activeDownloads;
    if (session.hasPlan && !session.replaced) {
      PhoneShareState& plan = plans[session.cancelled ? 1 : 0];
      plan.hasPlan = true;
      plan.plannedTotal += session.plannedTotal;
      plan.plannedSent += session.sent;
      plan.plannedFiles += session.plannedFiles;
    }
    if (session.done) {
      anyDone = true;
    } else if (session.cancelled) {
      anyCancelled = true;
    } else {
      anyOpen = true;
    }
  }
  state.activeDownloads = activeDownloads;
  const bool waits = state.running && !mImpl->newPhones.empty();
  state.finished = !mImpl->sessions.empty() && anyDone && !anyOpen && activeDownloads == 0 && !waits;
  state.cancelled = !state.finished && anyCancelled && !anyOpen && activeDownloads == 0;
  if (const auto plan = std::ranges::find_if(plans, &PhoneShareState::hasPlan); plan != plans.end()) {
    state.hasPlan = true;
    state.plannedTotal = plan->plannedTotal;
    state.plannedSent = plan->plannedSent;
    state.plannedFiles = plan->plannedFiles;
  }
  const std::int64_t lastMs = mImpl->lastTransferMs.load();
  if (lastMs > 0) {
    state.idleSeconds = static_cast<int>(std::max<std::int64_t>(0, (NowMs() - lastMs) / 1000));
  }
  return state;
}
