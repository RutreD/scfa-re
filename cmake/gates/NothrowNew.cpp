// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "NothrowNew.h"

#include <regex>

namespace scfa::gates::nothrow_new
{
  namespace
  {
    std::optional<std::string> Refuses(
      std::string_view line
    )
    {
      const std::string_view code = line.substr(0, line.find("//"));
      if (code.contains("bad_alloc")) {
        static const std::regex thrown(
          R"(\bthrow\s+(::)?(std\s*::\s*)?bad_alloc\b|\bmake_exception_ptr\b.*\bbad_alloc\b)"
        );
        if (std::regex_search(code.begin(), code.end(), thrown)) {
          return "refuses memory past the rule of src/scfa/core/memory/MemoryRefusal.h, so a handler can go on without "
                 "it; write scfa::MemoryRefused::Throw(bytes)";
        }
      }
      if (!code.contains("nothrow")) {
        return std::nullopt; // most lines, and a regex is slow to say so
      }
      static const std::regex name(R"(\bnothrow(_t)?\b)"); // is_nothrow_... is one word
      if (!std::regex_search(code.begin(), code.end(), name)) {
        return std::nullopt;
      }
      return "takes a null pointer for memory that the system refused; write plain new, NewObjectRef "
             "(src/scfa/core/reflection/NewObjectRef.h) or AskForRefusable (src/scfa/core/memory/MemoryRefusal.h)";
    }
  } // namespace

  const source::LineRule& Rule()
  {
    static const source::LineRule rule{
      .folders = {"src"},
      .covers =
        [](std::string_view path) {
      return path.starts_with("src/") && path != "src/scfa/core/utils/Global.cpp" &&
        source::EndsWithOneOf(path, {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl"});
    },
      .refuses = Refuses,
      .planted = "auto* const loader = new (std::nothrow) Loader();",
    };
    return rule;
  }
} // namespace scfa::gates::nothrow_new
