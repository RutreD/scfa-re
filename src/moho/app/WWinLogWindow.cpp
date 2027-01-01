// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/AppPrivate.h"
#include "legacy/thread/Mutex.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <optional>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string_view>

#include <SDL3/SDL.h>

#include "imgui.h"
#include "moho/app/WindowPlace.h"
#include "moho/ui/UiRuntimeTypes.h"
#include "platform/LocalTime.h"
#include "platform/Window.h"
#include "update/Utf8Path.h"

namespace
{
  constexpr std::size_t kMaxCommittedLogLines = 10000;
  constexpr std::uint32_t kCustomFilterCategoryBit = 1u << 4;
  constexpr std::uint32_t kWarningCategoryValue = 2u;
  constexpr std::uint32_t kErrorCategoryValue = 3u;
  constexpr std::size_t kReplayIndentWidth = 4uz;
  constexpr const char* kLogCategoryPreferenceKeys[] = {
    "Options.Log.Debug",
    "Options.Log.Info",
    "Options.Log.Warn",
    "Options.Log.Error",
    "Options.Log.Custom",
  };
  constexpr bool kLogCategoryPreferenceDefaults[] = {
    false,
    true,
    true,
    true,
    true,
  };
  constexpr const char* kLogFilterPreferenceKey = "Options.Log.Filter";
  constexpr const char* kLogFilterPreferenceDefault = "*DEBUG:";
  constexpr const char* kLogWordWrapPreferenceKey = "Options.Log.WordWrap";
  constexpr bool kLogWordWrapPreferenceDefault = true;
  constexpr const char* kLogTimestampsPreferenceKey = "Options.Log.Timestamps";
  constexpr bool kLogTimestampsPreferenceDefault = false;
  constexpr const char* kLogLightThemePreferenceKey = "Options.Log.LightTheme";
  constexpr bool kLogLightThemePreferenceDefault = false;
  constexpr const char* kLogFontSizePreferenceKey = "Options.Log.FontSize";
  constexpr int kLogFontSizeDefault = 15;
  constexpr int kLogFontSizeMin = 10;
  constexpr int kLogFontSizeMax = 32;
  constexpr const char* kLogWindowXPreferenceKey = "Windows.Log.x";
  constexpr const char* kLogWindowYPreferenceKey = "Windows.Log.y";
  constexpr const char* kLogWindowWidthPreferenceKey = "Windows.Log.width";
  constexpr const char* kLogWindowHeightPreferenceKey = "Windows.Log.height";
  constexpr std::int32_t kLogWindowGeometryFallback = -1;

  constexpr std::int32_t kLogWindowDefaultWidth = 640;
  constexpr std::int32_t kLogWindowDefaultHeight = 480;

  /**
   * The colour each category's lines are written in; the replayed context lines use the Info colour. Info was black on
   * the rich edit's white; the window is dark now, so Info is light grey.
   */
  [[nodiscard]] ImVec4 TextColourForCategory(
    const std::uint32_t category,
    const bool lightTheme
  )
  {
    if (lightTheme) {
      switch (category) {
      case 0u:
        return ImVec4(0.40f, 0.40f, 0.40f, 1.0f);
      case kWarningCategoryValue:
        return ImVec4(0.70f, 0.35f, 0.00f, 1.0f);
      case kErrorCategoryValue:
        return ImVec4(0.78f, 0.00f, 0.00f, 1.0f);
      default:
        return ImVec4(0.08f, 0.08f, 0.08f, 1.0f);
      }
    }
    switch (category) {
    case 0u:
      return ImVec4(0x80 / 255.0f, 0x80 / 255.0f, 0x80 / 255.0f, 1.0f);
    case kWarningCategoryValue:
      return ImVec4(0xF7 / 255.0f, 0xA1 / 255.0f, 0x00 / 255.0f, 1.0f);
    case kErrorCategoryValue:
      return ImVec4(1.0f, 0.0f, 0.0f, 1.0f);
    default:
      return ImVec4(0.86f, 0.86f, 0.86f, 1.0f);
    }
  }

  void PushSubtleButtonColors(
    const bool lightTheme,
    const bool transparentIdle
  )
  {
    const ImVec4 idle = transparentIdle
      ? ImVec4(0.0f, 0.0f, 0.0f, 0.0f)
      : (lightTheme ? ImVec4(0.0f, 0.0f, 0.0f, 0.06f) : ImVec4(1.0f, 1.0f, 1.0f, 0.06f));
    const ImVec4 hovered = lightTheme ? ImVec4(0.0f, 0.0f, 0.0f, 0.12f) : ImVec4(1.0f, 1.0f, 1.0f, 0.14f);
    const ImVec4 active = lightTheme ? ImVec4(0.0f, 0.0f, 0.0f, 0.20f) : ImVec4(1.0f, 1.0f, 1.0f, 0.22f);
    ImGui::PushStyleColor(ImGuiCol_Button, idle);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hovered);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, active);
  }

  [[nodiscard]] std::string Utf8Of(
    const std::wstring& text
  )
  {
    return scfa::STR_WideToUtf8(text.c_str()).c_str();
  }

  [[nodiscard]] moho::LogTimestamp CurrentLocalTimestamp() noexcept
  {
    const std::optional<std::tm> local = platform::LocalTime(std::time(nullptr));
    if (!local) {
      return {};
    }
    return moho::LogTimestamp{
      static_cast<std::uint8_t>(local->tm_hour),
      static_cast<std::uint8_t>(local->tm_min),
      static_cast<std::uint8_t>(local->tm_sec),
      true,
    };
  }

  void ShowHoveredTooltip(
    const char* const text
  )
  {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("%s", text);
    }
  }

  int ResizeFilterBuffer(
    ImGuiInputTextCallbackData* const data
  )
  {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
      auto* const text = static_cast<std::string*>(data->UserData);
      text->resize(static_cast<std::size_t>(data->BufTextLen));
      data->Buf = text->data();
    }
    return 0;
  }

  [[nodiscard]] std::string_view SeverityPrefixUtf8(
    const std::uint32_t category
  ) noexcept
  {
    switch (category) {
    case 0u:
      return "DEBUG: ";
    case kWarningCategoryValue:
      return "WARNING: ";
    case kErrorCategoryValue:
      return "ERROR: ";
    default:
      return "INFO: ";
    }
  }
} // namespace

/**
 * Constructs one wide stream/buffer helper used by log-window text formatting.
 */
moho::WWinLogTextBuilder::WWinLogTextBuilder() = default;

/**
 * Finalizes stream state and returns the accumulated wide text.
 */
const std::wstring& moho::WWinLogTextBuilder::Finalize() const noexcept
{
  return mText;
}

void moho::WWinLogTextBuilder::Clear() noexcept
{
  mText.clear();
  mFieldWidth = 0;
  mFillCodePoint = L' ';
  mLeftAlign = false;
}

/**
 * Emits one code-point with optional field-width padding and clears transient
 * width state.
 */
void moho::WWinLogTextBuilder::WriteCodePoint(
  const wchar_t codePoint
)
{
  const std::wstring oneCodePoint(1, codePoint);
  WriteWideText(oneCodePoint);
}

/**
 * Emits one wide string with optional field-width padding and clears transient
 * width state.
 */
void moho::WWinLogTextBuilder::WriteWideText(
  const std::wstring& text
)
{
  const std::size_t paddingCount = mFieldWidth > text.size() ? mFieldWidth - text.size() : 0;
  if (!mLeftAlign && paddingCount != 0) {
    mText.append(paddingCount, mFillCodePoint);
  }

  mText += text;

  if (mLeftAlign && paddingCount != 0) {
    mText.append(paddingCount, mFillCodePoint);
  }

  mFieldWidth = 0;
}

/**
 * Emits one UTF-8 fragment by widening it then appending with width behavior.
 */
void moho::WWinLogTextBuilder::WriteUtf8Text(
  const fa::string& text
)
{
  WriteWideText(scfa::STR_Utf8ToWide(text.c_str()));
}

/**
 * Emits one code point that was read from UTF-8.
 */
void moho::WWinLogTextBuilder::WriteDecodedCodePoint(
  const char32_t codePoint
)
{
  const scfa::CodePointUnits<wchar_t> units{codePoint};
  WriteWideText(std::wstring(units.data, units.count));
}

/**
 * Emits one run of space code-points.
 */
void moho::WWinLogTextBuilder::WriteSpaces(
  std::size_t count
)
{
  while (count > 0) {
    WriteCodePoint(L' ');
    --count;
  }
}

bool moho::CWinLogLine::IsReplayEntry() const noexcept
{
  return isReplayEntry != 0u;
}

const wchar_t* moho::CWinLogLine::SeverityPrefix() const noexcept
{
  switch (categoryMask) {
  case 0u:
    return L"DEBUG: ";
  case kWarningCategoryValue:
    return L"WARNING: ";
  case kErrorCategoryValue:
    return L"ERROR: ";
  default:
    return L"INFO: ";
  }
}

/**
 * Initializes the global log-target owner and auto-registers it with scfa logging.
 */
moho::CWinLogTarget::CWinLogTarget()
  : scfa::LogTarget(true)
{}

/**
 * Releases pending/committed vectors and tears down base log-target registration.
 */
moho::CWinLogTarget::~CWinLogTarget() = default;

/**
 * Appends one line record to the pending queue.
 */
void moho::CWinLogTarget::AppendPendingLine(
  const CWinLogLine& line
)
{
  mPendingLines.push_back(line);
}

/**
 * Returns committed line count.
 */
std::size_t moho::CWinLogTarget::CommittedLineCount() const
{
  return mCommittedLines.size();
}

const fa::vector<moho::CWinLogLine>& moho::CWinLogTarget::CommittedLines() const
{
  return mCommittedLines;
}

/**
 * Replaces committed-line storage with a copy of `nextCommittedLines`.
 */
void moho::CWinLogTarget::ReplaceCommittedLines(
  const fa::vector<CWinLogLine>& nextCommittedLines
)
{
  mCommittedLines = nextCommittedLines;
}

void moho::CWinLogTarget::ResetCommittedLinesFromReplayBuffer(
  const fa::vector<fa::string>& replayLines
)
{
  fa::mutex::scoped_lock scopedLock(lock);

  fa::vector<CWinLogLine> rebuiltLines;
  rebuiltLines.reserve(replayLines.size());
  for (std::size_t index = 0; index < replayLines.size(); ++index) {
    CWinLogLine replayLine{};
    replayLine.isReplayEntry = 1;
    replayLine.sequenceIndex = static_cast<std::uint32_t>(index);
    replayLine.categoryMask = 1;
    replayLine.text = replayLines[index];
    rebuiltLines.push_back(replayLine);
  }

  ReplaceCommittedLines(rebuiltLines);
}

