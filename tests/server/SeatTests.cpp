// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation, dedicated server: a player's seat (remote/ServerClient.h)
// with a real client manager: it keeps up with the server's beats whatever its player does, takes
// only what a player may send, and ends as a lockstep ejection ends.
//
// Build: cmake --build --preset linux-clang-x64-release-plain --target scfa_seat_tests
// Run:   build/linux-clang-x64-release-plain/scfa_seat_tests   (exit code = failures)

#include <cstdint>
#include <cstdio>
#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "scfa/core/streams/BinaryReader.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/net/CMessage.h"
#include "moho/net/CMessageStream.h"
#include "moho/net/EClientMsg.h"
#include "moho/net/ECmdStreamOp.h"
#include "moho/net/IMessageReceiver.h"
#include "moho/net/LaunchInfoBuilder.h"
#include "moho/net/MatchLobbyMsg.h"
#include "moho/sim/SimKeyframe.h"
#include "netlink/EngineLinks.h"
#include "remote/FocusAndCameras.h"
#include "remote/SpeedLimit.h"
#include "remote/CarriedSeat.h"
#include "remote/SecondHostRule.h"
#include "remote/ServerGameEnd.h"
#include "remote/ContentCheck.h"
#include "remote/ServerClient.h"
#include "remote/client/HostChecks.h"
#include "remote/client/ServerRelayConnector.h"
#include "remote/client/ViewMerge.h"
#include "remote/ViewCheck.h"
#include "remote/ViewIdMap.h"
#include "remote/net/Datagram.h"
#include "remote/net/GameLinks.h"
#include "remote/net/Handshake.h"
#include "remote/net/RoomSignals.h"
#include "remote/net/UdpSocket.h"
#include "remote/wire/BitStream.h"
#include "remote/wire/EntityFrame.h"
#include "remote/wire/Quantize.h"
#include "server/LinkSpeed.h"
#include "server/RoomSignaller.h"
#include "server/RoomRelay.h"
#include "server/RoomScriptData.h"
#include "server/SeatIntake.h"
#include "server/ViewTail.h"

namespace
{
  using scfa::remote::CServerClient;
  using moho::ECmdStreamOp;

  void Check(
    const bool ok,
    const char* const what
  )
  {
    EXPECT_TRUE(ok) << what;
  }

  constexpr std::uint32_t kServerSource = 0u;
  constexpr std::uint32_t kSeatOneSource = 1u;
  constexpr std::uint32_t kSeatTwoSource = 2u;

  /**
   * What the sim would get, in order: each op's type, and the source for `SetCommandSource`.
   */
  class CMergedStream final : public moho::IMessageReceiver
  {
  public:
    struct SEntry
    {
      std::uint8_t type;
      int source;
    };

    void ReceiveMessage(
      moho::CMessage* const message,
      moho::CMessageDispatcher*
    ) override
    {
      SEntry entry{message->GetType().raw(), -1};
      if (entry.type == static_cast<std::uint8_t>(ECmdStreamOp::CMDST_SetCommandSource)) {
        moho::CMessageStream stream(*message, moho::CMessageStream::Access::kReadOnly);
        scfa::BinaryReader reader(&stream);
        std::uint8_t source = 0xFFu;
        reader.ReadExact(source);
        entry.source = source;
      }
      if (entry.type == static_cast<std::uint8_t>(ECmdStreamOp::CMDST_IssueCommand)) {
        mLastOrder.assign(message->mBuff.start_, message->mBuff.start_ + message->mBuff.Size());
      }
      mEntries.push_back(entry);
    }

    [[nodiscard]] int Count(
      const ECmdStreamOp op
    ) const
    {
      int count = 0;
      for (const SEntry& entry : mEntries) {
        count += entry.type == static_cast<std::uint8_t>(op) ? 1 : 0;
      }
      return count;
    }

    /**
     * The source named last before the first `op`; -1: none.
     */
    [[nodiscard]] int SourceOf(
      const ECmdStreamOp op
    ) const
    {
      int source = -1;
      for (const SEntry& entry : mEntries) {
        if (entry.source >= 0) {
          source = entry.source;
        } else if (entry.type == static_cast<std::uint8_t>(op)) {
          return source;
        }
      }
      return -1;
    }

    std::vector<SEntry> mEntries;
    std::vector<char> mLastOrder; // as the sim gets it, its header too
  };

  /**
   * A manager as the server makes one: its own client, then two seats.
   */
  struct SGame
  {
    explicit SGame(
      const std::size_t seats = 3u
    )
      : manager(moho::CLIENT_CreateClientManager(seats, nullptr, 0, false))
    {
      manager->CreateLocalClient("Server", 0, 0, kServerSource);
      one = &CServerClient::Create(*manager, "One", 1, 1, kSeatOneSource);
      two = &CServerClient::Create(*manager, "Two", 2, 2, kSeatTwoSource);
      manager->PushReceiver(0u, 0x32u, &merged);
    }

    void IssueBeats(
      const std::int32_t beats
    )
    {
      moho::CMessage advance(ECmdStreamOp::CMDST_Advance);
      moho::CMessageStream stream(advance);
      stream.Write(beats);
      manager->ProcessClients(advance);
    }

    [[nodiscard]] int Available()
    {
      manager->DoBeat();
      int beat = 0;
      manager->GetAvailableBeat(beat);
      return beat;
    }

    [[nodiscard]] static std::uint32_t Queued(
      moho::IClient& client
    )
    {
      std::uint32_t beat = 0u;
      client.GetQueuedBeat(beat);
      return beat;
    }

    CMergedStream merged;
    std::unique_ptr<moho::CClientManagerImpl> manager;
    CServerClient* one = nullptr;
    CServerClient* two = nullptr;
  };

  void Policy()
  {
    using scfa::remote::ESeatCheats;
    using scfa::remote::SeatMaySend;
    int allowed = 0;
    for (std::size_t op = 0; op < CServerClient::kOpCount; ++op) {
      allowed += SeatMaySend(static_cast<ECmdStreamOp>(op)) ? 1 : 0;
    }
    Check(allowed == 12, "a player may send 12 kinds of op");
    for (const ECmdStreamOp op :
         {ECmdStreamOp::CMDST_IssueCommand, ECmdStreamOp::CMDST_LuaSimCallback, ECmdStreamOp::CMDST_RequestPause}) {
      Check(SeatMaySend(op), "orders, callbacks and pause are a player's");
    }
    for (const ECmdStreamOp op :
         {ECmdStreamOp::CMDST_Advance,
          ECmdStreamOp::CMDST_SetCommandSource,
          ECmdStreamOp::CMDST_CommandSourceTerminated,
          ECmdStreamOp::CMDST_VerifyChecksum,
          ECmdStreamOp::CMDST_EndGame}) {
      Check(!SeatMaySend(op), "beats, sources, checksums and the game's end are the server's");
    }
    for (const ECmdStreamOp op :
         {ECmdStreamOp::CMDST_CreateUnit,
          ECmdStreamOp::CMDST_CreateProp,
          ECmdStreamOp::CMDST_DestroyEntity,
          ECmdStreamOp::CMDST_WarpEntity,
          ECmdStreamOp::CMDST_SingleStep}) {
      Check(!SeatMaySend(op), "cheat ops are refused without cheats");
      Check(SeatMaySend(op, ESeatCheats::Units), "cheat ops are allowed with cheats");
    }
    for (const ECmdStreamOp op : {ECmdStreamOp::CMDST_DebugCommand, ECmdStreamOp::CMDST_ExecuteLuaInSim}) {
      Check(!SeatMaySend(op), "a player's Lua is refused without cheats");
      Check(!SeatMaySend(op, ESeatCheats::Units), "and with them, on a server that doesn't trust it");
      Check(SeatMaySend(op, ESeatCheats::WithLua), "it runs on one that does");
    }
    int allowedWithCheats = 0;
    int allowedWithLua = 0;
    for (std::size_t op = 0; op < CServerClient::kOpCount; ++op) {
      allowedWithCheats += SeatMaySend(static_cast<ECmdStreamOp>(op), ESeatCheats::Units) ? 1 : 0;
      allowedWithLua += SeatMaySend(static_cast<ECmdStreamOp>(op), ESeatCheats::WithLua) ? 1 : 0;
    }
    Check(allowedWithCheats == 17, "a player may send 17 kinds of op with cheats");
    Check(allowedWithLua == 19, "and 19 where their Lua is trusted");
    for (const ECmdStreamOp op :
         {ECmdStreamOp::CMDST_Advance,
          ECmdStreamOp::CMDST_SetCommandSource,
          ECmdStreamOp::CMDST_CommandSourceTerminated,
          ECmdStreamOp::CMDST_VerifyChecksum,
          ECmdStreamOp::CMDST_EndGame}) {
      Check(!SeatMaySend(op, ESeatCheats::WithLua), "server ops stay refused even with cheats");
    }
  }

  void SilentSeatsNeverHoldTheGame()
  {
    SGame game;
    game.IssueBeats(1);
    Check(SGame::Queued(*game.one) == 1u && SGame::Queued(*game.two) == 1u, "a beat is queued on every seat");
    Check(game.Available() == 1, "the beat is available though no player sent anything");
    game.IssueBeats(5);
    Check(SGame::Queued(*game.one) == 6u && SGame::Queued(*game.two) == 6u, "several beats at once are all queued");
    Check(game.Available() == 6, "and all available");
  }

  void CommandsGoInTheNextBeatUnderTheSeatsSource()
  {
    SGame game;
    moho::CMessage pause(ECmdStreamOp::CMDST_RequestPause);
    Check(game.two->ReceiveCommand(pause), "a player's pause is taken");
    Check(SGame::Queued(*game.two) == 0u, "a command queues no beat");
    Check(game.Available() == 0, "and makes no beat available");
    game.IssueBeats(1);
    (void)game.Available();
    game.manager->UpdateStates(1);
    Check(game.merged.Count(ECmdStreamOp::CMDST_RequestPause) == 1, "the sim gets it");
    Check(
      game.merged.SourceOf(ECmdStreamOp::CMDST_RequestPause) == static_cast<int>(kSeatTwoSource),
      "under that seat's source"
    );
  }

  void ForgedOpsNeverReachTheSim()
  {
    SGame game;
    moho::CMessage advance(ECmdStreamOp::CMDST_Advance);
    moho::CMessageStream advanceStream(advance);
    const std::int32_t beats = 100000;
    advanceStream.Write(beats);
    Check(!game.one->ReceiveCommand(advance), "a player's beats are refused");
    Check(SGame::Queued(*game.one) == 0u, "and queue nothing");
    Check(game.one->Refused(ECmdStreamOp::CMDST_Advance) == 1u, "and are counted");

    moho::CMessage source(ECmdStreamOp::CMDST_SetCommandSource);
    moho::CMessageStream sourceStream(source);
    const auto stolen = static_cast<std::uint8_t>(kSeatTwoSource);
    sourceStream.Write(stolen);
    Check(!game.one->ReceiveCommand(source), "a player can't claim another source");

    moho::CMessage end(ECmdStreamOp::CMDST_EndGame);
    Check(!game.one->ReceiveCommand(end), "a player can't end the game");
    moho::CMessage warp(ECmdStreamOp::CMDST_WarpEntity);
    Check(!game.one->ReceiveCommand(warp), "a player can't warp a unit");
    moho::CMessage unknown(moho::MessageType(static_cast<std::uint8_t>(40u)));
    Check(!game.one->ReceiveCommand(unknown), "a type that is no command is refused");
    moho::CMessage ack(moho::EClientMsg::CLIMSG_Ack);
    Check(!game.one->ReceiveCommand(ack), "a player can't send client messages as commands");

    game.IssueBeats(1);
    (void)game.Available();
    game.manager->UpdateStates(1);
    Check(game.merged.Count(ECmdStreamOp::CMDST_EndGame) == 0, "the sim never sees them");
    Check(game.merged.Count(ECmdStreamOp::CMDST_WarpEntity) == 0, "the sim never sees them");
  }

  void EjectionEndsTheSourceAndFreesTheGame()
  {
    SGame game;
    game.IssueBeats(1);
    (void)game.Available();
    game.manager->UpdateStates(1);
    game.two->Eject();
    Check(!game.two->NoEjectionPending(), "the seat is ending");

    moho::CMessage pause(ECmdStreamOp::CMDST_RequestPause);
    Check(!game.two->ReceiveCommand(pause), "an ending seat takes nothing");

    game.IssueBeats(1);
    Check(SGame::Queued(*game.two) == 1u, "an ending seat queues no more beats");
    Check(game.Available() == 2, "and holds nothing up");
    game.manager->UpdateStates(2);
    Check(
      game.merged.Count(ECmdStreamOp::CMDST_CommandSourceTerminated) == 1, "the sim is told, as in a lockstep ejection"
    );
    Check(
      game.merged.SourceOf(ECmdStreamOp::CMDST_CommandSourceTerminated) == static_cast<int>(kSeatTwoSource),
      "for that source"
    );

    game.IssueBeats(1);
    Check(game.Available() == 3, "the game goes on");
    game.manager->UpdateStates(3);
    Check(game.merged.Count(ECmdStreamOp::CMDST_CommandSourceTerminated) == 1, "and it's said once");
  }

  void TheHookRunsAheadOfEachBeat()
  {
    SGame game;
    std::vector<std::int32_t> beats;
    game.one->SetBeatHook([&beats](CServerClient& seat, const std::int32_t beat) {
      beats.push_back(beat);
      std::uint32_t queued = 0u;
      seat.GetQueuedBeat(queued);
      Check(static_cast<std::int32_t>(queued) == beat, "the beat isn't queued yet");
    });
    game.IssueBeats(3);
    Check(beats.size() == 3u && beats[0] == 0 && beats[1] == 1 && beats[2] == 2, "once per beat, in order");
  }

  void PutU32(
    std::vector<std::uint8_t>& out,
    const std::uint32_t value
  )
  {
    for (int shift = 0; shift < 32; shift += 8) {
      out.push_back(static_cast<std::uint8_t>(value >> shift));
    }
  }

  /**
   * A whole stream message, as a player sends one.
   */
  [[nodiscard]] std::vector<std::uint8_t> Command(
    const ECmdStreamOp op,
    const std::vector<std::uint8_t>& payload = {}
  )
  {
    const std::size_t whole = 3u + payload.size();
    std::vector<std::uint8_t> out{
      static_cast<std::uint8_t>(op), static_cast<std::uint8_t>(whole), static_cast<std::uint8_t>(whole >> 8)
    };
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
  }

  /**
   * Where an order's target id lies: header, one unit in the set, command ids, type, index, target's kind.
   */
  constexpr std::size_t kOrderTargetAt = 3u + 8u + 8u + 1u + 4u + 1u;

  /**
   * An attack order: `unit` on the entity `target`, with command id `commandId`.
   */
  [[nodiscard]] std::vector<std::uint8_t> AttackOrder(
    const std::uint32_t unit,
    const std::uint32_t commandId,
    const std::uint32_t target
  )
  {
    std::vector<std::uint8_t> payload;
    PutU32(payload, 1u);
    PutU32(payload, unit);
    PutU32(payload, commandId);
    PutU32(payload, 0xFFFFFFFFu);
    payload.push_back(static_cast<std::uint8_t>(moho::EUnitCommandType::UNITCOMMAND_Attack));
    PutU32(payload, 0xFFFFFFFFu);
    payload.push_back(1u); // AITARGET_Entity
    PutU32(payload, target);
    payload.push_back(0u); // AITARGET_None
    PutU32(payload, 0xFFFFFFFFu);
    payload.push_back(0u); // no blueprint
    PutU32(payload, 0u);   // no cells
    PutU32(payload, 1u);
    PutU32(payload, 1u);
    payload.push_back(2u); // Lua nil
    payload.push_back(1u); // clear the queue
    return Command(ECmdStreamOp::CMDST_IssueCommand, payload);
  }

  void TheIntakeHandsOnWhatItCanTranslate()
  {
    using scfa::remote::net::ECommandAnswer;
    SGame game;
    scfa::server::CSeatIntake intake;
    intake.AddSeat(1, *game.one);
    intake.SetArmy(1, 0);

    scfa::remote::CViewIdMap map(0);
    constexpr std::uint32_t kSimBlip = 0x30100123u; // an enemy's blip: family 3, source byte 1
    const std::uint32_t viewBlip = map.EntityId(kSimBlip);
    Check(viewBlip != kSimBlip, "a blip has its own number in a view");

    constexpr std::uint32_t kSeenUnit = 0x00100009u;
    constexpr std::uint32_t kHiddenUnit = 0x00100007u;
    std::vector<std::pair<std::uint64_t, ECommandAnswer>> answers;
    const auto drain = [&] {
      intake.Drain(nullptr, [&map](const std::int32_t army) -> const scfa::remote::CViewIdMap* {
        return army == 0 ? &map : nullptr;
      }, [](const std::int32_t army, const std::uint32_t id) {
        return army == 0 && id == kSeenUnit;
      }, [&answers](const std::int32_t uid, std::vector<std::uint8_t> message) {
        Check(uid == 1, "the answer goes to who asked");
        scfa::remote::net::ByteReader reader(message.data(), message.size());
        Check(
          reader.Byte() == static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::CommandAnswer), "it's an answer"
        );
        const std::uint64_t beat = reader.Varint();
        const auto answer = static_cast<ECommandAnswer>(reader.Byte());
        Check(reader.Ok() && reader.AtEnd(), "and nothing else");
        answers.emplace_back(beat, answer);
      });
    };
    const auto push = [&intake](const std::vector<std::uint8_t>& command) {
      return intake.Push(1, command.data(), command.size());
    };

    // In the order sent, each answered, whichever way it ends.
    game.IssueBeats(3);
    (void)game.Available();
    const std::vector<std::uint8_t> order = AttackOrder(0x00000001u, 0x01000001u, viewBlip);
    Check(push(order), "an order is taken");
    Check(
      push(AttackOrder(0x00000001u, 0x01000002u, 0x3FFFFFFFu)), "so is one naming what the view never saw, for now"
    );
    std::vector<std::uint8_t> truncated = order;
    truncated.resize(order.size() - 8u);
    truncated[1] = static_cast<std::uint8_t>(truncated.size());
    truncated[2] = static_cast<std::uint8_t>(truncated.size() >> 8);
    Check(push(truncated), "and one cut short");
    Check(push(Command(ECmdStreamOp::CMDST_CreateUnit)), "and a cheat");
    Check(push(Command(ECmdStreamOp::CMDST_RequestPause)), "and a pause");
    drain();
    Check(answers.size() == 5u, "every command gets an answer");
    if (answers.size() == 5u) {
      Check(
        answers[0].second == ECommandAnswer::Applied && answers[0].first == 3u, "the order applied, in the next beat"
      );
      Check(answers[1].second == ECommandAnswer::Dropped, "an id the view was never given stops it");
      Check(answers[2].second == ECommandAnswer::Dropped, "a command that doesn't decode stops");
      Check(answers[3].second == ECommandAnswer::Refused, "a cheat is refused");
      Check(answers[4].second == ECommandAnswer::Applied && answers[4].first == 3u, "a pause applied");
    }
    Check(intake.Applied() == 2u && intake.Dropped() == 2u && intake.Refused() == 1u, "and they're counted");
    Check(intake.IdsTranslated() >= 1u, "the blip's id was translated");

    game.IssueBeats(1);
    (void)game.Available();
    game.manager->UpdateStates(4);
    Check(game.merged.Count(ECmdStreamOp::CMDST_IssueCommand) == 1, "only the good order reaches the sim");
    Check(
      game.merged.SourceOf(ECmdStreamOp::CMDST_IssueCommand) == static_cast<int>(kSeatOneSource),
      "under the seat's source"
    );
    Check(game.merged.mLastOrder.size() == order.size(), "the same size as sent");
    if (game.merged.mLastOrder.size() == order.size()) {
      std::uint32_t target = 0u;
      std::memcpy(&target, game.merged.mLastOrder.data() + kOrderTargetAt, sizeof(target));
      Check(target == kSimBlip, "with the sim's id for the blip");
      std::vector<char> expected(order.begin(), order.end());
      std::memcpy(expected.data() + kOrderTargetAt, &kSimBlip, sizeof(kSimBlip));
      Check(
        std::memcmp(expected.data(), game.merged.mLastOrder.data(), expected.size()) == 0,
        "and otherwise the bytes sent"
      );
    }

    // A real unit keeps the sim's number, so anyone can guess one: it must be one the view holds.
    answers.clear();
    Check(
      push(AttackOrder(0x00000001u, 0x01000003u, kHiddenUnit)), "an order on a unit the view doesn't hold is taken"
    );
    Check(push(AttackOrder(0x00000001u, 0x01000004u, kSeenUnit)), "and one on a unit it does");
    moho::gSimBeatOrigin.store(5999); // as in a game restored at beat 6000
    drain();
    moho::gSimBeatOrigin.store(0);
    Check(answers.size() == 2u, "both are answered");
    if (answers.size() == 2u) {
      Check(answers[0].second == ECommandAnswer::Dropped, "a target the view doesn't hold stops the order");
      Check(answers[1].second == ECommandAnswer::Applied, "a target it holds doesn't");
      Check(answers[1].first == 5999u + 4u, "a restored game's answer counts beats as its views do");
    }

    // A flood waits its turn, and past the limit the player is told on.
    answers.clear();
    const std::vector<std::uint8_t> pause = Command(ECmdStreamOp::CMDST_RequestPause);
    for (std::size_t i = 0; i < scfa::server::CSeatIntake::kMaxCommandsPerBeat + 10u; ++i) {
      (void)push(pause);
    }
    drain();
    Check(answers.size() == scfa::server::CSeatIntake::kMaxCommandsPerBeat, "one beat takes only so many");
    drain();
    Check(answers.size() == scfa::server::CSeatIntake::kMaxCommandsPerBeat + 10u, "the rest go next beat");
    answers.clear();
    std::size_t taken = 0;
    for (std::size_t i = 0; i < scfa::server::CSeatIntake::kMaxWaiting + 10u; ++i) {
      taken += push(pause) ? 1u : 0u;
    }
    Check(taken == scfa::server::CSeatIntake::kMaxWaiting, "and only so many can wait");
    intake.Forget(1);
    drain();
    Check(answers.empty(), "what a player leaves behind goes with them");

