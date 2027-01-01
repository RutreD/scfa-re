// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// src/steampipe (issue #1355), which downloads Forged Alliance's files from Steam with the player's own account: what
// Steam's servers speak, their file lists and parts, the sign-in, the connection and the download. Against stand-ins on
// 127.0.0.1 (SteamTestSupport.h). Everything Steam sends is untrusted, so much here is damaged on purpose.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <future>
#include <limits>
#include <set>
#include <string>
#include <vector>

#include "../FailedWrite.h"
#include "SteamTestSupport.h"
#include "platform/PlatformDefines.h"
#include "steampipe/Content.h"
#include "steampipe/Game.h"
#include "steampipe/Session.h"
#include "steampipe/SignIn.h"
#include "steampipe/Wire.h"

namespace
{
  using namespace scfa::steam;
  using namespace scfa::steam::test;
  using namespace std::string_literals;
  using scfa::setup::test::Exists;
  using scfa::setup::test::Read;
  using scfa::setup::test::ReadAll;
  using scfa::setup::test::TempDir;
  using scfa::setup::test::Write;

  /**
   * The kinds of packets the connection uses.
   */
  enum Kind : std::uint32_t
  {
    kMulti = 1,
    kServiceAnswer = 147,
    kServiceCall = 151,
    kLogOff = 706,
    kLogOnAnswer = 751,
    kLoggedOff = 757,
    kDepotKey = 5438,
    kDepotKeyAnswer = 5439,
    kLogOn = 5514,
    kAppInfo = 8903,
    kAppInfoAnswer = 8904,
    kHello = 9805,
  };

  // --- Wire ---------------------------------------------------------------------------------------------------------

  /**
   * The only field of `message`; nothing when it is broken, or there is none or more than one.
   */
  std::optional<ProtoField> OnlyField(
    const std::string_view message
  )
  {
    ProtoReader reader(message);
    ProtoField field;
    if (!reader.Next(field)) {
      return std::nullopt;
    }
    ProtoField second;
    return !reader.Next(second) && !reader.Broken() ? std::optional(field) : std::nullopt;
  }

  /**
   * Whether the first field can't be read, and the reader says so and goes no further.
   */
  bool IsBroken(
    const std::string_view message
  )
  {
    ProtoReader reader(message);
    ProtoField field;
    return !reader.Next(field) && reader.Broken() && !reader.Next(field);
  }

  std::string PacketText(
    const std::uint32_t kind,
    const std::string& body,
    const std::uint64_t answers = 0
  )
  {
    Packet packet;
    packet.kind = kind;
    packet.answers = answers;
    packet.body = body;
    return EncodePacket(packet);
  }

  /**
   * Several messages in one, as Steam bundles them.
   */
  std::string Bundle(
    const std::vector<std::string>& messages,
    const bool gzip
  )
  {
    std::string all;
    for (const std::string& message : messages) {
      all += U32(static_cast<std::uint32_t>(message.size())) + message;
    }
    ProtoWriter body;
    if (gzip) {
      body.Number(1, all.size()).Bytes(2, Gzip(all));
    } else {
      body.Bytes(2, all);
    }
    return PacketText(kMulti, body.Text());
  }

  /**
   * The bodies of the packets in `message`; nothing when it is damaged.
   */
  std::optional<std::vector<std::string>> Bodies(
    const std::string& message
  )
  {
    std::vector<Packet> packets;
    if (!DecodePackets(message, packets)) {
      return std::nullopt;
    }
    std::vector<std::string> bodies;
    for (const Packet& packet : packets) {
      bodies.push_back(packet.body);
    }
    return bodies;
  }

  std::string Nested(
    const int depth
  )
  {
    std::string text;
    for (int i = 0; i < depth; ++i) {
      text += "\"a\"{";
    }
    return text + std::string(static_cast<std::size_t>(depth), '}');
  }
} // namespace

TEST(
  SteamPipeWire,
  NumbersOfEverySizeComeBack
)
{
  std::vector<std::uint64_t> values{0, 1, 127, 128, 300, 0xFFFFFFFFULL, 1ULL << 63, ~0ULL};
  for (int bit = 0; bit < 64; bit += 7) {
    values.push_back(1ULL << bit);
    values.push_back((1ULL << bit) - 1);
  }
  for (const std::uint64_t value : values) {
    const std::string text = ProtoWriter().Number(9, value).Text();
    const auto field = OnlyField(text);
    ASSERT_TRUE(field) << value;
    EXPECT_EQ(field->field, 9U);
    EXPECT_EQ(field->number, value);
    for (std::size_t size = 1; size < text.size(); ++size) {
      EXPECT_TRUE(IsBroken(std::string_view(text).substr(0, size))) << value << " cut to " << size;
    }
  }
  EXPECT_EQ(ProtoWriter().Number(1, ~0ULL).Text().size(), 11U); // the field's number and ten bytes
  EXPECT_EQ(OnlyField(ProtoWriter().Number(102, 1).Text())->field, 102U);
}

TEST(
  SteamPipeWire,
  ANumberOfMoreThanTenBytesIsRefused
)
{
  EXPECT_EQ(OnlyField("\x08\x80\x80\x00"s)->number, 0U); // longer than it needs to be, but a number
  EXPECT_TRUE(IsBroken("\x08"s + std::string(10, '\x80') + "\x01"));
  EXPECT_TRUE(IsBroken(std::string(11, '\xFF')));
  EXPECT_TRUE(IsBroken("\x0A"s + std::string(10, '\xFF') + "\x01")); // a length
}

TEST(
  SteamPipeWire,
  EveryKindOfFieldComesBackInOrder
)
{
  const std::string text =
    ProtoWriter().Fixed32(1, 0x81020304U).Bytes(2, "").Fixed64(3, 0x8102030405060708ULL).Bytes(4, "a\0b"s).Text();
  ProtoReader reader(text);
  ProtoField field;
  ASSERT_TRUE(reader.Next(field));
  EXPECT_EQ(field.number, 0x81020304U);
  ASSERT_TRUE(reader.Next(field));
  EXPECT_EQ(field.field, 2U);
  EXPECT_EQ(field.number, 0U); // nothing of the field before is left
  EXPECT_TRUE(field.bytes.empty());
  ASSERT_TRUE(reader.Next(field));
  EXPECT_EQ(field.number, 0x8102030405060708ULL);
  ASSERT_TRUE(reader.Next(field));
  EXPECT_EQ(field.bytes, "a\0b"s);
  EXPECT_FALSE(reader.Next(field));
  EXPECT_FALSE(reader.Broken());
  // An empty message is a whole one.
  EXPECT_FALSE(ProtoReader("").Broken());
}

TEST(
  SteamPipeWire,
  AFieldThatPassesTheEndIsRefused
)
{
  EXPECT_TRUE(IsBroken(
    "\x09"
    "1234567"
  )); // seven of eight bytes
  EXPECT_TRUE(IsBroken(
    "\x0D"
    "123"
  ));
  EXPECT_TRUE(IsBroken(
    "\x0A\x04"
    "abc"
  ));
  EXPECT_TRUE(IsBroken("\x0A"s + std::string(9, '\xFF') + "\x01")); // a length of 2^64 - 1
  EXPECT_TRUE(IsBroken("\x0A\x80\x80\x80\x80\x10"s));               // one of 4 GB, 0 in 32 bits
}

TEST(
  SteamPipeWire,
  AnUnknownWireTypeIsRefused
)
{
  for (const int type : {3, 4, 6, 7}) {
    EXPECT_TRUE(IsBroken(std::string(1, static_cast<char>(1 << 3 | type)) + std::string(20, '\x01'))) << type;
  }
  // What came before it was read.
  const std::string text = "\x08\x05\x0B"s;
  ProtoReader reader(text);
  ProtoField field;
  ASSERT_TRUE(reader.Next(field));
  EXPECT_EQ(field.number, 5U);
  EXPECT_FALSE(reader.Next(field));
  EXPECT_TRUE(reader.Broken());
}

TEST(
  SteamPipeWire,
  APacketComesBackWhole
)
{
  Packet packet;
  packet.kind = 5438;
  packet.steamId = 0x0110000100000001ULL;
  packet.session = -7;
  packet.job = 12;
  packet.answers = 0x1122334455667788ULL;
  packet.result = 15;
  packet.method = "Some.Method#1";
  packet.body = "body\0with a zero"s;
  const std::string text = EncodePacket(packet);
  std::vector<Packet> out;
  ASSERT_TRUE(DecodePackets(text, out));
  ASSERT_EQ(out.size(), 1U);
  EXPECT_EQ(out[0].kind, packet.kind);
  EXPECT_EQ(out[0].steamId, packet.steamId);
  EXPECT_EQ(out[0].session, packet.session);
  EXPECT_EQ(out[0].job, packet.job);
  EXPECT_EQ(out[0].answers, packet.answers);
  EXPECT_EQ(out[0].result, packet.result);
  EXPECT_EQ(out[0].method, packet.method);
  EXPECT_EQ(out[0].body, packet.body);

  // Cut inside the header it is damaged; behind that only the body is shorter.
  const std::size_t head = text.size() - packet.body.size();
  for (std::size_t size = 0; size < text.size(); ++size) {
    EXPECT_EQ(Bodies(text.substr(0, size)).has_value(), size >= head) << size;
  }
}

TEST(
  SteamPipeWire,
  AHeadersNoJobIsNone
)
{
  const std::string header = ProtoWriter().Fixed64(10, ~0ULL).Fixed64(11, ~0ULL).Text();
  std::vector<Packet> out;
  ASSERT_TRUE(DecodePackets(U32(0x80000000U | 9U) + U32(static_cast<std::uint32_t>(header.size())) + header, out));
  ASSERT_EQ(out.size(), 1U);
  EXPECT_EQ(out[0].job, 0U);
  EXPECT_EQ(out[0].answers, 0U);
  EXPECT_EQ(out[0].result, 1);
}

TEST(
  SteamPipeWire,
  AHeaderLongerThanThePacketIsRefused
)
{
  EXPECT_FALSE(Bodies(U32(0x80000005U) + U32(5) + "1234"));
  EXPECT_FALSE(Bodies(U32(0x80000005U) + U32(0xFFFFFFFFU) + "1234"));
  EXPECT_FALSE(Bodies(U32(0x80000005U) + U32(1) + "\x0B")); // a header that is no message
}

TEST(
  SteamPipeWire,
  AMessageWithoutAProtocolBufferIsLeftOut
)
{
  EXPECT_EQ(Bodies(U32(5) + std::string(40, 'x')), std::vector<std::string>());
  EXPECT_FALSE(Bodies(U32(5)));
  EXPECT_EQ(
    Bodies(Bundle({PacketText(7, "one"), U32(5) + std::string(40, 'x'), PacketText(7, "two")}, false)),
    (std::vector<std::string>{"one", "two"})
  );
}

TEST(
  SteamPipeWire,
  BundledPacketsComeOneByOne
)
{
  const std::vector<std::string> messages{
    PacketText(7, "one"), PacketText(8, ""), PacketText(9, std::string(70000, 'z'))
  };
  const std::vector<std::string> bodies{"one", "", std::string(70000, 'z')};
  EXPECT_EQ(Bodies(Bundle(messages, false)), bodies);
  EXPECT_EQ(Bodies(Bundle(messages, true)), bodies);
  EXPECT_EQ(Bodies(PacketText(kMulti, "")), std::vector<std::string>());
}

TEST(
  SteamPipeWire,
  ADamagedBundleIsRefused
)
{
  const std::string one = PacketText(7, "one");
  const std::string piece = U32(static_cast<std::uint32_t>(one.size())) + one;
  const auto bundle = [](const std::string& all) {
    return PacketText(kMulti, ProtoWriter().Bytes(2, all).Text());
  };
  ASSERT_TRUE(Bodies(bundle(piece)));
  for (std::size_t size = 1; size < piece.size(); ++size) {
    // The packet inside has 3 bytes of body, but its length says so too.
    EXPECT_FALSE(Bodies(bundle(piece.substr(0, size)))) << size;
  }
  EXPECT_FALSE(Bodies(bundle(piece + "abc")));
  EXPECT_FALSE(Bodies(bundle(U32(0xFFFFFFFFU) + one)));

  const std::string zipped = Gzip(piece);
  const auto gzipped = [&](const std::string& bytes) {
    return PacketText(kMulti, ProtoWriter().Number(1, piece.size()).Bytes(2, bytes).Text());
  };
  ASSERT_TRUE(Bodies(gzipped(zipped)));
  for (std::size_t size = 0; size < zipped.size(); ++size) {
    EXPECT_FALSE(Bodies(gzipped(zipped.substr(0, size)))) << size;
  }
  std::string wrong = zipped;
  wrong[wrong.size() - 6] ^= 1; // its checksum
  EXPECT_FALSE(Bodies(gzipped(wrong)));
}

