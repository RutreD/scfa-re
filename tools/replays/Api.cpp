// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Api.h"

#include "Faf.h"

#include <chrono>
#include <format>
#include <thread>

namespace scfa::replays
{
  namespace
  {
    const std::string kSignIn = "https://hydra.faforever.com";
    const std::string kData = "https://api.faforever.com/data/";
    /**
     * Of FAF's client: application-prod.yml and api/TokenRetriever.java of downlords-faf-client.
     */
    constexpr const char* kClient = "2e8808cf-5889-469b-b2c3-01f0cc58c4af";
    constexpr const char* kScopes = "openid offline public_profile";

    std::string Encoded(
      const Api::Fields& fields,
      std::string_view safe
    )
    {
      Words words;
      for (const auto& [name, value] : fields) {
        words.push_back(Quoted(name, safe) + "=" + Quoted(value, safe));
      }
      return Join(words, "&");
    }

    /**
     * A line of a file with options for curl.
     */
    std::string Line(
      std::string_view option,
      std::string_view value
    )
    {
      std::string line = std::format("{} = \"", option);
      for (const char letter : value) {
        line += letter == '"' || letter == '\\' ? std::string{'\\', letter} : std::string(1, letter);
      }
      return line + "\"\n";
    }

    void Wait(
      double seconds
    )
    {
      std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    }
  } // namespace

  Api::Api(
    fs::path tokens,
    double pauseSeconds
  )
    : tokens_(std::move(tokens))
    , pause_(pauseSeconds)
  {}

  long long Api::Requests() const
  {
    return requests_;
  }

  Api::Answer Api::Send(
    const Request& request
  )
  {
    // Everybody on this computer sees the command line of a program, so the keys go to curl in a file. The folder is
    // open to this user alone, and the answer lies in it too: it may be new keys.
    const TemporaryFolder folder("scfa-api");
    std::string options;
    for (const std::string& header : request.headers) {
      options += Line("header", header);
    }
    if (request.form) {
      options += Line("data", *request.form);
    }
    Save(folder / "options", options);
    std::string why;
    const int status = AskCurl(request.url, {"--config", TextOf(folder / "options")}, folder / "answer", why);
    if (status == 0) {
      throw Failure(std::format("{}: {}", request.url, why));
    }
    return {status, LoadIfThere(folder / "answer").value_or("")};
  }

  std::pair<int, JsonNode> Api::Post(
    const std::string& path,
    const Fields& form
  )
  {
    const Answer answer = Send({kSignIn + path, {"Accept: application/json"}, Encoded(form, "")});
    auto json = online::ParseJson(answer.body);
    return {answer.status, json ? std::move(*json) : Object({{"error", online::JsonString(Left(answer.body, 200))}})};
  }

  void Api::Keep(
    JsonNode tokens
  ) const
  {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const auto lasts = static_cast<long long>(tokens.Number("expires_in"));
    Set(tokens, "expires_at", Whole(std::chrono::duration_cast<std::chrono::seconds>(now).count() + lasts));
    SaveSecret(tokens_, Written(tokens));
  }

  std::string Api::Token(
    const std::string& name
  ) const
  {
    if (!fs::is_regular_file(tokens_)) {
      throw Failure(std::format("nobody is signed in ({}): run `scfa_replays corpus login`", TextOf(tokens_)));
    }
    const std::string token = LoadJson(tokens_).String(name);
    if (token.empty()) { // without a word of what the file has
      throw Failure(std::format("{} has no {}: run `scfa_replays corpus login`", TextOf(tokens_), name));
    }
    return token;
  }

  void Api::SignIn()
  {
    const auto [status, device] = Post("/oauth2/device/auth", {{"client_id", kClient}, {"scope", kScopes}});
    if (status != 200) {
      throw Failure(std::format("the sign-in was refused: {} {}", status, Written(device)));
    }
    const std::string link = device.String("verification_uri_complete");
    const long long lasts = WholeIn(device, "expires_in");
    Say(
      std::format(
        "Open this link, sign in and confirm the code:\n  {}\ncode: {}\n(waiting up to {} s)",
        link.empty() ? device.String("verification_uri") : link,
        device.String("user_code"),
        lasts
      )
    );
    const Fields form = {
      {"device_code", device.String("device_code")},
      {"client_id", kClient},
      {"grant_type", "urn:ietf:params:oauth:grant-type:device_code"},
    };
    double between = device.Number("interval", 5);
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(lasts);
    while (std::chrono::steady_clock::now() < end) {
      Wait(between);
      const auto [came, tokens] = Post("/oauth2/token", form);
      if (came == 200) {
        Keep(tokens);
        Say("tokens written to " + TextOf(tokens_));
        return;
      }
      const std::string error = tokens.String("error");
      if (error == "slow_down") {
        between += 5;
      } else if (error != "authorization_pending") {
        throw Failure("the sign-in failed: " + error);
      }
    }
    throw Failure("the code expired before it was confirmed");
  }

  void Api::Refresh()
  {
    const auto [status, tokens] = Post(
      "/oauth2/token",
      {{"grant_type", "refresh_token"}, {"client_id", kClient}, {"refresh_token", Token("refresh_token")}}
    );
    if (status != 200) {
      throw Failure(
        std::format("the sign-in can't be renewed: {}; run `scfa_replays corpus login` again", tokens.String("error"))
      );
    }
    Keep(tokens);
  }

  JsonNode Api::Get(
    const std::string& what,
    const Fields& query
  )
  {
    const std::string url = kData + what + "?" + Encoded(query, "=;,()*");
    for (bool renewed = false;; renewed = true) {
      ++requests_;
      const Answer answer =
        Send({url, {"Authorization: Bearer " + Token("access_token"), "Accept: application/vnd.api+json"}, {}});
      if (answer.status == 401 && !renewed) {
        Refresh(); // a key lasts an hour
        continue;
      }
      if (answer.status != 200) {
        throw Failure(std::format("{} -> HTTP {} {}", url, answer.status, Left(answer.body, 300)));
      }
      auto json = online::ParseJson(answer.body);
      if (!json) {
        throw Failure(std::format("{}: {}", url, json.error()));
      }
      Wait(pause_);
      return std::move(*json);
    }
  }
} // namespace scfa::replays
