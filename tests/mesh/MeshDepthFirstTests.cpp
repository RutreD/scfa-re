// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host test of the techniques of mesh.fx that write the depth before they light (src/moho/mesh/MeshDepthFirstPatch):
// what the copies are made of, that text the patch doesn't know stays as it is, and which batches are drawn with them.
// SCFA_STOCK_FX_DIR names a folder with FAF's stock effect files, for the check of the real one.

#include <cstddef>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "../StockEffects.h"
#include "moho/mesh/MeshDepthFirst.h"
#include "moho/mesh/MeshDepthFirstPatch.h"

namespace
{
  using moho::depthfirst::PatchResult;

  std::size_t Count(
    const std::string& text,
    const std::string& needle
  )
  {
    std::size_t count = 0;
    for (std::size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) {
      ++count;
    }
    return count;
  }

  long Braces(
    const std::string& text
  )
  {
    long depth = 0;
    for (const char c : text) {
      depth += c == '{' ? 1 : (c == '}' ? -1 : 0);
    }
    return depth;
  }

  /**
   * The text from `head` to the brace that closes its block.
   */
  std::string Block(
    const std::string& text,
    const std::string& head
  )
  {
    const std::size_t begin = text.find(head);
    if (begin == std::string::npos) {
      return {};
    }
    long depth = 0;
    for (std::size_t at = begin; at < text.size(); ++at) {
      depth += text[at] == '{' ? 1 : (text[at] == '}' ? -1 : 0);
      if (text[at] == '}' && depth == 0) {
        return text.substr(begin, at + 1U - begin);
      }
    }
    return {};
  }

  std::string VertexShader(
    const std::string& name
  )
  {
    return "NORMALMAPPED_VERTEX " + name +
      "(\n    float3 position : POSITION0\n)\n{\n    NORMALMAPPED_VERTEX vertex = (NORMALMAPPED_VERTEX)0;\n"
      "    vertex.position = mul( float4(position,1), viewMatrix);\n    return vertex;\n}\n";
  }

  /**
   * A tree's technique with the lights' pass on its end, as the light patch leaves it.
   */
  std::string TreeTechnique(
    const std::string& name,
    const std::string& vertex
  )
  {
    return "technique " + name +
      "_HighFidelity\n<\n    int dynLightPasses = 1;\n    int fidelity = FIDELITY_HIGH;\n    string abstractTechnique "
      "= "
      "\"" +
      name +
      "\";\n>\n{\n    pass P0\n    {\n        AlphaState( AlphaBlend_Disable_Write_RGB )\n"
      "        RasterizerState( Rasterizer_Cull_CW )\n        DepthState( Depth_Enable )\n\n#ifndef DIRECT3D10\n"
      "        AlphaTestEnable = true;\n        AlphaRef = 0x80;\n        AlphaFunc = Greater;\n#endif\n\n"
      "        VertexShader = compile vs_1_1 " +
      vertex +
      "();\n        PixelShader = compile ps_2_a NormalMappedPS(false,false,true,  true, d3d_Greater, 0x80 );\n    }\n"
      "\n    pass PDynLight\n    {\n        ZFunc = LessEqual;\n        VertexShader = compile vs_1_1 " +
      vertex + "();\n        PixelShader = compile ps_3_0 DynLightsPS();\n    }\n}\n\n";
  }

  std::string TreeEffect()
  {
    return VertexShader("NormalMappedVS") + VertexShader("UndulatingNormalMappedVS") +
      "float4 NormalMappedPS( NORMALMAPPED_VERTEX vertex,\n    uniform bool glow ) : COLOR0\n{\n"
      "    float4 albedo = tex2D( albedoSampler, vertex.texcoord0.xy);\n    albedo.rgb = albedo.rgb * 2;\n"
      "    float alpha = mirrored ? 0.5 : ( glow ? ( specular.b + glowMinimum ) : ( vertex.material.g * albedo.a ));\n"
      "    return float4( albedo.rgb, alpha );\n}\n" +
      TreeTechnique("NormalMappedAlpha", "NormalMappedVS") +
      TreeTechnique("UndulatingNormalMappedAlpha", "UndulatingNormalMappedVS");
  }

