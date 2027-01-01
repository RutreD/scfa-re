// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: scripted input for test runs (`/testinput <file>`,
// platform/sdl/TestInput.h).
//
// One step per line; `#` starts a comment. Steps run in order, each logged as "TESTINPUT <n>: <line>".
// Missing required windows or rejected input edges fail the script.
// "TESTINPUT: done" marks script completion.
// The receipt counts queue submissions, including native motion and button events.
// SDL may suppress native motion at an unchanged position.
//
//   wait <ms>                      pause
//   waitlog <text>                 require a matching log line within 120 s
//   key [@<win>] <vk> [ctrl] [shift] [alt]   press and release a Windows virtual-key code (hex 0x41,
//                                  decimal, or one letter/digit). Chord modifiers affect the key events.
//                                  Use hold for commands that poll the live keyboard state.
//   hold <ctrl|shift|alt>...       these modifier keys go down and stay held - for the mouse steps
//                                  that follow and for the engine's own key polls (MAUI_KeyIsDown,
//                                  which otherwise needs the desktop's key state and foreground) -
//                                  until `release` or the end of the script
//   release                        the held modifier keys go up
//   text [@<win>] <utf-8>          the input method commits this text (SDL_EVENT_TEXT_INPUT)
//                                  (keys and text go to the window with the keyboard, else the main one)
//   move <win> <x> <y>             the mouse moves to client pixel x, y of a window
//   down|up <win> <x> <y> [button] a button (left, middle, right) goes down or up there; it stays held
//                                  for the moves until its up (a drag over several frames)
//   click <win> <x> <y> [button] [clicks]
//   drag <win> <x1> <y1> <x2> <y2> [steps]   left button down, moves, up, all within one frame
//   wheel <win> <x> <y> <notches>  nonzero turns, positive away from the user, including fractional turns
//   con <command>                  require successful dispatch, including known command errors
//   clipsave                       start a private in-game clipboard with the desktop text
//   clip <utf-8>                   start it if needed and replace its text
//   getclip                        log the current text, from the desktop until clipsave or clip
//   pick <path> | pick cancel      PickFolder or PickFile takes this answer before the script ends
//   frames <label> <count>         logs frame-interval statistics over the next <count> frames
//   close [<win>]                  a window's close button (the main window's by default)
//   log <text>                     logs "TESTINPUT note: <text>"
//
// <win> is `main` (the game's window), `view` (its child window, where there is one; else main),
// or the title of a developer window with `_` for spaces (Moho_Log).
//
// A waitlog after con or close starts before dispatch to catch synchronous output. A command that
// reports no result proves only dispatch. Use an observable marker for its effect.
// Key, text and mouse handlers can poll live modifiers. Wheel handlers also poll buttons.
// Dispatch before their state changes or a command can close the application. In relative
// mode a matching up can release an owned press, but absolute movement cannot be represented.
// A private clipboard covers the main-thread in-game adapters, including manual copy and paste,
// through Stop or the next script. Native dialogs and other threads keep their own system access.
// A developer window can process a click after the final step. Check a marker for the result.
//
// Mouse steps go through SDL's own input entry points (the ones its platform drivers call), so
// SDL's mouse state follows the script, and the window gets SDL's mouse and keyboard focus for
// them. The desktop's cursor never moves: where the game asks the desktop for the cursor
// (ShellGetMousePosition, platform/shell/Shell.cpp), it gets the script's position instead
// (GetScriptMouseScreenPosition) until the script ends.

#include "platform/sdl/TestInput.h"

#include "platform/PrivateClipboard.h"
#include "platform/sdl/scripted-input/Arguments.h"
#include "platform/sdl/scripted-input/Clipboard.h"
#include "platform/sdl/scripted-input/Dispatch.h"
#include "platform/sdl/scripted-input/InputState.h"
#include "platform/sdl/scripted-input/Keyboard.h"
#include "platform/sdl/scripted-input/Pointer.h"
#include "platform/sdl/scripted-input/Targets.h"
#include "scfa/core/utils/Logging.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <fstream>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

