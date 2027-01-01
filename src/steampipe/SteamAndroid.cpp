// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Added in our engine implementation (issue #1355): the Android app's way to Forged Alliance's files on Steam
// (SteamDownload.java), in libscfa_import.so beside the import from an archive (update/FaArchiveAndroid.cpp).

#include <jni.h>

#include <atomic>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#include "mbedtls/platform_util.h"
#include "steampipe/Game.h"
#include "steampipe/Session.h"
#include "steampipe/SignIn.h"
#include "update/Utf8Path.h"

namespace
{
  using scfa::steam::Failure;
  using scfa::steam::Problem;

  /**
   * The order of SteamDownload.java's Problem, which gets the number.
   */
  static_assert(
    static_cast<int>(Problem::kNetwork) == 0 && static_cast<int>(Problem::kPassword) == 1 &&
    static_cast<int>(Problem::kCode) == 2 && static_cast<int>(Problem::kTooMany) == 3 &&
    static_cast<int>(Problem::kExpired) == 4 && static_cast<int>(Problem::kNotOwned) == 5 &&
    static_cast<int>(Problem::kNoRoom) == 6 && static_cast<int>(Problem::kDisk) == 7 &&
    static_cast<int>(Problem::kStopped) == 8 && static_cast<int>(Problem::kRefused) == 9 &&
    static_cast<int>(Problem::kMalformed) == 10
  );
  /**
   * SteamDownload.java's DONE and WAITING, beside the problems' numbers, and its GUARD_ bits.
   */
  constexpr jint kDone = -1;
  constexpr jint kWaiting = -2;
  constexpr jint kGuardCode = 1;
  constexpr jint kGuardMail = 2;
  constexpr jint kGuardApproval = 4;
  constexpr jint kGuardMailApproval = 8;

  /**
   * Overwrites a secret's bytes before they are given back.
   */
  void Wipe(
    std::string& secret
  )
  {
    mbedtls_platform_zeroize(secret.data(), secret.size());
    secret.clear();
  }

  /**
   * What one SteamDownload.java holds. One thread calls everything but Stop.
   */
  struct Download
  {
    std::optional<scfa::steam::SignIn> signIn;
    std::optional<scfa::steam::Account> account;
    scfa::steam::Plan plan;
    std::string plannedLanguage; ///< language `plan` was built for; empty until planned
    std::string detail;          ///< why the last call failed, in English
    std::atomic<bool> stop = false;
    std::mutex lock;
    scfa::steam::Session* session = nullptr; ///< while MakePlan talks to Steam; under `lock`

    Download() = default;
    Download(const Download&) = delete;
    Download& operator=(const Download&) = delete;
    ~Download()
    {
      ForgetAccount();
    }

    void ForgetAccount()
    {
      if (account) {
        Wipe(account->token);
        Wipe(account->name);
        account.reset();
      }
    }

    /**
     * From any thread: ends what goes on, and what would begin after.
     */
    void Stop()
    {
      stop = true;
      const std::lock_guard<std::mutex> held(lock);
      if (session != nullptr) {
        session->Close();
      }
    }
  };

  /**
   * A connection that Stop can close for as long as it lives.
   */
  class StoppableSession
  {
  public:
    explicit StoppableSession(
      Download& download
    )
      : mDownload(download)
    {
      const std::lock_guard<std::mutex> held(mDownload.lock);
      mDownload.session = &mSession;
    }
    ~StoppableSession()
    {
      const std::lock_guard<std::mutex> held(mDownload.lock);
      mDownload.session = nullptr;
    }
    StoppableSession(const StoppableSession&) = delete;
    StoppableSession& operator=(const StoppableSession&) = delete;

    [[nodiscard]] scfa::steam::Session& Get()
    {
      return mSession;
    }

  private:
    Download& mDownload;
    scfa::steam::Session mSession;
  };

  [[nodiscard]] Download& Of(
    const jlong handle
  )
  {
    return *reinterpret_cast<Download*>(static_cast<std::intptr_t>(handle));
  }

  /**
   * The number Java gets for how `call` ended; no exception leaves for Java.
   */
  template <typename Call>
  [[nodiscard]] jint Answer(
    Download& download,
    const Call& call
  )
  {
    Failure failure;
    try {
      const std::expected<jint, Failure> answer = call();
      if (answer) {
        return *answer;
      }
      failure = answer.error();
    } catch (const std::exception& e) {
      failure = {Problem::kMalformed, e.what()};
    }
    download.detail = failure.detail;
    // A connection that Stop closed fails as one that broke off does.
    return static_cast<jint>(download.stop.load() ? Problem::kStopped : failure.problem);
  }

