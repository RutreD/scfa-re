// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/mesh/MeshDepthFirstPatch.h"

#include <cstddef>
#include <string_view>

namespace moho::depthfirst
{
  namespace
  {
    constexpr std::size_t kNone = std::string::npos;

    std::size_t Count(
      const std::string_view text,
      const std::string_view needle
    )
    {
      std::size_t count = 0U;
      for (std::size_t at = text.find(needle); at != kNone; at = text.find(needle, at + needle.size())) {
        ++count;
      }
      return count;
    }

    /**
     * Replaces the only `from` in `text`; false, with `text` as it was, when there is none or more than one.
     */
    bool ReplaceOnly(
      std::string& text,
      const std::string_view from,
      const std::string_view to
    )
    {
      if (Count(text, from) != 1U) {
        return false;
      }
      text.replace(text.find(from), from.size(), to);
      return true;
    }

    /**
     * The text from `begin` to the brace that closes the first one opened after it, or nothing.
     */
    std::string Block(
      const std::string_view text,
      const std::size_t begin
    )
    {
      int depth = 0;
      for (std::size_t at = begin; at < text.size(); ++at) {
        if (text[at] == '{') {
          ++depth;
        } else if (text[at] == '}' && --depth <= 0) {
          return depth == 0 ? std::string(text.substr(begin, at + 1U - begin)) : std::string();
        }
      }
      return {};
    }

    /**
     * The block that `head` starts, or nothing unless `head` is in `text` once.
     */
    std::string OnlyBlock(
      const std::string_view text,
      const std::string_view head
    )
    {
      return Count(text, head) == 1U ? Block(text, text.find(head)) : std::string();
    }

    /**
     * The high-fidelity technique `name` as `<name>DepthFirst`, or nothing when the text isn't as expected.
     */
    std::string CopyTechnique(
      const std::string& source,
      const std::string& name
    )
    {
      std::string copy = OnlyBlock(source, "technique " + name + "_HighFidelity\n");
      if (
        copy.empty() || Count(copy, "pass P0\n") != 1U ||
        !ReplaceOnly(
          copy, "technique " + name + "_HighFidelity\n", "technique " + name + "DepthFirst_HighFidelity\n"
        ) ||
        !ReplaceOnly(copy, "abstractTechnique = \"" + name + "\"", "abstractTechnique = \"" + name + "DepthFirst\"")
      ) {
        return {};
      }
      return copy;
    }

    constexpr std::string_view kCull = "RasterizerState( Rasterizer_Cull_CW )";
    constexpr std::string_view kDepth = "DepthState( Depth_Enable )";
    constexpr std::string_view kNoColour = "AlphaState( AlphaBlend_Disable_Write_None )";

    /**
     * What NormalMappedPS decides a tree's pixels by: the depth pass has to come to the same alpha.
     */
    constexpr std::string_view kTreePixel = "float4 NormalMappedPS( NORMALMAPPED_VERTEX vertex,";
    constexpr std::string_view kTreeAlbedo = "float4 albedo = tex2D( albedoSampler, vertex.texcoord0.xy);\n";
    constexpr std::string_view kTreeAlpha =
      "float alpha = mirrored ? 0.5 : ( glow ? ( specular.b + glowMinimum ) : ( vertex.material.g * albedo.a ));\n";
    constexpr std::string_view kTreeCall = "NormalMappedPS(false,false,true,  true, d3d_Greater, 0x80 )";
    constexpr std::string_view kTreeBlend = "AlphaState( AlphaBlend_Disable_Write_RGB )";
    constexpr std::string_view kTreeDepthPixel = R"FX(
// The alpha NormalMappedPS gives a tree outside the water's mirror.
float4 ScfaTreeDepthPS( NORMALMAPPED_VERTEX vertex ) : COLOR0
{
    return float4( 0, 0, 0, vertex.material.g * tex2D( albedoSampler, vertex.texcoord0.xy).a );
}
)FX";