    // Big commands wait too.
    SGame other;
    scfa::server::CSeatIntake bytes;
    bytes.AddSeat(1, *other.one);
    const std::vector<std::uint8_t> big =
      Command(ECmdStreamOp::CMDST_RequestPause, std::vector<std::uint8_t>(40000u, 0u));
    (void)bytes.Push(1, big.data(), big.size());
    (void)bytes.Push(1, big.data(), big.size());
    std::size_t answered = 0;
    const auto count = [&answered](std::int32_t, std::vector<std::uint8_t>) {
      ++answered;
    };
    const auto noMaps = [](std::int32_t) -> const scfa::remote::CViewIdMap* {
      return nullptr;
    };
    const auto holdsNothing = [](std::int32_t, std::uint32_t) {
      return false;
    };
    bytes.Drain(nullptr, noMaps, holdsNothing, count);
    Check(answered == 1u, "one beat takes only so many bytes");
    bytes.Drain(nullptr, noMaps, holdsNothing, count);
    Check(answered == 2u, "and the next takes the rest");
  }

  void LoadedCountsForTheStart()
  {
    SGame game;
    game.manager->Cleanup();
    (void)game.Available();
    Check(!game.manager->IsEveryoneReady(), "the game waits for players to load");
    game.one->MarkLoaded();
    (void)game.Available();
    Check(!game.manager->IsEveryoneReady(), "for every one of them");
    game.two->MarkLoaded();
    (void)game.Available();
    Check(game.manager->IsEveryoneReady(), "and starts when they have");
  }
  /**
   * Issue #719: a game in which some players don't simulate. The local client and the two seats stand for the
   * simulating players (a seat's `AppendFromServer` is what a simulating peer's stream delivers); sources 3 and 4
   * are carried players'.
   */
  constexpr std::uint32_t kCarriedOneSource = 3u;
  constexpr std::uint32_t kCarriedTwoSource = 4u;

  struct SCarryGame : SGame
  {
    explicit SCarryGame(
      const bool withCarried = true,
      const std::size_t seats = 3u
    )
      : SGame(seats)
      , marshaller(manager.get())
    {
      if (withCarried) {
        moho::BVIntSet carried{};
        (void)carried.Add(kCarriedOneSource);
        (void)carried.Add(kCarriedTwoSource);
        manager->SetCarriedSources(carried);
      }
      marshaller.SetCommandSource(kServerSource);
    }

    void Beat()
    {
      IssueBeats(1);
      const int beat = Available();
      manager->UpdateStates(beat);
    }

    static void Claim(
      CServerClient& peer,
      const std::uint32_t source
    )
    {
      moho::CMessage message(ECmdStreamOp::CMDST_SetCommandSource);
      moho::CMessageStream stream(message);
      stream.Write(static_cast<std::uint8_t>(source));
      peer.AppendFromServer(message);
    }

    static void Send(
      CServerClient& peer,
      const ECmdStreamOp op
    )
    {
      moho::CMessage message(op);
      peer.AppendFromServer(message);
    }

    /**
     * The source each `op` reached the sim under, in order.
     */
    [[nodiscard]] std::vector<int> SourcesOf(
      const ECmdStreamOp op
    ) const
    {
      std::vector<int> sources;
      int source = -1;
      for (const CMergedStream::SEntry& entry : merged.mEntries) {
        if (entry.source >= 0) {
          source = entry.source;
        } else if (entry.type == static_cast<std::uint8_t>(op)) {
          sources.push_back(source);
        }
      }
      return sources;
    }

    moho::CMarshaller marshaller;
  };

  void TheLocalPlayersGameSendsACarriedPlayersOrders()
  {
    SCarryGame game;
    {
      moho::CClientManagerImpl::CarriedOrders carried(*game.manager, kCarriedOneSource);
      Check(carried.Active(), "a carried player's source is taken");
      game.marshaller.RequestPause();
    }
    game.marshaller.Resume();
    game.Beat();
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_RequestPause) == std::vector<int>{static_cast<int>(kCarriedOneSource)},
      "the carried player's order reaches the sim under its own source"
    );
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_Resume) == std::vector<int>{static_cast<int>(kServerSource)},
      "and the local player's next order under the local player's"
    );

    {
      moho::CClientManagerImpl::CarriedOrders notCarried(*game.manager, kSeatTwoSource);
      Check(!notCarried.Active(), "a simulating player's source is not taken");
      game.marshaller.RequestPause();
    }
    game.Beat();
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_RequestPause).back() == static_cast<int>(kServerSource),
      "what is sent then goes out as the local player's own"
    );
  }

  void ASimulatingPeerSpeaksForACarriedPlayer()
  {
    SCarryGame game;
    SCarryGame::Claim(*game.one, kCarriedTwoSource);
    SCarryGame::Send(*game.one, ECmdStreamOp::CMDST_RequestPause);
    SCarryGame::Claim(*game.one, kSeatOneSource);
    SCarryGame::Send(*game.one, ECmdStreamOp::CMDST_Resume);
    game.Beat();
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_RequestPause) == std::vector<int>{static_cast<int>(kCarriedTwoSource)},
      "a peer's stream may name a carried player"
    );
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_Resume) == std::vector<int>{static_cast<int>(kSeatOneSource)},
      "and go back to the peer's own source"
    );

    // Another simulating player's source stays refused, and so does a carried one in a game with none.
    SCarryGame::Claim(*game.one, kSeatTwoSource);
    SCarryGame::Send(*game.one, ECmdStreamOp::CMDST_SingleStep);
    game.Beat();
    Check(game.merged.Count(ECmdStreamOp::CMDST_SingleStep) == 0, "a peer can't speak for another simulating player");

    SCarryGame plain(false);
    SCarryGame::Claim(*plain.one, kCarriedTwoSource);
    SCarryGame::Send(*plain.one, ECmdStreamOp::CMDST_RequestPause);
    plain.Beat();
    Check(plain.merged.Count(ECmdStreamOp::CMDST_RequestPause) == 0, "with no carried players the claim is refused");
    Check(plain.manager->mCarriedSpeaker[kCarriedTwoSource].load() == -1, "and names nobody's server");
  }

  void ACarriedPlayerOutlivesItsHost()
  {
    SCarryGame game;
    Check(game.manager->mCarriedSpeaker[kCarriedOneSource].load() == -1, "nobody serves a carried player at the start");
    SCarryGame::Claim(*game.one, kCarriedOneSource);
    SCarryGame::Send(*game.one, ECmdStreamOp::CMDST_RequestPause);
    game.Beat();
    Check(
      game.manager->mCarriedSpeaker[kCarriedOneSource].load() == game.one->GetIndex(),
      "the player that speaks for a carried player is the one that serves it"
    );
    Check(game.manager->mCarriedSpeaker[kCarriedTwoSource].load() == -1, "and only that carried player");
    game.one->Eject();
    game.Beat();
    game.Beat();
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_CommandSourceTerminated) == std::vector<int>{static_cast<int>(kSeatOneSource)},
      "an ejected host ends its own source and no carried player's"
    );

    SCarryGame::Claim(*game.two, kCarriedOneSource);
    SCarryGame::Send(*game.two, ECmdStreamOp::CMDST_Resume);
    game.Beat();
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_Resume) == std::vector<int>{static_cast<int>(kCarriedOneSource)},
      "another simulating player then sends the carried player's orders"
    );
    Check(
      game.manager->mCarriedSpeaker[kCarriedOneSource].load() == game.two->GetIndex(),
      "and is the one that serves it from then on"
    );
  }

  void AnEjectedSimulatingPlayerStaysAsACarriedPlayer()
  {
    SCarryGame game;
    game.manager->mEjectedStayCarried = true;
    Check(game.manager->mBecameCarriedAtBeat[kSeatOneSource].load() == 0, "a simulating player is nobody's to carry");
    game.manager->mCarriedOrdersIn[kSeatOneSource].store(9); // from a time it was carried before
    game.one->Eject();
    game.Beat();
    game.Beat();
    Check(
      game.merged.Count(ECmdStreamOp::CMDST_CommandSourceTerminated) == 0,
      "an ejected simulating player's source doesn't end when ejected players keep their armies"
    );
    Check(game.manager->mBecameCarriedAtBeat[kSeatOneSource].load() > 0, "it is a carried player from a known beat on");
    Check(game.manager->mCarriedOrdersIn[kSeatOneSource].load() == 0, "whose orders count from there (issue #721)");
    Check(game.manager->mCarriedSpeaker[kSeatOneSource].load() == -1, "that nobody serves yet");

    SCarryGame::Claim(*game.two, kSeatOneSource);
    SCarryGame::Send(*game.two, ECmdStreamOp::CMDST_Resume);
    game.Beat();
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_Resume) == std::vector<int>{static_cast<int>(kSeatOneSource)},
      "another simulating player sends its orders from then on"
    );
    Check(
      game.manager->mCarriedSpeaker[kSeatOneSource].load() == game.two->GetIndex(), "and is the one that serves it"
    );
    {
      moho::CClientManagerImpl::CarriedOrders carried(*game.manager, kSeatOneSource);
      Check(carried.Active(), "any simulating player may speak for it");
      carried.Terminate();
    }
    game.Beat();
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_CommandSourceTerminated) == std::vector<int>{static_cast<int>(kSeatOneSource)},
      "and it leaves the game as any carried player does"
    );
  }

  /**
   * Issue #725: the game keeps a fourth seat for the first carried player.
   */
  constexpr std::int32_t kKeptSeat = 3;

  struct STakeoverGame : SCarryGame
  {
    STakeoverGame()
      : SCarryGame(true, 4u)
    {
      manager->CreateAbsentClient("Kept", kKeptSeat, 3, static_cast<std::int32_t>(kCarriedOneSource));
    }

    [[nodiscard]] moho::CClientBase& Kept() const
    {
      return *manager->mClients[static_cast<std::size_t>(kKeptSeat)];
    }

    /**
     * What the seat's player sends: `op`, when given, then the end of one beat.
     */
    void KeptPlays(
      const ECmdStreamOp* const op = nullptr
    ) const
    {
      if (op != nullptr) {
        moho::CMessage message(*op);
        Kept().CClientBase::Process(message);
      }
      moho::CMessage advance(ECmdStreamOp::CMDST_Advance);
      moho::CMessageStream stream(advance);
      stream.Write(std::int32_t{1});
      Kept().CClientBase::Process(advance);
      // And what it has of every player's beats, its own too.
      for (std::size_t index = 0; index < manager->mClients.size(); ++index) {
        moho::CMessage ack(moho::EClientMsg::CLIMSG_Ack);
        moho::CMessageStream ackStream(ack);
        ackStream.Write(static_cast<std::uint8_t>(index));
        ackStream.Write(Queued(Kept()));
        Kept().CClientBase::Process(ack);
      }
    }

    [[nodiscard]] std::int32_t NextLocalBeat() const
    {
      return static_cast<std::int32_t>(Queued(*manager->mLocalClient)) + 1;
    }
  };

  void ACarriedPlayerTakesTheSeatKeptForIt()
  {
    STakeoverGame game;
    game.Beat();
    game.Beat();
    Check(game.manager->mDispatchedBeat == 2, "a game with a kept seat runs without anyone on it");
    Check(game.manager->TakeoverSeatOpen(kKeptSeat), "the kept seat can be asked for");
    Check(!game.manager->TakeoverSeatOpen(1), "a simulating player's seat can't");

    const std::int32_t from = game.NextLocalBeat();
    Check(!game.manager->AdmitSeat(kKeptSeat, kCarriedTwoSource, from), "the seat is for one carried player only");
    Check(!game.manager->AdmitSeat(1, kCarriedOneSource, from), "and that player has no other seat");
    Check(
      !game.manager->AdmitSeat(kKeptSeat, kCarriedOneSource, game.manager->mDispatchedBeat),
      "nor can it start with a beat the game has run"
    );
    Check(game.manager->AdmitSeat(kKeptSeat, kCarriedOneSource, from), "its player is admitted from the next beat");
    Check(!game.manager->AdmitSeat(kKeptSeat, kCarriedOneSource, from), "once");
    Check(game.manager->TakeoverPending(kCarriedOneSource), "and is on its way");
    Check(game.manager->TakeoverSeatOpen(kKeptSeat), "the seat's player may still be linking");
    {
      moho::CClientManagerImpl::CarriedOrders carried(*game.manager, kCarriedOneSource);
      Check(!carried.Active(), "from then on nobody else gives that player's orders");
    }

    game.IssueBeats(2);
    Check(game.Available() == from - 1, "the game waits at that beat for the seat's player");
    const ECmdStreamOp pause = ECmdStreamOp::CMDST_RequestPause;
    game.KeptPlays(&pause);
    Check(game.Available() == from, "and goes on when it has played the beat");
    game.manager->UpdateStates(from);
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_RequestPause) == std::vector<int>{static_cast<int>(kCarriedOneSource)},
      "the seat's orders reach the sim under the player's own source"
    );
    Check(
      game.manager->mBecameSimulatingAtBeat[kCarriedOneSource].load() == from, "which is the seat's from that beat"
    );
    Check(!game.manager->mCarriedSources.Contains(kCarriedOneSource), "and no longer a carried one");
    Check(game.manager->mCarriedSources.Contains(kCarriedTwoSource), "the other carried player stays carried");
    Check(!game.manager->TakeoverPending(kCarriedOneSource), "the admission is over");
    Check(!game.manager->TakeoverSeatOpen(kKeptSeat), "and the seat is taken");

    SCarryGame::Claim(*game.one, kCarriedOneSource);
    SCarryGame::Send(*game.one, ECmdStreamOp::CMDST_Resume);
    game.KeptPlays();
    game.Beat();
    Check(game.merged.Count(ECmdStreamOp::CMDST_Resume) == 0, "another player's stream can't speak for it any more");
  }

  void ASeatThatEndsBeforeItsFirstBeatLeavesItsPlayerCarried()
  {
    STakeoverGame game;
    game.Beat();
    const std::int32_t from = game.NextLocalBeat();
    Check(game.manager->AdmitSeat(kKeptSeat, kCarriedOneSource, from), "the kept seat is admitted");
    game.Kept().Eject();
    game.IssueBeats(1);
    Check(game.Available() == from, "a seat that is ejected holds the game no longer");
    game.manager->UpdateStates(from);
    Check(game.manager->mBecameSimulatingAtBeat[kCarriedOneSource].load() == 0, "it never had its source");
    Check(game.manager->mCarriedSources.Contains(kCarriedOneSource), "its player is still carried");
    Check(!game.manager->TakeoverPending(kCarriedOneSource), "nobody is on the way to the seat");
    {
      moho::CClientManagerImpl::CarriedOrders carried(*game.manager, kCarriedOneSource);
      Check(carried.Active(), "and a simulating player gives its orders again");
      game.marshaller.RequestPause();
    }
    game.Beat();
    game.Beat();
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_RequestPause) == std::vector<int>{static_cast<int>(kCarriedOneSource)},
      "which reach the sim under its source"
    );
    Check(game.merged.Count(ECmdStreamOp::CMDST_CommandSourceTerminated) == 0, "no army ended with the seat");
    Check(game.manager->TakeoverSeatOpen(kKeptSeat), "the seat can be asked for again");
    Check(
      game.manager->AdmitSeat(kKeptSeat, kCarriedOneSource, game.NextLocalBeat()),
      "and its player admitted a second time"
    );
  }

  void ALeavingPlayersBeatsDecideWhetherTheSeatCanBeGiven()
  {
    {
      STakeoverGame game;
      game.Beat();
      const std::int32_t from = game.NextLocalBeat();
      Check(game.manager->AdmitSeat(kKeptSeat, kCarriedOneSource, from), "the kept seat is admitted");
      Check(game.manager->TakeoverFitsLeavingPlayers(), "with nobody leaving the save can go out");
      game.one->Eject();
      Check(
        game.manager->TakeoverFitsLeavingPlayers(),
        "a player that leaves before the seat's first beat is gone in the save"
      );
    }
    STakeoverGame game;
    game.Beat();
    const std::int32_t from = game.NextLocalBeat();
    Check(game.manager->AdmitSeat(kKeptSeat, kCarriedOneSource, from), "the kept seat is admitted");
    game.IssueBeats(2);
    Check(static_cast<std::int32_t>(SGame::Queued(*game.one)) >= from, "a player has sent beats past the seat's first");
    game.one->Eject();
    Check(
      !game.manager->TakeoverFitsLeavingPlayers(), "leaving now, it still plays beats the seat's player has no copy of"
    );
  }

  /**
   * The roster of a build before issue #721, as that build writes and reads it. Its reader takes what it knows and does
   * not look at what follows. A frozen copy: change it only if such a build could have been changed too.
   */
  struct SRosterBefore721
  {
    std::int32_t beat = 0;
    std::uint8_t seat = 0;
    std::uint8_t source = 0;
    std::uint8_t seats = 0;
    std::vector<std::uint8_t> carried;

    template <class T>
    static void Put(
      std::vector<char>& out,
      const T value
    )
    {
      const char* const bytes = reinterpret_cast<const char*>(&value);
      out.insert(out.end(), bytes, bytes + sizeof(T));
    }

    [[nodiscard]] static std::vector<char> Write(
      const moho::CClientManagerImpl& manager
    )
    {
      std::vector<char> out;
      Put(out, manager.mAdmission.beat);
      Put(out, static_cast<std::uint8_t>(manager.mAdmission.seat));
      Put(out, static_cast<std::uint8_t>(manager.mAdmission.source));
      Put(out, static_cast<std::uint8_t>(manager.mLastEmittedCommandSource));
      Put(out, static_cast<std::int32_t>(manager.mGameSpeed));
      Put(out, static_cast<std::int32_t>(manager.mGameSpeedClock));
      Put(out, static_cast<std::int32_t>(manager.mGameSpeedRequester));
      Put(out, static_cast<std::uint8_t>(manager.mClients.size()));
      for (const moho::CClientBase* const client : manager.mClients) {
        Put(out, static_cast<std::uint8_t>((client->mEjected ? 1u : 0u) | (client->mEjectPending ? 2u : 0u)));
        Put(out, static_cast<std::uint8_t>(client->mCommandSourceId));
        Put(out, static_cast<std::int32_t>(client->mSimRate));
        Put(out, static_cast<std::uint8_t>(client->mEjectRequests.size()));
        for (const auto& request : client->mEjectRequests) {
          Put(out, static_cast<std::uint8_t>(request.mRequester->GetIndex()));
          Put(out, static_cast<std::int32_t>(request.mAfterBeat));
        }
      }
      std::vector<std::uint8_t> sources;
      for (unsigned int source = 0; source < 255u; ++source) {
        if (manager.mCarriedSources.Contains(source)) {
          sources.push_back(static_cast<std::uint8_t>(source));
        }
      }
      Put(out, static_cast<std::uint8_t>(sources.size()));
      for (const std::uint8_t source : sources) {
        Put(out, source);
        Put(out, manager.mCarriedSpeaker[source].load());
        Put(out, manager.mBecameCarriedAtBeat[source].load());
      }
      return out;
    }

    [[nodiscard]] bool Read(
      const std::vector<char>& bytes
    )
    {
      std::size_t at = 0;
      const auto take = [&](auto& value) {
        if (bytes.size() - at < sizeof(value)) {
          return false;
        }
        std::memcpy(&value, bytes.data() + at, sizeof(value));
        at += sizeof(value);
        return true;
      };
      std::uint8_t byte = 0;
      std::int32_t number = 0;
      if (
        !take(beat) || !take(seat) || !take(source) || !take(byte) || !take(number) || !take(number) || !take(number) ||
        !take(seats)
      ) {
        return false;
      }
      for (std::uint8_t client = 0; client < seats; ++client) {
        std::uint8_t requests = 0;
        if (!take(byte) || !take(byte) || !take(number) || !take(requests)) {
          return false;
        }
        for (std::uint8_t request = 0; request < requests; ++request) {
          if (!take(byte) || !take(number)) {
            return false;
          }
        }
      }
      std::uint8_t count = 0;
      if (!take(count)) {
        return false;
      }
      for (std::uint8_t index = 0; index < count; ++index) {
        std::int8_t speaker = -1;
        if (!take(byte) || !take(speaker) || !take(number)) {
          return false;
        }
        carried.push_back(byte);
      }
      return true;
    }
  };

  void TheTakenSeatsPlayerLearnsWhoPlays()
  {
    STakeoverGame game;
    game.Beat();
    game.one->Eject();
    SCarryGame::Claim(*game.two, kCarriedTwoSource);
    SCarryGame::Send(*game.two, ECmdStreamOp::CMDST_RequestPause);
    SCarryGame::Send(*game.two, ECmdStreamOp::CMDST_Resume);
    SCarryGame::Claim(*game.two, kSeatTwoSource);
    game.Beat();
    game.Beat();
    const std::int32_t from = game.NextLocalBeat();
    Check(game.manager->AdmitSeat(kKeptSeat, kCarriedOneSource, from), "the kept seat is admitted");
    const std::vector<char> roster = game.manager->WriteTakeoverRoster();

    // The player that takes the seat: its own client on it, the others as the game's launch had them.
    const auto joiner = [](const std::int32_t localSeat) {
      std::unique_ptr<moho::CClientManagerImpl> manager(moho::CLIENT_CreateClientManager(4u, nullptr, 0, false));
      const std::uint32_t sources[] = {kServerSource, kSeatOneSource, kSeatTwoSource, kCarriedOneSource};
      for (std::int32_t seat = 0; seat < 4; ++seat) {
        if (seat == localSeat) {
          manager->CreateLocalClient("Local", seat, seat, sources[seat]);
        } else if (seat == 1 || seat == kKeptSeat) {
          manager->CreateAbsentClient(
            "Away", seat, seat, seat == kKeptSeat ? static_cast<std::int32_t>(sources[seat]) : -1
          );
        } else {
          (void)CServerClient::Create(*manager, "Peer", seat, seat, sources[seat]);
        }
      }
      return manager;
    };

    const std::unique_ptr<moho::CClientManagerImpl> taker = joiner(kKeptSeat);
    Check(taker->ApplyTakeoverRoster(roster.data(), roster.size()), "the roster fits the seat's player");
    Check(!taker->mCarriedSources.Contains(kCarriedOneSource), "its own source is not a carried one there");
    Check(taker->mCarriedSources.Contains(kCarriedTwoSource), "the other carried player's is");
    Check(taker->mBecameSimulatingAtBeat[kCarriedOneSource].load() == from, "it knows the beat its seat starts with");
    Check(
      taker->mLastEmittedCommandSource == game.manager->mLastEmittedCommandSource,
      "and the source the game's stream named last"
    );
    Check(game.one->mEjected, "the player that left has left the game");
    Check(taker->mClients[1]->mEjected, "and has left there too");
    Check(taker->mClients[1]->mCommandSourceId == game.one->mCommandSourceId, "with what is left of its source");
    Check(!taker->mClients[2]->mEjected, "a player still in the game is in it");
    Check(taker->mClients[2]->mCommandSourceId == kSeatTwoSource, "under its source");

    Check(taker->mCarriedOrdersIn[kCarriedTwoSource].load() == 2, "it knows how many of its orders are in the game");

    Check(!taker->ApplyTakeoverRoster(roster.data(), roster.size() - 3u), "a roster cut short is refused");

    // Builds before and after issue #721 take each other's rosters: the numbers come after all the older one reads.
    const std::vector<char> olderRoster = SRosterBefore721::Write(*game.manager);
    const std::unique_ptr<moho::CClientManagerImpl> older = joiner(kKeptSeat);
    Check(
      older->ApplyTakeoverRoster(olderRoster.data(), olderRoster.size()), "one from a build before issue #721 fits"
    );
    Check(older->mCarriedSources.Contains(kCarriedTwoSource), "with who is carried");
    Check(older->mCarriedOrdersIn[kCarriedTwoSource].load() == -1, "and leaves the number of orders unknown");
    SRosterBefore721 read;
    Check(read.Read(roster), "a build before issue #721 reads one of today");
    Check(read.beat == from && read.seat == kKeptSeat && read.source == kCarriedOneSource, "with its seat and beat");
    Check(
      read.seats == 4u && read.carried == std::vector<std::uint8_t>{kCarriedOneSource, kCarriedTwoSource},
      "and who is carried"
    );
    const std::unique_ptr<moho::CClientManagerImpl> other = joiner(2);
    Check(!other->ApplyTakeoverRoster(roster.data(), roster.size()), "and so is one for another seat");
  }

  /**
   * Issue #721: how many of a carried player's orders are in the game is the same on every simulating player, whoever
   * put them in, and those refused or dropped have their number too.
   */
  void EverySimulatingPlayerCountsACarriedPlayersOrders()
  {
    SCarryGame game;
    const auto ordersIn = [&game](const std::uint32_t source) {
      return game.manager->mCarriedOrdersIn[source].load();
    };
    scfa::remote::CCarriedSeat seat(*game.manager, kCarriedOneSource);
    scfa::server::CSeatIntake intake;
    constexpr std::int32_t kUid = 7;
    intake.AddSeat(kUid, seat);
    intake.SetArmy(kUid, 0);
    const scfa::remote::CViewIdMap map(0);
    const auto push = [&intake](const std::vector<std::uint8_t>& command) {
      Check(intake.Push(kUid, command.data(), command.size()), "a command waits its turn");
    };
    Check(intake.AllTaken(kUid), "nothing waits at the start");
    push(Command(ECmdStreamOp::CMDST_RequestPause));
    push(Command(ECmdStreamOp::CMDST_CreateUnit));
    push(AttackOrder(0x00000001u, 0x03000001u, 0x3FFFFFFFu)); // names what its view never had
    push(Command(ECmdStreamOp::CMDST_Resume));
    Check(!intake.AllTaken(kUid), "four commands wait");
    intake.Drain(nullptr, [&map](std::int32_t) -> const scfa::remote::CViewIdMap* {
      return &map;
    }, [](std::int32_t, std::uint32_t) {
      return false;
    }, [](std::int32_t, std::vector<std::uint8_t>) {});
    Check(intake.AllTaken(kUid), "and all are taken");
    Check(intake.Refused() == 1u && intake.Dropped() == 1u, "one refused, one dropped");
    Check(ordersIn(kCarriedOneSource) == 0, "none is in the game before its beat is played");
    game.Beat();
    Check(ordersIn(kCarriedOneSource) == 4, "then all four count, the two that did nothing too");
    Check(ordersIn(kCarriedTwoSource) == 0, "for that carried player alone");
    Check(
      game.merged.Count(ECmdStreamOp::CMDST_RequestPause) == 1 && game.merged.Count(ECmdStreamOp::CMDST_Resume) == 1 &&
        game.merged.Count(ECmdStreamOp::CMDST_CreateUnit) == 0,
      "and the sim gets the two that went in"
    );

    // As another simulating player's stream has it: an order, one that didn't go in, an order.
    SCarryGame::Claim(*game.one, kCarriedTwoSource);
    SCarryGame::Send(*game.one, ECmdStreamOp::CMDST_RequestPause);
    SCarryGame::Claim(*game.one, kSeatOneSource);
    SCarryGame::Claim(*game.one, kCarriedTwoSource);
    SCarryGame::Claim(*game.one, kCarriedTwoSource);
    SCarryGame::Claim(*game.one, kSeatOneSource);
    SCarryGame::Claim(*game.one, kCarriedTwoSource);
    SCarryGame::Send(*game.one, ECmdStreamOp::CMDST_Resume);
    SCarryGame::Claim(*game.one, kSeatOneSource);
    SCarryGame::Send(*game.one, ECmdStreamOp::CMDST_RequestPause);
    game.Beat();
    Check(ordersIn(kCarriedTwoSource) == 3, "another host's count the same, its own orders don't");

    // An empty turn says the player came to that host; it is no order.
    SCarryGame::Claim(*game.one, kCarriedTwoSource);
    SCarryGame::Claim(*game.one, kSeatOneSource);
    game.Beat();
    Check(ordersIn(kCarriedTwoSource) == 3, "a player that comes to a host gives no order with it");
  }

  void TheNewHostSaysACountWhenNoOtherOrderCanComeIn()
  {
    using EPurpose = moho::CClientManagerImpl::CarriedOrders::EPurpose;
    const auto arrive = [](SCarryGame& game) {
      const moho::CClientManagerImpl::CarriedOrders scope(*game.manager, kCarriedOneSource, EPurpose::Arrival);
    };
    const auto order = [](SCarryGame& game) {
      SCarryGame::Claim(*game.one, kCarriedOneSource);
      SCarryGame::Send(*game.one, ECmdStreamOp::CMDST_RequestPause);
      SCarryGame::Claim(*game.one, kSeatOneSource);
    };
    {
      // The old host died with one order in a beat it had sent.
      SCarryGame game;
      game.Beat();
      order(game);
      arrive(game);
      moho::CClientManagerImpl::SOrdersSettling settling = game.manager->BeginOrdersSettling();
      game.two->mLatestBeatDispatchedRemote = settling.ownBeat;
      Check(!game.manager->CarriedOrdersSettled(kCarriedOneSource, settling), "not before this player's own beat");
      game.Beat();
      Check(
        !game.manager->CarriedOrdersSettled(kCarriedOneSource, settling), "nor while the old host may still be there"
      );
      game.one->Eject();
      game.Beat();
      game.Beat();
      const std::optional<std::int64_t> orders = game.manager->CarriedOrdersSettled(kCarriedOneSource, settling);
      Check(orders == std::optional<std::int64_t>(1), "once it is out of the game, its last order counts");
    }
    {
      // The old host lives on: it puts orders in until it has played the new one's word, and then none.
      SCarryGame game;
      game.Beat();
      arrive(game);
      moho::CClientManagerImpl::SOrdersSettling settling = game.manager->BeginOrdersSettling();
      game.two->mLatestBeatDispatchedRemote = settling.ownBeat;
      game.Beat();
      order(game);
      game.one->mLatestBeatDispatchedRemote = settling.ownBeat;
      Check(!game.manager->CarriedOrdersSettled(kCarriedOneSource, settling), "its order on the way is waited for");
      game.Beat();
      Check(
        game.manager->CarriedOrdersSettled(kCarriedOneSource, settling) == std::optional<std::int64_t>(1),
        "and counts once its beat is played"
      );
    }
  }

  void AHostGivesNoMoreOrdersOfAPlayerThatWentToAnother()
  {
    using EPurpose = moho::CClientManagerImpl::CarriedOrders::EPurpose;
    SCarryGame game;
    const auto active = [&game] {
      return moho::CClientManagerImpl::CarriedOrders(*game.manager, kCarriedOneSource).Active();
    };
    Check(active(), "its host gives its orders");
    game.Beat();
    SCarryGame::Claim(*game.one, kCarriedOneSource);
    SCarryGame::Claim(*game.one, kSeatOneSource);
    game.Beat();
    Check(!active(), "until another simulating player says it came there");
    scfa::remote::CCarriedSeat seat(*game.manager, kCarriedOneSource);
    moho::CMessage late(ECmdStreamOp::CMDST_RequestPause);
    Check(!seat.ReceiveCommand(late), "a late order from the link it left is refused");
    seat.SkipCommand();
    scfa::server::CSeatIntake intake;
    intake.AddSeat(7, seat);
    const std::vector<std::uint8_t> pause = Command(ECmdStreamOp::CMDST_RequestPause);
    Check(intake.Push(7, pause.data(), pause.size()), "one more comes");
    const auto drain = [&intake] {
      intake.Drain(nullptr, [](std::int32_t) -> const scfa::remote::CViewIdMap* {
        return nullptr;
      }, [](std::int32_t, std::uint32_t) {
        return false;
      }, [](std::int32_t, std::vector<std::uint8_t>) {});
    };
    drain();
    Check(!intake.AllTaken(7), "and waits, should the player be here after all");
    game.Beat();
    Check(
      game.manager->mCarriedOrdersIn[kCarriedOneSource].load() == 0,
      "and doesn't count: the player gives it again there"
    );

    // It comes back while the other's word for its first move is still on the way.
    SCarryGame::Claim(*game.one, kCarriedOneSource);
    SCarryGame::Claim(*game.one, kSeatOneSource);
    game.IssueBeats(1);
    {
      const moho::CClientManagerImpl::CarriedOrders scope(*game.manager, kCarriedOneSource, EPurpose::Arrival);
    }
    Check(active(), "back at this host, its orders go in again");
    game.IssueBeats(1);
    const int beat = game.Available();
    game.manager->UpdateStates(beat - 1);
    Check(active(), "and an earlier word of the other host doesn't end that");
    game.manager->UpdateStates(beat);
    Check(active(), "once its own is played neither");
    drain();
    Check(intake.AllTaken(7), "what waited goes in now");
    game.Beat();
    Check(game.manager->mCarriedOrdersIn[kCarriedOneSource].load() == 1, "and counts");
    SCarryGame::Claim(*game.one, kCarriedOneSource);
    SCarryGame::Claim(*game.one, kSeatOneSource);
    game.Beat();
    Check(!active(), "while a later one does");
  }

  void ACarriedPlayerThatLeavesEndsItsOwnSource()
  {
    SCarryGame game;
    {
      moho::CClientManagerImpl::CarriedOrders carried(*game.manager, kCarriedOneSource);
      carried.Terminate();
    }
    {
      moho::CClientManagerImpl::CarriedOrders again(*game.manager, kCarriedOneSource);
      Check(!again.Active(), "its host sends nothing more for it, also before the end is merged");
    }
    game.marshaller.RequestPause();
    game.Beat();
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_CommandSourceTerminated) ==
        std::vector<int>{static_cast<int>(kCarriedOneSource)},
      "the sim is told the carried player left"
    );
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_RequestPause) == std::vector<int>{static_cast<int>(kServerSource)},
      "and its host's own orders still reach the sim"
    );
    Check(game.manager->mLocalClient->NoEjectionPending(), "the host itself stays in the game");

    // From then on the source is nobody's: not a peer's, for an order or for a second end, and not the host's.
    SCarryGame::Claim(*game.one, kCarriedOneSource);
    SCarryGame::Send(*game.one, ECmdStreamOp::CMDST_SingleStep);
    SCarryGame::Send(*game.one, ECmdStreamOp::CMDST_CommandSourceTerminated);
    game.Beat();
    Check(game.merged.Count(ECmdStreamOp::CMDST_SingleStep) == 0, "a peer can't speak for a carried player that left");
    Check(
      game.merged.Count(ECmdStreamOp::CMDST_CommandSourceTerminated) == 1, "or tell the sim a second time that it left"
    );
    {
      moho::CClientManagerImpl::CarriedOrders carried(*game.manager, kCarriedOneSource);
      Check(!carried.Active(), "and its host has nothing to send for it");
    }
    SCarryGame::Claim(*game.two, kCarriedTwoSource);
    SCarryGame::Send(*game.two, ECmdStreamOp::CMDST_Resume);
    game.Beat();
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_Resume) == std::vector<int>{static_cast<int>(kCarriedTwoSource)},
      "the other carried player is still carried"
    );
  }

  /**
   * Issue #720: a carried player's commands come to its host as a server game's player's come to the server, and
   * go into the host's own stream under the carried player's source.
   */
  void AHostTakesACarriedPlayersCommands()
  {
    using scfa::remote::net::ECommandAnswer;
    SCarryGame game;
    scfa::remote::CCarriedSeat seat(*game.manager, kCarriedOneSource);
    Check(seat.SeatIndex() < 0, "a carried player has no client in the session");
    Check(
      seat.SeatSources() == std::vector<std::uint8_t>{static_cast<std::uint8_t>(kCarriedOneSource)}, "and one source"
    );

    scfa::server::CSeatIntake intake;
    constexpr std::int32_t kCarriedUid = 7;
    intake.AddSeat(kCarriedUid, seat);
    intake.SetArmy(kCarriedUid, 0);
    scfa::remote::CViewIdMap map(0);
    constexpr std::uint32_t kSimBlip = 0x30100123u;
    const std::uint32_t viewBlip = map.EntityId(kSimBlip);
    std::vector<std::pair<std::uint64_t, ECommandAnswer>> answers;
    const auto drain = [&] {
      intake.Drain(nullptr, [&map](const std::int32_t army) -> const scfa::remote::CViewIdMap* {
        return army == 0 ? &map : nullptr;
      }, [](std::int32_t, std::uint32_t) {
        return false;
      }, [&answers](const std::int32_t uid, std::vector<std::uint8_t> message) {
        Check(uid == kCarriedUid, "the answer goes to the carried player");
        scfa::remote::net::ByteReader reader(message.data(), message.size());
        (void)reader.Byte();
        const std::uint64_t beat = reader.Varint();
        answers.emplace_back(beat, static_cast<ECommandAnswer>(reader.Byte()));
      });
    };
    const auto push = [&intake](const std::vector<std::uint8_t>& command) {
      return intake.Push(kCarriedUid, command.data(), command.size());
    };

    game.Beat();
    const std::vector<std::uint8_t> order = AttackOrder(0x00000001u, 0x03000001u, viewBlip);
    Check(push(order), "an order is taken");
    Check(push(Command(ECmdStreamOp::CMDST_RequestPause)), "and a pause");
    Check(push(Command(ECmdStreamOp::CMDST_CreateUnit)), "and a cheat");
    Check(
      push(Command(ECmdStreamOp::CMDST_SetCommandSource, {static_cast<std::uint8_t>(kSeatOneSource)})), "and a claim"
    );
    drain();
    Check(answers.size() == 4u, "every command gets an answer");
    if (answers.size() == 4u) {
      Check(answers[0].second == ECommandAnswer::Applied, "the order applied");
      Check(answers[0].first == game.manager->mLocalClient->mQueuedBeat, "in the beat its host's stream is at");
      Check(answers[1].second == ECommandAnswer::Applied, "the pause applied");
      Check(answers[2].second == ECommandAnswer::Refused, "a cheat is refused");
      Check(answers[3].second == ECommandAnswer::Refused, "and so is another player's source");
    }
    Check(seat.Refused(ECmdStreamOp::CMDST_CreateUnit) == 1u, "refusals are counted");
    game.marshaller.Resume();
    game.Beat();
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_IssueCommand) == std::vector<int>{static_cast<int>(kCarriedOneSource)},
      "the order reaches the sim under the carried player's source"
    );
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_RequestPause) == std::vector<int>{static_cast<int>(kCarriedOneSource)},
      "and so does its pause"
    );
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_Resume) == std::vector<int>{static_cast<int>(kServerSource)},
      "while its host's own order goes under the host's"
    );
    Check(game.merged.Count(ECmdStreamOp::CMDST_CreateUnit) == 0, "the cheat never reaches the sim");
    if (game.merged.mLastOrder.size() == order.size()) {
      std::uint32_t target = 0u;
      std::memcpy(&target, game.merged.mLastOrder.data() + kOrderTargetAt, sizeof(target));
      Check(target == kSimBlip, "with the sim's id for what the carried player's view numbered");
    } else {
      Check(false, "the order is the size sent");
    }

    // The carried player leaves: its host ends its source, and takes nothing more for it.
    seat.LeaveGame();
    answers.clear();
    Check(push(Command(ECmdStreamOp::CMDST_RequestPause)), "a late command still waits its turn");
    drain();
    Check(answers.size() == 1u && answers[0].second == ECommandAnswer::Refused, "and is refused");
    game.Beat();
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_CommandSourceTerminated) ==
        std::vector<int>{static_cast<int>(kCarriedOneSource)},
      "the sim is told the carried player left"
    );
    Check(game.merged.Count(ECmdStreamOp::CMDST_RequestPause) == 1, "and its late pause never reaches the sim");
    Check(game.manager->mLocalClient->NoEjectionPending(), "the host itself stays in the game");
  }

  /**
   * Issue #720: a simulating player's own game window sends its commands to the program that simulates for it, and
   * they go into that program's stream as its own.
   */
  void ASimulatingPlayersOwnGameGivesItsOrders()
  {
    using scfa::remote::net::ECommandAnswer;
    SCarryGame game;
    scfa::remote::COwnSeat seat(*game.manager, kServerSource);
    Check(seat.SeatIndex() < 0, "the player's game is not a client of the session apart from its program");
    Check(
      seat.SeatSources() == std::vector<std::uint8_t>{static_cast<std::uint8_t>(kServerSource)},
      "and gives orders for the program's own source"
    );

    scfa::server::CSeatIntake intake;
    constexpr std::int32_t kOwnUid = 5;
    intake.AddSeat(kOwnUid, seat);
    intake.SetArmy(kOwnUid, 0);
    scfa::remote::CViewIdMap map(0);
    std::vector<ECommandAnswer> answers;
    const auto drain = [&] {
      intake.Drain(nullptr, [&map](const std::int32_t army) -> const scfa::remote::CViewIdMap* {
        return army == 0 ? &map : nullptr;
      }, [](std::int32_t, std::uint32_t) {
        return false;
      }, [&answers](std::int32_t, std::vector<std::uint8_t> message) {
        scfa::remote::net::ByteReader reader(message.data(), message.size());
        (void)reader.Byte();
        (void)reader.Varint();
        answers.push_back(static_cast<ECommandAnswer>(reader.Byte()));
      });
    };
    const auto push = [&intake](const std::vector<std::uint8_t>& command) {
      return intake.Push(kOwnUid, command.data(), command.size());
    };

    game.Beat();
    Check(push(Command(ECmdStreamOp::CMDST_RequestPause)), "a pause is taken");
    Check(push(Command(ECmdStreamOp::CMDST_CreateUnit)), "and a cheat");
    drain();
    Check(answers.size() == 2u, "both get an answer");
    if (answers.size() == 2u) {
      Check(answers[0] == ECommandAnswer::Applied, "the pause applied");
      Check(answers[1] == ECommandAnswer::Refused, "a cheat is refused");
    }
    game.Beat();
    Check(
      game.SourcesOf(ECmdStreamOp::CMDST_RequestPause) == std::vector<int>{static_cast<int>(kServerSource)},
      "the pause reaches the sim under the program's own source"
    );
    Check(game.merged.Count(ECmdStreamOp::CMDST_CreateUnit) == 0, "the cheat never reaches the sim");

    // The player's game leaves: the program is told, and takes nothing more from it.
    Check(!seat.Left(), "the game is there until it says it leaves");
    seat.LeaveGame();
    Check(seat.Left(), "then the program knows");
    answers.clear();
    Check(push(Command(ECmdStreamOp::CMDST_RequestPause)), "a late command still waits its turn");
    drain();
    Check(answers.size() == 1u && answers[0] == ECommandAnswer::Refused, "and is refused");
    game.Beat();
    Check(game.merged.Count(ECmdStreamOp::CMDST_RequestPause) == 1, "so its late pause never reaches the sim");
    Check(
      game.merged.Count(ECmdStreamOp::CMDST_CommandSourceTerminated) == 0,
      "and nothing ends the source here: the program leaves the lockstep as a player does"
    );
  }

  void TheCarryPlanIsChecked()
  {
    const std::vector<std::int32_t> owners{10, 11, 12, 13};
    const auto carried = [](const std::int32_t uid, const std::int32_t host) {
      moho::SLaunchCarried entry;
      entry.uid = uid;
      entry.hostUid = host;
      return entry;
    };
    using Plan = std::vector<moho::SLaunchCarried>;
    Check(moho::CarryPlanFits(Plan{}, owners, 10), "no carried players: a plain game");
    Check(moho::CarryPlanFits(Plan{carried(12, 10), carried(13, 11)}, owners, 10), "two hosts, one carried each");
    Check(moho::CarryPlanFits(Plan{carried(12, 10), carried(13, 10)}, owners, 11), "one host carries two");
    Check(!moho::CarryPlanFits(Plan{carried(10, 11)}, owners, 10), "the local player simulates");
    Check(!moho::CarryPlanFits(Plan{carried(12, 13), carried(13, 10)}, owners, 10), "a host isn't carried itself");
    Check(!moho::CarryPlanFits(Plan{carried(12, 99)}, owners, 10), "a host is in the game");
    Check(!moho::CarryPlanFits(Plan{carried(99, 10)}, owners, 10), "a carried player is in the game");
    Check(!moho::CarryPlanFits(Plan{carried(12, 10), carried(12, 11)}, owners, 10), "and has one host");
    Check(!moho::CarryPlanFits(Plan{carried(12, 12)}, owners, 10), "which isn't itself");
  }
} // namespace