/**
 * SDL takes ownership of the same temporary allocation as it does for real text commits.
 */
extern "C" const char* SDL_CreateTemporaryString(const char* text);

namespace
{
  namespace steps = platform::window::test::steps;
  constexpr Uint64 kWaitLogTimeoutMs = 120000;

  enum class ModifierEdge : Uint8
  {
    None,
    Press,
    Release
  };

  /**
   * A tick starts after the application has drained its events. A command may run another
   * such tick in the debugger. Its yield must stop all the command frames above it.
   */
  struct DispatchBatch
  {
    bool pendingInput = false;
    ModifierEdge modifier = ModifierEdge::None;
    bool pendingWheel = false;
    bool beforeNextMouse = false;
    bool yielded = false;
  };

  struct Script
  {
    /**
     * Read by NoteLogLine on any thread that logs; written by Start and Tick on the main thread.
     */
    std::atomic<bool> active{false};
    platform::window::test::CommandRunner runCommand = nullptr;
    steps::InputState input;
    DispatchBatch batch;
    bool pumping = false;
    unsigned int commandsRunning = 0;
    std::vector<std::string> lines;
    Uint64 resumeAtMs = 0;
    bool pickedFolder = false;
    /**
     * waitlog
     */
    std::mutex waitMutex;
    std::string waitText;
    bool waitSeen = false;
    bool finalMainCloseWait = false;
    Uint64 waitDeadlineMs = 0;
    platform::window::test::ScriptClock waitClock = nullptr;
    /**
     * frames
     */
    std::string framesLabel;
    int framesLeft = 0;
    Uint64 lastFrameNs = 0;
    std::vector<double> frameMs;
  };

  steps::SelectDispatch sSelectDispatch = nullptr;
  steps::InputState* sReceiving = nullptr;
  std::mutex sFolderPickMutex;
  std::optional<std::string> sFolderPickAnswer;

  Script& TheScript()
  {
    static Script script;
    return script;
  }

  /**
   * @brief Whether a whole script line is valid UTF-8.
   * @param line The line as read, without its line terminator.
   * @return `true` when every sequence decodes into a Unicode scalar value.
   *
   * `SDL_StepUTF8` reports U+FFFD both for a literal replacement character, which it consumes in three bytes, and
   * for an encoding error, which it consumes in one byte. It also decodes values past U+10FFFF, so the Unicode
   * range is checked here. Overlong forms, surrogates, truncated sequences and invalid leading bytes all come
   * back as the one-byte U+FFFD case.
   */
  [[nodiscard]] bool IsValidUtf8(
    const std::string_view line
  )
  {
    const char* cursor = line.data();
    std::size_t remaining = line.size();
    while (remaining > 0) {
      const char* const before = cursor;
      const Uint32 codepoint = SDL_StepUTF8(&cursor, &remaining);
      const std::size_t consumed = static_cast<std::size_t>(cursor - before);
      if (
        consumed == 0 || codepoint == 0 || codepoint > 0x10FFFF ||
        (codepoint == SDL_INVALID_UNICODE_CODEPOINT && consumed != 3)
      ) {
        return false;
      }
    }
    return true;
  }

  /**
   * What follows the first word.
   */
  [[nodiscard]] std::string Rest(
    const std::string& line
  )
  {
    const std::size_t verbEnd = line.find_first_of(steps::kStepWhitespace);
    if (verbEnd == std::string::npos) {
      return {};
    }
    const std::size_t start = line.find_first_not_of(steps::kStepWhitespace, verbEnd);
    return start == std::string::npos ? std::string{} : line.substr(start);
  }

