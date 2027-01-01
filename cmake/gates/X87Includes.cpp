// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "X87Includes.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <optional>
#include <regex>
#include <utility>
#include <vector>

namespace scfa::gates::x87
{
  namespace
  {
    /**
     * A header, and the files that may include it.
     */
    struct Layer
    {
      std::regex header;
      std::regex allowed;
    };

    const std::vector<Layer>& Layers()
    {
      static const std::vector<Layer> layers = [] {
        const std::string folder = "src/legacy/math/x87";
        const std::string soft = R"(src/legacy/math/(X87Soft\.h|x87/X87Soft[A-Za-z]+\.cpp))";
        const std::string outside = soft + "|tests/x87_soft/.*|tools/x87-oracle/.*";
        const std::pair<std::string, std::string> rows[] = {
          {R"(x87/common/[A-Za-z0-9]+\.h)", outside + "|" + folder + "/(common|intel|model|fast)/.*"},
          {R"(x87/intel/[A-Za-z0-9]+\.h)", outside + "|" + folder + "/(intel|model)/.*"},
          {R"(x87/model/[A-Za-z0-9]+\.h)", outside + "|" + folder + "/model/.*"},
          {R"(x87/fast/[A-Za-z0-9]+\.h)", outside + "|" + folder + "/fast/.*"},
          {R"(X87FastRoutines\.h)", R"(tests/x87_soft/X87FastTests\.cpp|tools/x87-oracle/X87FastProof\.cpp)"},
          {R"(X87Soft[A-Za-z]+\.cpp)", R"(tests/x87_soft/X87(VisibleTests\.cpp|CountedEntries\.h))"},
          {R"(X87Soft\.h)",
           soft + "|" + folder + R"(/fast/.*|src/legacy/math/X87Math(Soft)?\.h|tests/x87_soft/.*|tools/x87-oracle/.*)"},
          {R"(X87MathSoft\.h)", R"(src/legacy/math/X87Math\.h)"},
          {R"(X87Fma\.h)", R"(src/legacy/math/(X87Math|x87/X87SoftFma)\.cpp|tests/x87_soft/.*|tools/x87-oracle/.*)"},
          {R"(X87Routines\.h)",
           R"(src/legacy/math/(X87Math|x87/X87Soft[A-Za-z]+)\.cpp|tests/x87_soft/X87CountedEntries\.h)"
           R"(|tools/x87-oracle/X87(Oracle\.cpp|Cases\.h))"},
        };
        std::vector<Layer> all;
        for (const auto& [header, allowed] : rows) {
          all.push_back({std::regex("[/\"<]" + header + "[\">]"), std::regex(allowed)});
        }
        return all;
      }();
      return layers;
    }

    /**
     * The place that an include line names, with its first quote or bracket, "" when it is no such line.
     */
    std::string_view Included(std::string_view line)
    {
      const auto skip = [&line] {
        const std::size_t at = line.find_first_not_of(" \t");
        line.remove_prefix(at == std::string_view::npos ? line.size() : at);
      };
      skip();
      if (!line.starts_with('#')) {
        return {};
      }
      line.remove_prefix(1);
      skip();
      constexpr std::string_view word = "include";
      if (!line.starts_with(word)) {
        return {};
      }
      line.remove_prefix(word.size());
      skip();
      return line.starts_with('"') || line.starts_with('<') ? line : std::string_view{};
    }
  } // namespace

  Words Wrong(std::string_view file, std::string_view text)
  {
    Words wrong;
    const bool inside = file.starts_with("src/legacy/math/x87/");
    for (std::size_t at = text.find("include"); at != std::string_view::npos; at = text.find("include", at + 1)) {
      const std::size_t before = text.rfind('\n', at);
      const std::size_t start = before == std::string_view::npos ? 0 : before + 1;
      const std::string_view line = text.substr(start, text.find('\n', at) - start);
      const std::string_view place = Included(line);
      if (place.empty() || start + line.find("include") != at) { // the word a second time in the line
        continue;
      }
      // A header of legacy/math/x87 is named by its path from src, which the patterns above read.
      if (inside && place.starts_with('"') && place.contains(".h\"") && !place.starts_with("\"legacy/math/") &&
          !place.starts_with("\"platform/NanSign.h\"")) {
        wrong.push_back(
          std::format("{}: {}: write the path from src, legacy/math/..., so that this check reads it", file, line)
        );
      }
      if (!place.contains("X87") && !place.contains("x87/")) {
        continue;
      }
      for (const Layer& layer : Layers()) {
        if (std::regex_search(place.begin(), place.end(), layer.header) &&
            !std::regex_match(file.begin(), file.end(), layer.allowed)) {
          wrong.push_back(std::format(
            "{}: {}: not for this file. The engine includes legacy/math/X87Math.h, the tests are in tests/x87_soft, the "
            "tools in tools/x87-oracle, and in legacy/math/x87 fast/ and intel/ or model/ never include each other",
            file, line
          ));
        }
      }
    }
    return wrong;
  }

  Words Check(System& system, const std::string& root, const Words& files)
  {
    std::vector<Words> found(files.size());
    system.ForEach(files.size(), [&](std::size_t at) {
      const std::optional<std::string> text = system.Load(std::format("{}/{}", root, files[at]));
      if (!text) {
        throw Failure(std::format("{} cannot be read", files[at]));
      }
      found[at] = Wrong(files[at], *text);
    });
    Words wrong;
    for (Words& lines : found) {
      std::ranges::move(lines, std::back_inserter(wrong));
    }
    return wrong;
  }
} // namespace scfa::gates::x87
