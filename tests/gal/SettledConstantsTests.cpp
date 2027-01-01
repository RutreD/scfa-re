// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa/gal/effects/SettledConstants.h: a shader's settled constants written into its source, which version a draw's
// constants allow, and an effect that makes such a version and leaves it when a value changes. The tests that compile
// skip when DXC cannot be loaded.

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "scfa/gal/effects/EffectRuntime.h"
#include "scfa/gal/effects/SettledConstants.h"
#include "scfa/gal/effects/ShaderCompiler.h"

using namespace scfa::gal::effects;

namespace
{
  using Kind = ConstantVector::Kind;

  constexpr std::uint32_t kOne = 0x3F800000U;

  std::vector<std::uint8_t> Bytes(
    const std::vector<float>& values
  )
  {
    std::vector<std::uint8_t> bytes(values.size() * sizeof(float));
    std::memcpy(bytes.data(), values.data(), bytes.size());
    return bytes;
  }

  /**
   * Draws `frames` frames with these constants and gives the last answer.
   */
  int Draw(
    SettledChoice& choice,
    const std::vector<float>& values,
    std::uint64_t& frame,
    const std::uint32_t frames
  )
  {
    int version = -1;
    for (std::uint32_t index = 0U; index < frames; ++index) {
      version = choice.Look(Bytes(values), frame++);
    }
    return version;
  }

  constexpr char kProgram[] = R"(
cbuffer Settings : register(b0)
{
    float4 Rect;   // Look; is named here too
    float4 Look;   // x: the costly part, y: its strength
    float4 List[2];
    uint Count;
};
RWStructuredBuffer<float4> Out : register(u0);
[numthreads(8, 1, 1)]
void Main(uint3 at : SV_DispatchThreadID)
{
    float4 value = Rect * (float)at.x + List[1];
    if (Look.x > 0.5)
        for (uint i = 0; i < 64; ++i)
            value += sin(value * Look.y + (float)i);
    if (Count == 1)
        value.x += Look.w;
    Out[at.x] = value;
}
)";

  constexpr char kEffect[] = R"(
float4 Tint = float4(1, 1, 1, 1);
float Glow;
float4 Other;
struct Vertex { float4 position : SV_Position; float2 uv : TEXCOORD0; };
Vertex DrawVS(float4 position : POSITION0)
{
    Vertex result; result.position = position; result.uv = position.xy; return result;
}
float4 DrawPS(Vertex input) : SV_Target
{
    float4 colour = float4(input.uv, 0, 1) * Other;
    if (Glow > 0)
        for (int i = 0; i < 32; ++i) colour += sin(colour * Glow + i);
    return colour * Tint;
}
technique10 Draw { pass P0 { SetVertexShader(CompileShader(vs_4_0, DrawVS()));
    SetGeometryShader(NULL); SetPixelShader(CompileShader(ps_4_0, DrawPS())); } }
)";
} // namespace

TEST(
  SettledConstants,
  AGlobalKeepsItsPlaceUnderAnotherName
)
{
  const std::vector<ConstantVector> vectors{{"Look", 16U, 4U, Kind::Float}, {"Count", 32U, 1U, Kind::Uint}};
  const std::vector<SettledScalar> settled{{0U, 0U, 4U, 0U}, {0U, 3U, 7U, kOne}, {1U, 0U, 8U, 1U}};
  EXPECT_EQ(
    WriteSettled("float4 Look = float4(1, 2, 3, 4);\nuint Count;\nfloat4 F() { return Look; }", {}, vectors, settled),
    "float4 Look_settled; static float4 Look = float4(0.0, Look_settled.y, Look_settled.z, 1.0);\n"
    "uint Count_settled; static uint Count = 1u;\nfloat4 F() { return Look; }"
  );
}

TEST(
  SettledConstants,
  OfABufferTheGlobalsComeBehindIt
)
{
  const std::vector<ConstantVector> vectors{{"Look", 0U, 2U, Kind::Float}, {"On", 8U, 1U, Kind::Bool}};
  const std::vector<SettledScalar> settled{{0U, 1U, 1U, 0U}, {1U, 0U, 2U, 0U}};
  EXPECT_EQ(
    WriteSettled("cbuffer Set : register(b0)\n{ float2 Look; bool On; } ;\nint x;", "Set", vectors, settled),
    "cbuffer Set : register(b0)\n{ float2 Look_settled; bool On_settled; } ; static float2 Look = "
    "float2(Look_settled.x, 0.0); static bool On = false;\nint x;"
  );
}

