// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #1355): see SignIn.h.

#include "steampipe/SignIn.h"

#include <cstdlib>
#include <cstring>
#include <vector>

#include "mbedtls/base64.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/rsa.h"
#include "online/Url.h"
#include "platform/Http.h"
#include "steampipe/Wire.h"

namespace scfa::steam
{
  namespace
  {
    /**
     * The name the player's Steam shows for this sign-in; never the computer's own.
     */
    constexpr char kDeviceName[] = "scfa-re setup";
    /**
     * The kind of sign-in that content servers take: a Steam client's.
     */
    constexpr std::uint64_t kSteamClient = 1;
    /**
     * EOSType::k_EOT_Win10 and EGamingDeviceType::k_EGamingDeviceType_StandardPC (same OS as Session.cpp).
     */
    constexpr std::uint64_t kOsWindows10 = 16;
    constexpr std::uint64_t kGamingDeviceStandardPc = 1;
    constexpr std::uint64_t kDefaultQosLevel = 2;
    constexpr char kSteamUserAgent[] = "Valve/Steam HTTP Client 1.0";
    constexpr std::size_t kMostAnswer = 1U << 20;

    /**
     * Steam's kinds of confirmation (EAuthSessionGuardType).
     */
    enum Guard : std::uint64_t
    {
      kNone = 1,
      kMailCode = 2,
      kAppCode = 3,
      kAppApproval = 4,
      kMailApproval = 5,
    };

    std::string Base64(
      const std::string_view bytes
    )
    {
      std::string out((bytes.size() + 2) / 3 * 4 + 1, '\0');
      std::size_t size = 0;
      (void)mbedtls_base64_encode(
        reinterpret_cast<unsigned char*>(out.data()),
        out.size(),
        &size,
        reinterpret_cast<const unsigned char*>(bytes.data()),
        bytes.size()
      );
      out.resize(size);
      return out;
    }

    std::string DeviceDetails()
    {
      return ProtoWriter()
        .Bytes(1, kDeviceName)
        .Number(2, kSteamClient)
        .Number(3, kOsWindows10)
        .Number(4, kGamingDeviceStandardPc)
        .Text();
    }

    /**
     * Seconds between two questions, as Steam sends them: a float's bits.
     */
    std::chrono::milliseconds PauseOf(
      const std::uint64_t bits
    )
    {
      const auto narrow = static_cast<std::uint32_t>(bits);
      float seconds = 0.0F;
      std::memcpy(&seconds, &narrow, sizeof(seconds));
      // A NaN fails both comparisons and leaves the default.
      return seconds >= 1.0F && seconds <= 30.0F ? std::chrono::milliseconds(static_cast<int>(seconds * 1000.0F))
                                                 : std::chrono::milliseconds(5000);
    }
  } // namespace

  Failure FailureOf(
    const int result,
    const std::string& doing
  )
  {
    // EResult's numbers.
    Problem problem = Problem::kRefused;
    const char* text = "Steam refused";
    switch (result) {
    case 5:
      problem = Problem::kPassword;
      text = "the account's name or password is wrong";
      break;
    case 65:
    case 71:
    case 88:
      problem = Problem::kCode;
      text = "the Steam Guard code is wrong";
      break;
    case 25:
    case 84:
    case 87:
      problem = Problem::kTooMany;
      text = "too many tries; Steam wants a pause before the next one";
      break;
    case 9:
    case 27:
      problem = Problem::kExpired;
      text = "the sign-in ran out or was refused";
      break;
    case 3:
    case 16:
    case 20:
    case 48:
      problem = Problem::kNetwork;
      text = "Steam is not available now";
      break;
    default:
      break;
    }
    return {problem, doing + ": " + text + " (Steam's result " + std::to_string(result) + ")"};
  }

