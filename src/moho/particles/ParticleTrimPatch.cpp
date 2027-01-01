// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/particles/ParticleTrim.h"

#include <algorithm>
#include <cctype>
#include <utility>

#include "scfa/gal/effects/EffectText.h"

/**
 * Added in our engine implementation (`ren_ParticleTrim`): the vertex shaders of ParticleTrim.h, made from the effect's
 * own, and the techniques they may be used in.
 */
namespace moho::particletrim
{
  namespace
  {
    namespace text = scfa::gal::effects::text;

    std::vector<Technique> sBuilt;
    std::uint32_t sVersion = 0U;

    /**
     * Before the vertex shaders. The polygon's mesh has 2 to 9 where the square's has a corner's x of -1 or 1.
     */
    constexpr std::string_view kDeclarations = R"HLSL(
// ---- FAF: particles as polygons (ParticleTrim.h) ----
float4 ScfaTrimHulls[@VECTORS@];                // five for each shape: the close hull, the wide one, sizes (WriteShape)
float4 ScfaTrimView = float4(1, 1, 0, 0);       // xy: half the viewport in pixels

static uint scfaTrimRun = 0;                    // the particle's shape in the table
static float scfaTrimSide = 0;                  // its least pixels from side to side, once ScfaTrimCorner ran

// At least how many pixels a square is from side to side, wherever and in whichever direction on it. It has its middle
// at `middle` and half of its sides are `across` and `along`, all three in clip space.
float ScfaTrimPixels(float4 middle, float4 across, float4 along)
{
	float3 c = float3(middle.xy * ScfaTrimView.xy, middle.w);
	float3 a = float3(across.xy * ScfaTrimView.xy, across.w);
	float3 b = float3(along.xy * ScfaTrimView.xy, along.w);
	float reach = abs(a.z) + abs(b.z);
	float nearest = c.z - reach;
	if (nearest <= 0)
		return 0; // it reaches behind the camera
	// The most the picture's two derivatives over the square can be, and the least their determinant can.
	float2 overA = (abs(a.xy * c.z - a.z * c.xy) + abs(a.xy * b.z - a.z * b.xy)) / (nearest * nearest);
	float2 overB = (abs(b.xy * c.z - b.z * c.xy) + abs(b.xy * a.z - b.z * a.xy)) / (nearest * nearest);
	float farthest = c.z + reach;
	float det = abs(dot(c, cross(a, b))) / (farthest * farthest * farthest);
	float squares = dot(overA, overA) + dot(overB, overB);
	float longest = 0.5 * (squares + sqrt(max(squares * squares - 4 * det * det, 0)));
	return 2 * det / sqrt(max(longest, 0.000001));
}

// The corner of the polygon's mesh, or the square's own when the particle has no shape or is too small for it: then
// each corner comes twice and two of the triangles are the square's.
float2 ScfaTrimCorner(float number, float pixels)
{
	scfaTrimSide = pixels;
	uint corner = (uint)(number - 1.5);
	uint row = scfaTrimRun * 5;
	float2 least = ScfaTrimHulls[row + 4].xy;
	if (pixels >= least.y || pixels >= least.x)
	{
		float4 four = ScfaTrimHulls[row + (corner >> 2) + (pixels >= least.x ? 0 : 2)];
		uint packed = (uint)four[corner & 3];
		return float2(packed & 4095, packed >> 12) / 1024.0 - 1;
	}
	corner = corner >> 1;
	return float2((corner == 1 || corner == 2) ? 1 : -1, corner >= 2 ? 1 : -1);
}

)HLSL";