TEST(
  Carried_Players,
  TheLocalPlayersGameSendsACarriedPlayersOrders
)
{
  TheLocalPlayersGameSendsACarriedPlayersOrders();
}
TEST(
  Carried_Players,
  ASimulatingPeerSpeaksForACarriedPlayer
)
{
  ASimulatingPeerSpeaksForACarriedPlayer();
}
TEST(
  Carried_Players,
  ACarriedPlayerOutlivesItsHost
)
{
  ACarriedPlayerOutlivesItsHost();
}
TEST(
  Carried_Players,
  AnEjectedSimulatingPlayerStaysAsACarriedPlayer
)
{
  AnEjectedSimulatingPlayerStaysAsACarriedPlayer();
}
TEST(
  Carried_Players,
  EverySimulatingPlayerCountsACarriedPlayersOrders
)
{
  EverySimulatingPlayerCountsACarriedPlayersOrders();
}
TEST(
  Carried_Players,
  TheNewHostSaysACountWhenNoOtherOrderCanComeIn
)
{
  TheNewHostSaysACountWhenNoOtherOrderCanComeIn();
}
TEST(
  Carried_Players,
  AHostGivesNoMoreOrdersOfAPlayerThatWentToAnother
)
{
  AHostGivesNoMoreOrdersOfAPlayerThatWentToAnother();
}
TEST(
  Carried_Players,
  ACarriedPlayerThatLeavesEndsItsOwnSource
)
{
  ACarriedPlayerThatLeavesEndsItsOwnSource();
}
TEST(
  Carried_Players,
  AHostTakesACarriedPlayersCommands
)
{
  AHostTakesACarriedPlayersCommands();
}
TEST(
  Carried_Players,
  ASimulatingPlayersOwnGameGivesItsOrders
)
{
  ASimulatingPlayersOwnGameGivesItsOrders();
}
TEST(
  Carried_Players,
  ACarriedPlayerTakesTheSeatKeptForIt
)
{
  ACarriedPlayerTakesTheSeatKeptForIt();
}
TEST(
  Carried_Players,
  ASeatThatEndsBeforeItsFirstBeatLeavesItsPlayerCarried
)
{
  ASeatThatEndsBeforeItsFirstBeatLeavesItsPlayerCarried();
}
TEST(
  Carried_Players,
  ALeavingPlayersBeatsDecideWhetherTheSeatCanBeGiven
)
{
  ALeavingPlayersBeatsDecideWhetherTheSeatCanBeGiven();
}
TEST(
  Carried_Players,
  TheTakenSeatsPlayerLearnsWhoPlays
)
{
  TheTakenSeatsPlayerLearnsWhoPlays();
}
TEST(
  Carried_Players,
  TheCarryPlanIsChecked
)
{
  TheCarryPlanIsChecked();
}
TEST(
  Existing_Seat,
  Policy
)
{
  Policy();
}
TEST(
  Existing_Seat,
  SilentSeatsNeverHoldTheGame
)
{
  SilentSeatsNeverHoldTheGame();
}
TEST(
  Existing_Seat,
  CommandsGoInTheNextBeatUnderTheSeatsSource
)
{
  CommandsGoInTheNextBeatUnderTheSeatsSource();
}
TEST(
  Existing_Seat,
  ForgedOpsNeverReachTheSim
)
{
  ForgedOpsNeverReachTheSim();
}
TEST(
  Existing_Seat,
  EjectionEndsTheSourceAndFreesTheGame
)
{
  EjectionEndsTheSourceAndFreesTheGame();
}
TEST(
  Existing_Seat,
  TheHookRunsAheadOfEachBeat
)
{
  TheHookRunsAheadOfEachBeat();
}
TEST(
  Existing_Seat,
  TheIntakeHandsOnWhatItCanTranslate
)
{
  TheIntakeHandsOnWhatItCanTranslate();
}
TEST(
  Existing_Seat,
  LoadedCountsForTheStart
)
{
  LoadedCountsForTheStart();
}

/**
 * Plan WP2.13, WPR.51: the lobby relay (server/RoomRelay.h).
 */
namespace
{
  using scfa::server::CRoomRelay;
  using scfa::server::ERoomRelayVerdict;
  using scfa::server::SLobbyRelayLimits;

  /**
   * A Lobby frame's body: varint `to`, then `message`.
   */
  std::vector<std::uint8_t> LobbyBody(
    const std::uint32_t to,
    const std::vector<std::uint8_t>& message
  )
  {
    std::vector<std::uint8_t> body;
    scfa::remote::net::ByteWriter writer(body);
    writer.Varint(to);
    writer.Bytes(message.data(), message.size());
    return body;
  }

  struct SRelayed
  {
    ERoomRelayVerdict verdict;
    std::int32_t to = -1;
    std::vector<std::uint8_t> frame;
    std::vector<std::uint8_t> message;
  };

  SRelayed Relay(
    CRoomRelay& relay,
    const std::int32_t from,
    const std::vector<std::uint8_t>& body,
    const std::uint64_t nowUs
  )
  {
    SRelayed result{};
    std::span<const std::uint8_t> message;
    result.verdict = relay.Take(from, body, nowUs, result.to, result.frame, message);
    result.message.assign(message.begin(), message.end());
    return result;
  }
} // namespace

TEST(
  RoomRelay,
  ForwardsWithTheSenderTheServerWrites
)
{
  CRoomRelay relay;
  relay.AddParticipant(1001);
  relay.AddParticipant(1002);
  const std::vector<std::uint8_t> hello = {7u, 1u, 2u, 3u};
  const SRelayed relayed = Relay(relay, 1001, LobbyBody(1002, hello), 1'000'000u);
  ASSERT_EQ(relayed.verdict, ERoomRelayVerdict::Forward);
  EXPECT_EQ(relayed.to, 1002);
  std::vector<std::uint8_t> expected;
  scfa::remote::net::ByteWriter writer(expected);
  writer.Byte(static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::Lobby));
  writer.Varint(1001u);
  writer.Bytes(hello.data(), hello.size());
  EXPECT_EQ(relayed.frame, expected);

  // Uid 0 is the server, the lobby's host.
  const SRelayed toServer = Relay(relay, 1002, LobbyBody(0, hello), 1'000'000u);
  EXPECT_EQ(toServer.verdict, ERoomRelayVerdict::ToServer);
  EXPECT_EQ(toServer.message, hello);
  const std::vector<std::uint8_t> fromServer = CRoomRelay::FrameFromServer(hello);
  EXPECT_EQ(
    fromServer,
    (std::vector<std::uint8_t>{static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::Lobby), 0u, 7u, 1u, 2u, 3u})
  );
}

TEST(
  RoomRelay,
  OnlyBetweenParticipants
)
{
  CRoomRelay relay;
  relay.AddParticipant(1001);
  relay.AddParticipant(1002);
  const std::vector<std::uint8_t> hello = {1u};
  EXPECT_EQ(Relay(relay, 999, LobbyBody(1001, hello), 1u).verdict, ERoomRelayVerdict::UnknownSender);
  EXPECT_EQ(Relay(relay, 1001, LobbyBody(1003, hello), 1u).verdict, ERoomRelayVerdict::UnknownTarget);
  EXPECT_EQ(Relay(relay, 1001, LobbyBody(1001, hello), 1u).verdict, ERoomRelayVerdict::UnknownTarget);
  relay.RemoveParticipant(1002);
  EXPECT_EQ(Relay(relay, 1001, LobbyBody(1002, hello), 1u).verdict, ERoomRelayVerdict::UnknownTarget);
  EXPECT_EQ(Relay(relay, 1002, LobbyBody(1001, hello), 1u).verdict, ERoomRelayVerdict::UnknownSender);
}

TEST(
  RoomRelay,
  MalformedFramesAreDropped
)
{
  CRoomRelay relay;
  relay.AddParticipant(1001);
  relay.AddParticipant(1002);
  EXPECT_EQ(Relay(relay, 1001, {}, 1u).verdict, ERoomRelayVerdict::Malformed);                  // nothing
  EXPECT_EQ(Relay(relay, 1001, LobbyBody(1002, {}), 1u).verdict, ERoomRelayVerdict::Malformed); // no message
  EXPECT_EQ(Relay(relay, 1001, {0xEAu, 0x87u}, 1u).verdict, ERoomRelayVerdict::Malformed);      // a uid cut short
  EXPECT_EQ(
    Relay(relay, 1001, {0xEAu, 0x87u, 0x80u, 0x00u, 5u}, 1u).verdict, ERoomRelayVerdict::Malformed
  ); // a long form
  EXPECT_EQ(
    Relay(relay, 1001, {0xFFu, 0xFFu, 0xFFu, 0xFFu, 0x0Fu, 5u}, 1u).verdict, ERoomRelayVerdict::Malformed
  ); // past 31 bits
}

TEST(
  RoomRelay,
  CapsEachSendersSizeAndRate
)
{
  SLobbyRelayLimits limits;
  limits.maxMessageBytes = 100;
  limits.bytesPerSecond = 1000.0;
  limits.burstBytes = 2000.0;
  limits.messagesPerSecond = 10.0;
  limits.burstMessages = 5.0;
  CRoomRelay relay(limits);
  relay.AddParticipant(1001);
  relay.AddParticipant(1002);
  relay.AddParticipant(1003);
  EXPECT_EQ(
    Relay(relay, 1001, LobbyBody(1002, std::vector<std::uint8_t>(101u, 1u)), 1'000'000u).verdict,
    ERoomRelayVerdict::TooLarge
  );

  // Five messages at once, then the sixth waits for the bucket to fill (10 a second: 0.1 s each).
  const std::vector<std::uint8_t> small(10u, 1u);
  for (int i = 0; i < 5; ++i) {
    EXPECT_EQ(Relay(relay, 1001, LobbyBody(1002, small), 1'000'000u).verdict, ERoomRelayVerdict::Forward) << i;
  }
  EXPECT_EQ(Relay(relay, 1001, LobbyBody(1002, small), 1'000'000u).verdict, ERoomRelayVerdict::TooFast);
  EXPECT_EQ(Relay(relay, 1001, LobbyBody(1002, small), 1'050'000u).verdict, ERoomRelayVerdict::TooFast);
  EXPECT_EQ(Relay(relay, 1001, LobbyBody(1002, small), 1'110'000u).verdict, ERoomRelayVerdict::Forward);
  // Another sender has a bucket of its own.
  EXPECT_EQ(Relay(relay, 1003, LobbyBody(1002, small), 1'110'000u).verdict, ERoomRelayVerdict::Forward);

  // Bytes: 2000 at once, then 1000 a second; messages plentiful, so only bytes run out.
  SLobbyRelayLimits byteLimits = limits;
  byteLimits.messagesPerSecond = 1000.0;
  byteLimits.burstMessages = 1000.0;
  CRoomRelay bytes(byteLimits);
  bytes.AddParticipant(1001);
  bytes.AddParticipant(1002);
  const std::vector<std::uint8_t> big(100u, 1u);
  int sent = 0;
  std::uint64_t now = 10'000'000u;
  for (int i = 0; i < 80; ++i, now += 50'000u) { // 2000 bytes a second asked for, over 3.95 s
    sent += Relay(bytes, 1001, LobbyBody(1002, big), now).verdict == ERoomRelayVerdict::Forward ? 1 : 0;
  }
  // The 2000-byte burst plus 3.95 s at 1000 a second: about 5950 bytes, 59 of the 80 messages.
  EXPECT_GE(sent, 57);
  EXPECT_LE(sent, 61);
  EXPECT_EQ(bytes.Count(ERoomRelayVerdict::TooFast), static_cast<std::uint64_t>(80 - sent));
}

TEST(
  RoomRelay,
  ClosedAtLaunch
)
{
  CRoomRelay relay;
  relay.AddParticipant(1001);
  relay.AddParticipant(1002);
  relay.Close();
  EXPECT_FALSE(relay.Open());
  EXPECT_EQ(Relay(relay, 1001, LobbyBody(1002, {1u}), 1u).verdict, ERoomRelayVerdict::Closed);
  EXPECT_EQ(Relay(relay, 1001, LobbyBody(0, {1u}), 1u).verdict, ERoomRelayVerdict::Closed);
  EXPECT_EQ(relay.Count(ERoomRelayVerdict::Closed), 2u);
}

/**
 * Plan WPR.49: the lobby's script data as the relay reads it (server/RoomScriptData.h).
 */
namespace
{
  using scfa::server::SLuaBytesValue;

  SLuaBytesValue LuaString(
    const std::string& text
  )
  {
    SLuaBytesValue value;
    value.kind = SLuaBytesValue::EKind::String;
    value.text = text;
    return value;
  }

  SLuaBytesValue LuaNumber(
    const float number
  )
  {
    SLuaBytesValue value;
    value.kind = SLuaBytesValue::EKind::Number;
    std::memcpy(value.raw, &number, sizeof(number));
    return value;
  }

  SLuaBytesValue LuaTable(
    std::vector<std::pair<SLuaBytesValue, SLuaBytesValue>> pairs
  )
  {
    SLuaBytesValue value;
    value.kind = SLuaBytesValue::EKind::Table;
    for (auto& [key, item] : pairs) {
      value.keys.push_back(std::move(key));
      value.values.push_back(std::move(item));
    }
    return value;
  }

  std::vector<std::uint8_t> LuaBytes(
    const SLuaBytesValue& value
  )
  {
    std::vector<std::uint8_t> bytes;
    scfa::server::WriteLuaBytes(value, bytes);
    return bytes;
  }

  /**
   * A whole `CMatchLobby` message: type, 16-bit whole size, payload.
   */
  std::vector<std::uint8_t> LobbyMessage(
    const moho::EMatchLobbyMsg type,
    const std::vector<std::uint8_t>& payload
  )
  {
    const std::size_t size = 3u + payload.size();
    std::vector<std::uint8_t> message = {
      static_cast<std::uint8_t>(type), static_cast<std::uint8_t>(size), static_cast<std::uint8_t>(size >> 8u)
    };
    message.insert(message.end(), payload.begin(), payload.end());
    return message;
  }

  /**
   * The value of `key` in the `Options` (or `GameInfo.GameOptions`) of script data, as a string.
   */
  std::string OptionIn(
    const std::vector<std::uint8_t>& payload,
    const std::string& key
  )
  {
    SLuaBytesValue root;
    if (!scfa::server::ParseLuaBytes(payload, root)) {
      return "<unreadable>";
    }
    SLuaBytesValue* options = root.Field("Options");
    if (options == nullptr) {
      SLuaBytesValue* const info = root.Field("GameInfo");
      options = info != nullptr ? info->Field("GameOptions") : nullptr;
    }
    const SLuaBytesValue* const value = options != nullptr ? options->Field(key) : nullptr;
    return value == nullptr ? "<none>" : value->text;
  }
} // namespace

TEST(
  RoomScriptData,
  ReadsAndWritesTheLobbysByteForm
)
{
  const SLuaBytesValue value = LuaTable(
    {{LuaString("Type"), LuaString("GameOptions")}, {LuaNumber(1.0f), LuaTable({{LuaString("a"), SLuaBytesValue{}}})}}
  );
  const std::vector<std::uint8_t> bytes = LuaBytes(value);
  // tag 4, "Type" string, "GameOptions" string, number 1.0f, table {a = nil}, end.
  EXPECT_EQ(bytes.front(), 4u);
  EXPECT_EQ(bytes.back(), 5u);
  SLuaBytesValue back;
  ASSERT_TRUE(scfa::server::ParseLuaBytes(bytes, back));
  EXPECT_EQ(LuaBytes(back), bytes);
  ASSERT_NE(back.Field("Type"), nullptr);
  EXPECT_TRUE(back.Field("Type")->IsString("GameOptions"));

  // Cut short, bytes left over, an unknown tag, nesting past the limit: not one value.
  EXPECT_FALSE(scfa::server::ParseLuaBytes(std::span<const std::uint8_t>(bytes).first(bytes.size() - 1u), back));
  std::vector<std::uint8_t> longer = bytes;
  longer.push_back(2u);
  EXPECT_FALSE(scfa::server::ParseLuaBytes(longer, back));
  EXPECT_FALSE(scfa::server::ParseLuaBytes(std::vector<std::uint8_t>{9u}, back));
  std::vector<std::uint8_t> deep;
  for (int i = 0; i < 40; ++i) {
    deep.insert(deep.end(), {4u, 1u, 'k', 0u});
  }
  deep.push_back(2u);
  deep.insert(deep.end(), 40u, 5u);
  EXPECT_FALSE(scfa::server::ParseLuaBytes(deep, back));
}

/**
 * Plan WP15.4: the server's pause count written into a `Sync` table's bytes, nothing else of it changed.
 */
TEST(
  RoomScriptData,
  SetTableNumberChangesOneNumber
)
{
  const std::vector<std::uint8_t> sync = LuaBytes(LuaTable(
    {{LuaString("PausedBy"), LuaNumber(2.0f)},
     {LuaString("TimeoutsRemaining"), LuaNumber(-1.0f)},
     {LuaString("Score"), LuaTable({{LuaString("x"), LuaString("y")}})}}
  ));
  std::vector<std::uint8_t> out;
  ASSERT_TRUE(scfa::server::SetTableNumber(sync, "TimeoutsRemaining", 3.0f, out));
  EXPECT_EQ(out.size(), sync.size());
  SLuaBytesValue back;
  ASSERT_TRUE(scfa::server::ParseLuaBytes(out, back));
  float value = 0.0f;
  std::memcpy(&value, back.Field("TimeoutsRemaining")->raw, sizeof(value));
  EXPECT_EQ(value, 3.0f);
  std::memcpy(&value, back.Field("PausedBy")->raw, sizeof(value));
  EXPECT_EQ(value, 2.0f);
  ASSERT_NE(back.Field("Score"), nullptr);
  EXPECT_TRUE(back.Field("Score")->Field("x")->IsString("y"));
  // A key that isn't there, or isn't a number, and bytes that don't read: nothing written.
  std::vector<std::uint8_t> untouched = {7u};
  EXPECT_FALSE(scfa::server::SetTableNumber(sync, "Missing", 1.0f, untouched));
  EXPECT_FALSE(scfa::server::SetTableNumber(sync, "Score", 1.0f, untouched));
  EXPECT_FALSE(scfa::server::SetTableNumber(std::vector<std::uint8_t>{4u, 1u}, "TimeoutsRemaining", 1.0f, untouched));
  EXPECT_EQ(untouched, (std::vector<std::uint8_t>{7u}));
}

TEST(
  RoomScriptData,
  PinnedOptionsGetTheMatchsValues
)
{
  const scfa::server::SPinnedOptions pinned = {
    {"Victory", LuaBytes(LuaString("demoralization"))}, {"Share", LuaBytes(LuaString("FullShare"))}
  };

  // A host's change of a pinned option and of a free one: the pinned one goes back to the match's.
  std::vector<std::uint8_t> options = LuaBytes(LuaTable(
    {{LuaString("Type"), LuaString("GameOptions")},
     {LuaString("Options"),
      LuaTable({{LuaString("Victory"), LuaString("sandbox")}, {LuaString("UnitCap"), LuaString("500")}})}}
  ));
  EXPECT_TRUE(scfa::server::PinGameOptions(options, pinned));
  EXPECT_EQ(OptionIn(options, "Victory"), "demoralization");
  EXPECT_EQ(OptionIn(options, "UnitCap"), "500");
  EXPECT_EQ(OptionIn(options, "Share"), "<none>"); // a change names only what it changes
  // Already the match's: left as it is.
  EXPECT_FALSE(scfa::server::PinGameOptions(options, pinned));

  // The whole game state a joiner gets: every pinned option, those the host left out too.
  std::vector<std::uint8_t> info = LuaBytes(LuaTable(
    {{LuaString("Type"), LuaString("GameInfo")},
     {LuaString("GameInfo"),
      LuaTable({{LuaString("GameOptions"), LuaTable({{LuaString("Victory"), LuaString("assassination")}})}})}}
  ));
  EXPECT_TRUE(scfa::server::PinGameOptions(info, pinned));
  EXPECT_EQ(OptionIn(info, "Victory"), "demoralization");
  EXPECT_EQ(OptionIn(info, "Share"), "FullShare");

  // Anything else, readable or not, isn't touched.
  std::vector<std::uint8_t> chat =
    LuaBytes(LuaTable({{LuaString("Type"), LuaString("Chat")}, {LuaString("Victory"), LuaString("x")}}));
  const std::vector<std::uint8_t> chatBefore = chat;
  EXPECT_FALSE(scfa::server::PinGameOptions(chat, pinned));
  EXPECT_EQ(chat, chatBefore);
  std::vector<std::uint8_t> garbage = {104u, 105u, 33u};
  EXPECT_FALSE(scfa::server::PinGameOptions(garbage, pinned));
}

/**
 * Plan WP17.6: an organiser-run lobby's player readies up and nothing else.
 */
namespace
{
  SLuaBytesValue LuaBoolean(
    const bool value
  )
  {
    SLuaBytesValue out;
    out.kind = SLuaBytesValue::EKind::Boolean;
    out.raw[0] = value ? 1u : 0u;
    return out;
  }

  std::vector<std::uint8_t> PlayerOptions(
    std::vector<std::pair<SLuaBytesValue, SLuaBytesValue>> options
  )
  {
    return LuaBytes(LuaTable(
      {{LuaString("Type"), LuaString("PlayerOptions")},
       {LuaString("Slot"), LuaNumber(1.0f)},
       {LuaString("Options"), LuaTable(std::move(options))}}
    ));
  }
} // namespace