/**
 * Merges pending lines into committed history and enforces the 10,000 line
 * cap.
 */
std::size_t moho::CWinLogTarget::MergePendingLines()
{
  fa::mutex::scoped_lock scopedLock(lock);

  return MergeIntoCappedLog(mCommittedLines, mPendingLines, kMaxCommittedLogLines);
}

/**
 * scfa::LogSeverity level, fa::string const &, fa::vector<fa::string> const &, int
 *
 * Queues replay/context lines plus the current line into the pending log queue.
 */
void moho::CWinLogTarget::OnMessage(
  const scfa::LogSeverity level,
  const fa::string& message,
  const fa::vector<fa::string>& context,
  const int previousDepth
)
{
  fa::mutex::scoped_lock scopedLock(lock);

  std::size_t replayStart = 0;
  if (previousDepth > 0) {
    replayStart = static_cast<std::size_t>(previousDepth);
  }
  if (replayStart > context.size()) {
    replayStart = context.size();
  }

  const std::uint32_t categoryMask = static_cast<std::uint32_t>(level);
  for (std::size_t index = replayStart; index < context.size(); ++index) {
    CWinLogLine replayLine{};
    replayLine.isReplayEntry = 1;
    replayLine.sequenceIndex = static_cast<std::uint32_t>(index);
    replayLine.categoryMask = categoryMask;
    replayLine.text = context[index];
    AppendPendingLine(replayLine);
  }

  CWinLogLine messageLine{};
  messageLine.isReplayEntry = 0;
  messageLine.sequenceIndex = static_cast<std::uint32_t>(context.size());
  messageLine.categoryMask = categoryMask;
  messageLine.timestamp = CurrentLocalTimestamp();
  messageLine.text = message;
  AppendPendingLine(messageLine);

  // Any thread may log, and the GUI thread ran OnTargetPendingLinesChanged for it. The window
  // merges on the main thread every frame.
  if (dialog != nullptr) {
    dialog->NotePendingLines();
  }
}

/**
 * Creates the "Moho Log" window. The check boxes and the filter start from the preferences, the window from its saved
 * geometry (Windows.Log.*), and the output is filled from the target's committed lines.
 */
moho::WWinLogWindow::WWinLogWindow()
  : platform::tools::ToolWindow("Moho Log", kLogWindowDefaultWidth, kLogWindowDefaultHeight)
  , mOwnerTarget(&sLogWindowTarget)
  , mPendingSave(std::make_shared<PendingSave>())
{
  IUserPrefs* const preferences = USER_GetPreferences();
  for (std::size_t index = 0; index < mCategoryChecks.size(); ++index) {
    mCategoryChecks[index] =
      preferences->GetBoolean(fa::string(kLogCategoryPreferenceKeys[index]), kLogCategoryPreferenceDefaults[index]);
  }
  const fa::string filter =
    preferences->GetString(fa::string(kLogFilterPreferenceKey), fa::string(kLogFilterPreferenceDefault));
  mFilterEdit = filter.c_str();
  mWordWrap = preferences->GetBoolean(fa::string(kLogWordWrapPreferenceKey), kLogWordWrapPreferenceDefault);
  mShowTimestamps = preferences->GetBoolean(fa::string(kLogTimestampsPreferenceKey), kLogTimestampsPreferenceDefault);
  mLightTheme = preferences->GetBoolean(fa::string(kLogLightThemePreferenceKey), kLogLightThemePreferenceDefault);
  mFontSize = std::clamp(
    preferences->GetInteger(fa::string(kLogFontSizePreferenceKey), kLogFontSizeDefault),
    kLogFontSizeMin,
    kLogFontSizeMax
  );

  mSavedHeight = preferences->GetInteger(fa::string(kLogWindowHeightPreferenceKey), kLogWindowGeometryFallback);
  mSavedWidth = preferences->GetInteger(fa::string(kLogWindowWidthPreferenceKey), kLogWindowGeometryFallback);
  mSavedY = preferences->GetInteger(fa::string(kLogWindowYPreferenceKey), kLogWindowGeometryFallback);
  mSavedX = preferences->GetInteger(fa::string(kLogWindowXPreferenceKey), kLogWindowGeometryFallback);
  if (mSavedX != kLogWindowGeometryFallback || mSavedY != kLogWindowGeometryFallback) {
    // The display it was on may be gone. The profile keeps the place there until the window is moved.
    const WindowArea place = PlaceOnDisplays({mSavedX, mSavedY, mSavedWidth, mSavedHeight});
    mSavedX = place.x;
    mSavedY = place.y;
  }
  SetBounds(mSavedX, mSavedY, mSavedWidth, mSavedHeight);
  // Every change to the output goes through AppendOutput or Clear, which ask for a frame; an idle
  // log window draws nothing (SDL's software renderer drew the whole window every game frame).
  SetIdleRefreshMs(0u);

  // wxDialog's constructor got no parent, so the 2.4.2 window library's dialog creation made the
  // app's top window (the main frame) its owner: the log window stayed above the game and had no
  // taskbar or Alt+Tab entry. Hovering the game still focuses it (WRenViewport::OnMouseEnter),
  // which activates the frame but no longer lifts it over the log.
  if (sMainWindow != nullptr) {
    SetOwner(sMainWindow->GetPlatformWindow());
  }
  // Its style, 0x20000840 (caption, system menu, resize border), had no minimize or maximize box.
  // A minimized owned window has no taskbar button and would sit as a bare title bar on the desktop.
  SetDialogFrame();

  RebuildVisibleLinesFromControls();
}

/**
 * Detaches from the log target.
 */
moho::WWinLogWindow::~WWinLogWindow()
{
  DetachFromTarget();
}

/**
 * Clears `mOwnerTarget->dialog` under the target lock.
 */
void moho::WWinLogWindow::DetachFromTarget()
{
  fa::mutex::scoped_lock scopedLock(mOwnerTarget->lock);
  if (mOwnerTarget->dialog == this) {
    mOwnerTarget->dialog = nullptr;
  }
}

/**
 * Stores each category check box and the filter text in the preferences, after the visible
 * lines were rebuilt from them.
 */
void moho::WWinLogWindow::SaveControls()
{
  IUserPrefs* const preferences = USER_GetPreferences();
  for (std::size_t index = 0; index < mCategoryChecks.size(); ++index) {
    preferences->SetBoolean(fa::string(kLogCategoryPreferenceKeys[index]), mCategoryChecks[index]);
  }
  preferences->SetString(fa::string(kLogFilterPreferenceKey), fa::string(CollapseLogWhitespace(mFilterEdit).c_str()));
  preferences->SetBoolean(fa::string(kLogWordWrapPreferenceKey), mWordWrap);
  preferences->SetBoolean(fa::string(kLogTimestampsPreferenceKey), mShowTimestamps);
  preferences->SetBoolean(fa::string(kLogLightThemePreferenceKey), mLightTheme);
  preferences->SetInteger(fa::string(kLogFontSizePreferenceKey), mFontSize);
}

/**
 * Stores the window's position in `Windows.Log.x` / `Windows.Log.y` and its size in
 * `Windows.Log.width` / `Windows.Log.height` when they change.
 */
void moho::WWinLogWindow::SaveGeometry()
{
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  if (!IsShown() || !GetBounds(x, y, width, height)) {
    return;
  }
  IUserPrefs* const preferences = USER_GetPreferences();
  if (x != mSavedX || y != mSavedY) {
    mSavedX = x;
    mSavedY = y;
    preferences->SetInteger(fa::string(kLogWindowXPreferenceKey), x);
    preferences->SetInteger(fa::string(kLogWindowYPreferenceKey), y);
  }
  if (width != mSavedWidth || height != mSavedHeight) {
    mSavedWidth = width;
    mSavedHeight = height;
    preferences->SetInteger(fa::string(kLogWindowWidthPreferenceKey), width);
    preferences->SetInteger(fa::string(kLogWindowHeightPreferenceKey), height);
  }
}

void moho::WWinLogWindow::ResetViewState(
  const bool preserveScrollAnchor
)
{
  if (preserveScrollAnchor) {
    PreserveScrollAnchorBeforeRebuild();
  } else {
    mScroll.pendingAnchor.reset();
    mScroll.forceEnd = false;
  }
  mOutput.clear();
  mUnshownLines = 0;
  ++mOutputGeneration;
  mSeverityCountsDirty = true;
  mSelection.Clear();
  mCaretWrapEndAffinity = false;
  mPreferredCaretX.reset();
  mWrap.rows.clear();
  mWrap.wrappedLineCount = 0;
  mWrap.dirty = true;
  mContextMenuLine.reset();
  mSelecting = false;
}

/**
 * Clears the output and resets the target's committed lines to the buffered replay context.
 */
void moho::WWinLogWindow::Clear()
{
  ResetViewState(false);
  mFirstVisibleLine = 0;
  mOwnerTarget->ResetCommittedLinesFromReplayBuffer(mBufferedLines);
  RequestRedraw();
}

