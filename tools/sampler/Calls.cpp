// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Calls.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <utility>

namespace scfa::sampler
{
  namespace
  {
    constexpr std::string_view kWaits[] = {
      "NtWaitFor",
      "ZwWaitFor",
      "NtDelayExecution",
      "ZwDelayExecution",
      "WaitForAlertByThreadId",
      "NtRemoveIoCompletion",
      "NtUserMsgWaitFor",
      "NtUserWaitMessage",
      "NtUserGetMessage",
      "NtUserPeekMessage",
    };

    [[nodiscard]] double Percent(
      const std::uint64_t part,
      const std::uint64_t whole
    )
    {
      return whole == 0 ? 0.0 : 100.0 * static_cast<double>(part) / static_cast<double>(whole);
    }

    using Row = std::pair<std::uint64_t, std::string>;

    /**
     * Rows with the largest number first, and names in their order where the numbers are the same.
     */
    void KeepLargest(
      std::vector<Row>& rows,
      const std::size_t most
    )
    {
      std::ranges::sort(rows, [](const Row& left, const Row& right) {
        return left.first != right.first ? left.first > right.first : left.second < right.second;
      });
      if (rows.size() > most) {
        rows.resize(most);
      }
    }

    [[nodiscard]] std::string WaitsText(
      const Names& names,
      const Calls& calls,
      const Calls::Shares& functions
    )
    {
      std::uint64_t waits = 0;
      for (const auto& [number, share] : functions) {
        waits += IsWait(names[number]) ? share.self : 0;
      }
      return std::format("{} samples, {:.1f} % of them waits\n", calls.Samples(), Percent(waits, calls.Samples()));
    }
  } // namespace

  std::uint32_t Names::NumberOf(
    const std::string_view name
  )
  {
    const auto [place, isNew] = mNumbers.try_emplace(std::string(name), static_cast<std::uint32_t>(mNames.size()));
    if (isNew) {
      mNames.push_back(&place->first);
    }
    return place->second;
  }

  void Calls::Add(
    const std::span<const std::uint32_t> chain,
    const std::uint64_t count
  )
  {
    std::uint32_t caller = kNoFunction;
    for (const std::uint32_t function : chain) {
      const std::uint64_t key = (std::uint64_t{caller} << 32U) | function;
      auto place = mPlaces.find(key);
      if (place == mPlaces.end()) {
        if (mCalls.size() >= kMostCalls && caller != kNoFunction) {
          break;
        }
        place = mPlaces.emplace(key, static_cast<std::uint32_t>(mCalls.size())).first;
        mCalls.push_back({.function = function, .caller = caller, .self = 0});
      }
      caller = place->second;
    }
    if (caller != kNoFunction) {
      mCalls[caller].self += count;
      mSamples += count;
    }
  }

  void Calls::Add(
    const Calls& other
  )
  {
    std::vector<std::uint32_t> chain;
    for (const Call& call : other.mCalls) {
      if (call.self == 0) {
        continue;
      }
      chain.assign(1, call.function);
      for (std::uint32_t at = call.caller; at != kNoFunction; at = other.mCalls[at].caller) {
        chain.push_back(other.mCalls[at].function);
      }
      std::ranges::reverse(chain);
      Add(chain, call.self);
    }
  }

  std::vector<std::uint64_t> Calls::Wholes() const
  {
    std::vector<std::uint64_t> wholes(mCalls.size());
    for (std::size_t at = mCalls.size(); at-- > 0;) {
      wholes[at] += mCalls[at].self;
      if (mCalls[at].caller != kNoFunction) {
        wholes[mCalls[at].caller] += wholes[at];
      }
    }
    return wholes;
  }

  bool Calls::IsOutermost(
    const std::size_t call
  ) const
  {
    for (std::uint32_t at = mCalls[call].caller; at != kNoFunction; at = mCalls[at].caller) {
      if (mCalls[at].function == mCalls[call].function) {
        return false;
      }
    }
    return true;
  }

  Calls::Shares Calls::Functions() const
  {
    Shares functions;
    const std::vector<std::uint64_t> wholes = Wholes();
    for (std::size_t at = 0; at < mCalls.size(); ++at) {
      Share& share = functions[mCalls[at].function];
      share.self += mCalls[at].self;
      share.whole += IsOutermost(at) ? wholes[at] : 0;
    }
    return functions;
  }

  std::map<std::uint32_t, std::uint64_t> Calls::Under(
    const std::uint32_t function
  ) const
  {
    std::map<std::uint32_t, std::uint64_t> parts;
    const std::vector<std::uint64_t> wholes = Wholes();
    for (std::size_t at = 0; at < mCalls.size(); ++at) {
      const Call& call = mCalls[at];
      if (call.function == function && call.self != 0 && IsOutermost(at)) {
        parts[function] += call.self;
      }
      if (call.caller != kNoFunction && mCalls[call.caller].function == function && IsOutermost(call.caller)) {
        parts[call.function] += wholes[at];
      }
    }
    return parts;
  }

