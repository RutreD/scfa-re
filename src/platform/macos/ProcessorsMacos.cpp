// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the answer of macOS to Processors.h.

#include "platform/Processors.h"

#include <cstdint>
#include <mach/mach.h>
#include <mach/processor_info.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include <utility>

namespace platform::processors
{
  std::vector<Time> ReadTimes()
  {
    natural_t count = 0;
    processor_info_array_t info = nullptr;
    mach_msg_type_number_t length = 0;
    const mach_port_t host = ::mach_host_self();
    const kern_return_t asked = ::host_processor_info(host, PROCESSOR_CPU_LOAD_INFO, &count, &info, &length);
    ::mach_port_deallocate(::mach_task_self(), host);
    if (asked != KERN_SUCCESS) {
      return {};
    }
    const double tick = 1.0 / static_cast<double>(::sysconf(_SC_CLK_TCK));
    const auto* const loads = reinterpret_cast<const processor_cpu_load_info*>(info);
    std::vector<Time> times;
    for (natural_t index = 0; index < count; ++index) {
      const auto seconds = [&](const int state) {
        return static_cast<double>(loads[index].cpu_ticks[state]) * tick;
      };
      const double busy = seconds(CPU_STATE_USER) + seconds(CPU_STATE_SYSTEM) + seconds(CPU_STATE_NICE);
      times.push_back({busy, busy + seconds(CPU_STATE_IDLE)});
    }
    ::vm_deallocate(
      ::mach_task_self(), reinterpret_cast<vm_address_t>(info), static_cast<vm_size_t>(length) * sizeof(integer_t)
    );
    return times;
  }

  std::vector<Traits> ReadTraits(
    const std::size_t count
  )
  {
    // The levels are listed from the fastest on, the processors from the slowest: `sysctl hw.perflevel0.name`, and
    // `logical-cpu-id` beside `cluster-type` in `ioreg -p IODeviceTree -n cpus -r -l`.
    std::vector<Traits> traits(count);
    std::size_t end = count;
    for (int level = 0; end > 0; ++level) {
      const std::string key = "hw.perflevel" + std::to_string(level);
      std::int32_t members = 0;
      std::size_t size = sizeof(members);
      char name[64]{};
      std::size_t length = sizeof(name) - 1;
      if (
        ::sysctlbyname((key + ".logicalcpu").c_str(), &members, &size, nullptr, 0) != 0 || members <= 0 ||
        static_cast<std::size_t>(members) > end ||
        ::sysctlbyname((key + ".name").c_str(), name, &length, nullptr, 0) != 0
      ) {
        return std::vector<Traits>(count); // an Intel Mac, or processors that the levels do not add up to: all alike
      }
      for (std::int32_t member = 0; member < members; ++member) {
        traits[--end] = {.speed = 1.0 / (1.0 + level), .name = name};
      }
    }
    return traits;
  }
} // namespace platform::processors
