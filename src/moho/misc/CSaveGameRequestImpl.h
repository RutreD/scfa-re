// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdio>
#include <stdexcept>

#include <memory>
#include "scfa/core/containers/String.h"
#include "lua/LuaObject.h"
#include "legacy/containers/String.h"
#include "moho/misc/ISaveRequest.h"

namespace scfa
{
  class WriteArchive;
}

namespace moho
{
  /**
   * Closes `FILE*` handles owned by save-request shared pointers.
   */
  struct SFileStarCloser
  {
    static void operator()(std::FILE* file) noexcept;
  };

  /**
   * Exception payload used by legacy save/load codepaths.
   */
  class SaveLoadError : public std::runtime_error
  {
  public:
    /**
     * Builds the formatted runtime-error message and stores the raw save/load
     * message fragment for later reporting.
     */
    explicit SaveLoadError(const char* message);

    /**
     * Copies base exception payload and duplicated save/load message fragment.
     */
    SaveLoadError(const SaveLoadError& other);

    /**
     * Releases saved message storage then tears down `std::runtime_error`
     * and `std::exception` lanes.
     */
    ~SaveLoadError() noexcept override;

    [[nodiscard]] const fa::string& GetRawMessage() const noexcept;

  private:
    fa::string mRawMessage;
  };

  /**
   * Concrete save-game request object consumed by sim dispatch/save loop.
   *
   * Base: `ISaveRequest`
   */
  class CSaveGameRequestImpl final : public ISaveRequest
  {
  public:
    /**
     * Returns the write archive that receives serialized sim data.
     */
    scfa::WriteArchive* GetArchive() override;

    /**
     * Finalizes save output, writes fixed file header payload, and dispatches
     * completion callback state.
     */
    void Save(const SSaveGameDispatchData& data) override;

    /**
     * Initializes one save request object, opens `<savePath>.NEW`, writes the
     * placeholder file header block, and serializes `SSavedGameHeader`.
     */
    CSaveGameRequestImpl(scfa::StrArg savePath, scfa::StrArg sessionName, const LuaPlus::LuaObject& completionCallback);

    /**
     * Releases active write archive, shared file handle, and callback/string fields.
     */
    ~CSaveGameRequestImpl();

  private:
    fa::string mSavePath;
    /**
     * Added in our engine implementation: the file that is written and then takes the place of the save. Two saves of
     * one name that wait at the same time have one each.
     */
    fa::string mTempPath;
    fa::string mSessionName;
    LuaPlus::LuaObject mCompletionCallback;
    std::shared_ptr<std::FILE> mFile;
    scfa::WriteArchive* mArchive = nullptr;
  };
} // namespace moho