  void FinishFrames(
    Script& script
  )
  {
    std::vector<double> sorted = script.frameMs;
    std::sort(sorted.begin(), sorted.end());
    double sum = 0.0;
    for (const double value : sorted) {
      sum += value;
    }
    const auto at = [&sorted](const double fraction) {
      if (sorted.empty()) {
        return 0.0;
      }
      const auto index = static_cast<std::size_t>(fraction * static_cast<double>(sorted.size() - 1));
      return sorted[index];
    };
    scfa::Logf(
      "TESTINPUT frames %s: n=%zu avg=%.3f p50=%.3f p95=%.3f p99=%.3f max=%.3f ms",
      script.framesLabel.c_str(),
      sorted.size(),
      sorted.empty() ? 0.0 : sum / static_cast<double>(sorted.size()),
      at(0.50),
      at(0.95),
      at(0.99),
      sorted.empty() ? 0.0 : sorted.back()
    );
    script.framesLeft = 0;
    script.frameMs.clear();
  }

  void ArmLogWait(
    Script& script,
    const std::string& line,
    const platform::window::test::ScriptClock readTime
  )
  {
    auto marker = Rest(line);
    if (marker.empty()) {
      script.input.stepFailure = "waitlog requires a marker";
      return;
    }
    const auto now = readTime();
    std::lock_guard lock(script.waitMutex);
    script.waitText = std::move(marker);
    script.waitSeen = false;
    script.waitClock = readTime;
    script.waitDeadlineMs =
      std::min<Uint64>(now, std::numeric_limits<Uint64>::max() - kWaitLogTimeoutMs) + kWaitLogTimeoutMs;
  }

  /**
   * Both commands and window-close dispatch can log before the next script tick.
   */
  [[nodiscard]] bool ArmFollowingLogWait(
    Script& script,
    const platform::window::test::ScriptClock readTime
  )
  {
    if (script.input.next == script.lines.size()) {
      return true;
    }
    const auto& following = script.lines[script.input.next];
    if (std::string_view{following}.substr(0, following.find_first_of(steps::kStepWhitespace)) != "waitlog") {
      return true;
    }
    scfa::Logf("TESTINPUT %zu: %s", script.input.next + 1, following.c_str());
    if (script.input.stepFailure) {
      return false;
    }
    ArmLogWait(script, following, readTime);
    if (script.input.stepFailure) {
      return false;
    }
    ++script.input.next;
    return true;
  }

  /**
   * Only a command may enter a nested pump. A nested success waits for the command's own result.
   */
  void RunCommand(
    Script& script,
    const std::string& command,
    const platform::window::test::ScriptClock readTime
  )
  {
    if (command.empty() || script.runCommand == nullptr) {
      script.input.stepFailure = "console step requires a command and a runner";
      return;
    }
    if (!ArmFollowingLogWait(script, readTime)) {
      return;
    }
    struct CommandScope
    {
      Script& script;
      ~CommandScope()
      {
        --script.commandsRunning;
        script.pumping = true;
      }
    };
    ++script.commandsRunning;
    script.pumping = false;
    const CommandScope scope{script};
    if (!script.runCommand(command.c_str()) && script.active && !script.input.stepFailure) {
      script.input.stepFailure = "console command failed";
    }
  }

  [[nodiscard]] bool ChangesButtons(
    const std::string_view verb
  )
  {
    return verb == "down" || verb == "up" || verb == "click" || verb == "drag";
  }

  [[nodiscard]] bool IsMouseStep(
    const std::string_view verb
  )
  {
    return verb == "move" || verb == "wheel" || ChangesButtons(verb);
  }

