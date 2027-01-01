// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (in-game launcher plan, WP1): platform::http on WinHTTP
// (src/platform/Http.h).

#include "platform/Http.h"
#include "platform/HttpRedirect.h"

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <winhttp.h>

namespace platform::http
{
  namespace
  {
    std::mutex gAgentLock;
    std::string gDefaultAgent = "scfa-re map editor";

    std::wstring Widen(
      const std::string& text
    )
    {
      if (text.empty()) {
        return {};
      }
      const int count = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
      std::wstring out(static_cast<std::size_t>(count), L'\0');
      (void)::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), count);
      return out;
    }

    std::wstring Agent(
      const std::string& agent
    )
    {
      if (!agent.empty()) {
        return Widen(agent);
      }
      std::lock_guard<std::mutex> lock(gAgentLock);
      return Widen(gDefaultAgent);
    }

    /**
     * A link's host, port, path with query, and whether it is TLS; `ws`/`wss` read as `http`/`https`.
     */
    struct Target
    {
      wchar_t host[256]{};
      INTERNET_PORT port = 0;
      std::wstring object;
      bool secure = false;
    };

    bool Crack(
      std::string url,
      Target& out
    )
    {
      if (url.starts_with("wss://")) {
        url = "https://" + url.substr(6);
      } else if (url.starts_with("ws://")) {
        url = "http://" + url.substr(5);
      }
      const std::wstring wide = Widen(url);
      URL_COMPONENTS parts{};
      parts.dwStructSize = sizeof(parts);
      std::wstring path(4096, L'\0');
      parts.lpszHostName = out.host;
      parts.dwHostNameLength = static_cast<DWORD>(std::size(out.host));
      parts.lpszUrlPath = path.data();
      parts.dwUrlPathLength = static_cast<DWORD>(path.size());
      wchar_t extra[4096]{};
      parts.lpszExtraInfo = extra;
      parts.dwExtraInfoLength = static_cast<DWORD>(std::size(extra));
      if (!::WinHttpCrackUrl(wide.c_str(), 0, 0, &parts)) {
        return false;
      }
      out.object = std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength) +
        std::wstring(parts.lpszExtraInfo, parts.dwExtraInfoLength);
      out.port = parts.nPort;
      out.secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
      return true;
    }

    /**
     * Why a request to `host` got no answer, in words, with WinHTTP's error number.
     */
    std::string NoAnswer(
      const std::string& host,
      const DWORD error
    )
    {
      const char* why = nullptr;
      switch (error) {
      case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        why = "the name didn't resolve (DNS)";
        break;
      case ERROR_WINHTTP_CANNOT_CONNECT:
        why = "can't connect";
        break;
      case ERROR_WINHTTP_TIMEOUT:
        why = "timed out";
        break;
      case ERROR_WINHTTP_CONNECTION_ERROR:
        why = "the connection was reset";
        break;
      default:
        break;
      }
      return "no answer from " + host + " (" + (why ? std::string(why) + ", " : std::string()) + "error " +
        std::to_string(error) + ")";
    }

    /**
     * WinHTTP hands a request's headers to whatever server a redirect names, so redirects are followed here.
     */
    bool KeepRedirects(
      const HINTERNET request
    )
    {
      DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
      return ::WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof(never)) != FALSE;
    }

    /**
     * Where the answer sends the request on to, or nothing when it doesn't.
     */
    std::string RedirectOf(
      const HINTERNET request,
      const DWORD status
    )
    {
      if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308) {
        return {};
      }
      DWORD bytes = 0;
      (void)::WinHttpQueryHeaders(
        request,
        WINHTTP_QUERY_LOCATION,
        WINHTTP_HEADER_NAME_BY_INDEX,
        WINHTTP_NO_OUTPUT_BUFFER,
        &bytes,
        WINHTTP_NO_HEADER_INDEX
      );
      std::wstring wide(bytes / sizeof(wchar_t), L'\0');
      if (
        wide.empty() ||
        !::WinHttpQueryHeaders(
          request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, wide.data(), &bytes, WINHTTP_NO_HEADER_INDEX
        )
      ) {
        return {};
      }
      wide.resize(bytes / sizeof(wchar_t)); // without the terminator the first size counted
      const int size = static_cast<int>(wide.size());
      const int count = ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), size, nullptr, 0, nullptr, nullptr);
      std::string out(static_cast<std::size_t>(count), '\0');
      (void)::WideCharToMultiByte(CP_UTF8, 0, wide.data(), size, out.data(), count, nullptr, nullptr);
      return out;
    }

    constexpr int kMaxRedirects = 10; // WinHTTP's own limit

    /**
     * Points `call` at `next`, as on POSIX: another server gets neither the sign-in nor any other header that was
     * meant for the first one, and no body.
     */
    std::expected<void, std::string> Follow(
      Call& call,
      const Target& from,
      const DWORD status,
      std::string next
    )
    {
      if (!EqualNoCase(next.substr(0, 7), "http://") && !EqualNoCase(next.substr(0, 8), "https://")) {
        // A path on the same server.
        const std::size_t server = call.url.find("//");
        const std::string origin = call.url.substr(0, call.url.find_first_of("/?#", server + 2));
        next = next.starts_with("//") ? call.url.substr(0, server) + next
                                      : origin + (next.starts_with("/") ? next : "/" + next);
      }
      Target to;
      if (!Crack(next, to)) {
        return std::unexpected("not a link: " + next);
      }
      if (from.secure && !to.secure) {
        return std::unexpected("refused a redirect from https to plain http: " + next);
      }
      if (status == 303 || ((status == 301 || status == 302) && call.method == "POST")) {
        call.method = "GET"; // as WinHTTP does
        call.body.clear();
      }
      if (from.secure != to.secure || from.port != to.port || _wcsicmp(from.host, to.host) != 0) {
        if (!call.body.empty()) {
          return std::unexpected("refused to send the request's data on to another server: " + next);
        }
        call.headers = HeadersForOtherServer(call.headers);
      }
      call.url = std::move(next);
      return {};
    }
  } // namespace

  void SetDefaultUserAgent(
    std::string agent
  )
  {
    std::lock_guard<std::mutex> lock(gAgentLock);
    gDefaultAgent = std::move(agent);
  }

  /**
   * The rest of a request whose headers are out: `call.body` in pieces, until `call.stop`.
   */
  static bool SendInPieces(
    const HINTERNET request,
    const Call& call
  )
  {
    constexpr std::size_t kPiece = 64u << 10;
    for (std::size_t at = 0; at < call.body.size();) {
      if (*call.stop) {
        ::SetLastError(ERROR_WINHTTP_OPERATION_CANCELLED);
        return false;
      }
      DWORD wrote = 0;
      const auto size = static_cast<DWORD>((std::min)(kPiece, call.body.size() - at));
      if (!::WinHttpWriteData(request, call.body.data() + at, size, &wrote) || wrote == 0) {
        return false;
      }
      at += wrote;
    }
    return true;
  }

  /**
   * One request to one server; `redirect` (when given) hears where its answer sends it on to, without the body.
   */
  static std::expected<void, std::string> RequestOnce(
    const Call& call,
    Target& target,
    long& status,
    std::string& body,
    std::atomic<std::uint64_t>* const received,
    std::atomic<std::uint64_t>* const total,
    std::string* const redirect
  )
  {
    status = 0;
    body.clear();
    if (!Crack(call.url, target)) {
      return std::unexpected("not a link: " + call.url);
    }
    HINTERNET session = ::WinHttpOpen(
      Agent(call.userAgent).c_str(),
      call.direct ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
      WINHTTP_NO_PROXY_NAME,
      WINHTTP_NO_PROXY_BYPASS,
      0
    );
    HINTERNET connection = session != nullptr ? ::WinHttpConnect(session, target.host, target.port, 0) : nullptr;
    HINTERNET request = connection != nullptr ? ::WinHttpOpenRequest(
                                                  connection,
                                                  Widen(call.method).c_str(),
                                                  target.object.c_str(),
                                                  nullptr,
                                                  WINHTTP_NO_REFERER,
                                                  WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                  target.secure ? WINHTTP_FLAG_SECURE : 0
                                                )
                                              : nullptr;
    const std::wstring headers = Widen(call.headers);
    const bool pieces = call.stop != nullptr && !call.body.empty();
    bool ok = request != nullptr && KeepRedirects(request) &&
      ::WinHttpSendRequest(
                request,
                headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                headers.empty() ? 0 : static_cast<DWORD>(-1L),
                call.body.empty() || pieces ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(call.body.data()),
                pieces ? 0 : static_cast<DWORD>(call.body.size()),
                static_cast<DWORD>(call.body.size()),
                0
      ) &&
      (!pieces || SendInPieces(request, call)) && ::WinHttpReceiveResponse(request, nullptr);
    std::string error;
    if (ok) {
      DWORD code = 0;
      DWORD size = sizeof(code);
      ok = ::WinHttpQueryHeaders(
             request,
             WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
             WINHTTP_HEADER_NAME_BY_INDEX,
             &code,
             &size,
             WINHTTP_NO_HEADER_INDEX
           ) != FALSE;
      status = static_cast<long>(code);
      if (ok && redirect != nullptr) {
        *redirect = RedirectOf(request, code);
      }
      // The body's size, when the server says it (for a progress bar).
      DWORD64 length = 0;
      wchar_t lengthText[32]{};
      DWORD lengthSize = sizeof(lengthText);
      if (
        total != nullptr && (redirect == nullptr || redirect->empty()) &&
        ::WinHttpQueryHeaders(
          request,
          WINHTTP_QUERY_CONTENT_LENGTH,
          WINHTTP_HEADER_NAME_BY_INDEX,
          lengthText,
          &lengthSize,
          WINHTTP_NO_HEADER_INDEX
        )
      ) {
        length = _wcstoui64(lengthText, nullptr, 10);
        *total = length;
        // Only a hint: a server's Content-Length can say anything, and a reserve past memory throws on this thread.
        constexpr DWORD64 kMaxReserve = 64ull << 20;
        body.reserve(static_cast<std::size_t>((std::min<DWORD64>)(length, kMaxReserve)));
      }
    }
    if (!ok) {
      error = NoAnswer(call.url.substr(0, call.url.find('/', 8)), ::GetLastError());
    }
    while (ok && (redirect == nullptr || redirect->empty())) {
      DWORD available = 0;
      if (!::WinHttpQueryDataAvailable(request, &available)) {
        error = "the answer broke off";
        ok = false;
        break;
      }
      if (available == 0) {
        break;
      }
      const std::size_t at = body.size();
      body.resize(at + available);
      DWORD read = 0;
      if (!::WinHttpReadData(request, body.data() + at, available, &read)) {
        error = "the answer broke off";
        ok = false;
        break;
      }
      body.resize(at + read);
      if (received != nullptr) {
        *received = body.size();
      }
    }
    if (request != nullptr) {
      ::WinHttpCloseHandle(request);
    }
    if (connection != nullptr) {
      ::WinHttpCloseHandle(connection);
    }
    if (session != nullptr) {
      ::WinHttpCloseHandle(session);
    }
    if (!ok) {
      return std::unexpected(std::move(error));
    }
    return {};
  }

  std::expected<void, std::string> Request(
    const Call& first,
    long& status,
    std::string& body,
    std::atomic<std::uint64_t>* const received,
    std::atomic<std::uint64_t>* const total
  )
  {
    Call call = first;
    for (int hop = 0;; ++hop) {
      Target target;
      std::string redirect;
      const auto sent = RequestOnce(
        call, target, status, body, received, total, call.followRedirects && hop < kMaxRedirects ? &redirect : nullptr
      );
      if (!sent || redirect.empty()) {
        return sent;
      }
      if (auto followed = Follow(call, target, static_cast<DWORD>(status), std::move(redirect)); !followed) {
        return followed;
      }
    }
  }

  struct Stream::State
  {
    std::mutex lock;
    HINTERNET session = nullptr;
    HINTERNET connection = nullptr;
    HINTERNET request = nullptr;
    int idleTimeoutMs = 0;
    long long left = -1; ///< the body's bytes still to come, by its Content-Length; -1 without one
    std::wstring server; ///< whom `connection` goes to

    /**
     * Ends the request alone. WinHTTP keeps its connection for the session's next one when the answer was read whole.
     */
    void DropRequest()
    {
      if (request != nullptr) {
        ::WinHttpCloseHandle(request);
        request = nullptr;
      }
    }

    void Drop()
    {
      for (HINTERNET* handle : {&request, &connection, &session}) {
        if (*handle != nullptr) {
          ::WinHttpCloseHandle(*handle);
          *handle = nullptr;
        }
      }
    }
  };

  Stream::Stream()
    : mState(std::make_unique<State>())
  {}

  Stream::~Stream()
  {
    Close();
  }

  std::expected<long, std::string> Stream::Open(
    const Call& first
  )
  {
    Call call = first;
    // Windows notices late that a server closed a connection nobody used, and fails the request it gave it to: that one
    // goes out once more, on a new one. Any other failure is the answer.
    bool mayRepeat = call.keepConnection && call.body.empty();
    for (int hop = 0;; ++hop) {
      Target target;
      if (!Crack(call.url, target)) {
        Close();
        return std::unexpected("not a link: " + call.url);
      }
      const std::wstring server =
        (target.secure ? L"https://" : L"http://") + std::wstring(target.host) + L":" + std::to_wstring(target.port);
      HINTERNET request = nullptr;
      {
        // Published before the request goes out, so Close from another thread can end a slow answer too.
        std::lock_guard<std::mutex> lock(mState->lock);
        if (call.keepConnection && mState->connection != nullptr && mState->server == server) {
          mState->DropRequest();
        } else {
          mState->Drop();
          mState->session = ::WinHttpOpen(
            Agent(call.userAgent).c_str(),
            call.direct ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0
          );
          if (mState->session != nullptr) {
            mState->connection = ::WinHttpConnect(mState->session, target.host, target.port, 0);
          }
          mState->server = server;
        }
        if (mState->connection != nullptr) {
          mState->request = ::WinHttpOpenRequest(
            mState->connection,
            Widen(call.method).c_str(),
            target.object.c_str(),
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            target.secure ? WINHTTP_FLAG_SECURE : 0
          );
        }
        request = mState->request;
        mState->idleTimeoutMs = call.idleTimeoutMs;
      }
      if (request != nullptr) {
        // An event stream stays quiet between events: no receive timeout (Close ends a wait). A download gives one.
        (void)::WinHttpSetTimeouts(request, 0, 60000, 30000, call.idleTimeoutMs > 0 ? call.idleTimeoutMs : 0);
      }
      const std::wstring headers = Widen(call.headers);
      const bool ok = request != nullptr && KeepRedirects(request) &&
        ::WinHttpSendRequest(
                        request,
                        headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                        headers.empty() ? 0 : static_cast<DWORD>(-1L),
                        call.body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(call.body.data()),
                        static_cast<DWORD>(call.body.size()),
                        static_cast<DWORD>(call.body.size()),
                        0
        ) &&
        ::WinHttpReceiveResponse(request, nullptr);
      if (!ok) {
        const DWORD error = ::GetLastError();
        if (mayRepeat && (error == ERROR_WINHTTP_CONNECTION_ERROR || error == ERROR_WINHTTP_INVALID_SERVER_RESPONSE)) {
          std::lock_guard<std::mutex> lock(mState->lock);
          if (request != nullptr && mState->request == request) { // else Close ended it
            mState->Drop();
            mayRepeat = false;
            --hop;
            continue;
          }
        }
        Close();
        return std::unexpected(NoAnswer(call.url.substr(0, call.url.find('/', 8)), error));
      }
      DWORD code = 0;
      DWORD size = sizeof(code);
      (void)::WinHttpQueryHeaders(
        request,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &code,
        &size,
        WINHTTP_NO_HEADER_INDEX
      );
      if (
        const std::string redirect =
          call.followRedirects && hop < kMaxRedirects ? RedirectOf(request, code) : std::string();
        !redirect.empty()
      ) {
        if (auto followed = Follow(call, target, code, redirect); !followed) {
          Close();
          return std::unexpected(followed.error());
        }
        continue;
      }
      const std::string length = Header("Content-Length");
      {
        std::lock_guard<std::mutex> lock(mState->lock);
        mState->left = !length.empty() && length.find_first_not_of("0123456789") == std::string::npos
          ? std::strtoll(length.c_str(), nullptr, 10)
          : -1;
      }
      return static_cast<long>(code);
    }
  }

  std::expected<std::string, std::string> Stream::Read()
  {
    HINTERNET request = nullptr;
    {
      std::lock_guard<std::mutex> lock(mState->lock);
      request = mState->request;
    }
    if (request == nullptr) {
      return std::unexpected("not open");
    }
    // What has arrived, as soon as anything has: a synchronous WinHttpReadData for a whole buffer can wait for more on
    // an answer without a length that stays open (an event stream), keeping events that came long ago.
    DWORD available = 0;
    if (!::WinHttpQueryDataAvailable(request, &available)) {
      const DWORD error = ::GetLastError();
      return std::unexpected(
        std::string(error == ERROR_WINHTTP_TIMEOUT ? "the answer stalled" : "the answer broke off") + " (error " +
        std::to_string(error) + ")"
      );
    }
    if (available == 0) {
      std::lock_guard<std::mutex> lock(mState->lock);
      if (mState->left > 0) {
        return std::unexpected(std::string("the answer broke off before its length"));
      }
      return std::string(); // the server closed: the body ended
    }
    char buffer[16384];
    DWORD read = 0;
    if (!::WinHttpReadData(request, buffer, std::min<DWORD>(available, sizeof(buffer)), &read)) {
      return std::unexpected("the answer broke off (error " + std::to_string(::GetLastError()) + ")");
    }
    {
      std::lock_guard<std::mutex> lock(mState->lock);
      if (mState->left > 0) {
        mState->left -= std::min<long long>(mState->left, read);
      }
    }
    return std::string(buffer, read);
  }

  std::string Stream::Header(
    const std::string_view name
  ) const
  {
    std::lock_guard<std::mutex> lock(mState->lock);
    if (mState->request == nullptr || name.empty()) {
      return {};
    }
    const std::wstring wide = Widen(std::string(name));
    wchar_t value[512]{};
    DWORD size = sizeof(value);
    if (!::WinHttpQueryHeaders(
          mState->request, WINHTTP_QUERY_CUSTOM, wide.c_str(), value, &size, WINHTTP_NO_HEADER_INDEX
        )) {
      return {};
    }
    std::string out;
    for (DWORD i = 0; i < size / sizeof(wchar_t) && value[i] != 0; ++i) {
      out += value[i] < 128 ? static_cast<char>(value[i]) : '?';
    }
    return out;
  }

  void Stream::Close()
  {
    std::lock_guard<std::mutex> lock(mState->lock);
    mState->Drop();
  }

  namespace
  {
    /**
     * What Finish and the thread that says the goodbye for it share.
     */
    struct Goodbye
    {
      std::mutex lock;
      std::condition_variable changed;
      std::optional<DWORD> result; ///< of WinHttpWebSocketClose
      bool cancelled = false;      ///< Close was called: nobody waits any more
    };
  } // namespace

  struct WebSocket::State
  {
    mutable std::mutex lock;
    HINTERNET session = nullptr;
    HINTERNET connection = nullptr;
    HINTERNET request = nullptr; ///< while Open runs, so Close can end it
    HINTERNET socket = nullptr;
    std::shared_ptr<Goodbye> goodbye; ///< while Finish waits
    int sending = 0;                  ///< the sends under way on `socket`

    /**
     * Closes every handle (the caller holds `lock`). An Open or Receive blocked on one then fails and returns.
     */
    void Drop()
    {
      for (HINTERNET* handle : {&socket, &request, &connection, &session}) {
        if (*handle != nullptr) {
          ::WinHttpCloseHandle(*handle);
          *handle = nullptr;
        }
      }
    }
  };

  WebSocket::WebSocket()
    : mState(std::make_unique<State>())
  {}

  WebSocket::~WebSocket()
  {
    Close();
  }

  bool WebSocket::IsOpen() const
  {
    std::lock_guard<std::mutex> lock(mState->lock);
    return mState->socket != nullptr;
  }

  std::expected<void, std::string> WebSocket::Open(
    const std::string& url,
    const std::string& headers,
    const std::string& userAgent,
    std::string* const serverDate
  )
  {
    Close();
    Target target;
    if (!Crack(url, target)) {
      return std::unexpected("not a link: " + url);
    }
    HINTERNET session = ::WinHttpOpen(
      Agent(userAgent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0
    );
    HINTERNET connection = session != nullptr ? ::WinHttpConnect(session, target.host, target.port, 0) : nullptr;
    HINTERNET request = connection != nullptr ? ::WinHttpOpenRequest(
                                                  connection,
                                                  L"GET",
                                                  target.object.c_str(),
                                                  nullptr,
                                                  WINHTTP_NO_REFERER,
                                                  WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                  target.secure ? WINHTTP_FLAG_SECURE : 0
                                                )
                                              : nullptr;
    {
      // Published before the request goes out, as in Stream::Open.
      std::lock_guard<std::mutex> lock(mState->lock);
      mState->session = session;
      mState->connection = connection;
      mState->request = request;
    }
    const std::wstring wideHeaders = Widen(headers);
    std::string error;
    bool ok = request != nullptr && KeepRedirects(request) &&
      ::WinHttpSetOption(request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0) &&
      ::WinHttpSendRequest(
                request,
                wideHeaders.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : wideHeaders.c_str(),
                wideHeaders.empty() ? 0 : static_cast<DWORD>(-1L),
                WINHTTP_NO_REQUEST_DATA,
                0,
                0,
                0
      ) &&
      ::WinHttpReceiveResponse(request, nullptr);
    if (!ok) {
      error = "no answer from " + url.substr(0, url.find('/', 8)) + " (error " + std::to_string(::GetLastError()) + ")";
    }
    // Nothing below waits for the server.
    std::lock_guard<std::mutex> lock(mState->lock);
    if (mState->request != request) {
      return std::unexpected(std::string("closed")); // Close ran while this opened, and closed the handles
    }
    if (ok) {
      DWORD code = 0;
      DWORD size = sizeof(code);
      (void)::WinHttpQueryHeaders(
        request,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &code,
        &size,
        WINHTTP_NO_HEADER_INDEX
      );
      if (code != 101) {
        error = "the server answered " + std::to_string(code) + " instead of switching to a WebSocket";
        ok = false;
      } else {
        if (serverDate) {
          wchar_t date[64]{};
          DWORD bytes = sizeof(date);
          serverDate->clear();
          if (
            ::WinHttpQueryHeaders(
              request, WINHTTP_QUERY_DATE, WINHTTP_HEADER_NAME_BY_INDEX, date, &bytes, WINHTTP_NO_HEADER_INDEX
            )
          ) {
            // HTTP dates are ASCII.
            for (const wchar_t c : date) {
              if (!c) {
                break;
              }
              serverDate->push_back(static_cast<char>(c));
            }
          }
        }
        mState->socket = ::WinHttpWebSocketCompleteUpgrade(request, 0);
        if (mState->socket == nullptr) {
          error = "the WebSocket upgrade failed (error " + std::to_string(::GetLastError()) + ")";
          ok = false;
        }
      }
    }
    if (!ok) {
      mState->Drop();
      return std::unexpected(std::move(error));
    }
    ::WinHttpCloseHandle(request); // the socket goes on without it
    mState->request = nullptr;
    return {};
  }

  std::expected<void, std::string> WebSocket::SendText(
    const std::string_view text
  )
  {
    return Send(text, true);
  }

  std::expected<void, std::string> WebSocket::SendBinary(
    const std::string_view bytes
  )
  {
    return Send(bytes, false);
  }

  std::expected<void, std::string> WebSocket::Send(
    const std::string_view text,
    const bool utf8
  )
  {
    HINTERNET socket = nullptr;
    {
      std::lock_guard<std::mutex> lock(mState->lock);
      socket = mState->socket;
      if (socket == nullptr) {
        return std::unexpected("no connection");
      }
      ++mState->sending;
    }
    const DWORD result = ::WinHttpWebSocketSend(
      socket,
      utf8 ? WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE : WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE,
      const_cast<char*>(text.data()),
      static_cast<DWORD>(text.size())
    );
    {
      std::lock_guard<std::mutex> lock(mState->lock);
      --mState->sending;
    }
    if (result != NO_ERROR) {
      return std::unexpected("sending failed (error " + std::to_string(result) + ")");
    }
    return {};
  }

  std::expected<WebSocket::Received, std::string> WebSocket::Receive(
    std::string& message,
    bool* const binary
  )
  {
    message.clear();
    HINTERNET socket = nullptr;
    {
      std::lock_guard<std::mutex> lock(mState->lock);
      socket = mState->socket;
    }
    if (socket == nullptr) {
      return std::unexpected("no connection");
    }
    char buffer[65536];
    for (;;) {
      DWORD read = 0;
      WINHTTP_WEB_SOCKET_BUFFER_TYPE type{};
      const DWORD result = ::WinHttpWebSocketReceive(socket, buffer, sizeof(buffer), &read, &type);
      if (result != NO_ERROR) {
        return std::unexpected("the connection broke off (error " + std::to_string(result) + ")");
      }
      if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
        return Received::Closed;
      }
      // As on POSIX: a message of endless fragments would grow without end. FAF's lobby sends far less.
      constexpr std::size_t kMaxMessageBytes = 64u << 20;
      if (message.size() + read > kMaxMessageBytes) {
        return std::unexpected("a WebSocket message over " + std::to_string(kMaxMessageBytes >> 20) + " MB");
      }
      message.append(buffer, read);
      if (
        type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE
      ) {
        if (binary) {
          *binary = type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE;
        }
        return Received::Message;
      }
      // A fragment: the rest of the message follows.
    }
  }

  std::expected<bool, std::string> WebSocket::Finish(
    const std::chrono::milliseconds quiet
  )
  {
    const auto goodbye = std::make_shared<Goodbye>();
    HINTERNET session = nullptr;
    HINTERNET connection = nullptr;
    HINTERNET socket = nullptr;
    {
      std::lock_guard<std::mutex> lock(mState->lock);
      if (mState->socket == nullptr) {
        return false;
      }
      session = std::exchange(mState->session, nullptr);
      connection = std::exchange(mState->connection, nullptr);
      socket = std::exchange(mState->socket, nullptr);
      mState->goodbye = goodbye;
    }
    // WinHttpWebSocketClose sends the close frame and waits for the server's. Without that wait WinHttpCloseHandle
    // resets the connection, and what is still under way is lost: https://github.com/Draiget/scfa-re/issues/932
    // Nothing may end such a call from outside, as a handle must not be closed under it:
    // https://learn.microsoft.com/en-us/windows/win32/api/winhttp/nf-winhttp-winhttpclosehandle#remarks
    // So a thread that nobody waits for owns the handles from here on, and Close only ends the wait for it.
    // WinHTTP counts its limit (10 seconds by default) from the call, also while bytes still leave, and refuses
    // WINHTTP_OPTION_CONNECTION_STATS_V1 for a WebSocket, which would show them. So the limit is long.
    DWORD limit = static_cast<DWORD>(quiet.count() * 20);
    (void)::WinHttpSetOption(socket, WINHTTP_OPTION_WEB_SOCKET_CLOSE_TIMEOUT, &limit, sizeof(limit));
    std::thread([goodbye, session, connection, socket] {
      const DWORD result = ::WinHttpWebSocketClose(socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
      ::WinHttpCloseHandle(socket);
      ::WinHttpCloseHandle(connection);
      ::WinHttpCloseHandle(session);
      const std::lock_guard<std::mutex> lock(goodbye->lock);
      goodbye->result = result;
      goodbye->changed.notify_all();
    }).detach();
    std::optional<DWORD> result;
    {
      std::unique_lock<std::mutex> lock(goodbye->lock);
      goodbye->changed.wait(lock, [&] {
        return goodbye->result || goodbye->cancelled;
      });
      result = goodbye->result;
    }
    {
      std::lock_guard<std::mutex> lock(mState->lock);
      if (mState->goodbye == goodbye) {
        mState->goodbye.reset();
      }
    }
    if (result && *result != NO_ERROR) {
      return std::unexpected("the server didn't answer the goodbye (error " + std::to_string(*result) + ")");
    }
    return result.has_value();
  }

  void WebSocket::Close()
  {
    std::lock_guard<std::mutex> lock(mState->lock);
    if (mState->goodbye) {
      const std::lock_guard<std::mutex> waiting(mState->goodbye->lock);
      mState->goodbye->cancelled = true;
      mState->goodbye->changed.notify_all();
    }
    // Beside a stuck send, or when the system's buffer is full, WinHttpWebSocketShutdown waits for the server: 30
    // seconds and more, measured on Windows Server 2022 and 2025. So it is called on a thread of its own, and only when
    // no send runs. It needs no time where there is room; where there is none, closing the handle ends it.
    //
    // That closes a handle under a running call, which Finish avoids. Here it must be: a Send or Receive that waits on
    // this handle has to return, and nothing else ends it. Both systems were measured to return from a send and from
    // the shutdown at once, with an error. A thread that stands between its look at `cancelled` and its call for longer
    // than Close waits calls with a closed handle.
    if (mState->socket != nullptr && mState->sending == 0) {
      const auto said = std::make_shared<Goodbye>();
      std::thread([said, socket = mState->socket] {
        {
          const std::lock_guard<std::mutex> starting(said->lock);
          if (said->cancelled) {
            return; // Close has given up on it
          }
        }
        const DWORD result = ::WinHttpWebSocketShutdown(socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
        const std::lock_guard<std::mutex> done(said->lock);
        said->result = result;
        said->changed.notify_all();
      }).detach();
      std::unique_lock<std::mutex> waiting(said->lock);
      said->changed.wait_for(waiting, std::chrono::milliseconds(200), [&] {
        return said->result.has_value();
      });
      said->cancelled = true;
    }
    mState->Drop();
  }
} // namespace platform::http
