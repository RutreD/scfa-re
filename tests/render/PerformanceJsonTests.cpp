// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "moho/render/PerformanceJson.h"

#include <array>
#include <limits>
#include <string_view>

#include <gtest/gtest.h>

#include "moho/render/PerformanceReading.h"
#include "netlink/Json.h"

namespace moho::perfpanel
{
  namespace
  {
    using scfa::netlink::JsonValue;
    using scfa::netlink::ParseJson;

    void Keys(
      const JsonValue& object,
      std::initializer_list<std::string_view> keys
    )
    {
      ASSERT_TRUE(object.IsObject());
      EXPECT_EQ(object.Size(), keys.size());
      for (const auto key : keys) {
        EXPECT_NE(object.Find(key), nullptr) << key;
      }
    }

    void ServerKeys(
      const JsonValue& object
    )
    {
      for (const auto key :
           {"pingMs",
            "lossPercent",
            "reconnects",
            "lateViews",
            "late95Ms",
            "madeUp",
            "missing",
            "waitedSeconds",
            "catchUps",
            "predicts",
            "corrections",
            "correctionMeanMapUnits",
            "lanes"}) {
        EXPECT_NE(object.Find(key), nullptr) << key;
      }
      EXPECT_EQ(object.Size(), 13u);
    }

    Reading Full()
    {
      Reading r{};
      r.fps = 60.00000000000001;
      r.frameMs = 16.5;
      r.memory = 9007199254740993ULL;
      r.videoMemory = std::numeric_limits<std::uint64_t>::max();
      r.inGame = true;
      r.speed = 0.75;
      r.longest = {0, 22};
      r.scene.ticks = {{0.5f, 25}};
      r.scene.players = {Player{}, Player{}};
      r.scene.players[0].here = true;
      r.scene.players[1].pingMs = 25;
      r.scene.kinds = {{"Performance", {0}}};
      r.processors = {0.125};
      r.scene.net.columns = {{}, {25, 0, true}};
      r.scene.net.last.at = 5;
      r.scene.net.last.wait = Wait::Data;
      r.scene.net.waitsSince = 0.5;
      return r;
    }
  } // namespace

  TEST(
    PerformanceJson,
    RawKeysPrecisionAndAbsence
  )
  {
    Reading input = Full();
    input.scene.server.emplace();
    input.scene.server->late95Ms = 1.25;
    input.scene.server->lanes.push_back({"Steps", 12.125});
    input.displayedFps = std::numeric_limits<double>::infinity();
    input.fpsLow = std::numeric_limits<double>::quiet_NaN();
    const auto parsed = ParseJson(ToJson(input));
    ASSERT_TRUE(parsed) << parsed.error();
    const auto& raw = parsed->Get("raw");
    Keys(*parsed, {"format", "tabs", "raw"});
    EXPECT_EQ(parsed->Members().front().first, "format");
    EXPECT_EQ(parsed->Get("format").AsInt(), 1);
    Keys(
      raw,
      {"fps",
       "fpsLow",
       "displayedFps",
       "speedRatio",
       "speedTargetRatio",
       "inGame",
       "paused",
       "over",
       "cpuShare",
       "cpuCores",
       "cores",
       "othersShare",
       "allShare",
       "processorShares",
       "gpuShare",
       "gpuMs",
       "memoryBytes",
       "memoryTotalBytes",
       "videoMemoryBytes",
       "videoMemoryTotalBytes",
       "limit",
       "frameLimitFps",
       "frameMs",
       "workMs",
       "limitWaitMs",
       "displayWaitMs",
       "cardWaitMs",
       "longestMs",
       "longestMsByColumn",
       "longestWorkMsByColumn",
       "longestWorkMs",
       "speedSharesByBeat",
       "scene"}
    );
    const auto& scene = raw.Get("scene");
    Keys(
      scene,
      {"widthPixels",
       "heightPixels",
       "worldShare",
       "drawCalls",
       "triangles",
       "renderer",
       "vsync",
       "ticks",
       "players",
       "net",
       "kinds",
       "server"}
    );
    Keys(scene.Get("ticks")[0], {"ageSeconds", "tickMs"});
    Keys(
      scene.Get("players")[0],
      {"name", "speedRatio", "here", "pingMs", "lossPercent", "relayed", "steam", "stepsBehind", "resends"}
    );
    Keys(scene.Get("kinds")[0], {"name", "members"});
    const auto& net = scene.Get("net");
    Keys(
      net,
      {"columns",
       "jitterMs",
       "receivedPacketsPerSecond",
       "sentPacketsPerSecond",
       "resendsPerSecond",
       "copiesPerSecond",
       "bytesPerSecond",
       "waits",
       "waitedSeconds",
       "waitsSinceSeconds",
       "waitsFor",
       "last"}
    );
    Keys(net.Get("columns")[0], {"pingMs", "steps", "waited"});
    Keys(
      net.Get("last"),
      {"atSeconds",
       "pingMs",
       "sentPackets",
       "receivedPackets",
       "resends",
       "copies",
       "step",
       "readySteps",
       "comingSteps",
       "queuedSteps",
       "paused",
       "wait",
       "waitsFor",
       "server",
       "depthSteps",
       "targetSteps",
       "starved",
       "bytes"}
    );
    ServerKeys(scene.Get("server"));
    Keys(scene.Get("server").Get("lanes")[0], {"name", "bytesPerSecond"});
    EXPECT_EQ(scene.Get("server").Get("late95Ms").AsDouble(), 1.25);
    EXPECT_EQ(raw.Get("fps").AsDouble(), *input.fps);
    EXPECT_EQ(raw.Get("memoryBytes").AsInt(), 9007199254740993LL);
    EXPECT_EQ(raw.Get("videoMemoryBytes").AsString(), "18446744073709551615");
    EXPECT_TRUE(raw.Get("displayedFps").IsNull());
    EXPECT_TRUE(raw.Get("fpsLow").IsNull());
    EXPECT_TRUE(raw.Get("cpuCores").IsNull());
    EXPECT_TRUE(raw.Get("frameLimitFps").IsNull());
    EXPECT_TRUE(raw.Get("longestMsByColumn")[0].IsNull());
    EXPECT_TRUE(net.Get("columns")[0].Get("steps").IsNull());
    EXPECT_EQ(net.Get("columns")[1].Get("steps").AsInt(-1), 0);
    EXPECT_TRUE(scene.Get("players")[0].Get("pingMs").IsNull());

    const auto empty = ParseJson(ToJson({}));
    ASSERT_TRUE(empty) << empty.error();
    EXPECT_TRUE(empty->Get("raw").Get("frameMs").IsNull());
    EXPECT_TRUE(empty->Get("raw").Get("workMs").IsNull());
    EXPECT_TRUE(empty->Get("raw").Get("scene").Get("server").IsNull());
  }