  /**
   * Dispatch before changing state that a handler can poll or entering a nested pump.
   * Switching mouse mode in a button handler can flush later motion already in the queue.
   */
  [[nodiscard]] bool NeedsDispatch(
    const DispatchBatch& batch,
    const std::string_view verb
  )
  {
    if (!batch.pendingInput && batch.modifier == ModifierEdge::None) {
      return false;
    }
    if (verb == "hold") {
      // Consecutive holds form a chord. A release ends it before the next chord starts.
      return batch.pendingInput || batch.modifier == ModifierEdge::Release;
    }
    return verb == "release" || verb == "con" || verb == "close" || verb == "clip" || verb == "clipsave" ||
      verb == "getclip" || (batch.beforeNextMouse && IsMouseStep(verb)) || (batch.pendingWheel && ChangesButtons(verb));
  }

  /**
   * Runs one step; false when the script waits before the next.
   */
  bool RunStep(
    Script& script,
    const std::string& line,
    const platform::window::test::ScriptClock readTime
  )
  {
    steps::ArgumentStorage buffer;
    const auto words = steps::ParseWords(line, buffer);
    if (!steps::HasStepArguments(words)) {
      script.input.stepFailure = "invalid or missing step arguments";
      return false;
    }
    const auto verb = words[0];
    if (verb == "wait") {
      const Uint64 now = readTime();
      Uint64 delay = 0;
      if (!steps::ReadNumber(words[1], delay) || delay > std::numeric_limits<Uint64>::max() - now) {
        script.input.stepFailure = "wait requires a valid millisecond count";
        return false;
      }
      script.resumeAtMs = now + delay;
      return false;
    }
    if (verb == "waitlog") {
      ArmLogWait(script, line, readTime);
      return false;
    }
    if (verb == "key") {
      steps::RunKey(script.input, words);
      script.batch.pendingInput = true;
      script.batch.beforeNextMouse = true;
    } else if (verb == "hold" || verb == "release") {
      const auto before = script.input.queue.accepted;
      if (verb == "hold") {
        steps::RunHold(script.input, words);
      } else {
        steps::RunRelease(script.input);
      }
      // Borrowing a physical modifier submits nothing.
      if (script.input.queue.accepted != before) {
        script.batch.modifier = verb == "hold" ? ModifierEdge::Press : ModifierEdge::Release;
      }
    } else if (verb == "text") {
      SDL_Window* const window = steps::TargetWindow(script.input, words);
      if (window == nullptr) {
        return true;
      }
      std::string text = Rest(line);
      if (words[1].starts_with('@')) {
        text = Rest(text); // after the @<win> word
      }
      SDL_Event event{};
      event.type = SDL_EVENT_TEXT_INPUT;
      event.text.windowID = SDL_GetWindowID(window);
      // SDL transfers this temporary allocation into the queued event, just as for native keyboard text.
      event.text.text = SDL_CreateTemporaryString(text.c_str());
      if (!event.text.text) {
        script.input.stepFailure = "could not allocate input text";
        return false;
      }
      script.input.queue.Submit(event, script.input.next);
      script.batch.pendingInput = true;
      script.batch.beforeNextMouse = true;
    } else if (IsMouseStep(verb)) {
      steps::RunMouse(script.input, words);
      script.batch.pendingInput = true;
      script.batch.pendingWheel |= verb == "wheel";
      script.batch.beforeNextMouse = ChangesButtons(verb);
    } else if (verb == "con") {
      RunCommand(script, Rest(line), readTime);
    } else if (verb == "clip") {
      // A private write never invokes a desktop data provider.
      if (const auto failure = steps::SetPrivateClipboard(Rest(line))) {
        script.input.stepFailure = failure;
      }
    } else if (verb == "clipsave" || verb == "getclip") {
      std::string text;
      const char* const failure = steps::ReadClipboard(text);
      // An SDL data provider can call Stop while answering the request.
      if (script.input.stepFailure) {
        return false;
      }
      if (failure) {
        script.input.stepFailure = failure;
        return false;
      }
      if (verb == "getclip") {
        scfa::Logf("TESTINPUT clip: %s", text.c_str());
      } else if (!platform::window::PrivateClipboardText()) {
        if (const auto problem = steps::SetPrivateClipboard(std::move(text))) {
          script.input.stepFailure = problem;
        }
      }
    } else if (verb == "pick") {
      std::string answer = Rest(line);
      std::lock_guard lock(sFolderPickMutex);
      if (answer.empty() || sFolderPickAnswer) {
        script.input.stepFailure = "pick requires a path or cancel and no pending answer";
      } else {
        // Ignore padding only on the cancellation token. A real path can end in a space.
        const auto last = answer.find_last_not_of(steps::kStepWhitespace);
        const bool cancel = std::string_view{answer}.substr(0, last + 1) == "cancel";
        sFolderPickAnswer.emplace(cancel ? std::string{} : std::move(answer));
        script.pickedFolder = true;
      }
    } else if (verb == "frames") {
      script.framesLabel = words[1];
      if (!steps::ReadNumber(words[2], script.framesLeft) || script.framesLeft <= 0) {
        script.input.stepFailure = "frames requires a positive frame count";
        return false;
      }
      script.frameMs.clear();
      script.lastFrameNs = 0;
      return false; // the next steps wait for the measurement
    } else if (verb == "close") {
      if (
        SDL_Window* const window =
          steps::RequireWindow(script.input, words.size() > 1 ? std::string_view{words[1]} : "main", false)
      ) {
        SDL_Event event{};
        event.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
        event.window.windowID = SDL_GetWindowID(window);
        const auto closeStep = script.input.next;
        if (!ArmFollowingLogWait(script, readTime)) {
          return false;
        }
        const bool admitted = script.input.queue.Submit(event, closeStep);
        script.finalMainCloseWait = admitted && event.window.windowID == script.input.mainWindow &&
          script.input.next == closeStep + 1 && script.input.next == script.lines.size();
        // A subsequent action must resolve its target after the window pump has handled this close.
        return script.input.next == script.lines.size();
      }
    } else if (verb == "log") {
      scfa::Logf("TESTINPUT note: %s", Rest(line).c_str());
    } else {
      scfa::Warnf(
        "TESTINPUT step %zu: unknown verb '%.*s'", script.input.next, static_cast<int>(verb.size()), verb.data()
      );
      script.input.stepFailure = "unknown step";
    }
    return true;
  }

