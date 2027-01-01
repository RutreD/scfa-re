// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Recording.h"

#include "online/FafReplay.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <functional>

namespace scfa::replays
{
  namespace
  {
    constexpr unsigned char kAdvance = 0;
    constexpr unsigned char kSetSource = 1;
    constexpr unsigned char kChecksum = 3;
    constexpr std::size_t kMessageHead = 3; ///< its kind and its size

    [[noreturn]] void Ends()
    {
      throw Failure("the recording ends in its head");
    }

    unsigned char ByteAt(
      const std::string& stream,
      std::size_t at
    )
    {
      if (at >= stream.size()) {
        Ends();
      }
      return static_cast<unsigned char>(stream[at]);
    }

    std::int32_t NumberAt(
      std::string_view stream,
      std::size_t at
    )
    {
      std::int32_t value = 0;
      if (at > stream.size() || stream.size() - at < sizeof(value)) {
        Ends();
      }
      std::memcpy(&value, stream.data() + at, sizeof(value)); // low byte first, as each system of ours has it
      return value;
    }

    /**
     * Behind the next <end>.
     */
    std::size_t After(
      const std::string& stream,
      std::size_t at,
      char end
    )
    {
      const std::size_t found = stream.find(end, at);
      if (found == std::string::npos) {
        Ends();
      }
      return found + 1;
    }

    /**
     * Behind the table at <at>, which has its size before it.
     */
    std::size_t AfterTable(
      const std::string& stream,
      std::size_t at
    )
    {
      const std::int32_t size = NumberAt(stream, at);
      if (size < 0) {
        throw Failure("a table of the recording has no size");
      }
      return at + 4 + static_cast<std::size_t>(size);
    }

    /**
     * Hands out each message from <at> on, with the place behind it, until <each> has enough.
     */
    void EachMessage(
      const std::string& stream,
      std::size_t at,
      const std::function<bool(unsigned char kind, std::string_view body, std::size_t behind)>& each
    )
    {
      while (at + kMessageHead <= stream.size()) {
        const std::size_t size = ByteAt(stream, at + 1) | std::size_t{ByteAt(stream, at + 2)} << 8;
        if (size < kMessageHead) {
          throw Failure(std::format("the message at {} has a wrong size", at));
        }
        const std::string_view body =
          std::string_view(stream).substr(at + kMessageHead, std::min(size, stream.size() - at) - kMessageHead);
        if (!each(ByteAt(stream, at), body, at + size)) {
          return;
        }
        at += size;
      }
      if (at != stream.size()) {
        throw Failure("the recording ends in a message");
      }
    }

    /**
     * The table that the lobby wrote at <at>; an empty one when it can't be read.
     */
    JsonNode ScenarioAt(
      const std::string& stream,
      std::size_t at
    )
    {
      JsonNode scenario;
      at += 4;
      return online::ReadLuaValue(stream, at, scenario) && scenario.kind == JsonNode::Kind::Object ? scenario
                                                                                                   : Object({});
    }

    JsonNode UnitCap(
      const JsonNode* cap
    )
    {
      if (cap == nullptr || (cap->kind != JsonNode::Kind::Number && cap->kind != JsonNode::Kind::String)) {
        return {}; // the lobby didn't set it
      }
      try {
        const double value = cap->kind == JsonNode::Kind::Number ? cap->number : NumberOf(Strip(cap->text));
        return std::isfinite(value) ? Whole(static_cast<long long>(value)) : JsonNode{};
      } catch (const Failure&) {
        return {};
      }
    }

    JsonNode MapSize(
      const JsonNode* size
    )
    {
      if (size == nullptr || size->kind != JsonNode::Kind::Object) {
        return {};
      }
      const auto shown = [](const JsonNode* side) {
        return side != nullptr && side->kind == JsonNode::Kind::Number ? Real(side->number)
          : side != nullptr                                            ? *side
                                                                       : JsonNode{};
      };
      if (size->Get("1") != nullptr) {
        return online::JsonArray({shown(size->Get("1")), shown(size->Get("2"))});
      }
      std::vector<JsonNode> sides;
      for (const auto& [_, side] : size->members) {
        if (sides.size() < 2) {
          sides.push_back(shown(&side));
        }
      }
      return online::JsonArray(std::move(sides));
    }
  } // namespace