TEST(
  SteamPipeWire,
  ABundleWhoseOwnMessageBreaksOffIsRefused
)
{
  // The length of the packets inside passes the end, so none of them can be read: that is damage, not an empty bundle.
  EXPECT_FALSE(Bodies(PacketText(
    kMulti,
    "\x12\x7F"
    "abc"
  )));
}

TEST(
  SteamPipeWire,
  ABundleInABundleIsRefused
)
{
  const std::string inner = Bundle({PacketText(7, "one")}, false);
  EXPECT_FALSE(Bodies(Bundle({inner}, false)));
  EXPECT_FALSE(Bodies(Bundle({inner}, true)));
}

TEST(
  SteamPipeWire,
  AGzipBombIsRefused
)
{
  const std::string bomb = Gzip(std::string((64U << 20) + 1, '\0'));
  EXPECT_LT(bomb.size(), 1U << 20);
  EXPECT_FALSE(Bodies(PacketText(kMulti, ProtoWriter().Number(1, 100).Bytes(2, bomb).Text())));

  const std::string small = Gzip(std::string(200000, 'x'));
  EXPECT_EQ(Gunzip(small, 200000), std::string(200000, 'x'));
  EXPECT_FALSE(Gunzip(small, 199999));
  EXPECT_FALSE(Gunzip("", 100));
  EXPECT_FALSE(Gunzip("no gzip at all, but long enough", 100));
}

TEST(
  SteamPipeWire,
  KeyValuesHoldBlocksValuesAndEscapes
)
{
  const auto info = ParseKeyValues(
    "\"appinfo\"\n{\n\t\"appid\"\t\t\"9420\"\r\n\t\"common\" { \"name\" \"A \\\"B\\\" \\\\ C\\nD\\tE\" \"\" \"\" }\n"
    "\"appid\" \"second\"}\n\0"s
  );
  ASSERT_TRUE(info);
  ASSERT_EQ(info->blocks.size(), 1U);
  const KeyValues* const app = info->Find("appinfo");
  ASSERT_NE(app, nullptr);
  EXPECT_EQ(app->Value("appid"), "9420"); // the first of two
  ASSERT_NE(app->Find("common"), nullptr);
  EXPECT_EQ(app->Find("common")->Value("name"), "A \"B\" \\ C\nD\tE");
  EXPECT_EQ(app->Find("common")->blocks.size(), 2U);
  EXPECT_EQ(app->Find("AppInfo"), nullptr);
  EXPECT_EQ(app->Value("nothing"), "");
  EXPECT_TRUE(ParseKeyValues("")->blocks.empty());
  EXPECT_TRUE(ParseKeyValues("\0"s)->blocks.empty());
}

TEST(
  SteamPipeWire,
  KeyValuesThatBreakOffAreRefused
)
{
  for (const char* const text :
       {"\"a\"",
        "\"a",
        "\"a\\",
        "\"a\" \"b",
        "\"a\" \"b\\\"",
        "\"a\" {",
        "\"a\" { \"b\" \"c\"",
        "\"a\" { \"b\" }",
        "}",
        "\"a\" \"b\" }",
        "{ }",
        "a b",
        "\"a\" b",
        "\xEF\xBB\xBF\"a\" \"b\""}) {
    EXPECT_FALSE(ParseKeyValues(text)) << text;
  }
  const std::string whole = R"("a" { "b" "c" "d" { "e" "f\\" } })";
  ASSERT_TRUE(ParseKeyValues(whole));
  for (std::size_t size = 1; size < whole.size(); ++size) {
    EXPECT_FALSE(ParseKeyValues(whole.substr(0, size))) << size;
  }
}

TEST(
  SteamPipeWire,
  KeyValuesNestOnlySoDeep
)
{
  EXPECT_TRUE(ParseKeyValues(Nested(20)));
  EXPECT_FALSE(ParseKeyValues(Nested(100)));
  EXPECT_FALSE(ParseKeyValues(Nested(1000000))); // and doesn't use up the stack
}

// --- Content
// ----------------------------------------------------------------------------------------------------------

namespace
{
  const DepotKey kKey = KeyFrom(9);
  constexpr char kDamaged[] = "the manifest is damaged";

  /**
   * "Supreme Commander: Forged Alliance. " 40 times.
   */
  std::string LzmaText()
  {
    std::string text;
    for (int i = 0; i < 40; ++i) {
      text += "Supreme Commander: Forged Alliance. ";
    }
    return text;
  }

  /**
   * LzmaText packed by Python 3.10, from its 14th byte on (behind the properties and the size):
   * lzma.compress(b"Supreme Commander: Forged Alliance. " * 40, format=lzma.FORMAT_ALONE,
   *               filters=[{"id": lzma.FILTER_LZMA1, "dict_size": 1 << 20}])[13:]
   * The tree's own liblzma only unpacks.
   */
  const std::string kLzmaStream =
    "\x00\x29\x9D\x4A\x07\x4A\x09\xA3\x0A\x88\x71\x82\xC0\x03\xC4\xC6\x4A\x56\x53\x27\x93\x41\xDC\xB7"
    "\xD5\x2D\xD3\x6B\x60\x34\xCE\x66\x1A\x4A\x89\x69\x01\x8D\x9B\xB1\x9F\x28\x6C\x40\xDC\xBC\xD0\x70"
    "\x87\xC0\x05\xFF\xFF\xF6\x96\x70\x00"s;
  /**
   * The first five bytes: lc 3, lp 0, pb 2, and a window of 1 MB.
   */
  const std::string kLzmaProperties = "\x5D\x00\x00\x10\x00"s;

  /**
   * What a chunk of `plain`, sent as `packed`, opens to.
   */
  std::expected<std::string, std::string> OpenPacked(
    const std::string& packed,
    const std::string& plain
  )
  {
    return OpenChunk(Seal(packed, kKey), kKey, ChunkOf(plain));
  }

  std::string SealedName(
    const std::string& name
  )
  {
    return Base64(Seal(name + '\0', kKey));
  }

  /**
   * Three files, a folder and a link, some with their names encrypted.
   */
  std::string SomeManifest(
    const bool sealedNames
  )
  {
    const auto name = [&](const std::string& text) {
      return sealedNames ? SealedName(text) : text;
    };
    // The parts of a file need not be listed in their order.
    const Listed two{name("gamedata\\units.scd"), 1500, {ChunkOf(Noise(2, 500), 1000), ChunkOf(Noise(1, 1000), 0)}};
    return ManifestOf(
      {ListedMessage(two),
       ListedMessage({name("gamedata"), 0, {}, 0x40}),
       ListedMessage({name("maps/SCMP_001/empty.txt"), 0, {}}),
       ListedMessage({name("bin/link"), 77, {}, 0x200}),
       ListedMessage({name("bin/SupremeCommander.exe"), 10, {ChunkOf(Noise(3, 10))}, 0x20})},
      sealedNames
    );
  }

  /**
   * The error of a manifest with the one file `file`; empty when it is taken.
   */
  std::string ErrorOf(
    const Listed& file
  )
  {
    const auto manifest = ReadManifest(ManifestOf({ListedMessage(file)}), kKey);
    return manifest ? std::string() : manifest.error();
  }
} // namespace

TEST(
  SteamPipeContent,
  SafePathsStayInTheFolder
)
{
  for (const std::string& path :
       {"a"s,
        "bin/SupremeCommander.exe"s,
        "maps/SCMP_001/SCMP_001.v0001/x y.lua"s,
        ".hidden/..name"s,
        "a.b.c"s,
        "sounds/\xC3\xA9t\xC3\xA9.xwb"s,
        std::string(1024, 'a')}) {
    EXPECT_TRUE(IsSafePath(path)) << path;
  }
  for (const std::string& path :
       {""s,
        "/"s,
        "/etc/passwd"s,
        "a/"s,
        "a//b"s,
        "."s,
        ".."s,
        "../a"s,
        "a/.."s,
        "a/../b"s,
        "a/./b"s,
        "a/.. /b"s,
        "a/..."s,
        "a/ "s,
        "a /b"s,
        "name."s,
        "a\\b"s,
        "..\\a"s,
        "\\\\host\\s"s,
        "C:"s,
        "C:/a"s,
        "a/file:stream"s,
        "a/b*"s,
        "a?"s,
        "\"a\""s,
        "<a"s,
        "a>"s,
        "a|b"s,
        "a\0b"s,
        "a\0"s,
        "a\nb"s,
        "\x1F"s,
        std::string(1025, 'a')}) {
    EXPECT_FALSE(IsSafePath(path)) << path;
  }
}

TEST(
  SteamPipeContent,
  WindowsDevicesAreNoFiles
)
{
  // In any folder, in any case and with any ending, these names open a device on Windows and not a file.
  for (const char* const path : {"NUL", "gamedata/nul", "CON", "aux.lua", "maps/COM1", "LPT9.txt", "prn"}) {
    EXPECT_FALSE(IsSafePath(path)) << path;
  }
  for (const char* const path : {"console.lua", "nulls", "COM10", "auxiliary/a", "LPT"}) {
    EXPECT_TRUE(IsSafePath(path)) << path;
  }
}

TEST(
  SteamPipeContent,
  DecryptOpensWhatWasSealed
)
{
  for (std::size_t size = 0; size <= 33; ++size) {
    const std::string plain = Noise(5, size);
    EXPECT_EQ(Decrypt(Seal(plain, kKey), kKey), plain) << size;
  }
}

TEST(
  SteamPipeContent,
  DecryptRefusesBadLengthsAndPadding
)
{
  const std::string sealed = Seal(Noise(5, 40), kKey);
  for (std::size_t size = 0; size < sealed.size(); ++size) {
    if (size % 16 != 0 || size < 32) {
      EXPECT_FALSE(Decrypt(std::string_view(sealed).substr(0, size), kKey)) << size;
    }
  }
  for (const char last : {'\x00', '\x11', '\x7F', '\xFF'}) {
    EXPECT_FALSE(Decrypt(SealBlocks(std::string(31, 'a') + last, kKey), kKey)) << static_cast<int>(last);
  }
  EXPECT_EQ(Decrypt(SealBlocks(std::string(16, '\x10'), kKey), kKey), "");
}

TEST(
  SteamPipeContent,
  AManifestComesBackPlainOrZippedWithOpenOrEncryptedNames
)
{
  for (const bool sealedNames : {false, true}) {
    for (const bool zipped : {false, true}) {
      const std::string bytes = SomeManifest(sealedNames);
      const auto manifest = ReadManifest(zipped ? AsZip(bytes) : bytes, kKey);
      ASSERT_TRUE(manifest) << manifest.error();
      EXPECT_EQ(manifest->depot, 9421U);
      EXPECT_EQ(manifest->id, 7654321987654321ULL);
      ASSERT_EQ(manifest->files.size(), 5U);
      const ManifestFile& two = manifest->files[0];
      EXPECT_EQ(two.path, "gamedata/units.scd");
      EXPECT_EQ(two.size, 1500U);
      EXPECT_TRUE(two.plain);
      ASSERT_EQ(two.chunks.size(), 2U);
      EXPECT_EQ(two.chunks[0].offset, 0U); // in the order of the file
      EXPECT_EQ(two.chunks[0].size, 1000U);
      EXPECT_EQ(two.chunks[0].sha, Sha1Of(Noise(1, 1000)));
      EXPECT_EQ(two.chunks[1].offset, 1000U);
      EXPECT_FALSE(manifest->files[1].plain);
      EXPECT_EQ(manifest->files[2].path, "maps/SCMP_001/empty.txt");
      EXPECT_TRUE(manifest->files[2].plain);
      EXPECT_FALSE(manifest->files[3].plain);
      EXPECT_TRUE(manifest->files[4].plain); // 0x20 only marks a program
    }
  }
}

TEST(
  SteamPipeContent,
  EncryptedNamesMayBeBrokenIntoLines
)
{
  const std::string path = "gamedata/" + std::string(100, 'n') + ".scd";
  std::string name = SealedName(path);
  for (std::size_t at = 64; at < name.size(); at += 66) {
    name.insert(at, "\r\n");
  }
  const auto manifest = ReadManifest(ManifestOf({ListedMessage({name + "\n\0"s, 0, {}})}, true), kKey);
  ASSERT_TRUE(manifest) << manifest.error();
  EXPECT_EQ(manifest->files[0].path, path);
}

TEST(
  SteamPipeContent,
  EncryptedNamesThatDontOpenAreAnError
)
{
  EXPECT_FALSE(ReadManifest(SomeManifest(true), KeyFrom(10)));
  for (const std::string& name :
       {""s, "=="s, "not base64!"s, "QUJD"s, Base64(Noise(4, 32)), SealedName(""), SealedName("../a")}) {
    EXPECT_FALSE(ReadManifest(ManifestOf({ListedMessage({name, 0, {}})}, true), kKey)) << name;
  }
}