    /**
     * Behind WorldVS's rotation; @TURN@ is what the shader itself turns the corner with.
     */
    constexpr std::string_view kBillboard = "// Billboard the quads.";
    constexpr std::string_view kWorldVS = R"HLSL(if( Corner.x > 1.5 )
		{
			float scfaHalf = Size.x + (Size.y * t);
			float3 scfaAcross = inFlat ? float3(1,0,0) : InverseViewMatrix[0].xyz;
			float3 scfaAlong = inFlat ? float3(0,0,1) : InverseViewMatrix[1].xyz;
			Corner = ScfaTrimCorner(Corner.x, ScfaTrimPixels(mul(float4(pos, 1), WorldToProjection),
				mul(float4(scfaAcross * scfaHalf, 0), WorldToProjection),
				mul(float4(scfaAlong * scfaHalf, 0), WorldToProjection)));
			@TURN@
		}

		)HLSL";
    constexpr std::string_view kAlignOffset = "xoffset = normalize(xoffset) * Corner.x";
    constexpr std::string_view kWorldVSAlign = R"HLSL(if( Corner.x > 1.5 )
		{
			float scfaHalf = Size.x + (Size.y * t);
			Corner = ScfaTrimCorner(Corner.x, ScfaTrimPixels(mul(float4(pos, 1), Projection),
				mul(float4(normalize(xoffset) * scfaHalf, 0), Projection),
				mul(float4(viewspacedirection * scfaHalf, 0), Projection)));
		}
		)HLSL";

    /**
     * `source` without its comments and white space.
     */
    [[nodiscard]] std::string Bare(
      const std::string_view source
    )
    {
      std::string bare = text::WithoutComments(source);
      std::erase_if(bare, [](const char c) {
        return std::isspace(static_cast<unsigned char>(c)) != 0;
      });
      return bare;
    }

    [[nodiscard]] std::size_t CountOf(
      const std::string_view source,
      const std::string_view what
    )
    {
      std::size_t count = 0U;
      for (std::size_t at = source.find(what); at != std::string_view::npos; at = source.find(what, at + 1U)) {
        ++count;
      }
      return count;
    }

    /**
     * Where a function's body lies in the source, braces included; empty when it isn't there once.
     */
    [[nodiscard]] std::string_view BodyOf(
      const std::string_view source,
      const std::string_view definition
    )
    {
      const std::size_t at = source.find(definition);
      if (at == std::string_view::npos || source.find(definition, at + 1U) != std::string_view::npos) {
        return {};
      }
      const std::size_t open = source.find('{', at);
      const std::size_t close = open != std::string_view::npos ? text::Matching(source, open) : open;
      return close != std::string_view::npos ? source.substr(open, close + 1U - open) : std::string_view{};
    }

    /**
     * Whether the shader's texture coordinates are the corner's place in the frame, and `corners` uses of it all.
     */
    [[nodiscard]] bool TextureFollowsCorner(
      const std::string_view body,
      const std::size_t corners
    )
    {
      const std::string bare = Bare(body);
      const auto once = [&bare](const std::string_view what) {
        return CountOf(bare, what) == 1U;
      };
      const bool placed = once("Out.mTex0=(Corner.xy+1)*0.5;") || once("Out.mTex0.xy=(Corner.xy+1)*0.5;");
      return placed && CountOf(bare, "Corner") == corners && CountOf(bare, "mTex0") == 5U &&
        once("floatt=time-inTime.x;") && once("floatframerate=inTime.z;") && once("floatframesize=inTime.w;") &&
        once("floatframe=floor(framerate*t);") && once("Out.mTex0.x*=framesize;") &&
        once("Out.mTex0.x+=framesize*frame;") && once("Out.mTex0.y*=inTexOffset.z;") &&
        once("Out.mTex0.y+=inTexOffset.x;");
    }

    /**
     * Whether the pixel shader gives the product of the two texels, or what our other patches make of it.
     */
    [[nodiscard]] bool MultipliesTexels(
      const std::string_view source,
      std::string_view shader
    )
    {
      for (const std::string_view wrapper : {"ScfaAdd_", "ScfaExclude_"}) {
        if (shader.starts_with(wrapper) && source.contains("ScfaCoverLight")) {
          shader.remove_prefix(wrapper.size());
        }
      }
      for (const std::string_view ours : {"WorldPSSoft", "WorldPSSoftPremod", "WorldPSFaint", "WorldPSFaintPremod"}) {
        if (shader == ours) {
          return source.contains("float SoftFade(");
        }
      }
      return shader == "WorldPS" &&
        Bare(BodyOf(source, "PS_OUTPUT WorldPS(")) ==
        "{PS_OUTPUTo=(PS_OUTPUT)0;o.color=tex2D(ParticleSampler0,inData.mTex0)*tex2D(ParticleSampler1,inData.mTex1);"
        "returno;}";
    }

    /**
     * What shows in a blend state of the effect. All of them leave the target's alpha alone.
     */
    [[nodiscard]] Shown ShownIn(
      const std::string_view state,
      const std::string_view shader
    ) noexcept
    {
      if (state == "AlphaBlend_One_InvSrcAlpha_Write_RGB") {
        // The twins that cover the ground blend this way what their wrapper makes of an ADD or an exclusion: nothing
        // where the product, or the colour, is 0.
        return shader.starts_with("ScfaAdd_") ? Shown::Both
                                              : (shader.starts_with("ScfaExclude_") ? Shown::Colour : Shown::Either);
      }
      if (shader.starts_with("Scfa")) {
        return Shown::Unknown;
      }
      if (state == "AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB") {
        return Shown::Alpha;
      }
      if (state == "AlphaBlend_SrcAlpha_One" || state == "AlphaBlend_SrcAlpha_One_Write_RGB") {
        return Shown::Both;
      }
      if (state == "AlphaBlend_Zero_InvSrcColor" || state == "AlphaBlend_InvDestColor_InvSrcColor") {
        return Shown::Colour;
      }
      return Shown::Unknown;
    }

    /**
     * What stands between `from` and `to`, behind `before`, in a pass without white space.
     */
    [[nodiscard]] std::string_view Between(
      const std::string_view pass,
      const std::string_view from,
      const std::string_view to
    )
    {
      const std::size_t at = pass.find(from);
      if (at == std::string_view::npos || pass.find(from, at + 1U) != std::string_view::npos) {
        return {};
      }
      const std::size_t begin = at + from.size();
      const std::size_t end = pass.find(to, begin);
      return end != std::string_view::npos ? pass.substr(begin, end - begin) : std::string_view{};
    }

    /**
     * The shader a stage of the pass is compiled from, behind its profile: `WorldVS(false,true)`.
     */
    [[nodiscard]] std::string_view ShaderOf(
      const std::string_view pass,
      const std::string_view stage
    )
    {
      std::string_view call = Between(pass, stage, ";");
      constexpr std::string_view kProfile = "vs_1_1"; // as long as ps_2_0
      return call.size() > kProfile.size() && call[2] == '_' && call[4] == '_' ? call.substr(kProfile.size())
                                                                               : std::string_view{};
    }
  } // namespace

  bool AddParticleTrim(
    std::string& source,
    const std::uint32_t runs,
    std::vector<Technique>& techniques
  )
  {
    techniques.clear();
    constexpr std::string_view kStruct = "struct WORLD_OUTPUT";
    const std::string_view world = BodyOf(source, "WORLD_OUTPUT WorldVS(");
    const std::string_view align = BodyOf(source, "WORLD_OUTPUT WorldVSAlign(");
    if (
      source.contains("ScfaTrimHulls") || CountOf(source, kStruct) != 1U || CountOf(world, kBillboard) != 1U ||
      CountOf(align, kAlignOffset) != 1U || !TextureFollowsCorner(world, 5U) || !TextureFollowsCorner(align, 3U)
    ) {
      return false;
    }
    // The two lines that turn the corner, for the one that takes its place.
    const std::size_t turnBegin = world.find("rotatedquad.x =");
    const std::size_t turnSecond = world.find("rotatedquad.y =");
    const std::size_t turnEnd = turnSecond != std::string_view::npos ? world.find(';', turnSecond) : turnSecond;
    if (turnBegin == std::string_view::npos || turnEnd == std::string_view::npos || turnBegin > turnSecond) {
      return false;
    }
    const std::string turn(world.substr(turnBegin, turnEnd + 1U - turnBegin));
    if (
      Bare(turn) != "rotatedquad.x=Corner.x*rotcos-Corner.y*rotsin;rotatedquad.y=Corner.x*rotsin+Corner.y*rotcos;" ||
      turnEnd > world.find(kBillboard)
    ) {
      return false;
    }

    const std::string plainSource = text::WithoutComments(source);
    for (const text::Item& item : text::SplitItems(plainSource)) {
      if (!item.braced || !text::StartsWithWord(item.head, "technique")) {
        continue;
      }
      const std::string head = text::Squeeze(item.head);
      const std::string name = head.substr(std::min(head.find(' '), head.size() - 1U) + 1U);
      const std::string pass = Bare(item.body);
      const std::string_view vertex = ShaderOf(pass, "VertexShader=compile");
      const std::string_view pixel = ShaderOf(pass, "PixelShader=compile");
      const std::string_view shader = pixel.substr(0U, pixel.find('('));
      const bool known = vertex.starts_with("WorldVS(") || vertex.starts_with("WorldVSAlign(");
      const std::string_view plain = std::string_view(name).ends_with("_HDR")
        ? std::string_view(name).substr(0U, name.size() - 4U)
        : std::string_view(name);
      if (!known || plain.ends_with("_LR") || CountOf(pass, "pass") != 1U || !MultipliesTexels(source, shader)) {
        continue;
      }
      const Shown shown = ShownIn(Between(pass, "AlphaState(", ")"), shader);
      if (shown != Shown::Unknown) {
        techniques.push_back({name, shown, vertex.contains("(true,")});
      }
    }
    if (techniques.empty()) {
      return false;
    }

    std::string trimmed(kWorldVS);
    constexpr std::string_view kTurn = "@TURN@";
    trimmed.replace(trimmed.find(kTurn), kTurn.size(), turn);
    std::string declarations(kDeclarations);
    constexpr std::string_view kSize = "@VECTORS@";
    declarations.replace(declarations.find(kSize), kSize.size(), std::to_string(kVectors * runs));
    source.insert(source.find(kAlignOffset), kWorldVSAlign);
    source.insert(source.find(kBillboard), trimmed);
    source.insert(source.find(kStruct), declarations);
    return true;
  }

  void SetBuiltTechniques(
    std::vector<Technique> techniques
  )
  {
    sBuilt = std::move(techniques);
    ++sVersion;
  }

  const Technique* FindTechnique(
    const std::string_view name
  ) noexcept
  {
    const auto found = std::find_if(sBuilt.begin(), sBuilt.end(), [name](const Technique& technique) {
      return technique.name == name;
    });
    return found != sBuilt.end() ? &*found : nullptr;
  }

  bool TechniquesBuilt() noexcept
  {
    return !sBuilt.empty();
  }

  std::uint32_t BuiltVersion() noexcept
  {
    return sVersion;
  }
} // namespace moho::particletrim