TEST(
  RoomScriptData,
  APlayersOwnOptionsKeepOnlyReady
)
{
  using scfa::server::EPlayerScript;
  // Faction and team go; Ready stays, and so does the rest of the message.
  std::vector<std::uint8_t> mixed = PlayerOptions(
    {{LuaString("Faction"), LuaNumber(3.0f)},
     {LuaString("Ready"), LuaBoolean(true)},
     {LuaString("Team"), LuaNumber(2.0f)}}
  );
  EXPECT_EQ(scfa::server::LimitPlayerScript(mixed), EPlayerScript::Rewritten);
  SLuaBytesValue back;
  ASSERT_TRUE(scfa::server::ParseLuaBytes(mixed, back));
  ASSERT_NE(back.Field("Options"), nullptr);
  EXPECT_EQ(back.Field("Options")->keys.size(), 1u);
  ASSERT_NE(back.Field("Options")->Field("Ready"), nullptr);
  EXPECT_EQ(back.Field("Options")->Field("Ready")->raw[0], 1u);
  EXPECT_NE(back.Field("Slot"), nullptr);
  // Ready alone: as it was.
  std::vector<std::uint8_t> ready = PlayerOptions({{LuaString("Ready"), LuaBoolean(false)}});
  const std::vector<std::uint8_t> readyBefore = ready;
  EXPECT_EQ(scfa::server::LimitPlayerScript(ready), EPlayerScript::Unchanged);
  EXPECT_EQ(ready, readyBefore);
  // Nothing but a colour: nothing left to send.
  std::vector<std::uint8_t> colour = PlayerOptions({{LuaString("PlayerColor"), LuaNumber(4.0f)}});
  EXPECT_EQ(scfa::server::LimitPlayerScript(colour), EPlayerScript::Refused);
  // The requests to the host.
  for (const char* const request :
       {"MovePlayer", "RequestColor", "RequestConvertToObserver", "RequestConvertToPlayer"}) {
    std::vector<std::uint8_t> asked =
      LuaBytes(LuaTable({{LuaString("Type"), LuaString(request)}, {LuaString("RequestedSlot"), LuaNumber(2.0f)}}));
    EXPECT_EQ(scfa::server::LimitPlayerScript(asked), EPlayerScript::Refused) << request;
  }
  // What only the host sends, and what nobody knows.
  for (const char* const type :
       {"Peer_Really_Disconnected", "GameOptions", "ClearSlot", "SlotMove", "SystemMessage", "Other"}) {
    std::vector<std::uint8_t> sent =
      LuaBytes(LuaTable({{LuaString("Type"), LuaString(type)}, {LuaString("Slot"), LuaNumber(2.0f)}}));
    EXPECT_EQ(scfa::server::LimitPlayerScript(sent), EPlayerScript::Refused) << type;
  }
  // Chat and the rest of what a player's lobby sends goes as it is.
  for (const char* const type :
       {"PublicChat", "PrivateChat", "CPUBenchmark", "SetAvailableMods", "MissingMap", "ScfaRestoreHave"}) {
    std::vector<std::uint8_t> sent =
      LuaBytes(LuaTable({{LuaString("Type"), LuaString(type)}, {LuaString("Text"), LuaString("gl hf")}}));
    EXPECT_EQ(scfa::server::LimitPlayerScript(sent), EPlayerScript::Unchanged) << type;
  }
  std::vector<std::uint8_t> garbage = {104u, 105u, 33u};
  EXPECT_EQ(scfa::server::LimitPlayerScript(garbage), EPlayerScript::Refused);
}

/**
 * A joining player's lobby says who they are, not where they sit.
 */
TEST(
  RoomScriptData,
  JoiningSetsNoSlotOrTeam
)
{
  using scfa::server::EPlayerScript;
  const auto join = [](std::vector<std::pair<SLuaBytesValue, SLuaBytesValue>> options) {
    return LuaBytes(LuaTable(
      {{LuaString("Type"), LuaString("AddPlayer")}, {LuaString("PlayerOptions"), LuaTable(std::move(options))}}
    ));
  };
  std::vector<std::uint8_t> plain =
    join({{LuaString("PlayerName"), LuaString("a")}, {LuaString("NG"), LuaNumber(5.0f)}});
  EXPECT_EQ(scfa::server::LimitPlayerScript(plain), EPlayerScript::Unchanged);
  std::vector<std::uint8_t> more = join(
    {{LuaString("PlayerName"), LuaString("a")},
     {LuaString("Team"), LuaNumber(2.0f)},
     {LuaString("StartSpot"), LuaNumber(1.0f)}}
  );
  EXPECT_EQ(scfa::server::LimitPlayerScript(more), EPlayerScript::Rewritten);
  SLuaBytesValue back;
  ASSERT_TRUE(scfa::server::ParseLuaBytes(more, back));
  ASSERT_NE(back.Field("PlayerOptions"), nullptr);
  EXPECT_EQ(back.Field("PlayerOptions")->keys.size(), 1u);
}

/**
 * Lua keeps the last value of a key written twice, a reader here the first: such a table isn't read at all.
 */
TEST(
  RoomScriptData,
  AKeyTwiceIsRefused
)
{
  std::vector<std::uint8_t> twice =
    LuaBytes(LuaTable({{LuaString("Type"), LuaString("PublicChat")}, {LuaString("Type"), LuaString("MovePlayer")}}));
  SLuaBytesValue out;
  EXPECT_FALSE(scfa::server::ParseLuaBytes(twice, out));
  EXPECT_EQ(scfa::server::LimitPlayerScript(twice), scfa::server::EPlayerScript::Refused);
  // 0 and -0 are one key too; a number and a string that look alike are two.
  EXPECT_FALSE(
    scfa::server::ParseLuaBytes(
      LuaBytes(LuaTable({{LuaNumber(0.0f), LuaNumber(1.0f)}, {LuaNumber(-0.0f), LuaNumber(2.0f)}})), out
    )
  );
  EXPECT_TRUE(
    scfa::server::ParseLuaBytes(
      LuaBytes(LuaTable({{LuaNumber(1.0f), LuaNumber(1.0f)}, {LuaString("1"), LuaNumber(2.0f)}})), out
    )
  );
}

TEST(
  RoomRelay,
  OrganisedLobbysPlayersOnlyReadyUp
)
{
  CRoomRelay relay;
  relay.AddParticipant(1001);
  relay.AddParticipant(1002);
  relay.SetHost(1001);
  const auto script = [](const std::vector<std::uint8_t>& payload) {
    return LobbyMessage(moho::EMatchLobbyMsg::LOBMSG_BroadcastScriptData, payload);
  };
  // A player's move request: dropped and counted.
  const std::vector<std::uint8_t> move =
    LuaBytes(LuaTable({{LuaString("Type"), LuaString("MovePlayer")}, {LuaString("RequestedSlot"), LuaNumber(1.0f)}}));
  EXPECT_EQ(Relay(relay, 1002, LobbyBody(1001, script(move)), 1u).verdict, ERoomRelayVerdict::Locked);
  EXPECT_EQ(relay.Count(ERoomRelayVerdict::Locked), 1u);
  // A player's faction and ready: on with Ready alone.
  const SRelayed options = Relay(
    relay,
    1002,
    LobbyBody(
      1001, script(PlayerOptions({{LuaString("Faction"), LuaNumber(2.0f)}, {LuaString("Ready"), LuaBoolean(true)}}))
    ),
    1u
  );
  ASSERT_EQ(options.verdict, ERoomRelayVerdict::Forward);
  // The frame: the Lobby kind, the sender's uid (two varint bytes for 1002), then the message as it goes on.
  const std::vector<std::uint8_t> forwarded(options.frame.begin() + 3, options.frame.end());
  ASSERT_GT(forwarded.size(), 3u);
  EXPECT_EQ(forwarded.size(), static_cast<std::size_t>(forwarded[1]) | (static_cast<std::size_t>(forwarded[2]) << 8u));
  SLuaBytesValue back;
  ASSERT_TRUE(scfa::server::ParseLuaBytes(std::span<const std::uint8_t>(forwarded).subspan(3u), back));
  EXPECT_EQ(back.Field("Options")->keys.size(), 1u);
  EXPECT_NE(back.Field("Options")->Field("Ready"), nullptr);
  EXPECT_EQ(relay.PlayerOptionsLimited(), 1u);
  // The host's own messages, chat and the rest go as they are.
  const std::vector<std::uint8_t> hostMove = script(PlayerOptions({{LuaString("Faction"), LuaNumber(2.0f)}}));
  const SRelayed host = Relay(relay, 1001, LobbyBody(1002, hostMove), 1u);
  EXPECT_EQ(std::vector<std::uint8_t>(host.frame.begin() + 3, host.frame.end()), hostMove);
  const std::vector<std::uint8_t> chat = script(LuaBytes(LuaTable({{LuaString("Type"), LuaString("PublicChat")}})));
  const SRelayed chatted = Relay(relay, 1002, LobbyBody(1001, chat), 1u);
  EXPECT_EQ(std::vector<std::uint8_t>(chatted.frame.begin() + 3, chatted.frame.end()), chat);
  // Script data that doesn't read to its end, or whose header says another size: from nobody, the host included.
  std::vector<std::uint8_t> trailing =
    LuaBytes(LuaTable({{LuaString("Type"), LuaString("MovePlayer")}, {LuaString("RequestedSlot"), LuaNumber(1.0f)}}));
  trailing.push_back(0u);
  EXPECT_EQ(Relay(relay, 1002, LobbyBody(1001, script(trailing)), 1u).verdict, ERoomRelayVerdict::Malformed);
  EXPECT_EQ(Relay(relay, 1001, LobbyBody(1002, script(trailing)), 1u).verdict, ERoomRelayVerdict::Malformed);
  std::vector<std::uint8_t> otherSize = chat;
  otherSize[1] = static_cast<std::uint8_t>(otherSize[1] + 1u);
  EXPECT_EQ(Relay(relay, 1002, LobbyBody(1001, otherSize), 1u).verdict, ERoomRelayVerdict::Malformed);
  // A player-hosted lobby's players change what they like.
  CRoomRelay player;
  player.SetControl(scfa::server::ERoomControl::Player);
  player.AddParticipant(1001);
  player.AddParticipant(1002);
  player.SetHost(1001);
  EXPECT_EQ(Relay(player, 1002, LobbyBody(1001, script(move)), 1u).verdict, ERoomRelayVerdict::Forward);
}

/**
 * Plan WP17.2: where each participant sits (as the host's lobby says) and who is ready, for the control service.
 */
TEST(
  RoomRelay,
  ReadsSlotsAndReadyForTheControlService
)
{
  CRoomRelay relay;
  relay.AddParticipant(1001);
  relay.AddParticipant(1002);
  relay.SetHost(1001);
  const auto script = [](const std::vector<std::uint8_t>& payload) {
    return LobbyMessage(moho::EMatchLobbyMsg::LOBMSG_BroadcastScriptData, payload);
  };
  const auto readyAt = [](const float slot, const bool ready) {
    return LuaBytes(LuaTable(
      {{LuaString("Type"), LuaString("PlayerOptions")},
       {LuaString("Slot"), LuaNumber(slot)},
       {LuaString("Options"), LuaTable({{LuaString("Ready"), LuaBoolean(ready)}})}}
    ));
  };
  EXPECT_EQ(relay.LobbySlotOf(1002), 0);
  EXPECT_FALSE(relay.ReadyOf(1002).has_value());
  // The host seats 1002 (`SlotAssigned`, OwnerID as lobby.lua's string) and tells it the whole game (`GameInfo`).
  const std::vector<std::uint8_t> assigned = LuaBytes(LuaTable(
    {{LuaString("Type"), LuaString("SlotAssigned")},
     {LuaString("Slot"), LuaNumber(3.0f)},
     {LuaString("Options"), LuaTable({{LuaString("OwnerID"), LuaString("1002")}})}}
  ));
  EXPECT_EQ(Relay(relay, 1001, LobbyBody(1002, script(assigned)), 1u).verdict, ERoomRelayVerdict::Forward);
  EXPECT_EQ(relay.LobbySlotOf(1002), 3);
  const std::vector<std::uint8_t> info = LuaBytes(LuaTable(
    {{LuaString("Type"), LuaString("GameInfo")},
     {LuaString("GameInfo"),
      LuaTable(
        {{LuaString("PlayerOptions"),
          LuaTable(
            {{LuaNumber(1.0f), LuaTable({{LuaString("OwnerID"), LuaString("1001")}})},
             {LuaNumber(2.0f), LuaTable({{LuaString("OwnerID"), LuaString("1002")}})}}
          )}}
      )}}
  ));
  EXPECT_EQ(
    Relay(relay, 1001, LobbyBody(1002, LobbyMessage(moho::EMatchLobbyMsg::LOBMSG_DirectScriptData, info)), 2u).verdict,
    ERoomRelayVerdict::Forward
  );
  EXPECT_EQ(relay.LobbySlotOf(1001), 1);
  EXPECT_EQ(relay.LobbySlotOf(1002), 2);
  // A player can't seat anyone.
  const std::vector<std::uint8_t> claimed = LuaBytes(LuaTable(
    {{LuaString("Type"), LuaString("SlotMove")},
     {LuaString("NewSlot"), LuaNumber(1.0f)},
     {LuaString("Options"), LuaTable({{LuaString("OwnerID"), LuaString("1002")}})}}
  ));
  (void)Relay(relay, 1002, LobbyBody(1001, script(claimed)), 3u);
  EXPECT_EQ(relay.LobbySlotOf(1002), 2);
  // 1002 readies up (its own options; the Slot it names doesn't matter); the host sets 1002's slot back to not ready
  // and readies itself; the same state again is no change.
  (void)Relay(relay, 1002, LobbyBody(1001, script(readyAt(7.0f, true))), 4u);
  EXPECT_EQ(relay.ReadyOf(1002), std::optional<bool>(true));
  (void)Relay(relay, 1001, LobbyBody(1002, script(readyAt(2.0f, false))), 5u);
  (void)Relay(relay, 1001, LobbyBody(1002, script(readyAt(1.0f, true))), 6u);
  (void)Relay(relay, 1001, LobbyBody(1002, script(readyAt(1.0f, true))), 7u);
  // The host's message for a slot nobody sits in counts for nobody.
  (void)Relay(relay, 1001, LobbyBody(1002, script(readyAt(5.0f, true))), 8u);
  EXPECT_EQ(relay.ReadyOf(1002), std::optional<bool>(false));
  EXPECT_EQ(relay.ReadyOf(1001), std::optional<bool>(true));
  const std::vector<std::pair<std::int32_t, bool>> changes = relay.TakeReadyChanges();
  const std::vector<std::pair<std::int32_t, bool>> expected = {{1002, true}, {1002, false}, {1001, true}};
  EXPECT_EQ(changes, expected);
  EXPECT_TRUE(relay.TakeReadyChanges().empty());
}

/**
 * The flag: each player's Country as the host's slot messages carry it (FAF's lobby script sets it from the player's
 * own /country), for the control service and dashboard; nobody but the host sets it, and only a 2-3 letter code.
 */
TEST(
  RoomRelay,
  ReadsEachPlayersCountryFromTheHost
)
{
  CRoomRelay relay;
  relay.AddParticipant(1001);
  relay.AddParticipant(1002);
  relay.SetHost(1001);
  const auto script = [](const std::vector<std::uint8_t>& payload) {
    return LobbyMessage(moho::EMatchLobbyMsg::LOBMSG_BroadcastScriptData, payload);
  };
  const auto assigned = [](const char* const owner, const char* const country) {
    return LuaBytes(LuaTable(
      {{LuaString("Type"), LuaString("SlotAssigned")},
       {LuaString("Slot"), LuaNumber(2.0f)},
       {LuaString("Options"),
        LuaTable({{LuaString("OwnerID"), LuaString(owner)}, {LuaString("Country"), LuaString(country)}})}}
    ));
  };
  EXPECT_EQ(relay.CountryOf(1002), "");
  (void)Relay(relay, 1001, LobbyBody(1002, script(assigned("1002", "ru"))), 1u);
  EXPECT_EQ(relay.CountryOf(1002), "RU");
  // The whole game from the host: both players' codes.
  const std::vector<std::uint8_t> info = LuaBytes(LuaTable(
    {{LuaString("Type"), LuaString("GameInfo")},
     {LuaString("GameInfo"),
      LuaTable(
        {{LuaString("PlayerOptions"),
          LuaTable(
            {{LuaNumber(1.0f),
              LuaTable({{LuaString("OwnerID"), LuaString("1001")}, {LuaString("Country"), LuaString("DE")}})},
             {LuaNumber(2.0f),
              LuaTable({{LuaString("OwnerID"), LuaString("1002")}, {LuaString("Country"), LuaString("UA")}})}}
          )}}
      )}}
  ));
  (void)Relay(relay, 1001, LobbyBody(1002, LobbyMessage(moho::EMatchLobbyMsg::LOBMSG_DirectScriptData, info)), 2u);
  EXPECT_EQ(relay.CountryOf(1001), "DE");
  EXPECT_EQ(relay.CountryOf(1002), "UA");
  // A player's own message changes nothing; nor does a code that isn't 2-3 letters.
  (void)Relay(relay, 1002, LobbyBody(1001, script(assigned("1002", "FR"))), 3u);
  EXPECT_EQ(relay.CountryOf(1002), "UA");
  (void)Relay(relay, 1001, LobbyBody(1002, script(assigned("1002", "<b>"))), 4u);
  (void)Relay(relay, 1001, LobbyBody(1002, script(assigned("1002", "FRANCE"))), 5u);
  EXPECT_EQ(relay.CountryOf(1002), "UA");
}

TEST(
  RoomRelay,
  EjectsOfParticipantsNeverArrive
)
{
  CRoomRelay relay;
  relay.AddParticipant(1001);
  relay.AddParticipant(1002);
  const std::vector<std::uint8_t> reason = {'K', 'i', 'c', 'k', 0u};
  EXPECT_EQ(
    Relay(relay, 1001, LobbyBody(1002, LobbyMessage(moho::EMatchLobbyMsg::LOBMSG_Rejected, reason)), 1u).verdict,
    ERoomRelayVerdict::EjectIgnored
  );
  EXPECT_EQ(
    Relay(
      relay, 1001, LobbyBody(1002, LobbyMessage(moho::EMatchLobbyMsg::LOBMSG_DeletePeer, {0xEAu, 0x03u, 0u, 0u})), 1u
    )
      .verdict,
    ERoomRelayVerdict::EjectIgnored
  );
  EXPECT_EQ(relay.Count(ERoomRelayVerdict::EjectIgnored), 2u);
  // The rest of the lobby's talk goes on.
  EXPECT_EQ(
    Relay(
      relay,
      1001,
      LobbyBody(1002, LobbyMessage(moho::EMatchLobbyMsg::LOBMSG_EstablishedPeers, {0xFFu, 0xFFu, 0xFFu, 0xFFu})),
      1u
    )
      .verdict,
    ERoomRelayVerdict::Forward
  );
}

/**
 * Plan WP17.1: a player-hosted lobby's host keeps a host's powers; nobody else gets them.
 */
TEST(
  RoomRelay,
  PlayerHostedLobbyLetsOnlyTheHostEject
)
{
  CRoomRelay relay;
  relay.SetControl(scfa::server::ERoomControl::Player);
  relay.AddParticipant(1001);
  relay.AddParticipant(1002);
  relay.AddParticipant(1003);
  const std::vector<std::uint8_t> reason = {'K', 'i', 'c', 'k', 0u};
  const std::vector<std::uint8_t> kick = LobbyMessage(moho::EMatchLobbyMsg::LOBMSG_Rejected, reason);
  // No host known yet: dropped.
  EXPECT_EQ(Relay(relay, 1001, LobbyBody(1002, kick), 1u).verdict, ERoomRelayVerdict::EjectIgnored);
  relay.SetHost(1001);
  const SRelayed fromHost = Relay(relay, 1001, LobbyBody(1002, kick), 1u);
  EXPECT_EQ(fromHost.verdict, ERoomRelayVerdict::EjectForwarded);
  EXPECT_EQ(fromHost.to, 1002);
  EXPECT_EQ(fromHost.message, kick);
  // Another participant can't eject, the host's notice to the others goes, and after a succession the old host can't.
  EXPECT_EQ(Relay(relay, 1003, LobbyBody(1002, kick), 1u).verdict, ERoomRelayVerdict::EjectIgnored);
  EXPECT_EQ(
    Relay(
      relay, 1001, LobbyBody(1003, LobbyMessage(moho::EMatchLobbyMsg::LOBMSG_DeletePeer, {0xEAu, 0x03u, 0u, 0u})), 1u
    )
      .verdict,
    ERoomRelayVerdict::EjectForwarded
  );
  relay.SetHost(1003);
  EXPECT_EQ(Relay(relay, 1001, LobbyBody(1002, kick), 1u).verdict, ERoomRelayVerdict::EjectIgnored);
  EXPECT_EQ(Relay(relay, 1003, LobbyBody(1002, kick), 1u).verdict, ERoomRelayVerdict::EjectForwarded);
  EXPECT_EQ(relay.Count(ERoomRelayVerdict::EjectIgnored), 3u);
  EXPECT_EQ(relay.Count(ERoomRelayVerdict::EjectForwarded), 3u);

  // Nothing is pinned in a player-hosted lobby: the host's options go as sent.
  relay.PinOptions({{"Victory", LuaBytes(LuaString("demoralization"))}});
  const std::vector<std::uint8_t> payload = LuaBytes(LuaTable(
    {{LuaString("Type"), LuaString("GameOptions")},
     {LuaString("Options"), LuaTable({{LuaString("Victory"), LuaString("sandbox")}})}}
  ));
  const std::vector<std::uint8_t> options = LobbyMessage(moho::EMatchLobbyMsg::LOBMSG_BroadcastScriptData, payload);
  const SRelayed sent = Relay(relay, 1003, LobbyBody(1002, options), 1u);
  ASSERT_EQ(sent.verdict, ERoomRelayVerdict::Forward);
  EXPECT_EQ(std::vector<std::uint8_t>(sent.frame.begin() + 3, sent.frame.end()), options);
  EXPECT_EQ(relay.OptionsPinned(), 0u);
}

TEST(
  RoomRelay,
  ReadsTheLobbyControl
)
{
  EXPECT_EQ(scfa::server::ReadRoomControl("organiser"), scfa::server::ERoomControl::Organiser);
  EXPECT_EQ(scfa::server::ReadRoomControl("player"), scfa::server::ERoomControl::Player);
  EXPECT_FALSE(scfa::server::ReadRoomControl("Player").has_value());
  EXPECT_FALSE(scfa::server::ReadRoomControl("").has_value());
  // Organised is the default: WPR.49's rules hold unless the match says otherwise.
  EXPECT_EQ(CRoomRelay().Control(), scfa::server::ERoomControl::Organiser);
}

TEST(
  RoomRelay,
  ScriptDataCarriesThePinnedOptions
)
{
  CRoomRelay relay;
  relay.AddParticipant(1001);
  relay.AddParticipant(1002);
  relay.SetHost(1001);
  relay.PinOptions({{"Victory", LuaBytes(LuaString("demoralization"))}});
  const std::vector<std::uint8_t> payload = LuaBytes(LuaTable(
    {{LuaString("Type"), LuaString("GameOptions")},
     {LuaString("Options"), LuaTable({{LuaString("Victory"), LuaString("sandbox")}})}}
  ));
  const SRelayed relayed =
    Relay(relay, 1001, LobbyBody(1002, LobbyMessage(moho::EMatchLobbyMsg::LOBMSG_BroadcastScriptData, payload)), 1u);
  ASSERT_EQ(relayed.verdict, ERoomRelayVerdict::Forward);
  EXPECT_EQ(relay.OptionsPinned(), 1u);
  // The frame: Lobby, varint 1001 (two bytes), then a whole message whose size says what it is now.
  ASSERT_GT(relayed.frame.size(), 6u);
  const std::vector<std::uint8_t> message(relayed.frame.begin() + 3, relayed.frame.end());
  EXPECT_EQ(message[0], static_cast<std::uint8_t>(moho::EMatchLobbyMsg::LOBMSG_BroadcastScriptData));
  EXPECT_EQ(static_cast<std::size_t>(message[1]) | (static_cast<std::size_t>(message[2]) << 8u), message.size());
  EXPECT_EQ(OptionIn(std::vector<std::uint8_t>(message.begin() + 3, message.end()), "Victory"), "demoralization");
  // A message with nothing pinned in it goes as it came.
  const std::vector<std::uint8_t> hello = LobbyMessage(
    moho::EMatchLobbyMsg::LOBMSG_DirectScriptData,
    LuaBytes(LuaTable({{LuaString("Type"), LuaString("PublicChat")}, {LuaString("text"), LuaString("hi!")}}))
  );
  const SRelayed same = Relay(relay, 1001, LobbyBody(1002, hello), 1u);
  EXPECT_EQ(std::vector<std::uint8_t>(same.frame.begin() + 3, same.frame.end()), hello);
  EXPECT_EQ(relay.OptionsPinned(), 1u);
}

/**
 * Plan WP17.8: the mods a player's game runs, and the UI mods a match allows.
 */
TEST(
  ContentCheck,
  ModReportsAndTheUiModPolicy
)
{
  using scfa::remote::SModEntry;
  const std::vector<SModEntry> mods = {
    {false, "sim-mod-uid", ""}, {true, "ui-allowed", "3"}, {true, "ui-extra", "1.2"}
  };
  const std::vector<std::uint8_t> message = scfa::remote::EncodeModReport(mods);
  EXPECT_EQ(message[0], static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::ModReport));
  std::vector<SModEntry> back;
  ASSERT_TRUE(scfa::remote::DecodeModReport(message, back));
  EXPECT_EQ(back, mods);
  // Cut short, a byte left over, a kind that isn't one: not a report.
  EXPECT_FALSE(scfa::remote::DecodeModReport(std::span<const std::uint8_t>(message).first(message.size() - 1u), back));
  std::vector<std::uint8_t> longer = message;
  longer.push_back(0u);
  EXPECT_FALSE(scfa::remote::DecodeModReport(longer, back));
  std::vector<std::uint8_t> badKind = message;
  badKind[2] = 7u; // the first mod's kind byte (after the message kind and the count)
  EXPECT_FALSE(scfa::remote::DecodeModReport(badKind, back));
  // None at all is a report too.
  ASSERT_TRUE(scfa::remote::DecodeModReport(scfa::remote::EncodeModReport({}), back));
  EXPECT_TRUE(back.empty());
  // An empty uid or one past the limit isn't sent.
  ASSERT_TRUE(
    scfa::remote::DecodeModReport(
      scfa::remote::EncodeModReport({{true, "", "1"}, {true, std::string(201, 'x'), "1"}}), back
    )
  );
  EXPECT_TRUE(back.empty());

  // UI mods outside the allowlist; sim mods are the launch's, never judged here.
  EXPECT_EQ(scfa::remote::UiModsOutside(mods, {"ui-allowed"}), (std::vector<std::string>{"ui-extra"}));
  EXPECT_EQ(scfa::remote::UiModsOutside(mods, {}), (std::vector<std::string>{"ui-allowed", "ui-extra"}));
  EXPECT_TRUE(scfa::remote::UiModsOutside(mods, {"ui-allowed", "ui-extra"}).empty());
}

/**
 * Plan WP2.6: content reports (remote/ContentCheck.h).
 */
TEST(
  ContentCheck,
  ReportsAndVerdicts
)
{
  using scfa::remote::EContentCheck;
  using scfa::remote::EContentVerdict;
  using scfa::remote::SContentReport;
  const SContentReport report{0x0123456789ABCDEFull, 0xFEDCBA9876543210ull};
  const std::vector<std::uint8_t> message = scfa::remote::EncodeContentReport(report);
  EXPECT_EQ(message.size(), 17u);
  EXPECT_EQ(message[0], static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::ContentReport));
  SContentReport back;
  ASSERT_TRUE(scfa::remote::DecodeContentReport(message, back));
  EXPECT_EQ(back, report);
  EXPECT_FALSE(scfa::remote::DecodeContentReport(std::span<const std::uint8_t>(message).first(16), back));
  std::vector<std::uint8_t> other = message;
  other[0] = static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::Loaded);
  EXPECT_FALSE(scfa::remote::DecodeContentReport(other, back));

  // The mod set whatever the order; not the empty set's hash for one mod.
  EXPECT_EQ(scfa::remote::HashModUids({"b", "a"}), scfa::remote::HashModUids({"a", "b"}));
  EXPECT_NE(scfa::remote::HashModUids({"a"}), scfa::remote::HashModUids({}));
  EXPECT_NE(scfa::remote::HashModUids({"ab"}), scfa::remote::HashModUids({"a", "b"}));

  const SContentReport differs{report.blueprints, report.mods + 1u};
  EXPECT_EQ(scfa::remote::JudgeContent(report, &report), EContentVerdict::Same);
  EXPECT_EQ(scfa::remote::JudgeContent(report, &differs), EContentVerdict::Differs);
  EXPECT_EQ(scfa::remote::JudgeContent(report, nullptr), EContentVerdict::Missing);
  EXPECT_TRUE(scfa::remote::RefusesPlayer(EContentCheck::Refuse, EContentVerdict::Differs));
  EXPECT_TRUE(scfa::remote::RefusesPlayer(EContentCheck::Refuse, EContentVerdict::Missing));
  EXPECT_FALSE(scfa::remote::RefusesPlayer(EContentCheck::Refuse, EContentVerdict::Same));
  EXPECT_FALSE(scfa::remote::RefusesPlayer(EContentCheck::Warn, EContentVerdict::Differs));
  EXPECT_FALSE(scfa::remote::RefusesPlayer(EContentCheck::Off, EContentVerdict::Missing));
  EXPECT_TRUE(scfa::remote::ReadContentCheck("refuse") == EContentCheck::Refuse);
  EXPECT_TRUE(scfa::remote::ReadContentCheck("warn") == EContentCheck::Warn);
  EXPECT_TRUE(scfa::remote::ReadContentCheck("off") == EContentCheck::Off);
  EXPECT_FALSE(scfa::remote::ReadContentCheck("Refuse").has_value());
}