TEST(
  SettledConstants,
  OnlyTheDeclarationIsTakenNotALocalACommentOrAnArray
)
{
  const std::vector<ConstantVector> vectors{{"Look", 0U, 1U, Kind::Float}, {"List", 16U, 1U, Kind::Float}};
  const std::vector<SettledScalar> settled{{0U, 0U, 0U, 0U}, {1U, 0U, 4U, 0U}};
  const std::string source =
    "// float Look;\n/* float Look; */\nfloat LookFar;\nfloat List[2];\nvoid F(float Look) { float Look; }\n";
  EXPECT_TRUE(WriteSettled(source, {}, vectors, settled).empty()) << "there is nothing to write";
  const std::string written = WriteSettled(source + "float\n Look;\nvoid G() {}", {}, vectors, settled);
  EXPECT_EQ(written, source + "float Look_settled; static float Look = 0.0;\n\nvoid G() {}")
    << "lines keep their number";
}

TEST(
  SettledConstants,
  EachBranchOfThePreprocessorGetsIt
)
{
  const std::vector<ConstantVector> vectors{{"Look", 0U, 1U, Kind::Float}};
  const std::vector<SettledScalar> settled{{0U, 0U, 0U, kOne}};
  EXPECT_EQ(
    WriteSettled("cbuffer Set {\n#ifdef A\nfloat Look;\n#else\nfloat Look;\n#endif\n}\n", "Set", vectors, settled),
    "cbuffer Set {\n#ifdef A\nfloat Look_settled;\n#else\nfloat Look_settled;\n#endif\n} static float Look = 1.0;\n"
  );
}

TEST(
  SettledConstants,
  AVersionIsDueOnceItsValuesHaveSettled
)
{
  SettledChoice choice;
  choice.SetVectors({{"A", 0U, 4U, Kind::Float}, {"B", 16U, 1U, Kind::Float}});
  std::uint64_t frame = 0U;
  EXPECT_EQ(Draw(choice, {0, 1, 5, 0, 1}, frame, SettledChoice::kFramesToSettle - 1U), -1);
  EXPECT_EQ(choice.TakeDue(), -1);
  EXPECT_EQ(Draw(choice, {0, 1, 6, 1, 1}, frame, 2U), -1) << "it is not finished";
  ASSERT_EQ(choice.TakeDue(), 0);
  EXPECT_EQ(choice.TakeDue(), -1) << "once";
  const std::vector<SettledScalar> expected{{0U, 0U, 0U, 0U}, {0U, 1U, 1U, kOne}, {1U, 0U, 4U, kOne}};
  const std::span<const SettledScalar> scalars = choice.Scalars(0U);
  EXPECT_EQ(std::vector<SettledScalar>(scalars.begin(), scalars.end()), expected)
    << "neither the value that is not a switch nor the one that changed";
  EXPECT_EQ(Draw(choice, {0, 1, 7, 0, 1}, frame, 1U), -1);
  choice.SetFinished(0U);
  EXPECT_EQ(Draw(choice, {0, 1, 7, 0, 1}, frame, 1U), 0);
  EXPECT_EQ(Draw(choice, {0, 1, 7, 0, 0.5f}, frame, 1U), -1) << "a value changed";
  EXPECT_EQ(Draw(choice, {-0.0f, 1, 7, 0, 1}, frame, 1U), -1) << "the bits have to be the same";
  EXPECT_EQ(Draw(choice, {0, 1, 7, 0, 1}, frame, 1U), 0) << "and back";
}

TEST(
  SettledConstants,
  AFrameCountsOnceHoweverOftenItDraws
)
{
  SettledChoice choice;
  choice.SetVectors({{"A", 0U, 4U, Kind::Float}});
  for (std::uint32_t draw = 0U; draw < SettledChoice::kFramesToSettle * 4U; ++draw) {
    (void)choice.Look(Bytes({0, 0, 0, 0}), 7U);
  }
  EXPECT_EQ(choice.TakeDue(), -1);
}

