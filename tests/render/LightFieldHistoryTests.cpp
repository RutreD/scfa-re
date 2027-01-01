// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of LightFieldHistory.h's HLSL on a software Direct3D 11 device (WARP): 4096 cells, each of whose four
// random rays a frame is blocked or not, as in the light field.

#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "moho/render/lights/LightFieldHistory.h"

using Microsoft::WRL::ComPtr;

namespace
{
  constexpr std::uint32_t kCells = 4096U;

  /**
   * FRAMES of a cell whose rays get through with the chance OPEN; from frame TURNS on it has OPEN_THEN, and its light
   * goes to LIGHT_THEN within RAMP frames. SETTLING frames from there on average over MOST_SETTLING frames.
   */
  constexpr char kRun[] = R"HLSL(
RWStructuredBuffer<float2> Out : register(u0); // the visibility after the last frame, and after the one before it

float Rand(uint cell, uint frame, uint ray)
{
    uint v = (cell * 2654435761u) ^ (frame * 40503u + ray * 7919u);
    v = v * 747796405u + 2891336453u;
    v = ((v >> ((v >> 28u) + 4u)) ^ v) * 277803737u;
    return (float)(((v >> 22u) ^ v) & 0xFFFFFFu) / 16777216.0;
}

[numthreads(64, 1, 1)]
void Main(uint3 id : SV_DispatchThreadID)
{
    uint kept = 0u;
    float last = 0.0;
    [loop] for (uint frame = 0u; frame < FRAMES; ++frame)
    {
        last = FieldKeptVisibility(kept);
        bool turned = frame >= TURNS;
        float found = 0.0;
        [loop] for (uint ray = 0u; ray < 4u; ++ray)
        {
            found += Rand(id.x, frame, ray) < (turned ? OPEN_THEN : OPEN) ? 0.25 : 0.0;
        }
        float light = pow(LIGHT_THEN, saturate(((float)frame - TURNS + 1.0) / RAMP));
        light = frame == DARK_AT ? 0.0 : light;
        bool settling = frame >= TURNS && frame < TURNS + SETTLING;
        kept = FieldTestsNow(kept, light, EVERY == 1u || (frame & 1u) == 0u)
            ? KeepFieldVisibility(kept, frame != 0u, found, light, settling ? MOST_SETTLING : MOST)
            : FieldUntested(kept, light);
    }
    Out[id.x] = float2(FieldKeptVisibility(kept), last);
}
)HLSL";

  /**
   * How often each of 64x64 tiles worked its sun out in the first eight frames after a change, in the window that
   * moves.
   */
  constexpr char kSunTurns[] = R"HLSL(
