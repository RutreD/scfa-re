// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "online/FafSocial.h"

namespace scfa::online
{
  void FafSocial::Read(
    const JsonNode& message
  )
  {
    const auto read = [&](const char* const key, std::set<std::string>& into) {
      const JsonNode* const ids = message.Get(key);
      if (ids == nullptr || ids->kind != JsonNode::Kind::Array) {
        return;
      }
      into.clear();
      for (const JsonNode& id : ids->items) {
        if (id.kind == JsonNode::Kind::Number || id.kind == JsonNode::Kind::String) {
          into.insert(id.text);
        }
      }
    };
    read("friends", mFriends);
    read("foes", mFoes);
    ++mRevision;
  }

  void FafSocial::SetFriend(
    const std::string& id,
    const bool on
  )
  {
    if (on) {
      mFriends.insert(id);
      mFoes.erase(id);
    } else {
      mFriends.erase(id);
    }
    ++mRevision;
  }

  void FafSocial::SetFoe(
    const std::string& id,
    const bool on
  )
  {
    if (on) {
      mFoes.insert(id);
      mFriends.erase(id);
    } else {
      mFoes.erase(id);
    }
    ++mRevision;
  }
} // namespace scfa::online