TEST(
  SteamPipeContent,
  AManifestNamesNothingOutsideTheFolder
)
{
  EXPECT_EQ(ErrorOf({"maps/a.lua", 0, {}}), "");
  for (const std::string& name : {""s, "../a"s, "a\\..\\..\\b"s, "C:\\a"s, "/a"s, "\\a"s, "a\0"s}) {
    EXPECT_NE(ErrorOf({name, 0, {}}), "") << name;
    EXPECT_NE(ErrorOf({name, 0, {}, 0x40}), "") << name; // a folder
  }
}

TEST(
  SteamPipeContent,
  APartMustNotLeaveAGapOverlapOrPassTheEnd
)
{
  const ManifestChunk first = ChunkOf(Noise(1, 100), 0);
  const auto second = [](const std::uint64_t offset, const std::size_t size = 100) {
    return ChunkOf(Noise(2, size), offset);
  };
  EXPECT_EQ(ErrorOf({"a", 200, {first, second(100)}}), "");
  EXPECT_NE(ErrorOf({"a", 201, {first, second(101)}}), "");     // a gap
  EXPECT_NE(ErrorOf({"a", 200, {first, second(99, 101)}}), ""); // an overlap
  EXPECT_NE(ErrorOf({"a", 200, {first, second(0)}}), "");       // the same place twice
  EXPECT_NE(ErrorOf({"a", 199, {first, second(100)}}), "");     // past the end
  EXPECT_NE(ErrorOf({"a", 201, {first, second(100)}}), "");     // the end is missing
  EXPECT_NE(ErrorOf({"a", 200, {second(100)}}), "");            // the start is missing
  EXPECT_NE(ErrorOf({"a", 200, {}}), "");
  EXPECT_NE(ErrorOf({"a", 0, {first}}), "");
  EXPECT_NE(ErrorOf({"a", 100, {second(~0ULL - 49)}}), ""); // wraps round to 50
  EXPECT_NE(ErrorOf({"a", ~0ULL, {first, second(100)}}), "");
}

TEST(
  SteamPipeContent,
  APartNeedsANameAndASizeThatCanBe
)
{
  ManifestChunk chunk = ChunkOf(Noise(1, 100));
  const auto error = [&](const std::string& message, const std::uint64_t size) {
    const auto manifest =
      ReadManifest(ManifestOf({ProtoWriter().Bytes(1, "a").Number(2, size).Bytes(6, message).Text()}), kKey);
    return manifest ? std::string() : manifest.error();
  };
  EXPECT_EQ(error(ChunkMessage(chunk), 100), "");
  EXPECT_EQ(error(ProtoWriter().Number(4, 100).Text(), 100), kDamaged);                                // no name
  EXPECT_EQ(error(ProtoWriter().Bytes(1, std::string(19, 'a')).Number(4, 100).Text(), 100), kDamaged); // a short one
  EXPECT_EQ(error(ChunkMessage(chunk) + "\x0B", 100), kDamaged);
  EXPECT_EQ(error(ChunkMessage(chunk) + ProtoWriter().Number(4, (1ULL << 32) + 100).Text(), 100), kDamaged);
  EXPECT_EQ(error(ChunkMessage(chunk) + ProtoWriter().Number(5, kMostChunk + 1ULL).Text(), 100), kDamaged);
  chunk.size = 0;
  EXPECT_EQ(error(ChunkMessage(chunk), 0), kDamaged);
  chunk.size = kMostChunk + 1;
  EXPECT_EQ(error(ChunkMessage(chunk), chunk.size), kDamaged);
}

TEST(
  SteamPipeContent,
  AManifestCutAnywhereIsAnError
)
{
  for (const bool sealedNames : {false, true}) {
    const std::string plain = SomeManifest(sealedNames);
    for (const std::string& whole : {plain, AsZip(plain)}) {
      ASSERT_TRUE(ReadManifest(whole, kKey));
      for (std::size_t size = 0; size < whole.size(); ++size) {
        EXPECT_FALSE(ReadManifest(whole.substr(0, size), kKey)) << size << " of " << whole.size();
      }
    }
  }
}

TEST(
  SteamPipeContent,
  AManifestWithAnyByteChangedIsReadSafelyOrRefused
)
{
  for (const bool zipped : {false, true}) {
    const std::string whole = zipped ? AsZip(SomeManifest(false)) : SomeManifest(false);
    int taken = 0;
    for (std::size_t at = 0; at < whole.size(); ++at) {
      for (const int change : {0x01, 0x80, 0xFF}) {
        std::string bytes = whole;
        bytes[at] = static_cast<char>(bytes[at] ^ change);
        const auto manifest = ReadManifest(bytes, kKey);
        if (!manifest) {
          continue;
        }
        ++taken;
        for (const ManifestFile& file : manifest->files) {
          EXPECT_TRUE(IsSafePath(file.path)) << at;
          std::uint64_t end = 0;
          for (const ManifestChunk& chunk : file.chunks) {
            EXPECT_TRUE(!file.plain || chunk.offset == end) << at;
            end += chunk.size;
          }
          EXPECT_TRUE(!file.plain || end == file.size) << at;
        }
      }
    }
    EXPECT_GT(taken, 0); // a letter of a name, say: so the loop above looked at some
  }
}

TEST(
  SteamPipeContent,
  AManifestNeedsItsPartsAndOneFileInTheZip
)
{
  const std::string files = ManifestPart(0x71F617D0U, ProtoWriter().Bytes(1, ListedMessage({"a", 0, {}})).Text());
  const std::string about = ManifestPart(0x1F4812BEU, ProtoWriter().Number(1, 1).Text());
  const std::string end = U32(0x32C415ABU);
  EXPECT_TRUE(ReadManifest(files + about + end, kKey));
  EXPECT_TRUE(ReadManifest(about + files + end, kKey));
  EXPECT_FALSE(ReadManifest(files + end, kKey));
  EXPECT_FALSE(ReadManifest(about + end, kKey));
  EXPECT_FALSE(ReadManifest(end, kKey));
  EXPECT_FALSE(ReadManifest(files + about + U32(0x71F617D0U) + U32(0xFFFFFFFFU) + end, kKey));
  EXPECT_FALSE(ReadManifest(ManifestPart(0x71F617D0U, "\x0A\x7F") + about + end, kKey));
  EXPECT_FALSE(ReadManifest(files + ManifestPart(0x1F4812BEU, "\x08") + end, kKey));

  const std::string whole = files + about + end;
  EXPECT_FALSE(ReadManifest(*scfa::online::WriteZip({{"a", whole}, {"b", whole}}), kKey));
  EXPECT_FALSE(ReadManifest(*scfa::online::WriteZip({}), kKey));
}

TEST(
  SteamPipeContent,
  AChunkOpensFromEveryPacking
)
{
  for (const std::string& plain : {Noise(1, 5000), std::string(5000, 'x'), "x"s}) {
    EXPECT_EQ(OpenPacked(plain, plain), plain);
    EXPECT_EQ(OpenPacked(AsZip(plain), plain), plain);
    EXPECT_EQ(OpenPacked(AsVzstd(plain), plain), plain);
  }
  EXPECT_EQ(OpenPacked(AsVzip(kLzmaProperties, kLzmaStream, 1440), LzmaText()), LzmaText());
}

TEST(
  SteamPipeContent,
  AnLzmaChunkNeedsNoEndMarkAndNoHugeWindow
)
{
  // Steam's streams just stop at the size; the last five bytes here are the end mark's.
  const std::string open = kLzmaStream.substr(0, kLzmaStream.size() - 5);
  EXPECT_EQ(OpenPacked(AsVzip(kLzmaProperties, open, 1440), LzmaText()), LzmaText());
  // A header that asks for 4 GB, and one that asks for nothing.
  EXPECT_EQ(OpenPacked(AsVzip("\x5D\xFF\xFF\xFF\xFF", kLzmaStream, 1440), LzmaText()), LzmaText());
  EXPECT_EQ(OpenPacked(AsVzip("\x5D\0\0\0\0"s, kLzmaStream, 1440), LzmaText()), LzmaText());
}

TEST(
  SteamPipeContent,
  ADamagedLzmaChunkIsAnError
)
{
  const std::string text = LzmaText();
  EXPECT_FALSE(OpenPacked(AsVzip("\xFF\x00\x00\x10\x00"s, kLzmaStream, 1440), text)); // no such properties
  EXPECT_FALSE(OpenPacked(AsVzip(kLzmaProperties, kLzmaStream, 1441), text));         // another size
  EXPECT_FALSE(OpenPacked(AsVzip(kLzmaProperties, "", 1440), text));
  EXPECT_FALSE(OpenPacked("VZa", text));
  EXPECT_FALSE(OpenPacked("VZa" + std::string(19, 'v'), text));
  const std::string packed = AsVzip(kLzmaProperties, kLzmaStream, 1440);
  EXPECT_FALSE(OpenPacked(packed.substr(0, packed.size() - 1), text));
  EXPECT_FALSE(OpenPacked(AsVzip(kLzmaProperties, kLzmaStream.substr(0, 40), 1440), text));

  // One byte more than the stream holds.
  EXPECT_FALSE(OpenPacked(AsVzip(kLzmaProperties, kLzmaStream, 1441), text + "x"));
  // One less: the size is what the list says, and so is the SHA-1.
  const std::string shorter = text.substr(0, 1439);
  EXPECT_EQ(OpenPacked(AsVzip(kLzmaProperties, kLzmaStream, 1439), shorter), shorter);
}

TEST(
  SteamPipeContent,
  AChunkOfAnotherSizeKeyOrSha1IsAnError
)
{
  const std::string plain = Noise(6, 3000);
  const std::string longer = plain + "x";
  const std::string shorter = plain.substr(1);
  for (const auto& pack :
       {std::function<std::string(const std::string&)>([](const std::string& bytes) {
    return bytes;
  }),
        std::function<std::string(const std::string&)>(AsZip),
        std::function<std::string(const std::string&)>(AsVzstd)}) {
    ASSERT_TRUE(OpenPacked(pack(plain), plain));
    EXPECT_FALSE(OpenPacked(pack(longer), plain));
    EXPECT_FALSE(OpenPacked(pack(shorter), plain));
    std::string other = plain;
    other[1500] ^= 1;
    EXPECT_FALSE(OpenPacked(pack(other), plain));
    EXPECT_FALSE(OpenChunk(Seal(pack(plain), kKey), KeyFrom(10), ChunkOf(plain)));
    ManifestChunk wrongSize = ChunkOf(plain);
    ++wrongSize.size;
    EXPECT_FALSE(OpenChunk(Seal(pack(plain), kKey), kKey, wrongSize));
  }
}

TEST(
  SteamPipeContent,
  AChunkCutAnywhereIsAnError
)
{
  const std::string plain = std::string(300, 'y') + Noise(7, 100);
  for (const std::string& packed : {plain, AsZip(plain), AsVzstd(plain), AsVzip(kLzmaProperties, kLzmaStream, 1440)}) {
    const bool lzma = packed.starts_with("VZa");
    const ManifestChunk chunk = ChunkOf(lzma ? LzmaText() : plain);
    const std::string sent = Seal(packed, kKey);
    ASSERT_TRUE(OpenChunk(sent, kKey, chunk));
    for (std::size_t size = 0; size < sent.size(); ++size) {
      EXPECT_FALSE(OpenChunk(std::string_view(sent).substr(0, size), kKey, chunk)) << size;
    }
    // The same inside the encryption, where every length gets to the unpacking.
    for (std::size_t size = 0; size < packed.size(); ++size) {
      EXPECT_FALSE(OpenChunk(Seal(packed.substr(0, size), kKey), kKey, chunk)) << size;
    }
  }
}

TEST(
  SteamPipeContent,
  AChunkThatUnpacksToFarMoreIsRefused
)
{
  const std::string bomb(8U << 20, '\0');
  EXPECT_FALSE(OpenPacked(AsZip(bomb), std::string(100, '\0')));
  EXPECT_FALSE(OpenPacked(AsVzstd(bomb), std::string(100, '\0')));
  EXPECT_FALSE(OpenPacked(*scfa::online::WriteZip({{"a", "abc"}, {"b", "abc"}}), "abc"));
}

TEST(
  SteamPipeContent,
  AStoredChunkMayStartLikeAPackedOne
)
{
  // The game's .scd files are zips, so the first part of each starts with a zip's mark; its other parts can start with
  // anything at all.
  for (const std::string& start : {"PK\x03\x04"s, "VZa"s, "VSZa"s}) {
    const std::string plain = start + Noise(8, 2000);
    EXPECT_TRUE(OpenPacked(plain, plain) == plain) << start;
    EXPECT_TRUE(OpenPacked(AsVzstd(plain), plain) == plain) << start;
  }
}