RWStructuredBuffer<float2> Out : register(u0);
[numthreads(64, 1, 1)]
void Main(uint3 id : SV_DispatchThreadID)
{
    uint2 tile = uint2(id.x & 63u, id.x >> 6u) - 32u; // some of them left of the map
    float marched = 0.0;
    [loop] for (uint frame = 1000u; frame < 1008u; ++frame)
    {
        marched += FieldKeepsSun(WORK, tile, frame) ? 0.0 : 1.0;
    }
    Out[id.x] = float2(marched, 0.0);
}
)HLSL";

  struct Run
  {
    int frames = 1;
    float open = 0.5f;
    float most = moho::lights::kFieldFramesStill;
    int turns = 100000;
    float lightThen = 1.0f;
    float openThen = 0.5f;
    int ramp = 1;
    int settling = 0;
    int every = 1;        // 2: the cell has its turn in even frames only, as in the light field
    int darkAt = 1000000; // the one frame without light
  };

  struct Result
  {
    float mean = 0.0f;
    float spread = 0.0f; // standard deviation between the cells
    float step = 0.0f;   // the most a cell changed in the last frame
  };

  [[nodiscard]] Result PlaySource(
    const std::string& source
  )
  {
    static ComPtr<ID3D11Device> device;
    static ComPtr<ID3D11DeviceContext> context;
    if (device == nullptr) {
      const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
      EXPECT_TRUE(SUCCEEDED(D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0U, &level, 1U, D3D11_SDK_VERSION, &device, nullptr, &context
      )));
      if (device == nullptr) {
        return {};
      }
    }
    ComPtr<ID3DBlob> code;
    ComPtr<ID3DBlob> errors;
    const HRESULT compiled =
      D3DCompile(source.data(), source.size(), nullptr, nullptr, nullptr, "Main", "cs_5_0", 0U, 0U, &code, &errors);
    EXPECT_TRUE(SUCCEEDED(compiled)) << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
    ComPtr<ID3D11ComputeShader> shader;
    if (
      FAILED(compiled) ||
      FAILED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader))
    ) {
      return {};
    }
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = kCells * 8U;
    desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = 8U;
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11Buffer> read;
    ComPtr<ID3D11UnorderedAccessView> view;
    EXPECT_TRUE(SUCCEEDED(device->CreateBuffer(&desc, nullptr, &buffer)));
    EXPECT_TRUE(SUCCEEDED(device->CreateUnorderedAccessView(buffer.Get(), nullptr, &view)));
    desc.BindFlags = 0U;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT_TRUE(SUCCEEDED(device->CreateBuffer(&desc, nullptr, &read)));
    ID3D11UnorderedAccessView* const views[] = {view.Get()};
    context->CSSetShader(shader.Get(), nullptr, 0U);
    context->CSSetUnorderedAccessViews(0U, 1U, views, nullptr);
    context->Dispatch(kCells / 64U, 1U, 1U);
    context->CopyResource(read.Get(), buffer.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(read.Get(), 0U, D3D11_MAP_READ, 0U, &mapped))) {
      ADD_FAILURE() << "the result can't be read";
      return {};
    }
    std::vector<float> values(kCells * 2U);
    std::memcpy(values.data(), mapped.pData, values.size() * sizeof(float));
    context->Unmap(read.Get(), 0U);
    Result result;
    double sum = 0.0;
    double squares = 0.0;
    for (std::uint32_t cell = 0U; cell < kCells; ++cell) {
      const float vis = values[cell * 2U];
      sum += vis;
      squares += static_cast<double>(vis) * vis;
      result.step = std::max(result.step, std::fabs(vis - values[cell * 2U + 1U]));
    }
    const double mean = sum / kCells;
    result.mean = static_cast<float>(mean);
    result.spread = static_cast<float>(std::sqrt(std::max(squares / kCells - mean * mean, 0.0)));
    return result;
  }

  template <class Value>
  [[nodiscard]] std::string Define(
    const char* const name,
    const Value value
  )
  {
    return std::string("#define ") + name + " " + std::to_string(value) + "\n";
  }

  [[nodiscard]] Result Play(
    const Run& run
  )
  {
    return PlaySource(
      Define("FRAMES", run.frames) + Define("OPEN", run.open) + Define("MOST", run.most) + Define("TURNS", run.turns) +
      Define("LIGHT_THEN", run.lightThen) + Define("OPEN_THEN", run.openThen) + Define("RAMP", run.ramp) +
      Define("SETTLING", run.settling) + Define("EVERY", run.every) + Define("DARK_AT", run.darkAt) +
      Define("MOST_SETTLING", moho::lights::kFieldFramesMoving) + moho::lights::kFieldHistorySource + kRun
    );
  }

  TEST(
    LightFieldHistory,
    AStillSceneComesToRest
  )
  {
    // the old fixed quarter of each new frame left a spread of 0.095 and steps of up to 0.12 for ever
    const Result rest = Play({.frames = 300});
    EXPECT_NEAR(rest.mean, 0.5f, 0.01f);
    EXPECT_LT(rest.spread, 0.02f);
    EXPECT_LT(rest.step, 0.003f);
  }

  TEST(
    LightFieldHistory,
    MovingUnitsLeaveLessNoiseThanBefore
  )
  {
    const Result moving = Play({.frames = 300, .most = moho::lights::kFieldFramesMoving});
    EXPECT_NEAR(moving.mean, 0.5f, 0.01f);
    EXPECT_LT(moving.spread, 0.055f);
    EXPECT_LT(moving.step, 0.055f);
  }

  TEST(
    LightFieldHistory,
    AFlashIsNotLate
  )
  {
    // light eight times as strong from elsewhere, all of it blocked: the first frame of it counts alone
    const Result flash = Play({.frames = 201, .open = 1.0f, .turns = 200, .lightThen = 8.0f, .openThen = 0.0f});
    EXPECT_LT(flash.mean, 0.01f);
    // light that is half as strong again: most of the way within eight frames
    const Result grown = Play({.frames = 208, .open = 1.0f, .turns = 200, .lightThen = 1.5f, .openThen = 0.0f});
    EXPECT_LT(grown.mean, 0.35f);
  }

  TEST(
    LightFieldHistory,
    AUnitWalkingInStillLightCastsItsShadowSoon
  )
  {
    const Result shaded = Play(
      {.frames = 230,
       .open = 1.0f,
       .most = moho::lights::kFieldFramesMoving,
       .turns = 200,
       .openThen = 0.0f,
       .every = 2}
    );
    EXPECT_LT(shaded.mean, 0.32f);
  }

  TEST(
    LightFieldHistory,
    TheShadowOfAUnitThatDiedLeavesWithIt
  )
  {
    // one frame differs, the scene is still from then on: the short average has to outlast the old shadow
    const Result gone = Play({
      .frames = 200 + moho::lights::kFieldFramesSettling,
      .open = 0.0f,
      .turns = 200,
      .openThen = 1.0f,
      .settling = moho::lights::kFieldFramesSettling,
      .every = 2,
    });
    EXPECT_GT(gone.mean, 0.93f);
  }

  TEST(
    LightFieldHistory,
    LightThatGrowsSlowlyBringsItsOwnShadow
  )
  {
    for (const int ramp : {30, 60, 120, 240}) {
      const Result grown =
        Play({.frames = 200 + ramp, .open = 1.0f, .turns = 200, .lightThen = 8.0f, .openThen = 0.0f, .ramp = ramp});
      EXPECT_LT(grown.mean, 0.05f) << "over " << ramp << " frames";
    }
  }

  TEST(
    LightFieldHistory,
    AFlashOnLitGroundDoesNotWaitForItsTurn
  )
  {
    // eight times the light from frame 201 on, which is not the cell's turn: its shadow is there in that very frame
    const Result begins =
      Play({.frames = 202, .open = 1.0f, .turns = 201, .lightThen = 8.0f, .openThen = 0.0f, .every = 2});
    EXPECT_LT(begins.mean, 0.01f);
    // and gone in the frame the flash is
    const Result ends =
      Play({.frames = 202, .open = 0.0f, .turns = 201, .lightThen = 0.125f, .openThen = 1.0f, .every = 2});
    EXPECT_GT(ends.mean, 0.99f);
  }

  TEST(
    LightFieldHistory,
    AShadowGoesWithItsLight
  )
  {
    // one frame without light, on the cell's turn and off it; then the same light again, nothing in its way
    for (const int dark : {200, 201}) {
      const Result next =
        Play({.frames = dark + 2, .open = 0.0f, .turns = dark + 1, .openThen = 1.0f, .every = 2, .darkAt = dark});
      EXPECT_GT(next.mean, 0.99f) << "dark in frame " << dark;
    }
  }

  TEST(
    LightFieldHistory,
    ACellThatWasDarkStartsWithTheFirstLight
  )
  {
    const Result lit = Play({.frames = 1, .open = 0.0f});
    EXPECT_FLOAT_EQ(lit.mean, 0.0f);
  }

  TEST(
    LightFieldHistory,
    ARefreshReachesEveryTileOnce
  )
  {
    using moho::lights::SunWork;
    const auto turns = [](const SunWork work) {
      return PlaySource(Define("WORK", static_cast<float>(work)) + moho::lights::kFieldHistorySource + kSunTurns);
    };
    const Result refresh = turns(SunWork::Refresh);
    EXPECT_FLOAT_EQ(refresh.mean, 1.0f);
    EXPECT_FLOAT_EQ(refresh.spread, 0.0f);
    EXPECT_FLOAT_EQ(turns(SunWork::Keep).mean, 0.0f);
    EXPECT_FLOAT_EQ(turns(SunWork::March).mean, static_cast<float>(moho::lights::kSunRefreshFrames));
  }

  TEST(
    LightFieldHistory,
    TheSunIsFollowedAndThenKept
  )
  {
    using moho::lights::SunWork;
    moho::lights::SunRefresh sun;
    const auto refreshes = [&sun]() {
      int frames = 0;
      while (sun.Next(true, false, 1.0f) == SunWork::Refresh && frames < 100) {
        ++frames;
      }
      return frames;
    };
    EXPECT_EQ(sun.Next(true, false, 1.0f), SunWork::Keep);
    // the last small step of a moving sun is brought to every tile, the frame of the step included
    for (int step = 0; step < 20; ++step) {
      EXPECT_EQ(sun.Next(true, true, 0.99999f), SunWork::Refresh);
    }
    EXPECT_EQ(refreshes(), moho::lights::kSunRefreshFrames - 1);
    // new heights: the frame of the upload asks for it
    sun.left = moho::lights::kSunRefreshFrames;
    EXPECT_EQ(refreshes(), moho::lights::kSunRefreshFrames);
    // a sun that jumps, or other water: at once
    EXPECT_EQ(sun.Next(true, true, 0.99f), SunWork::March);
    EXPECT_EQ(sun.Next(false, false, 1.0f), SunWork::March);
  }
} // namespace
