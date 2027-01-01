// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// A small HTTP/1.1 server on 127.0.0.1 for scfa-re-setup's tests: one connection at a time, each answered by the
// test's handler and closed. It stands in for FAF's sign-in, FAF's API and content server, and GitHub's releases.

#include <gtest/gtest.h>

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "online/link/LinkSocket.h"

namespace scfa::setup::test
{
  /**
   * A listener on a free port of 127.0.0.1. A busy computer refuses one now and then; a link with port 0 would then
   * lead to whatever answers at port 80.
   */
  inline scfa::online::link::SocketHandle ListenLocal()
  {
    namespace net = scfa::online::link;
    (void)net::SocketsInit();
    for (int tried = 0; tried < 50; ++tried) {
      net::SocketHandle listener = net::ListenTcp("127.0.0.1", 0);
      if (listener != net::kInvalidSocket && net::LocalPort(listener) != 0) {
        return listener;
      }
      net::CloseSocket(listener);
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ADD_FAILURE() << "no port to listen on (error " << net::LastSocketError() << ")";
    return net::kInvalidSocket;
  }

  struct Request
  {
    std::string method;
    std::string path;                           ///< without the query
    std::string query;                          ///< after '?', as sent
    std::map<std::string, std::string> headers; ///< names in lowercase
    std::string body;

    [[nodiscard]] std::string Header(
      const std::string& name
    ) const
    {
      const auto found = headers.find(name);
      return found != headers.end() ? found->second : std::string();
    }
  };

  struct Response
  {
    int status = 200;
    std::string body;
    std::string headers; ///< extra lines, each ending in "\r\n"
    /**
     * Send the headers (with the whole body's length) and only this much of the body, then close: a broken link.
     */
    std::size_t cutAfter = static_cast<std::size_t>(-1);
  };

  class TestServer
  {
  public:
    using Handler = std::function<Response(const Request&)>;

    explicit TestServer(
      Handler handler
    )
      : mHandler(std::move(handler))
    {
      namespace net = scfa::online::link;
      mListener = ListenLocal();
      mPort = net::LocalPort(mListener);
      mThread = std::thread([this] {
        for (;;) {
          net::SocketHandle client = ::accept(mListener, nullptr, nullptr);
          if (client == net::kInvalidSocket || mStopping.load()) {
            net::CloseSocket(client);
            return;
          }
          net::NoSigPipe(client);
          Serve(client);
          net::CloseSocket(client);
        }
      });
    }

    ~TestServer()
    {
      namespace net = scfa::online::link;
      mStopping = true;
      if (mListener != net::kInvalidSocket) {
        // A connection of its own ends the wait in accept: closing the listener doesn't on Linux.
        net::SocketHandle wake = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        const sockaddr_in address = net::MakeAddress("127.0.0.1", mPort);
        (void)::connect(wake, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
        if (mThread.joinable()) {
          mThread.join();
        }
        net::CloseSocket(wake);
      }
      net::CloseSocket(mListener);
      if (mThread.joinable()) {
        mThread.join();
      }
    }

    TestServer(const TestServer&) = delete;
    TestServer& operator=(const TestServer&) = delete;

    [[nodiscard]] std::string Url() const
    {
      return "http://127.0.0.1:" + std::to_string(mPort);
    }

  private:
    void Serve(
      const scfa::online::link::SocketHandle client
    )
    {
      namespace net = scfa::online::link;
      std::string head;
      char c = 0;
      while (!head.ends_with("\r\n\r\n") && ::recv(client, &c, 1, 0) == 1) {
        head += c;
      }
      Request request;
      const std::size_t lineEnd = head.find("\r\n");
      const std::string line = head.substr(0, lineEnd);
      const std::size_t space = line.find(' ');
      const std::size_t space2 = line.find(' ', space + 1);
      if (space == std::string::npos || space2 == std::string::npos) {
        return;
      }
      request.method = line.substr(0, space);
      std::string target = line.substr(space + 1, space2 - space - 1);
      if (const std::size_t q = target.find('?'); q != std::string::npos) {
        request.query = target.substr(q + 1);
        target.resize(q);
      }
      request.path = target;
      for (std::size_t at = lineEnd + 2; at < head.size();) {
        const std::size_t end = head.find("\r\n", at);
        if (end == std::string::npos || end == at) {
          break;
        }
        const std::string header = head.substr(at, end - at);
        if (const std::size_t colon = header.find(':'); colon != std::string::npos) {
          std::string name = header.substr(0, colon);
          for (char& ch : name) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
          }
          std::string value = header.substr(colon + 1);
          while (!value.empty() && value.front() == ' ') {
            value.erase(0, 1);
          }
          request.headers[name] = value;
        }
        at = end + 2;
      }
      if (const std::string length = request.Header("content-length"); !length.empty()) {
        request.body.resize(static_cast<std::size_t>(std::stoull(length)));
        std::size_t got = 0;
        while (got < request.body.size()) {
          const int n = ::recv(client, request.body.data() + got, static_cast<int>(request.body.size() - got), 0);
          if (n <= 0) {
            return;
          }
          got += static_cast<std::size_t>(n);
        }
      }
      const Response response = mHandler(request);
      std::string text = "HTTP/1.1 " + std::to_string(response.status) +
        " X\r\nContent-Length: " + std::to_string(response.body.size()) + "\r\nConnection: close\r\n" +
        response.headers + "\r\n";
      text += response.cutAfter < response.body.size() ? response.body.substr(0, response.cutAfter) : response.body;
      (void)net::SendAll(client, text.data(), text.size());
      if (response.cutAfter < response.body.size()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50)); // the bytes reach the client before the close
      }
    }

    Handler mHandler;
    scfa::online::link::SocketHandle mListener = scfa::online::link::kInvalidSocket;
    std::uint16_t mPort = 0;
    std::atomic<bool> mStopping{false};
    std::thread mThread;
  };
} // namespace scfa::setup::test