void moho::WWinLogWindow::AppendOutput(
  const std::uint32_t styleCategory,
  const std::wstring& text
)
{
  // One entry per line, for drawing only what is in view.
  std::size_t start = 0;
  bool continuation = false;
  while (start < text.size()) {
    std::size_t end = text.find(L'\n', start);
    if (end == std::wstring::npos) {
      end = text.size();
    }
    mOutput.push_back(OutputLine{styleCategory, continuation, Utf8Of(text.substr(start, end - start))});
    continuation = true;
    start = end + 1;
  }
  // The target keeps 10,000 lines; the output keeps twice that before dropping its oldest.
  if (mOutput.size() > 2uz * kMaxCommittedLogLines) {
    constexpr std::size_t kDropCount = kMaxCommittedLogLines / 2uz;
    mOutput.erase(mOutput.begin(), mOutput.begin() + static_cast<std::ptrdiff_t>(kDropCount));
    mSelection.AdjustForFrontTrim(kDropCount);
    const auto shiftDragOrigin = [](LogTextPos& pos) noexcept {
      pos = (pos.line < kDropCount) ? LogTextPos{0uz, 0uz} : LogTextPos{pos.line - kDropCount, pos.byte};
    };
    shiftDragOrigin(mDragOriginStart);
    shiftDragOrigin(mDragOriginEnd);
    // The new first line may have been a continuation of a dropped line; it now starts its own block.
    if (!mOutput.empty()) {
      mOutput.front().isContinuation = false;
    }
    mWrap.dirty = true;
    mSelecting = false;
    mContextMenuLine.reset();
    mScroll.pendingAnchor.reset();
    if (mScroll.lastTop.pos.line < kDropCount) {
      mScroll.lastTop = {};
    } else {
      mScroll.lastTop.pos.line -= kDropCount;
    }
  }
  ++mOutputGeneration;
  mSeverityCountsDirty = true;
  mScroll.followEnd = true;
  RequestRedraw();
}
bool moho::WWinLogWindow::ShouldDisplayCommittedLine(
  const CWinLogLine& line
) const
{
  if (line.categoryMask < 32) {
    const std::uint32_t categoryBit = 1u << line.categoryMask;
    if ((mEnabledCategoriesMask & categoryBit) != 0u) {
      return true;
    }
  }

  if ((mEnabledCategoriesMask & kCustomFilterCategoryBit) == 0u) {
    return false;
  }

  const std::string_view prefix = SeverityPrefixUtf8(line.categoryMask);
  // What the window shows for the line: hidden timestamps don't match.
  const std::string displayText = mShowTimestamps && line.timestamp.valid
    ? std::format(
        "[{:02}:{:02}:{:02}] {}{}",
        line.timestamp.hour,
        line.timestamp.minute,
        line.timestamp.second,
        prefix,
        line.text.c_str()
      )
    : std::format("{}{}", prefix, line.text.c_str());
  const fa::string loweredRaw = scfa::STR_ToLower(line.text.c_str());
  const fa::string loweredDisplay = scfa::STR_ToLower(displayText.c_str());
  return MatchesLogFilterNormalized(mFilterNormalized, loweredRaw.c_str(), loweredDisplay.c_str());
}

std::wstring moho::WWinLogWindow::BuildReplayFlushText(
  const std::size_t startIndex
) const
{
  WWinLogTextBuilder replayBuilder{};
  for (std::size_t index = startIndex; index < mBufferedLines.size(); ++index) {
    replayBuilder.WriteSpaces(index * kReplayIndentWidth);
    replayBuilder.WriteUtf8Text(mBufferedLines[index]);
    replayBuilder.WriteCodePoint(L'\n');
  }

  return replayBuilder.Finalize();
}

std::wstring moho::WWinLogWindow::BuildFormattedCommittedLineText(
  const CWinLogLine& line
) const
{
  WWinLogTextBuilder lineBuilder{};
  std::size_t timestampWidth = 0uz;
  if (mShowTimestamps && line.timestamp.valid) {
    const std::string stamp =
      std::format("[{:02}:{:02}:{:02}] ", line.timestamp.hour, line.timestamp.minute, line.timestamp.second);
    timestampWidth = stamp.size();
    lineBuilder.WriteUtf8Text(fa::string(stamp.c_str()));
  }

  const std::wstring severityPrefix(line.SeverityPrefix());
  lineBuilder.WriteWideText(severityPrefix);

  const std::size_t continuationIndent =
    mBufferedLines.size() * kReplayIndentWidth + timestampWidth + severityPrefix.size();
  bool continuationLine = false;
  char32_t decodedCodePoint = 0;
  const char* cursor = scfa::STR_DecodeUtf8Char(line.text.c_str(), decodedCodePoint);
  while (decodedCodePoint != 0) {
    if (continuationLine) {
      lineBuilder.WriteSpaces(continuationIndent);
      continuationLine = false;
    }

    lineBuilder.WriteDecodedCodePoint(decodedCodePoint);
    if (decodedCodePoint == U'\n') {
      continuationLine = true;
    }

    cursor = scfa::STR_DecodeUtf8Char(cursor, decodedCodePoint);
  }

  if (!continuationLine) {
    lineBuilder.WriteCodePoint(L'\n');
  }

  return lineBuilder.Finalize();
}

/**
 * Reads the category mask and the lower-cased filter back from the controls, then refills the output from every
 * committed line with the control hidden (if it was shown), and scrolls it to the end.
 */
void moho::WWinLogWindow::RebuildVisibleLinesFromControls(
  const bool preserveScrollAnchor
)
{
  mEnabledCategoriesMask = 0;
  for (std::size_t index = 0; index < mCategoryChecks.size(); ++index) {
    if (mCategoryChecks[index]) {
      mEnabledCategoriesMask |= (1u << index);
    }
  }

  mFilterText = scfa::STR_ToLower(mFilterEdit.c_str());
  mFilterNormalized = CollapseLogWhitespace(mFilterText.c_str());

  // Paused, the lines that came in since stay out until it resumes.
  const std::size_t unshown = mPaused ? mUnshownLines : 0uz;
  ResetViewState(preserveScrollAnchor);
  RequestRedraw();
  mFirstVisibleLine = 0;
  mBufferedLines.clear();

  fa::mutex::scoped_lock scopedLock(mOwnerTarget->lock);
  const fa::vector<CWinLogLine>& committedLines = mOwnerTarget->CommittedLines();
  const std::size_t shownEnd = FirstUnshownLogLine(committedLines.size(), unshown);
  for (std::size_t index = 0; index < shownEnd; ++index) {
    AppendCommittedLine(committedLines[index]);
  }
  mUnshownLines = committedLines.size() - shownEnd;

  mScroll.followEnd = !preserveScrollAnchor || mScroll.atBottom;
}

/**
 * Applies one committed line against category/filter visibility and appends
 * replay/text output with preserved indentation behavior.
 */
void moho::WWinLogWindow::AppendCommittedLine(
  const CWinLogLine& line
)
{
  while (mBufferedLines.size() > line.sequenceIndex) {
    mBufferedLines.pop_back();
  }

  if (mFirstVisibleLine > mBufferedLines.size()) {
    mFirstVisibleLine = static_cast<std::uint32_t>(mBufferedLines.size());
  }

  if (line.IsReplayEntry()) {
    if (line.isReplayEntry == 1u) {
      mBufferedLines.push_back(line.text);
    }
    return;
  }

  if (!ShouldDisplayCommittedLine(line)) {
    return;
  }

  if (mFirstVisibleLine < mBufferedLines.size()) {
    const std::wstring replayText = BuildReplayFlushText(mFirstVisibleLine);

    mFirstVisibleLine = static_cast<std::uint32_t>(mBufferedLines.size());
    if (!replayText.empty()) {
      AppendOutput(1u, replayText);
    }
  }

  AppendOutput(line.categoryMask, BuildFormattedCommittedLineText(line));

  if (line.categoryMask >= kWarningCategoryValue && moho::CFG_GetArgOption("/edit", 0, nullptr)) {
    Show(true);
  }
}

/**
 * Merges pending lines into committed history, then appends the last lines it holds that the output doesn't have yet.
 * At the 10,000 line cap a merge drops as many old lines as it adds, so they're counted, not found by the size.
 */
void moho::WWinLogWindow::OnTargetPendingLinesChanged()
{
  CWinLogTarget* const target = mOwnerTarget;
  mUnshownLines += target->MergePendingLines();
  if (mPaused) {
    return;
  }
  fa::mutex::scoped_lock scopedLock(target->lock);
  const fa::vector<CWinLogLine>& lines = target->CommittedLines();
  for (std::size_t index = FirstUnshownLogLine(lines.size(), mUnshownLines); index < lines.size(); ++index) {
    AppendCommittedLine(lines[index]);
  }
  mUnshownLines = 0;
}

void moho::WWinLogWindow::Tick()
{
  if (mSaveInFlight && mPendingSave) {
    bool answered = false;
    std::string chosenPath;
    int chosenFilter = -1;
    {
      std::lock_guard<std::mutex> guard(mPendingSave->lock);
      if (mPendingSave->answered) {
        answered = true;
        chosenPath = std::move(mPendingSave->path);
        chosenFilter = mPendingSave->filterIndex;
        mPendingSave->answered = false;
        mPendingSave->path.clear();
        mPendingSave->filterIndex = -1;
      }
    }
    if (answered) {
      mSaveInFlight = false;
      if (!chosenPath.empty()) {
        WriteOutputToFile(chosenPath, chosenFilter);
      }
      RequestRedraw();
    }
  }
  // Paused, the lines still go into the target's capped history; resuming appends the ones not shown.
  bool pending = false;
  {
    fa::mutex::scoped_lock scopedLock(mOwnerTarget->lock);
    pending = mLinesPending;
    mLinesPending = false;
  }
  if (pending || (!mPaused && mUnshownLines != 0uz)) {
    OnTargetPendingLinesChanged();
  }
  SaveGeometry();
}

void moho::WWinLogWindow::CopySelectionToClipboard() const
{
  const std::string selected = mSelection.ExtractText(mOutput.size(), [&](const std::size_t lineIndex) {
    return std::string_view(mOutput[lineIndex].utf8);
  });
  if (!selected.empty()) {
    ImGui::SetClipboardText(selected.c_str());
  }
}

void moho::WWinLogWindow::CopyAllToClipboard() const
{
  if (mOutput.empty()) {
    return;
  }
  std::string all;
  for (std::size_t index = 0uz; index < mOutput.size(); ++index) {
    if (index != 0uz) {
      all += '\n';
    }
    all += mOutput[index].utf8;
  }
  ImGui::SetClipboardText(all.c_str());
}

void moho::WWinLogWindow::CopyLineToClipboard(
  const std::size_t lineIndex
) const
{
  if (lineIndex >= mOutput.size()) {
    return;
  }
  ImGui::SetClipboardText(mOutput[lineIndex].utf8.c_str());
}

void moho::WWinLogWindow::CopyLogBlockToClipboard(
  const std::size_t lineIndex
) const
{
  if (lineIndex >= mOutput.size()) {
    return;
  }
  const auto [blockStart, blockEnd] = FindLogBlockRange(mOutput.size(), lineIndex, [&](const std::size_t i) noexcept {
    return mOutput[i].styleCategory;
  }, [&](const std::size_t i) noexcept {
    return mOutput[i].isContinuation;
  }, [&](const std::size_t i) noexcept -> std::string_view {
    return mOutput[i].utf8;
  });
  std::string text;
  for (std::size_t i = blockStart; i <= blockEnd; ++i) {
    if (i > blockStart) {
      text += '\n';
    }
    text += mOutput[i].utf8;
  }
  ImGui::SetClipboardText(text.c_str());
}