  /**
   * Stop may be called outside a tick. Its release callbacks cannot start a replacement
   * while the previous script still owns input, even after the log receiver sees it inactive.
   */
  struct PumpScope
  {
    Script& script;
    bool previous = std::exchange(script.pumping, true);

    ~PumpScope()
    {
      script.pumping = previous;
    }
  };

  void FinishScript(
    Script& script
  )
  {
    if (!script.active.exchange(false)) {
      return;
    }
    const PumpScope finishing{script};
    sReceiving = nullptr;
    if (sSelectDispatch) {
      sSelectDispatch(nullptr);
    }
    {
      std::lock_guard<std::mutex> lock(script.waitMutex);
      script.waitText.clear();
    }
    script.framesLeft = 0;
    script.frameMs.clear();
    if (platform::window::PrivateClipboardText() && !SDL_WasInit(SDL_INIT_VIDEO) && !script.input.stepFailure) {
      script.input.stepFailure = "clipboard lost its video session";
    }
    // Emergency teardown may have no further dispatch. Submit the ups while the
    // modifiers of the interrupted gesture are still visible to SDL callbacks.
    steps::ReleaseMouseButtons(script.input);
    steps::RunRelease(script.input);
    const auto& queue = script.input.queue;
    if (
      script.pickedFolder && platform::window::test::TakeFolderPickAnswer() && script.input.stepFailure == nullptr &&
      !script.input.missingWindow && queue.rejected == 0
    ) {
      script.input.stepFailure = "file or folder dialog never took its prepared answer";
    }
    // A log target may throw. By this point there is no more input to release.
    if (script.input.firstRejectedKeyRelease != SDLK_UNKNOWN) {
      scfa::Warnf(
        "TESTINPUT: SDL did not queue a cleanup release for key 0x%X",
        static_cast<unsigned>(script.input.firstRejectedKeyRelease)
      );
    }
    if (script.input.rejectedMouseReleases != 0) {
      scfa::Warnf(
        "TESTINPUT: SDL did not queue a cleanup release for mouse mask 0x%X",
        static_cast<unsigned>(script.input.rejectedMouseReleases)
      );
    }
    if (script.input.missingWindow) {
      scfa::Warnf(
        "TESTINPUT: failed: missing window '%s' at step %zu (SDL queue accepted %zu, rejected %zu)",
        script.input.missingWindow->c_str(),
        script.input.next,
        queue.accepted,
        queue.rejected
      );
    } else if (script.input.stepFailure != nullptr) {
      scfa::Warnf("TESTINPUT: failed: %s", script.input.stepFailure);
    } else if (queue.rejected != 0) {
      scfa::Warnf(
        "TESTINPUT: failed: SDL queue accepted %zu, rejected %zu, first rejection at step %zu, event 0x%X",
        queue.accepted,
        queue.rejected,
        queue.firstRejectedStep,
        static_cast<unsigned int>(queue.firstRejectedType)
      );
    } else {
      scfa::Logf("TESTINPUT queue: accepted %zu direct submissions (including native buttons)", queue.accepted);
      scfa::Logf("TESTINPUT: done");
    }
  }
} // namespace

