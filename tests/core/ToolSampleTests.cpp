// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The engine against the samples that the Go programs in tools/ are tested with (tests/samples/README.md): a desync
// dump, and the packets of the UDP transport.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include <gtest/gtest.h>
#include <zlib.h>

#include "CoreTestSupport.h"
#include "moho/net/SNetPacket.h"
#include "moho/sim/DesyncDump.h"
#include "online/Zip.h"

namespace
{
  using scfa_core_tests::ReadWholeFile;
  using Files = std::vector<std::pair<std::string, std::string>>; // name and text, in the archive's order

  std::string SamplePath(
    const std::string& name
  )
  {
    return std::string(SCFA_SAMPLES_DIR) + "/" + name;
  }

  Files FilesOfZip(
    const std::string& path
  )
  {
    const auto entries = scfa::online::ReadZip(ReadWholeFile(path));
    if (!entries) {
      ADD_FAILURE() << path << ": " << entries.error();
      return {};
    }
    Files files;
    for (const auto& entry : *entries) {
      files.emplace_back(entry.name, entry.data);
    }
    return files;
  }

  std::string Gunzip(
    const std::string& bytes
  )
  {
    std::string text;
    z_stream stream{};
    if (inflateInit2(&stream, MAX_WBITS + 16) != Z_OK) {
      return text;
    }
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(bytes.data()));
    stream.avail_in = static_cast<uInt>(bytes.size());
    int status = Z_OK;
    while (status == Z_OK) {
      char chunk[4096];
      stream.next_out = reinterpret_cast<Bytef*>(chunk);
      stream.avail_out = sizeof(chunk);
      status = inflate(&stream, Z_NO_FLUSH);
      text.append(chunk, sizeof(chunk) - stream.avail_out);
    }
    (void)inflateEnd(&stream);
    EXPECT_EQ(status, Z_STREAM_END);
    return text;
  }

  Files FilesOfTarGz(
    const std::string& path
  )
  {
    const std::string tar = Gunzip(ReadWholeFile(path));
    Files files;
    std::size_t at = 0;
    while (at + 512u <= tar.size() && tar[at] != '\0') {
      const std::string name = tar.c_str() + at;
      const std::size_t size = std::stoull(tar.substr(at + 124u, 11u), nullptr, 8);
      at += 512u;
      if (size > tar.size() - at) {
        ADD_FAILURE() << path << ": " << name << " is cut off";
        break;
      }
      files.emplace_back(name, tar.substr(at, size));
      at += (size + 511u) / 512u * 512u;
    }
    return files;
  }

  /**
   * beats.csv without the stored size, which another version of zlib changes.
   */
  std::string WithoutStoredBytes(
    const std::string& table
  )
  {
    std::string out;
    std::istringstream lines(table);
    for (std::string line; std::getline(lines, line);) {
      const std::size_t from = line.find(',', line.find(',') + 1u);
      out += line.starts_with("beat,") ? line : line.substr(0, from) + line.substr(line.find(',', from + 1u));
      out += '\n';
    }
    return out;
  }

  void ExpectSameFiles(
    const Files& made,
    const Files& sample
  )
  {
    std::vector<std::string> madeNames;
    std::vector<std::string> sampleNames;
    for (const auto& file : made) {
      madeNames.push_back(file.first);
    }
    for (const auto& file : sample) {
      sampleNames.push_back(file.first);
    }
    ASSERT_EQ(madeNames, sampleNames);
    for (std::size_t i = 0; i < made.size(); ++i) {
      SCOPED_TRACE(made[i].first);
      if (made[i].first == "beats.csv") {
        EXPECT_EQ(WithoutStoredBytes(made[i].second), WithoutStoredBytes(sample[i].second));
      } else {
        EXPECT_EQ(made[i].second, sample[i].second);
      }
    }
  }

  /**
   * A game of two in which the second player's health value differed at beat 300.
   */
  void WriteDump(
    const std::string& zipPath,
    const std::string& uploadPath
  )
  {
    const std::string agreed = "0123456789abcdef0123456789abcdef";
    const std::string ours = "11111111111111111111111111111111";
    const std::string theirs = "22222222222222222222222222222222";
    moho::SDesyncDumpFacts facts;
    facts.mBuildLabel = "sample";
    facts.mBuildIdentity = "sample x64";
    facts.mBuildCommit = "0123456789ab";
    facts.mBuildArch = "x64";
    facts.mFafGameVersion = 3841;
    facts.mSimFixes = 5;
    facts.mMap = "/maps/scmp_009/scmp_009.scmap";
    facts.mGameModsMd5 = "d41d8cd98f00b204e9800998ecf8427e";
    facts.mFafGameId = "424242";
    facts.mCommandSources = {"Alpha", "Beta, \"B\""};
    facts.mArmies = {{0, "Alpha", "ARMY_1"}, {1, "Beta, \"B\"", "ARMY_2"}};
    facts.mLocalArmy = 0;
    facts.mLastAgreedBeat = 250;
    facts.mDumpBeat = 331;
    facts.mRecords = {{300, 1, 303, ours, theirs}};
    facts.mChecksumPeriod = 50;
    facts.mSimWorkers = 4;
    facts.mFpu.mMxcsr = 0x1F80u;
    facts.mFpuAtStart.mMxcsr = 0x1F80u;
    facts.mSwitches = "ren_VSync=1\nsim_DesyncDump=-1\n";
    facts.mReplayPath = "gpgnet://127.0.0.1:1/424242/Alpha.SCFAreplay";

    moho::SDesyncDumpTexts texts;
    texts.mHeader = moho::DESYNC_DumpHeader(facts);
    texts.mHashes = moho::DESYNC_DumpHashes(
      std::vector<moho::SDesyncDumpHash>{
        {250, 0, "Alpha", agreed, agreed},
        {250, 1, "Beta, \"B\"", agreed, agreed},
        {300, 0, "Alpha", ours, ours},
        {300, 1, "Beta, \"B\"", theirs, ours}
      }
    );
    texts.mState = "beat 331\nEntities\n0x00000000 bp=uel0001 army=0 health=12000.0 0x463b8000\n";
    texts.mLog = "info: a line of the log\n";
    texts.mEnvironment = "a line about the computer\n";
    texts.mModules = "a loaded library\n";

    std::vector<moho::SDesyncDumpBeat> beats(2);
    ASSERT_TRUE(moho::DESYNC_PackBeat("********** beat 0 **********\n", beats[0]));
    ASSERT_TRUE(
      moho::DESYNC_PackBeat(
        "********** beat 300 **********\nDirty Entities\n  0x00000000\n    health: 12000.0 0x463b8000\n", beats[1]
      )
    );
    beats[1].mBeat = 300;
    beats[1].mWorkers = 4;
    beats[1].mCommands = 3;
    for (moho::SDesyncDumpBeat& beat : beats) {
      beat.mFpu.mMxcsr = 0x1F80u;
    }
    const std::vector<const moho::SDesyncDumpBeat*> list{&beats[0], &beats[1]};

    std::FILE* file = std::fopen(zipPath.c_str(), "wb");
    ASSERT_NE(file, nullptr);
    moho::CDesyncDumpZip zip(texts);
    std::size_t entries = zip.TextBytes();
    for (const moho::SDesyncDumpBeat& beat : beats) {
      entries += moho::DESYNC_DumpBeatBytes(beat);
    }
    const std::uint32_t size = zip.Write(file, list, "a first note, longer than the one that replaces it\n");
    (void)std::fclose(file);
    EXPECT_EQ(size, std::filesystem::file_size(zipPath));
    EXPECT_LT(entries, size);
    file = std::fopen(zipPath.c_str(), "r+b");
    ASSERT_NE(file, nullptr);
    const std::uint32_t again = zip.RewriteNotes(file, "a note\n");
    (void)std::fclose(file);
    std::filesystem::resize_file(zipPath, again);

    file = std::fopen(uploadPath.c_str(), "wb");
    ASSERT_NE(file, nullptr);
    EXPECT_TRUE(moho::DESYNC_WriteDumpUpload(file, texts, list, "a note\n"));
    (void)std::fclose(file);
  }

  std::string Unhex(
    const std::string& hex
  )
  {
    std::string bytes;
    for (std::size_t i = 0; i + 1u < hex.size(); i += 2u) {
      bytes.push_back(static_cast<char>(std::stoi(hex.substr(i, 2u), nullptr, 16)));
    }
    return bytes;
  }

  /**
   * What a packet body holds in all of its handshakes.
   */
  template <class Body>
  void ExpectHandshake(
    const Body& body,
    const std::map<std::string, std::string>& row
  )
  {
    EXPECT_EQ(std::to_string(static_cast<std::int32_t>(body.protocol)), row.at("protocol"));
    EXPECT_EQ(body.protocol, moho::ENetProtocolType::kUdp);
    EXPECT_EQ(std::to_string(body.time), row.at("time"));
    EXPECT_EQ(std::to_string(static_cast<int>(body.comp)), row.at("compression"));
    EXPECT_EQ(std::string(body.senderNonce, sizeof(body.senderNonce)), Unhex(row.at("sender")));
  }
} // namespace