TEST(
  ContentCheck,
  ModUidsFromTheLaunchsGameMods
)
{
  // `GameMods` as FAF's lobby launches it (`Mods.GetGameMods`: a list of mod infos), in the byte form a launch holds.
  const std::vector<std::uint8_t> bytes = LuaBytes(LuaTable(
    {{LuaNumber(1.0f), LuaTable({{LuaString("uid"), LuaString("mod-b")}, {LuaString("name"), LuaString("B")}})},
     {LuaNumber(2.0f), LuaTable({{LuaString("uid"), LuaString("mod-a")}})}}
  ));
  std::vector<std::string> uids = scfa::remote::ReadModUids(std::string(bytes.begin(), bytes.end()));
  std::sort(uids.begin(), uids.end());
  EXPECT_EQ(uids, (std::vector<std::string>{"mod-a", "mod-b"}));
  // `{[uid] = true}`, as the lobby keeps them before the launch.
  SLuaBytesValue yes;
  yes.kind = SLuaBytesValue::EKind::Boolean;
  yes.raw[0] = 1u;
  const std::vector<std::uint8_t> byKey = LuaBytes(LuaTable({{LuaString("mod-c"), yes}}));
  EXPECT_EQ(scfa::remote::ReadModUids(std::string(byKey.begin(), byKey.end())), (std::vector<std::string>{"mod-c"}));
  EXPECT_TRUE(scfa::remote::ReadModUids({}).empty());
  const std::vector<std::uint8_t> none = LuaBytes(LuaTable({}));
  EXPECT_TRUE(scfa::remote::ReadModUids(std::string(none.begin(), none.end())).empty());
}

/**
 * Plan WP2.2, WP2.12: the server's lobby signals (remote/net/RoomSignals.h, server/RoomSignaller.h).
 */
namespace
{
  using scfa::remote::net::ERoomSignal;
  using scfa::remote::net::SRoomSignal;
  using scfa::server::CRoomSignaller;

  SRoomSignal Decoded(
    const std::vector<std::uint8_t>& message
  )
  {
    SRoomSignal signal;
    EXPECT_TRUE(scfa::remote::net::DecodeRoomSignal(message, signal));
    return signal;
  }

  /**
   * The signals for `uid`, in order, as "kind uid name text".
   */
  std::vector<std::string> SignalsTo(
    const std::vector<CRoomSignaller::SOutgoing>& out,
    const std::int32_t uid
  )
  {
    std::vector<std::string> mine;
    for (const CRoomSignaller::SOutgoing& message : out) {
      if (message.to == uid) {
        const SRoomSignal signal = Decoded(message.message);
        mine.push_back(
          std::to_string(static_cast<int>(signal.kind)) + " " + std::to_string(signal.uid) + " " + signal.name + " " +
          signal.text
        );
      }
    }
    return mine;
  }
} // namespace

TEST(
  RoomSignals,
  RoundTripAndRefuseWhatIsNotOne
)
{
  for (const SRoomSignal& signal :
       {SRoomSignal{ERoomSignal::Host, scfa::remote::net::kLobbySignalAutoLobby, 0, "Ann", "/maps/x/x_scenario.lua"},
        SRoomSignal{ERoomSignal::Join, 0, 1001, "Bo", "Ann"},
        SRoomSignal{ERoomSignal::ConnectToPeer, 0, 0x7FFFFFFF, "Cy", ""},
        SRoomSignal{ERoomSignal::DisconnectFromPeer, 0, 1003, "", ""},
        SRoomSignal{ERoomSignal::LaunchRefused, 0, 0, "", "the map"},
        SRoomSignal{ERoomSignal::Launching, 0, 0, "", ""},
        SRoomSignal{ERoomSignal::MapTaken, 0, 0, "", "/maps/y/y_scenario.lua"},
        SRoomSignal{ERoomSignal::MapRefused, 0, 0, "", "y isn't a skirmish map"},
        SRoomSignal{ERoomSignal::Notice, 0, 0, "", "a line"},
        SRoomSignal{ERoomSignal::LaunchHeld, 0, 0, "", "wait"},
        SRoomSignal{ERoomSignal::Handoff, 0, 7, "token", "[2001:db8::1]:15010"}}) {
    const SRoomSignal back = Decoded(scfa::remote::net::EncodeRoomSignal(signal));
    EXPECT_EQ(back.kind, signal.kind);
    EXPECT_EQ(back.flags, signal.flags);
    EXPECT_EQ(back.uid, signal.uid);
    EXPECT_EQ(back.name, signal.name);
    EXPECT_EQ(back.text, signal.text);
  }
  SRoomSignal out;
  std::vector<std::uint8_t> bytes =
    scfa::remote::net::EncodeRoomSignal(SRoomSignal{ERoomSignal::Join, 0, 1001, "Bo", "Ann"});
  bytes.push_back(0u);
  EXPECT_FALSE(scfa::remote::net::DecodeRoomSignal(bytes, out)); // bytes left over
  bytes.pop_back();
  bytes.pop_back();
  EXPECT_FALSE(scfa::remote::net::DecodeRoomSignal(bytes, out)); // cut short
  bytes = scfa::remote::net::EncodeRoomSignal(SRoomSignal{ERoomSignal::Join, 0, 1001, "Bo", "Ann"});
  bytes[0] = std::to_underlying(ERoomSignal::Handoff) + 1u;
  EXPECT_FALSE(scfa::remote::net::DecodeRoomSignal(bytes, out));         // no such kind
  const std::vector<std::uint8_t> longName = {2u, 0u, 1u, 0x81u, 0x02u}; // a 257-byte name
  EXPECT_FALSE(scfa::remote::net::DecodeRoomSignal(longName, out));
}

/**
 * The map a player-hosted lobby's host picks, to the server.
 */
TEST(
  RoomSignals,
  AMapPickIsItsKindThenTheScenario
)
{
  const std::string scenario = "/maps/open_palms/open_palms_scenario.lua";
  const std::vector<std::uint8_t> message = scfa::remote::net::EncodeMapPick(scenario);
  EXPECT_EQ(message.front(), scfa::remote::net::kLobbyMapPick);
  std::string back;
  ASSERT_TRUE(scfa::remote::net::IsMapPick(message, back));
  EXPECT_EQ(back, scenario);
  std::span<const std::uint8_t> configuration;
  EXPECT_FALSE(scfa::remote::net::IsLaunchRequest(message, configuration));
  EXPECT_FALSE(scfa::remote::net::IsMapPick(scfa::remote::net::EncodeMapPick(""), back));
  EXPECT_FALSE(
    scfa::remote::net::IsMapPick(
      scfa::remote::net::EncodeMapPick(std::string(scfa::remote::net::kLobbySignalMaxText + 1u, 'x')), back
    )
  );
  EXPECT_FALSE(scfa::remote::net::IsMapPick(scfa::remote::net::EncodeLaunchRequest(message), back));
  EXPECT_TRUE(scfa::remote::net::IsSetupChange(scfa::remote::net::EncodeSetupChange()));
  EXPECT_FALSE(scfa::remote::net::IsSetupChange(message));
}

/**
 * Issue #854: what a player does in the lobby while the launch waits for its game server, and what changes the game.
 */
TEST(
  RoomSignals,
  TellsAChangeOfTheSetupFromTheRest
)
{
  using scfa::remote::net::ChangesLobbySetup;
  const auto options = [](std::vector<std::string> keys) {
    return keys;
  };
  EXPECT_TRUE(ChangesLobbySetup("GameOptions", options({"UnitCap"})));
  EXPECT_TRUE(ChangesLobbySetup("GameOptions", options({"Title", "UnitCap"})));
  EXPECT_FALSE(ChangesLobbySetup("GameOptions", options({"Title"})));
  EXPECT_TRUE(ChangesLobbySetup("PlayerOptions", options({"Faction"})));
  EXPECT_FALSE(ChangesLobbySetup("PlayerOptions", options({"Ready"})));
  EXPECT_FALSE(ChangesLobbySetup("PlayerOptions", options({"BadMap"})));
  EXPECT_TRUE(ChangesLobbySetup("SlotMove", {}));
  EXPECT_TRUE(ChangesLobbySetup("ModsChanged", options({})));
  EXPECT_FALSE(ChangesLobbySetup("PublicChat", {}));
  EXPECT_FALSE(ChangesLobbySetup("Launch", {}));
  EXPECT_FALSE(ChangesLobbySetup("CPUBenchmark", options({"x"})));
}

/**
 * The server runs the scenario file a host names, so only a map's own is one.
 */
TEST(
  RoomSignals,
  AMapsFolderComesFromItsScenarioOnly
)
{
  using scfa::remote::net::MapFolderOf;
  EXPECT_EQ(MapFolderOf("/maps/scmp_009/scmp_009_scenario.lua"), "scmp_009");
  EXPECT_EQ(MapFolderOf("/Maps/SCMP_009/SCMP_009_Scenario.lua"), "SCMP_009");
  EXPECT_EQ(MapFolderOf("/maps/my map.v0003/my map_scenario.lua"), "my map.v0003");
  for (const std::string path :
       {"",
        "/maps/",
        "/maps/scmp_009",
        "/maps/scmp_009/",
        "/maps/scmp_009_scenario.lua",
        "/maps/scmp_009/scmp_009_script.lua",
        "/maps/scmp_009/_scenario.lua",
        "/maps//x_scenario.lua",
        "/maps/../x_scenario.lua",
        "/maps/a/../x_scenario.lua",
        "/maps/a/b/x_scenario.lua",
        "/maps/a\\..\\b/x_scenario.lua",
        "/maps/c:/x_scenario.lua",
        "/lua/a/x_scenario.lua",
        "maps/a/x_scenario.lua"}) {
    EXPECT_EQ(MapFolderOf(path), "") << path;
  }
}

TEST(
  RoomSignaller,
  RolesWaitForTheHostThenEveryPairIsIntroduced
)
{
  CRoomSignaller signaller("/maps/m/m_scenario.lua");
  signaller.AddParticipant(1001, "Ann"); // first in the match: the logical host
  signaller.AddParticipant(1002, "Bo");
  signaller.AddParticipant(1003, "Cy");
  EXPECT_EQ(signaller.Host(), 1001);
  std::vector<CRoomSignaller::SOutgoing> out;

  // Bo is in before the host: nothing yet.
  signaller.OnJoined(1002, out);
  EXPECT_TRUE(out.empty());
  EXPECT_EQ(signaller.InLobby(), 0u);

  // The host comes: it hosts, learns of Bo before Bo learns whom to join.
  signaller.OnJoined(1001, out);
  ASSERT_EQ(out.size(), 3u);
  EXPECT_EQ(out[0].to, 1001);
  EXPECT_EQ(SignalsTo(out, 1001), (std::vector<std::string>{"1 0 Ann /maps/m/m_scenario.lua", "3 1002 Bo "}));
  EXPECT_EQ(out[2].to, 1002);
  EXPECT_EQ(SignalsTo(out, 1002), (std::vector<std::string>{"2 1001 Bo Ann"}));
  EXPECT_EQ(signaller.InLobby(), 2u);

  // Cy: the host first, then Cy joins, then Bo and Cy both ways.
  out.clear();
  signaller.OnJoined(1003, out);
  EXPECT_EQ(SignalsTo(out, 1001), (std::vector<std::string>{"3 1003 Cy "}));
  EXPECT_EQ(SignalsTo(out, 1003), (std::vector<std::string>{"2 1001 Cy Ann", "3 1002 Bo "}));
  EXPECT_EQ(SignalsTo(out, 1002), (std::vector<std::string>{"3 1003 Cy "}));
  EXPECT_EQ(out.front().to, 1001);

  // Twice in, someone not in the match: nothing.
  out.clear();
  signaller.OnJoined(1003, out);
  signaller.OnJoined(999, out);
  EXPECT_TRUE(out.empty());

  // Bo leaves: the rest are told.
  signaller.OnLeft(1002, out);
  EXPECT_EQ(SignalsTo(out, 1001), (std::vector<std::string>{"4 1002 Bo "}));
  EXPECT_EQ(SignalsTo(out, 1003), (std::vector<std::string>{"4 1002 Bo "}));
  // Plan WPR.50: the host leaves: Cy, the next who is here, hosts its lobby anew; nobody hears of Ann leaving.
  out.clear();
  signaller.OnLeft(1001, out);
  EXPECT_FALSE(signaller.HostLeft());
  EXPECT_EQ(signaller.Host(), 1003);
  EXPECT_EQ(SignalsTo(out, 1003), (std::vector<std::string>{"1 0 Cy /maps/m/m_scenario.lua"}));
  EXPECT_EQ(out.size(), 1u);
  EXPECT_EQ(signaller.InLobby(), 1u);
  // Cy leaves too: nobody is left to host.
  out.clear();
  signaller.OnLeft(1003, out);
  EXPECT_TRUE(signaller.HostLeft());
  EXPECT_EQ(signaller.Host(), 0);
  EXPECT_TRUE(out.empty());
}

/**
 * The host picked another map (--host-maps), then went: who hosts next starts the lobby on that map.
 */
TEST(
  RoomSignaller,
  TheNextHostStartsOnTheMapPicked
)
{
  CRoomSignaller signaller("/maps/m/m_scenario.lua");
  signaller.AddParticipant(1001, "Ann");
  signaller.AddParticipant(1002, "Bo");
  std::vector<CRoomSignaller::SOutgoing> out;
  signaller.OnJoined(1001, out);
  signaller.OnJoined(1002, out);
  signaller.SetScenario("/maps/n/n_scenario.lua");
  out.clear();
  signaller.OnLeft(1001, out);
  EXPECT_EQ(SignalsTo(out, 1002), (std::vector<std::string>{"1 0 Bo /maps/n/n_scenario.lua"}));
}

/**
 * Plan WPR.50: logical-host succession.
 */
TEST(
  RoomSignaller,
  TheNextInTheMatchTakesOverAndEveryoneStartsAgain
)
{
  CRoomSignaller signaller("/maps/m/m_scenario.lua");
  signaller.AddParticipant(1001, "Ann");
  signaller.AddParticipant(1002, "Bo");
  signaller.AddParticipant(1003, "Cy");
  signaller.AddParticipant(1004, "Di");
  std::vector<CRoomSignaller::SOutgoing> out;
  for (const std::int32_t uid : {1001, 1002, 1003, 1004}) {
    signaller.OnJoined(uid, out);
  }
  EXPECT_EQ(signaller.InLobby(), 4u);
  out.clear();

  // Ann goes quiet: Bo hosts; Cy and Di join Bo, the host hearing of each first, and meet each other again.
  signaller.OnAway(1001, out);
  EXPECT_EQ(signaller.Host(), 1002);
  EXPECT_EQ(signaller.Successions(), 1u);
  EXPECT_EQ(
    SignalsTo(out, 1002), (std::vector<std::string>{"1 0 Bo /maps/m/m_scenario.lua", "3 1003 Cy ", "3 1004 Di "})
  );
  EXPECT_EQ(SignalsTo(out, 1003), (std::vector<std::string>{"2 1002 Cy Bo", "3 1004 Di "}));
  EXPECT_EQ(SignalsTo(out, 1004), (std::vector<std::string>{"2 1002 Di Bo", "3 1003 Cy "}));
  EXPECT_TRUE(SignalsTo(out, 1001).empty());
  EXPECT_EQ(out.front().to, 1002);
  EXPECT_EQ(signaller.InLobby(), 3u);

  // Ann is heard again: she joins Bo's lobby as anyone would.
  out.clear();
  signaller.OnBack(1001, out);
  EXPECT_EQ(signaller.Host(), 1002);
  EXPECT_EQ(SignalsTo(out, 1002), (std::vector<std::string>{"3 1001 Ann "}));
  EXPECT_EQ(SignalsTo(out, 1001), (std::vector<std::string>{"2 1002 Ann Bo", "3 1003 Cy ", "3 1004 Di "}));
  EXPECT_EQ(out.front().to, 1002);
  EXPECT_EQ(signaller.InLobby(), 4u);

  // A joiner quiet and back keeps its role: nothing to say.
  out.clear();
  signaller.OnAway(1004, out);
  signaller.OnBack(1004, out);
  EXPECT_TRUE(out.empty());

  // Bo leaves: after him in the match's order comes Cy (then Di, then round to Ann).
  signaller.OnLeft(1002, out);
  EXPECT_EQ(signaller.Host(), 1003);
  EXPECT_EQ(SignalsTo(out, 1003).front(), "1 0 Cy /maps/m/m_scenario.lua");
  EXPECT_EQ(SignalsTo(out, 1001).front(), "2 1003 Ann Cy");
  EXPECT_EQ(SignalsTo(out, 1004).front(), "2 1003 Di Cy");
}

TEST(
  RoomSignaller,
  ASuccessorStillToComeOrAwayIsWaitedFor
)
{
  CRoomSignaller signaller("");
  signaller.AddParticipant(1001, "Ann");
  signaller.AddParticipant(1002, "Bo");
  signaller.AddParticipant(1003, "Cy");
  std::vector<CRoomSignaller::SOutgoing> out;
  signaller.OnJoined(1001, out);
  signaller.OnJoined(1003, out);
  out.clear();

  // Ann leaves: Cy, who is here, comes before Bo, who isn't yet.
  signaller.OnLeft(1001, out);
  EXPECT_EQ(signaller.Host(), 1003);
  EXPECT_EQ(SignalsTo(out, 1003), (std::vector<std::string>{"1 0 Cy "}));
  out.clear();
  signaller.OnJoined(1002, out);
  EXPECT_EQ(SignalsTo(out, 1002), (std::vector<std::string>{"2 1003 Bo Cy"}));

  // Cy goes quiet, then Bo: Bo took over, and was away when roles went out; nobody hears anything until Bo is back.
  out.clear();
  signaller.OnAway(1003, out);
  EXPECT_EQ(signaller.Host(), 1002);
  EXPECT_EQ(SignalsTo(out, 1002), (std::vector<std::string>{"1 0 Bo "}));
  out.clear();
  signaller.OnAway(1002, out);
  EXPECT_EQ(signaller.Host(), 1003); // the next who hasn't left: Cy, away as well
  EXPECT_TRUE(out.empty());
  signaller.OnBack(1003, out);
  EXPECT_EQ(signaller.Host(), 1003);
  EXPECT_EQ(SignalsTo(out, 1003), (std::vector<std::string>{"1 0 Cy "}));
  EXPECT_FALSE(signaller.HostLeft());
}

TEST(
  RoomSignaller,
  AJoinerWhoLeftBeforeItsRoleIsNotAnnounced
)
{
  CRoomSignaller signaller("");
  signaller.AddParticipant(1001, "Ann");
  signaller.AddParticipant(1002, "Bo");
  std::vector<CRoomSignaller::SOutgoing> out;
  signaller.OnJoined(1002, out);
  signaller.OnLeft(1002, out);
  signaller.OnJoined(1001, out);
  EXPECT_EQ(SignalsTo(out, 1001), (std::vector<std::string>{"1 0 Ann "}));
  EXPECT_TRUE(SignalsTo(out, 1002).empty());
}

/**
 * A participant who left the lobby, or whom its host turned away, joins it again as anyone would, while it is open.
 */
TEST(
  RoomSignaller,
  OneWhoLeftJoinsAgain
)
{
  CRoomSignaller signaller("");
  signaller.AddParticipant(1001, "Ann");
  signaller.AddParticipant(1002, "Bo");
  signaller.AddParticipant(1003, "Cy");
  std::vector<CRoomSignaller::SOutgoing> out;
  for (const std::int32_t uid : {1001, 1002, 1003}) {
    signaller.OnJoined(uid, out);
  }
  out.clear();

  // Bo is turned away and comes back: the host and Cy hear of him again, and he joins Ann's lobby.
  signaller.OnLeft(1002, out);
  EXPECT_EQ(signaller.InLobby(), 2u);
  out.clear();
  signaller.OnJoined(1002, out);
  EXPECT_EQ(signaller.InLobby(), 3u);
  EXPECT_EQ(SignalsTo(out, 1001), (std::vector<std::string>{"3 1002 Bo "}));
  EXPECT_EQ(SignalsTo(out, 1002), (std::vector<std::string>{"2 1001 Bo Ann", "3 1003 Cy "}));
  EXPECT_EQ(SignalsTo(out, 1003), (std::vector<std::string>{"3 1002 Bo "}));

  // Ann, the host, leaves and comes back: Bo hosts now, and Ann joins his lobby.
  out.clear();
  signaller.OnLeft(1001, out);
  EXPECT_EQ(signaller.Host(), 1002);
  out.clear();
  signaller.OnJoined(1001, out);
  EXPECT_EQ(signaller.Host(), 1002);
  EXPECT_EQ(SignalsTo(out, 1001), (std::vector<std::string>{"2 1002 Ann Bo", "3 1003 Cy "}));
  EXPECT_EQ(signaller.InLobby(), 3u);

  // Everyone gone: the lobby has ended, and nobody comes back into it.
  for (const std::int32_t uid : {1001, 1002, 1003}) {
    signaller.OnLeft(uid, out);
  }
  EXPECT_TRUE(signaller.HostLeft());
  out.clear();
  signaller.OnJoined(1003, out);
  EXPECT_TRUE(out.empty());
  EXPECT_EQ(signaller.InLobby(), 0u);
}

/**
 * Plan WP2.13, WP12.1: the client's relay connector (remote/client/ServerRelayConnector.h) against the server's relay
 * and signals in one process. `CMatchLobby` isn't in this build, so the test makes its calls as the signals ask: the
 * host accepts each participant it is told of (`ConnectToPeer`), a joiner connects to the host and sends Join on
 * ConnMade.
 */
namespace
{
  using scfa::remote::CMatchLobbyInbox;
  using scfa::remote::CServerRelayConnector;
  using scfa::remote::IRelayChannel;

  /**
   * One client's channel to the in-process server, its frames in a `CMatchLobbyInbox` as the client's are.
   */
  struct SLoopChannel final : IRelayChannel
  {
    std::vector<std::vector<std::uint8_t>> out;
    CMatchLobbyInbox inbox;
    std::vector<std::int32_t> gone;
    bool up = true;
    int connectorsGone = 0;
    std::uint64_t unacked = 0;

    std::uint64_t UnackedBytes() const override
    {
      return unacked;
    }

    void SendLobbyFrame(
      const std::span<const std::uint8_t> frame
    ) override
    {
      out.emplace_back(frame.begin(), frame.end());
    }
    bool TakeLobbyFrame(
      std::vector<std::uint8_t>& frame
    ) override
    {
      return inbox.TakeLobbyFrame(frame);
    }
    bool Up() const override
    {
      return up;
    }
    void TakeGone(
      std::vector<std::int32_t>& uids
    ) override
    {
      uids.insert(uids.end(), gone.begin(), gone.end());
      gone.clear();
    }
    void ConnectorGone() override
    {
      ++connectorsGone;
    }
  };

  /**
   * What a lobby would receive: each message's type and bytes, and the connection it came on.
   */
  struct SRecorder final : moho::IMessageReceiver
  {
    struct SReceived
    {
      std::uint8_t type;
      std::vector<std::uint8_t> bytes;
      moho::INetConnection* connection;
    };
    std::vector<SReceived> received;

    void ReceiveMessage(
      moho::CMessage* const message,
      moho::CMessageDispatcher* const dispatcher
    ) override
    {
      const auto* const start = reinterpret_cast<const std::uint8_t*>(message->mBuff.start_);
      received.push_back(
        SReceived{
          start[0],
          std::vector<std::uint8_t>(start, start + message->mBuff.Size()),
          static_cast<moho::INetConnection*>(dispatcher)
        }
      );
    }
    [[nodiscard]] std::size_t Count(
      const std::uint8_t type,
      const moho::INetConnection* const on
    ) const
    {
      return static_cast<std::size_t>(std::count_if(received.begin(), received.end(), [&](const SReceived& r) {
        return r.type == type && r.connection == on;
      }));
    }
  };

  /**
   * The server: the relay between clients, and the signals it sends as participants come and go.
   */
  struct SLoopServer
  {
    CRoomRelay relay;
    CRoomSignaller signaller{"/maps/m/m_scenario.lua"};
    std::map<std::int32_t, SLoopChannel*> clients;

    void Signal(
      const std::vector<CRoomSignaller::SOutgoing>& out
    )
    {
      for (const CRoomSignaller::SOutgoing& message : out) {
        clients.at(message.to)->inbox.Push(CRoomRelay::FrameFromServer(message.message));
      }
    }
    void Joined(
      const std::int32_t uid
    )
    {
      std::vector<CRoomSignaller::SOutgoing> out;
      signaller.OnJoined(uid, out);
      Signal(out);
    }
    void Left(
      const std::int32_t uid
    )
    {
      std::vector<CRoomSignaller::SOutgoing> out;
      signaller.OnLeft(uid, out);
      Signal(out);
    }
    void Pump()
    {
      for (auto& [uid, channel] : clients) {
        for (const std::vector<std::uint8_t>& frame : std::exchange(channel->out, {})) {
          std::int32_t to = 0;
          std::vector<std::uint8_t> forward;
          std::span<const std::uint8_t> message;
          if (
            relay.Take(uid, std::span<const std::uint8_t>(frame).subspan(1), 1'000'000u, to, forward, message) ==
            ERoomRelayVerdict::Forward
          ) {
            clients.at(to)->inbox.Push(forward);
          }
        }
      }
    }
  };

  void WriteMessage(
    moho::INetConnection& connection,
    const std::vector<std::uint8_t>& message
  )
  {
    std::vector<std::uint8_t> copy = message;
    moho::NetDataSpan span(copy.data(), copy.data() + copy.size());
    connection.Write(&span);
  }

  [[nodiscard]] u_long AddressOf(
    const std::int32_t uid
  )
  {
    return static_cast<u_long>(scfa::netlink::EngineAddressFor(uid).addrHost);
  }

  [[nodiscard]] u_short PortOf(
    const std::int32_t uid
  )
  {
    return scfa::netlink::EngineAddressFor(uid).portHost;
  }

  constexpr std::uint8_t kJoin = 100;
  constexpr std::uint8_t kWelcome = 102;
  constexpr std::uint8_t kDirectScript = 107;
  constexpr std::uint8_t kConnMade = 201;
  constexpr std::uint8_t kConnLostEof = 203;
} // namespace

TEST(
  RelayConnector,
  EngineAddressesMapBackToUids
)
{
  for (const std::int32_t uid : {1, 1001, 0x00FFFFFF, 0x01000000, 0x7FFFFFFF}) {
    EXPECT_EQ(CServerRelayConnector::UidForAddress(AddressOf(uid), PortOf(uid)), uid) << uid;
  }
  EXPECT_EQ(CServerRelayConnector::UidForAddress(0x7F000001u, 27019u), 0); // a real address: nobody's
  EXPECT_EQ(CServerRelayConnector::UidForAddress(0xF0000001u, 80u), 0);    // in 240/4 but no engine port
}

TEST(
  RelayConnector,
  ASignalHoldsBackWhatCameAfterIt
)
{
  CMatchLobbyInbox inbox;
  const std::vector<std::uint8_t> signal = CRoomRelay::FrameFromServer(
    scfa::remote::net::EncodeRoomSignal(SRoomSignal{ERoomSignal::ConnectToPeer, 0, 1002, "Bo", ""})
  );
  const std::vector<std::uint8_t> fromBo = {
    static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::Lobby), 0xEAu, 0x07u, kJoin, 3u, 0u
  };
  inbox.Push(signal);
  inbox.Push(fromBo);
  std::vector<std::uint8_t> frame;
  EXPECT_FALSE(inbox.TakeLobbyFrame(frame)); // Bo's Join waits for the signal that announces Bo
  SRoomSignal taken;
  ASSERT_TRUE(inbox.TakeSignal(taken));
  EXPECT_EQ(taken.uid, 1002);
  EXPECT_FALSE(inbox.TakeSignal(taken));
  ASSERT_TRUE(inbox.TakeLobbyFrame(frame));
  EXPECT_EQ(frame, fromBo);

  // A malformed signal is dropped, and what came after it flows.
  inbox.Push(CRoomRelay::FrameFromServer(std::vector<std::uint8_t>{9u, 0u}));
  inbox.Push(fromBo);
  EXPECT_FALSE(inbox.TakeSignal(taken));
  EXPECT_EQ(inbox.DroppedSignals(), 1u);
  EXPECT_TRUE(inbox.TakeLobbyFrame(frame));
}

