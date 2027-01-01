// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/terrain/TerrainDecalPatch.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <regex>
#include <string_view>
#include <vector>

namespace moho::terrain
{
  namespace
  {
    constexpr const char* kHelper =
      R"HLSL(// ---- decal early-out (TerrainDecalPatch.cpp, ren_DecalEarlyOut) ----
// True when this pixel and the three others of its 2 x 2 block all blend with weight 0: the first sum is 0 when the
// pixel and its row and column neighbours are, the second adds the diagonal one through theirs. The same answer in all
// four, so a discard leaves no block half run and the derivatives of the pixels that stay are the shipped ones.
bool ScfaDecalQuadClear(float weight)
{
    float pair = abs(weight) + abs(ddx_fine(weight)) + abs(ddy_fine(weight));
    return pair + abs(ddx_fine(pair)) + abs(ddy_fine(pair)) == 0.0;
}

)HLSL";

    constexpr const char* kTargets[] = {"DecalsPS", "DecalAlbedoXP"};

    std::string Trim(
      std::string_view text
    )
    {
      while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
        text.remove_prefix(1U);
      }
      while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
        text.remove_suffix(1U);
      }
      return std::string(text);
    }

    /**
     * The components a swizzle names, as a mask over x y z w (r g b a are the same four); 0 when it isn't one.
     */
    unsigned SwizzleMask(
      const std::string_view swizzle
    )
    {
      if (swizzle.empty() || swizzle.size() > 4U) {
        return 0U;
      }
      unsigned mask = 0U;
      for (const char c : swizzle) {
        switch (c) {
        case 'x':
        case 'r':
          mask |= 1U;
          break;
        case 'y':
        case 'g':
          mask |= 2U;
          break;
        case 'z':
        case 'b':
          mask |= 4U;
          break;
        case 'w':
        case 'a':
          mask |= 8U;
          break;
        default:
          return 0U;
        }
      }
      return mask;
    }

    /**
     * Index of the bracket closing the one at `open`, or npos.
     */
    std::size_t MatchClose(
      const std::string& text,
      const std::size_t open,
      const char openChar,
      const char closeChar
    )
    {
      int depth = 0;
      for (std::size_t i = open; i < text.size(); ++i) {
        if (text[i] == openChar) {
          ++depth;
        } else if (text[i] == closeChar && --depth == 0) {
          return i;
        }
      }
      return std::string::npos;
    }

    struct Read
    {
      std::string name;
      unsigned components = 0U;
    };

    /**
     * The alpha of `return float4(..., alpha);`, when it is a product of names (a local's components or a global); the
     * names it reads, with their components. False for anything else.
     */
    bool ParseWeight(
      const std::string& expression,
      std::vector<Read>& reads
    )
    {
      static const std::regex kFactor(R"(^\s*([A-Za-z_][A-Za-z0-9_]*)(?:\.([xyzwrgba]{1,4}))?\s*$)");
      std::size_t start = 0U;
      while (start <= expression.size()) {
        const std::size_t star = expression.find('*', start);
        const std::string factor =
          expression.substr(start, star == std::string::npos ? std::string::npos : star - start);
        std::smatch match;
        if (!std::regex_match(factor, match, kFactor)) {
          return false;
        }
        const unsigned components = match[2].matched ? SwizzleMask(match.str(2)) : 0xFU;
        reads.push_back({match.str(1), components});
        if (star == std::string::npos) {
          break;
        }
        start = star + 1U;
      }
      return !reads.empty();
    }

    enum class Outcome
    {
      Patched,
      Absent,
      Unrecognised,
    };

    /**
     * Puts the early-out into one function; `why` says what didn't match.
     */
    Outcome PatchFunction(
      std::string& source,
      const std::string& name,
      std::size_t& headerAt,
      std::string& why
    )
    {
      const std::regex header("float4\\s+" + name + "\\s*\\(");
      std::smatch match;
      if (!std::regex_search(source, match, header)) {
        return Outcome::Absent;
      }
      headerAt = static_cast<std::size_t>(match.position(0));
      if (std::regex_search(source.cbegin() + static_cast<std::ptrdiff_t>(headerAt + 1U), source.cend(), header)) {
        why = name + " defined more than once";
        return Outcome::Unrecognised;
      }
      const std::size_t open = source.find('{', headerAt);
      const std::size_t close = open == std::string::npos ? std::string::npos : MatchClose(source, open, '{', '}');
      if (close == std::string::npos) {
        why = name + ": no body";
        return Outcome::Unrecognised;
      }
      const std::string body = source.substr(open, close - open + 1U);

      // the one return, `return float4(<colour>, <alpha>);`
      const std::size_t returnAt = body.find("return");
      if (returnAt == std::string::npos || body.find("return", returnAt + 1U) != std::string::npos) {
        why = name + ": not exactly one return";
        return Outcome::Unrecognised;
      }
      static const std::regex kReturn(R"(^return\s+float4\s*\()");
      std::smatch returnMatch;
      const std::string tail = body.substr(returnAt);
      if (!std::regex_search(tail, returnMatch, kReturn)) {
        why = name + ": the return is not a float4(...)";
        return Outcome::Unrecognised;
      }
      const std::size_t argsOpen = returnAt + static_cast<std::size_t>(returnMatch.length(0)) - 1U;
      const std::size_t argsClose = MatchClose(body, argsOpen, '(', ')');
      if (argsClose == std::string::npos) {
        why = name + ": the return's float4 is not closed";
        return Outcome::Unrecognised;
      }
      std::size_t lastComma = std::string::npos;
      int depth = 0;
      for (std::size_t i = argsOpen + 1U; i < argsClose; ++i) {
        const char c = body[i];
        depth += c == '(' ? 1 : (c == ')' ? -1 : 0);
        if (c == ',' && depth == 0) {
          lastComma = i;
        }
      }
      if (lastComma == std::string::npos) {
        why = name + ": the return's float4 has one argument";
        return Outcome::Unrecognised;
      }
      const std::string weight = Trim(std::string_view(body).substr(lastComma + 1U, argsClose - lastComma - 1U));
      std::vector<Read> reads;
      if (!ParseWeight(weight, reads)) {
        why = name + ": the alpha '" + weight + "' is not a product of names";
        return Outcome::Unrecognised;
      }

      // each local the alpha reads: declared once, its components never written again; the check goes after the
      // last of those declarations
      std::size_t insertAt = 0U; // in `body`: after the statement that declares the last of them
      for (const Read& read : reads) {
        const std::regex declaration(
          "\\b(?:float|float2|float3|float4|half|half2|half3|half4)\\s+" + read.name + "\\s*="
        );
        std::smatch declared;
        if (!std::regex_search(body, declared, declaration)) {
          // not a local: a global (DecalAlpha) or a parameter, which the shader doesn't write either
          const std::regex written("\\b" + read.name + "(?:\\.[xyzwrgba]{1,4})?\\s*[-+*/]?=(?!=)");
          if (std::regex_search(body, written)) {
            why = name + ": " + read.name + " is written in the shader";
            return Outcome::Unrecognised;
          }
          continue;
        }
        const std::size_t declaredAt = static_cast<std::size_t>(declared.position(0));
        if (std::regex_search(body.cbegin() + static_cast<std::ptrdiff_t>(declaredAt + 1U), body.cend(), declaration)) {
          why = name + ": " + read.name + " declared twice";
          return Outcome::Unrecognised;
        }
        const std::size_t statementEnd = body.find(';', declaredAt);
        if (statementEnd == std::string::npos || statementEnd > returnAt) {
          why = name + ": " + read.name + " is declared at the return";
          return Outcome::Unrecognised;
        }
        // every later write of it: none may touch a component the alpha reads
        const std::regex write("\\b" + read.name + "(?:\\.([xyzwrgba]{1,4}))?\\s*[-+*/]?=(?!=)");
        for (std::sregex_iterator it(body.cbegin() + static_cast<std::ptrdiff_t>(statementEnd), body.cend(), write),
             end;
             it != end;
             ++it) {
          const unsigned written = (*it)[1].matched ? SwizzleMask((*it).str(1)) : 0xFU;
          if ((written & read.components) != 0U) {
            why = name + ": " + read.name + " is written again before the return";
            return Outcome::Unrecognised;
          }
        }
        // passed to a function (an out parameter could write it): only through a component read or a swizzle
        const std::regex passed("[(,]\\s*" + read.name + "\\s*[,)]");
        if (std::regex_search(body.cbegin() + static_cast<std::ptrdiff_t>(statementEnd), body.cend(), passed)) {
          why = name + ": " + read.name + " is passed whole to a function";
          return Outcome::Unrecognised;
        }
        insertAt = std::max(insertAt, statementEnd + 1U);
      }
      if (insertAt == 0U) {
        // the alpha reads no local: the check goes first in the body
        insertAt = 1U;
      }
      const std::string check = "\n    if (ScfaDecalQuadClear(" + weight + ")) discard; // ren_DecalEarlyOut";
      source.insert(open + insertAt, check);
      return Outcome::Patched;
    }
  } // namespace

  TerrainDecalPatchResult PatchTerrainDecalEarlyOut(
    std::string& source
  )
  {
    TerrainDecalPatchResult result;
    if (source.find("ScfaDecalQuadClear") != std::string::npos) {
      result.error = "terrain.fx: already patched";
      return result;
    }
    std::string text = source;
    std::size_t firstHeader = std::string::npos;
    std::string skipped;
    for (const char* const target : kTargets) {
      std::size_t headerAt = std::string::npos;
      std::string why;
      const Outcome outcome = PatchFunction(text, target, headerAt, why);
      if (outcome == Outcome::Patched) {
        ++result.sites;
        firstHeader = std::min(firstHeader, headerAt);
      } else if (outcome == Outcome::Unrecognised) {
        skipped += (skipped.empty() ? "" : "; ") + why;
      }
    }
    if (result.sites == 0) {
      result.error = skipped.empty() ? "terrain.fx: no albedo decal shader found" : "terrain.fx: " + skipped;
      return result;
    }
    // the helper before the first shader that calls it (the patched functions come after their header's position)
    text.insert(firstHeader, kHelper);
    source = std::move(text);
    result.patched = true;
    result.error = skipped;
    return result;
  }
} // namespace moho::terrain
