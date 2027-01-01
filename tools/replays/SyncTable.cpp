// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "SyncTable.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>

namespace scfa::replays
{
  using namespace lua_bytes;

  namespace
  {
    constexpr std::uint64_t kListSeed = 0x6C697374; // so that a list is no table with the same digests
    constexpr std::uint64_t kTableSeed = 0x7461626C;

    [[nodiscard]] constexpr std::uint64_t Mix(
      std::uint64_t value
    )
    {
      value += 0x9E3779B97F4A7C15ull;
      value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
      value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
      return value ^ (value >> 31);
    }

    [[nodiscard]] constexpr std::uint64_t Mix(
      std::uint64_t first,
      std::uint64_t second
    )
    {
      return Mix(Mix(first) + second);
    }

    [[nodiscard]] std::uint64_t TextDigest(
      std::string_view text
    )
    {
      std::string without;
      if (text.contains(": ")) { // each address that Lua prints has it before
        without = WithoutAddresses(text);
        text = without;
      }
      std::uint64_t hash = 0xCBF29CE484222325ull;
      for (const char c : text) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001B3ull;
      }
      return Mix(kTagString, hash);
    }

    [[nodiscard]] bool IsWhole(
      const SyncValue& value
    )
    {
      return value.tag == kTagNumber && std::isfinite(value.number) && value.number == std::trunc(value.number);
    }

    [[nodiscard]] Failure CutOff(
      std::size_t at
    )
    {
      return Failure(std::format("byte {} of the table: it is cut off", at));
    }