  TEST(
    PerformanceJson,
    TabsMatchPanelRowsAfterAnonymization
  )
  {
    Reading input = Full();
    input.scene.renderer = "Driver \"name\"\n{test}";
    input.scene.players[0].name = "PrivateLocal";
    input.scene.players[1].name = "PrivatePeer 192.0.2.12 /Users/Peer";
    input.scene.net.waitsFor = input.scene.players[1].name;
    input.scene.net.last.waitsFor = "/Users/SomeoneElse";
    const auto text = ToJson(input);
    for (const auto secret : {"PrivateLocal", "PrivatePeer", "192.0.2.12", "/Users/"}) {
      EXPECT_EQ(text.find(secret), std::string::npos) << secret;
    }

    const auto parsed = ParseJson(text);
    ASSERT_TRUE(parsed) << parsed.error();
    const auto& scene = parsed->Get("raw").Get("scene");
    EXPECT_EQ(scene.Get("net").Get("waitsFor").AsString(), "player 2");
    EXPECT_EQ(scene.Get("net").Get("last").Get("waitsFor").AsString(), "");
    EXPECT_EQ(scene.Get("players")[0].Get("name").AsString(), "player 1");
    EXPECT_EQ(scene.Get("renderer").AsString(), input.scene.renderer);

    input.scene.players[0].name = "player 1";
    input.scene.players[1].name = "player 2";
    input.scene.net.waitsFor = "player 2";
    input.scene.net.last.waitsFor.clear();
    const auto& tabs = parsed->Get("tabs");
    Keys(tabs, {"overview", "graphics", "cpu", "simulation", "network"});
    constexpr std::array names{"overview", "graphics", "cpu", "simulation", "network"};
    constexpr std::array states{"plain", "good", "low", "veryLow"};
    for (std::size_t page = 0; page < names.size(); ++page) {
      SCOPED_TRACE(names[page]);
      const auto expected = BuildRows(input, static_cast<Page>(page));
      const auto& rows = tabs.Get(names[page]);
      ASSERT_TRUE(rows.IsArray());
      ASSERT_EQ(rows.Size(), expected.size());
      for (std::size_t i = 0; i < expected.size(); ++i) {
        SCOPED_TRACE(i);
        const auto& row = rows[i];
        const auto& panel = expected[i];
        Keys(
          row, {"label", "number", "unit", "whole", "words", "frozen", "state", "share", "target", "graph", "cells"}
        );
        EXPECT_EQ(row.Get("label").AsString(), panel.label);
        EXPECT_EQ(row.Get("number").AsString(), panel.number);
        EXPECT_EQ(row.Get("unit").AsString(), panel.unit);
        EXPECT_EQ(row.Get("whole").AsString(), panel.whole);
        EXPECT_EQ(row.Get("words").AsString(), panel.words);
        EXPECT_EQ(row.Get("state").AsString(), states[static_cast<std::size_t>(panel.state)]);
        EXPECT_EQ(row.Get("share").IsNumber(), panel.share.has_value());
        EXPECT_EQ(row.Get("share").AsDouble(), panel.share.value_or(0));
        ASSERT_EQ(row.Get("cells").Size(), panel.cells.size());
        for (std::size_t cell = 0; cell < panel.cells.size(); ++cell) {
          EXPECT_EQ(row.Get("cells")[cell].AsDouble(), panel.cells[cell]);
        }
        const auto& graph = row.Get("graph");
        if (panel.graph) {
          Keys(graph, {"top", "columns"});
          EXPECT_EQ(row.Get("target").IsNull(), panel.graph->target == 0);
          EXPECT_EQ(row.Get("target").AsDouble(), panel.graph->target);
          EXPECT_EQ(graph.Get("top").AsDouble(), panel.graph->top);
          const auto& columns = graph.Get("columns");
          ASSERT_EQ(columns.Size(), panel.graph->columns.size());
          for (std::size_t column = 0; column < columns.Size(); ++column) {
            const auto [value, state] = panel.graph->columns[column];
            EXPECT_TRUE(columns[column].Get("value").IsNumber());
            EXPECT_EQ(columns[column].Get("value").AsDouble(), static_cast<double>(value));
            EXPECT_EQ(columns[column].Get("state").AsString(), states[static_cast<std::size_t>(state)]);
          }
        } else {
          EXPECT_TRUE(graph.IsNull());
          EXPECT_TRUE(row.Get("target").IsNull());
        }
      }
    }
  }
} // namespace moho::perfpanel