    /**
     * The opaque units' techniques. The ones with more passes, a blend or a cut-out texture are drawn as they are.
     */
    constexpr const char* kUnits[] = {
      "Unit",
      "Metal",
      "Insect",
      "Aeon",
      "Seraphim",
      "AeonCZAR",
      "UEFNavy",
      "CybranNavy",
      "AeonNavy",
      "SeraphimNavy",
      "NomadsUnit",
    };
    /**
     * The unit's own pass sets nothing but its rasterizer, so it has to undo what the pass before it set.
     */
    constexpr std::string_view kUnitStates = "        AlphaBlendEnable = false; ColorWriteEnable = 0x0F;\n"
                                             "        ZEnable = true; ZFunc = LessEqual; ZWriteEnable = true;\n";
    /**
     * Behind the model by far more than two pipelines' positions can differ, and by nothing one can see.
     */
    constexpr std::string_view kUnitDepthStates = "        AlphaState( AlphaBlend_Disable_Write_None )\n"
                                                  "        RasterizerState( Rasterizer_Cull_CW )\n"
                                                  "        DepthState( Depth_Enable )\n"
                                                  "        DepthBias = 0.000002;\n";
    /**
     * Ahead of the ground a pixel the model's own pass missed would show the sky: farther behind it, more so where a
     * triangle is seen from its edge.
     */
    constexpr std::string_view kUnitAheadStates = "        AlphaState( AlphaBlend_Disable_Write_None )\n"
                                                  "        RasterizerState( Rasterizer_Cull_CW )\n"
                                                  "        DepthState( Depth_Enable )\n"
                                                  "        DepthBias = 0.00001; SlopeScaleDepthBias = 1.0;\n";
  } // namespace

  PatchResult PatchTreesDepthFirst(
    std::string& text
  )
  {
    PatchResult result;
    std::string source = text;
    std::erase(source, '\r'); // the game's files come with either line end
    if (source.find("ScfaTreeDepthPS") != kNone) {
      result.error = "the trees' depth pass is in it already";
      return result;
    }
    const std::string pixel = OnlyBlock(source, kTreePixel);
    if (
      Count(pixel, kTreeAlbedo) != 1U || Count(pixel, kTreeAlpha) != 1U || Count(pixel, "albedo =") != 1U ||
      Count(pixel, "albedo.a =") != 0U
    ) {
      result.error = "NormalMappedPS has another alpha";
      return result;
    }

    struct Tree
    {
      const char* technique;
      const char* vertex;
    };
    static constexpr Tree kTrees[] = {
      {"NormalMappedAlpha", "NormalMappedVS"},
      {"UndulatingNormalMappedAlpha", "UndulatingNormalMappedVS"},
    };
    std::string added(kTreeDepthPixel);
    for (const Tree& tree : kTrees) {
      const std::string name(tree.vertex);
      std::string vertex = OnlyBlock(source, "NORMALMAPPED_VERTEX " + name + "(");
      if (
        !ReplaceOnly(vertex, "NORMALMAPPED_VERTEX " + name + "(", "NORMALMAPPED_VERTEX ScfaExact" + name + "(") ||
        !ReplaceOnly(vertex, "    NORMALMAPPED_VERTEX vertex = ", "    precise NORMALMAPPED_VERTEX vertex = ")
      ) {
        result.error = name + " is another one";
        return result;
      }

      std::string technique = CopyTechnique(source, tree.technique);
      const std::size_t passAt = technique.find("pass P0\n");
      std::string first = passAt != kNone ? Block(technique, passAt) : std::string();
      std::string second = first;
      if (
        Count(first, "AlphaRef = 0x80;") != 1U || Count(first, "AlphaFunc = Greater;") != 1U ||
        Count(first, " " + name + "();") != 1U || !ReplaceOnly(first, "pass P0\n", "pass PDepth\n") ||
        !ReplaceOnly(first, kTreeBlend, kNoColour) || !ReplaceOnly(first, kTreeCall, "ScfaTreeDepthPS()") ||
        Count(second, kTreeBlend) != 1U || Count(second, kCull) != 1U ||
        !ReplaceOnly(second, kDepth, "ZEnable = true; ZFunc = Equal; ZWriteEnable = false;")
      ) {
        result.error = std::string(tree.technique) + " is another one";
        return result;
      }
      technique.replace(passAt, Block(technique, passAt).size(), first + "\n    " + second);
      // every pass, the lights' too, from the one vertex shader
      const std::string call = " " + name + "();";
      const std::string exact = " ScfaExact" + name + "();";
      for (std::size_t at = technique.find(call); at != kNone; at = technique.find(call, at + exact.size())) {
        technique.replace(at, call.size(), exact);
      }
      added += "\n" + vertex + "\n\n" + technique + "\n";
      ++result.techniques;
    }
    text = source + added;
    result.patched = true;
    return result;
  }

  PatchResult PatchUnitsDepthFirst(
    std::string& text
  )
  {
    PatchResult result;
    std::string source = text;
    std::erase(source, '\r');
    if (source.find("technique UnitDepthFirst_HighFidelity") != kNone) {
      result.error = "the units' depth pass is in it already";
      return result;
    }
    std::string added;
    for (const char* const unit : kUnits) {
      std::string technique = CopyTechnique(source, unit);
      const std::size_t passAt = technique.find("pass P0\n");
      std::string pass = passAt != kNone ? Block(technique, passAt) : std::string();
      const std::size_t length = pass.size();
      const std::size_t shaderAt = pass.find("VertexShader = ");
      const std::size_t shaderEnd = pass.find(';', shaderAt);
      const std::size_t states = pass.find("{\n");
      if (
        shaderAt == kNone || shaderEnd == kNone || states == kNone || Count(pass, "VertexShader = ") != 1U ||
        Count(pass, "State(") != 1U || Count(pass, "(Rasterizer_Cull_CW)") + Count(pass, kCull) != 1U ||
        Count(pass, "Enable = ") != 0U
      ) {
        continue;
      }
      const std::string shaders =
        "\n        " + pass.substr(shaderAt, shaderEnd + 1U - shaderAt) + "\n        PixelShader = null;\n    }\n";
      const std::string depth = "pass PDepth\n    {\n" + std::string(kUnitDepthStates) + shaders + "\n    ";
      pass.insert(states + 2U, kUnitStates);
      technique.replace(passAt, length, depth + pass);
      added += "\n" + technique + "\n";
      const std::string name(unit);
      added += "\ntechnique " + name + "DepthAhead_HighFidelity\n<\n    string abstractTechnique = \"" + name +
        "DepthAhead\";\n    int fidelity = FIDELITY_HIGH;\n>\n{\n    pass P0\n    {\n" + std::string(kUnitAheadStates) +
        shaders + "}\n";
      ++result.techniques;
    }
    if (result.techniques == 0) {
      result.error = "no unit technique is as expected";
      return result;
    }
    text = source + added;
    result.patched = true;
    return result;
  }
} // namespace moho::depthfirst
