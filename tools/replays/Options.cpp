// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Options.h"

#include <algorithm>
#include <format>

namespace scfa::replays
{
  Options::Options(
    std::string_view command,
    std::string_view about,
    std::span<const Option> known,
    const Words& words
  )
  {
    usage_ = std::format("usage: scfa_replays {}", command);
    std::string each;
    for (const Option& option : known) {
      const std::string_view value = option.takes == Option::Takes::Nothing ? ""
        : option.takes == Option::Takes::Word                               ? " <value>"
                                                                            : " <value>...";
      const std::string word = std::format("{}{}", option.name, value);
      usage_ += option.needed ? " " + word : "";
      each += std::format("  {:<28} {}{}\n", word, option.help, option.needed ? " (needed)" : "");
    }
    if (std::ranges::contains(words, "--help")) {
      throw Usage(std::format("{} [options]\n\n{}\n\n{}", usage_, about, each), 0);
    }

    for (std::size_t at = 0; at < words.size(); ++at) {
      std::string name = words[at];
      const std::size_t equal = name.starts_with("--") ? name.find('=') : std::string::npos;
      const bool joined = equal != std::string::npos;
      const std::string value = joined ? name.substr(equal + 1) : "";
      name.resize(std::min(equal, name.size()));
      const auto option = std::ranges::find(known, name, &Option::name);
      if (option == known.end()) {
        Refuse(std::format("it has no option {}", name));
      }
      Words& values = values_[name];
      if (joined) {
        values.push_back(value);
      } else if (option->takes == Option::Takes::Word) {
        if (at + 1 == words.size()) {
          Refuse(std::format("{} needs a value", name));
        }
        values.push_back(words[++at]);
      } else if (option->takes == Option::Takes::Words) {
        while (at + 1 < words.size() && !words[at + 1].starts_with("--")) {
          values.push_back(words[++at]);
        }
      }
    }
    for (const Option& option : known) {
      if (option.needed && !Has(option.name)) {
        Refuse(std::format("{} is missing", option.name));
      }
    }
  }

  bool Options::Has(
    std::string_view name
  ) const
  {
    return values_.contains(name);
  }

  std::string Options::Get(
    std::string_view name,
    std::string_view other
  ) const
  {
    const auto found = values_.find(name);
    return found == values_.end() || found->second.empty() ? std::string(other) : found->second.back();
  }

  Words Options::All(
    std::string_view name
  ) const
  {
    const auto found = values_.find(name);
    return found == values_.end() ? Words{} : found->second;
  }

  long long Options::Whole(
    std::string_view name,
    long long other
  ) const
  {
    try {
      return Has(name) ? WholeOf(Get(name)) : other;
    } catch (const Failure& why) {
      Refuse(std::format("{}: {}", name, why.what()));
    }
  }

  double Options::Number(
    std::string_view name,
    double other
  ) const
  {
    try {
      return Has(name) ? NumberOf(Get(name)) : other;
    } catch (const Failure& why) {
      Refuse(std::format("{}: {}", name, why.what()));
    }
  }

  void Options::Refuse(
    const std::string& why
  ) const
  {
    throw Usage(std::format("{}\nerror: {}\n", usage_, why), 2);
  }
} // namespace scfa::replays
