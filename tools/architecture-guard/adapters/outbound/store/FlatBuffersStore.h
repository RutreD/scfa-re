// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Keeps facts in the FlatBuffers format of KeptFacts.fbs, which only the program that wrote them reads, and reads them
// in place: a text of them is never copied.
#pragma once

#include "adapters/outbound/store/StoredBytes.h"
#include "application/ports/outbound/FactStore.h"

#include <memory>
#include <string>

namespace architecture_guard
{
  class FlatBuffersStore final : public FactStore
  {
  public:
    /**
     * Reads `place` whole and verifies all of it. Bytes that are missing, damaged, of another version of the schema or
     * of another program hold nothing: every file is read again then.
     * @param program The state of the program: another one may read other facts from the same text.
     */
    FlatBuffersStore(StoredBytes& place, std::string program);

    /**
     * Looks whether each fact that is kept fits a table of `facts`; if one does not, the session gives none.
     */
    std::unique_ptr<FactSession> Open(NamePool& names, FactShelf& facts) override;
    void Keep(std::span<const KeptFile> files, const NamePool& names, const FactShelf& facts) override;

  private:
    StoredBytes& place_;
    std::string program_;
    AlignedBytes kept_; ///< Empty: nothing is kept.
  };
} // namespace architecture_guard
