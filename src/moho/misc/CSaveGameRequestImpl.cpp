// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/misc/CSaveGameRequestImpl.h"
#include "moho/misc/FileWriteExact.h"
#include "moho/sim/CVFSImpl.h"

#include <Windows.h>

#include <algorithm>
#include <string>
#include <array>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <new>
#include <cstdio>

#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/containers/Vector.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/serialization/SaveGameFileHeader.h"
#include "moho/serialization/SSavedGameHeader.h"

/**
 * Initializes one save-request base interface object.
 */
moho::ISaveRequest::ISaveRequest() = default;

namespace
{
  using SaveGameFileHeader = moho::SSaveGameFileHeader;

  constexpr std::size_t kUtf16HeaderTextCopyLimit = 2047;

  /**
   * UTF-16 code units of a wide string: the units themselves where wchar_t is UTF-16
   * (Windows), surrogate pairs for code points past U+FFFF where it is UTF-32 (plan WPL.6, C4).
   */
  [[nodiscard]] std::u16string WideToUtf16(
    const std::wstring& source
  )
  {
    std::u16string out;
    out.reserve(source.size());
    for (const wchar_t unit : source) {
      const auto codePoint = static_cast<std::uint32_t>(unit);
      if constexpr (sizeof(wchar_t) == 2) {
        out.push_back(static_cast<char16_t>(codePoint));
      } else if (codePoint >= 0x10000u && codePoint <= 0x10FFFFu) {
        out.push_back(static_cast<char16_t>(0xD800u + ((codePoint - 0x10000u) >> 10)));
        out.push_back(static_cast<char16_t>(0xDC00u + ((codePoint - 0x10000u) & 0x3FFu)));
      } else {
        out.push_back(static_cast<char16_t>(codePoint));
      }
    }
    return out;
  }

  template <std::size_t N>
  void CopyWideStringTruncated(
    char16_t (&outBuffer)[N],
    const std::wstring& wideSource
  )
  {
    const std::u16string source = WideToUtf16(wideSource);
    const std::size_t maxCopy = (std::min)(N - 1, kUtf16HeaderTextCopyLimit);
    const std::size_t charCount = (std::min)(source.size(), maxCopy);
    std::fill(std::begin(outBuffer), std::end(outBuffer), u'\0');
    if (charCount != 0) {
      std::copy_n(source.data(), charCount, outBuffer);
    }
  }

  [[nodiscard]] std::wstring Utf8ToWide(
    const fa::string& source
  )
  {
    return scfa::STR_Utf8ToWide(source.c_str());
  }

  [[nodiscard]] bool RewriteSaveHeader(
    std::FILE* const file,
    const SaveGameFileHeader& header
  )
  {
    if (!file) {
      return false;
    }
    if (std::fseek(file, 0, SEEK_SET) != 0) {
      return false;
    }
    return WriteExact(file, &header, sizeof(header));
  }

  [[nodiscard]] scfa::MemBuffer<const char> TryLoadPreviewBytes()
  {
    scfa::MemBuffer<const char> preview = scfa::LoadFileToMemBuffer("/coderes/engine/boxart_neutral.png");
    if (preview.begin() != nullptr) {
      return preview;
    }
    return scfa::LoadFileToMemBuffer("coderes/engine/boxart_neutral.png");
  }

  void FillFileHeaderTextFields(
    SaveGameFileHeader& outHeader,
    const fa::string& appNameUtf8,
    const fa::string& sessionNameUtf8
  )
  {
    CopyWideStringTruncated(outHeader.mAppNameUtf16, Utf8ToWide(appNameUtf8));
    CopyWideStringTruncated(outHeader.mSessionNameUtf16, Utf8ToWide(sessionNameUtf8));
  }

  void FillFileHeaderGameIdFields(
    SaveGameFileHeader& outHeader
  )
  {
    outHeader.mGameIdPart1 = moho::APP_GetGameIdPart(0);
    outHeader.mGameIdPart2 = moho::APP_GetGameIdPart(1);
    outHeader.mGameIdPart3 = moho::APP_GetGameIdPart(2);
    outHeader.mGameIdPart4 = moho::APP_GetGameIdPart(3);
  }

  [[nodiscard]] bool MoveTempFileIntoSavePath(
    const fa::string& tempPath,
    const fa::string& targetPath
  )
  {
    const std::wstring wideTargetPath = scfa::STR_Utf8ToWide(targetPath.c_str());
    const std::wstring wideTempPath = scfa::STR_Utf8ToWide(tempPath.c_str());
    const bool moved = ::MoveFileExW(wideTempPath.c_str(), wideTargetPath.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
    moho::DISK_InvalidateFileLookups(); // Added in our engine implementation (res_CacheFileLookups)
    return moved;
  }

  [[nodiscard]] bool DeleteTempFile(
    const fa::string& tempPath
  )
  {
    const std::wstring wideTempPath = scfa::STR_Utf8ToWide(tempPath.c_str());
    const bool deleted = ::DeleteFileW(wideTempPath.c_str()) != FALSE;
    moho::DISK_InvalidateFileLookups(); // Added in our engine implementation (res_CacheFileLookups)
    return deleted;
  }
} // namespace

namespace moho
{

