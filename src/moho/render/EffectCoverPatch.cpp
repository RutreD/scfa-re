// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/EffectCoverPatch.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace moho::effectcover
{
  namespace
  {
    /**
     * Appended to particle.fx before the wrappers. `HdrCover.x` is how much of the ground an additive effect's own
     * brightness takes away: any number of layers of one colour then ends at that colour / HdrCover.x.
     */
    constexpr std::string_view kParticleCode = R"HLSL(

// ---- FAF: effects over a bright floating-point frame (EffectCover.cpp) ----
float4 HdrCover = float4(0, 0, 0, 0);

float4 ScfaCoverLight(float3 light)
{
	light = max(light, 0.0);
	return float4(light, saturate(HdrCover.x * max(light.r, max(light.g, light.b))));
}

// For the blends that take the source by its alpha and add it.
float4 ScfaCoverAdd(float4 color)
{
	return ScfaCoverLight(color.rgb * saturate(color.a));
}

// For the blends that add the source as it is.
float4 ScfaCoverOne(float4 color)
{
	return ScfaCoverLight(color.rgb);
}

// For the exclusion blend, src * (1 - dst) + dst * (1 - src): the same light over black, but over bright ground the
// source's own colour instead of what is left of the ground without it (dark, and below 0 where the ground is above 1).
float4 ScfaCoverExclude(float4 color)
{
	float3 light = saturate(color.rgb);
	return float4(light, saturate(2.0 * dot(light, float3(0.3333, 0.3334, 0.3333))));
}
)HLSL";

    /**
     * Before the first shield shader of mesh.fx.
     */
    constexpr std::string_view kShieldCode =
      R"HLSL(// ---- FAF: shields over a bright floating-point frame (EffectCover.cpp) ----
// x: 1 holds a shield at its own colour, at most 1; y: the share of its white taken out; z: how much an additive shield
// covers what is behind it; w: 1 in the floating-point frame
float4 HdrShield = float4(0, 0, 0, 0);

float4 ScfaShieldHold(float4 color)
{
    if (HdrShield.x > 0.0)
    {
        // the grey part of a bright colour is what makes a rim white: less of it, then the brightest channel to 1
        float3 shown = max(color.rgb, 0.0);
        float grey = min(shown.r, min(shown.g, shown.b));
        shown -= HdrShield.y * grey * saturate(grey);
        color = float4(shown / max(max(shown.r, max(shown.g, shown.b)), 1.0), saturate(color.a));
    }
    return color;
}

// A shield that was added to what is behind it, for the blend One / InvSrcAlpha: without a cover (z = 0) the same sum.
// An 8-bit target cut the shader's output to 0..1 before the sum, so it is cut here.
float4 ScfaShieldAdd(float4 color)
{
    color = ScfaShieldHold(color);
    if (HdrShield.w < 0.5)
    {
        color = saturate(color);
    }
    float3 light = color.rgb * color.a;
    return float4(light, saturate(HdrShield.x * HdrShield.z * max(light.r, max(light.g, light.b))));
}

)HLSL";

    /**
     * Appended to frame.fx: g (at most GlowRoom, its hue kept) * (1 - head) + head, so the glow fills the room up to
     * white and never reaches it. Colour only, as TFrameAdd: the head's alpha is the glow amount and the water mask.
     */
    constexpr std::string_view kBloomRoomCode = R"HLSL(

// ---- FAF: the bloom into the room left up to white (EffectCover.cpp) ----
float GlowRoom = 0.6;

float4 ScfaAddRoomPS(
	float4 Pos	 : POSITION,
    float2 Tex1  : TEXCOORD0,
    float2 Tex2  : TEXCOORD1
    ) : COLOR
{
	float3 glow = tex2D(FrameSamplerLinear1, Tex1).rgb;
	float top = max(glow.r, max(glow.g, glow.b));
	float room = max(GlowRoom, 0.001);
	return float4(glow * (room * (1.0 - exp(-top / room)) / max(top, 0.0001)), 1);
}