    /**
     * The value behind <tag> when it is no table; <at> goes behind it.
     */
    [[nodiscard]] SyncValue PlainValue(
      std::uint8_t tag,
      std::string_view bytes,
      std::size_t& at
    )
    {
      SyncValue value{.tag = tag};
      switch (tag) {
      case kTagNumber:
        if (bytes.size() - at < sizeof(float)) {
          throw CutOff(at);
        }
        std::memcpy(&value.number, bytes.data() + at, sizeof(float));
        at += sizeof(float);
        value.digest = Mix(tag, std::bit_cast<std::uint32_t>(value.number));
        break;
      case kTagString: {
        const std::size_t end = bytes.find('\0', at);
        if (end == std::string_view::npos) {
          throw Failure(std::format("byte {} of the table: a text without an end", at));
        }
        value.text = bytes.substr(at, end - at);
        at = end + 1;
        value.digest = TextDigest(value.text);
        break;
      }
      case kTagNil:
        value.digest = Mix(tag);
        break;
      case kTagBool:
        if (at == bytes.size()) {
          throw CutOff(at);
        }
        value.boolean = bytes[at++] != '\0';
        value.digest = Mix(tag, value.boolean ? 1 : 0);
        break;
      default:
        throw Failure(std::format("byte {} of the table: no value begins with {}", at - 1, tag));
      }
      return value;
    }
  } // namespace

  void EntrySum::Add(
    const SyncValue& key,
    const SyncValue& value
  )
  {
    pairs_ += Mix(key.digest, value.digest); // a sum, as the order means nothing
    values_ += Mix(value.digest);
    ++count_;
    list_ = list_ && IsWhole(key);
  }

  std::uint64_t EntrySum::Digest() const
  {
    return list_ && count_ != 0 ? Mix(kListSeed + count_, values_) : Mix(kTableSeed + count_, pairs_);
  }

  void SyncTable::Read(
    std::string_view bytes
  )
  {
    values_.clear();
    fields_.clear();
    if (bytes.empty()) {
      values_.push_back({.tag = kTagTableBegin, .end = 1, .digest = EntrySum().Digest()});
      return;
    }
    std::size_t at = 0;
    ReadValues(bytes, at);
    if (at != bytes.size()) {
      throw Failure(std::format("byte {} of the table: something stands behind its end", at));
    }
    if (values_[0].tag != kTagTableBegin) {
      throw Failure("it is no table");
    }
    ForEach(0, [&](std::uint32_t key, std::uint32_t value) {
      if (values_[key].tag == kTagString) {
        fields_.emplace_back(values_[key].text, value);
      }
    });
    std::ranges::sort(fields_);
  }

  void SyncTable::ReadValues(
    std::string_view bytes,
    std::size_t& at
  )
  {
    open_.clear();
    while (true) {
      const auto place = static_cast<std::uint32_t>(values_.size());
      if (at == bytes.size()) {
        throw CutOff(at);
      }
      const auto tag = static_cast<std::uint8_t>(bytes[at++]);
      std::uint32_t whole = place; // the value that is read to its end now
      if (tag == kTagTableEnd && !open_.empty() && !open_.back().key) {
        whole = open_.back().place;
        values_[whole].end = place;
        values_[whole].digest = open_.back().sum.Digest();
        open_.pop_back();
      } else if (tag == kTagTableBegin) {
        if (open_.size() >= kMaxTableDepth) {
          throw Failure(std::format("byte {} of the table: more tables in each other than Lua writes", at));
        }
        values_.push_back({.tag = tag});
        open_.push_back({.place = place, .key = {}, .sum = {}});
        continue;
      } else {
        values_.push_back(PlainValue(tag, bytes, at));
        values_.back().end = place + 1;
      }
      if (open_.empty()) {
        return;
      }
      OpenTable& table = open_.back();
      if (table.key) {
        table.sum.Add(values_[*table.key], values_[whole]);
        table.key.reset();
      } else {
        table.key = whole;
      }
    }
  }

  std::optional<std::uint32_t> SyncTable::Find(
    std::string_view name
  ) const
  {
    const auto field = std::ranges::lower_bound(fields_, name, {}, &std::pair<std::string_view, std::uint32_t>::first);
    if (field == fields_.end() || field->first != name) {
      return std::nullopt;
    }
    return field->second;
  }

  bool SyncTable::Nothing(
    std::optional<std::uint32_t> place
  ) const
  {
    return !place || values_[*place].tag == kTagNil ||
      (values_[*place].tag == kTagTableBegin && values_[*place].end == *place + 1);
  }

  std::string SyncTable::Written(
    std::optional<std::uint32_t> place,
    std::size_t length
  ) const
  {
    std::string out;
    if (place) {
      Write(*place, length, out);
    } else {
      out = "nil";
    }
    out.resize(std::min(out.size(), length));
    return out;
  }

  void SyncTable::Write(
    std::uint32_t place,
    std::size_t length,
    std::string& out
  ) const
  {
    const SyncValue& value = values_[place];
    switch (value.tag) {
    case kTagNumber:
      out += std::format("{}", value.number);
      return;
    case kTagString:
      out += '"' + FromLatin1(value.text) + '"';
      return;
    case kTagBool:
      out += value.boolean ? "true" : "false";
      return;
    case kTagTableBegin: {
      out += '{';
      std::string_view between;
      for (std::uint32_t at = place + 1; at < value.end && out.size() < length;) {
        const std::uint32_t entry = values_[at].end;
        out += between;
        between = ", ";
        out += '[';
        Write(at, length, out);
        out += "] = ";
        Write(entry, length, out);
        at = values_[entry].end;
      }
      out += '}';
      return;
    }
    default:
      out += "nil";
    }
  }

  SyncDump::SyncDump(
    const fs::path& path
  )
    : name_(TextOf(path))
    , file_(path, std::ios::binary)
  {
    if (!file_) {
      throw Failure(std::format("{}: it cannot be read", name_));
    }
    left_ = fs::file_size(path);
  }

  bool SyncDump::Next()
  {
    if (left_ == 0) {
      return false;
    }
    std::uint32_t head[2]; // the beat and the size
    if (left_ < sizeof(head) || !file_.read(reinterpret_cast<char*>(head), sizeof(head))) {
      Fail("the file ends in the head of a beat");
    }
    left_ -= sizeof(head);
    if (head[1] > left_) {
      Fail(std::format("beat {} has {} bytes, and the file only {} more", head[0], head[1], left_));
    }
    if (head[0] <= beat_) {
      Fail(std::format("beat {} comes again", head[0]));
    }
    beat_ = head[0];
    bytes_.resize(head[1]);
    if (!file_.read(bytes_.data(), static_cast<std::streamsize>(bytes_.size()))) {
      Fail(std::format("beat {} cannot be read", beat_));
    }
    left_ -= head[1];
    ++beats_;
    read_ = false;
    return true;
  }

  bool SyncDump::Reach(
    long long beat
  )
  {
    while (beat_ < beat) {
      if (!Next()) {
        return false;
      }
    }
    return true;
  }

  const SyncTable& SyncDump::Table()
  {
    if (!read_) {
      try {
        table_.Read(bytes_);
      } catch (const Failure& why) {
        Fail(std::format("beat {}: {}", beat_, why.what()));
      }
      read_ = true;
    }
    return table_;
  }

  void SyncDump::Fail(
    const std::string& why
  ) const
  {
    throw Failure(std::format("{}, behind beat {}: {}", name_, beat_, why));
  }
} // namespace scfa::replays
