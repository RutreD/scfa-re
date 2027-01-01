// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Added in our engine implementation: libscfa_import.so, the Android app's import of Forged Alliance's files from an
// archive (GameFiles.unpack): libarchive (cmake/deps/libarchive) reads the zip, rar, 7z or tar the player chose, and
// UnpackFa (update/FaArchive.h) takes the game's folders from it. A library of its own, so the setup page doesn't
// load the game's.

#include <jni.h>

#include <archive.h>
#include <archive_entry.h>

#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

#include "update/FaArchive.h"
#include "update/Utf8Path.h"

namespace
{
  using scfa::update::FaUnpack;

  /**
   * GameFiles.java's UNPACK_ numbers.
   */
  static_assert(
    static_cast<int>(FaUnpack::End::kDone) == 0 && static_cast<int>(FaUnpack::End::kNotFa) == 1 &&
    static_cast<int>(FaUnpack::End::kEncrypted) == 2 && static_cast<int>(FaUnpack::End::kNoRoom) == 3 &&
    static_cast<int>(FaUnpack::End::kFailed) == 4 && static_cast<int>(FaUnpack::End::kStopped) == 5
  );

  /**
   * An archive open on a file descriptor the app keeps, read by libarchive.
   */
  class LibarchiveEntries final : public scfa::update::ArchiveEntries
  {
  public:
    explicit LibarchiveEntries(
      const int fd
    )
      : mArchive(archive_read_new())
    {
      if (mArchive == nullptr) {
        mOpenError = "memory is out";
        return;
      }
      // zip (Zip64 too: its central directory is read when the file can seek), rar (RAR 4 and 5), 7z and tar, the last
      // also gzip- or xz-compressed.
      archive_read_support_format_zip(mArchive);
      archive_read_support_format_rar(mArchive);
      archive_read_support_format_rar5(mArchive);
      archive_read_support_format_7zip(mArchive);
      archive_read_support_format_tar(mArchive);
      archive_read_support_filter_gzip(mArchive);
      archive_read_support_filter_xz(mArchive);
      if (archive_read_open_fd(mArchive, fd, 1 << 20) != ARCHIVE_OK) { // leaves `fd` open when it's done
        mOpenError = Error();
      }
    }

    ~LibarchiveEntries() override
    {
      archive_read_free(mArchive);
    }

    LibarchiveEntries(const LibarchiveEntries&) = delete;
    LibarchiveEntries& operator=(const LibarchiveEntries&) = delete;

    /**
     * The archive's bytes read so far.
     */
    [[nodiscard]] std::int64_t BytesRead() const
    {
      return mOpenError.empty() ? archive_filter_bytes(mArchive, -1) : 0;
    }

    std::expected<std::optional<Entry>, Failure> Next() override
    {
      if (!mOpenError.empty()) {
        return std::unexpected(Failed(mOpenError));
      }
      archive_entry* entry = nullptr;
      const int status = archive_read_next_header(mArchive, &entry);
      if (status == ARCHIVE_EOF) {
        return std::nullopt;
      }
      if (status < ARCHIVE_WARN) { // a warning leaves the entry readable
        return std::unexpected(Failed(Error()));
      }
      // UTF-8 when the archive says what its names are in; else its bytes, as an old zip of Windows' names has them.
      const char* path = archive_entry_pathname_utf8(entry);
      if (path == nullptr) {
        path = archive_entry_pathname(entry);
      }
      if (path == nullptr) { // a name it couldn't convert: a file of the game's might go missing unseen
        return std::unexpected(
          Failure{.reason = "a name in the archive can't be read: " + Error(), .encrypted = false}
        );
      }
      mNamed = true;
      Entry next;
      next.path = path;
      if (archive_entry_size_is_set(entry) != 0) {
        next.size = static_cast<std::uint64_t>(archive_entry_size(entry));
      }
      next.file = archive_entry_filetype(entry) == AE_IFREG && archive_entry_hardlink(entry) == nullptr;
      next.encrypted = archive_entry_is_data_encrypted(entry) != 0;
      return next;
    }

