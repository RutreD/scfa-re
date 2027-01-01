// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/rule/sample/SampleModule.h"

#include "core/model/declaration-text/DeclarationText.h"

#include <algorithm>
#include <utility>

namespace architecture_guard
{
  SampleModule::SampleModule(
    std::string_view declaration
  )
  {
    std::vector<DeclarationLine> lines;
    for (int line = 1; !declaration.empty(); ++line) {
      const auto end = std::min(declaration.find('\n'), declaration.size());
      if (const auto text = WithoutComment(declaration.substr(0, end)); !text.empty()) {
        lines.push_back({text, line});
      }
      declaration.remove_prefix(std::min(end + 1, declaration.size()));
    }
    declaration_ = DeclarationFrom("sample/" + std::string(kDeclarationFile), lines);
  }

  SampleModule&& SampleModule::Add(
    const std::string_view path,
    const bool link,
    const bool read
  ) &&
  {
    files_.push_back({"sample/" + std::string(path), FileId{static_cast<std::uint32_t>(files_.size())}, link, read});
    return std::move(*this);
  }

  SampleModule&& SampleModule::File(
    const std::string_view path
  ) &&
  {
    return std::move(*this).Add(path, false, true);
  }

  SampleModule&& SampleModule::UnreadFile(
    const std::string_view path
  ) &&
  {
    return std::move(*this).Add(path, false, false);
  }

  SampleModule&& SampleModule::Link(
    const std::string_view path
  ) &&
  {
    return std::move(*this).Add(path, true, true);
  }

  Finding SampleModule::Refused(
    const int line,
    const std::string_view refusal,
    const std::string_view subject,
    const std::string_view object
  )
  {
    return RefusedIn(kDeclarationFile, line, refusal, subject, object);
  }

  Finding SampleModule::RefusedIn(
    const std::string_view path,
    const int line,
    const std::string_view refusal,
    const std::string_view subject,
    const std::string_view object
  )
  {
    return {"sample/" + std::string(path), line, {}, std::string(refusal), std::string(subject), std::string(object)};
  }

  ModuleEvidence SampleModule::Evidence(
    const std::span<const Word> words
  ) const
  {
    return EvidenceOf(declaration_, words, names_, facts_, files_);
  }
} // namespace architecture_guard