// --- SignIn
// -----------------------------------------------------------------------------------------------------------

namespace
{
  constexpr char kBeginQr[] = "BeginAuthSessionViaQR";
  constexpr char kBeginPassword[] = "BeginAuthSessionViaCredentials";
  constexpr char kPublicKey[] = "GetPasswordRSAPublicKey";
  constexpr char kPoll[] = "PollAuthSessionStatus";
  constexpr char kCode[] = "UpdateAuthSessionWithSteamGuardCode";

  /**
   * One key for all tests here, as making one takes a moment.
   */
  RsaKey& AccountKey()
  {
    static RsaKey key(2048);
    return key;
  }

  std::string KeyAnswer()
  {
    return ProtoWriter().Bytes(1, AccountKey().Modulus()).Bytes(2, "010001").Number(3, 987654321).Text();
  }

  /**
   * The start of a sign-in by password; `guards`: the kinds of confirmation that Steam takes.
   */
  std::string Begun(
    const std::vector<int>& guards
  )
  {
    ProtoWriter answer;
    answer.Number(1, 0xF000000000000001ULL).Bytes(2, "request\0id"s).Fixed32(3, FloatBits(1.0F));
    for (const int guard : guards) {
      answer.Bytes(4, ProtoWriter().Number(1, static_cast<std::uint64_t>(guard)).Bytes(2, "hint").Text());
    }
    return answer.Number(5, 76561197960265729ULL).Text();
  }

  std::string QrBegun(
    const std::string& link
  )
  {
    return ProtoWriter().Number(1, 4711).Bytes(2, link).Bytes(3, "request").Fixed32(4, FloatBits(2.5F)).Text();
  }

  std::string Approved()
  {
    return ProtoWriter().Bytes(3, "the token").Bytes(4, "another token").Bytes(6, "player").Text();
  }

  /**
   * What StartQr says when Steam answers with `result` and nothing else.
   */
  std::optional<Problem> WhyAfter(
    const Response& response
  )
  {
    WebApi api;
    api.Add(kBeginQr, response);
    SignIn signIn(api.Url());
    const auto started = signIn.StartQr();
    if (!started) {
      EXPECT_FALSE(started.error().detail.empty());
    }
    return Why(started);
  }

  Response WithResult(
    const int result
  )
  {
    return {200, QrBegun("https://s.team/q/1"), "x-eresult: " + std::to_string(result) + "\r\n"};
  }
} // namespace

TEST(
  SteamPipeSignIn,
  ByQrCodeUntilThePhoneApproves
)
{
  WebApi api;
  api.Add(kBeginQr, QrBegun("https://s.team/q/1/first"));
  api.Add(kPoll, "");
  api.Add(kPoll, ProtoWriter().Number(1, 4712).Bytes(2, "https://s.team/q/1/second").Number(5, 1).Text());
  api.Add(kPoll, ProtoWriter().Bytes(2, "javascript:no").Text());
  api.Add(kPoll, Approved());

  SignIn signIn(api.Url());
  ASSERT_TRUE(signIn.StartQr());
  EXPECT_EQ(signIn.QrLink(), "https://s.team/q/1/first");
  EXPECT_EQ(signIn.Pause(), std::chrono::milliseconds(2500));
  EXPECT_FALSE(signIn.WantsCode());
  EXPECT_FALSE(signIn.HadRemoteInteraction());

  auto asked = signIn.Ask();
  ASSERT_TRUE(asked);
  EXPECT_FALSE(*asked);
  EXPECT_EQ(signIn.QrLink(), "https://s.team/q/1/first");
  EXPECT_FALSE(signIn.HadRemoteInteraction());
  EXPECT_EQ(api.Last(kPoll).numbers[1], 4711U);
  EXPECT_EQ(api.Last(kPoll).texts[2], "request");

  asked = signIn.Ask();
  ASSERT_TRUE(asked);
  EXPECT_FALSE(*asked);
  EXPECT_TRUE(signIn.HadRemoteInteraction());
  EXPECT_EQ(signIn.QrLink(), "https://s.team/q/1/second");

  asked = signIn.Ask();
  ASSERT_TRUE(asked);
  EXPECT_FALSE(*asked);
  EXPECT_EQ(signIn.QrLink(), "https://s.team/q/1/second"); // no other kind of link gets into the code
  EXPECT_EQ(api.Last(kPoll).numbers[1], 4712U);            // the changed code has a number of its own

  asked = signIn.Ask();
  ASSERT_TRUE(asked);
  ASSERT_TRUE(*asked);
  EXPECT_EQ((*asked)->name, "player");
  EXPECT_EQ((*asked)->token, "the token");
  EXPECT_EQ(api.Got()[0].http, "POST");
}

TEST(
  SteamPipeSignIn,
  AStartWithoutAUsableQrCodeIsAnError
)
{
  const std::string good = QrBegun("https://s.team/q/1");
  for (const std::string& message :
       {""s,
        good.substr(0, good.size() - 1),
        QrBegun(""),
        QrBegun("http://s.team/q/1"),
        ProtoWriter().Number(1, 0).Bytes(2, "https://s.team/q/1").Bytes(3, "r").Text(),
        ProtoWriter().Number(1, 1).Bytes(2, "https://s.team/q/1").Text(),
        "<html>not a message</html>"s}) {
    EXPECT_EQ(WhyAfter({200, message, "X-eresult: 1\r\n"}), Problem::kMalformed) << message;
  }
}

TEST(
  SteamPipeSignIn,
  OnlyOneHalfOfAnAccountIsNoApproval
)
{
  WebApi api;
  api.Add(kBeginQr, QrBegun("https://s.team/q/1"));
  api.Add(kPoll, ProtoWriter().Bytes(3, "the token").Text());
  api.Add(kPoll, ProtoWriter().Bytes(6, "player").Text());
  SignIn signIn(api.Url());
  ASSERT_TRUE(signIn.StartQr());
  for (int i = 0; i < 2; ++i) {
    const auto asked = signIn.Ask();
    ASSERT_TRUE(asked);
    EXPECT_FALSE(*asked);
  }
}

