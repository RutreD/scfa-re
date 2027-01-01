// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa_update (src/update, issue #648), what the game's launcher, scfa-re-setup and the release signing tool share:
// the release key is the one in tools/release/release-signing.pub.pem, a signature made with a key checks only
// against that key, PEM keys read, release.json's checks, fa_path.lua's lines, and FAF's file list rules.

#include <gtest/gtest.h>

#include "SetupTestSupport.h"
#include "TestServer.h"
#include "update/FafGameFiles.h"
#include "update/ReleaseSigning.h"

namespace
{
  using namespace scfa::setup::test;

  std::string Base64(
    const std::string& bytes
  )
  {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    std::size_t i = 0;
    for (; i + 2 < bytes.size(); i += 3) {
      const unsigned v = (static_cast<unsigned char>(bytes[i]) << 16) |
        (static_cast<unsigned char>(bytes[i + 1]) << 8) | static_cast<unsigned char>(bytes[i + 2]);
      out += kAlphabet[v >> 18];
      out += kAlphabet[(v >> 12) & 63];
      out += kAlphabet[(v >> 6) & 63];
      out += kAlphabet[v & 63];
    }
    if (i + 1 == bytes.size()) {
      const unsigned v = static_cast<unsigned char>(bytes[i]) << 16;
      out += std::string{kAlphabet[v >> 18], kAlphabet[(v >> 12) & 63], '=', '='};
    } else if (i + 2 == bytes.size()) {
      const unsigned v = (static_cast<unsigned char>(bytes[i]) << 16) | (static_cast<unsigned char>(bytes[i + 1]) << 8);
      out += std::string{kAlphabet[v >> 18], kAlphabet[(v >> 12) & 63], kAlphabet[(v >> 6) & 63], '='};
    }
    return out;
  }

  std::string PemOf(
    const std::string& der
  )
  {
    return "-----BEGIN PRIVATE KEY-----\n" + Base64(der) + "\n-----END PRIVATE KEY-----\n";
  }

  /**
   * `seed` as `openssl genpkey -algorithm ed25519` writes a private key.
   */
  std::string PrivateKeyPem(
    const moho::Ed25519Key& seed
  )
  {
    std::string der("\x30\x2e\x02\x01\x00\x30\x05\x06\x03\x2b\x65\x70\x04\x22\x04\x20", 16);
    der.append(reinterpret_cast<const char*>(seed.data()), seed.size());
    return PemOf(der);
  }

  /**
   * `seed` as a version 1 OneAsymmetricKey with its [1] public key (RFC 8410 section 10.3), the DER bytes.
   */
  std::string PrivateKeyV1Der(
    const moho::Ed25519Key& seed
  )
  {
    std::string der("\x30\x51\x02\x01\x01\x30\x05\x06\x03\x2b\x65\x70\x04\x22\x04\x20", 16);
    der.append(reinterpret_cast<const char*>(seed.data()), seed.size());
    const moho::Ed25519Key key = moho::Ed25519PublicKey(seed);
    der.append("\x81\x21\x00", 3);
    der.append(reinterpret_cast<const char*>(key.data()), key.size());
    return der;
  }
} // namespace

// The PEM file the release key is published as and the key the game, setup and the signing tool use are one key.
TEST(
  UpdateReleaseKey,
  PemFileIsTheCompiledKey
)
{
  const std::string pem =
    Read(std::filesystem::path(SCFA_SOURCE_DIR) / "tools" / "release" / "release-signing.pub.pem");
  ASSERT_FALSE(pem.empty());
  const auto key = moho::ParseEd25519PublicKeyPem(pem);
  ASSERT_TRUE(key.has_value()) << key.error();
  EXPECT_EQ(*key, moho::kReleaseSigningKey);
}

TEST(
  UpdateReleaseKey,
  SignAndVerify
)
{
  const moho::Ed25519Key seed = TestSeed();
  const moho::Ed25519Key key = moho::Ed25519PublicKey(seed);
  const std::string data = R"({"tag":"2026.11.016"})";
  const std::string sig = moho::SignEd25519(seed, data);
  ASSERT_EQ(sig.size(), 64u);
  EXPECT_TRUE(moho::VerifyEd25519(key, data, sig));
  EXPECT_FALSE(moho::VerifyEd25519(key, data + " ", sig)) << "a changed file passed";
  EXPECT_FALSE(moho::VerifyEd25519(key, data, sig.substr(0, 10))) << "a short signature passed";
  EXPECT_FALSE(moho::VerifyReleaseSignature(data, sig)) << "another key's signature passed the release key";
}