  std::expected<std::string, std::string> EncryptPassword(
    const std::string& password,
    const std::string& modulusHex,
    const std::string& exponentHex
  )
  {
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context random;
    mbedtls_rsa_context rsa;
    mbedtls_mpi modulus;
    mbedtls_mpi exponent;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&random);
    mbedtls_rsa_init(&rsa);
    mbedtls_mpi_init(&modulus);
    mbedtls_mpi_init(&exponent);
    std::string sealed;
    const int result = [&] {
      int step = mbedtls_ctr_drbg_seed(&random, mbedtls_entropy_func, &entropy, nullptr, 0);
      if (step == 0) {
        step = mbedtls_mpi_read_string(&modulus, 16, modulusHex.c_str());
      }
      if (step == 0) {
        step = mbedtls_mpi_read_string(&exponent, 16, exponentHex.c_str());
      }
      if (step == 0) {
        step = mbedtls_rsa_import(&rsa, &modulus, nullptr, nullptr, nullptr, &exponent);
      }
      if (step == 0) {
        step = mbedtls_rsa_complete(&rsa);
      }
      // Steam's keys have 2048 bits; a short one would give the password away.
      if (step == 0 && mbedtls_rsa_get_len(&rsa) < 256) {
        step = MBEDTLS_ERR_RSA_BAD_INPUT_DATA;
      }
      if (step == 0) {
        step = mbedtls_rsa_set_padding(&rsa, MBEDTLS_RSA_PKCS_V15, MBEDTLS_MD_NONE);
      }
      if (step == 0) {
        sealed.resize(mbedtls_rsa_get_len(&rsa));
        step = mbedtls_rsa_pkcs1_encrypt(
          &rsa,
          mbedtls_ctr_drbg_random,
          &random,
          password.size(),
          reinterpret_cast<const unsigned char*>(password.data()),
          reinterpret_cast<unsigned char*>(sealed.data())
        );
      }
      return step;
    }();
    mbedtls_mpi_free(&exponent);
    mbedtls_mpi_free(&modulus);
    mbedtls_rsa_free(&rsa);
    mbedtls_ctr_drbg_free(&random);
    mbedtls_entropy_free(&entropy);
    if (result != 0) {
      return std::unexpected("the password can't be encrypted (" + std::to_string(result) + ")");
    }
    return Base64(sealed);
  }

  SignIn::SignIn(
    std::string api
  )
    : mApi(std::move(api))
  {}

  std::expected<std::string, Failure> SignIn::Service(
    const char* const method,
    const bool get,
    const std::string& message,
    const std::string& doing
  )
  {
    const std::string argument = "input_protobuf_encoded=" + scfa::online::UrlEncode(Base64(message));
    platform::http::Call call;
    call.url = mApi + "/IAuthenticationService/" + method + "/v1/";
    call.userAgent = kSteamUserAgent;
    call.idleTimeoutMs = 20000;
    call.followRedirects = false;
    if (get) {
      call.url += "?" + argument;
    } else {
      call.method = "POST";
      call.headers = "Content-Type: application/x-www-form-urlencoded\r\n";
      call.body = argument;
    }
    platform::http::Stream stream;
    const auto status = stream.Open(call);
    if (!status) {
      return std::unexpected(Failure{Problem::kNetwork, doing + ": " + status.error()});
    }
    std::string answer;
    for (;;) {
      auto more = stream.Read();
      if (!more) {
        return std::unexpected(Failure{Problem::kNetwork, doing + ": " + more.error()});
      }
      if (more->empty()) {
        break;
      }
      answer += *more;
      if (answer.size() > kMostAnswer) {
        return std::unexpected(Failure{Problem::kMalformed, doing + ": Steam's answer is too long"});
      }
    }
    if (*status == 429) {
      return std::unexpected(FailureOf(84, doing));
    }
    if (*status != 200) {
      return std::unexpected(
        Failure{Problem::kNetwork, doing + ": Steam answered with HTTP status " + std::to_string(*status)}
      );
    }
    if (const int result = std::atoi(stream.Header("X-eresult").c_str()); result != 1) {
      return std::unexpected(FailureOf(result, doing));
    }
    return answer;
  }

  void SignIn::ReadGuard(
    const std::string_view message
  )
  {
    std::uint64_t kind = 0;
    std::string_view hint;
    ProtoReader reader(message);
    ProtoField field;
    while (reader.Next(field)) {
      if (field.field == 1) {
        kind = field.number;
      } else if (field.field == 2) {
        hint = field.bytes;
      }
    }
    mAppCode = mAppCode || kind == kAppCode;
    mMailCode = mMailCode || kind == kMailCode;
    mApproval = mApproval || kind == kAppApproval;
    mMailApproval = mMailApproval || kind == kMailApproval;
    if (!hint.empty() && (kind == kMailCode || kind == kMailApproval || mGuardHint.empty())) {
      mGuardHint.assign(hint);
    }
  }

  std::expected<void, Failure> SignIn::StartQr()
  {
    const std::string message =
      ProtoWriter().Bytes(1, kDeviceName).Number(2, kSteamClient).Bytes(3, DeviceDetails()).Bytes(4, "Client").Text();
    const auto answer = Service("BeginAuthSessionViaQR", false, message, "asking Steam for a QR code");
    if (!answer) {
      return std::unexpected(answer.error());
    }
    ProtoReader reader(*answer);
    ProtoField field;
    while (reader.Next(field)) {
      switch (field.field) {
      case 1:
        mClient = field.number;
        break;
      case 2:
        mQrLink = field.bytes;
        break;
      case 3:
        mRequest = field.bytes;
        break;
      case 4:
        mPause = PauseOf(field.number);
        break;
      default:
        break;
      }
    }
    if (reader.Broken() || mClient == 0 || mRequest.empty() || !mQrLink.starts_with("https://")) {
      return std::unexpected(Failure{Problem::kMalformed, "Steam sent no QR code"});
    }
    return {};
  }

  std::expected<void, Failure> SignIn::StartPassword(
    const std::string& name,
    const std::string& password
  )
  {
    const auto keyAnswer = Service(
      "GetPasswordRSAPublicKey", true, ProtoWriter().Bytes(1, name).Text(), "asking Steam for the account's key"
    );
    if (!keyAnswer) {
      return std::unexpected(keyAnswer.error());
    }
    std::string modulus;
    std::string exponent;
    std::uint64_t made = 0;
    ProtoField field;
    ProtoReader key(*keyAnswer);
    while (key.Next(field)) {
      switch (field.field) {
      case 1:
        modulus = field.bytes;
        break;
      case 2:
        exponent = field.bytes;
        break;
      case 3:
        made = field.number;
        break;
      default:
        break;
      }
    }
    const auto sealed = EncryptPassword(password, modulus, exponent);
    if (!sealed) {
      return std::unexpected(Failure{Problem::kMalformed, sealed.error()});
    }
    // Field 7 (persistence) at 0: the sign-in is for this download, not one to keep.
    // Field 12 (qos_level) at 2: Steam's protobuf default.
    const std::string message = ProtoWriter()
                                  .Bytes(1, kDeviceName)
                                  .Bytes(2, name)
                                  .Bytes(3, *sealed)
                                  .Number(4, made)
                                  .Number(6, kSteamClient)
                                  .Number(7, 0)
                                  .Bytes(8, "Client")
                                  .Bytes(9, DeviceDetails())
                                  .Number(12, kDefaultQosLevel)
                                  .Text();
    const auto answer = Service("BeginAuthSessionViaCredentials", false, message, "signing in to Steam");
    if (!answer) {
      return std::unexpected(answer.error());
    }
    std::string extendedError;
    ProtoReader reader(*answer);
    while (reader.Next(field)) {
      switch (field.field) {
      case 1:
        mClient = field.number;
        break;
      case 2:
        mRequest = field.bytes;
        break;
      case 3:
        mPause = PauseOf(field.number);
        break;
      case 4:
        ReadGuard(field.bytes);
        break;
      case 5:
        mSteamId = field.number;
        break;
      case 8:
        extendedError = field.bytes;
        break;
      default:
        break;
      }
    }
    if (reader.Broken() || mClient == 0 || mRequest.empty()) {
      return std::unexpected(
        Failure{
          Problem::kMalformed,
          extendedError.empty() ? std::string("Steam sent no sign-in") : "Steam sent no sign-in: " + extendedError
        }
      );
    }
    return {};
  }

  std::expected<void, Failure> SignIn::GiveCode(
    const std::string& code
  )
  {
    std::string clean;
    for (const char c : code) {
      if (c != ' ' && c != '\r' && c != '\n' && c != '\t') {
        clean.push_back(c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c);
      }
    }
    const std::string message = ProtoWriter()
                                  .Number(1, mClient)
                                  .Fixed64(2, mSteamId)
                                  .Bytes(3, clean)
                                  .Number(4, mAppCode ? kAppCode : kMailCode)
                                  .Text();
    const auto answer = Service("UpdateAuthSessionWithSteamGuardCode", false, message, "giving Steam the code");
    if (!answer) {
      return std::unexpected(answer.error());
    }
    return {};
  }

  std::expected<std::optional<Account>, Failure> SignIn::Ask()
  {
    const auto answer = Service(
      "PollAuthSessionStatus",
      false,
      ProtoWriter().Number(1, mClient).Bytes(2, mRequest).Text(),
      "waiting for the sign-in"
    );
    if (!answer) {
      return std::unexpected(answer.error());
    }
    Account account;
    ProtoReader reader(*answer);
    ProtoField field;
    while (reader.Next(field)) {
      switch (field.field) {
      case 1:
        mClient = field.number;
        break;
      case 2:
        if (field.bytes.starts_with("https://")) {
          mQrLink = field.bytes;
        }
        break;
      case 3:
        account.token = field.bytes;
        break;
      case 5:
        mHadInteraction = mHadInteraction || field.number != 0;
        break;
      case 6:
        account.name = field.bytes;
        break;
      default:
        break;
      }
    }
    if (reader.Broken()) {
      return std::unexpected(Failure{Problem::kMalformed, "waiting for the sign-in: Steam's answer can't be read"});
    }
    if (account.token.empty() || account.name.empty()) {
      return std::nullopt;
    }
    return account;
  }
} // namespace scfa::steam