TEST(
  SteamPipeSignIn,
  ThePauseBetweenTwoQuestionsHasLimits
)
{
  const auto pause = [](const float seconds) {
    WebApi api;
    api.Add(
      kBeginQr, ProtoWriter().Number(1, 1).Bytes(2, "https://s").Bytes(3, "r").Fixed32(4, FloatBits(seconds)).Text()
    );
    SignIn signIn(api.Url());
    EXPECT_TRUE(signIn.StartQr());
    return signIn.Pause().count();
  };
  EXPECT_EQ(pause(1.0F), 1000);
  EXPECT_EQ(pause(30.0F), 30000);
  for (const float odd :
       {0.0F, -1.0F, 0.001F, 1e9F, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
    EXPECT_EQ(pause(odd), 5000) << odd;
  }
}

TEST(
  SteamPipeSignIn,
  ThePasswordArrivesEncryptedWithTheAccountsKey
)
{
  const std::string password = "correct horse \xC3\xA9 & battery=staple";
  WebApi api;
  api.Add(kPublicKey, KeyAnswer());
  api.Add(kBeginPassword, Begun({3, 4}));
  SignIn signIn(api.Url());
  const auto started = signIn.StartPassword("Player One", password);
  ASSERT_TRUE(started) << started.error().detail;

  EXPECT_EQ(api.Last(kPublicKey).texts[1], "Player One");
  Fields sent = api.Last(kBeginPassword);
  EXPECT_EQ(sent.texts[2], "Player One");
  EXPECT_EQ(AccountKey().Open(FromBase64(sent.texts[3])), password);
  EXPECT_EQ(sent.numbers[4], 987654321U); // which of the account's keys it is
  EXPECT_EQ(sent.numbers.count(7), 1U);
  EXPECT_EQ(sent.numbers[7], 0U); // not a sign-in to keep
  EXPECT_EQ(sent.numbers[12], 2U); // default qos_level
  Fields details = Fields(sent.texts[9]);
  EXPECT_EQ(details.numbers[2], 1U);  // platform_type: SteamClient
  EXPECT_EQ(details.numbers[3], 16U); // os_type: Win10
  EXPECT_EQ(details.numbers[4], 1U);  // gaming_device_type: StandardPC
  for (const auto& asked : api.Got()) {
    EXPECT_FALSE(asked.message.contains(password)) << asked.method;
    EXPECT_FALSE(asked.message.contains("battery")) << asked.method;
    EXPECT_EQ(asked.http, asked.method == kPublicKey ? "GET" : "POST"); // a link ends up in logs, a body doesn't
  }
}

TEST(
  SteamPipeSignIn,
  WithTheCodeOfThePhoneApp
)
{
  WebApi api;
  api.Add(kPublicKey, KeyAnswer());
  api.Add(kBeginPassword, Begun({3, 4, 2}));
  api.Add(kCode, "", 88);
  api.Add(kCode, "", 65);
  api.Add(kCode, "");
  api.Add(kPoll, Approved());
  SignIn signIn(api.Url());
  ASSERT_TRUE(signIn.StartPassword("player", "secret"));
  EXPECT_TRUE(signIn.WantsCode());
  EXPECT_FALSE(signIn.CodeByMail());
  EXPECT_TRUE(signIn.WantsApproval());
  EXPECT_EQ(signIn.Pause(), std::chrono::milliseconds(1000));

  EXPECT_EQ(Why(signIn.GiveCode("AAAAA")), Problem::kCode);
  EXPECT_EQ(Why(signIn.GiveCode("BBBBB")), Problem::kCode);
  ASSERT_TRUE(signIn.GiveCode(" ab c12\r\n")); // as it is pasted
  Fields sent = api.Last(kCode);
  EXPECT_EQ(sent.numbers[1], 0xF000000000000001ULL);
  EXPECT_EQ(sent.numbers[2], 76561197960265729ULL);
  EXPECT_EQ(sent.texts[3], "ABC12");
  EXPECT_EQ(sent.numbers[4], 3U);

  const auto asked = signIn.Ask();
  ASSERT_TRUE(asked && *asked);
  EXPECT_EQ((*asked)->token, "the token");
  EXPECT_EQ(api.Last(kPoll).texts[2], "request\0id"s);
}

TEST(
  SteamPipeSignIn,
  WithTheCodeOfAnEmail
)
{
  WebApi api;
  api.Add(kPublicKey, KeyAnswer());
  api.Add(kBeginPassword, Begun({2, 5}));
  api.Add(kCode, "");
  SignIn signIn(api.Url());
  ASSERT_TRUE(signIn.StartPassword("player", "secret"));
  EXPECT_TRUE(signIn.WantsCode());
  EXPECT_TRUE(signIn.CodeByMail());
  EXPECT_FALSE(signIn.WantsApproval());
  EXPECT_TRUE(signIn.MailApproval());
  EXPECT_EQ(signIn.GuardHint(), "hint");
  ASSERT_TRUE(signIn.GiveCode("QRST5"));
  EXPECT_EQ(api.Last(kCode).numbers[4], 2U);
}

TEST(
  SteamPipeSignIn,
  AnAccountWithoutSteamGuardWantsNothing
)
{
  WebApi api;
  api.Add(kPublicKey, KeyAnswer());
  api.Add(kBeginPassword, Begun({1}));
  SignIn signIn(api.Url());
  ASSERT_TRUE(signIn.StartPassword("player", "secret"));
  EXPECT_FALSE(signIn.WantsCode());
  EXPECT_FALSE(signIn.CodeByMail());
  EXPECT_FALSE(signIn.WantsApproval());
}

TEST(
  SteamPipeSignIn,
  AWrongPasswordIsToldAndNotRepeated
)
{
  WebApi api;
  api.Add(kPublicKey, KeyAnswer());
  api.Add(kBeginPassword, "", 5);
  SignIn signIn(api.Url());
  const auto started = signIn.StartPassword("player", "secret word");
  EXPECT_EQ(Why(started), Problem::kPassword);
  EXPECT_FALSE(started.error().detail.contains("secret"));
}

TEST(
  SteamPipeSignIn,
  SteamsResultTellsWhatWentWrong
)
{
  EXPECT_EQ(WhyAfter(WithResult(1)), std::nullopt);
  EXPECT_EQ(WhyAfter(WithResult(5)), Problem::kPassword);
  EXPECT_EQ(WhyAfter(WithResult(65)), Problem::kCode);
  EXPECT_EQ(WhyAfter(WithResult(84)), Problem::kTooMany);
  EXPECT_EQ(WhyAfter(WithResult(87)), Problem::kTooMany);
  EXPECT_EQ(WhyAfter(WithResult(27)), Problem::kExpired);
  EXPECT_EQ(WhyAfter(WithResult(9)), Problem::kExpired);
  EXPECT_EQ(WhyAfter(WithResult(20)), Problem::kNetwork);
  EXPECT_EQ(WhyAfter(WithResult(2)), Problem::kRefused);
  EXPECT_EQ(WhyAfter(WithResult(-1)), Problem::kRefused);
  EXPECT_EQ(WhyAfter({200, QrBegun("https://s.team/q/1"), ""}), Problem::kRefused); // no result is no success
  EXPECT_EQ(WhyAfter({429, "", ""}), Problem::kTooMany);
  EXPECT_EQ(WhyAfter({500, QrBegun("https://s.team/q/1"), "X-eresult: 1\r\n"}), Problem::kNetwork);
}

TEST(
  SteamPipeSignIn,
  ASignInThatRanOutIsToldWhileWaiting
)
{
  WebApi api;
  api.Add(kBeginQr, QrBegun("https://s.team/q/1"));
  api.Add(kPoll, "", 27);
  SignIn signIn(api.Url());
  ASSERT_TRUE(signIn.StartQr());
  EXPECT_EQ(Why(signIn.Ask()), Problem::kExpired);
}

TEST(
  SteamPipeSignIn,
  ADamagedAnswerIsNoWaiting
)
{
  WebApi api;
  api.Add(kBeginQr, QrBegun("https://s.team/q/1"));
  api.Add(kPoll, "\x1A\x7F"); // a text of 127 bytes that isn't there
  SignIn signIn(api.Url());
  ASSERT_TRUE(signIn.StartQr());
  EXPECT_EQ(Why(signIn.Ask()), Problem::kMalformed);
}

TEST(
  SteamPipeSignIn,
  TheApiCantSendTheSignInElsewhere
)
{
  WebApi elsewhere;
  elsewhere.Add(kBeginQr, QrBegun("https://s.team/q/evil"));
  EXPECT_EQ(
    WhyAfter({307, "", "Location: " + elsewhere.Url() + "/IAuthenticationService/BeginAuthSessionViaQR/v1/\r\n"}),
    Problem::kNetwork
  );
  EXPECT_TRUE(elsewhere.Got().empty());
}

TEST(
  SteamPipeSignIn,
  AnAnswerThatIsCutOrHasNoEndIsAnError
)
{
  Response cut{200, QrBegun("https://s.team/q/1") + ProtoWriter().Bytes(9, std::string(1000, 'x')).Text(), ""};
  cut.headers = "X-eresult: 1\r\n";
  cut.cutAfter = 60;
  EXPECT_EQ(WhyAfter(cut), Problem::kNetwork);
  const std::string filler = ProtoWriter().Bytes(9, std::string(2U << 20, 'x')).Text();
  EXPECT_EQ(WhyAfter({200, QrBegun("https://s.team/q/1") + filler, "X-eresult: 1\r\n"}), Problem::kMalformed);
}

TEST(
  SteamPipeSignIn,
  APasswordGoesNowhereWithoutAGoodKey
)
{
  const std::string good = AccountKey().Modulus();
  EXPECT_TRUE(EncryptPassword("secret", good, "010001"));
  std::string even = good;
  even.back() = '0';
  for (const std::string& modulus :
       {""s,
        "no hex"s,
        "0"s,
        "1"s,
        good.substr(0, good.size() / 2) /* 1024 bits */,
        "-" + good,
        even,
        std::string(100000, 'F'),
        std::string(1U << 20, 'F')}) {
    const Stopwatch watch;
    EXPECT_FALSE(EncryptPassword("secret", modulus, "010001")) << modulus.substr(0, 40);
    EXPECT_TRUE(watch.Soon());
  }
  EXPECT_FALSE(EncryptPassword("secret", good, ""));
  EXPECT_FALSE(EncryptPassword("secret", good, "0"));
  EXPECT_FALSE(EncryptPassword("secret", good, "xyz"));
  EXPECT_FALSE(EncryptPassword(std::string(300, 'p'), good, "010001")); // more than the key can hold

  WebApi api;
  api.Add(kPublicKey, ProtoWriter().Bytes(1, "C0FFEE").Bytes(2, "010001").Text());
  SignIn signIn(api.Url());
  EXPECT_EQ(Why(signIn.StartPassword("player", "secret")), Problem::kMalformed);
  EXPECT_EQ(api.Got().size(), 1U); // the sign-in itself was never sent
}

// --- Session
// ----------------------------------------------------------------------------------------------------------

namespace
{
  constexpr std::uint64_t kSteamId = 76561197960265729ULL;
  constexpr std::int32_t kSessionId = 1234;
  constexpr std::uint32_t kCell = 5;

  std::string LoggedOn(
    const int result = 1
  )
  {
    Packet answer;
    answer.kind = kLogOnAnswer;
    answer.steamId = kSteamId;
    answer.session = kSessionId;
    answer.body = ProtoWriter().Number(1, static_cast<std::uint64_t>(result)).Number(7, kCell).Text();
    return EncodePacket(answer);
  }

  /**
   * `answer` for everything but the start of the connection, which goes well.
   */
  PacketServer::Answer AfterLogOn(
    PacketServer::Answer answer
  )
  {
    return [answer = std::move(answer)](const Packet& packet) -> std::vector<std::string> {
      if (packet.kind == kHello || packet.kind == kLogOff) {
        return {};
      }
      return packet.kind == kLogOn ? std::vector{LoggedOn()} : answer(packet);
    };
  }

  std::string KeyMessage(
    const DepotKey& key,
    const int result = 1
  )
  {
    ProtoWriter message;
    message.Number(1, static_cast<std::uint64_t>(result)).Number(2, 9421);
    if (result == 1) {
      message.Bytes(3, std::string_view(reinterpret_cast<const char*>(key.data()), key.size()));
    }
    return message.Text();
  }

  /**
   * A session signed in to `server` as nobody.
   */
  void SignInTo(
    Session& session,
    const PacketServer& server
  )
  {
    const auto connected = session.Connect({server.Url()});
    ASSERT_TRUE(connected) << connected.error().detail;
    const auto loggedOn = session.LogOn(nullptr);
    ASSERT_TRUE(loggedOn) << loggedOn.error().detail;
  }

  /**
   * What Depots says when Steam sends `text` about app 9420.
   */
  std::expected<std::vector<Depot>, Failure> DepotsFrom(
    const std::string& text,
    const std::uint32_t app = kForgedAlliance
  )
  {
    PacketServer server(AfterLogOn([&](const Packet& packet) {
      const std::string body = ProtoWriter().Bytes(1, ProtoWriter().Number(1, app).Bytes(5, text).Text()).Text();
      return std::vector{PacketText(kAppInfoAnswer, body, packet.job)};
    }));
    Session session;
    SignInTo(session, server);
    return session.Depots(kForgedAlliance);
  }

  struct ListedServer
  {
    std::string host;
    float load = 1.0F;
    std::string https = "mandatory";
    std::string type = "SteamCache";
    ProtoWriter more;
  };

  /**
   * The content servers Session keeps of `servers`, for app 9420.
   */
  std::expected<std::vector<std::string>, Failure> ServersFrom(
    const std::vector<ListedServer>& servers
  )
  {
    ProtoWriter list;
    for (const ListedServer& one : servers) {
      list.Bytes(
        1,
        ProtoWriter()
            .Bytes(1, one.type)
            .Number(2, 3)
            .Fixed32(5, FloatBits(one.load))
            .Bytes(8, one.host)
            .Bytes(9, "a-virtual-host")
            .Bytes(12, one.https)
            .Text() +
          one.more.Text()
      );
    }
    PacketServer server(AfterLogOn([&](const Packet& packet) {
      EXPECT_EQ(packet.method, "ContentServerDirectory.GetServersForSteamPipe#1");
      EXPECT_EQ(Fields(packet.body).numbers[1], kCell); // what the sign-in said of where the player is
      return std::vector{PacketText(kServiceAnswer, list.Text(), packet.job)};
    }));
    Session session;
    SignInTo(session, server);
    return session.ContentServers(kForgedAlliance);
  }
} // namespace

TEST(
  SteamPipeSession,
  SignsInWithTheAccountsToken
)
{
  PacketServer server(AfterLogOn([](const Packet& packet) {
    return std::vector{PacketText(kDepotKeyAnswer, KeyMessage(KeyFrom(1)), packet.job)};
  }));
  {
    Session session;
    ASSERT_TRUE(session.Connect({server.Url()}));
    const Account account{"player", "the token"};
    ASSERT_TRUE(session.LogOn(&account));
    ASSERT_TRUE(session.KeyOf(9420, 9421));
  }
  ASSERT_TRUE(WaitUntil([&] {
    return server.Has(kLogOff); // it says goodbye at the end
  }));
  EXPECT_EQ(server.Got().front().kind, kHello);
  Fields logOn(server.Last(kLogOn).body);
  EXPECT_EQ(logOn.texts[50], "player");
  EXPECT_EQ(logOn.texts[108], "the token");
  EXPECT_NE(Fields(logOn.texts[11]).numbers[1], 0U); // else Steam ends another sign-in from the same address
  // From then on it is who Steam said it is.
  const Packet key = server.Last(kDepotKey);
  EXPECT_EQ(key.steamId, kSteamId);
  EXPECT_EQ(key.session, kSessionId);
  EXPECT_EQ(Fields(key.body).numbers[1], 9421U);
  EXPECT_EQ(Fields(key.body).numbers[2], 9420U);
}

TEST(
  SteamPipeSession,
  SignsInAsNobody
)
{
  // Steam bundles this answer with others.
  PacketServer server([](const Packet& packet) {
    return packet.kind == kLogOn ? std::vector{Bundle({PacketText(5, "x"), LoggedOn(), PacketText(6, "y")}, true)}
                                 : std::vector<std::string>{};
  });
  Session session;
  SignInTo(session, server);
  Fields logOn(server.Last(kLogOn).body);
  EXPECT_FALSE(logOn.texts.contains(50));
  EXPECT_FALSE(logOn.texts.contains(108));
}

TEST(
  SteamPipeSession,
  ARefusedSignInTellsWhy
)
{
  const auto why = [](const std::string& answer) {
    PacketServer server([&](const Packet& packet) {
      return packet.kind == kLogOn ? std::vector{answer} : std::vector<std::string>{};
    });
    Session session;
    EXPECT_TRUE(session.Connect({server.Url()}));
    const Account account{"player", "old"};
    return Why(session.LogOn(&account));
  };
  EXPECT_EQ(why(LoggedOn(5)), Problem::kPassword);
  EXPECT_EQ(why(LoggedOn(84)), Problem::kTooMany);
  EXPECT_EQ(why(LoggedOn(27)), Problem::kExpired);
  EXPECT_EQ(why(LoggedOn(2)), Problem::kRefused);
  EXPECT_EQ(why(PacketText(kLogOnAnswer, "")), Problem::kRefused); // no result is no success
}

TEST(
  SteamPipeSession,
  AServerThatRefusesIsFollowedByTheNext
)
{
  const auto nothing = [](const Packet&) {
    return std::vector<std::string>{};
  };
  PacketServer refuses(nothing, PacketServer::Upgrade::Refuses);
  PacketServer works(AfterLogOn(nothing));
  Session session;
  ASSERT_TRUE(session.Connect({refuses.Url(), "not a link", works.Url()}));
  EXPECT_TRUE(refuses.came);
  EXPECT_TRUE(session.LogOn(nullptr));
}

TEST(
  SteamPipeSession,
  NoServerThatWorksIsAnError
)
{
  PacketServer refuses([](const Packet&) {
    return std::vector<std::string>{};
  }, PacketServer::Upgrade::Refuses);
  Session session;
  EXPECT_EQ(Why(session.Connect({refuses.Url()})), Problem::kNetwork);
  EXPECT_EQ(Why(session.LogOn(nullptr)), Problem::kNetwork);
  Session never; // one that is only made ends quietly
  never.Close();
}

TEST(
  SteamPipeSession,
  AnAnswerGoesToTheQuestionItIsFor
)
{
  const DepotKey first = KeyFrom(1);
  const DepotKey second = KeyFrom(2);
  PacketServer server(AfterLogOn([&](const Packet& packet) {
    const bool isFirst = Fields(packet.body).numbers[1] == 9421;
    const std::string wrong = KeyMessage(KeyFrom(99));
    return std::vector{
      PacketText(kDepotKeyAnswer, wrong, packet.job + 1000), // another question's
      PacketText(kDepotKeyAnswer, wrong),                    // nobody's
      PacketText(kServiceAnswer, wrong, packet.job),         // of another kind
      Bundle(
        {PacketText(kDepotKeyAnswer, wrong, packet.job + 1001),
         PacketText(kDepotKeyAnswer, KeyMessage(isFirst ? first : second), packet.job)},
        true
      )
    };
  }));
  Session session;
  SignInTo(session, server);
  EXPECT_EQ(session.KeyOf(9420, 9421).value_or(DepotKey{}), first);
  EXPECT_EQ(session.KeyOf(9420, 9422).value_or(DepotKey{}), second);
}

TEST(
  SteamPipeSession,
  AnAnswerThatComesBeforeItsQuestionIsKept
)
{
  // Both keys come at the first question, the second one's first. Questions are numbered one after the other.
  PacketServer server(AfterLogOn([](const Packet& packet) {
    if (Fields(packet.body).numbers[1] != 9421) {
      return std::vector<std::string>{};
    }
    return std::vector{
      PacketText(kDepotKeyAnswer, KeyMessage(KeyFrom(2)), packet.job + 1),
      PacketText(kDepotKeyAnswer, KeyMessage(KeyFrom(1)), packet.job)
    };
  }));
  Session session;
  SignInTo(session, server);
  EXPECT_EQ(session.KeyOf(9420, 9421).value_or(DepotKey{}), KeyFrom(1));
  EXPECT_EQ(session.KeyOf(9420, 9422).value_or(DepotKey{}), KeyFrom(2));
}

TEST(
  SteamPipeSession,
  AKeyIsOnlyForWhoOwnsTheGame
)
{
  const auto why = [](const std::string& body) {
    PacketServer server(AfterLogOn([&](const Packet& packet) {
      return std::vector{PacketText(kDepotKeyAnswer, body, packet.job)};
    }));
    Session session;
    SignInTo(session, server);
    return Why(session.KeyOf(9420, 9421));
  };
  EXPECT_EQ(why(KeyMessage({}, 40)), Problem::kNotOwned);
  EXPECT_EQ(why(KeyMessage({}, 15)), Problem::kNotOwned);
  EXPECT_EQ(why(KeyMessage({}, 84)), Problem::kTooMany);
  EXPECT_EQ(why(""), Problem::kRefused);
  EXPECT_EQ(why(ProtoWriter().Number(1, 1).Text()), Problem::kMalformed);
  EXPECT_EQ(why(ProtoWriter().Number(1, 1).Bytes(3, std::string(31, 'k')).Text()), Problem::kMalformed);
}

TEST(
  SteamPipeSession,
  AManifestsCode
)
{
  const auto ask = [](const std::string& body, const int result) {
    PacketServer server(AfterLogOn([&](const Packet& packet) {
      EXPECT_EQ(packet.kind, kServiceCall);
      EXPECT_EQ(packet.method, "ContentServerDirectory.GetManifestRequestCode#1");
      Fields fields(packet.body);
      EXPECT_EQ(fields.numbers[1], 9420U);
      EXPECT_EQ(fields.numbers[2], 9421U);
      EXPECT_EQ(fields.numbers[3], 7654321987654321ULL);
      EXPECT_EQ(fields.texts[4], "public");
      Packet answer;
      answer.kind = kServiceAnswer;
      answer.answers = packet.job;
      answer.result = result;
      answer.body = body;
      return std::vector{EncodePacket(answer)};
    }));
    Session session;
    SignInTo(session, server);
    return session.ManifestCode(9420, 9421, 7654321987654321ULL);
  };
  EXPECT_EQ(ask(ProtoWriter().Number(1, ~0ULL - 5).Text(), 1).value_or(0), ~0ULL - 5);
  EXPECT_EQ(Why(ask(ProtoWriter().Number(1, 77).Text(), 15)), Problem::kRefused);
  EXPECT_EQ(Why(ask(ProtoWriter().Number(1, 0).Text(), 1)), Problem::kRefused);
  EXPECT_EQ(Why(ask("", 1)), Problem::kRefused);
}

TEST(
  SteamPipeSession,
  AGamesOwnDepotsForWindows
)
{
  const auto depots = DepotsFrom(R"("appinfo" { "appid" "9420" "depots" {
    "9423" { "config" { "language" "german" } "manifests" { "public" { "gid" "30" "size" "300" } } }
    "9421" { "config" { "oslist" "windows,macos" } "manifests" {
      "public" { "gid" "18446744073709551615" "size" "5000000000" } "beta" { "gid" "11" } } }
    "9424" { "config" { "oslist" "linux" } "manifests" { "public" { "gid" "40" } } }
    "9425" { "manifests" { "beta" { "gid" "50" } } }
    "9426" { "manifests" { "public" { "gid" "none" } } }
    "228990" { "depotfromapp" "228980" "manifests" { "public" { "gid" "60" } } }
    "4294967297" { "manifests" { "public" { "gid" "70" } } }
    "-1" { "manifests" { "public" { "gid" "80" } } }
    "branches" { "public" { "buildid" "1" } }
    "baselanguages" "english"
  } })");
  ASSERT_TRUE(depots) << depots.error().detail;
  ASSERT_EQ(depots->size(), 2U);
  EXPECT_EQ((*depots)[0].id, 9421U);
  EXPECT_EQ((*depots)[0].manifest, 18446744073709551615ULL);
  EXPECT_EQ((*depots)[0].size, 5000000000ULL);
  EXPECT_EQ((*depots)[0].language, "");
  EXPECT_EQ((*depots)[1].id, 9423U);
  EXPECT_EQ((*depots)[1].language, "german");

  EXPECT_TRUE(DepotsOf(KeyValues{}).empty());
  EXPECT_TRUE(DepotsFrom(R"("appinfo" { "depots" "none" })").value().empty());
}