  std::map<std::uint32_t, std::uint64_t> Calls::Callers(
    const std::uint32_t function
  ) const
  {
    std::map<std::uint32_t, std::uint64_t> parts;
    const std::vector<std::uint64_t> wholes = Wholes();
    for (std::size_t at = 0; at < mCalls.size(); ++at) {
      const Call& call = mCalls[at];
      if (call.function == function && IsOutermost(at)) {
        parts[call.caller == kNoFunction ? kNoFunction : mCalls[call.caller].function] += wholes[at];
      }
    }
    return parts;
  }

  std::string Calls::Folded(
    const Names& names,
    const std::string_view head
  ) const
  {
    std::string text;
    std::vector<std::uint32_t> chain;
    for (std::size_t at = 0; at < mCalls.size(); ++at) {
      if (mCalls[at].self == 0) {
        continue;
      }
      chain.clear();
      for (auto call = static_cast<std::uint32_t>(at); call != kNoFunction; call = mCalls[call].caller) {
        chain.push_back(mCalls[call].function);
      }
      text += head;
      for (auto function = chain.rbegin(); function != chain.rend(); ++function) {
        text += ';';
        for (const char letter : names[*function]) {
          text += letter == ';' ? ',' : letter;
        }
      }
      text += std::format(" {}\n", mCalls[at].self);
    }
    return text;
  }

  std::string Profile::Folded() const
  {
    std::string text;
    for (const auto& [thread, calls] : threads) {
      text += calls.Folded(names, thread);
    }
    return text;
  }

  std::size_t Profile::Read(
    std::string_view folded
  )
  {
    std::vector<std::uint32_t> chain;
    for (std::size_t number = 1; !folded.empty(); ++number) {
      const std::size_t end = folded.find('\n');
      std::string_view line = folded.substr(0, end);
      folded.remove_prefix(end == std::string_view::npos ? folded.size() : end + 1);
      if (line.ends_with('\r')) {
        line.remove_suffix(1);
      }
      if (line.empty()) {
        continue;
      }
      const std::size_t space = line.rfind(' ');
      const std::size_t head = line.find(';');
      std::uint64_t count = 0;
      const char* const last = line.data() + line.size();
      if (
        space == std::string_view::npos || head >= space ||
        std::from_chars(line.data() + space + 1, last, count).ptr != last || count == 0
      ) {
        return number;
      }
      chain.clear();
      std::string_view rest = line.substr(head + 1, space - head - 1);
      while (true) {
        const std::size_t cut = rest.find(';');
        chain.push_back(names.NumberOf(rest.substr(0, cut)));
        if (cut == std::string_view::npos) {
          break;
        }
        rest.remove_prefix(cut + 1);
      }
      threads[std::string(line.substr(0, head))].Add(chain, count);
    }
    return 0;
  }

  bool IsWait(
    const std::string_view function
  )
  {
    return std::ranges::any_of(kWaits, [&](const std::string_view wait) {
      return function.contains(wait);
    });
  }

  std::string_view RoleOf(
    const Names& names,
    const Calls& calls
  )
  {
    std::uint64_t main = 0;
    std::uint64_t sim = 0;
    for (const auto& [number, share] : calls.Functions()) {
      const std::string& name = names[number];
      if (name == "WinMain" || name == "wWinMain" || name == "moho::WIN_AppExecute" || name == "main") {
        main += share.whole;
      } else if (name == "moho::Sim::AdvanceBeat" || name == "moho::Sim::Create") {
        sim += share.whole;
      }
    }
    // Headless plays the simulation on its main thread.
    return sim > main / 2 ? "sim" : main > 0 ? "main" : "";
  }

  std::string TopText(
    const Names& names,
    const Calls& calls,
    const std::size_t most
  )
  {
    const Calls::Shares functions = calls.Functions();
    std::string text = WaitsText(names, calls, functions);
    for (const bool whole : {false, true}) {
      text += whole ? "-- with what each calls\n" : "-- in the function itself\n";
      std::vector<Row> rows;
      for (const auto& [number, share] : functions) {
        if (const std::uint64_t count = whole ? share.whole : share.self; count > 0) {
          rows.emplace_back(count, names[number]);
        }
      }
      KeepLargest(rows, most);
      for (const auto& [count, name] : rows) {
        text += std::format("{:6.2f} % {:.150}\n", Percent(count, calls.Samples()), name);
      }
    }
    return text;
  }

  std::string SplitText(
    Names& names,
    const Calls& calls,
    const std::string_view function,
    const bool callers,
    const std::size_t most
  )
  {
    const std::uint32_t number = names.NumberOf(function);
    std::uint64_t whole = 0;
    std::vector<Row> rows;
    for (const auto& [part, count] : callers ? calls.Callers(number) : calls.Under(number)) {
      whole += count;
      const bool alone = part == Calls::kNoFunction || (!callers && part == number);
      rows.emplace_back(count, alone ? (callers ? "<nobody>" : "<itself>") : names[part]);
    }
    std::string text = std::format("{}: {:.2f} % of the thread\n", function, Percent(whole, calls.Samples()));
    KeepLargest(rows, most);
    for (const auto& [count, name] : rows) {
      text += std::format(
        "{:6.2f} %, {:5.1f} % of it: {:.150}\n", Percent(count, calls.Samples()), Percent(count, whole), name
      );
    }
    return text;
  }
} // namespace scfa::sampler
