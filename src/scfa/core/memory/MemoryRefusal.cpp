// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/memory/MemoryRefusal.h"

#include <atomic>
#include <charconv>
#include <cstdio>
#include <exception>
#include <limits>
#include <optional>
#include <string_view>

namespace
{
  std::array<std::atomic<std::uint32_t>, static_cast<std::size_t>(scfa::RefusableRequest::Count)> sRefused{};

  /**
   * Written once, by the main function before it starts a thread.
   */
  constinit scfa::RefusalRule sForTheProgram;
  constinit thread_local scfa::RefusalRule tRule;
  constinit thread_local bool tHasRule = false;

  /**
   * The bytes of this thread's last refusal. A handler of std::terminate may find no exception to ask: an exception
   * that meets a function which promises none ends the program before it is caught.
   */
  constinit thread_local std::optional<std::size_t> tLastRefused;
  constinit thread_local std::array<char, 128> tEndText{};
} // namespace

scfa::MemoryRefused::MemoryRefused(
  const std::size_t bytes
) noexcept
  : mBytes(bytes)
{
  // By hand: without memory the stack cannot grow either, and std::snprintf takes a page of it.
  char* to = mText.data();
  const auto put = [&to](const std::string_view text) {
    to += text.copy(to, text.size());
  };
  if (bytes == 0) {
    put("The system gave no memory (how much was asked for is not known)");
  } else {
    put("The system gave no memory: ");
    to = std::to_chars(to, mText.data() + mText.size(), bytes).ptr;
    put(" bytes were asked for");
  }
  *to = '\0';
}

void scfa::MemoryRefused::Throw(
  const std::size_t bytes
)
{
  const RefusalRule rule = RefusalRule::Here();
  if (rule.EndsAt(bytes)) {
    rule.mEnd(MemoryRefused(bytes));
  }
  if (rule.MayGoOn()) {
    sRefused[static_cast<std::size_t>(rule.mRequest)].fetch_add(1U, std::memory_order_relaxed);
  }
  tLastRefused = bytes;
  throw MemoryRefused(bytes);
}

void scfa::MemoryRefused::ThrowForMany(
  const std::size_t count,
  const std::size_t bytesOfEach
)
{
  constexpr std::size_t kMost = std::numeric_limits<std::size_t>::max();
  Throw(bytesOfEach != 0 && count > kMost / bytesOfEach ? kMost : count * bytesOfEach);
}

scfa::RefusalRule scfa::RefusalRule::Here() noexcept
{
  return tHasRule ? tRule : sForTheProgram;
}

void scfa::RefusalRule::Meet(
  const std::bad_alloc& refusal
)
{
  const auto* const counted = dynamic_cast<const MemoryRefused*>(&refusal);
  const RefusalRule rule = Here();
  if (rule.EndsAt(counted != nullptr ? counted->Bytes() : 0)) {
    rule.mEnd(refusal);
  }
  tLastRefused.reset(); // an error like any other now: no reason for what comes later
}

void scfa::RefusalRule::SetForTheProgram(
  const RefusalRule rule
) noexcept
{
  sForTheProgram = rule;
}

scfa::WithRefusalRule::WithRefusalRule(
  const RefusalRule rule
) noexcept
  : mBefore(tRule)
  , mHadOne(tHasRule)
{
  tRule = rule;
  tHasRule = true;
}

scfa::WithRefusalRule::~WithRefusalRule()
{
  if (tRule.MayGoOn()) {
    tLastRefused.reset(); // dealt with: no reason for what comes later
  }
  tRule = mBefore;
  tHasRule = mHadOne;
}

const char* scfa::RefusalThatEnds() noexcept
{
  if (const std::exception_ptr ending = std::current_exception(); ending != nullptr) {
    try {
      std::rethrow_exception(ending);
    } catch (const MemoryRefused& refusal) {
      std::snprintf(tEndText.data(), tEndText.size(), "%s", refusal.what());
      return tEndText.data();
    } catch (const std::bad_alloc&) {
      std::snprintf(tEndText.data(), tEndText.size(), "%s", MemoryRefused(0).what());
      return tEndText.data();
    } catch (...) {
      return nullptr;
    }
  }
  if (!tLastRefused.has_value()) {
    return nullptr;
  }
  if (*tLastRefused == 0) {
    std::snprintf(tEndText.data(), tEndText.size(), "%s", MemoryRefused(0).what());
    return tEndText.data();
  }
  std::snprintf(
    tEndText.data(),
    tEndText.size(),
    "The system gave no memory for this thread's last refused request: %zu bytes were asked for",
    *tLastRefused
  );
  return tEndText.data();
}

std::uint32_t scfa::RefusedCount(
  const RefusableRequest request
) noexcept
{
  return sRefused[static_cast<std::size_t>(request)].load(std::memory_order_relaxed);
}