TEST(
  SteamPipeSession,
  AGamesInformationThatCantBeRead
)
{
  EXPECT_EQ(Why(DepotsFrom(R"("appinfo" { "depots" {)")), Problem::kMalformed);
  EXPECT_EQ(Why(DepotsFrom(R"("something" "else")")), Problem::kMalformed);
  EXPECT_EQ(Why(DepotsFrom("")), Problem::kMalformed);
  EXPECT_EQ(Why(DepotsFrom(R"("appinfo" { })", 220)), Problem::kMalformed); // another game's
}

TEST(
  SteamPipeSession,
  AGamesInformationInSeveralMessages
)
{
  PacketServer server(AfterLogOn([](const Packet& packet) {
    const std::string text = R"("appinfo" { "depots" { "9421" { "manifests" { "public" { "gid" "1" } } } } })";
    const std::string other = ProtoWriter().Bytes(1, ProtoWriter().Number(1, 220).Bytes(5, text).Text()).Text();
    const std::string right = ProtoWriter().Bytes(1, ProtoWriter().Number(1, 9420).Bytes(5, text).Text()).Text();
    return std::vector{
      PacketText(kAppInfoAnswer, ProtoWriter().Number(6, 1).Text(), packet.job),
      PacketText(kAppInfoAnswer, other + ProtoWriter().Number(6, 1).Text(), packet.job),
      PacketText(kAppInfoAnswer, right + ProtoWriter().Number(6, 0).Text(), packet.job)
    };
  }));
  Session session;
  SignInTo(session, server);
  const auto depots = session.Depots(9420);
  ASSERT_TRUE(depots) << depots.error().detail;
  EXPECT_EQ(depots->size(), 1U);
}

TEST(
  SteamPipeSession,
  OnlyContentServersThatCanBeUsedAreKept
)
{
  const auto servers = ServersFrom({
    {"busy.steamcontent.com", 90.0F},
    {"http-only.steamcontent.com", 1.0F, "none"},
    {"no-word.steamcontent.com", 1.0F, ""},
    {"china.steamcontent.com", 1.0F, "mandatory", "SteamCache", ProtoWriter().Number(7, 1)},
    {"proxy.steamcontent.com", 1.0F, "mandatory", "SteamCache", ProtoWriter().Number(10, 1)},
    {"not-china.steamcontent.com", 30.0F, "mandatory", "SteamCache", ProtoWriter().Number(7, 0).Number(10, 0)},
    {"other-app.steamcontent.com", 1.0F, "mandatory", "SteamCache", ProtoWriter().Number(13, 220).Number(13, 440)},
    {"this-app.steamcontent.com", 20.0F, "mandatory", "SteamCache", ProtoWriter().Number(13, 220).Number(13, 9420)},
    {"cdn.example.com", 10.0F, "optional", "CDN"},
    {"cdn.example.com", 11.0F, "optional", "CDN"},
    {"peer.steamcontent.com", 1.0F, "mandatory", "CS"},
    {""},
    {"evil.com/path"},
    {"user@evil.com"},
    {"evil.com:8080"},
    {"evil.com?x"},
    {"evil.com\r\nX: y"},
    {"evil .com"},
    {"evil.com\0"s},
    {"ev\xC3\xADl.com"},
  });
  ASSERT_TRUE(servers) << servers.error().detail;
  EXPECT_EQ(
    *servers,
    (std::vector<std::string>{
      "https://cdn.example.com",
      "https://this-app.steamcontent.com",
      "https://not-china.steamcontent.com",
      "https://busy.steamcontent.com"
    })
  );
}

TEST(
  SteamPipeSession,
  NoUsableContentServerIsAnError
)
{
  EXPECT_EQ(Why(ServersFrom({})), Problem::kNetwork);
  EXPECT_EQ(Why(ServersFrom({{"plain.steamcontent.com", 1.0F, "none"}})), Problem::kNetwork);
}

TEST(
  SteamPipeSession,
  ALoadThatIsNoNumberLeavesTheOthersInOrder
)
{
  const auto servers = ServersFrom({
    {"c.example.com", 3.0F},
    {"odd.example.com", std::numeric_limits<float>::quiet_NaN()},
    {"a.example.com", 1.0F},
    {"b.example.com", 2.0F},
  });
  ASSERT_TRUE(servers);
  std::vector<std::string> others = *servers;
  std::erase(others, "https://odd.example.com");
  EXPECT_EQ(
    others, (std::vector<std::string>{"https://a.example.com", "https://b.example.com", "https://c.example.com"})
  );
}

TEST(
  SteamPipeSession,
  ALostConnectionEndsTheWaitAtOnce
)
{
  PacketServer* self = nullptr;
  PacketServer server(AfterLogOn([&self](const Packet&) {
    self->Drop();
    return std::vector<std::string>{};
  }));
  self = &server;
  Session session;
  SignInTo(session, server);
  const Stopwatch watch;
  EXPECT_EQ(Why(session.KeyOf(9420, 9421)), Problem::kNetwork);
  EXPECT_EQ(Why(session.Depots(9420)), Problem::kNetwork); // and so does every later question
  EXPECT_TRUE(watch.Soon());
}

TEST(
  SteamPipeSession,
  SteamEndingTheSignInOrSendingRubbishEndsTheWaitAtOnce
)
{
  for (const std::string& message : {
         PacketText(kLoggedOff, ProtoWriter().Number(1, 6).Text()), U32(0x80000005U) + U32(1000) + "rubbish", "short"s
       }) {
    PacketServer server(AfterLogOn([&](const Packet&) {
      return std::vector{message};
    }));
    Session session;
    SignInTo(session, server);
    const Stopwatch watch;
    EXPECT_EQ(Why(session.ManifestCode(9420, 9421, 1)), Problem::kNetwork);
    EXPECT_TRUE(watch.Soon());
  }
}

TEST(
  SteamPipeSession,
  CloseFromAnotherThreadEndsTheWait
)
{
  PacketServer server(AfterLogOn([](const Packet&) {
    return std::vector<std::string>{};
  }));
  Session session;
  SignInTo(session, server);
  auto waiting = std::async(std::launch::async, [&session] {
    return Why(session.KeyOf(9420, 9421));
  });
  EXPECT_TRUE(WaitUntil([&] {
    return server.Has(kDepotKey);
  }));
  const Stopwatch watch;
  session.Close();
  EXPECT_EQ(waiting.get(), Problem::kNetwork);
  EXPECT_TRUE(watch.Soon());
  EXPECT_EQ(Why(session.KeyOf(9420, 9421)), Problem::kNetwork);
  EXPECT_TRUE(watch.Soon());
  session.Close();
}

TEST(
  SteamPipeSession,
  CloseWhileItConnectsLeavesNoConnection
)
{
  const auto nothing = [](const Packet&) {
    return std::vector<std::string>{};
  };
  PacketServer silent(nothing, PacketServer::Upgrade::NeverAnswers);
  PacketServer next(nothing);
  Session session;
  auto connecting = std::async(std::launch::async, [&] {
    return Why(session.Connect({silent.Url(), next.Url()}));
  });
  EXPECT_TRUE(WaitUntil([&] {
    return silent.came.load();
  }));
  const Stopwatch watch;
  session.Close();
  // Not the next server: whoever closed the session is done with it.
  EXPECT_EQ(connecting.get(), Problem::kStopped);
  EXPECT_TRUE(watch.Soon());
  EXPECT_FALSE(next.came);
}