  [[nodiscard]] std::expected<jint, Failure> DoneOr(
    const std::expected<void, Failure>& result
  )
  {
    if (!result) {
      return std::unexpected(result.error());
    }
    return kDone;
  }

  /**
   * Text for Java as bytes, which it decodes: an error's text needn't be the modified UTF-8 JNI's strings take.
   */
  [[nodiscard]] jbyteArray Bytes(
    JNIEnv* const env,
    const std::string_view text
  )
  {
    const jbyteArray bytes = env->NewByteArray(static_cast<jsize>(text.size()));
    if (bytes != nullptr) {
      env->SetByteArrayRegion(bytes, 0, static_cast<jsize>(text.size()), reinterpret_cast<const jbyte*>(text.data()));
    }
    return bytes;
  }

  [[nodiscard]] std::string Text(
    JNIEnv* const env,
    const jbyteArray bytes
  )
  {
    std::string text(static_cast<std::size_t>(env->GetArrayLength(bytes)), '\0');
    env->GetByteArrayRegion(bytes, 0, static_cast<jsize>(text.size()), reinterpret_cast<jbyte*>(text.data()));
    return text;
  }

  [[nodiscard]] std::expected<jint, Failure> MakePlan(
    Download& download,
    const std::string& language
  )
  {
    const auto stopped = [] {
      return std::unexpected(Failure{Problem::kStopped, "stopped"});
    };
    if (download.stop) {
      return stopped();
    }
    if (!download.plan.files.empty() && download.plannedLanguage == language) {
      return kDone;
    }
    if (!download.account) {
      return std::unexpected(Failure{Problem::kExpired, "nobody is signed in"});
    }
    StoppableSession held(download);
    scfa::steam::Session& session = held.Get();
    if (download.stop) {
      return stopped();
    }
    if (const auto connected = session.Connect(); !connected) {
      return std::unexpected(connected.error());
    }
    if (download.stop) {
      return stopped();
    }
    if (const auto signedIn = session.LogOn(&*download.account); !signedIn) {
      return std::unexpected(signedIn.error());
    }
    const scfa::steam::Choice choice{
      .language = language, .folders = {"gamedata", "fonts", "sounds", "movies", "maps"}
    };
    auto plan = scfa::steam::PlanGame(session, scfa::steam::kForgedAlliance, choice, &download.stop);
    session.Close();
    if (!plan) {
      return std::unexpected(plan.error());
    }
    download.plan = std::move(*plan);
    download.plannedLanguage = language;
    return kDone;
  }

  /**
   * Removes the files an earlier try brought that the plan lacks: half of another language's, for one.
   */
  void RemoveOthers(
    const scfa::steam::Plan& plan,
    const std::filesystem::path& folder
  )
  {
    std::unordered_set<std::string> wanted;
    for (const scfa::steam::PlannedFile& planned : plan.files) {
      wanted.insert(planned.file.path);
    }
    std::vector<std::filesystem::path> others;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(folder)) {
      const std::string path = moho::PathToUtf8(entry.path().lexically_relative(folder));
      // GameFiles.java's own note at the top says what the folder was filled from.
      if (entry.is_regular_file() && !path.starts_with('.') && !wanted.contains(path)) {
        others.push_back(entry.path());
      }
    }
    for (const std::filesystem::path& other : others) {
      std::filesystem::remove(other);
    }
  }
} // namespace

/**
 * SteamDownload.make: what the other calls' `handle` names, until `free`.
 */
extern "C" JNIEXPORT jlong JNICALL Java_dev_draiget_scfare_SteamDownload_make(
  JNIEnv* /*env*/,
  jclass /*type*/
)
{
  return static_cast<jlong>(reinterpret_cast<std::intptr_t>(new Download));
}

extern "C" JNIEXPORT void JNICALL Java_dev_draiget_scfare_SteamDownload_free(
  JNIEnv* /*env*/,
  jclass /*type*/,
  const jlong handle
)
{
  delete &Of(handle);
}

/**
 * SteamDownload.halt, the one call for any thread.
 */
extern "C" JNIEXPORT void JNICALL Java_dev_draiget_scfare_SteamDownload_halt(
  JNIEnv* /*env*/,
  jclass /*type*/,
  const jlong handle
)
{
  Of(handle).Stop();
}

