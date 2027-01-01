// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "remote/net/Datagram.h"
#include "remote/net/GameLinks.h"

// Added in our engine implementation (issue #577): the multiplayer save vote of a game on a server. The server holds
// the only sim, so it runs the vote and saves; a player's game asks, answers and shows the server's state of the vote
// in the same panel a lockstep game's vote uses (docs/playing/MULTIPLAYER_SAVES.md).

namespace scfa::remote
{
  /**
   * What follows `ESeatMessage::SaveVote`.
   */
  enum class ESaveVoteKind : std::uint8_t
  {
    /**
     * Player to server: asks every active player to agree to a save.
     */
    Ask = 1,
    /**
     * Player to server: this player's answer, a byte (1 yes, 0 no).
     */
    Answer = 2,
    /**
     * Server to player: the vote as it stands now (`SSaveVoteState`).
     */
    State = 3,
  };

  /**
   * The vote's phase, as the save panel names it (`ScfaSave_State().phase`).
   */
  enum class ESaveVotePhase : std::uint8_t
  {
    Idle = 0,
    Voting = 1,
    Saving = 2,
    Saved = 3,
    Failed = 4,
  };

  /**
   * A voter's answer so far.
   */
  enum class ESaveVoteAnswer : std::uint8_t
  {
    Waiting = 0,
    No = 1,
    Yes = 2,
  };

  struct SSaveVoteVoter
  {
    std::int32_t uid = 0;
    std::string name;
    ESaveVoteAnswer answer = ESaveVoteAnswer::Waiting;

    [[nodiscard]] bool operator==(const SSaveVoteVoter&) const = default;
  };

  struct SSaveVoteState
  {
    std::uint32_t id = 0;
    ESaveVotePhase phase = ESaveVotePhase::Idle;
    std::uint32_t secondsLeft = 0;
    std::int32_t askerUid = 0;
    std::string asker;
    std::string text;
    std::string file; // the save's file name on the server, once saved
    std::vector<SSaveVoteVoter> voters;

    [[nodiscard]] bool operator==(const SSaveVoteState&) const = default;
  };

  inline constexpr std::size_t kMaxSaveVoteText = 512;
  inline constexpr std::size_t kMaxSaveVoters = 16;

  namespace save_vote_detail
  {
    inline void String(
      net::ByteWriter& writer,
      const std::string& text
    )
    {
      const std::size_t size = text.size() < kMaxSaveVoteText ? text.size() : kMaxSaveVoteText;
      writer.Varint(size);
      writer.Bytes(reinterpret_cast<const std::uint8_t*>(text.data()), size);
    }

    [[nodiscard]] inline bool String(
      net::ByteReader& reader,
      std::string& out
    )
    {
      const std::uint64_t size = reader.Varint();
      if (!reader.Ok() || size > kMaxSaveVoteText) {
        return false;
      }
      const std::uint8_t* const bytes = reader.Bytes(static_cast<std::size_t>(size));
      if (bytes == nullptr) {
        return false;
      }
      out.assign(reinterpret_cast<const char*>(bytes), static_cast<std::size_t>(size));
      return true;
    }

    [[nodiscard]] inline std::optional<ESaveVoteKind> Kind(
      const std::span<const std::uint8_t> message
    )
    {
      if (message.size() < 2u || message[0] != static_cast<std::uint8_t>(net::ESeatMessage::SaveVote)) {
        return std::nullopt;
      }
      if (
        message[1] < static_cast<std::uint8_t>(ESaveVoteKind::Ask) ||
        message[1] > static_cast<std::uint8_t>(ESaveVoteKind::State)
      ) {
        return std::nullopt;
      }
      return static_cast<ESaveVoteKind>(message[1]);
    }
  } // namespace save_vote_detail

  /**
   * The kind of a `SaveVote` message, or none when it isn't one.
   */
  [[nodiscard]] inline std::optional<ESaveVoteKind> SaveVoteKind(
    const std::span<const std::uint8_t> message
  )
  {
    return save_vote_detail::Kind(message);
  }

  [[nodiscard]] inline std::vector<std::uint8_t> EncodeSaveVoteAsk()
  {
    return {static_cast<std::uint8_t>(net::ESeatMessage::SaveVote), static_cast<std::uint8_t>(ESaveVoteKind::Ask)};
  }

  [[nodiscard]] inline std::vector<std::uint8_t> EncodeSaveVoteAnswer(
    const bool yes
  )
  {
    return {
      static_cast<std::uint8_t>(net::ESeatMessage::SaveVote),
      static_cast<std::uint8_t>(ESaveVoteKind::Answer),
      static_cast<std::uint8_t>(yes ? 1u : 0u)
    };
  }

