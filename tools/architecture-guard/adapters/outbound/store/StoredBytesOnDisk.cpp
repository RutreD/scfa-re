// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/store/StoredBytesOnDisk.h"

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <random>
#include <span>
#include <string>
#include <system_error>
#include <utility>

namespace architecture_guard
{
  StoredBytesOnDisk::StoredBytesOnDisk(
    std::filesystem::path file
  )
    : file_(std::move(file))
  {}

  AlignedBytes StoredBytesOnDisk::Read(
    const std::size_t most
  )
  {
    std::error_code why;
    const auto size = std::filesystem::file_size(file_, why);
    if (why || size > most) {
      return AlignedBytes{};
    }
    AlignedBytes bytes(static_cast<std::size_t>(size));
    std::ifstream in(file_, std::ios::binary);
    const bool isWhole{in.read(reinterpret_cast<char*>(bytes.All().data()), static_cast<std::streamsize>(size))};
    return isWhole ? std::move(bytes) : AlignedBytes{};
  }

  void StoredBytesOnDisk::Write(
    const std::span<const std::uint8_t> bytes
  )
  {
    auto writing = file_;
    writing += "." + std::to_string(std::random_device{}()) + ".new";
    std::ofstream(writing, std::ios::binary)
      .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    std::error_code why;
    std::filesystem::rename(writing, file_, why);
    if (why) { // another run holds it open on Windows, or the folder is not there: the next run reads the files again
      std::filesystem::remove(writing, why);
    }
  }
} // namespace architecture_guard
