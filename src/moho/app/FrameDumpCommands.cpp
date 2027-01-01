// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// `DUMP_PromptFilename` asks for a folder: the system's folder picker through
// the window system (platform::window::PickFolder, issue #411).
#include "platform/Window.h"
#include "platform/X87Precision.h"

#include "moho/app/FrameDumpCommands.h"

#include <cstdlib>
#include <cstring>
#include <float.h>

#include "scfa/core/containers/String.h"
#include "moho/console/CConCommand.h"
#include "moho/console/CConFunc.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/misc/StatItem.h"

namespace
{
  /**
   * Help text of the `dump_Frames` console command.
   */
  constexpr const char* kConsoleStartupConDumpFramesDescription = "Toggle dumping of video frames.";

  /**
   * Help text of the `dump_Frame` console command.
   */
  constexpr const char* kConsoleStartupConDumpFrameDescription =
    "Dump a single video frame. A directory can be specified, otherwise it will prompt for one.";

  moho::CConFunc gCConFunc_dump_Frames("dump_Frames", kConsoleStartupConDumpFramesDescription, &moho::DUMP_Frames);

  moho::CConFunc gCConFunc_dump_Frame("dump_Frame", kConsoleStartupConDumpFrameDescription, &moho::DUMP_Frame);
} // namespace

namespace moho
{
  /**
   * Captures the current wall clock through `CTimeStamp` - formats it, and stores it in `dump_Timestamp` with spaces
   * turned into underscores and colons removed so the result is filename-safe.
   */
  void DUMP_UpdateTimestamp()
  {
    const CTimeStamp now{};
    const char* const text = now.GetString();

    dump_Timestamp.assign(text, std::strlen(text));
    (void)scfa::STR_Replace(dump_Timestamp, " ", "_", 1u);
    (void)scfa::STR_Replace(dump_Timestamp, ":", "", 1u);
  }

  /**
   * Seeds a directory picker with the current `dump_frameDumpName`, or with `%USERPROFILE%/Desktop/SC_CAPTURE` when
   * nothing has been chosen yet. On acceptance the picked path is converted back to UTF-8 and stored.
   */
  bool DUMP_PromptFilename()
  {
    fa::string defaultDirectory;
    defaultDirectory.assign(dump_frameDumpName, 0, fa::string::npos);

    if (defaultDirectory.empty()) {
      defaultDirectory.assign(
        scfa::STR_Printf("%s/Desktop/SC_CAPTURE", std::getenv("USERPROFILE")), 0, fa::string::npos
      );
    }

    bool accepted = false;

    std::string folder = defaultDirectory.c_str();
    if (platform::window::PickFolder("Dump frames to", folder)) {
      dump_frameDumpName.assign(folder.c_str(), 0, fa::string::npos);
      accepted = true;
    }

    platform::SetX87PrecisionControl(_PC_24);

    return accepted;
  }

  /**
   * The `dump_Frames` console toggle. While dumping is armed it disarms and reports the frame it stopped at.
   */
  void DUMP_Frames(
    const fa::vector<fa::string>& /*args*/
  )
  {
    if (dump_frameRate != 0) {
      dump_frameRate = 0;
      CON_Printf("Frame dump to '%s' ended at frame %d", dump_frameDumpName.c_str(), dump_outputFrameNumber);
      return;
    }

    // `neg`/`sbb`/`neg`: the accepted flag becomes -1, the unbounded-dump
    // sentinel, and a refused prompt leaves dumping off.
    dump_frameRate = DUMP_PromptFilename() ? -1 : 0;
    DUMP_UpdateTimestamp();
  }

  /**
   * The `dump_Frame` console command: arms a single-frame dump (`dump_frameRate = 1`) and refreshes the timestamp. With
   * exactly one argument, `.` means "keep the directory already chosen".
   */
  void DUMP_Frame(
    const fa::vector<fa::string>& args
  )
  {

    if (args.size() == 2u) {
      const fa::string& directoryToken = *ConCommandArg(args, 1);

      if (directoryToken.view() != ".") {
        dump_frameDumpName.assign(directoryToken, 0, fa::string::npos);
      } else if (dump_frameDumpName.empty()) {
        dump_frameRate = DUMP_PromptFilename() ? 1 : 0;
        if (dump_frameRate == 0) {
          return;
        }

        DUMP_UpdateTimestamp();
        return;
      }

      dump_frameRate = 1;
    } else {
      dump_frameDumpName.assign(USER_GetScreenshotDir(), 0, fa::string::npos);
      dump_frameRate = 1;
    }

    DUMP_UpdateTimestamp();
  }

} // namespace moho

namespace
{
} // namespace
