// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation (in-game launcher plan, WP1): HTTPS requests and WebSocket connections, one
 * interface with one implementation per platform, for the map editor's FAF vault and the game's launcher.
 *
 * - Windows (src/platform/windows/HttpWindows.cpp): WinHTTP, so the system's proxy settings and certificate store
 *   apply. The request code is the map editor's (src/editor/doc/EdHttp.cpp before WP1), unchanged.
 * - POSIX (src/platform/posix/HttpPosix.cpp): HTTP/1.1 over BSD sockets, TLS by Mbed TLS.
 */

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <string_view>

/**
 * GUARDED(platform): a request to a web server.
 * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/network.md#web-request
 * - **Differs:** Windows has WinHTTP with its proxies and certificates, elsewhere it is code of this repository.
 * - **Right:** the same request, over TLS where the program has it. The headless program and the server have none on
 *   Linux.
 * - **Use:** platform::http.
 * - **Never:** a wait for an answer on the thread of the frame or of the simulation.
 * - **Test:** ResumableDownload.AConnectionThatBreaksOffGoesOnFromWhereItStopped
 */
namespace platform::http
{
  /**
   * One request: GET without a body, POST (or any method) with one.
   */
  struct Call
  {
    std::string method = "GET";
    std::string url;
    /**
     * Extra request headers, each ending in "\r\n" (`Authorization: Bearer ...\r\n`).
     */
    std::string headers;
    std::string body;
    /**
     * The User-Agent; empty: the process's default (SetDefaultUserAgent).
     */
    std::string userAgent;
    /**
     * Stream only: how long a Read waits for the next bytes before it fails, in milliseconds. 0: no limit, for an
     * event stream that stays quiet between events. A download sets it, so a link that went dead without a word
     * (a network that dropped away) fails and can go again instead of waiting for ever.
     */
    int idleTimeoutMs = 0;
    /**
     * Request only: with it the body goes out in pieces, each with its own time limit, so a large one also gets through
     * a slow connection; once it is true the rest is given up. Null: the body goes in one piece.
     */
    const std::atomic<bool>* stop = nullptr;
    /**
     * Whether an answer that names another address is followed there. Off for a server that isn't trusted to choose
     * one: its 301 to 308 is then the answer.
     */
    bool followRedirects = true;
    /**
     * Past any proxy of the system: for a computer on this network, which a proxy need not reach.
     */
    bool direct = false;
    /**
     * Stream only, without a body: when the stream's last answer came from the same server and was read to its end, its
     * connection carries this request too, and stays for the next one. For many small downloads in a row, where a new
     * connection each time takes longer than the bytes. Windows may reuse one without it, from another stream too.
     */
    bool keepConnection = false;
  };

  /**
   * The User-Agent of requests that don't name one. "scfa-re map editor" until a program sets its own (the editor's
   * requests have always sent that text).
   */
  void SetDefaultUserAgent(std::string agent);

  /**
   * Runs `call`; the response's status and body come back whatever the status. The error when there was no answer at
   * all (no network, a broken link).
   */
  [[nodiscard]] std::expected<void, std::string> Request(
    const Call& call,
    long& status,
    std::string& body,
    std::atomic<std::uint64_t>* received = nullptr,
    std::atomic<std::uint64_t>* total = nullptr
  );

  /**
   * A response read as it comes (Server-Sent Events, a large download): Open sends the request and reads the status,
   * Read returns the next part of the body. Close from another thread ends a blocked Read.
   */
  class Stream
  {
  public:
    Stream();
    ~Stream();
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;

    /**
     * Sends `call`; the HTTP status once the server answered.
     */
    [[nodiscard]] std::expected<long, std::string> Open(const Call& call);
    /**
     * The next part of the body (empty: the body ended). A body that ends before the length its answer said is an
     * error, not an end: the connection broke off.
     */
    [[nodiscard]] std::expected<std::string, std::string> Read();
    /**
     * A header of the answer Open read (`Content-Length`, `Content-Range`; any case), or empty without it.
     */
    [[nodiscard]] std::string Header(std::string_view name) const;
    void Close();

  private:
    struct State;
    std::unique_ptr<State> mState;
  };

  /**
   * A WebSocket client (`ws://` or `wss://`), text messages in and out. One thread may block in Receive while another
   * sends; Close from any thread ends a blocked Receive.
   */
  class WebSocket
  {
  public:
    enum class Received
    {
      Message,
      Closed,
    };

    WebSocket();
    ~WebSocket();
    WebSocket(const WebSocket&) = delete;
    WebSocket& operator=(const WebSocket&) = delete;

    /**
     * Connects and upgrades. `headers` as in Call; the error names the HTTP status when the server refused.
     */
    [[nodiscard]] std::expected<void, std::string> Open(
      const std::string& url,
      const std::string& headers = {},
      const std::string& userAgent = {},
      std::string* serverDate = nullptr
    );
    /**
     * One whole text message.
     */
    [[nodiscard]] std::expected<void, std::string> SendText(std::string_view text);
    /**
     * One whole binary message.
     */
    [[nodiscard]] std::expected<void, std::string> SendBinary(std::string_view bytes);
    /**
     * Blocks until one whole message (text or binary) has come, the server closed, or the connection failed.
     * When requested, binary distinguishes binary data from text on a complete message.
     */
    [[nodiscard]] std::expected<Received, std::string> Receive(std::string& message, bool* binary = nullptr);
    /**
     * @brief Says goodbye: sends a normal close and waits for the server's, so that what was sent before arrives. The
     * connection is closed afterwards.
     *
     * It takes as long as something moves, however slow the connection is. Without an answer it ends when nothing has
     * moved for `quiet`, neither way. Windows doesn't tell what a WebSocket has still to send, only that this is little
     * (about 150 KB): there it ends after 20 times `quiet`.
     * What else the server still sends is thrown away.
     * @pre No other thread sends or receives.
     * @return True when the server's close has come; false when Close ended the wait or there was no connection. An
     * error when none came: what was sent may not all have arrived.
     * @note No receipt: it says that the server's WebSocket has closed, for whatever reason, not what its program has
     * done with the bytes.
     */
    [[nodiscard]] std::expected<bool, std::string> Finish(std::chrono::milliseconds quiet = std::chrono::seconds(30));
    /**
     * Ends the connection and waits for no server: a Send, Receive or Finish that is under way in another thread
     * returns. The server is told by a normal close where there is room for it; Windows gets 200 ms to find some. Safe
     * to call more than once. On Windows a goodbye that Finish has begun goes on, with nobody waiting for it.
     * @warning What was sent just before may not arrive: Finish waits for that.
     */
    void Close();
    [[nodiscard]] bool IsOpen() const;

  private:
    [[nodiscard]] std::expected<void, std::string> Send(std::string_view bytes, bool utf8);

    struct State;
    std::unique_ptr<State> mState;
  };
} // namespace platform::http