TEST(
  RelayConnector,
  TheHostAcceptsWhomTheServerNamesAndTheJoinerConnects
)
{
  SRecorder lobbyA;
  SRecorder lobbyB;
  SLoopChannel channelA;
  SLoopChannel channelB;
  SLoopServer server;
  server.relay.AddParticipant(1001);
  server.relay.AddParticipant(1002);
  server.signaller.AddParticipant(1001, "Ann");
  server.signaller.AddParticipant(1002, "Bo");
  server.clients = {{1001, &channelA}, {1002, &channelB}};
  auto* const connectorA = new CServerRelayConnector(channelA);
  auto* const connectorB = new CServerRelayConnector(channelB);
  const auto listen = [](SRecorder& lobby, moho::INetConnection* const connection) {
    connection->PushReceiver(100, 120, &lobby);
    connection->PushReceiver(200, 210, &lobby);
  };

  server.Joined(1002);
  server.Joined(1001);
  SRoomSignal signal;
  // Ann hosts; as `ConnectToPeer` on a host (`CMatchLobby::ConnectToPeer`), she accepts Bo's engine address.
  ASSERT_TRUE(channelA.inbox.TakeSignal(signal));
  EXPECT_EQ(signal.kind, ERoomSignal::Host);
  ASSERT_TRUE(channelA.inbox.TakeSignal(signal));
  ASSERT_EQ(signal.kind, ERoomSignal::ConnectToPeer);
  moho::INetConnection* const aToB = connectorA->Accept(AddressOf(signal.uid), PortOf(signal.uid));
  listen(lobbyA, aToB);
  // Bo joins Ann at her engine address: ConnMade, then Join.
  ASSERT_TRUE(channelB.inbox.TakeSignal(signal));
  ASSERT_EQ(signal.kind, ERoomSignal::Join);
  EXPECT_EQ(signal.uid, 1001);
  moho::INetConnection* const bToA = connectorB->Connect(AddressOf(signal.uid), PortOf(signal.uid));
  listen(lobbyB, bToA);
  connectorB->Pull();
  ASSERT_EQ(lobbyB.Count(kConnMade, bToA), 1u);
  WriteMessage(*bToA, {kJoin, 3u, 0u});
  server.Pump();
  connectorA->Pull();
  EXPECT_EQ(lobbyA.Count(kConnMade, aToB), 1u);
  EXPECT_EQ(lobbyA.Count(kJoin, aToB), 1u); // on the connection the host made for 1002
  u_long address = 0;
  u_short port = 0;
  EXPECT_FALSE(connectorA->FindNextAddress(address, port));
  WriteMessage(*aToB, {kWelcome, 3u, 0u});
  server.Pump();
  connectorB->Pull();
  EXPECT_EQ(lobbyB.Count(kWelcome, bToA), 1u);

  // Script data arrives as from the participant that sent it.
  const std::vector<std::uint8_t> script = LobbyMessage(
    moho::EMatchLobbyMsg::LOBMSG_DirectScriptData,
    LuaBytes(LuaTable({{LuaString("Type"), LuaString("PublicChat")}, {LuaString("text"), LuaString("hi!")}}))
  );
  WriteMessage(*bToA, script);
  server.Pump();
  connectorA->Pull();
  ASSERT_EQ(lobbyA.Count(kDirectScript, aToB), 1u);
  EXPECT_EQ(lobbyA.received.back().bytes, script);

  // A peer can't make up this side's connection events; a message with a wrong size is dropped.
  WriteMessage(*aToB, {kConnLostEof, 3u, 0u});
  WriteMessage(*aToB, {kWelcome, 9u, 0u, 120u}); // script data with one doesn't even pass the server
  server.Pump();
  connectorB->Pull();
  EXPECT_EQ(lobbyB.Count(kConnLostEof, bToA), 0u);
  EXPECT_EQ(connectorB->DroppedFrames(), 2u);

  // A participant the server says left: that connection ends once (CMatchLobby: "PeerDisconnected").
  channelB.gone.push_back(1001);
  connectorB->Pull();
  connectorB->Pull();
  EXPECT_EQ(lobbyB.Count(kConnLostEof, bToA), 1u);

  // Plan WPR.50: the host leaves: Bo hosts now, and his game makes its lobby again; the old lobby's connector,
  // destroyed with it, frees the channel for the new one.
  server.Left(1001);
  ASSERT_TRUE(channelB.inbox.TakeSignal(signal));
  EXPECT_EQ(signal.kind, ERoomSignal::Host);
  connectorB->Destroy();
  EXPECT_EQ(channelB.connectorsGone, 1);

  // The channel gone: every connection of that side is lost, once.
  channelA.up = false;
  connectorA->Pull();
  connectorA->Pull();
  EXPECT_EQ(lobbyA.Count(kConnLostEof, aToB), 1u);

  connectorA->Destroy();
  EXPECT_EQ(channelA.connectorsGone, 1);
}

/**
 * What `CMatchLobby::Reconnect` does after a loss: it asks for a new connection to the peer, then schedules the lost
 * one's destroy. The new one must be another object (the peer keeps it; the lost one is freed after its destroy), and a
 * connection made for a participant who left, or after the channel went, waits quietly instead of reporting a loss
 * again (a loss on a pending connection is one the lobby takes as impossible).
 */
TEST(
  RelayConnector,
  AReconnectAfterALossGetsANewConnectionThatWaitsQuietly
)
{
  SRecorder lobby;
  SLoopChannel channel;
  auto* const connector = new CServerRelayConnector(channel);
  const auto listen = [&lobby](moho::INetConnection* const connection) {
    connection->PushReceiver(100, 120, &lobby);
    connection->PushReceiver(200, 210, &lobby);
  };
  moho::INetConnection* const first = connector->Accept(AddressOf(1002), PortOf(1002));
  listen(first);
  connector->Pull();
  channel.gone.push_back(1002);
  connector->Pull();
  ASSERT_EQ(lobby.Count(kConnLostEof, first), 1u);

  moho::INetConnection* const second = connector->Accept(AddressOf(1002), PortOf(1002));
  first->ScheduleDestroy();
  ASSERT_NE(second, first);
  listen(second);
  for (int pass = 0; pass < 3; ++pass) {
    connector->Pull();
  }
  EXPECT_EQ(lobby.Count(kConnLostEof, second), 0u) << "the participant is gone: no second loss";
  EXPECT_EQ(second->GetPing(), 0.0f); // still alive: what CMatchLobby::GetPeers reads

  // Heard again (a reconnect within the server's window): what it sends reaches the new connection.
  channel.inbox.Push(
    std::vector<std::uint8_t>{
      static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::Lobby), 0xEAu, 0x07u, kWelcome, 3u, 0u
    }
  );
  connector->Pull();
  EXPECT_EQ(lobby.Count(kWelcome, second), 1u);

  // The channel gone: a connection asked for after that waits quietly too. The first connection is freed by now,
  // and the new one may get its address, so its recorded loss must not count for the new one.
  lobby.received.clear();
  channel.up = false;
  connector->Pull();
  moho::INetConnection* const third = connector->Accept(AddressOf(1003), PortOf(1003));
  listen(third);
  connector->Pull();
  connector->Pull();
  EXPECT_EQ(lobby.Count(kConnLostEof, third), 0u);
  connector->Destroy();
}

/**
 * A joiner's lobby closes when its host's connection is lost ("host disconnected"), and with it the connector, while
 * the connector delivers that loss: the connector goes at the end of its pass and delivers nothing more.
 */
TEST(
  RelayConnector,
  TheLobbyMayGoWhileItsConnectorDelivers
)
{
  struct SClosingLobby final : moho::IMessageReceiver
  {
    moho::INetConnector* connector = nullptr;
    int lost = 0;
    void ReceiveMessage(
      moho::CMessage* const message,
      moho::CMessageDispatcher* const
    ) override
    {
      if (static_cast<std::uint8_t>(*message->mBuff.start_) == kConnLostEof && ++lost == 1) {
        connector->Destroy();
      }
    }
  };
  SClosingLobby lobby;
  SLoopChannel channel;
  auto* const connector = new CServerRelayConnector(channel);
  lobby.connector = connector;
  for (const std::int32_t uid : {1001, 1002}) {
    moho::INetConnection* const connection = connector->Connect(AddressOf(uid), PortOf(uid));
    connection->PushReceiver(100, 120, &lobby);
    connection->PushReceiver(200, 210, &lobby);
  }
  connector->Pull();
  channel.up = false; // both connections lost in one pass; the first loss closes the lobby
  connector->Pull();
  EXPECT_EQ(lobby.lost, 1);
  EXPECT_EQ(channel.connectorsGone, 1);
}

/**
 * A host that serves its save paces itself by what the link still holds, shared by the players it goes to.
 */
TEST(
  RelayConnector,
  ItsConnectionsSayWhatIsUnsent
)
{
  auto channel = std::make_unique<SLoopChannel>();
  auto* const connector = new CServerRelayConnector(*channel);
  moho::INetConnection* const first = connector->Connect(AddressOf(1001), PortOf(1001));
  channel->unacked = 1'000'000u;
  EXPECT_EQ(first->UnsentBytes(), 1'000'000u);
  (void)connector->Connect(AddressOf(1002), PortOf(1002));
  EXPECT_EQ(first->UnsentBytes(), 500'000u);
  channel.reset();
  EXPECT_EQ(first->UnsentBytes(), 0u);
  connector->Destroy();
}

/**
 * Issue #773: the session's channel is freed while the lobby holding the connector lives on (the launcher took over
 * after a lost link): the connector reads and sends nothing more, ends each connection once, and can still go.
 */
TEST(
  RelayConnector,
  TheChannelMayGoBeforeTheLobby
)
{
  SRecorder lobby;
  auto channel = std::make_unique<SLoopChannel>();
  auto* const connector = new CServerRelayConnector(*channel);
  moho::INetConnection* const toHost = connector->Connect(AddressOf(1001), PortOf(1001));
  toHost->PushReceiver(100, 120, &lobby);
  toHost->PushReceiver(200, 210, &lobby);
  connector->Pull();
  ASSERT_EQ(lobby.Count(kConnMade, toHost), 1u);

  channel.reset();
  connector->Pull();
  connector->Pull();
  EXPECT_EQ(lobby.Count(kConnLostEof, toHost), 1u);
  WriteMessage(*toHost, {kJoin, 3u, 0u}); // goes nowhere
  moho::INetConnection* const later = connector->Connect(AddressOf(1002), PortOf(1002));
  later->PushReceiver(200, 210, &lobby);
  connector->Pull();
  EXPECT_EQ(lobby.Count(kConnLostEof, later), 0u); // made after the channel went: waits quietly
  connector->Destroy();

  // The other order still tells the channel its connector went.
  SLoopChannel kept;
  auto* const second = new CServerRelayConnector(kept);
  second->Destroy();
  EXPECT_EQ(kept.connectorsGone, 1);
}

/**
 * Plan WP2.14: the host's launch against the match (server/RoomSignaller.h).
 */
TEST(
  LaunchCheck,
  TheMatchsMapAndSeatsAndNoSimMods
)
{
  using scfa::server::CheckLaunch;
  using scfa::server::SLaunchFacts;
  const SLaunchFacts match{"/maps/SCMP_009/SCMP_009_scenario.lua", {1001, 1002}, 0};
  EXPECT_EQ(
    CheckLaunch(SLaunchFacts{"/maps/scmp_009/scmp_009_scenario.lua", {1002, 1001}, 0}, match), ""
  ); // case, order
  EXPECT_NE(
    CheckLaunch(SLaunchFacts{"/maps/SCMP_010/SCMP_010_scenario.lua", {1001, 1002}, 0}, match).find("map"),
    std::string::npos
  );
  EXPECT_EQ(CheckLaunch(SLaunchFacts{match.scenario, {1001}, 0}, match), ""); // a seat empty: the map decides
  EXPECT_NE(CheckLaunch(SLaunchFacts{match.scenario, {}, 0}, match).find("enough"), std::string::npos); // nobody
  EXPECT_NE(
    CheckLaunch(SLaunchFacts{match.scenario, {1001, 1002, 1003}, 0}, match).find("slots"), std::string::npos
  ); // a stranger
  EXPECT_NE(CheckLaunch(SLaunchFacts{match.scenario, {1001, 1002}, 1}, match).find("sim mods"), std::string::npos);
  // A server started with --allow-sim-mods takes them; the other checks still hold.
  SLaunchFacts withMods = match;
  withMods.allowSimMods = true;
  EXPECT_EQ(CheckLaunch(SLaunchFacts{match.scenario, {1001, 1002}, 1}, withMods), "");
  EXPECT_NE(CheckLaunch(SLaunchFacts{match.scenario, {1001, 1003}, 1}, withMods).find("slots"), std::string::npos);
}

/**
 * Where the host may pick the map (--host-maps), another than the match's launches when the server can play it.
 */
TEST(
  LaunchCheck,
  AnotherMapWhereTheHostMayPick
)
{
  using scfa::server::CheckLaunch;
  using scfa::server::CheckMap;
  using scfa::server::SLaunchFacts;
  using scfa::server::SMapFacts;
  SLaunchFacts match{"/maps/SCMP_009/SCMP_009_scenario.lua", {1001, 1002, 1003}, 0};
  match.minHumans = 2;
  SLaunchFacts asked{"/maps/duel/duel_scenario.lua", {1001, 1002}, 0};
  asked.lastSlot = 2;

  // No facts of the map: the host may not pick one (an organiser's match, tools/cmd/server-host).
  EXPECT_NE(CheckLaunch(asked, match).find("stays on the map it was opened on"), std::string::npos);

  asked.map = SMapFacts{"Duel", true, "skirmish", 2};
  EXPECT_EQ(CheckLaunch(asked, match), "");
  // The other rules hold on it as on the match's own.
  SLaunchFacts alone = asked;
  alone.humans = {1001};
  EXPECT_NE(CheckLaunch(alone, match).find("enough"), std::string::npos);
  SLaunchFacts stranger = asked;
  stranger.humans = {1001, 4242};
  EXPECT_NE(CheckLaunch(stranger, match).find("uid 4242"), std::string::npos);
  SLaunchFacts mods = asked;
  mods.gameMods = 1;
  EXPECT_NE(CheckLaunch(mods, match).find("sim mods"), std::string::npos);

  // A map that isn't here, one that is no skirmish map, one with too few start spots; each named, at the pick (no
  // slots yet) as at the launch.
  SLaunchFacts pick;
  pick.scenario = asked.scenario;
  pick.map = SMapFacts{"duel", false, "", 0};
  EXPECT_EQ(CheckMap(pick, match), "the server doesn't have the map duel, or can't read it");
  pick.map = SMapFacts{"Black Day", true, "campaign", 4};
  EXPECT_EQ(CheckMap(pick, match), "Black Day isn't a skirmish map");
  pick.map = SMapFacts{"Alone", true, "skirmish", 1};
  EXPECT_EQ(CheckMap(pick, match), "Alone has 1 start spot, and the game needs at least 2 players");
  pick.map = SMapFacts{"Duel", true, "skirmish", 2};
  EXPECT_EQ(CheckMap(pick, match), "");
  asked.lastSlot = 3; // an AI in slot 3
  EXPECT_EQ(CheckLaunch(asked, match), "Duel has 2 start spots, and somebody is in slot 3");

  // The match's own map needs no facts, case aside.
  pick.scenario = "/maps/scmp_009/scmp_009_scenario.lua";
  pick.map.reset();
  EXPECT_EQ(CheckMap(pick, match), "");
}

/**
 * FAF's lobby makes observers of the players past the new map's slots, and a server's game has none.
 */
TEST(
  LaunchCheck,
  TheHostHearsWhenNotEverybodyCanPlay
)
{
  const scfa::server::SMapFacts duel{"Duel", true, "skirmish", 2};
  EXPECT_EQ(scfa::server::SpotsNotice(duel, 1), "");
  EXPECT_EQ(scfa::server::SpotsNotice(duel, 2), "");
  EXPECT_EQ(
    scfa::server::SpotsNotice(duel, 3),
    "Duel has 2 start spots for the 3 players in the lobby; whoever has no slot at the launch is out of the game"
  );
}

/**
 * A launch may leave the match's seats empty (the map's slots decide), down to MatchRules.MinPlayers.
 */
TEST(
  LaunchCheck,
  MinPlayersLeavesSeatsEmpty
)
{
  using scfa::server::CheckLaunch;
  using scfa::server::SLaunchFacts;
  SLaunchFacts match{"/maps/SCMP_038/SCMP_038_scenario.lua", {6132, 2002, 2003, 2004}, 0};
  match.minHumans = 2;
  EXPECT_EQ(CheckLaunch(SLaunchFacts{match.scenario, {2002, 6132}, 0}, match), "");
  EXPECT_EQ(CheckLaunch(SLaunchFacts{match.scenario, {6132, 2002, 2003, 2004}, 0}, match), "");
  // Too few, a stranger, or one player in two slots: still refused, naming the uids.
  EXPECT_NE(
    CheckLaunch(SLaunchFacts{match.scenario, {6132}, 0}, match).find("not in the slots: uid 2002, 2003, 2004"),
    std::string::npos
  );
  EXPECT_NE(
    CheckLaunch(SLaunchFacts{match.scenario, {6132, 9999}, 0}, match).find("not in the match: uid 9999"),
    std::string::npos
  );
  EXPECT_NE(
    CheckLaunch(SLaunchFacts{match.scenario, {6132, 6132}, 0}, match).find("not in the match: uid 6132"),
    std::string::npos
  );
  // Without MinPlayers one player is enough.
  match.minHumans = 0;
  EXPECT_EQ(CheckLaunch(SLaunchFacts{match.scenario, {2003}, 0}, match), "");
  // An organiser's match asks for every seat it was made with (the server sets minHumans to all of them).
  match.minHumans = 4;
  EXPECT_NE(
    CheckLaunch(SLaunchFacts{match.scenario, {6132, 2002, 2003}, 0}, match).find("uid 2004"), std::string::npos
  );
  EXPECT_EQ(CheckLaunch(SLaunchFacts{match.scenario, {6132, 2002, 2003, 2004}, 0}, match), "");
}

TEST(
  LaunchCheck,
  ARequestIsItsKindThenTheConfiguration
)
{
  const std::vector<std::uint8_t> configuration = {4u, 1u, 2u};
  const std::vector<std::uint8_t> message = scfa::remote::net::EncodeLaunchRequest(configuration);
  EXPECT_EQ(message, (std::vector<std::uint8_t>{scfa::remote::net::kLobbyLaunchRequest, 4u, 1u, 2u}));
  std::span<const std::uint8_t> back;
  ASSERT_TRUE(scfa::remote::net::IsLaunchRequest(message, back));
  EXPECT_EQ(std::vector<std::uint8_t>(back.begin(), back.end()), configuration);
  EXPECT_FALSE(
    scfa::remote::net::IsLaunchRequest(std::vector<std::uint8_t>{scfa::remote::net::kLobbyLaunchRequest}, back)
  );
  EXPECT_FALSE(scfa::remote::net::IsLaunchRequest(scfa::remote::net::EncodeRoomSignal(SRoomSignal{}), back));
}

/**
 * Plan WP11 step 3: a client's view is its own frame and its team's, less the team's blips of its own units.
 */
TEST(
  ViewMerge,
  OwnAndTeamLessBlipsOfOwnUnits
)
{
  using scfa::remote::client::CViewFrameMerger;
  const auto record = [](const std::uint32_t id) {
    scfa::remote::wire::SEntityRecord r{};
    r.id = id;
    return r;
  };
  scfa::remote::wire::SViewFrame own;
  own.frameId = 7;
  own.beat = 42;
  own.entities = {record(0x00500001u), record(0x00500009u)}; // army 5's units
  scfa::remote::wire::SViewFrame team;
  team.entities = {
    record(0x00500001u), record(0x00600002u), record(0x20000003u), record(0x30500004u), record(0x30600005u)
  };
  scfa::remote::wire::SViewFrame merged;
  std::uint64_t leftOut = 0;
  CViewFrameMerger::Merge(own, &team, 5, merged, leftOut);
  std::vector<std::uint32_t> ids;
  for (const auto& r : merged.entities) {
    ids.push_back(r.id);
  }
  // The own unit once, the ally's unit, the prop, the blip of army 6; the blip of army 5's own unit left out.
  EXPECT_EQ(ids, (std::vector<std::uint32_t>{0x00500001u, 0x00500009u, 0x00600002u, 0x20000003u, 0x30600005u}));
  EXPECT_EQ(leftOut, 1u);
  EXPECT_EQ(merged.beat, 42u);
  EXPECT_EQ(merged.frameId, 7u);
  EXPECT_TRUE(CViewFrameMerger::IsBlipOfArmy(0x30500004u, 5));
  EXPECT_FALSE(CViewFrameMerger::IsBlipOfArmy(0x30500004u, -1));
  EXPECT_FALSE(CViewFrameMerger::IsBlipOfArmy(0x00500001u, 5));

  // No team frame (cut from the team): the own frame alone.
  CViewFrameMerger::Merge(own, nullptr, 5, merged, leftOut);
  EXPECT_EQ(merged.entities.size(), 2u);
}

/**
 * Beat after beat the client writes the merged frame over records it held before. What comes out has to be the merge of
 * the same two frames into a fresh one, while units come, go, move and change hands between the two frames, and while
 * the team goes away and comes back.
 */
TEST(
  ViewMerge,
  DecodesOwnAndTeamFramesOverHeldRecords
)
{
  using scfa::remote::client::CViewFrameMerger;
  using scfa::remote::wire::SEntityRecord;
  using scfa::remote::wire::SViewFrame;
  constexpr std::int32_t kArmy = 5;
  constexpr std::uint32_t kBeats = 60u;
  scfa::remote::wire::SFrameCodec codec{};
  const auto record = [](const std::uint32_t id, const std::uint32_t beat, const float health) {
    SEntityRecord r{};
    r.id = id;
    r.health = health;
    r.position = {
      1000u + (id & 0xFFu) * 40u + ((id & 1u) != 0u ? beat * 8u : 0u), 200u, 3000u
    }; // every other one moves
    if ((id + beat) % 7u == 0u) {
      r.appearance.attachments = {id, beat}; // what the record written over must not leave behind
    }
    return r;
  };
  // Every fourth unit of the player is in the team's frame too, and stays there when the own frame loses it.
  const auto ownAt = [&](const std::uint32_t beat) {
    SViewFrame frame;
    frame.frameId = beat;
    frame.beat = beat;
    frame.serverMs = beat * 100u;
    for (std::uint32_t e = 0; e < 24u; ++e) {
      if ((e * 5u + beat / 2u) % 6u != 0u) {
        frame.entities.push_back(record(0x00500000u + e, beat, 100.0f + static_cast<float>(e)));
      }
    }
    return frame;
  };
  const auto teamAt = [&](const std::uint32_t beat) {
    SViewFrame frame;
    frame.frameId = beat;
    frame.beat = beat;
    for (std::uint32_t e = 0; e < 24u; e += 4u) {
      frame.entities.push_back(record(0x00500000u + e, beat, 1.0f));
    }
    for (const std::uint32_t first : {0x00600000u, 0x20000000u, 0x30500000u, 0x30600000u}) {
      for (std::uint32_t e = 0; e < 16u; ++e) {
        if ((e * 3u + beat) % 5u != 0u) {
          frame.entities.push_back(record(first + e, beat, static_cast<float>(beat / 4u + e)));
        }
      }
    }
    return frame;
  };
  const auto encoded = [&codec](const SViewFrame& frame, const SViewFrame* const base) {
    scfa::remote::wire::BitWriter writer;
    EXPECT_TRUE(scfa::remote::wire::EncodeFrame(frame, base, codec, writer));
    return std::vector<std::uint8_t>(writer.Bytes().begin(), writer.Bytes().end());
  };
  const auto hasTeam = [](const std::uint32_t beat) {
    return beat < 20u || (beat >= 27u && beat < 45u);
  };

  for (const std::uint32_t behind : {1u, 3u}) { // each frame is encoded against the one so many beats before
    SCOPED_TRACE(testing::Message() << "encoded against the frame " << behind << " before");
    CViewFrameMerger merger;
    merger.SetArmy(kArmy);
    SViewFrame merged;
    SViewFrame shown;
    std::uint64_t leftOut = 0;
    std::uint32_t both = 0;
    std::uint32_t teamAlone = 0;
    for (std::uint32_t beat = 1; beat <= kBeats; ++beat) {
      const SViewFrame own = ownAt(beat);
      const SViewFrame ownBase = ownAt(beat > behind ? beat - behind : 1u);
      const std::vector<std::uint8_t> ownBytes = encoded(own, beat > behind ? &ownBase : nullptr);
      const SViewFrame team = teamAt(beat);
      std::vector<std::uint8_t> teamBytes;
      if (hasTeam(beat)) {
        const bool based = beat > behind && hasTeam(beat - behind); // the first ones after a gap go in full
        const SViewFrame teamBase = teamAt(based ? beat - behind : beat);
        teamBytes = encoded(team, based ? &teamBase : nullptr);
      }
      ASSERT_TRUE(merger.Decode(ownBytes, teamBytes, codec, merged)) << "beat " << beat;
      SViewFrame fresh;
      CViewFrameMerger::Merge(own, hasTeam(beat) ? &team : nullptr, kArmy, fresh, leftOut);
      ASSERT_TRUE(merged == fresh) << "beat " << beat;
      EXPECT_EQ(merged.serverMs, own.serverMs);
      EXPECT_EQ(merger.BlipsLeftOut(), leftOut) << "beat " << beat;
      for (const SEntityRecord& r : merged.entities) {
        const bool ownArmy = (r.id >> 20u) == 0x005u;
        both += ownArmy && r.health >= 100.0f && (r.id & 3u) == 0u && hasTeam(beat) ? 1u : 0u;
        teamAlone += ownArmy && r.health < 100.0f ? 1u : 0u;
      }
      std::swap(merged, shown); // as the client does: the next merge writes over the frame shown before
    }
    EXPECT_GT(both, 0u) << "no unit was in both frames";
    EXPECT_GT(teamAlone, 0u) << "no unit was left to the team's frame";
    EXPECT_GT(leftOut, 0u);

    // The team that went away took its frames with it: nothing decodes against them.
    const SViewFrame late = teamAt(kBeats + 1u);
    const SViewFrame lateBase = teamAt(44u);
    const SViewFrame own = ownAt(kBeats + 1u);
    const SViewFrame ownBase = ownAt(kBeats);
    EXPECT_FALSE(merger.Decode(encoded(own, &ownBase), encoded(late, &lateBase), codec, merged));
  }
}

/**
 * Plan WP10.7: a server-mode player's sim-speed limit: lockstep's formula over the median view cost, and its message.
 */
TEST(
  SpeedLimit,
  LockstepsFormulaAndTheMessage
)
{
  using scfa::remote::SpeedLimitOfBeatMs;
  EXPECT_EQ(SpeedLimitOfBeatMs(100.0), 0);  // ten beats a second: +0
  EXPECT_EQ(SpeedLimitOfBeatMs(10.0), 10);  // a hundred: +10
  EXPECT_EQ(SpeedLimitOfBeatMs(50.0), 3);   // twenty: 10 log10(2) = 3.01, rounded down
  EXPECT_EQ(SpeedLimitOfBeatMs(200.0), -4); // five: -3.01, rounded down as RATE_GameRateToSpeed does
  EXPECT_EQ(SpeedLimitOfBeatMs(0.0), scfa::remote::kMaxSpeedLimit);
  EXPECT_EQ(SpeedLimitOfBeatMs(100000.0), scfa::remote::kMinSpeedLimit);
  scfa::remote::CSpeedMeter meter;
  for (std::size_t i = 0; i + 1 < scfa::remote::CSpeedMeter::kWindow; ++i) {
    meter.Add(i % 8 == 0 ? 400.0 : 20.0); // a slow beat now and then
  }
  EXPECT_FALSE(meter.Limit().has_value()); // not before a full window
  meter.Add(20.0);
  EXPECT_EQ(meter.Limit(), std::optional<int>(6)); // the median, 20 ms: fifty beats a second, +6
  // A machine at a step's edge: reported once it holds for a window, not at every flip.
  scfa::remote::CSpeedMeter edge;
  int reports = 0;
  std::optional<int> last;
  for (int view = 0; view < 400; ++view) {
    edge.Add(view % 2 == 0 ? 20.0 : 19.0); // +6 and +7 views alternate; the median holds +6 or +7
    if (const std::optional<int> settled = edge.Settled(); settled) {
      ++reports;
      last = settled;
    }
  }
  EXPECT_EQ(reports, 1);
  EXPECT_TRUE(last == std::optional<int>(6) || last == std::optional<int>(7));
  for (int view = 0; view < 100; ++view) {
    edge.Add(200.0); // the machine slows: -4, reported once it holds
    if (const std::optional<int> settled = edge.Settled(); settled) {
      ++reports;
      last = settled;
    }
  }
  EXPECT_EQ(reports, 2);
  EXPECT_EQ(last, std::optional<int>(-4));
  for (const int limit : {-10, -3, 0, 7, 50}) {
    EXPECT_EQ(scfa::remote::DecodeSpeedLimit(scfa::remote::EncodeSpeedLimit(limit)), std::optional<int>(limit))
      << limit;
  }
  EXPECT_EQ(
    scfa::remote::DecodeSpeedLimit(scfa::remote::EncodeSpeedLimit(99)), std::optional<int>(50)
  ); // clamped when sent
  std::vector<std::uint8_t> past = scfa::remote::EncodeSpeedLimit(0);
  past[1] = 61u; // 51
  EXPECT_FALSE(scfa::remote::DecodeSpeedLimit(past).has_value());
  std::vector<std::uint8_t> longer = scfa::remote::EncodeSpeedLimit(0);
  longer.push_back(0u);
  EXPECT_FALSE(scfa::remote::DecodeSpeedLimit(longer).has_value());
  EXPECT_FALSE(
    scfa::remote::DecodeSpeedLimit(
      std::vector<std::uint8_t>{static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::Chat), 10u}
    )
      .has_value()
  );
}

