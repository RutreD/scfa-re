// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

// Added in our engine implementation: frame.fx turns the ground's fine normals with the slope they lie on (BasisPS,
// technique TCreateBasis). The turn takes "up" to the slope's normal; its middle row is written as that normal
// itself, whose x and z want the other sign. A shape leaning across the slope comes out right, one leaning up or down
// it loses its lean: over a third of it at 20 degrees, all of it at 45. The patch puts a second pass with the right
// row on the end of the file; the shipped one stays as it is.

namespace moho::groundslope
{
  /**
   * The added pass; the same as TCreateBasis but for the row.
   */
  inline constexpr const char* kTechnique = "TScfaCreateBasis";

  /**
   * Appends the pass to frame.fx's text. False, with the text as it was, when the file isn't the known one.
   */
  [[nodiscard]] inline bool PatchFrame(
    std::string& source
  )
  {
    constexpr std::string_view kShader = "float4 BasisPS(";
    constexpr std::string_view kRow = "yaxis = baseNormal;";
    constexpr std::string_view kRightRow = "yaxis = baseNormal.xyz * float3( -1, 1, -1 );";
    const std::size_t shader = source.find(kShader);
    if (
      shader == std::string::npos || source.contains(kTechnique) || !source.contains("technique TCreateBasis") ||
      !source.contains("FIXED_FUNC_VS")
    ) {
      return false;
    }
    const std::size_t end = source.find("\n}", shader);
    if (end == std::string::npos) {
      return false;
    }
    std::string twin = source.substr(shader, end + 2U - shader);
    const std::size_t row = twin.find(kRow);
    if (row == std::string::npos || twin.find(kRow, row + 1U) != std::string::npos) {
      return false;
    }
    twin.replace(row, kRow.size(), kRightRow);
    twin.replace(0U, kShader.size(), "float4 ScfaBasisPS(");
    source += "\n\n" + twin + "\n\ntechnique " + kTechnique + R"HLSL(
{
	pass P0
	{
		AlphaState( AlphaBlend_Disable )
		DepthState( Depth_Disable )
		RasterizerState( Rasterizer_Cull_None )

		VertexShader = FIXED_FUNC_VS;
		PixelShader = compile ps_2_0 ScfaBasisPS();
	}
}
)HLSL";
    return true;
  }
} // namespace moho::groundslope