  std::string StreamOf(
    std::string bytes
  )
  {
    if (!bytes.starts_with('{')) {
      return bytes;
    }
    auto file = online::DecodeFafReplay(bytes);
    if (!file) {
      throw Failure(file.error());
    }
    return std::move(file->stream);
  }

  std::string AsVersion(
    std::string stream,
    std::string_view version
  )
  {
    const std::string head = ReadHead(stream).version;
    const std::size_t at = head.rfind('.') + 1;
    if (version.size() != head.size() - at || version.find_first_not_of("0123456789") != std::string_view::npos) {
      throw Failure(std::format("'{}' is no version in place of the one of '{}'", version, head));
    }
    return stream.replace(at, version.size(), version);
  }

  std::string OnMap(
    std::string stream,
    std::string_view from,
    std::string_view to
  )
  {
    if (from.empty() || from.size() != to.size()) {
      throw Failure(std::format("'{}' and '{}' are not of one length", from, to));
    }
    std::size_t found = 0;
    for (std::size_t at = stream.find(from); at != std::string::npos; at = stream.find(from, at + to.size())) {
      stream.replace(at, to.size(), to);
      ++found;
    }
    if (found == 0) {
      throw Failure(std::format("the recording names no '{}'", from));
    }
    return stream;
  }

  Head ReadHead(
    const std::string& stream
  )
  {
    Head head;
    const std::size_t versionEnd = After(stream, 0, '\0');
    head.version = FromLatin1(std::string_view(stream).substr(0, versionEnd - 1));
    const std::size_t line = stream.find("Replay v");
    const std::size_t lineEnd = line == std::string::npos ? line : stream.find("\r\n", line);
    if (lineEnd == std::string::npos || lineEnd > 8192) {
      throw Failure("no replay map line");
    }
    const std::size_t mapEnd = After(stream, lineEnd + 2, '\0');
    head.scenario = FromLatin1(std::string_view(stream).substr(lineEnd + 2, mapEnd - 1 - (lineEnd + 2)));
    const std::string lower = Lower(head.scenario);
    if (
      const std::size_t end = lower.find('/', 6); lower.starts_with("/maps/") && end != std::string::npos && end > 6
    ) {
      head.map = lower.substr(6, end - 6);
    }
    if (std::string_view(stream).substr(mapEnd, 4) != std::string_view("\r\n\x1a\0", 4)) {
      throw Failure("unexpected bytes after the map line");
    }

    const std::size_t mods = mapEnd + 4;
    const std::size_t scenarioAt = AfterTable(stream, mods);
    std::size_t at = mods + 4;
    JsonNode table;
    if (!online::ReadLuaValue(stream, at, table) || table.kind != JsonNode::Kind::Object) {
      throw Failure("the table of the sim mods can't be read");
    }
    for (const auto& [_, mod] : table.members) {
      if (mod.kind == JsonNode::Kind::Object) {
        const JsonNode* const version = mod.Get("version");
        const bool numbered = version != nullptr && version->kind == JsonNode::Kind::Number;
        head.mods.push_back({FromLatin1(mod.String("name")), numbered ? std::optional(version->number) : std::nullopt});
      }
    }

    const JsonNode scenario = ScenarioAt(stream, scenarioAt);
    const JsonNode* const options = scenario.Get("Options");
    const bool optioned = options != nullptr && options->kind == JsonNode::Kind::Object;
    head.matchmaker = optioned && options->Get("Divisions") != nullptr;
    head.game = Object(
      {{"unit_cap", UnitCap(optioned ? options->Get("UnitCap") : nullptr)}, {"map_size", MapSize(scenario.Get("size"))}}
    );
    try {
      std::vector<JsonNode> armies = ReadStart(stream).armies;
      if (std::ranges::all_of(armies, [](const JsonNode& army) {
        return army.kind == JsonNode::Kind::Object;
      })) {
        std::erase_if(armies, [](const JsonNode& army) {
          return Says(army.Get("Civilian"));
        });
        Set(head.game, "armies", Whole(std::ssize(armies)));
        Set(head.game, "ai_armies", Whole(std::ranges::count_if(armies, [](const JsonNode& army) {
          return !Says(army.Get("Human"));
        })));
      }
    } catch (const Failure&) {
      // The head of a damaged stream: the engine is its judge, and the model does without these numbers.
    }
    return head;
  }

