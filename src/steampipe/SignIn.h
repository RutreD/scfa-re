// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1355): signing in to Steam, for the download of Forged Alliance's files.
// The player approves a QR code in Steam's phone app, so this program never sees the password; or, without that app,
// gives the account's name, password and Steam Guard code. The password leaves the computer only encrypted with the key
// Steam gives for the account. Neither it nor the sign-in is written to disk.

#include <chrono>
#include <expected>
#include <optional>
#include <string>

#include "steampipe/Failure.h"

namespace scfa::steam
{
  /**
   * A sign-in Steam approved: what a connection is opened with (Session.h).
   */
  struct Account
  {
    std::string name;
    std::string token;
  };

  /**
   * One sign-in, from its start to the approval. Its calls wait for Steam's answer, so they go on a worker thread.
   */
  class SignIn
  {
  public:
    /**
     * `api`: where Steam's web API answers; tests give their own.
     */
    explicit SignIn(std::string api = "https://api.steampowered.com");

    /**
     * Starts a sign-in by QR code; QrLink then holds what the code says.
     */
    [[nodiscard]] std::expected<void, Failure> StartQr();
    /**
     * Starts one by name and password.
     */
    [[nodiscard]] std::expected<void, Failure> StartPassword(const std::string& name, const std::string& password);

    /**
     * The link in the QR code. It changes while a sign-in waits, so it is shown again when it does.
     */
    [[nodiscard]] const std::string& QrLink() const
    {
      return mQrLink;
    }

    /**
     * Whether Steam takes a code: from its phone app, or the one it sent by e-mail.
     */
    [[nodiscard]] bool WantsCode() const
    {
      return mAppCode || mMailCode;
    }
    /**
     * Whether that code comes by e-mail.
     */
    [[nodiscard]] bool CodeByMail() const
    {
      return mMailCode && !mAppCode;
    }
    /**
     * Whether the player can approve the sign-in in Steam's phone app instead of typing a code.
     */
    [[nodiscard]] bool WantsApproval() const
    {
      return mApproval;
    }
    /**
     * Whether Steam also accepts confirming the sign-in by e-mail link.
     */
    [[nodiscard]] bool MailApproval() const
    {
      return mMailApproval;
    }
    /**
     * Steam's hint for the confirmation (such as the masked e-mail domain), when Steam sent one.
     */
    [[nodiscard]] const std::string& GuardHint() const
    {
      return mGuardHint;
    }
    /**
     * Whether the last Ask saw the player interact with the sign-in on another device (such as scanning the QR).
     */
    [[nodiscard]] bool HadRemoteInteraction() const
    {
      return mHadInteraction;
    }

    /**
     * Gives Steam the code; Problem::kCode when it is wrong, and another one can be tried.
     */
    [[nodiscard]] std::expected<void, Failure> GiveCode(const std::string& code);

    /**
     * Asks Steam once: the account when the sign-in is approved, nothing while it waits.
     */
    [[nodiscard]] std::expected<std::optional<Account>, Failure> Ask();
    /**
     * How long to wait between two Asks.
     */
    [[nodiscard]] std::chrono::milliseconds Pause() const
    {
      return mPause;
    }

  private:
    [[nodiscard]] std::expected<std::string, Failure>
    Service(const char* method, bool get, const std::string& message, const std::string& doing);
    void ReadGuard(std::string_view message);

    std::string mApi;
    std::string mQrLink;
    std::string mRequest;
    std::string mGuardHint;
    std::uint64_t mClient = 0;
    std::uint64_t mSteamId = 0;
    std::chrono::milliseconds mPause{5000};
    bool mAppCode = false;
    bool mMailCode = false;
    bool mApproval = false;
    bool mMailApproval = false;
    bool mHadInteraction = false;
  };

  /**
   * `password` encrypted with an RSA key given in hex, in base64, as Steam wants it.
   */
  [[nodiscard]] std::expected<std::string, std::string>
  EncryptPassword(const std::string& password, const std::string& modulusHex, const std::string& exponentHex);
} // namespace scfa::steam
