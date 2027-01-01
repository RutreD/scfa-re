// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/terrain/TerrainStrataPatch.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <iterator>
#include <regex>
#include <string_view>
#include <utility>
#include <vector>

namespace moho::terrain
{
  namespace
  {
    constexpr const char* kHelper =
      R"HLSL(// ---- layers behind their masks (TerrainStrataPatch.cpp, ren_TerrainStrataSkip) ----
// True when a layer's weight is not 0 in this pixel or in one of the three others of its 2 x 2 block: `row` is 0 only
// when both pixels of a row are, and the sum only when both rows are. The same answer in all four, so the texture reads
// it guards keep their derivatives.
bool ScfaStratumShown(float weight)
{
    float row = abs(weight) + abs(ddx_fine(weight));
    return row + abs(ddy_fine(row)) != 0.0;
}

)HLSL";

    /**
     * The blend functions of terrain.fx whose result at weight 0 doesn't depend on the layer or its height, as their
     * text without spaces. In a file that has another text under one of these names, the layers blended with it are
     * left as they are.
     */
    struct Blend
    {
      const char* name;
      const char* definition;
    };
    constexpr Blend kBlends[] = {
      {"UDNBlending",
       "float3UDNBlending(float3n1,float3n2,floatfactor){n2.xy*=factor;returnnormalize(float3(n1.xy+n2.xy,n1.z));}"},
      {"splatLerp",
       "float4splatLerp(float4t1,float4t2,floatt2height,floatopacity,uniformfloatblurriness=0.06){"
       "t2height=lerp(t2height,0.5,blurriness);t2height=(1+SpecularColor.g)*t2height-0.5*SpecularColor.g;"
       "floatfactor=0;if(opacity>0){"
       "factor=(opacity>=1)?1:saturate((t2height+opacity-1+0.5*blurriness)/blurriness);}returnlerp(t1,t2,factor);}"},
      {"splatBlendNormal",
       "float3splatBlendNormal(float3n1,float3n2,floatt2height,floatopacity,uniformfloatblurriness=0.06){"
       "t2height=lerp(t2height,0.5,blurriness);t2height=(1+SpecularColor.g)*t2height-0.5*SpecularColor.g;"
       "floatfactor=0;if(opacity>0){"
       "factor=(opacity>=1)?1:saturate((t2height+opacity-1+0.5*blurriness)/blurriness);}"
       "floatfactormodified=pow(factor,0.6);"
       "returnnormalize(float3((n1.xy*(1-factormodified)+n2.xy*factormodified),n1.z));}"},
    };

    [[nodiscard]] bool IsSpace(
      const char c
    )
    {
      return std::isspace(static_cast<unsigned char>(c)) != 0;
    }

    [[nodiscard]] bool IsWord(
      const char c
    )
    {
      return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
    }

    /**
     * The text with its comments as spaces, so that every other character keeps its place.
     */
    [[nodiscard]] std::string WithoutComments(
      const std::string& source
    )
    {
      std::string text = source;
      for (std::size_t i = 0U; i + 1U < text.size(); ++i) {
        if (text[i] != '/' || (text[i + 1U] != '/' && text[i + 1U] != '*')) {
          continue;
        }
        const bool line = text[i + 1U] == '/';
        const std::size_t close = line ? text.find('\n', i) : text.find("*/", i + 2U);
        const std::size_t end = close == std::string::npos ? text.size() : close + (line ? 0U : 2U);
        for (; i < end; ++i) {
          text[i] = text[i] == '\n' ? '\n' : ' ';
        }
        --i;
      }
      return text;
    }

    [[nodiscard]] std::string WithoutSpaces(
      const std::string_view text
    )
    {
      std::string out;
      out.reserve(text.size());
      std::copy_if(text.begin(), text.end(), std::back_inserter(out), [](const char c) {
        return !IsSpace(c);
      });
      return out;
    }

    /**
     * Whether `text` holds `name` as a whole word.
     */
    [[nodiscard]] bool Mentions(
      const std::string_view text,
      const std::string_view name
    )
    {
      for (std::size_t at = text.find(name); at != std::string_view::npos; at = text.find(name, at + 1U)) {
        const std::size_t end = at + name.size();
        if ((at == 0U || !IsWord(text[at - 1U])) && (end == text.size() || !IsWord(text[end]))) {
          return true;
        }
      }
      return false;
    }

    /**
     * A piece of a function up to its `;`, `{` or `}`, which `text` leaves out; `depth` 0 is the function's own level.
     */
    struct Statement
    {
      std::size_t begin = 0U;
      std::size_t end = 0U; // the `;` or brace
      int depth = 0;
      std::string text;
    };