  std::string UnitTechnique(
    const std::string& name,
    const std::string& rasterizer,
    const std::string& more = {}
  )
  {
    return "technique " + name + "_HighFidelity\n<\n    string abstractTechnique = \"" + name +
      "\";\n    int fidelity = FIDELITY_HIGH;\n>\n{\n    pass P0\n    {\n        " + rasterizer + "\n" + more +
      "\n        VertexShader = compile vs_1_1 NormalMappedVS();\n        PixelShader = compile ps_2_a " + name +
      "PS(\n            true, // glow\n            0\n        );\n    }\n}\n\n";
  }

  void ExpectUnitCopy(
    const std::string& text,
    const std::string& name
  )
  {
    const std::string copy = Block(text, "technique " + name + "DepthFirst_HighFidelity\n");
    ASSERT_FALSE(copy.empty()) << name;
    EXPECT_NE(copy.find("abstractTechnique = \"" + name + "DepthFirst\""), std::string::npos) << copy;
    const std::string depth = Block(copy, "pass PDepth");
    EXPECT_NE(depth.find("AlphaState( AlphaBlend_Disable_Write_None )"), std::string::npos) << depth;
    EXPECT_NE(depth.find("DepthState( Depth_Enable )"), std::string::npos) << depth;
    EXPECT_NE(depth.find("DepthBias = 0.000002;"), std::string::npos) << depth;
    EXPECT_NE(depth.find("PixelShader = null;"), std::string::npos) << depth;
    // The unit's own pass, with every state the depth pass changed set back.
    const std::string own = Block(copy, "pass P0");
    EXPECT_NE(own.find("AlphaBlendEnable = false; ColorWriteEnable = 0x0F;"), std::string::npos) << own;
    EXPECT_NE(own.find("ZEnable = true; ZFunc = LessEqual; ZWriteEnable = true;"), std::string::npos) << own;
    EXPECT_NE(own.find("Rasterizer_Cull_CW"), std::string::npos) << own;
    EXPECT_EQ(own.find("DepthBias"), std::string::npos) << own;
    EXPECT_LT(copy.find("pass PDepth"), copy.find("pass P0")) << copy;
    // Both passes place the model with the same vertex shader, and the pixel shader is the unit's.
    const auto shader = [](const std::string& pass, const char* const kind) {
      const std::size_t at = pass.find(kind);
      return at != std::string::npos ? pass.substr(at, pass.find(';', at) - at) : std::string();
    };
    EXPECT_EQ(shader(depth, "VertexShader = "), shader(own, "VertexShader = ")) << copy;
    const std::string original = Block(text, "technique " + name + "_HighFidelity\n");
    EXPECT_EQ(shader(own, "PixelShader = "), shader(original, "PixelShader = ")) << copy;
    // The twin that goes ahead of the ground: the depth alone, one pass, behind the model from every side.
    const std::string ahead = Block(text, "technique " + name + "DepthAhead_HighFidelity\n");
    ASSERT_FALSE(ahead.empty()) << name;
    EXPECT_NE(ahead.find("abstractTechnique = \"" + name + "DepthAhead\""), std::string::npos) << ahead;
    EXPECT_NE(ahead.find("fidelity = FIDELITY_HIGH;"), std::string::npos) << ahead;
    EXPECT_NE(ahead.find("AlphaState( AlphaBlend_Disable_Write_None )"), std::string::npos) << ahead;
    EXPECT_NE(ahead.find("RasterizerState( Rasterizer_Cull_CW )"), std::string::npos) << ahead;
    EXPECT_NE(ahead.find("DepthState( Depth_Enable )"), std::string::npos) << ahead;
    EXPECT_NE(ahead.find(" DepthBias = 0.00001;"), std::string::npos) << ahead;
    EXPECT_NE(ahead.find(" SlopeScaleDepthBias = 1.0;"), std::string::npos) << ahead;
    EXPECT_NE(ahead.find("PixelShader = null;"), std::string::npos) << ahead;
    EXPECT_EQ(Count(ahead, "pass P"), 1U) << ahead;
    EXPECT_EQ(shader(ahead, "VertexShader = "), shader(original, "VertexShader = ")) << ahead;
  }