  /**
   * The answer in an `Answer` message, or none when it isn't one.
   */
  [[nodiscard]] inline std::optional<bool> DecodeSaveVoteAnswer(
    const std::span<const std::uint8_t> message
  )
  {
    if (save_vote_detail::Kind(message) != ESaveVoteKind::Answer || message.size() != 3u || message[2] > 1u) {
      return std::nullopt;
    }
    return message[2] == 1u;
  }

  /**
   * `State`: varint id, phase byte, varint secondsLeft, varint (askerUid + 1), asker, text and file (each a varint size
   * and its bytes, at most kMaxSaveVoteText), varint voter count (at most kMaxSaveVoters).
   */
  [[nodiscard]] inline std::vector<std::uint8_t> EncodeSaveVoteState(
    const SSaveVoteState& state
  )
  {
    std::vector<std::uint8_t> message;
    net::ByteWriter writer(message);
    writer.Byte(static_cast<std::uint8_t>(net::ESeatMessage::SaveVote));
    writer.Byte(static_cast<std::uint8_t>(ESaveVoteKind::State));
    writer.Varint(state.id);
    writer.Byte(static_cast<std::uint8_t>(state.phase));
    writer.Varint(state.secondsLeft);
    writer.Varint(static_cast<std::uint64_t>(static_cast<std::int64_t>(state.askerUid) + 1));
    save_vote_detail::String(writer, state.asker);
    save_vote_detail::String(writer, state.text);
    save_vote_detail::String(writer, state.file);
    const std::size_t count = state.voters.size() < kMaxSaveVoters ? state.voters.size() : kMaxSaveVoters;
    writer.Varint(count);
    for (std::size_t i = 0; i < count; ++i) {
      writer.Varint(static_cast<std::uint64_t>(static_cast<std::int64_t>(state.voters[i].uid) + 1));
      save_vote_detail::String(writer, state.voters[i].name);
      writer.Byte(static_cast<std::uint8_t>(state.voters[i].answer));
    }
    return message;
  }

  [[nodiscard]] inline std::optional<SSaveVoteState> DecodeSaveVoteState(
    const std::span<const std::uint8_t> message
  )
  {
    if (save_vote_detail::Kind(message) != ESaveVoteKind::State) {
      return std::nullopt;
    }
    net::ByteReader reader(message.data() + 2, message.size() - 2u);
    SSaveVoteState state;
    const std::uint64_t id = reader.Varint();
    const std::uint8_t phase = reader.Byte();
    const std::uint64_t secondsLeft = reader.Varint();
    const std::uint64_t asker = reader.Varint();
    if (
      !reader.Ok() || id > 0xFFFFFFFFull || phase > static_cast<std::uint8_t>(ESaveVotePhase::Failed) ||
      secondsLeft > 0xFFFFFFFFull || asker > 0x80000000ull
    ) {
      return std::nullopt;
    }
    state.id = static_cast<std::uint32_t>(id);
    state.phase = static_cast<ESaveVotePhase>(phase);
    state.secondsLeft = static_cast<std::uint32_t>(secondsLeft);
    state.askerUid = static_cast<std::int32_t>(static_cast<std::int64_t>(asker) - 1);
    if (
      !save_vote_detail::String(reader, state.asker) || !save_vote_detail::String(reader, state.text) ||
      !save_vote_detail::String(reader, state.file)
    ) {
      return std::nullopt;
    }
    const std::uint64_t count = reader.Varint();
    if (!reader.Ok() || count > kMaxSaveVoters) {
      return std::nullopt;
    }
    for (std::uint64_t i = 0; i < count; ++i) {
      SSaveVoteVoter voter;
      const std::uint64_t uid = reader.Varint();
      if (!reader.Ok() || uid > 0x80000000ull || !save_vote_detail::String(reader, voter.name)) {
        return std::nullopt;
      }
      const std::uint8_t answer = reader.Byte();
      if (!reader.Ok() || answer > static_cast<std::uint8_t>(ESaveVoteAnswer::Yes)) {
        return std::nullopt;
      }
      voter.uid = static_cast<std::int32_t>(static_cast<std::int64_t>(uid) - 1);
      voter.answer = static_cast<ESaveVoteAnswer>(answer);
      state.voters.push_back(std::move(voter));
    }
    if (!reader.AtEnd()) {
      return std::nullopt;
    }
    return state;
  }
} // namespace scfa::remote