/**
 * Plan WP11.1: SetArmyIndex's request and answer, and the cameras SetGeomCams sends.
 */
TEST(
  FocusAndCameras,
  MessagesRoundTrip
)
{
  for (const int army : {-1, 0, 2, 15, scfa::remote::kMaxFocusArmy}) {
    EXPECT_EQ(scfa::remote::DecodeFocusArmy(scfa::remote::EncodeFocusArmy(army)), std::optional<int>(army)) << army;
  }
  std::vector<std::uint8_t> past = scfa::remote::EncodeFocusArmy(0);
  past[1] = static_cast<std::uint8_t>(scfa::remote::kMaxFocusArmy + 2);
  EXPECT_FALSE(scfa::remote::DecodeFocusArmy(past).has_value());
  std::vector<scfa::remote::SCameraReport> cameras(2);
  cameras[0].viewProjection[5] = 1.5f;
  cameras[1].lodScale = 0.25f;
  std::vector<scfa::remote::SCameraReport> back;
  ASSERT_TRUE(scfa::remote::DecodeCameras(scfa::remote::EncodeCameras(cameras), back));
  EXPECT_EQ(back, cameras);
  std::vector<scfa::remote::SCameraReport> many(9);
  ASSERT_TRUE(scfa::remote::DecodeCameras(scfa::remote::EncodeCameras(many), back));
  EXPECT_EQ(back.size(), scfa::remote::kMaxCameras); // at most four go
  std::vector<std::uint8_t> cut = scfa::remote::EncodeCameras(cameras);
  cut.pop_back();
  EXPECT_FALSE(scfa::remote::DecodeCameras(cut, back));
}

/**
 * Plan WP10.7 step 2: a link that falls further behind holds the game a step at a time; one that catches up lets go
 * halfway to the requested speed every two calm windows; one that is far but steady (its delay, not its throughput)
 * never holds it.
 */
TEST(
  LinkSpeed,
  FallingBehindHoldsTheGameSteadyDelayDoesNot
)
{
  using scfa::server::CLinkSpeedGovernor;
  using scfa::server::SLinkSample;
  CLinkSpeedGovernor governor;
  const auto at = [&governor](const double now, const int speed, const double behindSeconds) {
    const SLinkSample seat{1002, behindSeconds, false};
    return governor.Update(now, speed, 10, std::span<const SLinkSample>(&seat, 1u));
  };
  EXPECT_TRUE(at(0.0, 10, 3.0).empty()); // 3 s behind: the window starts
  EXPECT_TRUE(at(5.0, 10, 9.0).empty()); // within the window: nothing
  auto news = at(10.0, 10, 4.0);         // 4 s behind, 1 s further: held a step under +10
  ASSERT_EQ(news.size(), 1u);
  EXPECT_EQ(news[0].limit, std::optional<int>(9));
  EXPECT_EQ(governor.Slowest(), (std::optional<std::pair<int, std::int32_t>>(std::make_pair(9, 1002))));
  news = at(20.0, 9, 6.3); // still falling behind at +9: +8
  ASSERT_EQ(news.size(), 1u);
  EXPECT_EQ(news[0].limit, std::optional<int>(8));
  EXPECT_TRUE(at(30.0, 8, 1.6).empty()); // caught up: calm window 1
  news = at(40.0, 8, 0.3);               // 2: halfway to +10, a step at least
  ASSERT_EQ(news.size(), 1u);
  EXPECT_EQ(news[0].limit, std::optional<int>(9));
  EXPECT_TRUE(at(50.0, 9, 0.1).empty());
  news = at(60.0, 9, 0.1); // the next step reaches the requested +10: the limit goes
  ASSERT_EQ(news.size(), 1u);
  EXPECT_FALSE(news[0].limit.has_value());
  EXPECT_FALSE(governor.Slowest().has_value());
  // Held deep (-9 of a requested +0), the game comes back in five rises: -5, -3, -2, -1, then free.
  CLinkSpeedGovernor deep;
  const auto deepAt = [&deep](const double now, const int speed, const double behindSeconds) {
    const SLinkSample seat{1005, behindSeconds, false};
    return deep.Update(now, speed, 0, std::span<const SLinkSample>(&seat, 1u));
  };
  (void)deepAt(0.0, 0, 3.0);
  for (int window = 1; window <= 9; ++window) {
    news = deepAt(10.0 * window, 1 - window, 3.0 + window);
    ASSERT_EQ(news.size(), 1u) << window;
    EXPECT_EQ(news[0].limit, std::optional<int>(-window)) << window;
  }
  std::vector<std::optional<int>> rises;
  for (int window = 10; window < 40 && deep.Slowest(); ++window) {
    const int speed = deep.Slowest()->first;
    for (const scfa::server::SLinkNews& change : deepAt(10.0 * window, speed, 0.2)) {
      rises.push_back(change.limit);
    }
  }
  EXPECT_EQ(rises, (std::vector<std::optional<int>>{-5, -3, -2, -1, std::nullopt}));
  // A far link: 3 s behind every window, never further: no limit.
  CLinkSpeedGovernor steady;
  for (int window = 0; window < 10; ++window) {
    const SLinkSample seat{1001, 3.0, false};
    EXPECT_TRUE(steady.Update(10.0 * window, 10, 10, std::span<const SLinkSample>(&seat, 1u)).empty()) << window;
  }
  // A held link whose player leaves lets go of the game.
  CLinkSpeedGovernor leaving;
  SLinkSample seat{1003, 3.0, false};
  (void)leaving.Update(0.0, 10, 10, std::span<const SLinkSample>(&seat, 1u));
  seat.behindSeconds = 5.0;
  ASSERT_EQ(leaving.Update(10.0, 10, 10, std::span<const SLinkSample>(&seat, 1u)).size(), 1u);
  seat.gone = true;
  news = leaving.Update(11.0, 9, 10, std::span<const SLinkSample>(&seat, 1u));
  ASSERT_EQ(news.size(), 1u);
  EXPECT_FALSE(news[0].limit.has_value());
  EXPECT_FALSE(leaving.Slowest().has_value());
  // Plan WP3.8: a silent link (a crashed client, before its channel times out) falls behind ever further, and is held
  // to nothing: it isn't slow, it's gone quiet.
  CLinkSpeedGovernor silent;
  SLinkSample dead{1004, 3.0, false, 0.1};
  (void)silent.Update(0.0, 10, 10, std::span<const SLinkSample>(&dead, 1u));
  dead.behindSeconds = 6.0;
  dead.silentSeconds = 5.0;
  EXPECT_TRUE(silent.Update(10.0, 10, 10, std::span<const SLinkSample>(&dead, 1u)).empty());
  dead.behindSeconds = 16.0;
  dead.silentSeconds = 15.0;
  EXPECT_TRUE(silent.Update(20.0, 10, 10, std::span<const SLinkSample>(&dead, 1u)).empty());
  EXPECT_FALSE(silent.Slowest().has_value());
  // A stalled link (still heard, but confirming nothing: as far behind again as the window is long) takes no step down,
  // as slowing the game doesn't move it; it is said as stalled, and as moving again once it does.
  CLinkSpeedGovernor stall;
  SLinkSample stuck{1006, 3.0, false, 0.2};
  (void)stall.Update(0.0, 0, 0, std::span<const SLinkSample>(&stuck, 1u));
  stuck.behindSeconds = 13.0;
  news = stall.Update(10.0, 0, 0, std::span<const SLinkSample>(&stuck, 1u));
  ASSERT_EQ(news.size(), 1u);
  EXPECT_TRUE(news[0].stallChanged);
  EXPECT_TRUE(news[0].stalled);
  EXPECT_FALSE(news[0].limit.has_value());
  EXPECT_TRUE(stall.Stalled(1006));
  stuck.behindSeconds = 23.0;
  EXPECT_TRUE(stall.Update(20.0, 0, 0, std::span<const SLinkSample>(&stuck, 1u)).empty()); // still stalled: no news
  EXPECT_FALSE(stall.Slowest().has_value());
  stuck.behindSeconds = 0.4; // it moved and caught up
  news = stall.Update(30.0, 0, 0, std::span<const SLinkSample>(&stuck, 1u));
  ASSERT_EQ(news.size(), 1u);
  EXPECT_TRUE(news[0].stallChanged);
  EXPECT_FALSE(news[0].stalled);
  EXPECT_FALSE(stall.Stalled(1006));
  // A slow link that confirms a little each window (it fell 8 s behind in 10) is slow, not stalled: held a step.
  CLinkSpeedGovernor slow;
  SLinkSample crawling{1007, 3.0, false, 0.2};
  (void)slow.Update(0.0, 0, 0, std::span<const SLinkSample>(&crawling, 1u));
  crawling.behindSeconds = 11.0;
  news = slow.Update(10.0, 0, 0, std::span<const SLinkSample>(&crawling, 1u));
  ASSERT_EQ(news.size(), 1u);
  EXPECT_FALSE(news[0].stallChanged);
  EXPECT_EQ(news[0].limit, std::optional<int>(-1));
}

namespace
{
  /**
   * A seat message with a beat, as the host queues it: its kind, the beat as a varint, one byte of content.
   */
  std::vector<std::uint8_t> BeatMessage(
    const scfa::remote::net::ESeatMessage kind,
    const std::uint64_t beat
  )
  {
    std::vector<std::uint8_t> message;
    scfa::remote::net::ByteWriter writer(message);
    writer.Byte(static_cast<std::uint8_t>(kind));
    writer.Varint(beat);
    writer.Byte(0x5Au);
    return message;
  }

  /**
   * One beat as a host queues it: now and then new session-table entries, the Lua lane, the view, now and then a
   * check.
   */
  void KeepBeat(
    scfa::server::CViewTail& tail,
    const std::uint64_t beat,
    const std::uint32_t keepBeats
  )
  {
    using scfa::remote::net::ESeatMessage;
    if (beat % 4u == 3u) {
      tail.Keep(BeatMessage(ESeatMessage::SessionTables, beat), keepBeats);
    }
    tail.Keep(BeatMessage(ESeatMessage::LuaSync, beat), keepBeats);
    tail.Keep(BeatMessage(ESeatMessage::View, beat), keepBeats);
    if (beat % 8u == 0u) {
      tail.Keep(BeatMessage(ESeatMessage::ViewCheck, beat), keepBeats);
    }
    tail.Keep(BeatMessage(ESeatMessage::CommandAnswer, beat), keepBeats); // an answer is the old host's: never kept
  }
} // namespace

TEST(
  Carried_Players,
  APlayerFromAnotherHostGoesOnFromTheKeptViews
)
{
  using scfa::remote::net::ESeatMessage;
  scfa::server::CViewTail tail;
  for (std::uint64_t beat = 1; beat <= 10; ++beat) {
    KeepBeat(tail, beat, 100);
  }
  EXPECT_EQ(tail.Kept(), 10u + 10u + 2u + 1u); // views, Lua lanes, tables at 3 and 7, the check at 8

  // It holds the views up to beat 5, the tables of beat 3 and the Lua lane of beat 6 (which came ahead of its view).
  std::vector<std::vector<std::uint8_t>> lacking;
  ASSERT_TRUE(tail.Resume(5, 3, 6, lacking));
  EXPECT_EQ(tail.Kept(), 0u);
  std::vector<std::pair<ESeatMessage, std::uint64_t>> got;
  for (const std::vector<std::uint8_t>& message : lacking) {
    got.emplace_back(static_cast<ESeatMessage>(message[0]), scfa::server::CViewTail::BeatOf(message));
  }
  const std::vector<std::pair<ESeatMessage, std::uint64_t>> expected{
    {ESeatMessage::View, 6},
    {ESeatMessage::SessionTables, 7},
    {ESeatMessage::LuaSync, 7},
    {ESeatMessage::View, 7},
    {ESeatMessage::LuaSync, 8},
    {ESeatMessage::View, 8},
    {ESeatMessage::ViewCheck, 8},
    {ESeatMessage::LuaSync, 9},
    {ESeatMessage::View, 9},
    {ESeatMessage::LuaSync, 10},
    {ESeatMessage::View, 10},
  };
  EXPECT_EQ(got, expected);
  // What the host queues from then on goes as it comes.
  EXPECT_FALSE(tail.HeldAlready(BeatMessage(ESeatMessage::LuaSync, 11)));
  EXPECT_FALSE(tail.HeldAlready(BeatMessage(ESeatMessage::View, 11)));
}

TEST(
  Carried_Players,
  AHostThatNoLongerKeepsTheNextViewGivesAWholeOne
)
{
  scfa::server::CViewTail tail;
  std::vector<std::vector<std::uint8_t>> lacking;
  EXPECT_FALSE(tail.Resume(5, 5, 5, lacking)); // nothing kept at all
  for (std::uint64_t beat = 1; beat <= 300; ++beat) {
    KeepBeat(tail, beat, 100);
  }
  // Only the last 100 beats are kept: a player that holds beat 150 can't go on, one that holds beat 199 can.
  scfa::server::CViewTail other = tail;
  EXPECT_FALSE(tail.Resume(150, 150, 150, lacking));
  EXPECT_TRUE(lacking.empty());
  EXPECT_EQ(tail.Kept(), 0u);
  ASSERT_TRUE(other.Resume(199, 199, 199, lacking));
  ASSERT_FALSE(lacking.empty());
  EXPECT_EQ(scfa::server::CViewTail::BeatOf(lacking.front()), 200u);
}

TEST(
  Carried_Players,
  AHostBehindTheOneThatLeftLeavesOutWhatThePlayerHolds
)
{
  using scfa::remote::net::ESeatMessage;
  scfa::server::CViewTail tail;
  for (std::uint64_t beat = 1; beat <= 5; ++beat) {
    KeepBeat(tail, beat, 100);
  }
  // The player is three beats ahead of this host: nothing kept is new to it, and neither are the next three beats.
  std::vector<std::vector<std::uint8_t>> lacking;
  ASSERT_TRUE(tail.Resume(8, 7, 8, lacking));
  EXPECT_TRUE(lacking.empty());
  EXPECT_TRUE(tail.HeldAlready(BeatMessage(ESeatMessage::LuaSync, 6)));
  EXPECT_TRUE(tail.HeldAlready(BeatMessage(ESeatMessage::View, 6)));
  EXPECT_TRUE(tail.HeldAlready(BeatMessage(ESeatMessage::SessionTables, 7)));
  EXPECT_TRUE(tail.HeldAlready(BeatMessage(ESeatMessage::View, 8)));
  EXPECT_TRUE(tail.HeldAlready(BeatMessage(ESeatMessage::ViewCheck, 8)));
  EXPECT_FALSE(tail.HeldAlready(BeatMessage(ESeatMessage::View, 9)));
  EXPECT_TRUE(tail.HeldAlready(BeatMessage(ESeatMessage::LuaSync, 8))); // late, after the next view
  EXPECT_FALSE(tail.HeldAlready(BeatMessage(ESeatMessage::LuaSync, 9)));
  EXPECT_FALSE(tail.HeldAlready(BeatMessage(ESeatMessage::View, 11)));
  // Well past what it held, nothing is left out any more; and a new link forgets it at once.
  EXPECT_FALSE(tail.HeldAlready(BeatMessage(ESeatMessage::LuaSync, 8)));
}

