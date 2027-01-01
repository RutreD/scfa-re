// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/particles/ParticleMerge.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

#include "scfa/gal/effects/EffectText.h"

/**
 * Added in our engine implementation (`ren_ParticleMerge`): the shaders and techniques of ParticleMerge.h, written from
 * the effect's own.
 */
namespace moho::particlemerge
{
  namespace
  {
    namespace text = scfa::gal::effects::text;

    constexpr std::string_view kVertexShaders[] = {"WorldVS", "WorldVSAlign"};
    constexpr std::string_view kColors[] = {"scfaMergeColor0", "scfaMergeColor1"};
    constexpr std::string_view kSamplers[] = {"ParticleSampler0", "ParticleSampler1"};
    constexpr std::string_view kCoordinates[] = {"inData.mTex0", "inData.mTex1"};
    constexpr std::string_view kDragVariable = "DragEnabled";
    constexpr std::string_view kCopy = "ScfaMerge_"; // before the name of a shader that was copied

    // Before the copies. A run is the instances of one bucket: ScfaMergeRuns holds two floats for each (Group::table),
    // in rising order of their first instance.
    constexpr std::string_view kDeclarations = R"HLSL(

// ---- FAF: buckets of particles in one draw (ParticleMerge.h) ----
texture ScfaTextureList[48];
float4 ScfaMergeRuns[32];

static uint scfaMergeRamp = 0;                          // the run's ramp in the list
static int scfaMergeDrag = 0;                           // DragEnabled, of the run
static float4 scfaMergeColor0 = float4(0, 0, 0, 0);     // what the run's two textures give at the pixel
static float4 scfaMergeColor1 = float4(0, 0, 0, 0);

float2 ScfaMergeRun(uint run)
{
	float4 two = ScfaMergeRuns[run >> 1];
	return (run & 1) != 0 ? two.zw : two.xy;
}

// The texture differs inside a draw, but not inside a triangle, so the samplers pick the mip level as they always do.
float4 ScfaMergeTexel0(uint index, float2 uv)
{
	return ScfaTextureList[NonUniformResourceIndex(index)].Sample(scfa_smp_ParticleSampler0, uv);
}

float4 ScfaMergeTexel1(uint index, float2 uv)
{
	return ScfaTextureList[NonUniformResourceIndex(index)].Sample(scfa_smp_ParticleSampler1, uv);
}

float4 ScfaMergeRampAt(float2 uv)
{
	return ScfaTextureList[NonUniformResourceIndex(scfaMergeRamp)].SampleLevel(scfa_smp_ParticleSampler1, uv, 0);
}
)HLSL";

    /**
     * Added in our engine implementation (`ren_ParticleCoarse`): the shading rate of a particle, by the sizes that
     * particletrim::WriteShape gives for its texture; 5 is one colour for 2x2 pixels, 0 one for each.
     */
    constexpr std::string_view kCoarse = R"HLSL(
uint ScfaMergeRate(float4 ramp)
{
	float2 sizes = ScfaTrimHulls[scfaTrimRun * 5 + 4].zw;
	float colour = max(ramp.r, max(ramp.g, ramp.b));
	float strength = sizes.x >= 0 ? max(ramp.a, colour) : (sizes.y >= 0 ? ramp.a : ramp.a * colour);
	uint two = (uint)(strength > 0.25 ? abs(sizes.x) : abs(sizes.y));
	uint least = strength > (strength > 0.25 ? 0.5 : 0.125) ? (two & 4095) : (two >> 12);
	return least > 0 && least < 4095 && scfaTrimSide >= (float)least ? 5 : 0;
}
)HLSL";

    constexpr std::string_view kVertexShader = R"HLSL(