TEST(
  SteamPipeSession,
  CloseWhileTheLastServerIsTriedIsAStopToo
)
{
  PacketServer silent([](const Packet&) {
    return std::vector<std::string>{};
  }, PacketServer::Upgrade::NeverAnswers);
  Session session;
  auto connecting = std::async(std::launch::async, [&] {
    return Why(session.Connect({silent.Url()}));
  });
  EXPECT_TRUE(WaitUntil([&] {
    return silent.came.load();
  }));
  session.Close();
  EXPECT_EQ(connecting.get(), Problem::kStopped);
}

TEST(
  SteamPipeSession,
  AClosedSessionConnectsToNothing
)
{
  PacketServer server([](const Packet&) {
    return std::vector<std::string>{};
  });
  Session session;
  session.Close();
  EXPECT_EQ(Why(session.Connect({server.Url()})), Problem::kStopped);
  EXPECT_FALSE(server.came);
}

TEST(
  SteamPipeSession,
  AConnectedSessionConnectsNoSecondTime
)
{
  const auto nothing = [](const Packet&) {
    return std::vector<std::string>{};
  };
  PacketServer server(nothing);
  PacketServer second(nothing);
  Session session;
  ASSERT_TRUE(session.Connect({server.Url()}));
  EXPECT_EQ(Why(session.Connect({second.Url()})), Problem::kRefused);
  EXPECT_FALSE(second.came);
}

// --- Game
// -------------------------------------------------------------------------------------------------------------

namespace
{
  Watch TestWatch()
  {
    Watch watch;
    watch.keepFree = 0;
    watch.connections = 2; // the stand-in takes one at a time and lets only a few wait
    watch.tries = 5;
    watch.firstWait = std::chrono::milliseconds(1);
    return watch;
  }

  Plan PlanOf(
    const std::vector<TestDepot>& depots,
    const std::vector<std::string>& servers
  )
  {
    Plan plan;
    for (const TestDepot& depot : depots) {
      AddDepot(plan, depot.depot, depot.manifest, {});
    }
    plan.servers = servers;
    return plan;
  }

  std::vector<std::string> PathsOf(
    const Plan& plan
  )
  {
    std::vector<std::string> paths;
    for (const PlannedFile& file : plan.files) {
      paths.push_back(file.file.path);
    }
    return paths;
  }

  /**
   * What a file's parts make.
   */
  std::string Joined(
    const std::vector<std::string>& parts
  )
  {
    std::string all;
    for (const std::string& part : parts) {
      all += part;
    }
    return all;
  }

  const std::vector<std::string> kParts{Noise(21, 3000), Noise(22, 3000), Noise(23, 1234)};

  /**
   * A depot with the one file "gamedata/units.scd" made of kParts.
   */
  TestDepot OneFile()
  {
    TestDepot depot(9421);
    depot.Add("gamedata/units.scd", kParts);
    return depot;
  }
} // namespace

TEST(
  SteamPipePlan,
  TakesOnlyTheWantedFolders
)
{
  TestDepot depot(9421);
  depot.Add("Gamedata/units.scd", {"12345"});
  depot.Add("BIN/game.exe", {"123"});
  depot.Add("movies/intro.sfd", {"1234567"});
  depot.Add("readme.txt", {"1"});
  depot.Add("gamedata", {"12"}); // a file named like a folder
  depot.Add("gamedata2/x", {"12"});
  ManifestFile folder;
  folder.path = "gamedata/sub";
  folder.plain = false;
  depot.manifest.files.push_back(folder);

  Choice choice;
  choice.folders = {"gamedata", "bin"};
  Plan some;
  AddDepot(some, depot.depot, depot.manifest, choice);
  EXPECT_EQ(PathsOf(some), (std::vector<std::string>{"gamedata/units.scd", "bin/game.exe"}));
  EXPECT_EQ(some.size, 8U);

  Plan all;
  AddDepot(all, depot.depot, depot.manifest, {});
  EXPECT_EQ(all.files.size(), 6U);
  EXPECT_EQ(all.size, 20U);
}

TEST(
  SteamPipePlan,
  ALaterDepotReplacesAFileInAnyCase
)
{
  TestDepot game(9421);
  game.Add("gamedata/Loc_US.scd", {"english text"});
  game.Add("gamedata/units.scd", {"units"});
  TestDepot german(9423);
  german.Add("GameData/loc_us.SCD", {"deutsch"});
  german.Add("gamedata/loc_DE.scd", {"mehr"});
  TestDepot longer(9424);
  longer.Add("gamedata/LOC_DE.scd", {"much more than before"});

  const Plan plan = PlanOf({game, german, longer}, {});
  // One file, with the spelling that came first, on a system that tells cases apart and on one that doesn't.
  EXPECT_EQ(
    PathsOf(plan), (std::vector<std::string>{"gamedata/Loc_US.scd", "gamedata/units.scd", "gamedata/loc_DE.scd"})
  );
  EXPECT_EQ(plan.files[0].depot, 1U);
  EXPECT_EQ(plan.files[0].file.size, 7U);
  EXPECT_EQ(plan.files[1].depot, 0U);
  EXPECT_EQ(plan.files[2].depot, 2U);
  EXPECT_EQ(plan.size, 7U + 5U + 21U);
  ASSERT_EQ(plan.depots.size(), 3U);
  EXPECT_EQ(plan.depots[1].id, 9423U);
}

TEST(
  SteamPipePlan,
  FoldersAreJoinedWhateverTheirCase
)
{
  TestDepot game(9421);
  game.Add("Maps/SCMP_001/a.lua", {"a"});
  game.Add("maps/scmp_001/b.lua", {"b"});
  game.Add("maps/Scmp_002/Sub/c.lua", {"c"});
  TestDepot more(9423);
  more.Add("MAPS/Scmp_001/d.lua", {"d"});
  more.Add("maps/SCMP_002/sub/New/e.lua", {"e"});
  more.Add("maps/SCMP_002/SUB/new/F.lua", {"f"});
  EXPECT_EQ(
    PathsOf(PlanOf({game, more}, {})),
    (std::vector<std::string>{
      "maps/SCMP_001/a.lua",
      "maps/SCMP_001/b.lua",
      "maps/Scmp_002/Sub/c.lua",
      "maps/SCMP_001/d.lua",
      "maps/Scmp_002/Sub/New/e.lua",
      "maps/Scmp_002/Sub/New/F.lua"
    })
  );
}

TEST(
  SteamPipePlan,
  AnAccountWithoutTheGameIsToldSo
)
{
  // The game's own depot is asked for before those of a language, and one of another language not at all.
  const std::string info = R"("appinfo" { "depots" {
    "9400" { "config" { "language" "german" } "manifests" { "public" { "gid" "1" } } }
    "9401" { "config" { "language" "english" } "manifests" { "public" { "gid" "2" } } }
    "9402" { "config" { "language" "french" } "manifests" { "public" { "gid" "3" } } }
    "9421" { "manifests" { "public" { "gid" "4" } } } } })";
  PacketServer server(AfterLogOn([&](const Packet& packet) {
    if (packet.kind == kAppInfo) {
      const std::string body = ProtoWriter().Bytes(1, ProtoWriter().Number(1, 9420).Bytes(5, info).Text()).Text();
      return std::vector{PacketText(kAppInfoAnswer, body, packet.job)};
    }
    if (packet.kind == kDepotKey) {
      return std::vector{PacketText(kDepotKeyAnswer, KeyMessage({}, 40), packet.job)};
    }
    const std::string one = ProtoWriter().Bytes(1, "CDN").Bytes(8, "host.invalid").Bytes(12, "mandatory").Text();
    return std::vector{PacketText(kServiceAnswer, ProtoWriter().Bytes(1, one).Text(), packet.job)};
  }));
  Session session;
  SignInTo(session, server);
  Choice choice;
  choice.language = "german";
  EXPECT_EQ(Why(PlanGame(session, 9420, choice)), Problem::kNotOwned);
  EXPECT_EQ(Fields(server.Last(kDepotKey).body).numbers[1], 9421U);
  const std::atomic<bool> stop{true};
  EXPECT_EQ(Why(PlanGame(session, 9420, choice, &stop)), Problem::kStopped);
}

TEST(
  SteamPipeGame,
  DownloadsEverything
)
{
  TestDepot game(9421);
  game.Add("gamedata/units.scd", kParts);
  game.Add("maps/SCMP_001/SCMP_001.lua", {Noise(30, 10)});
  game.Add("sounds/\xC3\xA9t\xC3\xA9.xwb", {Noise(31, 2000), Noise(32, 1)});
  game.Add("maps/empty.txt", {});
  TestDepot german(9423);
  german.Add("gamedata/loc_DE.scd", {Noise(33, 500)});
  auto sent = game.sent;
  sent.insert(german.sent.begin(), german.sent.end());
  ContentServer server(sent);
  const Plan plan = PlanOf({game, german}, {server.Url()});

  TempDir folder;
  Watch watch = TestWatch();
  std::vector<Progress> told;
  const auto thread = std::this_thread::get_id();
  watch.progress = [&](const Progress& progress) {
    EXPECT_EQ(std::this_thread::get_id(), thread);
    EXPECT_LE(progress.done, progress.total);
    EXPECT_TRUE(told.empty() || told.back().done <= progress.done);
    told.push_back(progress);
  };
  const auto done = DownloadGame(plan, folder / "new" / "folder", watch);
  ASSERT_TRUE(done) << done.error().detail;
  const std::map<std::string, std::string> expected{
    {"gamedata/units.scd", Joined(kParts)},
    {"gamedata/loc_DE.scd", Noise(33, 500)},
    {"maps/SCMP_001/SCMP_001.lua", Noise(30, 10)},
    {"maps/empty.txt", ""},
    {"sounds/\xC3\xA9t\xC3\xA9.xwb", Noise(31, 2000) + Noise(32, 1)},
  };
  EXPECT_TRUE(ReadAll(folder / "new" / "folder") == expected);
  ASSERT_FALSE(told.empty());
  EXPECT_TRUE(told.front().checking);
  EXPECT_FALSE(told.back().checking);
  EXPECT_EQ(told.back().done, plan.size);
  EXPECT_EQ(told.back().total, plan.size);

  // The second time everything is there, so nothing is asked for and no room is needed.
  const int asked = server.AskedInAll();
  watch.keepFree = 1ULL << 60;
  told.clear();
  ASSERT_TRUE(DownloadGame(plan, folder / "new" / "folder", watch));
  EXPECT_EQ(server.AskedInAll(), asked);
  EXPECT_EQ(told.back().done, plan.size);
}

TEST(
  SteamPipeGame,
  GoesOnWithWhatIsThere
)
{
  const std::string whole = Joined(kParts);
  const TestDepot depot = OneFile();
  std::string wrongMiddle = whole;
  wrongMiddle[4000] ^= 1;
  struct Case
  {
    const char* what;
    std::string had;
    std::set<std::size_t> missing;
  };
  for (const Case& one : {
         Case{"whole", whole, {}},
         Case{"wrong in the middle", wrongMiddle, {1}},
         Case{"too long", whole + "more", {}},
         Case{"too long and wrong", wrongMiddle + "more", {1}},
         Case{"ends in the second part", whole.substr(0, 4000), {1, 2}},
         Case{"ends with the second part", whole.substr(0, 6000), {2}},
         Case{"one byte short", whole.substr(0, whole.size() - 1), {2}},
         Case{"empty", "", {0, 1, 2}},
         Case{"zeros of the right size", std::string(whole.size(), '\0'), {0, 1, 2}},
       }) {
    SCOPED_TRACE(one.what);
    TempDir folder;
    Write(folder / "gamedata/units.scd", one.had);
    ContentServer server(depot.sent);
    const Plan plan = PlanOf({depot}, {server.Url()});
    Watch watch = TestWatch();
    std::uint64_t kept = 0;
    std::uint64_t last = 0;
    watch.progress = [&](const Progress& progress) {
      kept = progress.checking ? progress.done : kept;
      last = progress.done;
    };
    const auto done = DownloadGame(plan, folder.Path(), watch);
    ASSERT_TRUE(done) << done.error().detail;
    EXPECT_TRUE(Read(folder / "gamedata/units.scd") == whole);
    std::map<std::string, int> asked;
    std::uint64_t left = plan.size;
    for (const std::size_t part : one.missing) {
      asked[depot.PathOf(kParts[part])] = 1;
      left -= kParts[part].size();
    }
    EXPECT_EQ(server.Asked(), asked);
    EXPECT_EQ(kept, left); // what was found counts
    EXPECT_EQ(last, plan.size);
  }
}

TEST(
  SteamPipeGame,
  LeavesOtherFilesAlone
)
{
  const TestDepot depot = OneFile();
  ContentServer server(depot.sent);
  TempDir folder;
  Write(folder / "gamedata/mine.txt", "mine");
  ASSERT_TRUE(DownloadGame(PlanOf({depot}, {server.Url()}), folder.Path(), TestWatch()));
  EXPECT_EQ(Read(folder / "gamedata/mine.txt"), "mine");
}