  /**
   * Clears one `boost::shared_ptr<std::FILE>` lane and releases the control
   * block ownership counts.
   */
  void ReleaseSharedFileHandle(
    std::shared_ptr<std::FILE>* const fileHandle
  )
  {
    if (fileHandle == nullptr) {
      return;
    }
    fileHandle->reset();
  }

  /**
   * Formats the inherited `runtime_error` message as `Save/Load error %s` and
   * stores the raw message lane separately for UI/reporting paths.
   */
  SaveLoadError::SaveLoadError(
    const char* const message
  )
    : std::runtime_error(scfa::STR_Printf("Save/Load fault %s", message != nullptr ? message : "").c_str())
    , mRawMessage(message != nullptr ? message : "")
  {}

  /**
   * Copies inherited runtime-error payload and the raw save/load message lane.
   */
  SaveLoadError::SaveLoadError(
    const SaveLoadError& other
  )
    : std::runtime_error(other)
    , mRawMessage(other.mRawMessage)
  {}

  /**
   * Releases raw-message string storage before base exception teardown.
   */
  SaveLoadError::~SaveLoadError() noexcept = default;

  const fa::string& SaveLoadError::GetRawMessage() const noexcept
  {
    return mRawMessage;
  }

  void SFileStarCloser::operator()(
    std::FILE* const file
  ) noexcept
  {
    if (file) {
      std::fclose(file);
    }
  }

  /**
   * Releases active write archive, shared file handle, and callback/string fields.
   */
  CSaveGameRequestImpl::~CSaveGameRequestImpl()
  {
    delete mArchive;
    mArchive = nullptr;
    ReleaseSharedFileHandle(&mFile);
  }

  /**
   * Returns the write archive that receives serialized sim data.
   */
  scfa::WriteArchive* CSaveGameRequestImpl::GetArchive()
  {
    return mArchive;
  }

  /**
   * Finalizes save output, writes fixed file header payload, and dispatches
   * completion callback state.
   */
  void CSaveGameRequestImpl::Save(
    const SSaveGameDispatchData& data
  )
  {
    delete mArchive;
    mArchive = nullptr;

    bool completedSuccessfully = data.useSuggestedName;
    fa::string completionText = data.saveName;
    const fa::string& tempPath = mTempPath;

    if (completedSuccessfully) {
      SaveGameFileHeader fileHeader{};
      FillFileHeaderGameIdFields(fileHeader);
      FillFileHeaderTextFields(fileHeader, APP_GetProductName(), mSessionName);

      std::FILE* const file = mFile.get();
      const scfa::MemBuffer<const char> previewBytes = TryLoadPreviewBytes();
      if (file != nullptr && previewBytes.begin() != nullptr) {
        const long previewStreamOffset = std::ftell(file);
        if (previewStreamOffset >= 0 && previewBytes.Size() <= std::numeric_limits<std::uint32_t>::max()) {
          const std::int64_t relativeOffset =
            static_cast<std::int64_t>(previewStreamOffset) - moho::kSaveGameFileHeaderSize;
          fileHeader.mPreviewOffsetLow = static_cast<std::int32_t>(relativeOffset & 0xFFFFFFFFLL);
          fileHeader.mPreviewOffsetHigh = static_cast<std::int32_t>((relativeOffset >> 32) & 0xFFFFFFFFLL);
          fileHeader.mPreviewByteSize = static_cast<std::uint32_t>(previewBytes.Size());
          if (!WriteExact(file, previewBytes.begin(), previewBytes.Size())) {
            completedSuccessfully = false;
          }
        }
      }

      // The last bytes leave the buffer at the flush, where a full disk may refuse them; the close can't tell.
      if (!RewriteSaveHeader(file, fileHeader) || std::fflush(file) != 0 || std::ferror(file) != 0) {
        completedSuccessfully = false;
        completionText = scfa::STR_Printf("Write failure on header");
      }

      ReleaseSharedFileHandle(&mFile);
      if (completedSuccessfully && !MoveTempFileIntoSavePath(tempPath, mSavePath)) {
        completedSuccessfully = false;
        scfa::Logf(
          "SAVE: MoveFileEx(\"%s\", \"%s\", MOVEFILE_REPLACE_EXISTING) errors.", tempPath.c_str(), mSavePath.c_str()
        );
      }
    }

    if (!completedSuccessfully) {
      ReleaseSharedFileHandle(&mFile);
      if (!DeleteTempFile(tempPath)) {
        scfa::Logf("SAVE: DeleteFile(\"%s\") errors.", tempPath.c_str());
      }
    }

    try {
      LuaPlus::LuaFunction<void> onCompletion(mCompletionCallback);
      onCompletion(completedSuccessfully, completionText);
    } catch (const std::exception& ex) {
      scfa::Warnf("SaveRequest's OnCompletion() action failed: %s", ex.what());
    } catch (...) {
      scfa::Warnf("SaveRequest's OnCompletion() action failed: %s", "unknown exception");
    }

    delete this;
  }
} // namespace moho
