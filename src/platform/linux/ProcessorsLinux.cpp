// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the answer of the Linux kernel, Android's too, to Processors.h.

#include "platform/Processors.h"

#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>

namespace platform::processors
{
  std::vector<Time> ReadTimes()
  {
    // "cpu3 user nice system idle iowait irq softirq steal ...": https://man7.org/linux/man-pages/man5/proc_stat.5.html
    std::vector<Time> times;
    std::ifstream file("/proc/stat");
    const double tick = 1.0 / static_cast<double>(::sysconf(_SC_CLK_TCK));
    for (std::string line; std::getline(file, line);) {
      if (!line.starts_with("cpu") || line.size() < 4 || line[3] == ' ') {
        continue; // the first line is the sum of all
      }
      std::istringstream words(line);
      std::string name;
      words >> name;
      double all = 0.0;
      double idle = 0.0;
      double part = 0.0;
      for (int field = 0; field < 8 && words >> part; ++field) {
        all += part;
        idle += field == 3 || field == 4 ? part : 0.0; // waiting for a disk is no work
      }
      times.push_back({(all - idle) * tick, all * tick});
    }
    return times;
  }

  std::vector<Traits> ReadTraits(
    const std::size_t count
  )
  {
    // One of the two tells kinds apart: ARM has a capacity for each processor, where the fastest has 1024. x86 has the
    // best clock: https://docs.kernel.org/admin-guide/pm/cpufreq.html
    std::vector<Traits> traits(count);
    const std::string cpus = "/sys/devices/system/cpu/cpu";
    for (const char* const file : {"/cpu_capacity", "/cpufreq/cpuinfo_max_freq"}) {
      std::size_t told = 0;
      for (std::size_t index = 0; index < count; ++index) {
        double speed = 0.0;
        if (std::ifstream(cpus + std::to_string(index) + file) >> speed && speed > 0.0) {
          traits[index].speed = speed;
          ++told;
        }
      }
      if (told == count) {
        break;
      }
      for (Traits& one : traits) {
        one.speed = 1.0; // some without an answer: the others' numbers say nothing beside them
      }
    }
    for (std::size_t index = 0; index < count; ++index) {
      // "32768K": https://docs.kernel.org/admin-guide/cputopology.html
      std::uint64_t kilobytes = 0;
      if (std::ifstream(cpus + std::to_string(index) + "/cache/index3/size") >> kilobytes) {
        traits[index].cache = kilobytes * 1024;
      }
    }
    return traits;
  }
} // namespace platform::processors