  void ExpectTreeCopy(
    const std::string& text,
    const std::string& name,
    const std::string& vertex
  )
  {
    const std::string copy = Block(text, "technique " + name + "DepthFirst_HighFidelity\n");
    ASSERT_FALSE(copy.empty()) << name;
    EXPECT_NE(copy.find("abstractTechnique = \"" + name + "DepthFirst\""), std::string::npos) << copy;
    // The depth of the pixels that stay, and no colour.
    const std::string depth = Block(copy, "pass PDepth");
    EXPECT_NE(depth.find("AlphaState( AlphaBlend_Disable_Write_None )"), std::string::npos) << depth;
    EXPECT_NE(depth.find("DepthState( Depth_Enable )"), std::string::npos) << depth;
    EXPECT_NE(depth.find("AlphaRef = 0x80;"), std::string::npos) << depth;
    EXPECT_NE(depth.find(" ScfaTreeDepthPS();"), std::string::npos) << depth;
    // The light of the pixels at that depth, with the states the passes before must not leave behind.
    const std::string light = Block(copy, "pass P0");
    EXPECT_NE(light.find("ZEnable = true; ZFunc = Equal; ZWriteEnable = false;"), std::string::npos) << light;
    EXPECT_NE(light.find("AlphaState( AlphaBlend_Disable_Write_RGB )"), std::string::npos) << light;
    EXPECT_NE(light.find("RasterizerState( Rasterizer_Cull_CW )"), std::string::npos) << light;
    EXPECT_NE(light.find("AlphaRef = 0x80;"), std::string::npos) << light;
    EXPECT_NE(light.find(" NormalMappedPS(false,false,true,  true, d3d_Greater, 0x80 );"), std::string::npos) << light;
    EXPECT_LT(copy.find("pass PDepth"), copy.find("pass P0")) << copy;
    // One vertex shader for every pass: equal depths need equal arithmetic.
    EXPECT_EQ(Count(copy, " " + vertex + "();"), 0U) << copy;
    EXPECT_EQ(Count(copy, " ScfaExact" + vertex + "();"), Count(copy, "VertexShader = ")) << copy;
    const std::string shader = Block(text, "NORMALMAPPED_VERTEX ScfaExact" + vertex + "(");
    EXPECT_EQ(Count(shader, "    precise NORMALMAPPED_VERTEX vertex = "), 1U) << shader;
  }
} // namespace

TEST(
  MeshDepthFirst,
  Trees
)
{
  const std::string before = TreeEffect();
  std::string text = before;
  const PatchResult result = moho::depthfirst::PatchTreesDepthFirst(text);
  ASSERT_TRUE(result.patched) << result.error;
  EXPECT_EQ(result.techniques, 2);
  EXPECT_TRUE(text.starts_with(before)); // a view that draws without the copies draws as before
  EXPECT_EQ(Braces(text), 0L);
  ExpectTreeCopy(text, "NormalMappedAlpha", "NormalMappedVS");
  ExpectTreeCopy(text, "UndulatingNormalMappedAlpha", "UndulatingNormalMappedVS");
  // The lights' pass stays the last one: it is left out while there is no light.
  const std::string copy = Block(text, "technique NormalMappedAlphaDepthFirst_HighFidelity\n");
  EXPECT_NE(copy.find("dynLightPasses = 1"), std::string::npos) << copy;
  EXPECT_LT(copy.find("pass P0"), copy.find("pass PDynLight")) << copy;

  std::string again = text;
  EXPECT_FALSE(moho::depthfirst::PatchTreesDepthFirst(again).patched);
  EXPECT_EQ(again, text);
}