    struct Body
    {
      std::size_t headerAt = 0U;
      std::vector<Statement> statements;
    };

    /**
     * Every function of the file whose text names a layer, cut into statements.
     */
    [[nodiscard]] std::vector<Body> LayerFunctions(
      const std::string& text
    )
    {
      std::vector<Body> bodies;
      std::size_t headAt = 0U; // after the last top-level `;` or `}`
      for (std::size_t i = 0U; i < text.size(); ++i) {
        if (text[i] == ';' || text[i] == '}') {
          headAt = i + 1U;
          continue;
        }
        if (text[i] != '{') {
          continue;
        }
        const std::string_view head = std::string_view(text).substr(headAt, i - headAt);
        const bool function = head.contains('(') && !head.contains('=');
        Body body;
        body.headerAt = headAt;
        while (body.headerAt < i && IsSpace(text[body.headerAt])) {
          ++body.headerAt;
        }
        int depth = 0;
        int parentheses = 0;
        std::size_t begin = i + 1U;
        std::size_t at = i + 1U;
        for (; at < text.size() && depth >= 0; ++at) {
          const char c = text[at];
          parentheses += c == '(' ? 1 : (c == ')' ? -1 : 0);
          if (c != '{' && c != '}' && (c != ';' || parentheses != 0)) {
            continue;
          }
          while (begin < at && IsSpace(text[begin])) {
            ++begin;
          }
          body.statements.push_back({begin, at, depth, text.substr(begin, at - begin)});
          begin = at + 1U;
          depth += c == '{' ? 1 : (c == '}' ? -1 : 0);
        }
        if (depth >= 0) {
          break; // a brace never closed
        }
        if (function && std::string_view(text).substr(i, at - i).contains("stratum")) {
          bodies.push_back(std::move(body));
        }
        i = at - 1U;
        headAt = at;
      }
      return bodies;
    }

    /**
     * Whether a statement writes `name` or components of it.
     */
    [[nodiscard]] bool Writes(
      const std::string& statement,
      const std::string& name
    )
    {
      const std::regex write("^(?:(?:float|half)[1-4]?\\s+)?" + name + "(?:\\.[xyzwrgba]{1,4})?\\s*[-+*/]?=(?!=)");
      return std::regex_search(statement, write);
    }

    /**
     * Whether a statement writes `name` anywhere in it, also after an `if (...)` without braces.
     */
    [[nodiscard]] bool WritesAnywhere(
      const std::string& statement,
      const std::string& name
    )
    {
      const std::regex write(
        "(?:\\+\\+|--)\\s*" + name + "\\b|\\b" + name +
        "(?:\\.[xyzwrgba]{1,4}|\\[[^\\]]*\\])?\\s*(?:(?:[-+*/%&|^]|<<|>>)?=(?!=)|\\+\\+|--)"
      );
      return std::regex_search(statement, write);
    }

    /**
     * Whether an expression has a comma outside its parentheses: a second value declared in the same statement.
     */
    [[nodiscard]] bool HasOuterComma(
      const std::string_view expression
    )
    {
      int depth = 0;
      return std::any_of(expression.begin(), expression.end(), [&](const char c) {
        depth += c == '(' || c == '[' ? 1 : (c == ')' || c == ']' ? -1 : 0);
        return c == ',' && depth == 0;
      });
    }

    struct Edit
    {
      std::size_t begin = 0U;
      std::size_t end = 0U;
      std::string text;
    };

