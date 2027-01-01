# Scripted input

Use `/testinput <file>` to drive a client from a UTF-8 text file. Put one step on each line. See the [step syntax](../../src/platform/sdl/TestInput.cpp) and the [performance dump example](../playing/PERFORMANCE_PANEL.md#for-scripts-and-agents).

## What it is for

A test needs to know whether the client accepted each requested action. Reject a run with `TESTINPUT: failed:` or without a final `TESTINPUT: done`. A close request or final release may still be in the queue when the script finishes.

## How it works

```mermaid
flowchart TD
    A[Read all lines] --> B[Resolve the next step]
    B --> C[Validate target and arguments]
    C --> D[Submit input or call the command]
    D --> E{Result}
    E -->|More| B
    E -->|Wait| F[Return to the window loop]
    F --> B
    E -->|Finished or interrupted| G[Release owned input]
    G --> H[Report once]
```

1. The window owner reads the entire file before running any action. An unreadable file, an empty script or malformed UTF-8 anywhere fails at startup.
2. Write coordinates and wheel amounts in decimal, including fractions and exponents. Virtual keys also accept hexadecimal. The folder picker treats `cancel` followed only by whitespace as cancellation. Paths keep their trailing spaces.
3. A command following an admitted key, modifier, text or mouse action waits for a dispatch opportunity. A final action gets that opportunity too, except for a close request or teardown. Consecutive holds form one chord. A new hold cannot hide the preceding release. The scripted cursor uses the last admitted position in its original window.
4. On failure the script skips later steps and releases only the inputs it still owns. A refused release fails the run even if cleanup succeeds. Queue button releases before releasing the modifiers. A physical press takes over its own receiver. Other windows retire their local copies, including a mask sent with a pending key.
5. A tool window draws on its own schedule. Before replacing clipboard text or closing a target, wait for the destination to report the paste or check the resulting data. One event pump or a fixed frame count cannot establish delivery.

## Parts

| Part | Responsibility |
|---|---|
| [Launch](../../src/moho/app/WinApp.cpp) and [log registration](../../src/moho/app/TestInputLogTarget.h) | Supply live window identities and keep the log receiver alive until callbacks finish. |
| [Script](../../src/platform/sdl/TestInput.cpp) | Sequence steps, waits, debugger calls and the terminal result. |
| [Arguments](../../src/platform/sdl/scripted-input/Arguments.cpp) and [targets](../../src/platform/sdl/scripted-input/Targets.cpp) | Parse entire values and resolve a single legal window. |
| [Keyboard](../../src/platform/sdl/scripted-input/Keyboard.cpp), [key conversion](../../src/platform/sdl/VirtualKey.h) and [pointer](../../src/platform/sdl/scripted-input/Pointer.cpp) | Use the same keyboard layout as the window layer and release only the inputs the script acquired. |
| [Native mouse](../../src/platform/sdl/scripted-input/NativeMouse.cpp) and [queue](../../src/platform/sdl/TestInputQueue.h) | Update device state through SDL and verify the actual insertion. |
| [Console](../../src/moho/console/CConCommand.cpp) and [private clipboard](../../src/platform/sdl/scripted-input/Clipboard.cpp) | Return known dispatch failures and isolate in-game clipboard writes. |

## States and events

| Input or state | Rule | Proof |
|---|---|---|
| Missing option value, failed read, unknown step or invalid number | Refuse before the affected action. A read error also invalidates earlier lines. | [Launch](../../tests/core/LaunchArgsTests.cpp), [script](../../tests/shell/scripted-input/TestInputScriptTests.cpp) |
| Main, view, named target or close | Resolve by owner or one unambiguous title. Hidden windows accept close only. A later step resolves again after close. | [Targets](../../tests/shell/scripted-input/TestInputTargetsTests.cpp) |
| Key or text | Chord modifiers travel on key events. A `hold` contributes to the effective modifier mask even across a native pump. The physical keyboard array and its edges remain physical. | [Keyboard](../../tests/shell/scripted-input/TestInputKeyboardTests.cpp) |
| Button, drag, movement or wheel | Keep the original press window. Preserve fractional turns at submission. Dispatch before a future button change can affect a queued wheel. Clean completion releases a chord one button per dispatch. | [Pointer](../../tests/shell/scripted-input/TestInputPointerTests.cpp) |
| No release reaches the queue | Withdraw a pending press by its exact stamp. For a delivered hold, clear only its matching receiver state. Never activate a closing shortcut as part of cancellation. | [Polls](../../tests/shell/WindowScriptTests.cpp), [tool keys](../../tests/shell/scripted-input/ToolModifierReleaseTests.cpp) |
| Mouse capture | A script must leave an existing desktop capture alone. Suppress automatic capture during a scripted hold and restore the prior setting. Let the tool match the queued press even if the script has already stopped. | [Driver and tool](../../tests/shell/WindowScriptTests.cpp) |
| Refusal, changed payload or full queue | Stop at the first failure. Keep unrelated events and record the original refusal through retries. | [Queue](../../tests/shell/scripted-input/TestInputQueueTests.cpp) |
| `con`, `close`, `wait`, `waitlog`, `frames` | Arm an adjacent marker before calling a command or submitting a close. Ignore the script's own trace. A pause counts toward the 120-second deadline. A debugger iteration cannot count as a game frame. | [Console](../../tests/core/ConsoleTests.cpp), [clock and reentry](../../tests/shell/scripted-input/TestInputScriptTests.cpp) |
| `pick` or clipboard | Prepare an answer before an action opens a native dialog. An unused answer fails. `clipsave` reads the current text. `clip` opens or replaces private text without reading the desktop. In-game copies on the main thread stay private until shutdown or the next successful start. | [Dialogs](../../tests/shell/scripted-input/TestInputDialogsTests.cpp), [window adapters](../../tests/shell/WindowScriptTests.cpp) |
| Shutdown | A final main-window close followed by its on-time marker can finish without another tick when no input or command remains. Abort unfinished work and detach the live log target before destroying the windows. | [Close and wait](../../tests/shell/scripted-input/TestInputTargetsTests.cpp), [live logger](../../tests/shell/WindowScriptTests.cpp) |

## Decisions

| Choice | Evidence and guard |
|---|---|
| Use the [pinned SDL](../../cmake/settings/tools.cmake) for device state and the [submission port](../../src/platform/sdl/TestInputQueue.h) for admission. | [Pushing an event](https://wiki.libsdl.org/SDL3/SDL_PushEvent) alone leaves device state unchanged. A native helper can change it even on rejection. Check both in the [pointer tests](../../tests/shell/scripted-input/TestInputPointerTests.cpp). |
| Keep a simulated drag independent of desktop capture. | Check every live window for prior capture. Suppress [automatic capture](https://wiki.libsdl.org/SDL3/SDL_HINT_MOUSE_AUTO_CAPTURE) and the tool's ImGui capture request. The [test driver](../../tests/shell/scripted-input/DummyMouseCapture.cpp) counts requests on the dummy backend. |
| Check the [script mouse source](../../src/platform/sdl/scripted-input/device/MouseSource.cpp) before releasing. | Absolute events carry the global device ID. SDL can take a release from a different source if the first one has lost the button. Fail the run on ownership loss. After a refused native release, retry only queue admission. |
| Identify a press at submission and again as it enters the queue. | The [event filter](https://wiki.libsdl.org/SDL3/SDL_SetEventFilter) or an earlier [watch](https://wiki.libsdl.org/SDL3/SDL_AddEventWatch) can insert a copy before the original. A temporary last watch stamps the exact press pointer, including on a recursive push. The push result still decides admission. Only failed cleanup searches for the first matching stamp. |
| The window owner controls filter and watch registration during submission. | Installing a nonempty filter visits pending events in SDL. Delegate the predecessor once, including on other threads. Keep a nonempty predecessor delegated until replacement or SDL shutdown to avoid replay. Ordinary runs install no script adapter. |
| A queued temporary string needs a single owner. | SDL transfers it to the first insertion. After a scripted text push, reject duplicate references and retain the first owner. Separate strings with equal contents remain valid. |

## Limits

| Boundary | Required evidence |
|---|---|
| The event loop may ignore a request or deliver it later. Taking a picker answer or setting private clipboard text proves only that step. | Observe the target window, picker caller or paste destination. Physical latency requires a separate [input measurement](https://github.com/Draiget/scfa-re/issues/1247). |
| The console reports synchronous failures on its own thread. Later commands on the same line can still run. A log substring can match a different request. | Check the handler's own output. For a [performance dump](../playing/PERFORMANCE_PANEL.md#for-scripts-and-agents), check the requested path and the new JSON file. |
| A racing log reader may still receive the warning. | Run the concurrent registration test with a race detector to check synchronization. |
| Native drivers can reconcile focus, buttons or modifiers against the desktop between pumps, including without automatic capture. SDL can combine devices into one source. | Verify the actual gesture on each target platform. The dummy driver proves only the common SDL path. Native dialogs, the separate tray thread and the standalone editor need their own checks. |
| The [Windows adapter](../../src/platform/windows/WindowsKeyMessageRepeat.h) retains the repeat flag on a native key message. Focus changes can reset SDL's keyboard state. | Check native repeat across focus changes on each platform. A new down event alone cannot distinguish a repeat from a fresh press. |
| A fractional wheel value can reach the window and still be rounded in the [shell](../../src/platform/shell/Shell.cpp) to units of 1/120 of a turn. | Observe the downstream wheel action separately. |

## How to change it

1. Add a failing action and its successful counterpart to the [focused tests](../../tests/shell/scripted-input/CMakeLists.txt). Check the remaining queue, the device state and the terminal log independently.
2. Keep the [source list](../../src/platform/sdl/scripted-input/sources.cmake) shared by the client and the test. For an SDL update, recheck the filter order, native mouse calls, temporary text ownership and queue capacity.
3. Build `scfa_scripted_input_tests` and run the `scripted_input` CTest entry. Run `shell_mouse` on Windows or `quit_queue` on POSIX clients for the window, capture, picker and console adapters. Repeat the related launcher, console and logging tests when changing those adapters.
