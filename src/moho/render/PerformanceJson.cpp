// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "moho/render/PerformanceJson.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <concepts>
#include <utility>

#include "moho/render/PerformanceReading.h"
#include "netlink/Json.h"

namespace moho::perfpanel
{
  namespace
  {
    using scfa::netlink::JsonValue;

    template <std::size_t N>
    JsonValue Object(
      std::pair<std::string, JsonValue> (&&fields)[N]
    )
    {
      auto result = JsonValue::Object();
      for (auto& [key, value] : fields) {
        result.Set(std::move(key), std::move(value));
      }
      return result;
    }

    template <typename T>
    JsonValue DecimalString(
      T value
    )
    {
      char digits[32];
      const auto end = std::to_chars(digits, digits + sizeof(digits), value).ptr;
      return std::string_view(digits, end);
    }

    JsonValue Number(
      double value,
      bool known = true
    )
    {
      if (!known || !std::isfinite(value)) {
        return {};
      }
      // JsonValue(double) also casts to int64_t. Preserve values outside its safe range as decimal strings.
      return value >= -0x1p63 && value < 0x1p63 ? JsonValue(value) : DecimalString(value);
    }

    template <std::integral T>
    JsonValue Number(
      T value,
      bool known = true
    )
    {
      if (!known) {
        return {};
      }
      return std::in_range<std::int64_t>(value) ? JsonValue(static_cast<std::int64_t>(value)) : DecimalString(value);
    }

    template <typename T>
    JsonValue Number(
      const std::optional<T>& value
    )
    {
      return value ? Number(*value) : JsonValue{};
    }

    template <typename Enum, std::size_t N>
    JsonValue Word(
      Enum value,
      const char* const (&names)[N]
    )
    {
      const auto index = static_cast<std::size_t>(value);
      return index < N ? names[index] : "unknown";
    }

    JsonValue StateWord(
      State state
    )
    {
      return Word(state, {"plain", "good", "low", "veryLow"});
    }

    constexpr auto Numeric = [](const auto value) {
      return Number(value);
    };
    constexpr auto Positive = [](const auto value) {
      return Number(value, value > 0);
    };

    JsonValue List(
      const auto& values,
      const auto& project
    )
    {
      auto result = JsonValue::Array();
      for (const auto& value : values) {
        result.Push(project(value));
      }
      return result;
    }

    Reading Anonymized(
      const Reading& input
    )
    {
      Reading copy = input;
      const auto& players = input.scene.players;
      const auto alias = [](std::size_t index) {
        return "player " + std::to_string(index + 1);
      };
      const auto reference = [&](const std::string& name) -> std::string {
        const auto first = std::ranges::find(players, name, &Player::name);
        if (
          name.empty() || first == players.end() ||
          std::ranges::find(first + 1, players.end(), name, &Player::name) != players.end()
        ) {
          return {};
        }
        return alias(static_cast<std::size_t>(first - players.begin()));
      };
      for (std::size_t i = 0; i < players.size(); ++i) {
        copy.scene.players[i].name = alias(i);
      }
      copy.scene.net.waitsFor = reference(input.scene.net.waitsFor);
      copy.scene.net.last.waitsFor = reference(input.scene.net.last.waitsFor);
      return copy;
    }