TEST(
  SettledConstants,
  AVersionWithMoreSettledReplacesALeanOne
)
{
  SettledChoice choice;
  choice.SetVectors({{"A", 0U, 4U, Kind::Float}, {"B", 16U, 4U, Kind::Float}});
  std::uint64_t frame = 0U;
  std::vector<float> values{0, 0, 0, 0, 0, 0, 0, 0};
  for (std::uint32_t index = 0U; index <= SettledChoice::kFramesToSettle; ++index) {
    values[4] = values[5] = values[6] = values[7] = static_cast<float>(index) + 2.0f; // still coming in
    (void)Draw(choice, values, frame, 1U);
  }
  ASSERT_EQ(choice.TakeDue(), 0);
  choice.SetFinished(0U);
  values = {0, 0, 0, 0, 1, 1, 1, 1};
  EXPECT_EQ(Draw(choice, values, frame, SettledChoice::kFramesBetween + SettledChoice::kFramesToSettle + 2U), 0);
  ASSERT_EQ(choice.TakeDue(), 1);
  choice.SetFinished(1U);
  EXPECT_EQ(Draw(choice, values, frame, 1U), 1);
  values[7] = 0.5f;
  EXPECT_EQ(Draw(choice, values, frame, 1U), 0) << "the lean one still fits";
}

TEST(
  SettledConstants,
  ShadersDrawnTwoWaysGetAVersionForEach
)
{
  SettledChoice choice;
  choice.SetVectors({{"A", 0U, 4U, Kind::Float}});
  std::uint64_t frame = 0U;
  (void)Draw(choice, {0, 0, 0, 0}, frame, SettledChoice::kFramesToSettle + 1U);
  ASSERT_EQ(choice.TakeDue(), 0);
  choice.SetFinished(0U);
  std::uint32_t due = 0U;
  for (std::uint32_t index = 0U; index < 4U * SettledChoice::kFramesBetween && due == 0U; ++index, ++frame) {
    EXPECT_EQ(choice.Look(Bytes({0, 0, 0, 0}), frame), 0);
    EXPECT_EQ(choice.Look(Bytes({1, 1, 1, 1}), frame), -1);
    due = choice.TakeDue() == 1 ? 1U : 0U;
  }
  ASSERT_EQ(due, 1U);
  choice.SetFinished(1U);
  EXPECT_EQ(choice.Look(Bytes({1, 1, 1, 1}), frame), 1);
  EXPECT_EQ(choice.Look(Bytes({0, 0, 0, 0}), frame), 0);
}

TEST(
  SettledConstants,
  AVersionIsForWhatTheUnfittedDrawsShare
)
{
  SettledChoice choice;
  choice.SetVectors({{"A", 0U, 4U, Kind::Float}, {"B", 16U, 4U, Kind::Float}});
  std::uint64_t frame = 0U;
  (void)Draw(choice, {0, 0, 0, 0, 0.5f, 1, 1, 1}, frame, SettledChoice::kFramesToSettle + 1U);
  ASSERT_EQ(choice.TakeDue(), 0);
  choice.SetFinished(0U);
  int due = -1;
  for (std::uint32_t index = 0U; index < 6U * SettledChoice::kFramesBetween && due < 0; ++index, ++frame) {
    const float moving = 0.25f + 0.5f * static_cast<float>(index % 7U) / 7.0f;
    EXPECT_EQ(choice.Look(Bytes({0, 0, 0, 0, 0.5f, 1, 1, 1}), frame), 0);
    EXPECT_EQ(choice.Look(Bytes({moving, moving, moving, moving, 0, 0, moving, moving}), frame), -1);
    due = choice.TakeDue();
  }
  ASSERT_EQ(due, 1) << "the two values the moving draws keep";
  EXPECT_EQ(choice.Scalars(1U).size(), 2U);
}

TEST(
  SettledConstants,
  TheVersionsHaveALimit
)
{
  SettledChoice choice;
  choice.SetVectors({{"A", 0U, 4U, Kind::Float}, {"B", 16U, 4U, Kind::Float}});
  std::uint64_t frame = 0U;
  int made = 0;
  for (std::uint32_t pattern = 0U; pattern < 32U; ++pattern) {
    std::vector<float> values(8U);
    for (std::uint32_t bit = 0U; bit < 8U; ++bit) {
      values[bit] = ((pattern >> bit) & 1U) != 0U ? 1.0f : 0.0f;
    }
    (void)Draw(choice, values, frame, SettledChoice::kFramesBetween + SettledChoice::kFramesToSettle + 2U);
    made += choice.TakeDue() >= 0 ? 1 : 0;
  }
  EXPECT_EQ(made, static_cast<int>(SettledChoice::kMostVersions));
}

