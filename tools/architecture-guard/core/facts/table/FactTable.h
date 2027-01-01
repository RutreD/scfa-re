// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The facts of one kind, file after file, and the shelf that holds one table for each kind.
//
// A kind of facts is a struct of names, whole numbers and yes-or-no with its own name (`kKind`) and `Fields()`. The
// table, the shelf and the store need nothing else to know about it, so a new kind changes none of them.
// https://github.com/Draiget/scfa-re/blob/master/docs/development/architecture-guard/GROWTH.md#a-kind-of-check-with-its-language-facts-and-word
#pragma once

#include "core/model/names/NamePool.h"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace architecture_guard
{
  enum class FileId : std::uint32_t
  {
  };

  /**
   * A piece of a fact as a number, for a store: a name's number, yes or no, or up to 32 bits of a whole number.
   */
  using FactCell = std::uint32_t;

  /**
   * What a table can write as numbers and read again as it was: names, whole numbers of any width, and yes-or-no.
   */
  template <class Field>
  concept IsFieldOfAFact = std::same_as<Field, Name> || std::same_as<Field, bool> ||
    (std::integral<Field> && std::in_range<Field>(0) && sizeof(Field) <= sizeof(std::uint64_t));

  /**
   * The names that the cells of a store count.
   */
  class CountedNames
  {
  public:
    virtual ~CountedNames() = default;
    /**
     * @param number Of a cell that fits.
     */
    virtual Name Named(FactCell number) = 0;
  };

  class AnyFactTable
  {
  public:
    virtual ~AnyFactTable() = default;
    virtual std::string_view Kind() const = 0;
    /**
     * Adds the facts of `file` to `cells`, one behind another. Its names are the numbers that their pool gave them.
     */
    virtual void Write(FileId file, std::vector<FactCell>& cells) const = 0;
    /**
     * Whether `cells` are whole facts of this kind, when there are `names` names to count.
     */
    virtual bool Fits(std::span<const FactCell> cells, std::size_t names) const = 0;
    /**
     * Adds the facts that `cells` are. They fit.
     */
    virtual void Take(FileId file, std::span<const FactCell> cells, CountedNames& names) = 0;
  };

  template <class Fact>
  class FactTable final : public AnyFactTable
  {
  public:
    std::string_view Kind() const override
    {
      return Fact::kKind;
    }

    void Add(
      const FileId file,
      const Fact& fact
    )
    {
      const auto at = static_cast<std::size_t>(file);
      if (at >= ranges_.size()) {
        ranges_.resize(at + 1);
      }
      auto& range = ranges_[at];
      if (range.end != facts_.size()) { // another file came between: this one's facts move behind it
        const auto begin = facts_.size();
        for (auto from = range.begin; from < range.end; ++from) {
          facts_.push_back(Fact(facts_[from]));
        }
        range = {begin, facts_.size()};
      }
      facts_.push_back(fact);
      range.end = facts_.size();
    }

    std::span<const Fact> Of(
      const FileId file
    ) const
    {
      const auto at = static_cast<std::size_t>(file);
      return at < ranges_.size()
        ? std::span<const Fact>(facts_).subspan(ranges_[at].begin, ranges_[at].end - ranges_[at].begin)
        : std::span<const Fact>{};
    }

    void Write(
      const FileId file,
      std::vector<FactCell>& cells
    ) const override
    {
      for (Fact fact : Of(file)) {
        std::apply([&](const auto&... field) {
          (WriteOne(field, cells), ...);
        }, fact.Fields());
      }
    }

    bool Fits(
      std::span<const FactCell> cells,
      const std::size_t names
    ) const override
    {
      if (cells.size() % kWidth != 0) {
        return false;
      }
      Fact fact{};
      auto fields = fact.Fields();
      for (; !cells.empty(); cells = cells.subspan(kWidth)) {
        auto rest = cells;
        const bool fits = std::apply([&](const auto&... field) {
          return (FitsOne(field, rest, names) && ...);
        }, fields);
        if (!fits) {
          return false;
        }
      }
      return true;
    }

    void Take(
      const FileId file,
      std::span<const FactCell> cells,
      CountedNames& names
    ) override
    {
      while (!cells.empty()) {
        Fact fact{};
        std::apply([&](auto&... field) {
          (TakeOne(field, cells, names), ...);
        }, fact.Fields());
        Add(file, fact);
      }
    }

  private:
    struct Range
    {
      std::size_t begin = 0;
      std::size_t end = 0;
    };

    template <IsFieldOfAFact Field>
    static constexpr std::size_t kCells = sizeof(Field) > sizeof(FactCell) ? 2 : 1;

    template <class... Field>
    static constexpr std::size_t WidthOf(
      std::type_identity<std::tuple<Field&...>>
    )
    {
      return (kCells<Field> + ...);
    }

    static constexpr std::size_t kWidth =
      WidthOf(std::type_identity<decltype(std::declval<Fact&>().Fields())>{}); ///< Cells of one fact.

    template <IsFieldOfAFact Field>
    static void WriteOne(
      const Field field,
      std::vector<FactCell>& cells
    )
    {
      cells.push_back(static_cast<FactCell>(field));
      if constexpr (kCells<Field> == 2) {
        cells.push_back(static_cast<FactCell>(static_cast<std::uint64_t>(field) >> 32));
      }
    }

    /**
     * The number in the first cells of `rest`, which it takes away.
     */
    template <IsFieldOfAFact Field>
    static auto Number(
      std::span<const FactCell>& rest
    )
    {
      const auto low = rest[0];
      if constexpr (kCells<Field> == 2) {
        const auto high = rest[1];
        rest = rest.subspan(2);
        return static_cast<Field>(std::uint64_t{high} << 32 | low);
      } else {
        rest = rest.subspan(1);
        if constexpr (std::signed_integral<Field>) {
          return static_cast<std::int32_t>(low);
        } else {
          return low;
        }
      }
    }

    template <IsFieldOfAFact Field>
    static bool FitsOne(
      const Field&,
      std::span<const FactCell>& rest,
      const std::size_t names
    )
    {
      const auto number = Number<Field>(rest);
      if constexpr (std::same_as<Field, Name>) {
        return number < names;
      } else if constexpr (std::same_as<Field, bool>) {
        return number <= 1;
      } else {
        return std::in_range<Field>(number);
      }
    }

    template <IsFieldOfAFact Field>
    static void TakeOne(
      Field& field,
      std::span<const FactCell>& rest,
      CountedNames& names
    )
    {
      if constexpr (std::same_as<Field, Name>) {
        field = names.Named(Number<Field>(rest));
      } else {
        field = static_cast<Field>(Number<Field>(rest));
      }
    }

    std::vector<Fact> facts_;
    std::vector<Range> ranges_; ///< Of each file.
  };

  class FactShelf
  {
  public:
    /**
     * The table of a kind, made when it is asked for first.
     */
    template <class Fact>
    FactTable<Fact>& Table()
    {
      if (auto* const known = Find<Fact>()) {
        return *known;
      }
      auto made = std::make_unique<FactTable<Fact>>();
      auto& table = *made;
      tables_.push_back(std::move(made));
      return table;
    }

    template <class Fact>
    std::span<const Fact> Of(
      const FileId file
    ) const
    {
      const auto* const table = Find<Fact>();
      return table ? table->Of(file) : std::span<const Fact>{};
    }

    std::size_t Kinds() const
    {
      return tables_.size();
    }

    AnyFactTable& At(
      const std::size_t kind
    ) const
    {
      return *tables_[kind];
    }

  private:
    /**
     * By the name of the kind, as a store finds it. Two structs with one name end the run, whichever is asked for.
     */
    template <class Fact>
    FactTable<Fact>* Find() const
    {
      for (const auto& table : tables_) {
        if (table->Kind() == Fact::kKind) {
          auto* const known = dynamic_cast<FactTable<Fact>*>(table.get());
          if (known == nullptr) {
            throw std::logic_error("two kinds of facts are called " + std::string(Fact::kKind));
          }
          return known;
        }
      }
      return nullptr;
    }

    std::vector<std::unique_ptr<AnyFactTable>> tables_;
  };
} // namespace architecture_guard
