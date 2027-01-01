// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "GlibcVersions.h"

#include <charconv>
#include <map>

namespace scfa::release::glibc
{
  namespace
  {
    constexpr std::uint32_t kLoaded = 1;             ///< PT_LOAD
    constexpr std::uint32_t kDynamic = 2;            ///< PT_DYNAMIC
    constexpr std::uint64_t kStrings = 5;            ///< DT_STRTAB
    constexpr std::uint64_t kNeeds = 0x6FFFFFFE;     ///< DT_VERNEED
    constexpr std::uint64_t kNeedCount = 0x6FFFFFFF; ///< DT_VERNEEDNUM
    constexpr std::uint16_t kWeak = 2;               ///< VER_FLG_WEAK
    constexpr std::string_view kPrefix = "GLIBC_";

    using Version = std::vector<int>;

    Version VersionOf(
      std::string_view text
    )
    {
      Version version;
      const char* at = text.data();
      const char* const end = text.data() + text.size();
      while (true) {
        const std::from_chars_result read = std::from_chars(at, end, version.emplace_back());
        if (read.ec != std::errc() || (read.ptr != end && *read.ptr != '.')) {
          throw Failure(std::format("{} is no version", text));
        }
        if (read.ptr == end) {
          return version;
        }
        at = read.ptr + 1;
      }
    }

    struct Need
    {
      std::string library;
      std::string version;
      std::uint64_t flags = 0; ///< where the file has them
    };

    /**
     * A program or library, read by what the loader reads: it needs no table of sections.
     */
    class Elf
    {
    public:
      explicit Elf(
        std::string_view bytes
      )
        : bytes_(bytes)
      {
        if (!bytes.starts_with(
              "\x7F"
              "ELF\x02\x01"
            )) {
          throw Failure("not an ELF64 little-endian file");
        }
        const std::uint64_t first = Get<std::uint64_t>(0x20);
        const std::uint16_t size = Get<std::uint16_t>(0x36);
        const std::uint16_t count = Get<std::uint16_t>(0x38);
        for (std::uint64_t index = 0; index < count; ++index) {
          const std::uint64_t at = first + index * size;
          segments_.push_back(
            {Get<std::uint32_t>(at),
             Get<std::uint64_t>(at + 8),
             Get<std::uint64_t>(at + 16),
             Get<std::uint64_t>(at + 32)}
          );
        }
      }

      [[nodiscard]] std::vector<Need> Needs() const
      {
        const std::map<std::uint64_t, std::uint64_t> dynamic = Dynamic();
        const auto needs = dynamic.find(kNeeds);
        const auto count = dynamic.find(kNeedCount);
        std::vector<Need> found;
        if (needs == dynamic.end() || count == dynamic.end()) {
          return found;
        }
        const auto strings = dynamic.find(kStrings);
        if (strings == dynamic.end()) {
          throw Failure("the file has no names for its versions");
        }
        const std::uint64_t names = OffsetOf(strings->second);
        std::uint64_t at = OffsetOf(needs->second);
        for (std::uint64_t index = 0; index < count->second; ++index) {
          const std::string library = Text(names + Get<std::uint32_t>(at + 4));
          std::uint64_t one = at + Get<std::uint32_t>(at + 8);
          for (std::uint16_t left = Get<std::uint16_t>(at + 2); left != 0; --left) {
            found.push_back({library, Text(names + Get<std::uint32_t>(one + 8)), one + 4});
            one += Get<std::uint32_t>(one + 12);
          }
          const std::uint32_t next = Get<std::uint32_t>(at + 12);
          if (next == 0) {
            break;
          }
          at += next;
        }
        return found;
      }

    private:
      struct Segment
      {
        std::uint32_t kind;
        std::uint64_t offset;
        std::uint64_t address;
        std::uint64_t size;
      };

      template <class Whole>
      [[nodiscard]] Whole Get(
        std::uint64_t at
      ) const
      {
        return NumberAt<Whole>(bytes_, at);
      }

      [[nodiscard]] std::uint64_t OffsetOf(
        std::uint64_t address
      ) const
      {
        for (const Segment& segment : segments_) {
          if (segment.kind == kLoaded && segment.address <= address && address - segment.address < segment.size) {
            return segment.offset + (address - segment.address);
          }
        }
        throw Failure(std::format("the loader finds nothing at {:#x}", address));
      }

      /**
       * The first value of each entry that the loader reads.
       */
      [[nodiscard]] std::map<std::uint64_t, std::uint64_t> Dynamic() const
      {
        std::map<std::uint64_t, std::uint64_t> entries;
        for (const Segment& segment : segments_) {
          if (segment.kind != kDynamic) {
            continue;
          }
          for (std::uint64_t at = 0; at < segment.size; at += 16) {
            const std::uint64_t tag = Get<std::uint64_t>(segment.offset + at);
            if (tag == 0) {
              break;
            }
            entries.try_emplace(tag, Get<std::uint64_t>(segment.offset + at + 8));
          }
        }
        return entries;
      }

      [[nodiscard]] std::string Text(
        std::uint64_t at
      ) const
      {
        const std::size_t end = at < bytes_.size() ? bytes_.find('\0', static_cast<std::size_t>(at)) : bytes_.npos;
        if (end == bytes_.npos) {
          throw Failure("a name goes on behind the end of the file");
        }
        return std::string(bytes_.substr(static_cast<std::size_t>(at), end - static_cast<std::size_t>(at)));
      }

      std::string_view bytes_;
      std::vector<Segment> segments_;
    };
  } // namespace

  Answer Look(
    std::string& bytes,
    const std::string& allowed,
    bool weaken
  )
  {
    const Version limit = VersionOf(allowed);
    Answer answer;
    Version newest;
    for (const Need& need : Elf(bytes).Needs()) {
      const std::string_view number = std::string_view(need.version).substr(need.version.starts_with(kPrefix) ? 6 : 0);
      if (number.size() == need.version.size() || number.empty() || number[0] < '0' || number[0] > '9') {
        continue; // another library's, or a mark such as GLIBC_PRIVATE
      }
      const Version version = VersionOf(number);
      if (version <= limit) {
        if (version > newest) {
          newest = version;
          answer.newest = need.version;
        }
        continue;
      }
      const std::uint16_t flags = NumberAt<std::uint16_t>(bytes, need.flags);
      if ((flags & kWeak) != 0) {
        continue;
      }
      if (weaken) {
        bytes[static_cast<std::size_t>(need.flags)] = static_cast<char>((flags | kWeak) & 0xFF);
        answer.weakened.push_back(need.library + " " + need.version);
      } else {
        answer.refused.push_back(std::format("needs {} ({}), newer than {}", need.version, need.library, allowed));
      }
    }
    return answer;
  }
} // namespace scfa::release::glibc