TEST(
  UpdateReleaseKey,
  ReadsPrivateKeyPem
)
{
  const auto seed = moho::ParseEd25519PrivateKeyPem(PrivateKeyPem(TestSeed()));
  ASSERT_TRUE(seed.has_value()) << seed.error();
  EXPECT_EQ(*seed, TestSeed());
  EXPECT_FALSE(moho::ParseEd25519PrivateKeyPem("no key here").has_value());
  // A public key is no private key.
  EXPECT_FALSE(
    moho::ParseEd25519PrivateKeyPem(
      Read(std::filesystem::path(SCFA_SOURCE_DIR) / "tools" / "release" / "release-signing.pub.pem")
    )
      .has_value()
  );
}

/**
 * The form other tools write, version 1 with the public key after the seed, reads as the same seed; a broken one
 * doesn't.
 */
TEST(
  UpdateReleaseKey,
  ReadsVersion1PrivateKeyPem
)
{
  const std::string der = PrivateKeyV1Der(TestSeed());
  const auto seed = moho::ParseEd25519PrivateKeyPem(PemOf(der));
  ASSERT_TRUE(seed.has_value()) << seed.error();
  EXPECT_EQ(*seed, TestSeed());

  std::string version2 = der;
  version2[4] = '\x02';
  EXPECT_FALSE(moho::ParseEd25519PrivateKeyPem(PemOf(version2)).has_value()) << "version 2 read";
  std::string version0 = der;
  version0[4] = '\x00';
  EXPECT_FALSE(moho::ParseEd25519PrivateKeyPem(PemOf(version0)).has_value()) << "version 0 with a public key read";
  EXPECT_FALSE(moho::ParseEd25519PrivateKeyPem(PemOf(der.substr(0, der.size() - 1))).has_value()) << "a short key read";
  std::string curve = der;
  curve[11] = '\x71'; // id-Ed448
  EXPECT_FALSE(moho::ParseEd25519PrivateKeyPem(PemOf(curve)).has_value()) << "another curve read";
}

TEST(
  UpdateReleaseKey,
  ReleaseManifestChecks
)
{
  const moho::Ed25519Key seed = TestSeed();
  const moho::Ed25519Key key = moho::Ed25519PublicKey(seed);
  const std::string sha(64, 'A');
  const std::string good = R"({"schema": 1, "tag": "2026.12.001", "files": {"a.zip": {"sha256": ")" + sha + R"("}}})";
  const auto manifest = moho::CheckReleaseManifest(good, moho::SignEd25519(seed, good), key);
  ASSERT_TRUE(manifest.has_value()) << manifest.error();
  EXPECT_EQ(moho::ReleaseManifestSha256(*manifest, "a.zip"), std::string(64, 'a'));
  EXPECT_FALSE(moho::ReleaseManifestSha256(*manifest, "b.zip").has_value());
  EXPECT_FALSE(moho::CheckReleaseManifest(good, moho::SignEd25519(seed, good)).has_value()) << "not the release key";
  const std::string schema2 = R"({"schema": 2, "tag": "x"})";
  EXPECT_FALSE(moho::CheckReleaseManifest(schema2, moho::SignEd25519(seed, schema2), key).has_value());
  const std::string notJson = "not json";
  EXPECT_FALSE(moho::CheckReleaseManifest(notJson, moho::SignEd25519(seed, notJson), key).has_value());
}

/**
 * The launcher's replay folders: FAF's own install and vault lines, the mod and version after them.
 */