/**
 * SteamDownload.resume: clears a previous halt before starting another download or verification on this session.
 */
extern "C" JNIEXPORT void JNICALL Java_dev_draiget_scfare_SteamDownload_resume(
  JNIEnv* /*env*/,
  jclass /*type*/,
  const jlong handle
)
{
  Of(handle).stop = false;
}

/**
 * SteamDownload.whyFailed: the last failure in English, for the log.
 */
extern "C" JNIEXPORT jbyteArray JNICALL Java_dev_draiget_scfare_SteamDownload_whyFailed(
  JNIEnv* const env,
  jclass /*type*/,
  const jlong handle
)
{
  return Bytes(env, Of(handle).detail);
}

/**
 * SteamDownload.beginQr: a new sign-in by QR code.
 */
extern "C" JNIEXPORT jint JNICALL Java_dev_draiget_scfare_SteamDownload_beginQr(
  JNIEnv* /*env*/,
  jclass /*type*/,
  const jlong handle
)
{
  Download& download = Of(handle);
  return Answer(download, [&download] {
    return DoneOr(download.signIn.emplace().StartQr());
  });
}

/**
 * SteamDownload.beginPassword: a new sign-in by the account's name and password, both UTF-8.
 */
extern "C" JNIEXPORT jint JNICALL Java_dev_draiget_scfare_SteamDownload_beginPassword(
  JNIEnv* const env,
  jclass /*type*/,
  const jlong handle,
  const jbyteArray name,
  const jbyteArray password
)
{
  Download& download = Of(handle);
  std::string secret;
  const jint answer = Answer(download, [&] {
    secret = Text(env, password);
    return DoneOr(download.signIn.emplace().StartPassword(Text(env, name), secret));
  });
  Wipe(secret);
  return answer;
}

/**
 * SteamDownload.sendCode: the Steam Guard code of the sign-in that waits.
 */
extern "C" JNIEXPORT jint JNICALL Java_dev_draiget_scfare_SteamDownload_sendCode(
  JNIEnv* const env,
  jclass /*type*/,
  const jlong handle,
  const jbyteArray code
)
{
  Download& download = Of(handle);
  return Answer(download, [&]() -> std::expected<jint, Failure> {
    if (!download.signIn) {
      return std::unexpected(Failure{Problem::kExpired, "no sign-in waits"});
    }
    return DoneOr(download.signIn->GiveCode(Text(env, code)));
  });
}

/**
 * SteamDownload.askOnce: DONE once Steam approved the sign-in, WAITING until then.
 */
extern "C" JNIEXPORT jint JNICALL Java_dev_draiget_scfare_SteamDownload_askOnce(
  JNIEnv* /*env*/,
  jclass /*type*/,
  const jlong handle
)
{
  Download& download = Of(handle);
  return Answer(download, [&]() -> std::expected<jint, Failure> {
    if (!download.signIn) {
      return std::unexpected(Failure{Problem::kExpired, "no sign-in waits"});
    }
    auto account = download.signIn->Ask();
    if (!account) {
      return std::unexpected(account.error());
    }
    if (!*account) {
      return kWaiting;
    }
    download.account = std::move(**account);
    download.signIn.reset();
    return kDone;
  });
}

/**
 * SteamDownload.link: what the QR code says now.
 */
extern "C" JNIEXPORT jbyteArray JNICALL Java_dev_draiget_scfare_SteamDownload_link(
  JNIEnv* const env,
  jclass /*type*/,
  const jlong handle
)
{
  const Download& download = Of(handle);
  return Bytes(env, download.signIn ? std::string_view(download.signIn->QrLink()) : std::string_view());
}

/**
 * SteamDownload.guards: how Steam wants the sign-in confirmed, the GUARD_ bits.
 */
extern "C" JNIEXPORT jint JNICALL Java_dev_draiget_scfare_SteamDownload_guards(
  JNIEnv* /*env*/,
  jclass /*type*/,
  const jlong handle
)
{
  const Download& download = Of(handle);
  if (!download.signIn) {
    return 0;
  }
  return (download.signIn->WantsCode() ? kGuardCode : 0) | (download.signIn->CodeByMail() ? kGuardMail : 0) |
    (download.signIn->WantsApproval() ? kGuardApproval : 0) |
    (download.signIn->MailApproval() ? kGuardMailApproval : 0);
}

/**
 * SteamDownload.guardHint: Steam's hint for the confirmation (such as the masked e-mail domain), UTF-8.
 */