TEST(
  SettledConstants,
  AComputeProgramIsReflectedAndGetsShorter
)
{
  const ShaderCompiler& compiler = ShaderCompiler::Instance();
  if (!compiler.Available()) {
    GTEST_SKIP() << "DXC is not available: " << compiler.LoadError();
  }
  const CompiledShader general = compiler.CompileRaw(kProgram, "Main", L"cs_6_0", {L"-HV", L"2018"});
  ASSERT_TRUE(general.succeeded) << general.messages;
  std::string buffer;
  const std::vector<ConstantVector> vectors = compiler.ReflectConstants(general.code, buffer);
  EXPECT_EQ(buffer, "Settings");
  ASSERT_EQ(vectors.size(), 3U) << "the array is left out";
  EXPECT_EQ(vectors[1].name, "Look");
  EXPECT_EQ(vectors[1].offset, 16U);
  EXPECT_EQ(vectors[1].columns, 4U);
  EXPECT_EQ(vectors[2].name, "Count");
  EXPECT_EQ(vectors[2].offset, 64U);
  EXPECT_EQ(vectors[2].kind, Kind::Uint);
  const std::vector<SettledScalar> settled{{1U, 0U, 4U, 0U}, {2U, 0U, 16U, 1U}};
  const std::string source = WriteSettled(kProgram, buffer, vectors, settled);
  const CompiledShader written = compiler.CompileRaw(source, "Main", L"cs_6_0", {L"-HV", L"2018"});
  ASSERT_TRUE(written.succeeded) << written.messages << source;
  EXPECT_LT(written.code.size(), general.code.size());
  const std::vector<ConstantVector> left = compiler.ReflectConstants(written.code, buffer);
  ASSERT_EQ(left.size(), 2U);
  EXPECT_EQ(left[1].name, "Look_settled");
  EXPECT_EQ(left[1].offset, 16U) << "the others stay where the engine writes them";
}

TEST(
  SettledConstants,
  AnEffectMakesAVersionAndLeavesItWhenAValueChanges
)
{
  if (!ShaderCompiler::Instance().Available()) {
    GTEST_SKIP() << "DXC is not available: " << ShaderCompiler::Instance().LoadError();
  }
  const auto program = std::make_shared<EffectProgram>("tests/settled.fx", kEffect, ShaderTarget::Dxil);
  const std::int32_t entry = program->Entries(0U, 0U).pixel;
  ASSERT_GE(entry, 0);
  const auto pixel = static_cast<std::uint32_t>(entry);
  EXPECT_EQ(program->SettledPixel(pixel, 0U), nullptr) << "the shader itself comes first";
  const CompiledEntry& general = program->Shader(pixel);
  ASSERT_TRUE(general.succeeded) << general.messages;
  const auto set = [&](const char* const name, const std::vector<float>& values) {
    const std::int32_t parameter = program->FindParameter(name);
    ASSERT_GE(parameter, 0) << name;
    program->Parameters().SetFloats(
      static_cast<std::uint32_t>(parameter), values.data(), static_cast<std::uint32_t>(values.size())
    );
  };
  set("Tint", {1, 1, 1, 1});
  set("Glow", {0});
  set("Other", {0.3f, 0.4f, 0.5f, 1});
  std::uint64_t frame = 1U;
  const CompiledEntry* settled = nullptr;
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (settled == nullptr && std::chrono::steady_clock::now() < until) {
    settled = program->SettledPixel(pixel, frame++);
    if (frame > SettledChoice::kFramesToSettle) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  ASSERT_NE(settled, nullptr);
  EXPECT_TRUE(settled->succeeded);
  EXPECT_NE(settled->key, general.key) << "it gets its own pipeline";
  EXPECT_LT(settled->code.size(), general.code.size());
  set("Other", {0.6f, 0.4f, 0.5f, 1});
  EXPECT_EQ(program->SettledPixel(pixel, frame++), settled) << "a value it reads as before";
  set("Glow", {0.5f});
  EXPECT_EQ(program->SettledPixel(pixel, frame), nullptr) << "within the same frame too";
  set("Glow", {0});
  EXPECT_EQ(program->SettledPixel(pixel, frame), settled);
}