TEST(
  SteamPipeGame,
  APartOfTwoFilesComesOnce
)
{
  const std::string shared = Noise(40, 4000);
  TestDepot depot(9421);
  depot.Add("a/one", {shared, Noise(41, 10), shared});
  depot.Add("b/two", {Noise(42, 5), shared});
  TestDepot other(9423); // has a key of its own, so its server sends the same bytes in another way
  other.Add("c/three", {shared});
  auto sent = depot.sent;
  sent.insert(other.sent.begin(), other.sent.end());
  ContentServer server(sent);
  const Plan plan = PlanOf({depot, other}, {server.Url()});
  TempDir folder;
  Watch watch = TestWatch();
  std::uint64_t last = 0;
  watch.progress = [&](const Progress& progress) {
    last = progress.done;
  };
  const auto done = DownloadGame(plan, folder.Path(), watch);
  ASSERT_TRUE(done) << done.error().detail;
  EXPECT_TRUE(Read(folder / "a/one") == shared + Noise(41, 10) + shared);
  EXPECT_TRUE(Read(folder / "b/two") == Noise(42, 5) + shared);
  EXPECT_TRUE(Read(folder / "c/three") == shared);
  EXPECT_EQ(server.Asked()[depot.PathOf(shared)], 1);
  EXPECT_EQ(server.Asked()[other.PathOf(shared)], 1);
  EXPECT_EQ(server.AskedInAll(), 4);
  EXPECT_EQ(last, plan.size);
}

TEST(
  SteamPipeGame,
  APartOfVeryManyFilesIsWrittenToEach
)
{
  // Every file waits for its second part while the first one goes into all of them: more files than a program may have
  // open on Windows (512 of the C library's).
  constexpr int kFiles = 600;
  TestDepot depot(9421);
  for (int i = 0; i < kFiles; ++i) {
    depot.Add("textures/" + std::to_string(i), {"first part", "second"});
  }
  ContentServer server(depot.sent);
  TempDir folder;
  Watch watch = TestWatch();
  watch.connections = 1; // a second one would bring the second part meanwhile, and close files again
  const auto done = DownloadGame(PlanOf({depot}, {server.Url()}), folder.Path(), watch);
  ASSERT_TRUE(done) << done.error().detail;
  for (int i = 0; i < kFiles; i += 100) {
    EXPECT_EQ(Read(folder / ("textures/" + std::to_string(i))), "first partsecond");
  }
}

TEST(
  SteamPipeGame,
  APartListedWithTwoSizesIsNoSuccess
)
{
  // Only a damaged list has one: a SHA-1 belongs to bytes of one length.
  const std::string part = Noise(50, 100);
  TestDepot depot(9421);
  depot.Add("a", {part});
  ManifestFile shorter = depot.manifest.files[0];
  shorter.path = "b";
  shorter.size = 40;
  shorter.chunks[0].size = 40;
  depot.manifest.files.push_back(shorter);
  ContentServer server(depot.sent);
  TempDir folder;
  EXPECT_FALSE(DownloadGame(PlanOf({depot}, {server.Url()}), folder.Path(), TestWatch()));
  EXPECT_LE(Read(folder / "b").size(), 40U);
}

TEST(
  SteamPipeGame,
  AServerThatFailsIsLeftForOneThatWorks
)
{
  TestDepot depot(9421);
  for (int i = 0; i < 20; ++i) {
    depot.Add("files/" + std::to_string(i), {Noise(static_cast<std::uint32_t>(100 + i), 300)});
  }
  ContentServer broken(depot.sent);
  broken.status = 503;
  ContentServer works(depot.sent);
  TempDir folder;
  const auto done = DownloadGame(PlanOf({depot}, {broken.Url(), works.Url()}), folder.Path(), TestWatch());
  ASSERT_TRUE(done) << done.error().detail;
  EXPECT_EQ(ReadAll(folder.Path()).size(), 20U);
  EXPECT_EQ(works.AskedInAll(), 20);
  EXPECT_LE(broken.AskedInAll(), 2); // one for each connection at most
}

TEST(
  SteamPipeGame,
  GivesUpWhenEveryServerFails
)
{
  const TestDepot depot = OneFile();
  ContentServer one(depot.sent);
  ContentServer two({}); // answers 404
  one.status = 500;
  Watch watch = TestWatch();
  watch.connections = 1;
  TempDir folder;
  const Stopwatch stopwatch;
  const auto done = DownloadGame(PlanOf({depot}, {one.Url(), two.Url()}), folder.Path(), watch);
  EXPECT_EQ(Why(done), Problem::kNetwork);
  EXPECT_TRUE(stopwatch.Soon());
  EXPECT_EQ(one.AskedInAll() + two.AskedInAll(), watch.tries); // the first part's tries; the others aren't begun
  EXPECT_GE(one.AskedInAll(), 2);
  EXPECT_GE(two.AskedInAll(), 2);

  EXPECT_EQ(Why(DownloadGame(PlanOf({depot}, {}), folder.Path(), watch)), Problem::kNetwork);
}

TEST(
  SteamPipeGame,
  ADamagedOrCutPartIsAskedForAgain
)
{
  const TestDepot depot = OneFile();
  ContentServer server(depot.sent);
  server.damaged = 2;
  server.cut = 1;
  TempDir folder;
  const auto done = DownloadGame(PlanOf({depot}, {server.Url()}), folder.Path(), TestWatch());
  ASSERT_TRUE(done) << done.error().detail;
  EXPECT_TRUE(Read(folder / "gamedata/units.scd") == Joined(kParts));
  EXPECT_EQ(server.AskedInAll(), 6);
}

TEST(
  SteamPipeGame,
  APartThatStaysDamagedIsNeverWritten
)
{
  const TestDepot depot = OneFile();
  ContentServer server(depot.sent);
  server.damaged = 1000;
  TempDir folder;
  EXPECT_EQ(Why(DownloadGame(PlanOf({depot}, {server.Url()}), folder.Path(), TestWatch())), Problem::kNetwork);
  // The file has its size already, and nothing in it.
  EXPECT_TRUE(Read(folder / "gamedata/units.scd") == std::string(Joined(kParts).size(), '\0'));
}

TEST(
  SteamPipeGame,
  AStopEndsTheWaitForAServer
)
{
  const TestDepot depot = OneFile();
  ContentServer server(depot.sent);
  server.holds = true;
  std::atomic<bool> stop{false};
  Watch watch = TestWatch();
  watch.stop = &stop;
  std::optional<Stopwatch> since;
  watch.progress = [&](const Progress& progress) {
    if (!since && !progress.checking && server.AskedInAll() > 0) {
      since.emplace();
      stop = true;
    }
  };
  TempDir folder;
  const auto done = DownloadGame(PlanOf({depot}, {server.Url()}), folder.Path(), watch);
  ASSERT_TRUE(since);
  EXPECT_TRUE(since->Soon());
  EXPECT_EQ(Why(done), Problem::kStopped);
  server.LetGo();

  // What it left goes on from there.
  watch.stop = nullptr;
  ASSERT_TRUE(DownloadGame(PlanOf({depot}, {server.Url()}), folder.Path(), watch));
  EXPECT_TRUE(Read(folder / "gamedata/units.scd") == Joined(kParts));
}

TEST(
  SteamPipeGame,
  AStopEndsThePauseBetweenTwoTries
)
{
  const TestDepot depot = OneFile();
  ContentServer server(depot.sent);
  server.status = 503;
  std::atomic<bool> stop{false};
  Watch watch = TestWatch();
  watch.stop = &stop;
  watch.firstWait = std::chrono::minutes(2);
  watch.progress = [&](const Progress&) {
    stop = server.AskedInAll() >= 2; // both connections have failed once and wait
  };
  TempDir folder;
  const Stopwatch stopwatch;
  EXPECT_EQ(Why(DownloadGame(PlanOf({depot}, {server.Url()}), folder.Path(), watch)), Problem::kStopped);
  EXPECT_TRUE(stopwatch.Soon());
}

TEST(
  SteamPipeGame,
  AStopBeforeTheStartAsksForNothing
)
{
  const TestDepot depot = OneFile();
  ContentServer server(depot.sent);
  const std::atomic<bool> stop{true};
  Watch watch = TestWatch();
  watch.stop = &stop;
  TempDir folder;
  EXPECT_EQ(Why(DownloadGame(PlanOf({depot}, {server.Url()}), folder.Path(), watch)), Problem::kStopped);
  EXPECT_EQ(server.AskedInAll(), 0);
}

TEST(
  SteamPipeGame,
  AnEmptyFileIsMadeOrEmptied
)
{
  TestDepot depot(9421);
  depot.Add("maps/new.txt", {});
  depot.Add("maps/old.txt", {});
  ContentServer server({});
  TempDir folder;
  Write(folder / "maps/old.txt", "was longer");
  Watch watch = TestWatch();
  watch.connections = 0; // at least one all the same
  const auto done = DownloadGame(PlanOf({depot}, {server.Url()}), folder.Path(), watch);
  ASSERT_TRUE(done) << done.error().detail;
  EXPECT_EQ(ReadAll(folder.Path()), (std::map<std::string, std::string>{{"maps/new.txt", ""}, {"maps/old.txt", ""}}));
  EXPECT_EQ(server.AskedInAll(), 0);
}

TEST(
  SteamPipeGame,
  WithoutRoomNothingIsDownloaded
)
{
  const TestDepot depot = OneFile();
  ContentServer server(depot.sent);
  Watch watch = TestWatch();
  watch.keepFree = 1ULL << 60;
  TempDir folder;
  EXPECT_EQ(Why(DownloadGame(PlanOf({depot}, {server.Url()}), folder.Path(), watch)), Problem::kNoRoom);
  EXPECT_EQ(server.AskedInAll(), 0);
  EXPECT_TRUE(ReadAll(folder.Path()).empty());
}

#if SCFA_PLATFORM_POSIX // Windows gives a file its room together with its size
TEST(
  SteamPipeGame,
  AFileOfTheRightSizeButWithoutBytesNeedsRoom
)
{
  // What a download that broke off leaves: a file with its whole size, which takes room only where bytes were written.
  TempDir folder;
  std::error_code error;
  const auto space = std::filesystem::space(folder.Path(), error);
  ASSERT_FALSE(error) << error.message();
  TestDepot depot(9421);
  depot.Add("huge", {"the only part"});
  ManifestFile& huge = depot.manifest.files[0];
  huge.size = space.available + (1ULL << 30);
  Write(folder / "huge", "");
  std::filesystem::resize_file(folder / "huge", huge.size, error);
  if (error) {
    GTEST_SKIP() << "no file of that size here: " << error.message();
  }
  ContentServer server(depot.sent);
  EXPECT_EQ(Why(DownloadGame(PlanOf({depot}, {server.Url()}), folder.Path(), TestWatch())), Problem::kNoRoom);
  EXPECT_EQ(server.AskedInAll(), 0);
}
#endif

TEST(
  SteamPipeGame,
  APlaceThatCantBeWrittenIsTheDisksFault
)
{
  const TestDepot depot = OneFile();
  ContentServer server(depot.sent);
  const Plan plan = PlanOf({depot}, {server.Url()});
  {
    TempDir folder;
    Write(folder / "game", "a file where the folder should be");
    EXPECT_EQ(Why(DownloadGame(plan, folder / "game", TestWatch())), Problem::kDisk);
  }
  {
    TempDir folder;
    std::filesystem::create_directories(folder / "gamedata/units.scd/in the way");
    EXPECT_EQ(Why(DownloadGame(plan, folder.Path(), TestWatch())), Problem::kDisk);
  }
  {
    // A list where one path is a file and a folder.
    TestDepot both(9421);
    both.Add("maps/a", {"12345"});
    both.Add("maps/a/b", {"123"});
    TempDir folder;
    EXPECT_EQ(Why(DownloadGame(PlanOf({both}, {server.Url()}), folder.Path(), TestWatch())), Problem::kDisk);
  }
}

TEST(
  SteamPipeGame,
  AWriteThatFailsIsTheDisksFault
)
{
  // The file has its size, so only the writing of the parts can fail, and with parts this small only as it is closed.
  const TestDepot depot = OneFile();
  ContentServer server(depot.sent);
  TempDir folder;
  Write(folder / "gamedata/units.scd", std::string(Joined(kParts).size(), '\0'));
  const scfa::test::CRefusedWrites refused(folder / "gamedata/units.scd");
  EXPECT_EQ(Why(DownloadGame(PlanOf({depot}, {server.Url()}), folder.Path(), TestWatch())), Problem::kDisk);
}
