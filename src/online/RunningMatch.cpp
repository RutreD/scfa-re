// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "online/RunningMatch.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

#include "online/Json.h"
#include "platform/FileLock.h"

namespace scfa::online
{
  namespace
  {
    constexpr int kFormat = 1;

    /**
     * A whole number with all its digits; a double can't hold every 64-bit id.
     */
    JsonNode Whole(
      const std::int64_t value
    )
    {
      return JsonDigits(std::to_string(value));
    }

    std::int64_t WholeOf(
      const JsonNode& node,
      const std::string& key,
      const std::int64_t missing
    )
    {
      const JsonNode* const member = node.Get(key);
      if (member == nullptr || member->kind != JsonNode::Kind::Number) {
        return missing;
      }
      return std::strtoll(member->text.c_str(), nullptr, 10);
    }

    /**
     * The matches this game plays, each by its file (one in a game; several in the tests).
     */
    struct HeldMatches
    {
      std::mutex lock;
      std::map<std::filesystem::path, platform::FileLock> files;
    };

    HeldMatches& Held()
    {
      static HeldMatches held;
      return held;
    }

    /**
     * Whether another window of the game plays the file's match. The caller holds `held.lock`.
     */
    bool PlayedElsewhere(
      const HeldMatches& held,
      const std::filesystem::path& file
    )
    {
      if (held.files.contains(file)) {
        return false;
      }
      const std::filesystem::path lock = RunningMatchLockFile(file);
      std::error_code ignored;
      return std::filesystem::exists(lock, ignored) && !platform::FileLock::Take(lock);
    }

    std::expected<void, std::string> WriteMatch(
      const std::filesystem::path& file,
      const RunningMatch& match
    )
    {
      std::error_code error;
      std::filesystem::path part = file;
      part += ".part";
      {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out << RunningMatchText(match);
        out.close();
        if (!out) {
          std::filesystem::remove(part, error);
          return std::unexpected(std::string("the file can't be written"));
        }
      }
      std::filesystem::rename(part, file, error); // replaces the previous one
      if (error) {
        const std::string why = error.message();
        std::filesystem::remove(part, error);
        return std::unexpected(why);
      }
      return {};
    }

    std::optional<RunningMatch> ReadMatch(
      const std::filesystem::path& file
    )
    {
      std::ifstream in(file, std::ios::binary);
      if (!in) {
        return std::nullopt;
      }
      const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      auto match = ReadRunningMatchText(text);
      if (!match) {
        return std::nullopt;
      }
      return std::move(*match);
    }
  } // namespace

  std::filesystem::path RunningMatchLockFile(
    const std::filesystem::path& file
  )
  {
    std::filesystem::path lock = file;
    lock += ".lock";
    return lock;
  }

  bool RunningMatch::CanReturn() const
  {
    if (kind == Kind::Server) {
      return true;
    }
    const auto seated = [](const RunningMatchPeer& peer) {
      return peer.source >= 0;
    };
    return source >= 0 && !keyFile.empty() && !peers.empty() && std::all_of(peers.begin(), peers.end(), seated);
  }

  std::string RunningMatchText(
    const RunningMatch& match
  )
  {
    std::vector<std::pair<std::string, JsonNode>> members;
    members.emplace_back("format", Whole(kFormat));
    members.emplace_back("kind", JsonString(match.kind == RunningMatch::Kind::Server ? "server" : "peers"));
    members.emplace_back("key", JsonString(match.key));
    members.emplace_back("account", JsonString(match.account));
    members.emplace_back("title", JsonString(match.title));
    members.emplace_back("map", JsonString(match.map));
    members.emplace_back("started", Whole(match.startedUnix));
    members.emplace_back("put", JsonBool(match.put));
    if (match.kind == RunningMatch::Kind::Peers) {
      members.emplace_back("mod", JsonString(match.featuredMod));
      members.emplace_back("login", JsonString(match.login));
      members.emplace_back("source", Whole(match.source));
      members.emplace_back("key_file", JsonString(match.keyFile));
      std::vector<JsonNode> args;
      for (const std::string& arg : match.args) {
        args.push_back(JsonString(arg));
      }
      members.emplace_back("args", JsonArray(std::move(args)));
      std::vector<JsonNode> peers;
      for (const RunningMatchPeer& peer : match.peers) {
        std::vector<std::pair<std::string, JsonNode>> entry;
        entry.emplace_back("id", Whole(peer.id));
        entry.emplace_back("login", JsonString(peer.login));
        entry.emplace_back("source", Whole(peer.source));
        entry.emplace_back("offer", JsonBool(peer.offer));
        entry.emplace_back("host", JsonBool(peer.host));
        peers.push_back(JsonObject(std::move(entry)));
      }
      members.emplace_back("peers", JsonArray(std::move(peers)));
      members.emplace_back("alive", Whole(match.aliveUnix));
      members.emplace_back("wait", Whole(match.waitLimit));
      members.emplace_back("away", Whole(match.awayUsed));
    }
    return ToJson(JsonObject(std::move(members)));
  }