extern "C" JNIEXPORT jbyteArray JNICALL Java_dev_draiget_scfare_SteamDownload_guardHint(
  JNIEnv* const env,
  jclass /*type*/,
  const jlong handle
)
{
  const Download& download = Of(handle);
  return Bytes(env, download.signIn ? std::string_view(download.signIn->GuardHint()) : std::string_view());
}

/**
 * SteamDownload.hadInteraction: whether Steam saw the player scan the QR or interact on another device.
 */
extern "C" JNIEXPORT jboolean JNICALL Java_dev_draiget_scfare_SteamDownload_hadInteraction(
  JNIEnv* /*env*/,
  jclass /*type*/,
  const jlong handle
)
{
  const Download& download = Of(handle);
  return download.signIn && download.signIn->HadRemoteInteraction() ? JNI_TRUE : JNI_FALSE;
}

/**
 * SteamDownload.pause: the milliseconds to leave between two questions.
 */
extern "C" JNIEXPORT jlong JNICALL Java_dev_draiget_scfare_SteamDownload_pause(
  JNIEnv* /*env*/,
  jclass /*type*/,
  const jlong handle
)
{
  const Download& download = Of(handle);
  return download.signIn ? static_cast<jlong>(download.signIn->Pause().count()) : 0;
}

/**
 * SteamDownload.accountName: the signed-in account's name, UTF-8 (empty before sign-in).
 */
extern "C" JNIEXPORT jbyteArray JNICALL Java_dev_draiget_scfare_SteamDownload_accountName(
  JNIEnv* const env,
  jclass /*type*/,
  const jlong handle
)
{
  const Download& download = Of(handle);
  return Bytes(env, download.account ? std::string_view(download.account->name) : std::string_view());
}

/**
 * SteamDownload.makePlan: what to download, with `language` (Steam's name of it, ASCII) beside English.
 */
extern "C" JNIEXPORT jint JNICALL Java_dev_draiget_scfare_SteamDownload_makePlan(
  JNIEnv* const env,
  jclass /*type*/,
  const jlong handle,
  const jbyteArray language
)
{
  Download& download = Of(handle);
  return Answer(download, [&] {
    return MakePlan(download, Text(env, language));
  });
}

/**
 * SteamDownload.planned: the bytes of all files in the plan.
 */
extern "C" JNIEXPORT jlong JNICALL Java_dev_draiget_scfare_SteamDownload_planned(
  JNIEnv* /*env*/,
  jclass /*type*/,
  const jlong handle
)
{
  return static_cast<jlong>(Of(handle).plan.size);
}

/**
 * SteamDownload.fetch: the plan's files into `folder`, removing extra files only when `removeOthers` is true.
 */
extern "C" JNIEXPORT jint JNICALL Java_dev_draiget_scfare_SteamDownload_fetch(
  JNIEnv* const env,
  jclass /*type*/,
  const jlong handle,
  const jbyteArray part,
  const jlong kept,
  const jobject watch,
  const jboolean removeOthers
)
{
  Download& download = Of(handle);
  const jmethodID fetched = env->GetMethodID(env->GetObjectClass(watch), "fetched", "(JJZ)Z");
  if (fetched == nullptr) {
    return static_cast<jint>(Problem::kMalformed); // Java throws what GetMethodID left
  }
  return Answer(download, [&]() -> std::expected<jint, Failure> {
    const std::filesystem::path folder = moho::PathFromUtf8(Text(env, part));
    std::atomic<bool> stop = false;
    scfa::steam::Watch how;
    how.stop = &stop;
    how.keepFree = static_cast<std::uint64_t>(kept);
    how.progress = [&](const scfa::steam::Progress& progress) {
      if (stop) {
        return; // told already; what is under way ends
      }
      const jboolean goOn = env->CallBooleanMethod(
        watch,
        fetched,
        static_cast<jlong>(progress.done),
        static_cast<jlong>(progress.total),
        static_cast<jboolean>(progress.checking)
      );
      if (env->ExceptionCheck()) {
        env->ExceptionDescribe(); // to the log, and cleared: the download stops and says so
        env->ExceptionClear();
        stop = true;
      } else if (goOn != JNI_TRUE || download.stop) {
        stop = true;
      }
    };
    if (const auto done = scfa::steam::DownloadGame(download.plan, folder, how); !done) {
      return std::unexpected(done.error());
    }
    if (removeOthers == JNI_TRUE) {
      RemoveOthers(download.plan, folder);
    }
    return kDone;
  });
}