TEST(
  Carried_Players,
  AGameLeavesAHostThatHasBeenSilentForTheSecondOne
)
{
  scfa::remote::CSecondHostRule rule;
  constexpr std::uint64_t kAfter = 3'000'000;
  std::uint64_t now = 50'000'000;
  // Connected and hearing from its host every frame: it stays.
  for (int frame = 0; frame < 100; ++frame, now += 100'000) {
    EXPECT_FALSE(rule.Due(now, 20'000, true, true, kAfter));
  }
  // The host stops: three seconds of frames later the game goes on with the second host, once.
  std::uint64_t silent = 0;
  int changes = 0;
  std::uint64_t changedAfter = 0;
  for (int frame = 0; frame < 40; ++frame, now += 100'000, silent += 100'000) {
    if (rule.Due(now, silent, true, false, kAfter)) {
      ++changes;
      changedAfter = silent;
      silent = 0; // a new session: the link counts from its start
    }
  }
  EXPECT_EQ(changes, 1);
  EXPECT_GT(changedAfter, kAfter);
  EXPECT_LE(changedAfter, kAfter + 100'000);
  // The second host is silent too: it gets the same three seconds before the game goes back.
  changes = 0;
  for (int frame = 0; frame < 25; ++frame, now += 100'000, silent += 100'000) {
    changes += rule.Due(now, silent, true, false, kAfter) ? 1 : 0;
  }
  EXPECT_EQ(changes, 1);
}

TEST(
  Carried_Players,
  SilenceWhileTheGameItselfStoodStillIsNotTheHosts
)
{
  scfa::remote::CSecondHostRule rule;
  constexpr std::uint64_t kAfter = 3'000'000;
  std::uint64_t now = 50'000'000;
  EXPECT_FALSE(rule.Due(now, 20'000, true, true, kAfter));
  // The game's thread loads a map for 20 seconds and reads nothing meanwhile: the link shows 20 s of silence at the
  // first check after it, and the host is not left for that.
  now += 20'000'000;
  EXPECT_FALSE(rule.Due(now, 20'000'000, true, true, kAfter));
  now += 100'000;
  EXPECT_FALSE(rule.Due(now, 20'100'000, true, true, kAfter));
  // Reading again and still nothing from the host for three more seconds: now it is the host's silence.
  bool left = false;
  for (int frame = 0; frame < 31 && !left; ++frame) {
    now += 100'000;
    left = rule.Due(now, 20'200'000 + static_cast<std::uint64_t>(frame) * 100'000, true, true, kAfter);
  }
  EXPECT_TRUE(left);
}

TEST(
  Carried_Players,
  AGameThatNeverReachedItsHostOrHasTheChangeTurnedOffStays
)
{
  constexpr std::uint64_t kAfter = 3'000'000;
  scfa::remote::CSecondHostRule never;
  scfa::remote::CSecondHostRule off;
  scfa::remote::CSecondHostRule lost;
  std::uint64_t now = 50'000'000;
  EXPECT_FALSE(off.Due(now, 0, true, true, 0));
  EXPECT_FALSE(lost.Due(now, 0, true, true, kAfter));
  for (int frame = 0; frame < 100; ++frame) {
    now += 100'000;
    const std::uint64_t silent = static_cast<std::uint64_t>(frame + 1) * 100'000;
    EXPECT_FALSE(never.Due(now, silent, true, false, kAfter)); // the first connect has its own limit
    EXPECT_FALSE(off.Due(now, silent, true, true, 0));
    EXPECT_FALSE(lost.Due(now, silent, false, false, kAfter)); // refused or closed: no host to leave
  }
}

TEST(
  ServerSeat,
  CheatsAllowedPassesAndTranslatesCheatOps
)
{
  using scfa::remote::net::ECommandAnswer;
  SGame game;
  scfa::server::CSeatIntake intake;
  intake.AddSeat(1, *game.one);
  intake.SetArmy(1, 0);

  scfa::remote::CViewIdMap map(0);
  constexpr std::uint32_t kSimBlip = 0x30100123u;
  const std::uint32_t viewBlip = map.EntityId(kSimBlip);
  ASSERT_NE(viewBlip, kSimBlip);

  const auto destroyCommand = [](const std::uint32_t entityId) {
    std::vector<std::uint8_t> bytes(7u, 0u);
    bytes[0] = static_cast<std::uint8_t>(ECmdStreamOp::CMDST_DestroyEntity);
    bytes[1] = static_cast<std::uint8_t>(bytes.size());
    bytes[2] = static_cast<std::uint8_t>(bytes.size() >> 8);
    std::memcpy(bytes.data() + 3u, &entityId, sizeof(entityId));
    return bytes;
  };

  std::vector<std::pair<std::uint64_t, ECommandAnswer>> answers;
  const auto drain = [&] {
    answers.clear();
    intake.Drain(nullptr, [&map](const std::int32_t army) -> const scfa::remote::CViewIdMap* {
      return army == 0 ? &map : nullptr;
    }, [](const std::int32_t, const std::uint32_t) {
      return false;
    }, [&answers](const std::int32_t uid, std::vector<std::uint8_t> message) {
      EXPECT_EQ(uid, 1);
      scfa::remote::net::ByteReader reader(message.data(), message.size());
      EXPECT_EQ(reader.Byte(), static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::CommandAnswer));
      const std::uint64_t beat = reader.Varint();
      const auto answer = static_cast<ECommandAnswer>(reader.Byte());
      EXPECT_TRUE(reader.Ok() && reader.AtEnd());
      answers.emplace_back(beat, answer);
    });
  };

  // Default (cheats off): DestroyEntity is refused before decoding.
  game.IssueBeats(1);
  (void)game.Available();
  const auto destroySeen = destroyCommand(viewBlip);
  ASSERT_TRUE(intake.Push(1, destroySeen.data(), destroySeen.size()));
  drain();
  ASSERT_EQ(answers.size(), 1u);
  EXPECT_EQ(answers[0].second, ECommandAnswer::Refused);
  EXPECT_EQ(game.one->Refused(ECmdStreamOp::CMDST_DestroyEntity), 1u);

  // Cheats on: DestroyEntity is decoded, view id translated to sim id, and applied.
  intake.SetCheats(scfa::remote::ESeatCheats::Units);
  game.one->SetCheats(scfa::remote::ESeatCheats::Units);
  const auto destroyUnknown = destroyCommand(0x3FFFFFFFu);
  const auto advance = Command(ECmdStreamOp::CMDST_Advance);
  const auto debugCommand = Command(ECmdStreamOp::CMDST_DebugCommand);
  ASSERT_TRUE(intake.Push(1, destroySeen.data(), destroySeen.size()));
  ASSERT_TRUE(intake.Push(1, destroyUnknown.data(), destroyUnknown.size()));
  ASSERT_TRUE(intake.Push(1, advance.data(), advance.size()));
  ASSERT_TRUE(intake.Push(1, debugCommand.data(), debugCommand.size()));
  drain();
  ASSERT_EQ(answers.size(), 4u);
  EXPECT_EQ(answers[0].second, ECommandAnswer::Applied);
  EXPECT_EQ(answers[1].second, ECommandAnswer::Dropped);
  EXPECT_EQ(answers[2].second, ECommandAnswer::Refused);
  EXPECT_EQ(answers[3].second, ECommandAnswer::Refused); // players' Lua isn't trusted here
  EXPECT_EQ(game.one->Refused(ECmdStreamOp::CMDST_DebugCommand), 1u);
  EXPECT_GE(intake.IdsTranslated(), 1u);

  game.IssueBeats(1);
  (void)game.Available();
  game.manager->UpdateStates(2);
  EXPECT_EQ(game.merged.Count(ECmdStreamOp::CMDST_DestroyEntity), 1);
  EXPECT_EQ(game.merged.SourceOf(ECmdStreamOp::CMDST_DestroyEntity), static_cast<int>(kSeatOneSource));
}

namespace
{
  /**
   * What a host sends a player for one beat: the view's two frames, and its check as the message carries it.
   */
  struct SSentView
  {
    std::vector<std::uint8_t> own;
    std::vector<std::uint8_t> team;
    std::vector<std::uint8_t> check;
  };

  /**
   * A host's side of one player's views (issue #721): units that move and lose health, each frame against the last.
   */
  class CTestViewHost
  {
  public:
    explicit CTestViewHost(
      const std::uint32_t outOfSyncFrom = 0xFFFFFFFFu
    )
      : mOutOfSyncFrom(outOfSyncFrom)
    {}

    [[nodiscard]] static scfa::remote::wire::SFrameCodec Codec()
    {
      return scfa::remote::wire::SFrameCodec{
        scfa::remote::wire::SPositionQuantizer::ForMap(1024.0f, 1024.0f), 1u << 12
      };
    }

    [[nodiscard]] SSentView Beat(
      const std::uint32_t beat,
      const bool whole = false,
      const bool withTeam = true
    )
    {
      SSentView sent;
      const scfa::remote::wire::SViewFrame own = Frame(beat, 0x00500001u, 6);
      sent.own = Encode(own, whole ? nullptr : mOwn.get());
      mOwn = std::make_unique<scfa::remote::wire::SViewFrame>(own);
      scfa::remote::SViewCheck check{beat, {scfa::remote::HashOfFrame(own), 0u}};
      if (withTeam) {
        const scfa::remote::wire::SViewFrame team = Frame(beat, 0x00600001u, 4);
        sent.team = Encode(team, whole ? nullptr : mTeam.get());
        mTeam = std::make_unique<scfa::remote::wire::SViewFrame>(team);
        check.held.team = scfa::remote::HashOfFrame(team);
      } else {
        mTeam.reset();
      }
      sent.check = scfa::remote::EncodeViewCheck(check);
      return sent;
    }

  private:
    [[nodiscard]] scfa::remote::wire::SViewFrame Frame(
      const std::uint32_t beat,
      const std::uint32_t firstId,
      const std::uint32_t count
    ) const
    {
      scfa::remote::wire::SViewFrame frame;
      frame.frameId = beat;
      frame.beat = beat;
      frame.serverMs = beat * 100u;
      for (std::uint32_t i = 0; i < count; ++i) {
        if (i == beat % 5u) {
          continue; // out of sight this beat
        }
        scfa::remote::wire::SEntityRecord record{};
        record.id = firstId + i;
        record.blueprint = 10u + i;
        record.army = 5u;
        record.position = {1000u + beat * 3u + i, 50u, 2000u + i};
        record.maxHealth = 100.0f;
        record.health = 100.0f - static_cast<float>(beat % 50u) - (beat >= mOutOfSyncFrom ? 1.0f : 0.0f);
        frame.entities.push_back(record);
      }
      return frame;
    }

    [[nodiscard]] static std::vector<std::uint8_t> Encode(
      const scfa::remote::wire::SViewFrame& frame,
      const scfa::remote::wire::SViewFrame* const baseline
    )
    {
      scfa::remote::wire::BitWriter writer;
      EXPECT_TRUE(scfa::remote::wire::EncodeFrame(frame, baseline, Codec(), writer));
      const std::span<const std::uint8_t> bytes = writer.Bytes();
      return {bytes.begin(), bytes.end()};
    }

    std::uint32_t mOutOfSyncFrom;
    std::unique_ptr<scfa::remote::wire::SViewFrame> mOwn; // the last sent
    std::unique_ptr<scfa::remote::wire::SViewFrame> mTeam;
  };

  /**
   * A player's side: the frames of `sent` into `held`; false when they don't decode.
   */
  [[nodiscard]] bool TakeView(
    scfa::remote::client::CViewFrameMerger& held,
    const SSentView& sent
  )
  {
    scfa::remote::wire::SViewFrame merged;
    return held.Decode(sent.own, sent.team, CTestViewHost::Codec(), merged);
  }

  /**
   * The check as the player reads it off the wire.
   */
  [[nodiscard]] scfa::remote::SViewCheck CheckOf(
    const SSentView& sent
  )
  {
    const std::optional<scfa::remote::SViewCheck> check = scfa::remote::DecodeViewCheck(sent.check);
    EXPECT_TRUE(check.has_value());
    return check.value_or(scfa::remote::SViewCheck{});
  }
} // namespace

TEST(
  Host_Checks,
  TheFramesHeldHashAsTheServerSays
)
{
  CTestViewHost host;
  scfa::remote::client::CViewFrameMerger held;
  held.SetArmy(5);
  EXPECT_EQ(held.HeldHashes(), scfa::remote::SFrameHashes{}); // nothing held yet
  for (std::uint32_t beat = 1; beat <= 40; ++beat) {
    // From beat 21 to 30 the player is cut from their team: no team frame, and nothing held of it. Then it comes back.
    const SSentView sent = host.Beat(beat, false, beat <= 20 || beat > 30);
    ASSERT_TRUE(TakeView(held, sent)) << "beat " << beat;
    const scfa::remote::SViewCheck check = CheckOf(sent);
    EXPECT_EQ(check.beat, beat);
    EXPECT_NE(check.held.own, 0u);
    EXPECT_EQ(check.held.team == 0u, beat > 20 && beat <= 30) << "beat " << beat;
    EXPECT_EQ(held.HeldHashes(), check.held) << "beat " << beat;
  }
}

TEST(
  Host_Checks,
  AViewCheckReadsOnlyWhole
)
{
  using scfa::remote::DecodeViewCheck;
  const std::vector<std::uint8_t> message =
    scfa::remote::EncodeViewCheck({300u, {0x1122334455667788ull, 0x99AABBCCDDEEFF00ull}});
  ASSERT_EQ(message.size(), 1u + 2u + 16u); // its kind, the beat as a varint, two hashes
  EXPECT_EQ(message[0], static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::ViewCheck));
  const std::optional<scfa::remote::SViewCheck> check = DecodeViewCheck(message);
  ASSERT_TRUE(check.has_value());
  EXPECT_EQ(check->beat, 300u);
  EXPECT_EQ(check->held.own, 0x1122334455667788ull);
  EXPECT_EQ(check->held.team, 0x99AABBCCDDEEFF00ull);
  EXPECT_EQ(scfa::server::CViewTail::BeatOf(message), 300u);

  for (std::size_t size = 0; size < message.size(); ++size) {
    EXPECT_FALSE(DecodeViewCheck(std::span<const std::uint8_t>(message.data(), size)).has_value()) << size;
  }
  std::vector<std::uint8_t> other = message;
  other[0] = static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::View);
  EXPECT_FALSE(DecodeViewCheck(other).has_value());
}

TEST(
  Host_Checks,
  ALostFrameIsAskedForWholeOnce
)
{
  using EVerdict = scfa::remote::client::CHeldViewCheck::EVerdict;
  CTestViewHost host;
  scfa::remote::client::CViewFrameMerger held;
  scfa::remote::client::CHeldViewCheck checks;
  int asked = 0;
  std::vector<EVerdict> verdicts;
  for (std::uint32_t beat = 1; beat <= 48; ++beat) {
    // Beat 9's view is lost, so what is encoded against it doesn't decode; the server's whole view comes with beat 36.
    const bool whole = beat == 36;
    const SSentView sent = host.Beat(beat, whole);
    if (beat != 9) {
      EXPECT_EQ(TakeView(held, sent), beat < 9 || beat >= 36) << "beat " << beat;
    }
    if (whole) {
      checks.TookWhole();
    }
    if (beat % 8u == 0u || whole) {
      verdicts.push_back(checks.Take(CheckOf(sent), held.HeldHashes()));
      asked += verdicts.back() == EVerdict::AskWhole ? 1 : 0;
      EXPECT_EQ(checks.Settled(), beat < 16 || beat >= 36) << "beat " << beat;
    }
  }
  // Checks at 8, 16, 24, 32, 36 (with the whole view), 40 and 48.
  EXPECT_EQ(
    verdicts,
    (std::vector<EVerdict>{
      EVerdict::Matches,
      EVerdict::AskWhole,
      EVerdict::Differs,
      EVerdict::Differs,
      EVerdict::MatchesAgain,
      EVerdict::Matches,
      EVerdict::Matches
    })
  );
  EXPECT_EQ(asked, 1);
  EXPECT_EQ(checks.Checks(), 7u);
  EXPECT_EQ(checks.Mismatches(), 3u);
}

TEST(
  Host_Checks,
  AMismatchThatStaysIsAskedAboutAgain
)
{
  using scfa::remote::client::CHeldViewCheck;
  using EVerdict = CHeldViewCheck::EVerdict;
  constexpr scfa::remote::SFrameHashes kSaid{1u, 2u};
  constexpr scfa::remote::SFrameHashes kHeld{1u, 3u}; // the team's frame alone differs
  CHeldViewCheck checks;
  EXPECT_EQ(checks.Take({8u, kSaid}, kHeld), EVerdict::AskWhole);
  int asked = 1;
  // No whole view comes (the server sends one at most every 10 s): nothing here blames the host.
  std::uint64_t beat = 16;
  for (; beat < 8u + CHeldViewCheck::kAskAgainBeats; beat += 8u) {
    EXPECT_EQ(checks.Take({beat, kSaid}, kHeld), EVerdict::Differs);
    EXPECT_FALSE(checks.Settled());
  }
  EXPECT_EQ(checks.Take({beat, kSaid}, kHeld), EVerdict::AskWhole);
  ++asked;
  EXPECT_EQ(asked, 2);
  EXPECT_FALSE(checks.Settled());
  // A whole view, and still not what the host says it sent: that is the host's own doing.
  checks.TookWhole();
  EXPECT_EQ(checks.Take({beat + 1u, kSaid}, kHeld), EVerdict::Differs);
  EXPECT_TRUE(checks.Settled());
  EXPECT_EQ(checks.Take({beat + 8u, kSaid}, kSaid), EVerdict::MatchesAgain);
  EXPECT_TRUE(checks.Settled());
  EXPECT_EQ(checks.Take({beat + 16u, kSaid}, kSaid), EVerdict::Matches);
}

TEST(
  Host_Checks,
  TwoHostsOfOneGameAgreeAndOneOutOfSyncDiffers
)
{
  using scfa::remote::client::CHostComparison;
  CTestViewHost host;
  CTestViewHost same;
  CTestViewHost strays(33); // its sim goes another way from beat 33 on
  scfa::remote::client::CViewFrameMerger held;
  CHostComparison quiet;
  CHostComparison loud;
  std::vector<std::uint32_t> differing;
  for (std::uint32_t beat = 1; beat <= 64; ++beat) {
    const SSentView sent = host.Beat(beat);
    ASSERT_TRUE(TakeView(held, sent));
    const scfa::remote::SViewCheck fromSame = CheckOf(same.Beat(beat));
    const scfa::remote::SViewCheck fromStray = CheckOf(strays.Beat(beat));
    if (beat % 8u != 0u) {
      continue;
    }
    // Either host may be the one ahead: the order the two sides come in doesn't matter.
    if (beat % 16u == 0u) {
      EXPECT_EQ(quiet.TakeOther(beat, fromSame.held), CHostComparison::EResult::NotYet);
      EXPECT_EQ(quiet.TakeOwn(beat, held.HeldHashes()), CHostComparison::EResult::Agree);
    } else {
      EXPECT_EQ(quiet.TakeOwn(beat, held.HeldHashes()), CHostComparison::EResult::NotYet);
      EXPECT_EQ(quiet.TakeOther(beat, fromSame.held), CHostComparison::EResult::Agree);
    }
    EXPECT_EQ(loud.TakeOwn(beat, held.HeldHashes()), CHostComparison::EResult::NotYet);
    if (loud.TakeOther(beat, fromStray.held) == CHostComparison::EResult::Differ) {
      differing.push_back(beat);
    }
  }
  EXPECT_EQ(quiet.Compared(), 8u);
  EXPECT_EQ(quiet.Differing(), 0u);
  EXPECT_EQ(quiet.Waiting(), 0u);
  EXPECT_EQ(loud.Compared(), 8u);
  EXPECT_EQ(differing, (std::vector<std::uint32_t>{40, 48, 56, 64}));
  EXPECT_EQ(loud.Differing(), differing.size());
  loud.Reset();
  EXPECT_EQ(loud.Compared(), 0u);
  EXPECT_EQ(loud.Differing(), 0u);
}

/**
 * A carried player's game that starts again in the middle of the game: a whole view, then what follows it, against the
 * checks of a second host that is ahead of it or behind.
 */
TEST(
  Host_Checks,
  AGameThatComesBackAgreesWithTheSecondHostFromItsFirstView
)
{
  using scfa::remote::client::CHostComparison;
  constexpr std::uint32_t kCameBack = 101;
  for (const std::uint32_t watchedFrom : {kCameBack - 40u, kCameBack + 20u}) {
    SCOPED_TRACE(watchedFrom);
    CTestViewHost host;
    CTestViewHost second;
    scfa::remote::client::CViewFrameMerger held;
    held.SetArmy(5);
    CHostComparison comparison;
    for (std::uint32_t beat = 1; beat <= kCameBack + 60u; ++beat) {
      const SSentView sent = host.Beat(beat, beat == kCameBack);
      const scfa::remote::SViewCheck other = CheckOf(second.Beat(beat));
      if (beat >= watchedFrom) {
        EXPECT_NE(comparison.TakeOther(beat, other.held), CHostComparison::EResult::Differ) << beat;
      }
      if (beat >= kCameBack) {
        ASSERT_TRUE(TakeView(held, sent)) << beat;
        EXPECT_NE(comparison.TakeOwn(beat, held.HeldHashes()), CHostComparison::EResult::Differ) << beat;
      }
    }
    EXPECT_EQ(comparison.Compared(), std::min(61u, kCameBack + 61u - watchedFrom));
    EXPECT_EQ(comparison.Differing(), 0u);
  }
}

TEST(
  Host_Checks,
  ChecksWhoseOtherSideNeverComesStayBounded
)
{
  using scfa::remote::client::CHostComparison;
  constexpr scfa::remote::SFrameHashes kHeld{7u, 8u};
  CHostComparison own;
  CHostComparison other;
  for (std::uint64_t beat = 8; beat <= 80'000; beat += 8) {
    ASSERT_EQ(own.TakeOwn(beat, kHeld), CHostComparison::EResult::NotYet);
    ASSERT_EQ(other.TakeOther(beat, kHeld), CHostComparison::EResult::NotYet);
    ASSERT_LE(own.Waiting(), CHostComparison::kMostBeats);
    ASSERT_LE(other.Waiting(), CHostComparison::kMostBeats);
  }
  EXPECT_EQ(own.Waiting(), CHostComparison::kMostBeats);
  // The newest are the ones kept: a host that is late still finds them, and nothing is said of the older ones.
  EXPECT_EQ(own.TakeOther(80'000, kHeld), CHostComparison::EResult::Agree);
  EXPECT_EQ(other.TakeOwn(80'000, kHeld), CHostComparison::EResult::Agree);
  EXPECT_EQ(own.TakeOther(8, kHeld), CHostComparison::EResult::NotYet);
  EXPECT_EQ(own.Compared(), 1u);
}

TEST(
  Host_Checks,
  AHostHalfAMinuteLateIsStillCompared
)
{
  using scfa::remote::client::CHostComparison;
  constexpr scfa::remote::SFrameHashes kHeld{7u, 8u};
  CHostComparison checks;
  constexpr std::uint64_t kStep = scfa::remote::kCarriedCheckEveryBeats;
  for (std::uint64_t beat = kStep; beat <= 300; beat += kStep) {
    ASSERT_EQ(checks.TakeOwn(beat, kHeld), CHostComparison::EResult::NotYet);
  }
  for (std::uint64_t beat = kStep; beat <= 300; beat += kStep) {
    ASSERT_EQ(checks.TakeOther(beat, kHeld), CHostComparison::EResult::Agree) << "beat " << beat;
  }
}

TEST(
  Host_Checks,
  ALargeGameIsCheckedOnEveryEighthBeatOnly
)
{
  using scfa::remote::ChecksBeat;
  constexpr std::uint32_t kOften = scfa::remote::kCarriedCheckEveryBeats;
  constexpr std::size_t kMost = scfa::remote::kMostRecordsCheckedOften;
  for (std::uint64_t beat = 1; beat <= 32; ++beat) {
    SCOPED_TRACE(beat);
    EXPECT_EQ(ChecksBeat(beat, kOften, 0u), beat % 2u == 0u);
    EXPECT_EQ(ChecksBeat(beat, kOften, kMost), beat % 2u == 0u);
    EXPECT_EQ(ChecksBeat(beat, kOften, kMost + 1u), beat % 8u == 0u);
    // A server's players are checked as often in every game.
    for (const std::size_t records : {std::size_t{0}, kMost, kMost + 1u}) {
      EXPECT_EQ(ChecksBeat(beat, scfa::remote::kCheckEveryBeats, records), beat % 8u == 0u) << records;
    }
  }
}

/**
 * One host counts more records than the check on the beats between is made for, the other one fewer.
 */
TEST(
  Host_Checks,
  HostsThatCheckAtDifferentBeatsAreStillCompared
)
{
  using scfa::remote::ChecksBeat;
  using scfa::remote::client::CHostComparison;
  constexpr std::uint32_t kOften = scfa::remote::kCarriedCheckEveryBeats;
  constexpr std::size_t kMost = scfa::remote::kMostRecordsCheckedOften;
  for (const auto& [ofHost, ofSecond] : {std::pair(kMost + 1u, kMost), std::pair(kMost, kMost + 1u)}) {
    SCOPED_TRACE(ofHost);
    CTestViewHost host;
    CTestViewHost same;
    CTestViewHost strays(33); // its sim goes another way from beat 33 on
    scfa::remote::client::CViewFrameMerger held;
    CHostComparison quiet;
    CHostComparison loud;
    std::vector<std::uint32_t> differing;
    for (std::uint32_t beat = 1; beat <= 64; ++beat) {
      ASSERT_TRUE(TakeView(held, host.Beat(beat)));
      const scfa::remote::SViewCheck fromSame = CheckOf(same.Beat(beat));
      const scfa::remote::SViewCheck fromStray = CheckOf(strays.Beat(beat));
      if (ChecksBeat(beat, kOften, ofSecond)) {
        EXPECT_EQ(quiet.TakeOther(beat, fromSame.held), CHostComparison::EResult::NotYet);
        EXPECT_EQ(loud.TakeOther(beat, fromStray.held), CHostComparison::EResult::NotYet);
      }
      if (ChecksBeat(beat, kOften, ofHost)) {
        EXPECT_NE(quiet.TakeOwn(beat, held.HeldHashes()), CHostComparison::EResult::Differ) << beat;
        if (loud.TakeOwn(beat, held.HeldHashes()) == CHostComparison::EResult::Differ) {
          differing.push_back(beat);
        }
      }
    }
    EXPECT_EQ(quiet.Compared(), 8u);
    EXPECT_EQ(quiet.Differing(), 0u);
    EXPECT_EQ(differing, (std::vector<std::uint32_t>{40, 48, 56, 64}));
  }
}

TEST(
  Host_Checks,
  AGameThatGrowsLargeGoesOnBeingCompared
)
{
  using scfa::remote::client::CHostComparison;
  // As many records after `beat` on both hosts: 8,000 at beat 20 and more from then on.
  const auto checked = [](const std::uint32_t beat) {
    return scfa::remote::ChecksBeat(
      beat, scfa::remote::kCarriedCheckEveryBeats, scfa::remote::kMostRecordsCheckedOften - 100u + beat * 5u
    );
  };
  for (const int secondAhead : {-5, 0, 5}) {
    SCOPED_TRACE(secondAhead);
    CTestViewHost host;
    CTestViewHost second;
    scfa::remote::client::CViewFrameMerger held;
    CHostComparison comparison;
    std::uint32_t secondBeat = 0;
    for (std::uint32_t beat = 1; beat <= 70; ++beat) {
      const SSentView sent = host.Beat(beat);
      ASSERT_TRUE(TakeView(held, sent));
      if (checked(beat)) {
        EXPECT_NE(comparison.TakeOwn(beat, held.HeldHashes()), CHostComparison::EResult::Differ) << beat;
      }
      while (static_cast<int>(secondBeat) < static_cast<int>(beat) + secondAhead) {
        const scfa::remote::SViewCheck other = CheckOf(second.Beat(++secondBeat));
        if (checked(secondBeat)) {
          EXPECT_NE(comparison.TakeOther(secondBeat, other.held), CHostComparison::EResult::Differ) << secondBeat;
        }
      }
    }
    EXPECT_EQ(comparison.Compared(), 16u); // the 10 even beats to 20, then 24, 32, 40, 48, 56 and 64
    EXPECT_EQ(comparison.Differing(), 0u);
    EXPECT_LE(comparison.Waiting(), 1u);
  }
}

TEST(
  Host_Checks,
  TheNextHostGoesOnAfterTheBeatsHeld
)
{
  using scfa::remote::net::ESeatMessage;
  scfa::remote::client::CHeldBeats held;
  EXPECT_FALSE(held.CanResume()); // no view yet
  held.Took(BeatMessage(ESeatMessage::SessionTables, 3));
  for (std::uint64_t beat = 1; beat <= 5; ++beat) {
    held.Took(BeatMessage(ESeatMessage::LuaSync, beat));
    held.Took(BeatMessage(ESeatMessage::View, beat));
  }
  held.Took(BeatMessage(ESeatMessage::LuaSync, 6)); // ahead of its view
  held.Took(BeatMessage(ESeatMessage::CommandAnswer, 90));
  held.Took(std::vector<std::uint8_t>{});
  ASSERT_TRUE(held.CanResume());

  // The new host reads the request as it reads any (ServerNet.cpp), and its kept views go on where the old one's end.
  const std::vector<std::uint8_t> request = held.EncodeResume();
  ASSERT_FALSE(request.empty());
  EXPECT_EQ(request[0], static_cast<std::uint8_t>(ESeatMessage::ResumeViews));
  scfa::remote::net::ByteReader reader(request.data() + 1, request.size() - 1u);
  const std::uint64_t view = reader.Varint();
  const std::uint64_t tables = reader.Varint();
  const std::uint64_t lua = reader.Varint();
  ASSERT_TRUE(reader.Ok() && reader.AtEnd());
  EXPECT_EQ(view, 5u);
  EXPECT_EQ(tables, 3u);
  EXPECT_EQ(lua, 6u);
  scfa::server::CViewTail tail;
  for (std::uint64_t beat = 1; beat <= 10; ++beat) {
    KeepBeat(tail, beat, 100);
  }
  std::vector<std::vector<std::uint8_t>> lacking;
  ASSERT_TRUE(tail.Resume(view, tables, lua, lacking));
  ASSERT_FALSE(lacking.empty());
  EXPECT_EQ(lacking.front(), BeatMessage(ESeatMessage::View, 6));
  for (const std::vector<std::uint8_t>& message : lacking) {
    held.Took(message);
  }
  EXPECT_TRUE(held.CanResume());
  EXPECT_EQ(held.View(), 10u);
  EXPECT_EQ(held.Tables(), 7u);
  EXPECT_EQ(held.Lua(), 10u);
}

TEST(
  Host_Checks,
  NoHostGoesOnFromTablesHeldInPart
)
{
  using scfa::remote::net::ESeatMessage;
  scfa::remote::client::CHeldBeats held;
  held.Took(BeatMessage(ESeatMessage::View, 20));
  EXPECT_TRUE(held.CanResume());
  held.Took(BeatMessage(ESeatMessage::SessionTables, 21)); // more of beat 21's may have been on its way
  EXPECT_FALSE(held.CanResume());
  EXPECT_FALSE(held.WholeViewComing());
  held.Took(BeatMessage(ESeatMessage::View, 21));
  EXPECT_TRUE(held.CanResume());

  // The host starts over: the tables' reset, every record again, then the whole view.
  held.Took(std::vector<std::uint8_t>{static_cast<std::uint8_t>(ESeatMessage::SessionTables), 0u, 1u});
  EXPECT_TRUE(held.WholeViewComing());
  EXPECT_FALSE(held.CanResume());
  held.Took(BeatMessage(ESeatMessage::SessionTables, 5));
  EXPECT_FALSE(held.CanResume());
  held.Took(BeatMessage(ESeatMessage::View, 30));
  EXPECT_FALSE(held.WholeViewComing());
  EXPECT_TRUE(held.CanResume());
  EXPECT_EQ(held.View(), 30u);
  EXPECT_EQ(held.Tables(), 5u);
}

namespace
{
  /**
   * A second host's end of a player's link: what it is asked, and what it answers with.
   */
  class CWatchedHost final : public scfa::remote::net::CServerLinks::IEvents
  {
  public:
    void OnJoined(
      std::int32_t,
      const scfa::remote::net::SEndpoint&,
      bool
    ) override
    {
      ++joined;
    }
    void OnMessage(
      std::int32_t,
      const std::vector<std::uint8_t>& message
    ) override
    {
      using scfa::remote::net::ESeatMessage;
      if (!message.empty() && message[0] == static_cast<std::uint8_t>(ESeatMessage::WatchViews)) {
        ++asked;
        answerOwed = true;
      }
      leaving += !message.empty() && message[0] == static_cast<std::uint8_t>(ESeatMessage::Leaving) ? 1 : 0;
    }
    void OnLost(
      std::int32_t
    ) override
    {}

    int joined = 0;
    int asked = 0;
    int leaving = 0;
    bool answerOwed = false;
  };
} // namespace

TEST(
  Host_Checks,
  ASecondLinkAsksForTheChecksAndTakesThemAlone
)
{
  using scfa::remote::client::COtherHostWatch;
  using scfa::remote::net::ESeatMessage;
  constexpr std::int32_t kUid = 5;
  const scfa::remote::net::Token token = scfa::remote::net::MakeToken("five");
  scfa::remote::net::CServerLinks server;
  ASSERT_TRUE(server.Open(scfa::remote::net::SEndpoint{0x7F000001u, 0u}).has_value());
  server.AddPlayer(kUid, token);
  CWatchedHost events;
  COtherHostWatch watch(kUid, token, server.Local(), {});
  ASSERT_TRUE(watch.Open({}).has_value());

  std::vector<scfa::remote::SViewCheck> got;
  int watching = 0;
  std::uint64_t nowUs = 1000u;
  for (int pass = 0; pass < 2500 && got.size() < 2u; ++pass, nowUs += 2000u) {
    server.Pump(nowUs, events);
    if (std::exchange(events.answerOwed, false)) {
      // A check, a message of another kind, a check cut short, and another check.
      std::vector<std::uint8_t> cut = scfa::remote::EncodeViewCheck({9u, {1u, 1u}});
      cut.pop_back();
      const std::vector<std::vector<std::uint8_t>> messages{
        scfa::remote::EncodeViewCheck({8u, {11u, 12u}}),
        BeatMessage(ESeatMessage::LuaSync, 9),
        cut,
        scfa::remote::EncodeViewCheck({16u, {21u, 22u}}),
      };
      for (const std::vector<std::uint8_t>& message : messages) {
        EXPECT_TRUE(server.SendReliable(kUid, message.data(), message.size()));
      }
    }
    watching += watch.Pump(nowUs) == COtherHostWatch::ENews::Watching ? 1 : 0;
    while (const std::optional<scfa::remote::SViewCheck> check = watch.TakeCheck()) {
      got.push_back(*check);
    }
    server.Wait(1);
  }
  ASSERT_EQ(got.size(), 2u);
  EXPECT_EQ(got[0].beat, 8u);
  EXPECT_EQ(got[0].held, (scfa::remote::SFrameHashes{11u, 12u}));
  EXPECT_EQ(got[1].beat, 16u);
  EXPECT_EQ(got[1].held, (scfa::remote::SFrameHashes{21u, 22u}));
  EXPECT_EQ(watching, 1);
  EXPECT_EQ(events.joined, 1);
  EXPECT_EQ(events.asked, 1);
  EXPECT_EQ(events.leaving, 0); // the seat there stays the player's
}

TEST(
  Host_Checks,
  ChecksOfALongFrameAllStay
)
{
  // The game reads its links while one frame takes 40 s: the checks of that time wait for the frame's end.
  using scfa::remote::client::COtherHostWatch;
  constexpr std::int32_t kUid = 5;
  constexpr std::uint64_t kChecks = 200;
  const scfa::remote::net::Token token = scfa::remote::net::MakeToken("five");
  scfa::remote::net::CServerLinks server;
  ASSERT_TRUE(server.Open(scfa::remote::net::SEndpoint{0x7F000001u, 0u}).has_value());
  server.AddPlayer(kUid, token);
  CWatchedHost events;
  COtherHostWatch watch(kUid, token, server.Local(), {});
  ASSERT_TRUE(watch.Open({}).has_value());

  std::uint64_t nowUs = 1000u;
  int passesLeft = 2500;
  for (; passesLeft > 0; --passesLeft, nowUs += 2000u) {
    server.Pump(nowUs, events);
    if (std::exchange(events.answerOwed, false)) {
      for (std::uint64_t check = 1; check <= kChecks; ++check) {
        const std::vector<std::uint8_t> message = scfa::remote::EncodeViewCheck({2u * check, {check, check}});
        EXPECT_TRUE(server.SendReliable(kUid, message.data(), message.size()));
      }
      passesLeft = 500; // time for all of them to arrive, none taken
    }
    (void)watch.Pump(nowUs);
    server.Wait(1);
  }
  std::uint64_t taken = 0;
  while (const std::optional<scfa::remote::SViewCheck> check = watch.TakeCheck()) {
    ++taken;
    EXPECT_EQ(check->beat, 2u * taken);
  }
  EXPECT_EQ(taken, kChecks);
}

TEST(
  Host_Checks,
  ASecondHostThatSendsViewsIsLeftAlone
)
{
  using scfa::remote::client::COtherHostWatch;
  constexpr std::int32_t kUid = 5;
  const scfa::remote::net::Token token = scfa::remote::net::MakeToken("five");
  scfa::remote::net::CServerLinks server;
  ASSERT_TRUE(server.Open(scfa::remote::net::SEndpoint{0x7F000001u, 0u}).has_value());
  server.AddPlayer(kUid, token);
  CWatchedHost events;
  COtherHostWatch watch(kUid, token, server.Local(), {});
  ASSERT_TRUE(watch.Open({}).has_value());

  bool gaveUp = false;
  std::uint64_t nowUs = 1000u;
  for (int pass = 0; pass < 5000 && !gaveUp; ++pass, nowUs += 2000u) {
    server.Pump(nowUs, events);
    if (std::exchange(events.answerOwed, false)) {
      const std::vector<std::uint8_t> view = BeatMessage(scfa::remote::net::ESeatMessage::View, 8);
      EXPECT_TRUE(server.SendReliable(kUid, view.data(), view.size()));
    }
    gaveUp = watch.Pump(nowUs) == COtherHostWatch::ENews::GaveUp;
    server.Wait(1);
  }
  EXPECT_TRUE(gaveUp);
  EXPECT_EQ(events.asked, COtherHostWatch::kMostViewSessions);
  EXPECT_FALSE(watch.TakeCheck().has_value());
  EXPECT_EQ(watch.Pump(nowUs), COtherHostWatch::ENews::None); // no more of it
}

TEST(
  ServerGameEnd,
  IsToldOnceAndOnlyWhenTheServerIsGoneForGood
)
{
  using scfa::remote::EServerGameEnd;
  constexpr std::uint64_t kSecond = 1'000'000;
  scfa::remote::CServerGameEndRule rule;
  // A minute of silence while the link is still being won back says nothing yet.
  for (std::uint64_t quiet = 0; quiet <= 60 * kSecond; quiet += kSecond) {
    EXPECT_FALSE(rule.Due(EServerGameEnd::None, quiet, false, false)) << quiet;
  }
  // Then the link is given up: told on that frame, and on none of the hundreds after it.
  int told = 0;
  for (int frame = 0; frame < 600; ++frame) {
    told += rule.Due(EServerGameEnd::Lost, 61 * kSecond + frame * 16'000u, false, false) ? 1 : 0;
  }
  EXPECT_EQ(told, 1);
  // The game was started again by its server meanwhile, or the link's state changed: still nothing new to read.
  EXPECT_FALSE(rule.Due(EServerGameEnd::Closed, 90 * kSecond, false, false));
}

TEST(
  ServerGameEnd,
  OnlyAFaultLeavesTheMatchOpen
)
{
  using scfa::remote::ClosedForGood;
  using scfa::remote::ClosingWords;
  EXPECT_EQ(ClosingWords(true, "", ""), "the game is done");
  EXPECT_TRUE(ClosedForGood(ClosingWords(true, "", "")));
  EXPECT_TRUE(ClosedForGood(ClosingWords(false, "", "")));
  EXPECT_EQ(ClosingWords(false, "", "the organiser: rain"), "stopped by the organiser: rain");
  EXPECT_TRUE(ClosedForGood(ClosingWords(false, "", "the organiser: rain")));
  EXPECT_TRUE(ClosedForGood(ClosingWords(false, "", "signal 15")));
  // A server that fails may be started again and go on with the game, so the match stays on file.
  EXPECT_EQ(ClosingWords(false, "the sim driver failed", ""), "the sim driver failed");
  EXPECT_FALSE(ClosedForGood(ClosingWords(false, "the sim driver failed", "")));
  EXPECT_FALSE(ClosedForGood(""));
}

TEST(
  ServerGameEnd,
  TheLastViewsOfAClosedGameComeFirst
)
{
  using scfa::remote::EServerGameEnd;
  constexpr std::uint64_t kSecond = 1'000'000;
  scfa::remote::CServerGameEndRule rule;
  // The server says that it closes while it still sends the game's last views, with the result in them.
  EXPECT_FALSE(rule.Due(EServerGameEnd::Closed, 0, true, false));
  EXPECT_FALSE(rule.Due(EServerGameEnd::Closed, 2 * kSecond, false, false));
  EXPECT_FALSE(rule.Due(EServerGameEnd::Closed, 5 * kSecond, true, false));
  EXPECT_TRUE(rule.Due(EServerGameEnd::Closed, 6 * kSecond, false, false));

  // Views that nothing shows any more don't keep the player from reading it.
  scfa::remote::CServerGameEndRule stuck;
  EXPECT_FALSE(stuck.Due(EServerGameEnd::Closed, 9 * kSecond, true, false));
  EXPECT_TRUE(stuck.Due(EServerGameEnd::Closed, 10 * kSecond, true, false));

  // A player who ended their game (the score screen, the menu's exit) isn't told.
  scfa::remote::CServerGameEndRule leaver;
  EXPECT_FALSE(leaver.Due(EServerGameEnd::Closed, 20 * kSecond, false, true));
  EXPECT_FALSE(leaver.Due(EServerGameEnd::Lost, 90 * kSecond, false, true));
}