TEST(
  MeshDepthFirst,
  TreesWindowsLineEnds
)
{
  std::string text;
  for (const char c : TreeEffect()) {
    text += c == '\n' ? std::string("\r\n") : std::string(1U, c);
  }
  ASSERT_TRUE(moho::depthfirst::PatchTreesDepthFirst(text).patched);
  EXPECT_EQ(Count(text, "\r"), 0U);
}

TEST(
  MeshDepthFirst,
  UnknownTreesStay
)
{
  // Another alpha would cut out other pixels than the depth pass does; the rest can't be copied.
  for (const char* const known :
       {"vertex.material.g * albedo.a",
        "AlphaRef = 0x80;",
        "DepthState( Depth_Enable )",
        "NORMALMAPPED_VERTEX vertex = ",
        "technique UndulatingNormalMappedAlpha_HighFidelity"}) {
    std::string text = TreeEffect();
    text.replace(text.find(known), std::string(known).size(), "something else");
    const std::string before = text;
    const PatchResult result = moho::depthfirst::PatchTreesDepthFirst(text);
    EXPECT_FALSE(result.patched) << known;
    EXPECT_FALSE(result.error.empty()) << known;
    EXPECT_EQ(text, before) << known;
  }
}

TEST(
  MeshDepthFirst,
  Units
)
{
  const std::string before = UnitTechnique("Unit", "RasterizerState( Rasterizer_Cull_CW )") +
    UnitTechnique("UEFNavy", "RasterizerState(Rasterizer_Cull_CW)") +
    // Each of these sets a state the copy would have to know about: they stay without one.
    UnitTechnique("Aeon", "RasterizerState( Rasterizer_Cull_CW )", "        AlphaTestEnable = true;\n") +
    UnitTechnique("Insect", "RasterizerState( Rasterizer_Cull_CW )", "        DepthState( Depth_Disable )\n") +
    UnitTechnique("Metal", "RasterizerState( Rasterizer_Cull_None )");
  std::string text = before;
  const PatchResult result = moho::depthfirst::PatchUnitsDepthFirst(text);
  ASSERT_TRUE(result.patched) << result.error;
  EXPECT_EQ(result.techniques, 2);
  EXPECT_TRUE(text.starts_with(before));
  EXPECT_EQ(Braces(text), 0L);
  ExpectUnitCopy(text, "Unit");
  ExpectUnitCopy(text, "UEFNavy");
  for (const char* const stays : {"AeonDepthAhead", "InsectDepthAhead", "MetalDepthAhead"}) {
    EXPECT_EQ(text.find(stays), std::string::npos) << stays;
  }
  EXPECT_EQ(text.find("AeonDepthFirst"), std::string::npos);
  EXPECT_EQ(text.find("InsectDepthFirst"), std::string::npos);
  EXPECT_EQ(text.find("MetalDepthFirst"), std::string::npos);

  std::string again = text;
  EXPECT_FALSE(moho::depthfirst::PatchUnitsDepthFirst(again).patched);
  EXPECT_EQ(again, text);
}

TEST(
  MeshDepthFirst,
  UnknownUnitsStay
)
{
  std::string text = UnitTechnique("SomethingElse", "RasterizerState( Rasterizer_Cull_CW )");
  const std::string before = text;
  const PatchResult result = moho::depthfirst::PatchUnitsDepthFirst(text);
  EXPECT_FALSE(result.patched);
  EXPECT_FALSE(result.error.empty());
  EXPECT_EQ(text, before);
}