technique TScfaFrameAddRoom
{
    pass P0
    {
        AlphaBlendEnable = true;
        ColorWriteEnable = 0x07;
        SrcBlend = InvDestColor;
        DestBlend = One;
        RasterizerState( Rasterizer_Cull_None )
        DepthState( Depth_Disable )

        VertexShader = FIXED_FUNC_VS;
        PixelShader = compile ps_2_0 ScfaAddRoomPS();
    }
}
)HLSL";

    [[nodiscard]] bool IsWordChar(
      const char c
    ) noexcept
    {
      return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
    }

    [[nodiscard]] std::string_view Trimmed(
      std::string_view text
    ) noexcept
    {
      while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
        text.remove_prefix(1U);
      }
      while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
        text.remove_suffix(1U);
      }
      return text;
    }

    /**
     * The place of the bracket that closes the one at `open`; line comments in between are skipped.
     */
    [[nodiscard]] std::size_t MatchingBracket(
      const std::string_view text,
      const std::size_t open,
      const char opening,
      const char closing
    )
    {
      int depth = 0;
      for (std::size_t index = open; index < text.size(); ++index) {
        if (text[index] == '/' && index + 1U < text.size() && text[index + 1U] == '/') {
          index = text.find('\n', index);
          if (index == std::string_view::npos) {
            break;
          }
        } else if (text[index] == opening) {
          ++depth;
        } else if (text[index] == closing && --depth == 0) {
          return index;
        }
      }
      return std::string_view::npos;
    }

    /**
     * One pixel shader's definition: `<returns> <name>(<parameters>) [: semantic] { ... }`.
     */
    struct ShaderFunction
    {
      std::size_t begin = 0U; // of the return type
      std::size_t end = 0U;   // past the closing brace
      std::string returns;
      std::string parameters;
    };

    bool FindFunction(
      const std::string_view source,
      const std::string_view name,
      ShaderFunction& found
    )
    {
      for (std::size_t at = source.find(name); at != std::string_view::npos; at = source.find(name, at + 1U)) {
        std::size_t open = at + name.size();
        if (at == 0U || IsWordChar(source[at - 1U]) || (open < source.size() && IsWordChar(source[open]))) {
          continue;
        }
        while (open < source.size() && (source[open] == ' ' || source[open] == '\t')) {
          ++open;
        }
        const std::size_t line = source.rfind('\n', at) + 1U; // npos + 1 is 0: the first line
        const std::string_view returns = Trimmed(source.substr(line, at - line));
        if (
          open >= source.size() || source[open] != '(' || returns.empty() ||
          !std::all_of(returns.begin(), returns.end(), IsWordChar)
        ) {
          continue;
        }
        const std::size_t close = MatchingBracket(source, open, '(', ')');
        const std::size_t body = close != std::string_view::npos ? source.find('{', close) : std::string_view::npos;
        if (body == std::string_view::npos || source.substr(close, body - close).find(';') != std::string_view::npos) {
          continue; // a declaration
        }
        const std::size_t end = MatchingBracket(source, body, '{', '}');
        if (end == std::string_view::npos) {
          continue;
        }
        found.begin = line;
        found.end = end + 1U;
        found.returns = returns;
        found.parameters = Trimmed(source.substr(open + 1U, close - open - 1U));
        return true;
      }
      return false;
    }

    /**
     * The names of a parameter list, as a call passes them on.
     */
    [[nodiscard]] std::string CallArguments(
      const std::string_view parameters
    )
    {
      std::string arguments;
      std::size_t from = 0U;
      while (from < parameters.size()) {
        const std::size_t comma = std::min(parameters.find(',', from), parameters.size());
        std::string_view one = parameters.substr(from, comma - from);
        one = Trimmed(one.substr(0U, one.find_first_of(":=[")));
        std::size_t word = one.size();
        while (word > 0U && IsWordChar(one[word - 1U])) {
          --word;
        }
        if (!arguments.empty()) {
          arguments += ", ";
        }
        arguments += one.substr(word);
        from = comma + 1U;
      }
      return arguments;
    }

    /**
     * `wrapper`, a shader with `function`'s parameters that gives `through(function(...))`; empty for other types.
     */
    [[nodiscard]] std::string BuildWrapper(
      const ShaderFunction& function,
      const std::string_view name,
      const std::string_view wrapper,
      const std::string_view through
    )
    {
      const std::string call = std::string(name) + "(" + CallArguments(function.parameters) + ")";
      if (function.returns == "PS_OUTPUT") {
        return "\nPS_OUTPUT " + std::string(wrapper) + "(" + function.parameters +
          ")\n{\n    PS_OUTPUT scfaOut = " + call + ";\n    scfaOut.color = " + std::string(through) +
          "(scfaOut.color);\n    return scfaOut;\n}\n";
      }
      if (function.returns == "float4") {
        return "\nfloat4 " + std::string(wrapper) + "(" + function.parameters + ") : COLOR\n{\n    return " +
          std::string(through) + "(" + call + ");\n}\n";
      }
      return {};
    }

    /**
     * One technique: `open`..`close` is its `{ ... }`.
     */
    struct Technique
    {
      std::string name;
      std::size_t open = 0U;
      std::size_t close = 0U;
    };

    [[nodiscard]] std::vector<Technique> FindTechniques(
      const std::string& source
    )
    {
      constexpr std::string_view kKeyword = "technique ";
      std::vector<Technique> found;
      std::size_t at = 0U;
      while ((at = source.find(kKeyword, at)) != std::string::npos) {
        const bool lineStart = at == 0U || source[at - 1U] == '\n';
        const std::size_t nameBegin = source.find_first_not_of(" \t", at + kKeyword.size());
        at += kKeyword.size();
        const std::size_t nameEnd = source.find_first_of(" \t\r\n{", nameBegin);
        if (!lineStart || nameEnd == std::string::npos) {
          continue;
        }
        Technique technique;
        technique.name = source.substr(nameBegin, nameEnd - nameBegin);
        technique.open = source.find('{', nameEnd);
        technique.close =
          technique.open != std::string::npos ? MatchingBracket(source, technique.open, '{', '}') : std::string::npos;
        if (technique.close == std::string::npos) {
          continue;
        }
        at = technique.close;
        found.push_back(std::move(technique));
      }
      return found;
    }

    /**
     * A place in a text, `begin`..`end`, and what stands there.
     */
    struct Span
    {
      std::size_t begin = 0U;
      std::size_t end = 0U;
      std::string text;

      [[nodiscard]] bool Found() const noexcept
      {
        return end > begin;
      }
    };

    /**
     * The name in the `AlphaState( name )` last set before `until`, from `from` on.
     */
    [[nodiscard]] Span LastAlphaState(
      const std::string& text,
      const std::size_t from,
      const std::size_t until
    )
    {
      Span state;
      const std::size_t at = text.rfind("AlphaState", until);
      if (at == std::string::npos || at < from) {
        return state;
      }
      const std::size_t open = text.find('(', at);
      const std::size_t close = open != std::string::npos ? text.find(')', open) : std::string::npos;
      if (close == std::string::npos || close > until) {
        return state;
      }
      state.begin = open + 1U;
      state.end = close;
      state.text = Trimmed(std::string_view(text).substr(open + 1U, close - open - 1U));
      return state;
    }

    /**
     * The shader's name in the next `PixelShader = compile <profile> name(` from `from` on, before `until`.
     */
    [[nodiscard]] Span NextPixelShader(
      const std::string& text,
      const std::size_t from,
      const std::size_t until
    )
    {
      Span shader;
      const std::size_t at = text.find("PixelShader", from);
      const std::size_t compile = at != std::string::npos ? text.find("compile", at) : std::string::npos;
      const std::size_t open = compile != std::string::npos ? text.find('(', compile) : std::string::npos;
      if (open == std::string::npos || open > until) {
        return shader;
      }
      std::size_t end = open;
      while (end > compile && std::isspace(static_cast<unsigned char>(text[end - 1U])) != 0) {
        --end;
      }
      std::size_t begin = end;
      while (begin > compile && IsWordChar(text[begin - 1U])) {
        --begin;
      }
      shader.begin = begin;
      shader.end = end;
      shader.text = text.substr(begin, end - begin);
      return shader;
    }

    /**
     * `text` with `span` replaced by ` with `.
     */
    void Replace(
      std::string& text,
      const Span& span,
      const std::string& with
    )
    {
      text.replace(span.begin, span.end - span.begin, with);
    }
  } // namespace

  PatchResult PatchParticleCover(
    std::string& source
  )
  {
    PatchResult result;
    if (source.contains("HdrCover")) {
      result.error = "already patched";
      return result;
    }
    std::string wrappers;
    std::string twins;
    std::set<std::string> written;
    for (const Technique& technique : FindTechniques(source)) {
      const std::string_view name = technique.name;
      const bool lowResolution = name.ends_with("_LR");
      // `_XV` draws particles as plain vertices (AddParticleVertices): another vertex shader, the same pixel shader
      const std::string_view plain = lowResolution || name.ends_with("_XV") ? name.substr(0U, name.size() - 3U) : name;
      if (!plain.ends_with("_ADD") && !plain.ends_with("_MODULATE2XINVERSE")) {
        continue;
      }
      std::string body = source.substr(technique.open, technique.close - technique.open + 1U);
      const Span shader = NextPixelShader(body, 0U, body.size());
      const Span state = shader.Found() ? LastAlphaState(body, 0U, shader.begin) : Span{};
      ShaderFunction function;
      if (!state.Found() || !FindFunction(source, shader.text, function)) {
        result.error = technique.name + ": its blend state or pixel shader not found";
        return result;
      }
      std::string_view through;
      std::string_view prefix;
      if (state.text.starts_with("AlphaBlend_SrcAlpha_One")) {
        through = "ScfaCoverAdd";
        prefix = "ScfaAdd_";
      } else if (state.text.starts_with("AlphaBlend_One_One")) {
        through = "ScfaCoverOne";
        prefix = "ScfaOne_";
      } else if (state.text.starts_with("AlphaBlend_InvDestColor_InvSrcColor")) {
        through = "ScfaCoverExclude";
        prefix = "ScfaExclude_";
      } else {
        result.error = technique.name + ": blend state " + state.text + " not known";
        return result;
      }
      const std::string wrapper = std::string(prefix) + shader.text;
      if (written.insert(wrapper).second) {
        const std::string code = BuildWrapper(function, shader.text, wrapper, through);
        if (code.empty()) {
          result.error = shader.text + " returns " + function.returns;
          return result;
        }
        wrappers += code;
        ++result.shaders;
      }

      const bool writesGlow = state.text.ends_with("_Write_RGBA");
      std::string glowPass;
      if (writesGlow && state.text.starts_with("AlphaBlend_One_One")) {
        // The beams add their glow amount as it is: a second pass with the first shader, alpha only, keeps that.
        const std::size_t open = body.find('{', 1U);
        const std::size_t close = open != std::string::npos ? MatchingBracket(body, open, '{', '}') : std::string::npos;
        if (close == std::string::npos || state.begin < open || shader.end > close) {
          result.error = technique.name + ": its pass not found";
          return result;
        }
        std::string pass = body;
        Replace(pass, state, " AlphaBlend_One_One_Write_A ");
        const std::size_t passEnd = pass.size() - (body.size() - close) + 1U; // past its closing brace
        glowPass = "\n\tpass PGlow\n\t" + pass.substr(open, passEnd - open) + "\n";
      }
      // From back to front, so the places found stay valid.
      Replace(body, shader, wrapper);
      const bool alphaToo = lowResolution || (writesGlow && glowPass.empty());
      Replace(
        body, state, alphaToo ? " AlphaBlend_One_InvSrcAlpha_Write_RGBA " : " AlphaBlend_One_InvSrcAlpha_Write_RGB "
      );
      if (!glowPass.empty()) {
        body.insert(body.rfind('}'), glowPass);
      }
      twins += "\ntechnique " + technique.name + kTwinSuffix + "\n" + body + "\n";
      ++result.techniques;
    }
    if (result.techniques == 0) {
      result.error = "no ADD or MODULATE2XINVERSE technique found";
      return result;
    }
    source += kParticleCode;
    source += wrappers;
    source += twins;
    result.patched = true;
    return result;
  }

  PatchResult PatchShieldCover(
    std::string& source
  )
  {
    PatchResult result;
    if (source.contains("HdrShield")) {
      result.error = "already patched";
      return result;
    }
    std::vector<Span> edits; // places in `source`, an insertion where begin == end
    std::set<std::string> written;
    std::size_t first = std::string::npos;
    for (const Technique& technique : FindTechniques(source)) {
      bool changed = false;
      std::size_t from = technique.open;
      while (true) {
        Span shader = NextPixelShader(source, from, technique.close);
        if (!shader.Found()) {
          break;
        }
        const std::size_t passFrom = from;
        from = shader.end;
        // The depth fill draws no colour, the map view's rings are drawn over the mapped picture.
        if (
          !shader.text.contains("Shield") || shader.text.contains("ShieldFill") ||
          shader.text.contains("CartographicShield")
        ) {
          continue;
        }
        Span state = LastAlphaState(source, passFrom, shader.begin);
        ShaderFunction function;
        if (!state.Found() || !FindFunction(source, shader.text, function)) {
          result.error = technique.name + ": its blend state or pixel shader not found";
          return result;
        }
        const bool added = state.text == "AlphaBlend_SrcAlpha_One_Write_RGB" || state.text == "AlphaBlend_SrcAlpha_One";
        const std::string wrapper = (added ? "ScfaShieldAdd_" : "ScfaShieldHold_") + shader.text;
        if (written.insert(wrapper).second) {
          const std::string code =
            BuildWrapper(function, shader.text, wrapper, added ? "ScfaShieldAdd" : "ScfaShieldHold");
          if (code.empty()) {
            result.error = shader.text + " returns " + function.returns;
            return result;
          }
          edits.push_back(Span{function.end, function.end, "\n" + code});
          first = std::min(first, function.begin);
          ++result.shaders;
        }
        shader.text = wrapper;
        edits.push_back(shader);
        if (added) {
          state.text = " AlphaBlend_One_InvSrcAlpha_Write_RGB ";
          edits.push_back(state);
        }
        changed = true;
      }
      result.techniques += changed ? 1 : 0;
    }
    if (result.techniques == 0) {
      result.error = "no shield technique found";
      return result;
    }
    edits.push_back(Span{first, first, std::string(kShieldCode)});
    // From back to front, so the places found stay valid.
    std::stable_sort(edits.begin(), edits.end(), [](const Span& a, const Span& b) {
      return a.begin > b.begin;
    });
    for (const Span& edit : edits) {
      Replace(source, edit, edit.text);
    }
    result.patched = true;
    return result;
  }

  PatchResult PatchBloomRoom(
    std::string& source
  )
  {
    PatchResult result;
    if (source.contains("GlowRoom")) {
      result.error = "already patched";
      return result;
    }
    if (!source.contains("sampler2D FrameSamplerLinear1") || !source.contains("technique TFrameAdd")) {
      result.error = "FrameSamplerLinear1 or TFrameAdd not found";
      return result;
    }
    source += kBloomRoomCode;
    result.shaders = 1;
    result.techniques = 1;
    result.patched = true;
    return result;
  }
} // namespace moho::effectcover