    // Keep the wire keys beside their source values in these schema tables.
    // clang-format off
    JsonValue Network(const NetReading& net)
    {
      const auto& [columns, jitter, received, sent, resends, copies, bytes, waits, waited, since, who, last] = net;
      const auto& [at, ping, tx, rx, resent, copied, counted, step, ready, coming, queued, paused, wait, lastWho, server,
                   depth, target, starved, byteCount] = last;
      const bool sampled = at > 0;
      const bool peer = sampled && !server;
      const bool links = peer && counted;
      return Object({
        {"columns", List(columns, [](const NetReading::Column& column) {
           const auto& [pingMs, steps, waited] = column;
           return Object({{"pingMs", Positive(pingMs)}, {"steps", Number(steps, steps >= 0)}, {"waited", waited}});
         })},
        {"jitterMs", Number(jitter, sampled)}, {"receivedPacketsPerSecond", Number(received, links)},
        {"sentPacketsPerSecond", Number(sent, links)}, {"resendsPerSecond", Number(resends, links)},
        {"copiesPerSecond", Number(copies, links)}, {"bytesPerSecond", Number(bytes, sampled && server)},
        {"waits", Number(waits, sampled)}, {"waitedSeconds", Number(waited, sampled)},
        {"waitsSinceSeconds", Positive(since)}, {"waitsFor", who},
        {"last", Object({
           {"atSeconds", Positive(at)}, {"pingMs", Positive(ping)}, {"sentPackets", Number(tx, links)},
           {"receivedPackets", Number(rx, links)}, {"resends", Number(resent, links)}, {"copies", Number(copied, links)},
           {"step", Number(step, peer)}, {"readySteps", Number(ready, peer)}, {"comingSteps", Number(coming, peer)},
           {"queuedSteps", Number(queued, peer)}, {"paused", paused},
           {"wait", Word(wait, {"nothing", "readiness", "data", "answer"})},
           {"waitsFor", lastWho}, {"server", server}, {"depthSteps", Number(depth, sampled && server)},
           {"targetSteps", Number(target, sampled && server)}, {"starved", Number(starved, sampled && server)},
           {"bytes", Number(byteCount, sampled && server)}
         })}
      });
    }

    JsonValue Server(const ServerLink& s)
    {
      const auto& [ping, loss, reconnects, late, late95, madeUp, missing, waited, catchUps, predicts, corrections, mean,
                   lanes] = s;
      return Object({
        {"pingMs", Number(ping, ping >= 0)}, {"lossPercent", Number(loss, loss >= 0)},
        {"reconnects", Number(reconnects)}, {"lateViews", Number(late)}, {"late95Ms", Number(late95)},
        {"madeUp", Number(madeUp)}, {"missing", Number(missing)}, {"waitedSeconds", Number(waited)},
        {"catchUps", Number(catchUps)}, {"predicts", predicts}, {"corrections", Number(corrections)},
        {"correctionMeanMapUnits", Number(mean, corrections != 0)},
        {"lanes", List(lanes, [](const ServerLink::Lane& lane) {
           const auto& [name, rate] = lane;
           return Object({{"name", name}, {"bytesPerSecond", Number(rate)}});
         })}
      });
    }

    JsonValue RawScene(const Scene& scene)
    {
      const auto& [width, height, share, draws, triangles, renderer, vsync, ticks, players, net, kinds, server] = scene;
      return Object({
        {"widthPixels", Positive(width)}, {"heightPixels", Positive(height)},
        {"worldShare", Number(share, width > 0 && height > 0)}, {"drawCalls", Number(draws, width > 0 || draws != 0)},
        {"triangles", Number(triangles, width > 0 || triangles != 0)},
        {"renderer", renderer}, {"vsync", vsync},
        {"ticks", List(ticks, [](const Tick& tick) {
           const auto& [age, ms] = tick;
           return Object({{"ageSeconds", Number(age)}, {"tickMs", Number(ms)}});
         })},
        {"players", List(players, [](const Player& player) {
           const auto& [name, speed, here, ping, loss, relay, steam, behind, resends] = player;
           return Object({{"name", name}, {"speedRatio", Number(speed)}, {"here", here},
                          {"pingMs", Number(ping, ping >= 0)}, {"lossPercent", Number(loss, loss >= 0)},
                          {"relayed", relay}, {"steam", steam},
                          {"stepsBehind", Number(behind)}, {"resends", Number(resends)}});
         })},
        {"net", Network(net)}, {"kinds", List(kinds, [](const platform::processors::Kind& kind) {
           const auto& [name, members] = kind;
           return Object({{"name", name}, {"members", List(members, Numeric)}});
         })},
        {"server", server ? Server(*server) : JsonValue{}}
      });
    }