TEST(
  ToolSamples,
  TheDesyncDumpHasTheSamplesFilesColumnsAndKeys
)
{
  const auto folder = std::filesystem::temp_directory_path() / "scfa-desync-dump-sample";
  std::filesystem::create_directories(folder);
  const std::string zip = (folder / "desync-dump.zip").string();
  const std::string upload = (folder / "desync-dump.tar.gz").string();
  ASSERT_NO_FATAL_FAILURE(WriteDump(zip, upload));
  {
    SCOPED_TRACE("the zip");
    ExpectSameFiles(FilesOfZip(zip), FilesOfZip(SamplePath("desync-dump.zip")));
  }
  {
    SCOPED_TRACE("the upload");
    ExpectSameFiles(FilesOfTarGz(upload), FilesOfTarGz(SamplePath("desync-dump.tar.gz")));
  }
  {
    SCOPED_TRACE("both forms of the new one");
    ExpectSameFiles(FilesOfZip(zip), FilesOfTarGz(upload));
  }
  if (HasFailure()) {
    std::puts(("If the change is meant, these are the new samples: " + folder.string()).c_str());
  } else {
    std::filesystem::remove_all(folder);
  }
}

TEST(
  ToolSamples,
  ThePacketsAreTheSamples
)
{
  const std::map<std::string, moho::EPacketType> types{
    {"PT_Connect", moho::PT_Connect},
    {"PT_Answer", moho::PT_Answer},
    {"PT_Data", moho::PT_Data},
    {"PT_Ack", moho::PT_Ack},
    {"PT_KeepAlive", moho::PT_KeepAlive},
    {"PT_Goodbye", moho::PT_Goodbye},
    {"PT_NATTraversal", moho::PT_NATTraversal},
  };
  std::ifstream sample(SamplePath("net-packets.txt"));
  std::size_t seen = 0;
  for (std::string line; std::getline(sample, line);) {
    if (line.empty() || line.starts_with('#')) {
      continue;
    }
    std::map<std::string, std::string> row;
    std::istringstream words(line);
    for (std::string word; words >> word;) {
      const std::size_t equals = word.find('=');
      row[word.substr(0, equals)] = word.substr(equals + 1u);
    }
    SCOPED_TRACE(row["type"]);
    ASSERT_TRUE(types.contains(row["type"]));
    ++seen;
    const moho::EPacketType type = types.at(row["type"]);
    EXPECT_EQ(std::to_string(static_cast<int>(type)), row.at("number"));
    const std::string bytes = Unhex(row.at("bytes"));
    ASSERT_FALSE(bytes.empty());
    EXPECT_EQ(static_cast<unsigned char>(bytes[0]), type);
    if (type == moho::PT_NATTraversal) { // no header: the marker, then the message
      EXPECT_EQ(bytes.substr(1), Unhex(row.at("message")));
      continue;
    }
    moho::SNetPacketHeader header;
    ASSERT_GE(bytes.size(), sizeof(header));
    std::memcpy(static_cast<void*>(&header), bytes.data(), sizeof(header));
    EXPECT_EQ(std::to_string(std::uint32_t{header.mEarlyMask}), row.at("early"));
    EXPECT_EQ(std::to_string(std::uint16_t{header.mSerialNumber}), row.at("serial"));
    EXPECT_EQ(std::to_string(std::uint16_t{header.mInResponseTo}), row.at("response"));
    EXPECT_EQ(std::to_string(std::uint16_t{header.mSequenceNumber}), row.at("sequence"));
    EXPECT_EQ(std::to_string(std::uint16_t{header.mExpectedSequenceNumber}), row.at("expected"));
    EXPECT_EQ(std::to_string(std::uint16_t{header.mPayloadLength}), row.at("length"));
    const std::string body = bytes.substr(sizeof(header));
    ASSERT_EQ(body.size(), header.mPayloadLength);
    if (type == moho::PT_Connect) {
      moho::SPacketBodyConnect connect;
      ASSERT_EQ(body.size(), sizeof(connect));
      std::memcpy(static_cast<void*>(&connect), body.data(), sizeof(connect));
      ExpectHandshake(connect, row);
    } else if (type == moho::PT_Answer) {
      moho::SPacketBodyAnswer answer;
      ASSERT_EQ(body.size(), sizeof(answer));
      std::memcpy(static_cast<void*>(&answer), body.data(), sizeof(answer));
      ExpectHandshake(answer, row);
      EXPECT_EQ(std::string(answer.receiverNonce, sizeof(answer.receiverNonce)), Unhex(row.at("receiver")));
    } else if (type == moho::PT_Data) {
      EXPECT_EQ(body, Unhex(row.at("data")));
    } else {
      EXPECT_TRUE(body.empty());
    }
  }
  EXPECT_EQ(seen, types.size());
}