TEST(
  UpdateFaPath,
  KeepsFafsLinesAndSetsTheVersion
)
{
  scfa::update::FaPathLines lines;
  lines.mod = "fafbeta";
  lines.version = 3843;
  lines.clientVersion = "2026.12.001";
  const auto text = scfa::update::FaPathText(
    "fa_path = \"C:/FA\"\ncustom_vault_path = \"D:/vault\"\nGameType = \"faf\"\nGameVersion = \"3842\"\n", lines
  );
  ASSERT_TRUE(text.has_value()) << text.error();
  EXPECT_EQ(
    *text,
    "fa_path = \"C:/FA\"\ncustom_vault_path = \"D:/vault\"\nGameType = \"fafbeta\"\nGameVersion = \"3843\"\n"
    "ClientVersion = \"2026.12.001\"\n"
  );
  EXPECT_FALSE(scfa::update::FaPathText("custom_vault_path = \"D:/vault\"\n", lines).has_value())
    << "no Forged Alliance folder";
  lines.faPath = "E:/Games/FA";
  lines.defaultVault = "F:/vault";
  const auto replaced = scfa::update::FaPathText("fa_path = \"C:/FA\"\n", lines);
  ASSERT_TRUE(replaced.has_value());
  EXPECT_TRUE(replaced->starts_with("fa_path = \"E:/Games/FA\"\ncustom_vault_path = \"F:/vault\"\n")) << *replaced;
}

TEST(
  UpdateFaPath,
  ReadLuaString
)
{
  const std::string text = "-- comment\nfa_path = \"C:\\\\Games\\\\Forged \\\"FA\\\"\"\ncustom_vault_path = "
                           "'D:/vault'\nGameVersion = \"3840\"\n";
  EXPECT_EQ(scfa::update::ReadLuaString(text, "fa_path"), R"(C:\Games\Forged "FA")");
  EXPECT_EQ(scfa::update::ReadLuaString(text, "custom_vault_path"), "D:/vault");
  EXPECT_EQ(scfa::update::ReadLuaString(text, "GameVersion"), "3840");
  EXPECT_FALSE(scfa::update::ReadLuaString(text, "missing").has_value());
}

TEST(
  UpdateModFiles,
  ListRules
)
{
  using scfa::update::ModFile;
  std::vector<ModFile> files = {
    {"bin", "init_faf.lua", "a", "u", "", "", 3842},
    {"gamedata", "lua.nx2", "b", "u", "", "", 3842},
    {"BIN", "Init_Faf.lua", "c", "u", "", "", 3843},
  };
  EXPECT_EQ(scfa::update::ModFilesVersion(files), 3843);
  scfa::update::KeepLastOfEach(files);
  ASSERT_EQ(files.size(), 2u);
  EXPECT_EQ(files[0].md5, "b");
  EXPECT_EQ(files[1].md5, "c") << "the featured mod's own file, listed after faf's, wins";
  EXPECT_TRUE(scfa::update::IsEngineFile("ForgedAlliance.EXE"));
  EXPECT_TRUE(scfa::update::IsEngineFile("GDFBinary.dll"));
  EXPECT_FALSE(scfa::update::IsEngineFile("init_faf.lua"));
  EXPECT_EQ(scfa::update::ModFileHeaders({"bin", "x", "", "", "verify", "tok1", 0}), "verify: tok1\r\n");
  EXPECT_EQ(scfa::update::ModFileHeaders({"bin", "x", "", "", "", "", 0}), "");
}

/**
 * A small request (a list, SHA256SUMS, release.json) reads its answer whole, and refuses one that won't end: more than
 * 16 MB, or an error status.
 */
TEST(
  UpdateSmallRequest,
  ReadsTheAnswerAndRefusesOneTooBig
)
{
  const std::string big((16u << 20) + 1, 'x');
  TestServer server([&](const Request& r) {
    Response answer;
    if (r.path == "/list") {
      answer.body = R"({"data":[]})";
    } else if (r.path == "/big") {
      answer.body = big;
    } else {
      answer.status = 404;
    }
    return answer;
  });
  const auto list = scfa::update::GetSmall(server.Url() + "/list");
  ASSERT_TRUE(list.has_value()) << list.error();
  EXPECT_EQ(*list, R"({"data":[]})");
  const auto tooBig = scfa::update::GetSmall(server.Url() + "/big");
  ASSERT_FALSE(tooBig.has_value()) << "an answer over 16 MB was read";
  EXPECT_NE(tooBig.error().find("16 MB"), std::string::npos) << tooBig.error();
  const auto missing = scfa::update::GetSmall(server.Url() + "/none");
  ASSERT_FALSE(missing.has_value());
  EXPECT_NE(missing.error().find("404"), std::string::npos) << missing.error();
}