    JsonValue Raw(const Reading& reading)
    {
      const auto& [fps, low, displayed, speed, target, inGame, paused, over, cpu, cpuCores, cores, others, all, processors,
                   gpu, gpuMs, memory, total, video, videoTotal, limit, frameLimit, frame, work, limitWait, displayWait,
                   cardWait, waitsTold, longest, frameHistory, workHistory, longestWork, speedHistory, scene] = reading;
      const bool measuredFrame = frame && std::isfinite(*frame);
      const bool measuredWaits = measuredFrame && waitsTold;
      return Object({
        {"fps", Number(fps)}, {"fpsLow", Number(low)}, {"displayedFps", Number(displayed)},
        {"speedRatio", Number(speed)},
        {"speedTargetRatio", Number(target, inGame)}, {"inGame", inGame}, {"paused", paused}, {"over", over},
        {"cpuShare", Number(cpu)}, {"cpuCores", Number(cpuCores)}, {"cores", Positive(cores)},
        {"othersShare", Number(others)}, {"allShare", Number(all)}, {"processorShares", List(processors, Numeric)},
        {"gpuShare", Number(gpu)}, {"gpuMs", Number(gpuMs)}, {"memoryBytes", Positive(memory)},
        {"memoryTotalBytes", Positive(total)}, {"videoMemoryBytes", Number(video)},
        {"videoMemoryTotalBytes", Positive(videoTotal)},
        {"limit", Word(limit, {"unknown", "frameLimit", "display", "gpu", "cpu"})}, {"frameLimitFps", Positive(frameLimit)},
        {"frameMs", Number(frame)}, {"workMs", Number(work, measuredWaits)},
        {"limitWaitMs", Number(limitWait, measuredFrame)},
        {"displayWaitMs", Number(displayWait, measuredWaits)}, {"cardWaitMs", Number(cardWait, measuredWaits)},
        {"longestMs", Positive(longest)}, {"longestMsByColumn", List(frameHistory, Positive)},
        {"longestWorkMsByColumn", waitsTold ? List(workHistory, Positive) : JsonValue{}},
        {"longestWorkMs", Number(longestWork, waitsTold && longest > 0)},
        {"speedSharesByBeat", List(speedHistory, Positive)}, {"scene", RawScene(scene)}
      });
    }

    JsonValue TabRow(const Row& row)
    {
      const auto& graph = row.graph;
      return Object({
        {"label", row.label}, {"number", row.number}, {"unit", row.unit}, {"whole", row.whole}, {"words", row.words}, {"frozen", row.frozen},
        {"state", StateWord(row.state)}, {"share", Number(row.share)},
        {"target", graph ? Positive(graph->target) : JsonValue{}},
        {"graph", graph ? Object({{"top", Number(graph->top)}, {"columns", List(graph->columns, [](const auto& column) {
          return Object({{"value", Number(column.value)}, {"state", StateWord(column.state)}});
        })}}) : JsonValue{}},
        {"cells", List(row.cells, Numeric)}
      });
    }
    // clang-format on
  } // namespace

  std::string ToJson(
    const Reading& reading
  )
  {
    const Reading copy = Anonymized(reading);
    constexpr std::array names{"overview", "graphics", "cpu", "simulation", "network"};
    static_assert(names.size() == kPages);
    auto tabs = JsonValue::Object();
    for (std::size_t i = 0; i < names.size(); ++i) {
      tabs.Set(names[i], List(BuildRows(copy, static_cast<Page>(i)), TabRow));
    }
    return scfa::netlink::WriteJson(Object({{"format", 1}, {"tabs", std::move(tabs)}, {"raw", Raw(copy)}}));
  }
} // namespace moho::perfpanel