namespace platform::window::test
{
  steps::InputState* steps::Receiving() noexcept
  {
    return sReceiving;
  }

  void steps::SetDispatchSelector(
    const SelectDispatch select
  )
  {
    sSelectDispatch = select;
    if (select) {
      select(sReceiving);
    }
  }

  bool Start(
    const char* const utf8Path,
    const CommandRunner runCommand,
    const ScriptWindows windows
  )
  {
    if (utf8Path == nullptr || *utf8Path == '\0') {
      scfa::Warnf("TESTINPUT: failed: missing script path");
      return false;
    }
    std::ifstream file(utf8Path, std::ios::binary);
    if (!file) {
      scfa::Warnf("TESTINPUT: failed: can't read %s", utf8Path);
      return false;
    }
    return Start(file, utf8Path, runCommand, windows);
  }

  bool Start(
    std::istream& source,
    const char* const sourceName,
    const CommandRunner runCommand,
    const ScriptWindows windows
  )
  {
    Script& script = TheScript();
    if (script.active || script.pumping || script.commandsRunning != 0) {
      scfa::Warnf("TESTINPUT: a script is already running");
      return false;
    }
    if (sourceName == nullptr) {
      scfa::Warnf("TESTINPUT: failed: missing script name");
      return false;
    }
    script.lines.clear();
    script.input.next = 0;
    script.resumeAtMs = 0;
    script.input.queue.Reset();
    script.input.missingWindow.reset();
    script.input.stepFailure = nullptr;
    script.input.firstRejectedKeyRelease = SDLK_UNKNOWN;
    script.input.rejectedMouseReleases = 0;
    script.finalMainCloseWait = false;
    script.pickedFolder = false;
    std::string line;
    bool firstLine = true;
    while (std::getline(source, line)) {
      if (firstLine && line.starts_with("\xef\xbb\xbf")) {
        line.erase(0, 3);
      }
      firstLine = false;
      if (line.find('\0') != std::string::npos) {
        scfa::Warnf("TESTINPUT: failed: embedded null in %s", sourceName);
        script.lines.clear();
        return false;
      }
      if (!IsValidUtf8(line)) {
        scfa::Warnf("TESTINPUT: failed: invalid UTF-8 in %s", sourceName);
        script.lines.clear();
        return false;
      }
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      const std::size_t first = line.find_first_not_of(steps::kStepWhitespace);
      if (first == std::string::npos || line[first] == '#') {
        continue;
      }
      script.lines.push_back(line.substr(first));
    }
    if (source.bad() || !source.eof() || script.lines.empty()) {
      scfa::Warnf("TESTINPUT: failed: %s in %s", source.bad() || !source.eof() ? "read error" : "no steps", sourceName);
      script.lines.clear();
      return false;
    }
    steps::ClosePrivateClipboard();
    script.runCommand = runCommand;
    script.input.mainWindow = windows.main ? SDL_GetWindowID(static_cast<SDL_Window*>(windows.main)) : 0;
    script.input.viewWindow =
      windows.view ? SDL_GetWindowID(static_cast<SDL_Window*>(windows.view)) : script.input.mainWindow;
    script.active = true;
    sReceiving = &script.input;
    if (sSelectDispatch) {
      sSelectDispatch(&script.input);
    }
    scfa::Logf("TESTINPUT: %zu steps from %s", script.lines.size(), sourceName);
    return true;
  }

