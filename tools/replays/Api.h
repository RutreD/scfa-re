// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Files.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace scfa::replays
{
  /**
   * FAF's API, which answers only who is signed in. It is asked one thing at a time, with a pause behind each answer.
   * The sign-in is the one of FAF's client, its id and its scopes too: FAF knows no program of this project.
   */
  class Api
  {
  public:
    using Fields = std::vector<std::pair<std::string, std::string>>;

    struct Request
    {
      std::string url;
      Words headers;
      std::optional<std::string> form; ///< what is posted; else it is a plain question
    };

    struct Answer
    {
      int status = 0;
      std::string body;
    };

    /**
     * @param tokens The file with the keys of the account, which SignIn writes and an answer may renew.
     */
    explicit Api(fs::path tokens, double pauseSeconds = 1);
    virtual ~Api() = default;

    /**
     * Prints a link and a code, and waits until somebody confirmed that code in a browser.
     */
    void SignIn();
    /**
     * What the API has at <what>, such as game. Failure when it refuses.
     */
    [[nodiscard]] JsonNode Get(const std::string& what, const Fields& query);
    [[nodiscard]] long long Requests() const;

  protected:
    /**
     * Sends <request>. Failure when the connection broke.
     */
    virtual Answer Send(const Request& request);

  private:
    /**
     * Asks the server of the sign-in. An answer that is no JSON stands in `error`.
     */
    std::pair<int, JsonNode> Post(const std::string& path, const Fields& form);
    void Refresh();
    void Keep(JsonNode tokens) const;
    [[nodiscard]] std::string Token(const std::string& name) const;

    fs::path tokens_;
    double pause_;
    long long requests_ = 0;
  };
} // namespace scfa::replays