    /**
     * The read of layer value `name`, blended by `mask`'s `component` in statement `blendAt` and nowhere else used, put
     * behind that mask. False when the text doesn't prove that it may be.
     */
    bool GuardRead(
      const Body& body,
      const std::string& name,
      const std::string& mask,
      const std::string& component,
      const std::size_t blendAt,
      const bool check,
      std::vector<Edit>& edits
    )
    {
      const std::regex declaration("^((?:float|half)[1-4]?)\\s+" + name + "\\s*=\\s*");
      std::size_t declaredAt = body.statements.size();
      std::smatch declared;
      for (std::size_t i = 0U; i < body.statements.size(); ++i) {
        const Statement& statement = body.statements[i];
        if (i == blendAt || !Mentions(statement.text, name)) {
          continue;
        }
        if (declaredAt == body.statements.size()) {
          // the first mention is the declaration, on the function's own level and before the blend
          if (i > blendAt || statement.depth != 0 || !std::regex_search(statement.text, declared, declaration)) {
            return false;
          }
          declaredAt = i;
          continue;
        }
        // later ones only change the value itself, in the two ways that keep a skipped layer's 0 a number (a normal
        // turned back, a glow layer's alpha taken out): normalize(0) would not be one, and shows through a weight of 0
        const std::string part = name + "(?:\\.[xyzwrgba]{1,4})?\\s*";
        const std::regex own("^" + part + "=\\s*(?:[0-9.]+f?|mul\\s*\\(\\s*\\w+\\s*,\\s*" + part + "\\))\\s*$");
        if (!std::regex_search(statement.text, own)) {
          return false;
        }
      }
      if (declaredAt == body.statements.size()) {
        return false;
      }
      const Statement& read = body.statements[declaredAt];
      const std::string expression = read.text.substr(static_cast<std::size_t>(declared.length(0)));
      if (!expression.contains('(') || HasOuterComma(expression)) {
        return false; // made of values already read: nothing to save; or another value is declared with it
      }

      // the mask: a local of the function, finished before the layer is read
      bool maskDeclared = false;
      const std::regex passed("[(,]\\s*" + mask + "\\s*[,)]");
      for (std::size_t i = 0U; i < blendAt; ++i) {
        const std::string& statement = body.statements[i].text;
        if (!Mentions(statement, mask)) {
          continue;
        }
        if (i < declaredAt) {
          maskDeclared = maskDeclared || (body.statements[i].depth == 0 && Writes(statement, mask));
        } else if (WritesAnywhere(statement, mask) || std::regex_search(statement, passed)) {
          return false;
        }
      }
      if (!maskDeclared) {
        return false;
      }

      edits.push_back(
        {read.begin,
         read.end,
         declared.str(1) + " " + name + (check ? " = 1000.0" : " = 0") + "; [branch] if (ScfaStratumShown(" + mask +
           "." + component + ")) " + name + " = " + expression}
      );
      return true;
    }
  } // namespace

  TerrainStrataPatchResult PatchTerrainStrataSkip(
    std::string& source,
    const bool check
  )
  {
    TerrainStrataPatchResult result;
    if (source.contains("ScfaStratumShown")) {
      result.error = "terrain.fx: already patched";
      return result;
    }
    const std::string text = WithoutComments(source);
    const std::string squeezed = WithoutSpaces(text);
    const auto ignoresAtZero = [&](const std::string& function) {
      return function == "lerp" || std::any_of(std::begin(kBlends), std::end(kBlends), [&](const Blend& blend) {
        return function == blend.name && squeezed.contains(blend.definition);
      });
    };

    // `albedo = lerp(albedo, stratum0Albedo, mask0.x)`, with a height before the mask and a softness after it for the
    // functions that take them, and normalize() around the whole on some
    static const std::regex kBlend(
      R"(^(\w+)\s*=\s*(?:normalize\s*\(\s*)?(\w+)\s*\(\s*(\w+)\s*,\s*(stratum\w+)\s*,\s*(?:(stratum\w+)\s*,\s*)?(\w+)\.([xyzwrgba])\s*(?:,\s*[\w.]+\s*)?\)\s*\)?\s*$)"
    );
    std::vector<Edit> edits;
    std::size_t helperAt = std::string::npos;
    for (const Body& body : LayerFunctions(text)) {
      const std::size_t before = edits.size();
      for (std::size_t i = 0U; i < body.statements.size(); ++i) {
        std::smatch blend;
        if (
          body.statements[i].depth != 0 || !std::regex_match(body.statements[i].text, blend, kBlend) ||
          blend.str(1) != blend.str(3) || !ignoresAtZero(blend.str(2))
        ) {
          continue;
        }
        GuardRead(body, blend.str(4), blend.str(6), blend.str(7), i, check, edits);
        if (blend[5].matched) {
          GuardRead(body, blend.str(5), blend.str(6), blend.str(7), i, check, edits);
        }
      }
      if (edits.size() != before) {
        ++result.shaders;
        helperAt = std::min(helperAt, body.headerAt);
      }
    }
    if (edits.empty()) {
      result.error = "terrain.fx: no layer that only its mask's blend reads";
      return result;
    }
    result.reads = static_cast<int>(edits.size());
    std::sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) {
      return a.begin > b.begin;
    });
    for (const Edit& edit : edits) {
      source.replace(edit.begin, edit.end - edit.begin, edit.text);
    }
    source.insert(helperAt, kHelper); // before the first shader that calls it
    result.patched = true;
    return result;
  }
} // namespace moho::terrain