  Start ReadStart(
    const std::string& stream
  )
  {
    // The engine's version, "\r\n", "Replay v1.9\r\n", the map's path, "\r\n\x1a", the sim mods, the scenario.
    std::size_t at = After(stream, After(stream, 0, '\0'), '\0') + 13;
    at = After(stream, After(stream, at, '\0'), '\0');
    at = AfterTable(stream, AfterTable(stream, at));
    Start start;
    const unsigned char clients = ByteAt(stream, at++);
    for (unsigned n = 0; n < clients; ++n) {
      const std::size_t end = After(stream, at, '\0');
      start.clients.push_back(stream.substr(at, end - 1 - at));
      at = end + 4; // how often each may still pause
    }
    const unsigned char armies = ByteAt(stream, at + 1); // behind whether cheats are on
    at += 2;
    for (unsigned n = 0; n < armies; ++n) {
      std::size_t inside = at + 4;
      JsonNode army;
      const bool read = online::ReadLuaValue(stream, inside, army);
      start.armies.push_back(read ? std::move(army) : JsonNode{});
      at = After(stream, AfterTable(stream, at), '\xff'); // the clients that command it
    }
    start.commands = at + 4; // the seed
    return start;
  }

  long long BeatsOf(
    const std::string& stream
  )
  {
    long long beats = 0;
    EachMessage(stream, ReadStart(stream).commands, [&](unsigned char kind, std::string_view body, std::size_t) {
      beats += kind == kAdvance ? NumberAt(body, 0) : 0;
      return true;
    });
    return beats;
  }

  Checksums ChecksumsOf(
    const std::string& stream
  )
  {
    const Start start = ReadStart(stream);
    std::string client = "None";
    Checksums recorded;
    EachMessage(stream, start.commands, [&](unsigned char kind, std::string_view body, std::size_t) {
      if (kind == kSetSource && !body.empty()) {
        const auto source = static_cast<unsigned char>(body[0]);
        client = source < start.clients.size() ? start.clients[source] : std::to_string(source);
      } else if (kind == kChecksum) {
        const long long beat = NumberAt(body, 16);
        std::string checksum;
        for (const char byte : body.substr(0, 16)) {
          checksum += std::format("{:02x}", static_cast<unsigned char>(byte));
        }
        auto& all = recorded[beat];
        auto one = std::ranges::find(all, checksum, &std::pair<std::string, Words>::first);
        if (one == all.end()) {
          one = all.insert(one, {checksum, {}});
        }
        one->second.push_back(client);
      }
      return true;
    });
    return recorded;
  }

  std::string CutAt(
    const std::string& stream,
    long long beats
  )
  {
    long long now = 0;
    std::size_t end = 0;
    EachMessage(stream, ReadStart(stream).commands, [&](unsigned char kind, std::string_view body, std::size_t behind) {
      now += kind == kAdvance ? NumberAt(body, 0) : 0;
      if (kind == kAdvance && now >= beats) {
        end = behind;
      }
      return end == 0;
    });
    if (end == 0) {
      throw Failure(std::format("the recording has {} beats, not {}", now, beats));
    }
    return stream.substr(0, end);
  }

  bool LiveGameSplit(
    const Checksums& recorded,
    long long beat,
    const std::string& sim,
    const std::string& theirs
  )
  {
    const auto all = recorded.find(beat);
    return theirs != sim && all != recorded.end() &&
      std::ranges::contains(all->second, sim, &std::pair<std::string, Words>::first);
  }
} // namespace scfa::replays
