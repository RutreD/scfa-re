// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "EmbeddedData.h"

#include <algorithm>

namespace scfa::release::data
{
  namespace
  {
    constexpr std::uint32_t kRcData = 10;       ///< RT_RCDATA
    constexpr std::uint32_t kFlag = 0x80000000; ///< a name in place of a number, a directory in place of data
    constexpr std::uint16_t kPe32 = 0x10B;      ///< the header of a program for x86
    constexpr std::string_view kFaces = "fonts/";

    /**
     * A program for Windows, as far as its resources need it.
     */
    class Program
    {
    public:
      explicit Program(
        std::string_view bytes
      )
        : bytes_(bytes)
      {
        const std::uint64_t pe = bytes.starts_with("MZ") ? Get<std::uint32_t>(0x3C) : bytes.size();
        if (
          pe > bytes.size() || !bytes.substr(static_cast<std::size_t>(pe)).starts_with(std::string_view("PE\0\0", 4))
        ) {
          throw Failure("not a Windows program");
        }
        sections_ = Get<std::uint16_t>(pe + 6);
        const std::uint64_t optional = pe + 24;
        table_ = optional + Get<std::uint16_t>(pe + 20);
        const std::uint64_t directories = optional + (Get<std::uint16_t>(optional) == kPe32 ? 96 : 112);
        resources_ = Get<std::uint32_t>(directories + 2 * 8);
      }

      template <class Whole>
      [[nodiscard]] Whole Get(
        std::uint64_t at
      ) const
      {
        return NumberAt<Whole>(bytes_, at);
      }

      /**
       * Where the file has what the running program finds at <address>.
       */
      [[nodiscard]] std::uint64_t OffsetOf(
        std::uint32_t address
      ) const
      {
        for (std::uint64_t section = table_; section < table_ + 40 * std::uint64_t{sections_}; section += 40) {
          const std::uint64_t first = Get<std::uint32_t>(section + 12);
          const std::uint64_t size = std::max(Get<std::uint32_t>(section + 8), Get<std::uint32_t>(section + 16));
          if (first <= address && address < first + size) {
            return Get<std::uint32_t>(section + 20) + (address - first);
          }
        }
        throw Failure("a resource lies outside every section");
      }

      [[nodiscard]] std::string_view Bytes(
        std::uint64_t at,
        std::uint64_t size
      ) const
      {
        if (at > bytes_.size() || bytes_.size() - at < size) {
          throw Failure("a resource goes on behind the end of the program");
        }
        return bytes_.substr(static_cast<std::size_t>(at), static_cast<std::size_t>(size));
      }

      /**
       * The address of the first directory of the resources, 0 without any.
       */
      [[nodiscard]] std::uint32_t Resources() const
      {
        return resources_;
      }

    private:
      std::string_view bytes_;
      std::uint16_t sections_ = 0;
      std::uint64_t table_ = 0;
      std::uint32_t resources_ = 0;
    };

    /**
     * Whether the name at <at>, its length and then two bytes for each character, is <name>.
     */
    bool HasName(
      const Program& program,
      std::uint64_t at,
      std::string_view name
    )
    {
      if (program.Get<std::uint16_t>(at) != name.size()) {
        return false;
      }
      for (std::size_t index = 0; index < name.size(); ++index) {
        if (program.Get<std::uint16_t>(at + 2 + 2 * index) != static_cast<unsigned char>(name[index])) {
          return false;
        }
      }
      return true;
    }

    /**
     * What the entry of a directory leads to, the first one for which <fits> holds.
     */
    template <class Fits>
    std::optional<std::uint32_t> Find(
      const Program& program,
      std::uint64_t directory,
      const Fits& fits
    )
    {
      const std::uint32_t count =
        std::uint32_t{program.Get<std::uint16_t>(directory + 12)} + program.Get<std::uint16_t>(directory + 14);
      for (std::uint32_t index = 0; index < count; ++index) {
        const std::uint64_t entry = directory + 16 + 8 * std::uint64_t{index};
        if (fits(program.Get<std::uint32_t>(entry))) {
          return program.Get<std::uint32_t>(entry + 4);
        }
      }
      return std::nullopt;
    }

    /**
     * A text with the line ends of Linux: a checkout on Windows writes those of Windows.
     */
    std::string Plain(
      const std::string& text
    )
    {
      std::string plain;
      plain.reserve(text.size());
      for (std::size_t at = 0; at < text.size(); ++at) {
        if (text[at] != '\r' || at + 1 == text.size() || text[at + 1] != '\n') {
          plain += text[at];
        }
      }
      return plain;
    }
  } // namespace

  std::optional<std::string_view> Resource(
    std::string_view bytes,
    std::string_view name
  )
  {
    const Program program(bytes);
    if (program.Resources() == 0) {
      return std::nullopt;
    }
    // Three directories, one in the other: the kind, the name, the language, of which the first one counts.
    const std::uint64_t base = program.OffsetOf(program.Resources());
    const std::optional<std::uint32_t> kind = Find(program, base, [](std::uint32_t key) {
      return key == kRcData;
    });
    if (!kind || (*kind & kFlag) == 0) {
      return std::nullopt;
    }
    const std::optional<std::uint32_t> named = Find(program, base + (*kind & ~kFlag), [&](std::uint32_t key) {
      return (key & kFlag) != 0 && HasName(program, base + (key & ~kFlag), name);
    });
    if (!named || (*named & kFlag) == 0) {
      return std::nullopt;
    }
    const std::optional<std::uint32_t> entry = Find(program, base + (*named & ~kFlag), [](std::uint32_t) {
      return true;
    });
    if (!entry || (*entry & kFlag) != 0) {
      return std::nullopt;
    }
    const std::uint32_t address = program.Get<std::uint32_t>(base + *entry);
    return program.Bytes(program.OffsetOf(address), program.Get<std::uint32_t>(base + *entry + 4));
  }

  Words Problems(
    const Files& carried,
    const Files& own
  )
  {
    Words wrong;
    for (const auto& [name, bytes] : own) {
      const auto found = carried.find(name);
      if (found == carried.end()) {
        wrong.push_back("lacks " + name);
      } else if (found->second != bytes && Plain(found->second) != Plain(bytes)) {
        wrong.push_back(std::format("holds another {} than the commit", name));
      }
    }
    const auto faces = carried.lower_bound(std::string(kFaces));
    if (faces == carried.end() || !faces->first.starts_with(kFaces)) {
      wrong.push_back(std::format("has not the interface's typeface ({})", kFaces));
    }
    return wrong;
  }
} // namespace scfa::release::data