  std::expected<RunningMatch, std::string> ReadRunningMatchText(
    const std::string& text
  )
  {
    const auto root = ParseJson(text);
    if (!root) {
      return std::unexpected(root.error());
    }
    if (WholeOf(*root, "format", 0) != kFormat) {
      return std::unexpected(std::string("another build's format"));
    }
    RunningMatch match;
    const std::string kind = root->String("kind");
    if (kind != "server" && kind != "peers") {
      return std::unexpected("an unknown kind of match: " + kind);
    }
    match.kind = kind == "server" ? RunningMatch::Kind::Server : RunningMatch::Kind::Peers;
    match.key = root->String("key");
    if (match.key.empty()) {
      return std::unexpected(std::string("no match in it"));
    }
    match.account = root->String("account");
    match.title = root->String("title");
    match.map = root->String("map");
    match.startedUnix = WholeOf(*root, "started", 0);
    match.put = root->Bool("put");
    match.featuredMod = root->String("mod");
    match.login = root->String("login");
    match.source = static_cast<int>(WholeOf(*root, "source", -1));
    match.keyFile = root->String("key_file");
    match.aliveUnix = WholeOf(*root, "alive", match.aliveUnix);
    match.waitLimit = static_cast<int>(WholeOf(*root, "wait", match.waitLimit));
    match.awayUsed = static_cast<int>(WholeOf(*root, "away", match.awayUsed));
    if (const JsonNode* const args = root->Get("args"); args != nullptr && args->kind == JsonNode::Kind::Array) {
      for (const JsonNode& arg : args->items) {
        match.args.push_back(arg.text);
      }
    }
    if (const JsonNode* const peers = root->Get("peers"); peers != nullptr && peers->kind == JsonNode::Kind::Array) {
      for (const JsonNode& entry : peers->items) {
        RunningMatchPeer peer;
        peer.id = WholeOf(entry, "id", 0);
        peer.login = entry.String("login");
        peer.source = static_cast<int>(WholeOf(entry, "source", -1));
        peer.offer = entry.Bool("offer");
        peer.host = entry.Bool("host");
        match.peers.push_back(std::move(peer));
      }
    }
    return match;
  }

  std::expected<void, std::string> SaveRunningMatch(
    const std::filesystem::path& file,
    const RunningMatch& match
  )
  {
    std::error_code ignored;
    std::filesystem::create_directories(file.parent_path(), ignored);
    HeldMatches& held = Held();
    const std::scoped_lock guard(held.lock);
    if (!held.files.contains(file)) {
      auto lock = platform::FileLock::Take(RunningMatchLockFile(file));
      for (int again = 0; !lock && again < 5; ++again) { // another window may only be looking (PlayedElsewhere)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        lock = platform::FileLock::Take(RunningMatchLockFile(file));
      }
      if (!lock) {
        return std::unexpected(std::string("another window of the game plays a match"));
      }
      held.files.emplace(file, std::move(*lock));
    }
    return WriteMatch(file, match);
  }

  std::optional<RunningMatch> LoadRunningMatch(
    const std::filesystem::path& file
  )
  {
    HeldMatches& held = Held();
    const std::scoped_lock guard(held.lock);
    if (PlayedElsewhere(held, file)) {
      return std::nullopt;
    }
    return ReadMatch(file);
  }

  void ForgetRunningMatch(
    const std::filesystem::path& file
  )
  {
    HeldMatches& held = Held();
    const std::scoped_lock guard(held.lock);
    if (PlayedElsewhere(held, file)) {
      return;
    }
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
    held.files.erase(file);
  }

  void PutRunningMatch(
    const std::filesystem::path& file
  )
  {
    HeldMatches& held = Held();
    const std::scoped_lock guard(held.lock);
    if (PlayedElsewhere(held, file)) {
      return;
    }
    if (auto match = ReadMatch(file); match && !match->put) {
      match->put = true;
      (void)WriteMatch(file, *match); // at worst it asks once more
    }
  }

  void LetRunningMatchGo(
    const std::filesystem::path& file
  )
  {
    HeldMatches& held = Held();
    const std::scoped_lock guard(held.lock);
    held.files.erase(file);
  }
} // namespace scfa::online
