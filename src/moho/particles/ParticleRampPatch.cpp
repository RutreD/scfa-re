// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/particles/ParticleRamp.h"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <utility>
#include <vector>

#include "scfa/gal/effects/EffectText.h"

/**
 * Added in our engine implementation (`ren_ParticleRampOnce`): the changes to particle.fx of ParticleRamp.h.
 */
namespace moho::particleramp
{
  namespace
  {
    namespace text = scfa::gal::effects::text;

    constexpr std::size_t kNone = std::string_view::npos;
    constexpr std::string_view kStruct = "struct WORLD_OUTPUT";
    constexpr std::string_view kLast = "return Out;";
    /**
     * The file's two vertex shaders, and what AddParticleVertices makes of them where it did.
     */
    constexpr std::string_view kVertexShaders[] = {"WorldVS", "WorldVSAlign", "WorldVSVertex", "WorldVSAlignVertex"};

    constexpr std::string_view kFunction = R"HLSL(
// ---- FAF: a particle's ramp colour, read once for each corner (ParticleRamp.h) ----
float4 ScfaRampAt(float2 uv)
{
	return tex2Dlod(ParticleSampler1, float4(uv, 0, 0));
}

)HLSL";

    /**
     * Nothing of a particle shows whose ramp is at alpha 0, where the alpha rules: its corners fall together.
     */
    constexpr std::string_view kCorner = R"HLSL(Out.mScfaRamp = ScfaRampAt(Out.mTex1);
	if( inFades && Out.mScfaRamp.a <= 0 )
		Out.mPos = 0;
	)HLSL";

    [[nodiscard]] std::string Bare(
      const std::string_view source
    )
    {
      std::string bare(source);
      std::erase_if(bare, [](const char c) {
        return std::isspace(static_cast<unsigned char>(c)) != 0;
      });
      return bare;
    }

    /**
     * Where `word` stands on its own with a bracket behind it, from `from` on; npos when it doesn't.
     */
    [[nodiscard]] std::size_t FindCall(
      const std::string_view source,
      const std::string_view word,
      std::size_t from
    )
    {
      for (; (from = source.find(word, from)) != kNone; ++from) {
        const std::size_t next = source.find_first_not_of(" \t\r\n", from + word.size());
        if ((from == 0U || !text::IsIdentifierChar(source[from - 1U])) && next != kNone && source[next] == '(') {
          return from;
        }
      }
      return kNone;
    }

    /**
     * The braces around a function's body, whose name is at `name`; {npos, npos} when `name` is not a definition.
     */
    struct Body
    {
      std::size_t open = kNone;
      std::size_t close = kNone;
    };

    [[nodiscard]] Body BodyBehind(
      const std::string_view source,
      const std::size_t name
    )
    {
      const std::size_t bracket = name != kNone ? source.find('(', name) : kNone;
      const std::size_t end = bracket != kNone ? text::Matching(source, bracket) : kNone;
      const std::size_t open = end != kNone ? source.find('{', end) : kNone;
      if (open == kNone || source.substr(end, open - end).contains(';')) {
        return {};
      }
      const std::size_t close = text::Matching(source, open);
      return close != kNone ? Body{open, close} : Body{};
    }

    /**
     * Whether the pixel shader's alpha is the ramp's times something, or its colour is by then multiplied by it.
     */
    [[nodiscard]] bool FadesWithTheRamp(
      const std::string_view source,
      std::string_view shader,
      const std::string_view state
    )
    {
      // The twin of ParticleEffectPatch.h or EffectCoverPatch.h has the alpha in its colour already.
      constexpr std::string_view kCover = "ScfaAdd_";
      const bool covers = shader.starts_with(kCover);
      shader.remove_prefix(covers ? kCover.size() : 0U);
      if (!covers && !state.starts_with("AlphaBlend_SrcAlpha_") && !shader.ends_with("LRPremultiplied")) {
        return false;
      }
      for (const std::string_view ours :
           {"WorldPSSoft", "WorldPSFaint", "WorldPSSoftLR", "WorldPSSoftLRPremultiplied", "WorldPSLRPremultiplied"}) {
        if (shader == ours) {
          return source.contains("float SoftFade(");
        }
      }
      if (shader != "WorldPS" && shader != "LightPS") {
        return false;
      }
      const Body body = BodyBehind(source, FindCall(source, shader, 0U));
      const std::string bare =
        body.close != kNone ? Bare(source.substr(body.open, body.close + 1U - body.open)) : std::string();
      constexpr std::string_view kProduct =
        "tex2D(ParticleSampler0,inData.mTex0)*tex2D(ParticleSampler1,inData.mTex1);";
      return bare == "{PS_OUTPUTo=(PS_OUTPUT)0;o.color=" + std::string(kProduct) + "returno;}" ||
        bare == "{return" + std::string(kProduct) + "}";
    }

    /**
     * What stands in `pass`, without white space, between `from` and `to`.
     */
    [[nodiscard]] std::string_view Between(
      const std::string_view pass,
      const std::string_view from,
      const std::string_view to
    )
    {
      const std::size_t at = pass.find(from);
      const std::size_t end = at != kNone ? pass.find(to, at + from.size()) : kNone;
      return end != kNone ? pass.substr(at + from.size(), end - at - from.size()) : std::string_view{};
    }

    /**
     * Whether `inData` at `at` is what a vertex shader of a particle handed on: the last parameter of that name.
     */
    [[nodiscard]] bool TakesAParticle(
      const std::string_view source,
      std::size_t at
    )
    {
      constexpr std::string_view kName = "inData";
      while (at != 0U && (at = source.rfind(kName, at - 1U)) != kNone) {
        const std::size_t next = source.find_first_not_of(" \t\r\n", at + kName.size());
        const std::size_t type = at != 0U ? source.find_last_not_of(" \t\r\n", at - 1U) : kNone;
        if (
          next != kNone && std::string_view("),:").contains(source[next]) && type != kNone && type + 1U != at &&
          text::IsIdentifierChar(source[type])
        ) {
          std::size_t first = type;
          for (; first != 0U && text::IsIdentifierChar(source[first - 1U]); --first) {}
          return source.substr(first, type + 1U - first) == "WORLD_OUTPUT";
        }
      }
      return false;
    }

    /**
     * `true` or `false`, for the vertex shader compiled at `call` in one of the file's passes.
     */
    [[nodiscard]] std::string_view FadesArgument(
      const std::string_view source,
      const std::size_t call
    )
    {
      const std::size_t open = source.rfind('{', call);
      const std::size_t close = source.find('}', call);
      if (open == kNone || close == kNone) {
        return "false";
      }
      const std::string pass = Bare(source.substr(open, close - open));
      std::string_view shader = Between(pass, "PixelShader=compile", "(");
      constexpr std::string_view kProfile = "ps_2_0";
      shader.remove_prefix(std::min(shader.size(), kProfile.size()));
      return FadesWithTheRamp(source, shader, Between(pass, "AlphaState(", ")")) ? "true" : "false";
    }

    /**
     * Gives the vertex shaders a last parameter `inFades`, and every place that calls one what goes there; false when
     * one is called somewhere this doesn't know.
     */
    [[nodiscard]] bool AddFades(
      std::string& source
    )
    {
      const std::string before = source;
      std::vector<std::pair<std::size_t, std::string>> inserts; // in `before`
      for (const std::string_view shader : kVertexShaders) {
        const bool twin = shader.ends_with("Vertex");
        int definitions = 0;
        for (std::size_t at = 0U; (at = FindCall(before, shader, at)) != kNone; ++at) {
          const std::size_t end = text::Matching(before, before.find('(', at));
          if (end == kNone) {
            return false;
          }
          const std::size_t statement = before.find_last_of(";{}", at);
          const std::string lead = text::Squeeze(std::string_view(before).substr(statement + 1U, at - statement - 1U));
          if (lead.ends_with("WORLD_OUTPUT")) {
            ++definitions;
            inserts.emplace_back(end, ",\n\tuniform bool inFades\n");
          } else if (lead == "return" && !twin) {
            inserts.emplace_back(end, ", inFades"); // of the twin for plain vertices
          } else if (lead.contains("VertexShader = compile ")) {
            inserts.emplace_back(end, ", " + std::string(FadesArgument(before, at)));
          } else {
            return false;
          }
        }
        if (definitions != 1 && !(twin && definitions == 0)) {
          return false;
        }
      }
      std::sort(inserts.begin(), inserts.end());
      for (auto insert = inserts.rbegin(); insert != inserts.rend(); ++insert) {
        source.insert(insert->first, insert->second);
      }
      return true;
    }
  } // namespace

  bool AddParticleRamp(
    std::string& source
  )
  {
    std::string patched = text::WithoutComments(source);
    const std::size_t particle = patched.find(kStruct);
    const std::size_t end = particle != kNone ? patched.find('}', particle) : kNone;
    // A file where the new member's place is taken is another one: not every backend would notice at its build that its
    // shaders don't compile.
    if (
      patched.contains("ScfaRampAt") || end == kNone || patched.find(kStruct, particle + 1U) != kNone ||
      patched.substr(particle, end - particle).contains("TEXCOORD8") || !AddFades(patched)
    ) {
      return false;
    }

    // The pixel shaders take the corner's colour.
    int lookups = 0;
    for (std::size_t at = 0U; (at = FindCall(patched, "tex2D", at)) != kNone; ++at) {
      const std::size_t close = text::Matching(patched, patched.find('(', at));
      if (
        close != kNone &&
        Bare(std::string_view(patched).substr(at, close + 1U - at)) == "tex2D(ParticleSampler1,inData.mTex1)"
      ) {
        if (!TakesAParticle(patched, at)) {
          return false;
        }
        patched.replace(at, close + 1U - at, "inData.mScfaRamp");
        ++lookups;
      }
    }
    if (lookups == 0) {
      return false;
    }

    // The vertex shaders read it, last of all: a corner that ended before has no place on the screen.
    for (const std::string_view shader : {kVertexShaders[0], kVertexShaders[1]}) {
      const Body body = BodyBehind(patched, FindCall(patched, shader, 0U));
      const std::size_t last = body.close != kNone ? patched.rfind(kLast, body.close) : kNone;
      if (last == kNone || last < body.open) {
        return false;
      }
      patched.insert(last, kCorner);
    }
    const std::size_t members = patched.find('{', patched.find(kStruct));
    patched.insert(members + 1U, "\n   nointerpolation float4 mScfaRamp : TEXCOORD8;");
    patched.insert(patched.find(kStruct), kFunction);
    source = std::move(patched);
    return true;
  }
} // namespace moho::particleramp