void moho::WWinLogWindow::SelectAllOutput()
{
  if (mOutput.empty()) {
    return;
  }
  mSelection.SelectAll(mOutput.size(), mOutput.back().utf8.size());
  mCaretWrapEndAffinity = false;
  mPreferredCaretX.reset();
  mSelecting = false;
}

void moho::WWinLogWindow::RefreshSeverityCounts()
{
  if (!mSeverityCountsDirty) {
    return;
  }
  mWarnBlockCount = 0uz;
  mErrorBlockCount = 0uz;
  const auto getCategory = [&](const std::size_t i) noexcept {
    return mOutput[i].styleCategory;
  };
  const auto getIsContinuation = [&](const std::size_t i) noexcept {
    return mOutput[i].isContinuation;
  };
  const auto getLine = [&](const std::size_t i) noexcept -> std::string_view {
    return mOutput[i].utf8;
  };
  for (std::size_t i = 0uz; i < mOutput.size(); ++i) {
    if (
      mOutput[i].styleCategory == kWarningCategoryValue &&
      IsSeverityBlockStart(i, kWarningCategoryValue, getCategory, getIsContinuation, getLine)
    ) {
      ++mWarnBlockCount;
    } else if (
      mOutput[i].styleCategory == kErrorCategoryValue &&
      IsSeverityBlockStart(i, kErrorCategoryValue, getCategory, getIsContinuation, getLine)
    ) {
      ++mErrorBlockCount;
    }
  }
  mSeverityCountsDirty = false;
}

void moho::WWinLogWindow::JumpToSeverityBlock(
  const std::uint32_t targetCategory,
  const bool forward
)
{
  if (mOutput.empty()) {
    return;
  }
  const std::optional<std::size_t> targetLine = FindNextSeverityBlock(
    mOutput.size(),
    mSelection.Cursor().line,
    mSelection.HasCaret(),
    targetCategory,
    forward,
    [&](const std::size_t i) noexcept {
    return mOutput[i].styleCategory;
  },
    [&](const std::size_t i) noexcept {
    return mOutput[i].isContinuation;
  },
    [&](const std::size_t i) noexcept -> std::string_view {
    return mOutput[i].utf8;
  }
  );
  if (!targetLine.has_value()) {
    return;
  }
  mSelection.SetCaret(LogTextPos{*targetLine, 0uz});
  mCaretWrapEndAffinity = false;
  mPreferredCaretX.reset();
  mSelecting = false;
  mScroll.jumpToCaret = true;
  mScroll.followEnd = false;
  mScroll.forceEnd = false;
  RequestRedraw();
}

void moho::WWinLogWindow::PreserveScrollAnchorBeforeRebuild()
{
  if (mScroll.atBottom) {
    mScroll.forceEnd = true;
    mScroll.pendingAnchor.reset();
  } else if (!mOutput.empty()) {
    mScroll.pendingAnchor = mScroll.lastTop;
  }
}

void moho::WWinLogWindow::SetFontSize(
  const int nextSize
)
{
  const int clamped = std::clamp(nextSize, kLogFontSizeMin, kLogFontSizeMax);
  if (clamped == mFontSize) {
    return;
  }
  PreserveScrollAnchorBeforeRebuild();
  mFontSize = clamped;
  mWrap.dirty = true;
  mPreferredCaretX.reset();
  SaveControls();
  RequestRedraw();
}

void moho::WWinLogWindow::ApplyTheme()
{
  if (mAppliedLightTheme.has_value() && *mAppliedLightTheme == mLightTheme) {
    return;
  }
  ImGuiStyle& style = ImGui::GetStyle();
  if (mLightTheme) {
    ImGui::StyleColorsLight(&style);
    style.FrameBorderSize = 1.0f;
    style.Colors[ImGuiCol_Border] = ImVec4(0.60f, 0.60f, 0.60f, 0.70f);
    style.Colors[ImGuiCol_TextSelectedBg] = ImVec4(0.20f, 0.56f, 0.98f, 0.42f);
  } else {
    ImGui::StyleColorsDark(&style);
    style.FrameBorderSize = 0.0f;
  }
  style.WindowPadding = ImVec2(6.0f, 3.0f);
  mAppliedLightTheme = mLightTheme;
  RequestRedraw();
}

void moho::WWinLogWindow::DrawMenuBar()
{
  if (!ImGui::BeginMenuBar()) {
    return;
  }

  if (ImGui::BeginMenu("File")) {
    if (ImGui::MenuItem("Save Log As...", "Ctrl+S", false, !mOutput.empty() && !mSaveInFlight)) {
      ShowSaveLogDialog();
    }
    if (ImGui::MenuItem("Clear", nullptr, false, !mOutput.empty())) {
      Clear();
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Close", "Esc")) {
      Show(false);
    }
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Edit")) {
    if (ImGui::MenuItem("Copy", "Ctrl+C", false, mSelection.HasSelection())) {
      CopySelectionToClipboard();
    }
    if (ImGui::MenuItem("Copy All", nullptr, false, !mOutput.empty())) {
      CopyAllToClipboard();
    }
    if (ImGui::MenuItem("Select All", "Ctrl+A", false, !mOutput.empty())) {
      SelectAllOutput();
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Pause Output", nullptr, &mPaused)) {
      if (!mPaused) {
        RequestRedraw();
      }
    }
    if (ImGui::MenuItem("Jump to Bottom", nullptr, false, !mScroll.atBottom && !mOutput.empty())) {
      mScroll.forceEnd = true;
      mScroll.pendingAnchor.reset();
      RequestRedraw();
    }
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Settings")) {
    if (ImGui::MenuItem("Word Wrap", nullptr, &mWordWrap)) {
      PreserveScrollAnchorBeforeRebuild();
      mWrap.dirty = true;
      mPreferredCaretX.reset();
      SaveControls();
      RequestRedraw();
    }
    if (ImGui::MenuItem("Show Timestamps", nullptr, &mShowTimestamps)) {
      RebuildVisibleLinesFromControls(true);
      SaveControls();
      RequestRedraw();
    }
    if (ImGui::MenuItem("Light Theme", nullptr, &mLightTheme)) {
      ApplyTheme();
      SaveControls();
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Zoom In", "Ctrl+=", false, mFontSize < kLogFontSizeMax)) {
      SetFontSize(mFontSize + 1);
    }
    if (ImGui::MenuItem("Zoom Out", "Ctrl+-", false, mFontSize > kLogFontSizeMin)) {
      SetFontSize(mFontSize - 1);
    }
    if (ImGui::MenuItem("Reset Font Size", "Ctrl+0", false, mFontSize != kLogFontSizeDefault)) {
      SetFontSize(kLogFontSizeDefault);
    }
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Help")) {
    (void)ImGui::MenuItem("Select text", "Drag / 2x Word / 3x Line / Shift+Click", false, false);
    (void)ImGui::MenuItem("Move caret / select", "Arrows / Ctrl+Arrows / Home / End / PgUp / PgDn", false, false);
    (void)ImGui::MenuItem("Clipboard", "Ctrl+C / Ctrl+A / Esc", false, false);
    (void)ImGui::MenuItem("Line / error block", "Right-click in log", false, false);
    (void)ImGui::MenuItem("Save log to file", "Ctrl+S", false, false);
    (void)ImGui::MenuItem("Zoom font", "Ctrl+Wheel / Ctrl+= / Ctrl+- / Ctrl+0", false, false);
    (void)ImGui::MenuItem("Jump Warn / Err", "Click (next) / Shift or Right-click (prev)", false, false);
    (void)ImGui::MenuItem("Close the window", "Esc / The key that opens it", false, false);
    ImGui::EndMenu();
  }

  const ImGuiStyle& style = ImGui::GetStyle();
  const char* const pauseLabel = mPaused ? "Paused" : "Pause";
  const float pauseWidth = ImGui::CalcTextSize(pauseLabel).x + style.FramePadding.x * 2.0f;
  const float clearWidth = ImGui::CalcTextSize("Clear").x + style.FramePadding.x * 2.0f;
  const float groupWidth = pauseWidth + style.ItemSpacing.x + clearWidth;
  const float targetRightX = ImGui::GetWindowWidth() - style.WindowPadding.x - groupWidth;
  if (targetRightX > ImGui::GetCursorPosX() + style.ItemSpacing.x) {
    ImGui::SetCursorPosX(targetRightX);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);

    const bool wasPaused = mPaused;
    PushSubtleButtonColors(mLightTheme, !wasPaused);
    if (wasPaused) {
      ImGui::PushStyleColor(ImGuiCol_Text, TextColourForCategory(kWarningCategoryValue, mLightTheme));
    }
    if (ImGui::Button(pauseLabel)) {
      mPaused = !mPaused;
      RequestRedraw();
    }
    if (wasPaused) {
      ImGui::PopStyleColor();
    }
    ImGui::PopStyleColor(3);
    ShowHoveredTooltip("Pause incoming log updates");

    ImGui::BeginDisabled(mOutput.empty());
    PushSubtleButtonColors(mLightTheme, true);
    if (ImGui::Button("Clear")) {
      Clear();
    }
    ImGui::PopStyleColor(3);
    ShowHoveredTooltip("Clear visible log lines");
    ImGui::EndDisabled();

    ImGui::PopStyleVar();
  }

  ImGui::EndMenuBar();
}

void moho::WWinLogWindow::ShowSaveLogDialog()
{
  if (mSaveInFlight || mOutput.empty()) {
    return;
  }

  {
    std::lock_guard<std::mutex> guard(mPendingSave->lock);
    mPendingSave->answered = false;
    mPendingSave->path.clear();
    mPendingSave->filterIndex = -1;
  }
  mSaveInFlight = true;

  static const SDL_DialogFileFilter kLogFilters[] = {
    {"Log file (*.log;*.txt)", "log;txt"},
    {"All files (*.*)", "*"},
  };
  struct Asked
  {
    std::shared_ptr<PendingSave> save;
    platform::window::OwnDialog open;
  };
  auto* const holder = new Asked{.save = mPendingSave, .open = {}};
  const SDL_DialogFileCallback callback =
    [](void* const userdata, const char* const* const fileList, const int filter) {
    const std::unique_ptr<Asked> asked(static_cast<Asked*>(userdata));
    std::lock_guard<std::mutex> guard(asked->save->lock);
    asked->save->path = (fileList != nullptr && fileList[0] != nullptr) ? fileList[0] : "";
    asked->save->filterIndex = filter;
    asked->save->answered = true;
  };

  const SDL_PropertiesID properties = SDL_CreateProperties();
  (void)SDL_SetPointerProperty(
    properties, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, const_cast<SDL_DialogFileFilter*>(kLogFilters)
  );
  (void)SDL_SetNumberProperty(properties, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, 2);
  (void)SDL_SetStringProperty(properties, SDL_PROP_FILE_DIALOG_TITLE_STRING, "Save Moho Log");
  // Modal for the log window, so it opens over it rather than behind the game that owns it.
  (void)SDL_SetPointerProperty(properties, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, SdlWindow());
  if (!mLastSaveDir.empty()) {
    (void)SDL_SetStringProperty(properties, SDL_PROP_FILE_DIALOG_LOCATION_STRING, mLastSaveDir.c_str());
  }
  (void)SDL_SetBooleanProperty(properties, SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, false);
  SDL_ShowFileDialogWithProperties(SDL_FILEDIALOG_SAVEFILE, callback, holder, properties);
  SDL_DestroyProperties(properties);
}