  bool IsActive()
  {
    return TheScript().active;
  }

  void Stop()
  {
    auto& script = TheScript();
    steps::ClosePrivateClipboard();
    if (!script.active) {
      return;
    }
    // A final main-window close may leave no next tick to retire its matching wait.
    // NoteLogLine has already checked the deadline. Only this adjacent pair can finish here.
    const auto heldButton = [](const auto& held) {
      return held.press.windowID != 0;
    };
    bool completed = false;
    if (
      script.finalMainCloseWait && !script.pumping && !script.commandsRunning && !steps::HasHeldModifiers() &&
      std::none_of(script.input.heldMouseButtons.begin(), script.input.heldMouseButtons.end(), heldButton)
    ) {
      std::lock_guard lock(script.waitMutex);
      completed = !script.waitText.empty() && script.waitSeen;
    }
    if (!completed && !script.input.stepFailure) {
      script.input.stepFailure = "application closed before script completion";
    }
    // A synchronous SDL filter can stop us before the current press has been
    // queued and recorded. Its caller must finish the step before releasing it.
    if (!script.pumping) {
      FinishScript(script);
    }
  }

  namespace
  {
    enum class Pump
    {
      Frame,
      Debugger,
    };

    std::uint64_t Now() noexcept
    {
      return SDL_GetTicks();
    }