TEST(
  MeshDepthFirst,
  LargeModelsOnly
)
{
  using moho::depthfirst::Applies;
  using moho::depthfirst::BatchSize;
  // A group of trees near the camera, one tree alone, and trees so far that a triangle is a few pixels.
  static_assert(Applies(1, BatchSize{35U, 108.0f, 50U}));
  static_assert(!Applies(1, BatchSize{1U, 108.0f, 50U}));
  static_assert(!Applies(1, BatchSize{500U, 25.0f, 50U}));
  static_assert(!Applies(1, BatchSize{1U, 500.0f, 0U}));
  static_assert(!Applies(0, BatchSize{35U, 108.0f, 50U}));
  static_assert(Applies(2, BatchSize{1U, 1.0f, 5000U}));
  // A factory near the camera at 3840x2160, the same one at 1920x1080, and the units of a battle seen from afar.
  static_assert(Applies(1, BatchSize{1U, 328.0f, 6182U}));
  static_assert(!Applies(1, BatchSize{1U, 164.0f, 6182U}));
  static_assert(!Applies(1, BatchSize{200U, 40.0f, 800U}));
}

TEST(
  MeshDepthFirst,
  LargestGoAhead
)
{
  using moho::depthfirst::Area;
  using moho::depthfirst::BatchSize;
  using moho::depthfirst::LeastOfLargest;
  static_assert(Area(BatchSize{3U, 10.0f, 50U}) == 300.0f);
  std::vector<float> areas{5.0f, 40.0f, 10.0f, 30.0f, 20.0f};
  EXPECT_EQ(LeastOfLargest(areas, 2U), 30.0f);
  EXPECT_EQ(LeastOfLargest(areas, 4U), 10.0f);
  // all of them fit
  EXPECT_EQ(LeastOfLargest(areas, 5U), 0.0f);
  EXPECT_EQ(LeastOfLargest(areas, 16U), 0.0f);
  EXPECT_EQ(LeastOfLargest({}, 16U), 0.0f);
}

TEST(
  MeshDepthFirst,
  AheadOnceItsOwnPassWasDrawn
)
{
  moho::depthfirst::OwnPassDrawn drawn;
  EXPECT_FALSE(drawn.Has(0U)); // no key is not a key
  EXPECT_FALSE(drawn.Has(7U));
  drawn.Note(7U);
  drawn.Note(7U);
  EXPECT_TRUE(drawn.Has(7U));
  EXPECT_FALSE(drawn.Has(0U));
  // Two views with targets of different formats don't push each other out; a third format forgets the oldest.
  drawn.Note(8U);
  drawn.Note(7U);
  EXPECT_TRUE(drawn.Has(7U));
  EXPECT_TRUE(drawn.Has(8U));
  drawn.Note(9U);
  EXPECT_FALSE(drawn.Has(7U));
  EXPECT_TRUE(drawn.Has(8U));
  EXPECT_TRUE(drawn.Has(9U));
}

TEST(
  MeshDepthFirst,
  StockTrees
)
{
  std::string text = stock_effects::Read("mesh.fx");
  if (text.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  const long braces = Braces(text);
  const PatchResult result = moho::depthfirst::PatchTreesDepthFirst(text);
  ASSERT_TRUE(result.patched) << result.error;
  EXPECT_EQ(Braces(text), braces);
  ExpectTreeCopy(text, "NormalMappedAlpha", "NormalMappedVS");
  ExpectTreeCopy(text, "UndulatingNormalMappedAlpha", "UndulatingNormalMappedVS");
}

TEST(
  MeshDepthFirst,
  StockUnits
)
{
  std::string text = stock_effects::Read("mesh.fx");
  if (text.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  // The two patches don't need each other, in either order.
  ASSERT_TRUE(moho::depthfirst::PatchTreesDepthFirst(text).patched);
  const long braces = Braces(text);
  const PatchResult result = moho::depthfirst::PatchUnitsDepthFirst(text);
  ASSERT_TRUE(result.patched) << result.error;
  EXPECT_EQ(result.techniques, 11);
  EXPECT_EQ(Braces(text), braces);
  for (const char* const unit :
       {"Unit",
        "Metal",
        "Insect",
        "Aeon",
        "Seraphim",
        "AeonCZAR",
        "UEFNavy",
        "CybranNavy",
        "AeonNavy",
        "SeraphimNavy",
        "NomadsUnit"}) {
    ExpectUnitCopy(text, unit);
  }
}