void moho::WWinLogWindow::WriteOutputToFile(
  const std::string& utf8Path,
  const int selectedFilter
)
{
  std::filesystem::path filePath = PathFromUtf8(utf8Path);
  if (selectedFilter != 1 && !filePath.has_extension() && !filePath.filename().empty()) {
    filePath += ".log";
  }
  const std::string resolvedPath = PathToUtf8(filePath);
  std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
  if (!out) {
    scfa::Warnf("Moho Log: failed to save \"%s\"", resolvedPath.c_str());
    return;
  }
  for (const OutputLine& line : mOutput) {
    out.write(line.utf8.data(), static_cast<std::streamsize>(line.utf8.size()));
    out.put('\n');
  }
  out.flush();
  if (!out) {
    scfa::Warnf("Moho Log: failed to write \"%s\"", resolvedPath.c_str());
    return;
  }
  if (std::string parent = PathToUtf8(filePath.parent_path()); !parent.empty()) {
    mLastSaveDir = std::move(parent);
  }
}

void moho::WWinLogWindow::DrawFilterBar()
{
  static const char* const kCategoryLabels[] = {"Debug", "Info", "Warn", "Error", "Custom"};
  bool changed = false;
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Show");
  ImGui::SameLine();
  for (std::size_t index = 0; index < mCategoryChecks.size(); ++index) {
    changed |= ImGui::Checkbox(kCategoryLabels[index], &mCategoryChecks[index]);
    ImGui::SameLine();
  }
  const ImGuiStyle& style = ImGui::GetStyle();
  const bool hasFilterText = !mFilterEdit.empty();
  const float clearWidth = ImGui::CalcTextSize("x").x + style.FramePadding.x * 2.0f;
  ImGui::SetNextItemWidth(hasFilterText ? -(clearWidth + style.ItemSpacing.x) : -1.0f);
  changed |= ImGui::InputTextWithHint(
    "##filter",
    "Filter (Custom)...",
    mFilterEdit.data(),
    mFilterEdit.capacity() + 1uz,
    ImGuiInputTextFlags_CallbackResize,
    &ResizeFilterBuffer,
    &mFilterEdit
  );
  if (hasFilterText) {
    ImGui::SameLine();
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    PushSubtleButtonColors(mLightTheme, false);
    if (ImGui::Button("x")) {
      mFilterEdit.clear();
      changed = true;
    }
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar();
    ShowHoveredTooltip("Clear filter");
  }
  if (changed) {
    RebuildVisibleLinesFromControls(false);
    SaveControls();
  }
}

bool moho::WWinLogWindow::ClosesWithKey(
  const int virtualKey,
  const std::uint32_t modifiers
)
{
  if (virtualKey == VK_ESCAPE && modifiers == 0u) {
    // First what it closes in the window: a menu, the filter's editing, the selection.
    return !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) && !ImGui::IsAnyItemActive() &&
      !mSelection.HasSelection();
  }
  const bool types = (modifiers & (platform::window::kModifierControl | platform::window::kModifierAlt)) == 0u &&
    (virtualKey < VK_F1 || virtualKey > VK_F24);
  if (types && ImGui::GetIO().WantTextInput) {
    return false; // a letter of the filter
  }
  return IN_KeyRunsCommand(virtualKey, modifiers, "WIN_ToggleLogDialog");
}

void moho::WWinLogWindow::HandleWindowShortcuts()
{
  if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) || ImGui::IsAnyItemActive()) {
    return;
  }
  if (
    ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C) || ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Insert)
  ) {
    if (mSelection.HasSelection()) {
      CopySelectionToClipboard();
    }
  } else if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_A)) {
    SelectAllOutput();
  } else if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)) {
    ShowSaveLogDialog();
  } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    if (mSelection.HasSelection()) {
      mSelection.Clear();
      mCaretWrapEndAffinity = false;
      mPreferredCaretX.reset();
      mSelecting = false;
    }
  } else if (ImGui::GetIO().KeyCtrl) {
    if (ImGui::IsKeyPressed(ImGuiKey_Equal, true) || ImGui::IsKeyPressed(ImGuiKey_KeypadAdd, true)) {
      SetFontSize(mFontSize + 1);
    } else if (ImGui::IsKeyPressed(ImGuiKey_Minus, true) || ImGui::IsKeyPressed(ImGuiKey_KeypadSubtract, true)) {
      SetFontSize(mFontSize - 1);
    } else if (ImGui::IsKeyPressed(ImGuiKey_0, false) || ImGui::IsKeyPressed(ImGuiKey_Keypad0, false)) {
      SetFontSize(kLogFontSizeDefault);
    }
  }
}

void moho::WWinLogWindow::DrawOutputContextMenu()
{
  if (!ImGui::BeginPopupContextWindow("##output_ctx", ImGuiPopupFlags_MouseButtonRight)) {
    return;
  }
  const bool hasTargetLine = mContextMenuLine.has_value() && *mContextMenuLine < mOutput.size();
  bool hasLogBlock = false;
  if (hasTargetLine) {
    const std::size_t lineIndex = *mContextMenuLine;
    const auto [blockStart, blockEnd] = FindLogBlockRange(mOutput.size(), lineIndex, [&](const std::size_t i) noexcept {
      return mOutput[i].styleCategory;
    }, [&](const std::size_t i) noexcept {
      return mOutput[i].isContinuation;
    }, [&](const std::size_t i) noexcept -> std::string_view {
      return mOutput[i].utf8;
    });
    hasLogBlock = (mOutput[lineIndex].styleCategory >= kWarningCategoryValue) || (blockStart < blockEnd);
  }

  if (ImGui::MenuItem("Copy", "Ctrl+C", false, mSelection.HasSelection())) {
    CopySelectionToClipboard();
  }
  if (ImGui::MenuItem("Copy Line", nullptr, false, hasTargetLine)) {
    CopyLineToClipboard(*mContextMenuLine);
  }
  if (ImGui::MenuItem("Copy Error Block", nullptr, false, hasLogBlock)) {
    CopyLogBlockToClipboard(*mContextMenuLine);
  }
  if (ImGui::MenuItem("Copy All", nullptr, false, !mOutput.empty())) {
    CopyAllToClipboard();
  }
  if (ImGui::MenuItem("Select All", "Ctrl+A", false, !mOutput.empty())) {
    SelectAllOutput();
  }
  ImGui::Separator();
  if (ImGui::BeginMenu("Zoom")) {
    if (ImGui::MenuItem("Zoom In", "Ctrl+=", false, mFontSize < kLogFontSizeMax)) {
      SetFontSize(mFontSize + 1);
    }
    if (ImGui::MenuItem("Zoom Out", "Ctrl+-", false, mFontSize > kLogFontSizeMin)) {
      SetFontSize(mFontSize - 1);
    }
    if (ImGui::MenuItem("Reset", "Ctrl+0", false, mFontSize != kLogFontSizeDefault)) {
      SetFontSize(kLogFontSizeDefault);
    }
    ImGui::EndMenu();
  }
  ImGui::Separator();
  if (ImGui::MenuItem("Clear", nullptr, false, !mOutput.empty())) {
    Clear();
  }
  ImGui::EndPopup();
}

