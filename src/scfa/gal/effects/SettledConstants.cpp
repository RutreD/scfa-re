// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "SettledConstants.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <utility>

namespace scfa::gal::effects
{
  namespace
  {
    constexpr std::uint32_t kFloatOne = std::bit_cast<std::uint32_t>(1.0f);
    constexpr char kKept[] = "_settled";

    [[nodiscard]] bool IsWord(
      const char letter
    ) noexcept
    {
      return std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '_';
    }

    [[nodiscard]] bool IsSpace(
      const char letter
    ) noexcept
    {
      return std::isspace(static_cast<unsigned char>(letter)) != 0;
    }

    /**
     * The text with its comments blanked, every other character in its place.
     */
    [[nodiscard]] std::string WithoutComments(
      const std::string_view hlsl
    )
    {
      std::string text(hlsl);
      for (std::size_t at = 0U; at + 1U < text.size();) {
        if (text[at] != '/' || (text[at + 1U] != '/' && text[at + 1U] != '*')) {
          ++at;
          continue;
        }
        const bool line = text[at + 1U] == '/';
        std::size_t end = text.find(line ? "\n" : "*/", at + 2U);
        end = (end == std::string::npos) ? text.size() : end + (line ? 0U : 2U);
        for (; at < end; ++at) {
          text[at] = (text[at] == '\n') ? '\n' : ' ';
        }
      }
      return text;
    }

    /**
     * How a component's bits are written.
     */
    [[nodiscard]] std::string Literal(
      const ConstantVector::Kind kind,
      const std::uint32_t bits
    )
    {
      if (kind == ConstantVector::Kind::Bool) {
        return bits != 0U ? "true" : "false";
      }
      if (kind == ConstantVector::Kind::Float) {
        if (bits == 0U || bits == kFloatOne) {
          return bits == 0U ? "0.0" : "1.0";
        }
        char text[32]{};
        std::snprintf(text, sizeof(text), "asfloat(0x%08Xu)", bits);
        return text;
      }
      return kind == ConstantVector::Kind::Int ? std::to_string(std::bit_cast<std::int32_t>(bits))
                                               : std::to_string(bits) + 'u';
    }

    struct Declaration
    {
      std::size_t type = 0; // where its type begins and ends
      std::size_t typeEnd = 0;
      std::size_t end = 0; // past its semicolon
    };