    void RunDueSteps(
      Script& script,
      const ScriptClock readTime,
      const Pump pump
    )
    {
      if (readTime == nullptr) {
        script.input.stepFailure = "missing script clock";
        FinishScript(script);
        return;
      }
      script.batch = {};
      if (!steps::CheckMouseOwnership(script.input)) {
        FinishScript(script);
        return;
      }
      steps::RefreshHeldModifiers(script.input);
      if (script.framesLeft > 0) {
        if (pump == Pump::Debugger) {
          if (script.input.next < script.lines.size()) {
            script.input.stepFailure = "paused debugger cannot advance a frame wait before more steps";
            FinishScript(script);
          }
          return;
        }
        const Uint64 nowNs = SDL_GetTicksNS();
        if (script.lastFrameNs != 0) {
          script.frameMs.push_back(static_cast<double>(nowNs - script.lastFrameNs) / 1.0e6);
          if (--script.framesLeft == 0) {
            FinishFrames(script);
          }
        }
        script.lastFrameNs = nowNs;
        if (script.framesLeft > 0) {
          return;
        }
      }
      const Uint64 now = readTime();
      std::string missedMarker;
      {
        std::lock_guard<std::mutex> lock(script.waitMutex);
        if (!script.waitText.empty()) {
          if (script.waitSeen) {
            script.waitText.clear();
          } else if (now >= script.waitDeadlineMs) {
            missedMarker.swap(script.waitText);
          } else {
            return;
          }
        }
      }
      if (!missedMarker.empty()) {
        scfa::Warnf("TESTINPUT waitlog: timed out waiting for '%s'", missedMarker.c_str());
        script.input.stepFailure = "required log marker did not arrive";
        FinishScript(script);
        return;
      }
      if (now < script.resumeAtMs) {
        return;
      }
      const auto alreadyQueued = script.input.queue.accepted;
      while (script.input.next < script.lines.size()) {
        const auto& line = script.lines[script.input.next];
        const auto verb = std::string_view{line}.substr(0, line.find_first_of(steps::kStepWhitespace));
        if (NeedsDispatch(script.batch, verb)) {
          script.batch.yielded = true;
          return;
        }
        ++script.input.next;
        scfa::Logf("TESTINPUT %zu: %s", script.input.next, line.c_str());
        const bool continueScript = script.input.stepFailure == nullptr && RunStep(script, line, readTime);
        if (!script.active) {
          return;
        }
        if (
          script.input.missingWindow || script.input.stepFailure != nullptr || script.input.queue.rejected != 0 ||
          !steps::CheckMouseOwnership(script.input)
        ) {
          FinishScript(script);
          return;
        }
        if (!continueScript || script.batch.yielded) {
          script.batch.yielded = true;
          return;
        }
        // A step can hold the thread (a console command stopped at a breakpoint) while the later steps
        // run from the debugger's loop; a wait one of them began holds here too.
        if (readTime() < script.resumeAtMs || script.framesLeft > 0) {
          return;
        }
        {
          std::lock_guard<std::mutex> lock(script.waitMutex);
          if (!script.waitText.empty()) {
            return;
          }
        }
      }
      if (script.input.next >= script.lines.size() && script.framesLeft == 0 && script.commandsRunning == 0) {
        // The next pump starts after dispatch. A final close can end the application before that pump.
        if (
          script.batch.pendingInput || script.batch.modifier != ModifierEdge::None ||
          steps::AwaitButtonDispatch(script.input)
        ) {
          return;
        }
        if (
          !script.input.stepFailure && !script.input.queue.rejected && script.pickedFolder &&
          script.input.queue.accepted != alreadyQueued
        ) {
          // A queued action can open the dialog even when the answer followed it in this pump.
          std::lock_guard lock(sFolderPickMutex);
          if (sFolderPickAnswer) {
            return;
          }
        }
        FinishScript(script);
      }
    }

    void Advance(
      const ScriptClock readTime,
      const Pump pump
    )
    {
      Script& script = TheScript();
      if (!script.active || script.pumping || (pump == Pump::Frame && script.commandsRunning != 0)) {
        return;
      }
      const PumpScope scope{script};
      try {
        RunDueSteps(script, readTime, pump);
      } catch (...) {
        if (script.active) {
          script.input.stepFailure = "step interrupted by an exception";
          try {
            FinishScript(script);
          } catch (...) {
            // A failure reporting the interrupted step must not replace its original exception.
          }
        }
        throw;
      }
    }
  } // namespace

  void Tick()
  {
    Advance(Now, Pump::Frame);
  }

  void Tick(
    const ScriptClock readTime
  )
  {
    Advance(readTime, Pump::Frame);
  }

  void TickWhilePaused()
  {
    Advance(Now, Pump::Debugger);
  }

  void NoteLogLine(
    const char* const utf8Line
  )
  {
    Script& script = TheScript();
    if (!script.active || utf8Line == nullptr || std::strncmp(utf8Line, "TESTINPUT", 9) == 0) {
      return;
    }
    std::lock_guard<std::mutex> lock(script.waitMutex);
    if (
      !script.waitText.empty() && std::strstr(utf8Line, script.waitText.c_str()) != nullptr &&
      script.waitClock() <= script.waitDeadlineMs
    ) {
      script.waitSeen = true;
    }
  }

  std::optional<std::string> TakeFolderPickAnswer()
  {
    std::lock_guard lock(sFolderPickMutex);
    return std::exchange(sFolderPickAnswer, std::nullopt);
  }
} // namespace platform::window::test
