// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: Windows' answer to Processors.h.

#include "platform/Processors.h"

#include <cstdint>

#include "platform/Platform.h"

#include <winternl.h>

namespace platform::processors
{
  std::vector<Time> ReadTimes()
  {
    // The call that Task Manager's own numbers come from. The documented counters (PDH) read the same through a service
    // and need several milliseconds.
    // https://learn.microsoft.com/en-us/windows/win32/api/winternl/nf-winternl-ntquerysysteminformation
    using Query = LONG(NTAPI*)(ULONG, void*, ULONG, void*, ULONG, ULONG*);
    static const auto query = reinterpret_cast<Query>(
      reinterpret_cast<void*>(::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformationEx"))
    );
    std::vector<Time> times;
    if (query == nullptr) {
      return times;
    }
    for (USHORT group = 0; group < ::GetActiveProcessorGroupCount(); ++group) {
      std::vector<SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION> processors(::GetActiveProcessorCount(group));
      if (processors.empty()) {
        continue;
      }
      ULONG written = 0;
      const auto bytes = static_cast<ULONG>(processors.size() * sizeof(SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION));
      if (query(SystemProcessorPerformanceInformation, &group, sizeof(group), processors.data(), bytes, &written) < 0) {
        return {};
      }
      for (const SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION& one : processors) {
        // In steps of 100 ns. The time in the kernel has the idle time in it.
        const double all = static_cast<double>(one.KernelTime.QuadPart + one.UserTime.QuadPart) / 1e7;
        times.push_back({all - static_cast<double>(one.IdleTime.QuadPart) / 1e7, all});
      }
    }
    return times;
  }

  namespace
  {
    /**
     * Calls `use` with each entry of one relation.
     */
    template <typename Use>
    void EachRelation(
      const LOGICAL_PROCESSOR_RELATIONSHIP relation,
      const Use& use
    )
    {
      DWORD length = 0;
      (void)::GetLogicalProcessorInformationEx(relation, nullptr, &length);
      std::vector<std::uint8_t> bytes(length);
      if (
        length == 0 ||
        ::GetLogicalProcessorInformationEx(
          relation, reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(bytes.data()), &length
        ) == FALSE
      ) {
        return;
      }
      for (DWORD at = 0; at < length;) {
        const auto& entry = *reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(bytes.data() + at);
        if (entry.Size == 0) {
          return; // There is no way to find the next record.
        }
        use(entry);
        at += entry.Size;
      }
    }
  } // namespace

  std::vector<Traits> ReadTraits(
    const std::size_t count
  )
  {
    std::vector<std::size_t> firstOf; // of each processor group
    std::size_t before = 0;
    for (USHORT group = 0; group < ::GetActiveProcessorGroupCount(); ++group) {
      firstOf.push_back(before);
      before += ::GetActiveProcessorCount(group);
    }
    std::vector<Traits> traits(count);
    const auto each = [&](const GROUP_AFFINITY& where, const auto& set) {
      for (std::size_t bit = 0; bit < sizeof(where.Mask) * 8 && where.Group < firstOf.size(); ++bit) {
        const std::size_t index = firstOf[where.Group] + bit;
        if (((where.Mask >> bit) & 1U) != 0 && index < count) {
          set(traits[index]);
        }
      }
    };
    EachRelation(RelationProcessorCore, [&](const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX& core) {
      // Higher is faster, and 0 on all when they are equal:
      // https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-processor_relationship
      const double speed = 1.0 + core.Processor.EfficiencyClass;
      each(core.Processor.GroupMask[0], [&](Traits& one) {
        one.speed = speed;
      });
    });
    EachRelation(RelationCache, [&](const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX& cache) {
      if (cache.Cache.Level == 3) {
        const std::uint64_t bytes = cache.Cache.CacheSize;
        each(cache.Cache.GroupMask, [&](Traits& one) {
          one.cache = bytes;
        });
      }
    });
    return traits;
  }
} // namespace platform::processors