    /**
     * Where a buffer's braces open and close; the whole text without a buffer.
     */
    [[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>> Scope(
      const std::string& text,
      const std::string_view buffer
    )
    {
      if (buffer.empty()) {
        return std::pair{std::size_t{0}, text.size()};
      }
      for (std::size_t at = text.find("cbuffer"); at != std::string::npos; at = text.find("cbuffer", at + 1U)) {
        std::size_t name = at + 7U;
        while (name < text.size() && IsSpace(text[name])) {
          ++name;
        }
        if (text.compare(name, buffer.size(), buffer) != 0 || IsWord(text[name + buffer.size()])) {
          continue;
        }
        const std::size_t open = text.find('{', name);
        const std::size_t close = (open != std::string::npos) ? text.find('}', open) : open;
        if (close == std::string::npos) {
          return std::nullopt;
        }
        return std::pair{open + 1U, close};
      }
      return std::nullopt;
    }

    /**
     * The declarations of `name` at the scope's own level: more than one when the preprocessor picks between them.
     */
    [[nodiscard]] std::vector<Declaration> FindDeclarations(
      const std::string& text,
      const std::vector<std::uint16_t>& depth,
      const std::pair<std::size_t, std::size_t> scope,
      const std::string& name
    )
    {
      std::vector<Declaration> found;
      const std::uint16_t level = (scope.first < depth.size()) ? depth[scope.first] : std::uint16_t{0};
      for (std::size_t at = text.find(name, scope.first); at != std::string::npos && at < scope.second;
           at = text.find(name, at + 1U)) {
        const std::size_t after = at + name.size();
        if (depth[at] != level || at == 0U || !IsSpace(text[at - 1U]) || (after < text.size() && IsWord(text[after]))) {
          continue;
        }
        std::size_t next = after;
        while (next < text.size() && IsSpace(text[next])) {
          ++next;
        }
        // An array, a function or one of several names in a declaration stays as it is.
        if (next >= text.size() || (text[next] != ';' && text[next] != ':' && text[next] != '=')) {
          continue;
        }
        const std::size_t end = text.find(';', next);
        Declaration declaration;
        declaration.typeEnd = at;
        while (declaration.typeEnd > 0U && IsSpace(text[declaration.typeEnd - 1U])) {
          --declaration.typeEnd;
        }
        declaration.type = declaration.typeEnd;
        while (declaration.type > 0U && IsWord(text[declaration.type - 1U])) {
          --declaration.type;
        }
        if (end == std::string::npos || declaration.type == declaration.typeEnd) {
          continue;
        }
        declaration.end = end + 1U;
        found.push_back(declaration);
      }
      return found;
    }
  } // namespace

  std::string WriteSettled(
    const std::string_view hlsl,
    const std::string_view buffer,
    const std::span<const ConstantVector> vectors,
    const std::span<const SettledScalar> settled
  )
  {
    const std::string text = WithoutComments(hlsl);
    const std::optional<std::pair<std::size_t, std::size_t>> scope = Scope(text, buffer);
    if (!scope.has_value()) {
      return {};
    }
    std::vector<std::uint16_t> depth(text.size());
    std::uint16_t open = 0U;
    for (std::size_t at = 0U; at < text.size(); ++at) {
      open = static_cast<std::uint16_t>(open - ((text[at] == '}' && open != 0U) ? 1 : 0));
      depth[at] = open;
      open = static_cast<std::uint16_t>(open + ((text[at] == '{' || text[at] == '(') ? 1 : 0));
      open = static_cast<std::uint16_t>(open - ((text[at] == ')' && open != 0U) ? 1 : 0));
    }

    struct Change
    {
      std::size_t at = 0;
      std::size_t end = 0;
      std::string text;
    };
    std::vector<Change> changes;
    std::string globals; // of a buffer's constants, written behind it
    for (std::uint32_t index = 0U; index < vectors.size(); ++index) {
      const ConstantVector& vector = vectors[index];
      std::array<std::string, 4> parts;
      bool any = false;
      for (const SettledScalar& scalar : settled) {
        if (scalar.vector == index && scalar.column < parts.size()) {
          parts[scalar.column] = Literal(vector.kind, scalar.bits);
          any = true;
        }
      }
      if (!any || vector.columns == 0U || vector.columns > parts.size()) {
        continue;
      }
      const std::vector<Declaration> declarations = FindDeclarations(text, depth, *scope, vector.name);
      for (const Declaration& declaration : declarations) {
        const std::string type = text.substr(declaration.type, declaration.typeEnd - declaration.type);
        std::string value;
        for (std::uint32_t column = 0U; column < vector.columns; ++column) {
          const std::string own =
            vector.name + kKept + (vector.columns > 1U ? std::string(1U, '.') + "xyzw"[column] : std::string());
          value += (column != 0U ? ", " : "") + (parts[column].empty() ? own : parts[column]);
        }
        const std::string global =
          "static " + type + ' ' + vector.name + " = " + (vector.columns > 1U ? type + '(' + value + ')' : value) + ';';
        // Without its initial value, which the engine sets, and on one line, so that messages keep their line numbers.
        std::string kept = type + ' ' + vector.name + kKept + ';';
        if (buffer.empty()) {
          kept += ' ' + global;
        } else if (&declaration == &declarations.front()) {
          globals += ' ' + global;
        }
        kept.append(
          static_cast<std::size_t>(std::count(
            text.begin() + static_cast<std::ptrdiff_t>(declaration.type),
            text.begin() + static_cast<std::ptrdiff_t>(declaration.end),
            '\n'
          )),
          '\n'
        );
        changes.push_back({declaration.type, declaration.end, std::move(kept)});
      }
    }
    if (changes.empty()) {
      return {};
    }
    if (!globals.empty()) {
      changes.push_back({scope->second + 1U, scope->second + 1U, std::move(globals)});
      // A cbuffer may close with a semicolon, which has to stay next to its brace.
      Change& last = changes.back();
      std::size_t next = last.at;
      while (next < text.size() && IsSpace(text[next])) {
        ++next;
      }
      if (next < text.size() && text[next] == ';') {
        last.at = last.end = next + 1U;
      }
    }
    std::ranges::sort(changes, {}, &Change::at);
    std::string written;
    written.reserve(hlsl.size() + changes.size() * 96U);
    std::size_t from = 0U;
    for (const Change& change : changes) {
      written.append(hlsl.substr(from, change.at - from));
      written += change.text;
      from = change.end;
    }
    written.append(hlsl.substr(from));
    return written;
  }

  void SettledChoice::SetVectors(
    std::vector<ConstantVector> vectors
  )
  {
    mVectors = std::move(vectors);
  }

  void SettledChoice::Watch(
    const std::span<const std::uint8_t> constants
  )
  {
    mWatched.clear();
    for (std::uint32_t index = 0U; index < mVectors->size(); ++index) {
      const ConstantVector& vector = (*mVectors)[index];
      for (std::uint32_t column = 0U; column < vector.columns; ++column) {
        SettledScalar scalar{index, column, vector.offset / 4U + column, 0U};
        if ((scalar.word + 1U) * 4U > constants.size()) {
          continue;
        }
        std::memcpy(&scalar.bits, constants.data() + scalar.word * 4U, sizeof(scalar.bits));
        const std::uint32_t one = vector.kind == ConstantVector::Kind::Float ? kFloatOne : 1U;
        if (scalar.bits == 0U || scalar.bits == one) {
          mWatched.push_back(scalar);
        }
      }
    }
  }

  int SettledChoice::Look(
    const std::span<const std::uint8_t> constants,
    const std::uint64_t frame
  )
  {
    if (!mVectors.has_value() || mVectors->empty()) {
      return -1;
    }
    const auto holds = [&](const SettledScalar& scalar) {
      return (scalar.word + 1U) * 4U <= constants.size() &&
        std::memcmp(constants.data() + scalar.word * 4U, &scalar.bits, sizeof(scalar.bits)) == 0;
    };
    int best = -1;
    for (const std::size_t index : mOrder) {
      if (mVersions[index].finished && std::ranges::all_of(mVersions[index].scalars, holds)) {
        best = static_cast<int>(index);
        break;
      }
    }
    if (mVersions.size() >= kMostVersions || (mFrames == 0U && frame < mNextWatch)) {
      return best;
    }
    if (mFrames == 0U) {
      Watch(constants);
      mWatchedFor = best;
      mWatchedFrom = frame;
      mLastFrame = frame;
      mFrames = 1U;
      return best;
    }
    if (best < 0 && mWatchedFor >= 0 && !mTriedUnfitted) {
      Watch(constants); // a draw no version fits goes before a better version for one that has its own
      mWatchedFor = best;
      mWatchedFrom = frame;
      mLastFrame = frame;
      mFrames = 1U;
      return best;
    }
    if (best != mWatchedFor) {
      if (frame - mWatchedFrom > kFramesToGiveUp) {
        mFrames = 0U;
      }
      return best;
    }
    std::erase_if(mWatched, [&](const SettledScalar& scalar) {
      return !holds(scalar);
    });
    if (frame != mLastFrame) {
      mLastFrame = frame;
      ++mFrames;
    }
    if (mFrames < kFramesToSettle) {
      return best;
    }
    mFrames = 0U;
    mNextWatch = frame + kFramesBetween;
    mTriedUnfitted = false;
    const std::size_t least =
      best < 0 ? kFewestScalars : mVersions[static_cast<std::size_t>(best)].scalars.size() + kWorthAnother;
    const bool known = std::ranges::any_of(mVersions, [&](const Version& version) {
      return version.scalars == mWatched;
    });
    if (mWatched.size() < least || known) {
      mTriedUnfitted = best < 0; // such draws may never settle, so the next look is for the others
      return best;
    }
    mDue = static_cast<int>(mVersions.size());
    mOrder.push_back(mVersions.size());
    mVersions.push_back({std::exchange(mWatched, {}), false});
    std::ranges::stable_sort(mOrder, [&](const std::size_t left, const std::size_t right) {
      return mVersions[left].scalars.size() > mVersions[right].scalars.size();
    });
    return best;
  }
} // namespace scfa::gal::effects