    std::expected<std::size_t, std::string> Read(
      const std::span<char> buffer
    ) override
    {
      const la_ssize_t read = archive_read_data(mArchive, buffer.data(), buffer.size());
      if (read < 0) {
        return std::unexpected(Error());
      }
      return static_cast<std::size_t>(read);
    }

  private:
    [[nodiscard]] std::string Error() const
    {
      const char* const text = archive_error_string(mArchive);
      return text != nullptr ? text : "the archive can't be read";
    }

    /**
     * For a password when the reader saw encryption before any entry came: a 7z's or a RAR's encrypted names.
     */
    [[nodiscard]] Failure Failed(
      std::string reason
    ) const
    {
      return {.reason = std::move(reason), .encrypted = !mNamed && archive_read_has_encrypted_entries(mArchive) > 0};
    }

    archive* mArchive;
    std::string mOpenError;
    bool mNamed = false; ///< an entry has come
  };

  /**
   * Text for Java as bytes, which GameFiles decodes: an archive's name needn't be the modified UTF-8 JNI takes.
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
} // namespace

/**
 * GameFiles.unpackArchive: Forged Alliance's folders from the archive open on `fd` into the folder `part`, with `kept`
 * bytes of the device's room left free.
 */
extern "C" JNIEXPORT jobject JNICALL Java_dev_draiget_scfare_GameFiles_unpackArchive(
  JNIEnv* const env,
  jclass /*type*/,
  const jint fd,
  const jstring part,
  const jlong kept,
  const jobject watch
)
{
  const jclass unpackedType = env->FindClass("dev/draiget/scfare/GameFiles$Unpacked");
  if (unpackedType == nullptr) {
    return nullptr;
  }
  const jmethodID make = env->GetMethodID(unpackedType, "<init>", "(I[BJ[B)V");
  const jmethodID unpacked = env->GetMethodID(env->GetObjectClass(watch), "unpacked", "(J)Z");
  const char* const partText = make != nullptr && unpacked != nullptr ? env->GetStringUTFChars(part, nullptr) : nullptr;
  if (partText == nullptr) {
    return nullptr;
  }
  const std::filesystem::path folder = moho::PathFromUtf8(partText);
  env->ReleaseStringUTFChars(part, partText);

  FaUnpack result;
  try {
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error) {
      result.reason = "can't make " + moho::PathToUtf8(folder) + ": " + error.message();
    } else {
      LibarchiveEntries entries(fd);
      const scfa::update::FaUnpackHooks hooks{
        .goOn =
          [&] {
        const jboolean goOn = env->CallBooleanMethod(watch, unpacked, static_cast<jlong>(entries.BytesRead()));
        if (env->ExceptionCheck()) {
          env->ExceptionDescribe(); // to the log, and cleared: the unpacking stops and says so
          return false;
        }
        return goOn == JNI_TRUE;
      },
        .room = [&] {
        std::error_code spaceError;
        const std::filesystem::space_info space = std::filesystem::space(folder, spaceError);
        const auto keep = static_cast<std::uint64_t>(kept);
        return spaceError || space.available < keep ? std::uint64_t{0} : space.available - keep;
      },
      };
      result = scfa::update::UnpackFa(entries, folder, hooks);
    }
  } catch (const std::exception& e) {
    result = FaUnpack{}; // failed, for `reason`
    result.reason = e.what();
  }

  const jbyteArray folderBytes = Bytes(env, moho::PathToUtf8(result.folder));
  const jbyteArray reasonBytes = Bytes(env, result.reason);
  if (folderBytes == nullptr || reasonBytes == nullptr) {
    return nullptr;
  }
  return env->NewObject(
    unpackedType, make, static_cast<jint>(result.end), folderBytes, static_cast<jlong>(result.bytes), reasonBytes
  );
}
