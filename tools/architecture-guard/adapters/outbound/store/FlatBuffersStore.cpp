// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/store/FlatBuffersStore.h"

#include "core/facts/table/FactTable.h"
#include "core/model/names/NamePool.h"

#include <KeptFacts_generated.h>
#include <algorithm>
#include <bit>
#include <flatbuffers/flatbuffers.h>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace architecture_guard
{
  namespace
  {
    static_assert(std::endian::native == std::endian::little, "the cells are read where they lie in the file");

    constexpr std::size_t kDigestSize = sizeof(std::uint64_t);

    std::string_view TextOf(
      const flatbuffers::String& text
    )
    {
      return {text.c_str(), text.size()};
    }

    /**
     * One number for all of `bytes`, each changed byte gives another. This is FNV-1a over 64 bits.
     */
    std::uint64_t DigestOf(
      const std::span<const std::uint8_t> bytes,
      const std::size_t own ///< Where the digest itself lies. Its bytes count as zeros.
    )
    {
      std::uint64_t digest = 0xcbf29ce484222325;
      for (std::size_t at = 0; at < bytes.size(); ++at) {
        const bool isDigest = at >= own && at - own < kDigestSize;
        digest = (digest ^ (isDigest ? 0 : bytes[at])) * 0x100000001b3;
      }
      return digest;
    }

    /**
     * Where the digest lies in `buffer`, which holds kept facts. Null when it has none.
     */
    std::uint8_t* DigestIn(
      std::uint8_t* const buffer
    )
    {
      return flatbuffers::GetMutableRoot<flatbuffers::Table>(buffer)->GetAddressOf(kept::KeptFacts::VT_DIGEST);
    }

    /**
     * Whether `bytes` are kept facts, whole and as `program` wrote them.
     */
    bool IsWhole(
      const std::span<std::uint8_t> bytes,
      const std::string_view program
    )
    {
      flatbuffers::Verifier::Options options;
      options.max_tables = static_cast<flatbuffers::uoffset_t>(bytes.size()); // no table is smaller than a byte
      flatbuffers::Verifier verifier(bytes.data(), bytes.size(), options);
      if (!kept::VerifyKeptFactsBuffer(verifier)) {
        return false;
      }
      const auto* const digest = DigestIn(bytes.data());
      return digest != nullptr &&
        DigestOf(bytes, static_cast<std::size_t>(digest - bytes.data())) ==
        flatbuffers::ReadScalar<std::uint64_t>(digest) &&
        TextOf(*kept::GetKeptFacts(bytes.data())->program()) == program;
    }

    std::span<const FactCell> CellsOf(
      const kept::Rows& rows
    )
    {
      return {rows.cells()->data(), rows.cells()->size()};
    }

    /**
     * Its names are for the pool of its check, each one referred to when the first fact asks for it.
     */
    class Session final : public FactSession, private CountedNames
    {
    public:
      /**
       * @param kept Null when nothing is kept.
       */
      Session(
        const kept::KeptFacts* const kept,
        NamePool& names,
        const FactShelf& facts
      )
        : kept_(kept)
        , names_(names)
      {
        if (kept_ != nullptr && !FitsOn(facts)) {
          kept_ = nullptr;
        }
      }

      bool Recall(
        const KeptFile& file
      ) override
      {
        const auto* const known = kept_ == nullptr ? nullptr : kept_->files()->LookupByKey(file.path.c_str());
        if (known == nullptr || TextOf(*known->state()) != file.state) {
          return false;
        }
        for (const auto* rows : *known->rows()) {
          tables_[rows->kind()]->Take(file.id, CellsOf(*rows), *this);
        }
        return true;
      }

    private:
      Name Named(
        const FactCell number
      ) override
      {
        auto& known = named_[number];
        if (known < 0) {
          known = static_cast<std::int64_t>(names_.Refer(TextOf(*kept_->names()->Get(number))));
        }
        return Name{static_cast<std::uint32_t>(known)};
      }

      /**
       * Leads each kept kind to its table. Without a table for one, or with a fact that does not fit, false.
       */
      bool FitsOn(
        const FactShelf& facts
      )
      {
        for (const auto* kind : *kept_->kinds()) {
          for (std::size_t at = 0; at < facts.Kinds(); ++at) {
            if (facts.At(at).Kind() == TextOf(*kind)) {
              tables_.push_back(&facts.At(at));
              break;
            }
          }
        }
        named_.assign(kept_->names()->size(), -1);
        return tables_.size() == kept_->kinds()->size() &&
          std::ranges::all_of(*kept_->files(), [&](const kept::File* file) {
          return std::ranges::all_of(*file->rows(), [&](const kept::Rows* rows) {
            return rows->kind() < tables_.size() && tables_[rows->kind()]->Fits(CellsOf(*rows), named_.size());
          });
        });
      }

      const kept::KeptFacts* kept_;
      NamePool& names_;
      std::vector<AnyFactTable*> tables_; ///< Of each kept kind.
      std::vector<std::int64_t> named_; ///< Of each kept name its number in the pool, or -1 before a fact asked for it.
    };

    flatbuffers::DetachedBuffer BufferOf(
      const std::span<const KeptFile> files,
      const NamePool& names,
      const FactShelf& facts,
      const std::string_view program
    )
    {
      flatbuffers::FlatBufferBuilder builder;
      std::vector<flatbuffers::Offset<kept::File>> keptFiles;
      std::vector<flatbuffers::Offset<kept::Rows>> rows;
      std::vector<FactCell> cells;
      for (const auto& file : files) {
        rows.clear();
        for (std::size_t kind = 0; kind < facts.Kinds(); ++kind) {
          cells.clear();
          facts.At(kind).Write(file.id, cells);
          if (!cells.empty()) {
            rows.push_back(kept::CreateRows(builder, static_cast<std::uint16_t>(kind), builder.CreateVector(cells)));
          }
        }
        const auto path = builder.CreateString(file.path);
        const auto state = builder.CreateString(file.state);
        keptFiles.push_back(kept::CreateFile(builder, path, state, builder.CreateVector(rows)));
      }
      const auto kinds =
        builder.CreateVector<flatbuffers::Offset<flatbuffers::String>>(facts.Kinds(), [&](const std::size_t kind) {
        return builder.CreateString(facts.At(kind).Kind());
      });
      const auto texts =
        builder.CreateVector<flatbuffers::Offset<flatbuffers::String>>(names.Size(), [&](const std::size_t name) {
        return builder.CreateString(names.Spelled(Name{static_cast<std::uint32_t>(name)}));
      });
      const auto sorted = builder.CreateVectorOfSortedTables(&keptFiles);
      kept::FinishKeptFactsBuffer(
        builder, kept::CreateKeptFacts(builder, 0, builder.CreateString(program), kinds, texts, sorted)
      );
      auto buffer = builder.Release();
      auto* const digest = DigestIn(buffer.data());
      const auto own = static_cast<std::size_t>(digest - buffer.data());
      flatbuffers::WriteScalar(digest, DigestOf({buffer.data(), buffer.size()}, own));
      return buffer;
    }
  } // namespace

  FlatBuffersStore::FlatBuffersStore(
    StoredBytes& place,
    std::string program
  )
    : place_(place)
    , program_(std::move(program))
    , kept_(place.Read(flatbuffers::Verifier::Options{}.max_size - 1))
  {
    if (const auto bytes = kept_.All(); bytes.empty() || !IsWhole(bytes, program_)) {
      kept_ = AlignedBytes{};
    }
  }

  std::unique_ptr<FactSession> FlatBuffersStore::Open(
    NamePool& names,
    FactShelf& facts
  )
  {
    const auto bytes = kept_.All();
    return std::make_unique<Session>(bytes.empty() ? nullptr : kept::GetKeptFacts(bytes.data()), names, facts);
  }

  void FlatBuffersStore::Keep(
    const std::span<const KeptFile> files,
    const NamePool& names,
    const FactShelf& facts
  )
  {
    const auto buffer = BufferOf(files, names, facts, program_);
    place_.Write({buffer.data(), buffer.size()});
  }
} // namespace architecture_guard