void moho::WWinLogWindow::DrawOutputPane(
  const float statusBarHeight
)
{
  ImGuiWindowFlags childFlags = ImGuiWindowFlags_NoNavInputs;
  if (!mWordWrap) {
    childFlags |= ImGuiWindowFlags_HorizontalScrollbar;
  }
  if (ImGui::GetIO().KeyCtrl) {
    childFlags |= ImGuiWindowFlags_NoScrollWithMouse;
  }

  const bool lightOutputBg = mLightTheme;
  if (lightOutputBg) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
  }
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
  if (ImGui::BeginChild("##output", ImVec2(0.0f, -statusBarHeight), ImGuiChildFlags_Borders, childFlags)) {
    const ImVec2 winPos = ImGui::GetWindowPos();
    const ImVec2 winSize = ImGui::GetWindowSize();
    const ImGuiStyle& style = ImGui::GetStyle();
    const float scrollbarV = (ImGui::GetScrollMaxY() > 0.0f) ? style.ScrollbarSize : 0.0f;
    const float scrollbarH = (ImGui::GetScrollMaxX() > 0.0f) ? style.ScrollbarSize : 0.0f;
    const ImVec2 viewMin(winPos.x + style.WindowBorderSize, winPos.y + style.WindowBorderSize);
    const ImVec2 viewMax(
      winPos.x + winSize.x - style.WindowBorderSize - scrollbarV,
      winPos.y + winSize.y - style.WindowBorderSize - scrollbarH
    );

    const bool mouseInContent = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(viewMin, viewMax, true);
    if (mouseInContent && ImGui::GetIO().KeyCtrl && ImGui::GetIO().MouseWheel != 0.0f) {
      SetFontSize(mFontSize + (ImGui::GetIO().MouseWheel > 0.0f ? 1 : -1));
    }

    ImGui::PushFont(nullptr, static_cast<float>(mFontSize));

    const bool atEnd = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f;
    const ImVec2 contentOrigin = ImGui::GetCursorScreenPos();
    const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
    const float textHeight = ImGui::GetTextLineHeight();
    ImFont* const font = ImGui::GetFont();
    const float fontSize = ImGui::GetFontSize();
    const auto measurePrefixLen = [&](const std::string_view text, const std::size_t prefixLen) noexcept {
      if (prefixLen == 0uz) {
        return 0.0f;
      }
      return font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text.data(), text.data() + prefixLen).x;
    };
    const float spaceWidth = measurePrefixLen(" ", 1uz);

    if (mWordWrap) {
      const float wrapWidth =
        (std::max)(fontSize * 4.0f,
                   winSize.x - 2.0f * (style.WindowBorderSize + style.WindowPadding.x) - style.ScrollbarSize - 4.0f);
      const auto findFitEnd = [&](const std::string_view remaining) -> std::size_t {
        const char* outRemaining = nullptr;
        (void)font->CalcTextSizeA(
          fontSize, wrapWidth, 0.0f, remaining.data(), remaining.data() + remaining.size(), &outRemaining
        );
        return (outRemaining != nullptr) ? static_cast<std::size_t>(outRemaining - remaining.data()) : remaining.size();
      };
      const bool wrapWidthChanged = std::abs(wrapWidth - mWrap.lastWrapWidth) > 1.0f;
      const bool fontSizeChanged = std::abs(fontSize - mWrap.lastFontSize) > 0.01f;
      if ((wrapWidthChanged || fontSizeChanged) && !mWrap.dirty) {
        PreserveScrollAnchorBeforeRebuild();
      }
      if (mWrap.dirty || wrapWidthChanged || fontSizeChanged) {
        mWrap.rows.clear();
        for (std::size_t lineIndex = 0; lineIndex < mOutput.size(); ++lineIndex) {
          WrapLogLineUtf8(lineIndex, mOutput[lineIndex].utf8, findFitEnd, mWrap.rows);
        }
        mWrap.wrappedLineCount = mOutput.size();
        mWrap.lastWrapWidth = wrapWidth;
        mWrap.lastFontSize = fontSize;
        mWrap.dirty = false;
      } else if (mWrap.wrappedLineCount < mOutput.size()) {
        for (std::size_t lineIndex = mWrap.wrappedLineCount; lineIndex < mOutput.size(); ++lineIndex) {
          WrapLogLineUtf8(lineIndex, mOutput[lineIndex].utf8, findFitEnd, mWrap.rows);
        }
        mWrap.wrappedLineCount = mOutput.size();
      }
    }

    const std::size_t visualRowCount = mWordWrap ? mWrap.rows.size() : mOutput.size();
    const auto visualRowAt = [&](const std::size_t visualRow) noexcept -> WrappedLogRow {
      if (mWordWrap) {
        return mWrap.rows[visualRow];
      }
      return WrappedLogRow{visualRow, 0uz, mOutput[visualRow].utf8.size(), true};
    };
    const auto findVisualRow = [&](const LogTextPos pos, const bool preferEnd) noexcept -> std::size_t {
      if (visualRowCount == 0uz) {
        return 0uz;
      }
      if (mWordWrap) {
        return FindVisualRowForPos(mWrap.rows, pos, preferEnd);
      }
      return (std::min)(pos.line, visualRowCount - 1uz);
    };
    const auto segmentView = [&](const WrappedLogRow& row) noexcept -> std::string_view {
      return std::string_view(mOutput[row.logicalLine].utf8).substr(row.byteStart, row.byteEnd - row.byteStart);
    };

    if (mScroll.pendingAnchor.has_value() && visualRowCount > 0uz) {
      const ScrollAnchor anchor = *mScroll.pendingAnchor;
      const std::size_t anchorRow = findVisualRow(anchor.pos, false);
      const float visibleH = (std::max)(rowHeight, viewMax.y - viewMin.y - style.WindowPadding.y * 2.0f);
      const float maxScrollY = (std::max)(0.0f, static_cast<float>(visualRowCount) * rowHeight - visibleH);
      const float targetScroll = static_cast<float>(anchorRow) * rowHeight + anchor.subRowOffset;
      ImGui::SetScrollY((std::clamp)(targetScroll, 0.0f, maxScrollY));
      mScroll.pendingAnchor.reset();
    }

    struct HitTestResult
    {
      LogTextPos pos{};
      bool atWrappedSegmentEnd = false;
    };
    const auto hitTestMouse = [&](const ImVec2 mousePos) -> HitTestResult {
      if (visualRowCount == 0uz) {
        return {};
      }
      const float relY = mousePos.y - contentOrigin.y;
      const std::size_t visualRow =
        (relY <= 0.0f) ? 0uz : (std::min)(static_cast<std::size_t>(relY / rowHeight), visualRowCount - 1uz);
      const WrappedLogRow row = visualRowAt(visualRow);
      const std::string_view segment = segmentView(row);
      const float localX = mousePos.x - contentOrigin.x;
      const std::size_t segByte = FindUtf8ByteOffsetAtX(segment, localX, [&](const std::size_t prefixLen) {
        return measurePrefixLen(segment, prefixLen);
      });
      return HitTestResult{
        LogTextPos{row.logicalLine, row.byteStart + segByte},
        !row.isLastSegment && segByte == segment.size(),
      };
    };

    if (mouseInContent || mSelecting) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
    }

    if (mouseInContent && visualRowCount > 0uz && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      mContextMenuLine = hitTestMouse(ImGui::GetMousePos()).pos.line;
    }

    if (mouseInContent && visualRowCount > 0uz && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      ImGui::SetWindowFocus();
      const HitTestResult hit = hitTestMouse(ImGui::GetMousePos());
      const int clickCount = ImGui::GetMouseClickedCount(ImGuiMouseButton_Left);
      if (clickCount >= 3) {
        mDragOriginStart = LogTextPos{hit.pos.line, 0uz};
        mDragOriginEnd = LogTextPos{hit.pos.line, mOutput[hit.pos.line].utf8.size()};
        mSelection.SetRange(mDragOriginStart, mDragOriginEnd);
        mDragMode = LogSelectionDragMode::Line;
        mCaretWrapEndAffinity = false;
        mSelecting = true;
      } else if (clickCount == 2) {
        const auto [wordStart, wordEnd] = FindWordBoundsUtf8(mOutput[hit.pos.line].utf8, hit.pos.byte);
        mDragOriginStart = LogTextPos{hit.pos.line, wordStart};
        mDragOriginEnd = LogTextPos{hit.pos.line, wordEnd};
        mSelection.SetRange(mDragOriginStart, mDragOriginEnd);
        mDragMode = LogSelectionDragMode::Word;
        mCaretWrapEndAffinity = false;
        mSelecting = true;
      } else if (ImGui::GetIO().KeyShift && mSelection.HasCaret()) {
        mSelection.ExtendTo(hit.pos);
        mDragMode = LogSelectionDragMode::Character;
        mCaretWrapEndAffinity = hit.atWrappedSegmentEnd;
        mSelecting = true;
      } else {
        mSelection.SetCaret(hit.pos);
        mDragMode = LogSelectionDragMode::Character;
        mCaretWrapEndAffinity = hit.atWrappedSegmentEnd;
        mSelecting = true;
      }
      mPreferredCaretX.reset();
    }

    if (mSelecting) {
      if (visualRowCount > 0uz && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const ImVec2 mousePos = ImGui::GetMousePos();
        if (mousePos.y < viewMin.y) {
          const float delta = (std::max)(2.0f, (std::min)(40.0f, viewMin.y - mousePos.y) * 0.5f);
          const float nextY = (std::max)(0.0f, ImGui::GetScrollY() - delta);
          if (nextY != ImGui::GetScrollY()) {
            ImGui::SetScrollY(nextY);
            RequestRedraw();
          }
        } else if (mousePos.y > viewMax.y) {
          const float delta = (std::max)(2.0f, (std::min)(40.0f, mousePos.y - viewMax.y) * 0.5f);
          const float nextY = (std::min)(ImGui::GetScrollMaxY(), ImGui::GetScrollY() + delta);
          if (nextY != ImGui::GetScrollY()) {
            ImGui::SetScrollY(nextY);
            RequestRedraw();
          }
        }
        if (mousePos.x < viewMin.x) {
          const float delta = (std::max)(2.0f, (std::min)(40.0f, viewMin.x - mousePos.x) * 0.5f);
          const float nextX = (std::max)(0.0f, ImGui::GetScrollX() - delta);
          if (nextX != ImGui::GetScrollX()) {
            ImGui::SetScrollX(nextX);
            RequestRedraw();
          }
        } else if (mousePos.x > viewMax.x) {
          const float delta = (std::max)(2.0f, (std::min)(40.0f, mousePos.x - viewMax.x) * 0.5f);
          const float nextX = (std::min)(ImGui::GetScrollMaxX(), ImGui::GetScrollX() + delta);
          if (nextX != ImGui::GetScrollX()) {
            ImGui::SetScrollX(nextX);
            RequestRedraw();
          }
        }

        const HitTestResult hit = hitTestMouse(mousePos);
        if (mDragMode == LogSelectionDragMode::Line) {
          if (hit.pos.line < mDragOriginStart.line) {
            mSelection.SetRange(mDragOriginEnd, LogTextPos{hit.pos.line, 0uz});
          } else if (hit.pos.line > mDragOriginEnd.line) {
            mSelection.SetRange(mDragOriginStart, LogTextPos{hit.pos.line, mOutput[hit.pos.line].utf8.size()});
          } else {
            mSelection.SetRange(mDragOriginStart, mDragOriginEnd);
          }
          mCaretWrapEndAffinity = false;
        } else if (mDragMode == LogSelectionDragMode::Word) {
          const auto [wordStart, wordEnd] = FindWordBoundsUtf8(mOutput[hit.pos.line].utf8, hit.pos.byte);
          const LogTextPos wordStartPos{hit.pos.line, wordStart};
          const LogTextPos wordEndPos{hit.pos.line, wordEnd};
          if (hit.pos < mDragOriginStart) {
            mSelection.SetRange(mDragOriginEnd, wordStartPos);
          } else if (hit.pos > mDragOriginEnd) {
            mSelection.SetRange(mDragOriginStart, wordEndPos);
          } else {
            mSelection.SetRange(mDragOriginStart, mDragOriginEnd);
          }
          mCaretWrapEndAffinity = false;
        } else {
          mSelection.ExtendTo(hit.pos);
          mCaretWrapEndAffinity = hit.atWrappedSegmentEnd;
        }
        mPreferredCaretX.reset();
      } else {
        mSelecting = false;
      }
    }

    const bool outputFocused = ImGui::IsWindowFocused();
    if (outputFocused && !ImGui::IsAnyItemActive() && !mOutput.empty() && visualRowCount > 0uz) {
      const ImGuiIO& io = ImGui::GetIO();
      const bool shift = io.KeyShift;
      const bool ctrl = io.KeyCtrl;
      const auto getLine = [&](const std::size_t lineIndex) noexcept -> std::string_view {
        return mOutput[lineIndex].utf8;
      };
      const auto ensureCaret = [&]() -> LogTextPos {
        if (mSelection.HasCaret()) {
          return mSelection.Cursor();
        }
        const std::size_t firstVis =
          (std::min)(static_cast<std::size_t>((std::max)(0.0f, ImGui::GetScrollY()) / rowHeight), visualRowCount - 1uz);
        const WrappedLogRow row = visualRowAt(firstVis);
        const LogTextPos initial{row.logicalLine, row.byteStart};
        mSelection.SetCaret(initial);
        mCaretWrapEndAffinity = false;
        return initial;
      };

      bool caretMoved = false;
      const auto applyMove = [&](const LogTextPos nextPos, const bool resetPreferredX, const bool wrapEndAffinity) {
        if (shift) {
          mSelection.ExtendTo(nextPos);
        } else {
          mSelection.SetCaret(nextPos);
        }
        if (resetPreferredX) {
          mPreferredCaretX.reset();
        }
        mCaretWrapEndAffinity = wrapEndAffinity;
        caretMoved = true;
      };

      const auto moveVertical = [&](const int rowDelta) {
        const LogTextPos cur = ensureCaret();
        const std::size_t curVisualRow = findVisualRow(cur, mCaretWrapEndAffinity);
        if (rowDelta < 0 && curVisualRow == 0uz) {
          applyMove(LogTextPos{0uz, 0uz}, true, false);
          return;
        }
        if (rowDelta > 0 && curVisualRow + 1uz >= visualRowCount) {
          const std::size_t lastLine = mOutput.size() - 1uz;
          applyMove(LogTextPos{lastLine, mOutput[lastLine].utf8.size()}, true, false);
          return;
        }
        if (!mPreferredCaretX.has_value()) {
          const WrappedLogRow curRow = visualRowAt(curVisualRow);
          const std::string_view segment = segmentView(curRow);
          const std::size_t clamped = (std::clamp)(cur.byte, curRow.byteStart, curRow.byteEnd);
          mPreferredCaretX = measurePrefixLen(segment, clamped - curRow.byteStart);
        }

        std::size_t targetVisualRow = curVisualRow;
        if (rowDelta < 0) {
          const std::size_t back = static_cast<std::size_t>(-rowDelta);
          targetVisualRow = (curVisualRow > back) ? (curVisualRow - back) : 0uz;
        } else {
          targetVisualRow = (std::min)(curVisualRow + static_cast<std::size_t>(rowDelta), visualRowCount - 1uz);
        }
        const WrappedLogRow targetRow = visualRowAt(targetVisualRow);
        const std::string_view segment = segmentView(targetRow);
        const std::size_t segByte = FindUtf8ByteOffsetAtX(segment, *mPreferredCaretX, [&](const std::size_t prefixLen) {
          return measurePrefixLen(segment, prefixLen);
        });
        applyMove(
          LogTextPos{targetRow.logicalLine, targetRow.byteStart + segByte},
          false,
          !targetRow.isLastSegment && segByte == segment.size()
        );
      };

      if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true)) {
        const LogTextPos cur = ensureCaret();
        if (!shift && !ctrl && mSelection.HasSelection()) {
          applyMove(mSelection.OrderedRange().start, true, false);
        } else if (ctrl) {
          applyMove(MoveLeftWordUtf8(cur, mOutput.size(), getLine), true, false);
        } else {
          applyMove(MoveLeftCharUtf8(cur, mOutput.size(), getLine), true, false);
        }
      } else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) {
        const LogTextPos cur = ensureCaret();
        if (!shift && !ctrl && mSelection.HasSelection()) {
          applyMove(mSelection.OrderedRange().end, true, false);
        } else if (ctrl) {
          applyMove(MoveRightWordUtf8(cur, mOutput.size(), getLine), true, false);
        } else {
          applyMove(MoveRightCharUtf8(cur, mOutput.size(), getLine), true, false);
        }
      } else if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true)) {
        moveVertical(-1);
      } else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) {
        moveVertical(1);
      } else if (ImGui::IsKeyPressed(ImGuiKey_PageUp, true)) {
        const float visibleH = viewMax.y - viewMin.y - style.WindowPadding.y * 2.0f;
        const int pageRows = static_cast<int>((std::max)(1.0f, std::floor(visibleH / rowHeight) - 1.0f));
        moveVertical(-pageRows);
      } else if (ImGui::IsKeyPressed(ImGuiKey_PageDown, true)) {
        const float visibleH = viewMax.y - viewMin.y - style.WindowPadding.y * 2.0f;
        const int pageRows = static_cast<int>((std::max)(1.0f, std::floor(visibleH / rowHeight) - 1.0f));
        moveVertical(pageRows);
      } else if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) {
        const LogTextPos cur = ensureCaret();
        if (ctrl) {
          applyMove(LogTextPos{0uz, 0uz}, true, false);
        } else {
          const WrappedLogRow curRow = visualRowAt(findVisualRow(cur, mCaretWrapEndAffinity));
          applyMove(LogTextPos{curRow.logicalLine, curRow.byteStart}, true, false);
        }
      } else if (ImGui::IsKeyPressed(ImGuiKey_End, false)) {
        const LogTextPos cur = ensureCaret();
        if (ctrl) {
          const std::size_t lastLine = mOutput.size() - 1uz;
          applyMove(LogTextPos{lastLine, mOutput[lastLine].utf8.size()}, true, false);
        } else {
          const WrappedLogRow curRow = visualRowAt(findVisualRow(cur, mCaretWrapEndAffinity));
          applyMove(LogTextPos{curRow.logicalLine, curRow.byteEnd}, true, !curRow.isLastSegment);
        }
      }

      if (caretMoved) {
        const LogTextPos nextCaret = mSelection.Cursor();
        const std::size_t targetVisualRow = findVisualRow(nextCaret, mCaretWrapEndAffinity);
        const float itemTop = static_cast<float>(targetVisualRow) * rowHeight;
        const float itemBottom = itemTop + rowHeight;
        const float scrollY = ImGui::GetScrollY();
        const float visibleH = (std::max)(rowHeight, viewMax.y - viewMin.y - style.WindowPadding.y * 2.0f);
        if (itemTop < scrollY) {
          ImGui::SetScrollY(itemTop);
        } else if (itemBottom > scrollY + visibleH) {
          ImGui::SetScrollY(itemBottom - visibleH);
        }

        if (!mWordWrap) {
          const WrappedLogRow row = visualRowAt(targetVisualRow);
          const std::string_view segment = segmentView(row);
          const std::size_t clampedByte =
            ClampToUtf8Boundary(segment, (std::clamp)(nextCaret.byte, row.byteStart, row.byteEnd) - row.byteStart);
          const float caretX = measurePrefixLen(segment, clampedByte);
          const float scrollX = ImGui::GetScrollX();
          const float visibleW = (std::max)(spaceWidth, viewMax.x - viewMin.x - style.WindowPadding.x * 2.0f);
          if (caretX < scrollX) {
            ImGui::SetScrollX((std::max)(0.0f, caretX - spaceWidth));
          } else if (caretX > scrollX + visibleW) {
            ImGui::SetScrollX(caretX - visibleW + spaceWidth);
          }
        }

        mScroll.followEnd = false;
        mSelecting = false;
        RequestRedraw();
      }
    }

    if (mScroll.jumpToCaret && visualRowCount > 0uz) {
      const std::size_t targetVisualRow = findVisualRow(mSelection.Cursor(), mCaretWrapEndAffinity);
      const float visibleH = (std::max)(rowHeight, viewMax.y - viewMin.y - style.WindowPadding.y * 2.0f);
      const float maxScrollY = (std::max)(0.0f, static_cast<float>(visualRowCount) * rowHeight - visibleH);
      const float targetScroll = (std::max)(0.0f, static_cast<float>(targetVisualRow) * rowHeight - visibleH * 0.35f);
      ImGui::SetScrollY((std::min)(targetScroll, maxScrollY));
      mScroll.jumpToCaret = false;
    }

    const bool hasSelection = mSelection.HasSelection();
    const LogTextRange selRange = hasSelection ? mSelection.OrderedRange() : LogTextRange{};
    const bool hasCaret = mSelection.HasCaret() && !mOutput.empty() && visualRowCount > 0uz;
    const LogTextPos caretPos = hasCaret ? mSelection.Cursor() : LogTextPos{};
    const std::size_t caretVisualRow = hasCaret ? findVisualRow(caretPos, mCaretWrapEndAffinity) : 0uz;
    ImDrawList* const drawList = ImGui::GetWindowDrawList();
    const ImU32 selBgColor = ImGui::GetColorU32(ImGuiCol_TextSelectedBg);
    const ImU32 activeRowColor = mLightTheme
      ? (outputFocused ? IM_COL32(25, 100, 200, 28) : IM_COL32(25, 100, 200, 14))
      : (outputFocused ? IM_COL32(255, 255, 255, 24) : IM_COL32(255, 255, 255, 10));
    const ImU32 caretColor = mLightTheme ? (outputFocused ? IM_COL32(0, 102, 204, 255) : IM_COL32(0, 102, 204, 150))
                                         : (outputFocused ? IM_COL32(96, 220, 255, 255) : IM_COL32(96, 220, 255, 150));
    const float caretWidth = (fontSize >= 22.0f) ? 3.0f : 2.0f;
    const float halfSpacingY = std::floor((std::max)(0.0f, rowHeight - textHeight) * 0.5f);
    const float snappedRowHeight = std::floor(rowHeight);

    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(visualRowCount), rowHeight);
    while (clipper.Step()) {
      for (int rowIndex = clipper.DisplayStart; rowIndex < clipper.DisplayEnd; ++rowIndex) {
        const std::size_t visualRow = static_cast<std::size_t>(rowIndex);
        const WrappedLogRow row = visualRowAt(visualRow);
        const OutputLine& line = mOutput[row.logicalLine];
        const std::string_view segment = segmentView(row);
        const ImVec2 rowPos = ImGui::GetCursorScreenPos();
        const float bandTop = std::floor(rowPos.y - halfSpacingY);
        const float bandBottom = bandTop + snappedRowHeight;

        if (hasCaret && visualRow == caretVisualRow) {
          drawList->AddRectFilled(ImVec2(viewMin.x, bandTop), ImVec2(viewMax.x, bandBottom), activeRowColor);
        }

        if (hasSelection && row.logicalLine >= selRange.start.line && row.logicalLine <= selRange.end.line) {
          const std::size_t lineSelStart =
            (row.logicalLine == selRange.start.line) ? ClampToUtf8Boundary(line.utf8, selRange.start.byte) : 0uz;
          const std::size_t lineSelEnd = (row.logicalLine == selRange.end.line)
            ? ClampToUtf8Boundary(line.utf8, selRange.end.byte)
            : line.utf8.size();

          const std::size_t segSelStart = (std::max)(lineSelStart, row.byteStart);
          const std::size_t segSelEnd = (std::min)(lineSelEnd, row.byteEnd);
          if (segSelStart < segSelEnd || (row.isLastSegment && row.logicalLine < selRange.end.line)) {
            const float x0 = rowPos.x + measurePrefixLen(segment, (std::min)(segSelStart, row.byteEnd) - row.byteStart);
            float x1 = rowPos.x + measurePrefixLen(segment, (std::max)(segSelStart, segSelEnd) - row.byteStart);
            if (row.isLastSegment && row.logicalLine < selRange.end.line) {
              x1 += spaceWidth;
            }
            if (x1 > x0) {
              drawList->AddRectFilled(ImVec2(x0, bandTop), ImVec2(x1, bandBottom), selBgColor);
            }
          }
        }

        ImGui::PushStyleColor(ImGuiCol_Text, TextColourForCategory(line.styleCategory, mLightTheme));
        ImGui::TextUnformatted(segment.data(), segment.data() + segment.size());
        ImGui::PopStyleColor();

        if (hasCaret && visualRow == caretVisualRow) {
          const std::size_t clampedByte =
            ClampToUtf8Boundary(segment, (std::clamp)(caretPos.byte, row.byteStart, row.byteEnd) - row.byteStart);
          const float caretLeft = std::floor(rowPos.x + measurePrefixLen(segment, clampedByte));
          drawList->AddRectFilled(
            ImVec2(caretLeft, bandTop + 1.0f), ImVec2(caretLeft + caretWidth, bandBottom - 1.0f), caretColor
          );
        }
      }
    }

    if (mScroll.forceEnd || (mScroll.followEnd && !mSelecting && (atEnd || mOutput.empty()))) {
      ImGui::SetScrollHereY(1.0f);
      if (mScroll.forceEnd) {
        RequestRedraw();
      }
    }
    mScroll.followEnd = false;
    mScroll.forceEnd = false;

    const float currentScrollY = ImGui::GetScrollY();
    const float currentMaxScrollY = ImGui::GetScrollMaxY();
    mScroll.atBottom = (currentMaxScrollY <= 1.0f) || (currentScrollY >= currentMaxScrollY - 1.0f);
    if (visualRowCount > 0uz) {
      const std::size_t topVisualRow =
        (std::min)(static_cast<std::size_t>((std::max)(0.0f, currentScrollY) / rowHeight), visualRowCount - 1uz);
      const WrappedLogRow topRow = visualRowAt(topVisualRow);
      mScroll.lastTop = ScrollAnchor{
        LogTextPos{topRow.logicalLine, topRow.byteStart},
        (std::max)(0.0f, currentScrollY) - static_cast<float>(topVisualRow) * rowHeight,
      };
    } else {
      mScroll.lastTop = {};
    }

    DrawOutputContextMenu();

    ImGui::PopFont();
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();
  if (lightOutputBg) {
    ImGui::PopStyleColor();
  }
}