SCFA_MERGED_OUTPUT ScfaMergedVS(
	float2 inCorner : POSITION0,
	float4 inPos : POSITION1,
	float2 inSize : TEXCOORD0,
	float4 inVelocity : TEXCOORD1,
	float3 inAcceleration : TEXCOORD2,
	float4 inTime : TEXCOORD3,
	float3 inTexOffset : TEXCOORD4,
	float3 inDrag : TEXCOORD5,
	uint inInstance : SV_InstanceID@RATE_OUT@
)
{
	// The last run that begins at or before the instance.
	uint run = 0;
	[unroll] for (uint jump = 32; jump > 0; jump >>= 1)
	{
		if (ScfaMergeRun(run + jump).x <= (float)inInstance)
			run += jump;
	}
	float packed = ScfaMergeRun(run).y;
	uint flags = (uint)packed >> 12;
	scfaMergeDrag = (int)(flags & 1);
	scfaMergeRamp = ((uint)packed >> 6) & 63;
@TRIM@	bool animated = (flags & 2) != 0;
	bool second = (flags & 4) != 0;
	bool fades = (flags & 16) != 0;

	WORLD_OUTPUT particle;
	if ((flags & 8) != 0)
		particle = ScfaMerge_WorldVSAlign(inCorner, inPos, inSize, inVelocity, inAcceleration,
			inTime, inTexOffset, inDrag, animated, second@FADES@);
	else
		particle = ScfaMerge_WorldVS(inCorner, inPos, inSize, inVelocity, inAcceleration,
			inTime, inTexOffset, inDrag, animated, second@FADES@);

	SCFA_MERGED_OUTPUT Out;
@TO_MERGED@	Out.mScfaMerge = packed;
@RATE@	return Out;
}
)HLSL";

    /**
     * A function definition of the effect.
     */
    struct Function
    {
      std::string returns;
      std::string name;
      std::vector<std::string> parameters;
      std::string body;
    };

    struct ShaderCall
    {
      std::size_t begin = 0U; // `Name(arguments)` in the pass's text; begin == end when there is none
      std::size_t end = 0U;
      std::string name;
      std::vector<std::string> arguments;
    };

    struct Family
    {
      std::string pass; // the pass's text without its two shaders
      std::vector<std::string> pixelShaders;
      std::size_t pixelCall = 0U; // where the pixel shader goes
    };

    /**
     * The identifier that ends at `end` in `from`.
     */
    [[nodiscard]] std::string_view WordBefore(
      const std::string_view from,
      std::size_t end
    )
    {
      while (end > 0U && from[end - 1U] == ' ') {
        --end;
      }
      std::size_t begin = end;
      while (begin > 0U && text::IsIdentifierChar(from[begin - 1U])) {
        --begin;
      }
      return from.substr(begin, end - begin);
    }

    /**
     * `WorldVS( false , true )` in the squeezed text behind `<stage> = compile <profile>`.
     */
    [[nodiscard]] ShaderCall FindShaderCall(
      const std::string_view pass,
      const std::string_view stage
    )
    {
      ShaderCall call;
      const std::size_t at = pass.find(stage);
      if (at == std::string_view::npos || pass.find(stage, at + 1U) != std::string_view::npos) {
        return call;
      }
      const std::size_t compile = pass.find("compile ", at);
      const std::size_t open = compile != std::string_view::npos ? pass.find('(', compile) : compile;
      const std::size_t close = open != std::string_view::npos ? text::Matching(pass, open) : open;
      if (close == std::string_view::npos || pass.substr(at, open - at).find(';') != std::string_view::npos) {
        return call;
      }
      const std::string_view name = WordBefore(pass, open);
      call.begin = static_cast<std::size_t>(name.data() - pass.data());
      call.end = close + 1U;
      call.name = name;
      if (!text::Trim(pass.substr(open + 1U, close - open - 1U)).empty()) {
        for (const std::string& argument : text::SplitTopLevel(pass.substr(open + 1U, close - open - 1U), ',')) {
          call.arguments.push_back(text::Trim(argument));
        }
      }
      return call;
    }

    /**
     * `body` with `tex2D( <sampler> , <coordinates> )` replaced by `with`, whatever its spacing.
     */
    [[nodiscard]] std::string ReplaceLookup(
      std::string body,
      const std::string_view sampler,
      const std::string_view coordinates,
      const std::string_view with
    )
    {
      constexpr std::string_view kLookup = "tex2D";
      for (std::size_t at = 0U; (at = body.find(kLookup, at)) != std::string::npos; ++at) {
        const std::size_t open = body.find_first_not_of(" \t\r\n", at + kLookup.size());
        const std::size_t close =
          open != std::string::npos && body[open] == '(' ? text::Matching(body, open) : std::string::npos;
        if (close == std::string::npos || (at != 0U && text::IsIdentifierChar(body[at - 1U]))) {
          continue;
        }
        const std::vector<std::string> arguments =
          text::SplitTopLevel(std::string_view(body).substr(open + 1U, close - open - 1U), ',');
        if (arguments.size() == 2U && text::Trim(arguments[0]) == sampler && text::Trim(arguments[1]) == coordinates) {
          body.replace(at, close + 1U - at, with);
        }
      }
      return body;
    }

    class Writer
    {
    public:
      Writer(
        std::string& source,
        Techniques& techniques,
        const bool coarse
      )
        : mSource(source)
        , mTechniques(techniques)
        , mCoarse(coarse)
        , mPlain(text::WithoutComments(source))
      {}

      bool Run();

    private:
      void ReadItems();
      [[nodiscard]] const Function* Find(std::string_view name) const;
      /**
       * Whether the vertex shaders read the ramps and take a third argument for it (ParticleRamp.h).
       */
      [[nodiscard]] bool Fades() const
      {
        return text::ContainsIdentifier(mPlain, "ScfaRampAt");
      }
      [[nodiscard]] bool VertexShadersKnown() const;
      [[nodiscard]] bool ReadsOnlyByLevel(const Function& function, int depth) const;
      bool CopyPixelShader(const std::string& name);
      void AddTechnique(const text::Item& technique);
      [[nodiscard]] std::string VertexCode() const;
      [[nodiscard]] std::string PixelCode(std::size_t family) const;

      std::string& mSource;
      Techniques& mTechniques;
      bool mCoarse; // the vertex shader gives the rates
      std::string mPlain;
      std::vector<text::Item> mItems;
      std::vector<Function> mFunctions;
      std::vector<std::string> mMembers; // of WORLD_OUTPUT, by name
      std::string mStruct;               // its body
      std::map<std::string, bool, std::less<>> mCopied;
      std::string mCopies; // the pixel shaders copied so far
      std::vector<Family> mFamilies;
    };

    void Writer::ReadItems()
    {
      mItems = text::SplitItems(mPlain);
      for (const text::Item& item : mItems) {
        if (!item.braced) {
          continue;
        }
        const std::string head = text::Squeeze(item.head);
        if (head == "struct WORLD_OUTPUT") {
          mStruct = item.body;
          for (const std::string& member : text::SplitTopLevel(item.body, ';')) {
            const std::string declared = text::Squeeze(member);
            if (!declared.empty()) {
              mMembers.emplace_back(WordBefore(declared, std::min(declared.find(':'), declared.size())));
            }
          }
          continue;
        }
        const std::size_t open = head.find('(');
        const std::size_t close = open != std::string::npos ? text::Matching(head, open) : std::string::npos;
        const std::string_view name = close != std::string::npos ? WordBefore(head, open) : std::string_view{};
        if (name.empty() || text::StartsWithWord(head, "technique") || text::HasTopLevelAssignment(head)) {
          continue;
        }
        Function function;
        function.returns = text::Trim(head.substr(0U, static_cast<std::size_t>(name.data() - head.data())));
        function.name = name;
        for (const std::string& parameter :
             text::SplitTopLevel(std::string_view(head).substr(open + 1U, close - open - 1U), ',')) {
          function.parameters.push_back(text::Squeeze(parameter));
        }
        function.body = item.body;
        mFunctions.push_back(std::move(function));
      }
    }

    const Function* Writer::Find(
      const std::string_view name
    ) const
    {
      const auto found = std::find_if(mFunctions.begin(), mFunctions.end(), [name](const Function& function) {
        return function.name == name;
      });
      return found != mFunctions.end() ? &*found : nullptr;
    }

    /**
     * Whether both vertex shaders take what ScfaMergedVS hands them, and nothing else reads the drag flag.
     */
    bool Writer::VertexShadersKnown() const
    {
      constexpr std::string_view kKinds[] = {
        "float2 POSITION0",
        "float4 POSITION1",
        "float2 TEXCOORD0",
        "float4 TEXCOORD1",
        "float3 TEXCOORD2",
        "float4 TEXCOORD3",
        "float3 TEXCOORD4",
        "float3 TEXCOORD5",
        "uniform bool ",
        "uniform bool ",
        "uniform bool ", // only with ParticleRamp.h
      };
      for (const Function& function : mFunctions) {
        const bool vertexShader =
          std::find(std::begin(kVertexShaders), std::end(kVertexShaders), function.name) != std::end(kVertexShaders);
        if (!vertexShader && text::ContainsIdentifier(function.body, kDragVariable)) {
          return false;
        }
      }
      return std::all_of(std::begin(kVertexShaders), std::end(kVertexShaders), [&](const std::string_view name) {
        const Function* const function = Find(name);
        if (
          function == nullptr || function->returns != "WORLD_OUTPUT" ||
          function->parameters.size() != std::size(kKinds) - (Fades() ? 0U : 1U)
        ) {
          return false;
        }
        for (std::size_t index = 0U; index < function->parameters.size(); ++index) {
          const std::string& parameter = function->parameters[index];
          const std::size_t colon = std::min(parameter.find(':'), parameter.size());
          const std::string_view word = WordBefore(parameter, colon);
          const std::string kind = parameter.substr(0U, static_cast<std::size_t>(word.data() - parameter.data())) +
            (colon < parameter.size() ? text::Trim(parameter.substr(colon + 1U)) : std::string());
          if (kind != kKinds[index]) {
            return false;
          }
        }
        return true;
      });
    }

    /**
     * Whether `function` and what it calls keep off the two particle textures and off lookups whose mip level hangs on
     * the neighbouring pixels: the copies call it with neither at hand.
     */
    bool Writer::ReadsOnlyByLevel(
      const Function& function,
      const int depth
    ) const
    {
      constexpr std::string_view kNeither[] = {
        "ParticleSampler0",
        "ParticleSampler1",
        "tex2D",
        "tex2Dbias",
        "tex2Dproj",
        "ddx",
        "ddy",
        "fwidth",
      };
      for (const std::string_view word : kNeither) {
        if (text::ContainsIdentifier(function.body, word)) {
          return false;
        }
      }
      return depth < 8 && std::all_of(mFunctions.begin(), mFunctions.end(), [&](const Function& called) {
        return called.name == function.name || !text::ContainsIdentifier(function.body, called.name) ||
          ReadsOnlyByLevel(called, depth + 1);
      });
    }

    /**
     * Copies pixel shader `name` and those it calls with the particle, on the texels ScfaMergedPS read for it.
     */
    bool Writer::CopyPixelShader(
      const std::string& name
    )
    {
      const auto known = mCopied.find(name);
      if (known != mCopied.end()) {
        return known->second;
      }
      mCopied[name] = false;
      const Function* const found = Find(name);
      if (
        found == nullptr || found->returns != "PS_OUTPUT" || found->parameters.size() != 1U ||
        found->parameters.front() != "WORLD_OUTPUT inData"
      ) {
        return false;
      }
      Function copy = *found;
      for (std::size_t index = 0U; index < std::size(kSamplers); ++index) {
        copy.body = ReplaceLookup(std::move(copy.body), kSamplers[index], kCoordinates[index], kColors[index]);
      }
      for (const Function& called : mFunctions) {
        if (called.name == name || !text::ContainsIdentifier(copy.body, called.name)) {
          continue;
        }
        if (called.returns == "PS_OUTPUT") {
          if (!CopyPixelShader(called.name)) {
            return false;
          }
          copy.body = text::ReplaceIdentifier(copy.body, called.name, std::string(kCopy) + called.name);
        } else if (!ReadsOnlyByLevel(called, 0)) {
          return false;
        }
      }
      if (!ReadsOnlyByLevel(Function{{}, name, {}, copy.body}, 0)) {
        return false;
      }
      mCopies += "\nPS_OUTPUT " + std::string(kCopy) + name + "(WORLD_OUTPUT inData)\n{" + copy.body + "}\n";
      mCopied[name] = true;
      return true;
    }

    /**
     * Finds the technique's family, by its pass without the shaders, and makes one if it is the first of its kind.
     */
    void Writer::AddTechnique(
      const text::Item& technique
    )
    {
      const std::string head = text::Squeeze(technique.head);
      const std::string name = head.substr(head.find(' ') + 1U);
      std::string_view plain = name;
      plain.remove_suffix(plain.ends_with("_HDR") ? 4U : 0U);
      if (plain.ends_with("_LR") || plain.ends_with("_XV")) {
        return; // of the two-resolution path and of plain vertices, which draw bucket by bucket
      }
      const std::vector<text::Item> passes = text::SplitItems(technique.body);
      if (passes.size() != 1U || !passes.front().braced || !std::all_of(name.begin(), name.end(), [](const char c) {
        return text::IsIdentifierChar(c);
      })) {
        return; // several passes, or annotations
      }
      std::string pass = text::Squeeze(passes.front().body);
      const ShaderCall vertex = FindShaderCall(pass, "VertexShader");
      const ShaderCall pixel = FindShaderCall(pass, "PixelShader");
      const bool align = vertex.name == kVertexShaders[1];
      if (
        (!align && vertex.name != kVertexShaders[0]) || vertex.arguments.size() != (Fades() ? 3U : 2U) ||
        !pixel.arguments.empty() || pixel.begin < vertex.end || !CopyPixelShader(pixel.name)
      ) {
        return;
      }
      Variant variant{name, -1, align ? kAlign : 0U};
      constexpr std::uint32_t kArguments[] = {kAnimated, kSecond, kFades};
      for (std::size_t index = 0U; index < vertex.arguments.size(); ++index) {
        const std::string& argument = vertex.arguments[index];
        if (argument != "true" && argument != "false") {
          return;
        }
        variant.flags |= argument == "true" ? kArguments[index] : 0U;
      }
      constexpr std::string_view kVertexCall = "ScfaMergedVS()";
      pass.erase(pixel.begin, pixel.end - pixel.begin);
      pass.replace(vertex.begin, vertex.end - vertex.begin, kVertexCall);

      auto family = std::find_if(mFamilies.begin(), mFamilies.end(), [&](const Family& known) {
        return known.pass == pass;
      });
      if (family == mFamilies.end()) {
        family =
          mFamilies.insert(family, Family{pass, {}, pixel.begin + kVertexCall.size() - (vertex.end - vertex.begin)});
      }
      std::vector<std::string>& shaders = family->pixelShaders;
      const auto shader = std::find(shaders.begin(), shaders.end(), pixel.name);
      const auto place = static_cast<std::uint32_t>(shader - shaders.begin());
      if (place >= kMaxPixelShaders) {
        return;
      }
      if (shader == shaders.end()) {
        shaders.push_back(pixel.name);
      }
      variant.family = static_cast<std::int32_t>(family - mFamilies.begin());
      variant.flags |= place << kPixelShaderShift;
      mTechniques.variants.push_back(std::move(variant));
    }

    std::string Writer::VertexCode() const
    {
      std::string code;
      for (const std::string_view name : kVertexShaders) {
        const Function& function = *Find(name);
        code += "\nWORLD_OUTPUT " + std::string(kCopy) + std::string(name) + "(";
        for (std::size_t index = 0U; index < function.parameters.size(); ++index) {
          const std::string& parameter = function.parameters[index];
          const std::string plain = parameter.substr(0U, parameter.find(':'));
          code += (index != 0U ? ", " : "") + text::Trim(text::ReplaceIdentifier(plain, "uniform", ""));
        }
        code +=
          ")\n{" +
          text::ReplaceIdentifier(
            text::ReplaceIdentifier(function.body, kDragVariable, "scfaMergeDrag"), "ScfaRampAt", "ScfaMergeRampAt"
          ) +
          "}\n";
      }
      std::string shader(kVertexShader);
      std::string members;
      for (const std::string& member : mMembers) {
        members += "\tOut." + member + " = particle." + member + ";\n";
      }
      constexpr std::string_view kMark = "@TO_MERGED@";
      shader.replace(shader.find(kMark), kMark.size(), members);
      constexpr std::string_view kTrim = "@TRIM@"; // ParticleTrim.h: the shapes lie in the order of the runs
      const bool trims = text::ContainsIdentifier(mPlain, "scfaTrimRun");
      shader.replace(shader.find(kTrim), kTrim.size(), trims ? "\tscfaTrimRun = run;\n" : "");
      const auto replace = [&shader](const std::string_view mark, const std::string_view with) {
        shader.replace(shader.find(mark), mark.size(), with);
      };
      const bool hasRamp = std::find(mMembers.begin(), mMembers.end(), "mScfaRamp") != mMembers.end();
      replace("@RATE_OUT@", mCoarse ? ",\n\tout uint outRate : SV_ShadingRate" : "");
      replace(
        "@RATE@",
        !mCoarse    ? ""
          : hasRamp ? "\toutRate = ScfaMergeRate(particle.mScfaRamp);\n"
                    : "\toutRate = ScfaMergeRate(float4(1, 1, 1, 1));\n"
      );
      if (mCoarse) {
        code += kCoarse;
      }
      constexpr std::string_view kThird = "@FADES@";
      for (std::size_t at = 0U; (at = shader.find(kThird, at)) != std::string::npos;) {
        shader.replace(at, kThird.size(), Fades() ? ", fades" : "");
      }
      return code + shader;
    }

    std::string Writer::PixelCode(
      const std::size_t family
    ) const
    {
      std::string code = "\nPS_OUTPUT ScfaMergedPS" + std::to_string(family) +
        "(SCFA_MERGED_OUTPUT inMerged)\n{\n\tWORLD_OUTPUT inData;\n";
      for (const std::string& member : mMembers) {
        code += "\tinData." + member + " = inMerged." + member + ";\n";
      }
      code += "\tuint packed = (uint)(inMerged.mScfaMerge + 0.5);\n"
              "\tscfaMergeColor0 = ScfaMergeTexel0(packed & 63, inData.mTex0);\n"
              "\tscfaMergeColor1 = ScfaMergeTexel1((packed >> 6) & 63, inData.mTex1);\n";
      const std::vector<std::string>& shaders = mFamilies[family].pixelShaders;
      if (shaders.size() > 1U) {
        code += "\tuint chosen = (packed >> " + std::to_string(12U + kPixelShaderShift) + ") & 7;\n";
      }
      for (std::size_t shader = 1U; shader < shaders.size(); ++shader) {
        code += "\tif (chosen == " + std::to_string(shader) + ")\n\t\treturn " + std::string(kCopy) + shaders[shader] +
          "(inData);\n";
      }
      return code + "\treturn " + std::string(kCopy) + shaders.front() + "(inData);\n}\n";
    }

    bool Writer::Run()
    {
      mTechniques = Techniques{};
      if (text::ContainsIdentifier(mPlain, "ScfaMergeRuns")) {
        return false; // there already
      }
      ReadItems();
      if (text::ContainsIdentifier(mStruct, "TEXCOORD6")) {
        return false; // the interpolator it needs is taken
      }
      const auto has = [this](const std::string_view member) {
        return std::find(mMembers.begin(), mMembers.end(), member) != mMembers.end();
      };
      if (!has("mTex0") || !has("mTex1") || !VertexShadersKnown()) {
        return false;
      }
      for (const text::Item& item : mItems) {
        if (item.braced && text::StartsWithWord(item.head, "technique")) {
          AddTechnique(item);
        }
      }
      if (mFamilies.empty()) {
        return false;
      }
      mCoarse = mCoarse && text::ContainsIdentifier(mPlain, "scfaTrimSide");
      mTechniques.coarse = mCoarse;
      std::string added(kDeclarations);
      added += "\nstruct SCFA_MERGED_OUTPUT\n{" + mStruct + "\n\tnointerpolation float mScfaMerge : TEXCOORD6;\n};\n";
      added += VertexCode();
      added += mCopies;
      for (std::size_t index = 0U; index < mFamilies.size(); ++index) {
        const Family& family = mFamilies[index];
        const std::string number = std::to_string(index);
        std::string pass = family.pass;
        pass.insert(family.pixelCall, "ScfaMergedPS" + number + "()");
        added +=
          PixelCode(index) + "\ntechnique TScfaMerged" + number + "\n{\n\tpass P0\n\t{\n\t\t" + pass + "\n\t}\n}\n";
        mTechniques.families.push_back("TScfaMerged" + number);
      }
      mSource += added;
      return true;
    }
  } // namespace

  bool AddMergedParticleTechniques(
    std::string& source,
    Techniques& techniques,
    const bool coarse
  )
  {
    return Writer(source, techniques, coarse).Run();
  }
} // namespace moho::particlemerge