void moho::WWinLogWindow::DrawStatusBar()
{
  RefreshSeverityCounts();
  const std::string lineCountText = std::format("{} lines", mOutput.size());
  ImGui::TextUnformatted(lineCountText.c_str());
  if (mPaused) {
    ImGui::SameLine();
    ImGui::TextColored(TextColourForCategory(kWarningCategoryValue, mLightTheme), "[PAUSED]");
  }

  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);

  const auto drawSeverityCounter =
    [&](const char* prefix, const std::size_t count, const std::uint32_t category, const char* tip) {
    ImGui::SameLine();
    const std::string label = std::format("{}: {}", prefix, count);
    ImGui::BeginDisabled(count == 0uz);
    PushSubtleButtonColors(mLightTheme, true);
    const ImVec4 textColor =
      (count > 0uz) ? TextColourForCategory(category, mLightTheme) : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    ImGui::PushStyleColor(ImGuiCol_Text, textColor);
    if (ImGui::SmallButton(label.c_str())) {
      JumpToSeverityBlock(category, !ImGui::GetIO().KeyShift);
    } else if (count > 0uz && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
      JumpToSeverityBlock(category, false);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && count > 0uz) {
      ImGui::SetTooltip("%s", tip);
    }
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();
  };

  drawSeverityCounter(
    "Warn", mWarnBlockCount, kWarningCategoryValue, "Click: next warning (Shift or Right-click: previous)"
  );
  drawSeverityCounter(
    "Err", mErrorBlockCount, kErrorCategoryValue, "Click: next error (Shift or Right-click: previous)"
  );

  if (!mScroll.atBottom && !mOutput.empty()) {
    ImGui::SameLine();
    PushSubtleButtonColors(mLightTheme, false);
    if (ImGui::SmallButton("Bottom")) {
      mScroll.forceEnd = true;
      mScroll.pendingAnchor.reset();
      RequestRedraw();
    }
    ImGui::PopStyleColor(3);
    ShowHoveredTooltip("Jump to latest log lines");
  }

  const bool hasCaret = mSelection.HasCaret();
  if (
    mSelStatsCache.hasCaret != hasCaret ||
    (hasCaret &&
     (mSelStatsCache.anchor != mSelection.Anchor() || mSelStatsCache.cursor != mSelection.Cursor() ||
      mSelStatsCache.generation != mOutputGeneration))
  ) {
    mSelStatsCache.hasCaret = hasCaret;
    mSelStatsCache.anchor = mSelection.Anchor();
    mSelStatsCache.cursor = mSelection.Cursor();
    mSelStatsCache.generation = mOutputGeneration;
    mSelStatsCache.stats =
      ComputeSelectionStats(mSelection, mOutput.size(), [&](const std::size_t i) noexcept -> std::string_view {
      return mOutput[i].utf8;
    });
  }

  std::string rightStatus;
  if (hasCaret && !mOutput.empty()) {
    const LogTextPos cur = mSelection.Cursor();
    const std::size_t lineIdx = (std::min)(cur.line, mOutput.size() - 1uz);
    const std::string_view lineView = mOutput[lineIdx].utf8;
    const std::size_t colByte = ClampToUtf8Boundary(lineView, cur.byte);
    const std::size_t colNum = CountUtf8Codepoints(lineView.substr(0uz, colByte)) + 1uz;
    if (mSelStatsCache.stats.charCount > 0uz) {
      if (mSelStatsCache.stats.lineCount > 1uz) {
        rightStatus = std::format(
          "Ln {}, Col {} | Sel: {} lines, {} chars",
          lineIdx + 1uz,
          colNum,
          mSelStatsCache.stats.lineCount,
          mSelStatsCache.stats.charCount
        );
      } else {
        rightStatus =
          std::format("Ln {}, Col {} | Sel: {} chars", lineIdx + 1uz, colNum, mSelStatsCache.stats.charCount);
      }
    } else {
      rightStatus = std::format("Ln {}, Col {}", lineIdx + 1uz, colNum);
    }
  }

  const ImGuiStyle& style = ImGui::GetStyle();
  const std::string zoomText = std::format("{}px", mFontSize);
  constexpr float kZoomGap = 2.0f;
  const float minusWidth = ImGui::CalcTextSize("-").x + style.FramePadding.x * 2.0f;
  const float zoomPillWidth = ImGui::CalcTextSize(zoomText.c_str()).x + style.FramePadding.x * 2.0f;
  const float plusWidth = ImGui::CalcTextSize("+").x + style.FramePadding.x * 2.0f;
  const float zoomClusterWidth = minusWidth + kZoomGap + zoomPillWidth + kZoomGap + plusWidth;

  const float statusWidth = rightStatus.empty() ? 0.0f : ImGui::CalcTextSize(rightStatus.c_str()).x;
  ImGui::SameLine();
  const float availRightWidth = ImGui::GetContentRegionAvail().x;
  const float rightEdgeX = ImGui::GetCursorPosX() + availRightWidth;

  const float combinedWidth =
    (statusWidth > 0.0f) ? (statusWidth + style.ItemSpacing.x + zoomClusterWidth) : zoomClusterWidth;
  const bool showRightStatus = (statusWidth > 0.0f) && (availRightWidth >= combinedWidth);
  const bool showZoomCluster = availRightWidth >= zoomClusterWidth;

  if (showZoomCluster) {
    const float totalRightWidth = showRightStatus ? combinedWidth : zoomClusterWidth;
    const float targetRightX = rightEdgeX - totalRightWidth;
    ImGui::SetCursorPosX(targetRightX);
    if (showRightStatus) {
      ImGui::TextUnformatted(rightStatus.c_str());
      ImGui::SameLine();
    }

    PushSubtleButtonColors(mLightTheme, false);

    ImGui::BeginDisabled(mFontSize <= kLogFontSizeMin);
    if (ImGui::SmallButton("-")) {
      SetFontSize(mFontSize - 1);
    }
    ShowHoveredTooltip("Zoom out (Ctrl+- / Ctrl+Wheel)");
    ImGui::EndDisabled();

    ImGui::SameLine(0.0f, kZoomGap);
    if (ImGui::SmallButton(zoomText.c_str())) {
      SetFontSize(kLogFontSizeDefault);
    }
    ShowHoveredTooltip("Font size: Ctrl+Wheel, Ctrl+=/Ctrl+-, click or Ctrl+0 to reset");

    ImGui::SameLine(0.0f, kZoomGap);
    ImGui::BeginDisabled(mFontSize >= kLogFontSizeMax);
    if (ImGui::SmallButton("+")) {
      SetFontSize(mFontSize + 1);
    }
    ShowHoveredTooltip("Zoom in (Ctrl+= / Ctrl+Wheel)");
    ImGui::EndDisabled();

    ImGui::PopStyleColor(3);
  }

  ImGui::PopStyleVar();
}

void moho::WWinLogWindow::Draw()
{
  ApplyTheme();
  if (!ImGui::BeginChild("##log_root", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_MenuBar)) {
    ImGui::EndChild();
    return;
  }
  DrawMenuBar();
  DrawFilterBar();
  HandleWindowShortcuts();

  const float statusBarHeight = ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;
  DrawOutputPane(statusBarHeight);
  DrawStatusBar();
  ImGui::EndChild();
}
