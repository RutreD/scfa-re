// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (dedicated-server plan WPL.4, WPR.11): the
// network-statistics HUD of CSimDriver::DrawNetworkStats (ren_ShowNetworkStats), moved
// unchanged out of SimDriver.cpp as CSimDriver::DrawNetworkStatsPanel: it draws with the
// render device's font and primitive batcher. SimDriver.cpp's DrawNetworkStats reaches it
// through sSimDriverNetworkStatsDraw, which this file sets.
#include "SimDriver.h"
#include "moho/core/ThreadPlacement.h"
#include "legacy/math/X87Math.h"
#include "platform/X87Precision.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <new>
#include <vector>

#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/diagnostics/BuildInfo.h"
#include "moho/render/camera/CameraImpl.h"
#include "moho/app/WinApp.h"
#include "moho/net/CClientBase.h"
#include "moho/net/IClient.h"
#include "moho/render/d3d/CD3DFont.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/audio/SAudioRequest.h"
#include "moho/entity/EntityId.h"
#include "moho/entity/SSTIEntityVariableData.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/misc/TimeBar.h"
#include "moho/misc/CDecoder.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/render/CDecalTypes.h"
#include "moho/sim/SSTIArmyConstantData.h"
#include "moho/sim/SSTIArmyVariableData.h"
#include "moho/unit/core/Unit.h"
#include "moho/misc/LaunchInfoBase.h"
#include "Sim.h"
#include "legacy/thread/Mutex.h"

using namespace moho;

/**
 * Added in our engine implementation: helpers shared with the file these
 * functions came from.
 */
namespace
{
  /**
   * The current profile's ui_scale option (what FAF's options menu writes),
   * 1.0 when it is unset or not a number.
   */
  [[nodiscard]] float CurrentUiScale()
  {
    IUserPrefs* const prefs = USER_GetPreferences();
    if (prefs == nullptr) {
      return 1.0f;
    }
    const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock()); // #247
    const LuaPlus::LuaObject value = prefs->LookupCurrentOption("ui_scale");
    if (!value.IsNumber()) {
      return 1.0f;
    }
    return std::clamp(static_cast<float>(value.GetNumber()), 0.5f, 4.0f);
  }
} // namespace

/**
 * The body of CSimDriver::DrawNetworkStats (see SimDriver.h).
 */
void CSimDriver::DrawNetworkStatsPanel(
  CD3DPrimBatcher* batcher,
  const float anchorX,
  const float anchorY,
  const float scaleX,
  const float scaleY
)
{
  fa::mutex::scoped_lock lock(mLock);

  // Courier New font handle. Held as a raw retained handle; released explicitly
  // at function exit. [DELIBERATE-FIX] The point size follows the profile's
  // ui_scale option so the HUD is as large as the rest of the UI; every
  // measurement below comes from the font, so the whole panel scales with it.
  const int fontPoints = std::max(1, static_cast<int>(std::lround(10.0f * CurrentUiScale())));
  moho::CountedPtr<CD3DFont> fontHandle = CD3DFont::Create(fontPoints, "Courier New");
  CD3DFont* const font = fontHandle.tex;

  const std::size_t numClients = mClientManager->NumberOfClients();

  // ---- Table columns: index, nickname, ping, maxsp, data, behind, avail, then
  // one ack column per client.
  constexpr std::size_t kFirstAckColumn = 7;
  fa::vector<fa::vector<fa::string>> columns(numClients + kFirstAckColumn);

  // Header row.
  columns[0].push_back(fa::string(""));
  columns[1].push_back(fa::string(""));
  columns[2].push_back(fa::string(" ping"));
  columns[3].push_back(fa::string(" maxsp"));
  columns[4].push_back(fa::string(" data"));
  columns[5].push_back(fa::string(" behind"));
  columns[6].push_back(fa::string(" avail"));

  // Each ack column is headed by the index of the client whose data it counts.
  for (std::size_t i = 0; i < numClients; ++i) {
    columns[kFirstAckColumn + i].push_back(scfa::STR_Printf(" %3d", static_cast<int>(i)));
  }

  // Beat cells are relative: data and behind to the beat we last dispatched
  // (mDispatchBeat - 1), avail and the acks to the beat that client last
  // dispatched.
  const std::int32_t lastDispatchedBeat = mDispatchBeat - 1;

  // Per-client body rows.
  for (std::size_t i = 0; i < numClients; ++i) {
    IClient* const client = mClientManager->GetClient(static_cast<int>(i));

    columns[0].push_back(scfa::STR_Printf("%d: ", static_cast<int>(i)));
    columns[1].push_back(client->GetNickname());

    if (!client->NoEjectionPending()) {
      // Ejection pending: every remaining column, the ack columns included,
      // gets an empty cell so the rows stay aligned.
      for (std::size_t c = 2; c < columns.size(); ++c) {
        columns[c].push_back(fa::string(""));
      }
      continue;
    }

    std::uint32_t remoteDispatchedBeat = 0;
    client->GetLatestBeatDispatchedRemote(remoteDispatchedBeat);
    const int remoteDispatched = static_cast<int>(remoteDispatchedBeat);

    const float ping = client->GetStatusMetricA();
    columns[2].push_back(scfa::STR_Printf(" %7.3fms", ping));

    columns[3].push_back(scfa::STR_Printf(" %+3d", client->GetSimRate()));

    // data: how far this client's queued commands run past our last dispatched beat.
    std::uint32_t queuedBeat = 0;
    client->GetQueuedBeat(queuedBeat);
    columns[4].push_back(scfa::STR_Printf(" %3d", static_cast<int>(queuedBeat) - lastDispatchedBeat));

    // behind: how many beats this client's dispatch trails ours.
    columns[5].push_back(scfa::STR_Printf(" %3d", lastDispatchedBeat - remoteDispatched));

    // avail: beats the client has available but not yet dispatched.
    std::uint32_t availableBeatRemote = 0;
    client->GetAvailableBeatRemote(availableBeatRemote);
    columns[6].push_back(scfa::STR_Printf(" %3d", static_cast<int>(availableBeatRemote) - remoteDispatched));

    // One ack cell per client j: how far this client has acked j's data past
    // its own dispatch.
    const fa::vector<int32_t>* const acks = client->GetLatestAcksVector();
    for (std::size_t j = 0; j < numClients; ++j) {
      fa::vector<fa::string>& ackColumn = columns[kFirstAckColumn + j];
      if (mClientManager->GetClient(static_cast<int>(j))->NoEjectionPending()) {
        ackColumn.push_back(scfa::STR_Printf(" %3d", (*acks)[j] - remoteDispatched));
      } else {
        ackColumn.push_back(fa::string(""));
      }
    }
  }

  // ---- Summary block: 4 lines.
  fa::vector<fa::string> summary;

  // Added in our engine implementation (issue #215): the exe's build as the first
  // line, so F11 (FAF's connectivity screen turns this panel on) tells which build
  // each player runs.
  summary.push_back(fa::string(scfa::diag::BuildLabel()));

  {
    int availableBeat = 0;
    mClientManager->GetAvailableBeat(availableBeat);

    const int inflight = (mNextIssueBeat - 1) - availableBeat;
    const int available = availableBeat - (mDispatchBeat - 1);
    const int queued = static_cast<int>(mSyncDataQueue.Size());
    summary.push_back(scfa::STR_Printf("pending: %d, ready: %d, queued: %d", inflight, available, queued));
  }

  {
    const float medianDispatchMs = mSimSpeedSamples.Median();
    summary.push_back(
      scfa::STR_Printf("sim step: %.3f, top speed=%+d", static_cast<double>(medianDispatchMs), mCurrentSimRate)
    );
  }

  {
    const int desiredSpeed = mClientManager->GetSimRateRequested();
    const int actualSpeed = mClientManager->GetSimRate();
    summary.push_back(scfa::STR_Printf("wanted speed: %+d, real speed: %+d", desiredSpeed, actualSpeed));
  }

  {
    const SClientBottleneckInfo bottleneck = mClientManager->GetBottleneckInfo();
    fa::string bottleneckLabel;
    FormatBottleneckLabel(bottleneck, bottleneckLabel);
    summary.push_back(fa::string("bottleneck: ") + bottleneckLabel);
  }

  // ---- Per-column max-advance measurement.
  // colWidths[c] = max advance across every cell in column c. GetAdvance's flags
  // argument is -1 (canonical "whole string" form; matches sibling HUDs).
  std::vector<float> colWidths(columns.size(), 0.0f);

  // Running total table width, seeded with 6.0.
  float totalWidth = 6.0f;
  for (std::size_t c = 0; c < columns.size(); ++c) { // trip = columns.size()
    for (const fa::string& cell : columns[c]) {
      const float advance = font->GetAdvance(cell.c_str(), -1);
      colWidths[c] = std::max(colWidths[c], advance);
    }
    totalWidth += colWidths[c];
  }

  // Summary lines are measured (advance + 3.0) into a running max -- so the result is
  // dead. Preserved 1:1. Latent 2007 debug-HUD quirk. [DELIBERATE-FIX] The panel uses
  // it: the build line (issue #215) is longer than a small game's table and would run
  // past the backdrop. The 3.0 is the left margin; add it again for the right one.
  float summaryMax = 0.0f;
  for (const fa::string& line : summary) {
    const float advance = font->GetAdvance(line.c_str(), -1) + 3.0f;
    summaryMax = std::max(summaryMax, advance);
  }
  totalWidth = std::max(totalWidth, summaryMax + 3.0f);

  // ---- Backdrop rectangle geometry.
  const int rowCount = static_cast<int>(columns[0].size());
  const int summaryLineCount = static_cast<int>(summary.size());
  const int totalTextRows = rowCount + summaryLineCount;

  // Panel pixel height = mHeight*rows + mExternalLeading*(rows-1) + 6.0 (the
  // unsigned->float fixups are ordinary casts).
  const float tableHeight = font->mHeight * static_cast<float>(totalTextRows) +
    font->mExternalLeading * static_cast<float>(totalTextRows - 1) + 6.0f;

  // Panel corners (floor() on the scaled extents).
  const float rectLeft = anchorX - std::floor(totalWidth * scaleX);
  const float rectRight = rectLeft + totalWidth;
  const float rectTop = anchorY - std::floor(tableHeight * scaleY);
  const float rectBottom = rectTop + tableHeight;

  // ---- Backdrop quad (semi-transparent black over a white texture).
  {
    const std::shared_ptr<CD3DBatchTexture> whiteTex = CD3DBatchTexture::FromSolidColor(0xFFFFFFFFu);
    batcher->SetTexture(whiteTex);

    constexpr std::uint32_t kBackdropColor = 0x80000000u;
    const CD3DPrimBatcher::Vertex topLeft{rectLeft, rectTop, 0.0f, kBackdropColor, 0.0f, 0.0f};
    const CD3DPrimBatcher::Vertex topRight{rectRight, rectTop, 0.0f, kBackdropColor, 0.0f, 0.0f};
    const CD3DPrimBatcher::Vertex bottomRight{rectRight, rectBottom, 0.0f, kBackdropColor, 0.0f, 0.0f};
    const CD3DPrimBatcher::Vertex bottomLeft{rectLeft, rectBottom, 0.0f, kBackdropColor, 0.0f, 0.0f};
    batcher->DrawQuad(topLeft, topRight, bottomRight, bottomLeft);
  }

  // ---- Text rendering.
  // Glyph axes. The glyph y axis points up, as in every other screen-space
  // Render call (CD3DFont.cpp, Sim.cpp's screen text); +1 drew each glyph
  // upside down.
  const Vector3f xAxis{1.0f, 0.0f, 0.0f};
  const Vector3f yAxis{0.0f, -1.0f, 0.0f};
  constexpr std::uint32_t kTextColor = 0xFFFFFFFFu;
  // Render's glyph-scale parameter is unused by CD3DFont::Render (see
  // CD3DFont.cpp); 0.0f matches the sibling debug-HUD Render sites.
  constexpr float kGlyphScale = 0.0f;
  // Render's maxAdvance sentinel is the "NaN_206" global -- a quiet NaN meaning
  // "no advance limit", matching sibling debug-HUD Render call sites.
  const float kNoMaxAdvance = scfa::NaN;

  // Shared pen Y: the summary block renders first (top), then the per-client
  // table continues BELOW it from the same running Y.
  const float rowStep = font->mExternalLeading + font->mHeight;
  float penY = rectTop + font->mAscent + 3.0f;

  // Summary lines, left-anchored at rectLeft+3.
  for (const fa::string& line : summary) {
    const Vector3f origin{rectLeft + 3.0f, penY, 0.0f};
    (void)font->Render(line.c_str(), batcher, origin, xAxis, yAxis, kTextColor, kGlyphScale, kNoMaxAdvance);
    penY += rowStep;
  }

  // Per-client table, drawn row-major (outer = rows bounded by the index column,
  // inner = the 8 columns).
  //   - X starts at rectLeft+3 each row and accumulates each column's measured
  //     width; columns 0..1 are left-anchored, columns >=2 right-justified.
  //   - Y advances by one row height per outer iteration.
  const std::size_t tableRowCount = columns[0].size(); // outer trip = len(columns[0])
  for (std::size_t row = 0; row < tableRowCount; ++row) {
    float cellX = rectLeft + 3.0f; // running X base, reset per row
    for (std::size_t c = 0; c < columns.size(); ++c) {
      const fa::vector<fa::string>& column = columns[c];
      const fa::string cell = (row < column.size()) ? column[row] : fa::string();

      float originX;
      if (c < 2) {
        // Index/nickname columns are left-anchored.
        originX = cellX;
      } else {
        // Numeric columns are right-justified within their slot.
        const float advance = font->GetAdvance(cell.c_str(), -1);
        originX = cellX + colWidths[c] - advance;
      }

      const Vector3f origin{originX, penY, 0.0f};
      (void)font->Render(cell.c_str(), batcher, origin, xAxis, yAxis, kTextColor, kGlyphScale, kNoMaxAdvance);

      cellX += colWidths[c]; // running X += column width
    }
    penY += rowStep; // per-row Y advance
  }

  // ---- Border rectangle: 4 white edges over a white texture.
  {
    const std::shared_ptr<CD3DBatchTexture> whiteTex = CD3DBatchTexture::FromSolidColor(0xFFFFFFFFu);
    batcher->SetTexture(whiteTex);

    constexpr std::uint32_t kBorderColor = 0xFFFFFFFFu;
    const CD3DPrimBatcher::Vertex tl{rectLeft, rectTop, 0.0f, kBorderColor, 0.0f, 0.0f};
    const CD3DPrimBatcher::Vertex tr{rectRight, rectTop, 0.0f, kBorderColor, 0.0f, 0.0f};
    const CD3DPrimBatcher::Vertex br{rectRight, rectBottom, 0.0f, kBorderColor, 0.0f, 0.0f};
    const CD3DPrimBatcher::Vertex bl{rectLeft, rectBottom, 0.0f, kBorderColor, 0.0f, 0.0f};

    batcher->DrawLine(tl, tr);
    batcher->DrawLine(tr, br);
    batcher->DrawLine(br, bl);
    batcher->DrawLine(bl, tl);
  }

  // Release the retained font handle.
}

void CSimDriver::TakeNetGraphSample(
  SNetGraphSample& out
)
{
  fa::mutex::scoped_lock lock(mLock);
  out = SNetGraphSample{};
  const int lastDispatchedBeat = mDispatchBeat - 1;
  out.mBeat = lastDispatchedBeat;

  int availableBeat = 0;
  mClientManager->GetAvailableBeat(availableBeat);
  out.mPending = (mNextIssueBeat - 1) - availableBeat;
  out.mReady = availableBeat - lastDispatchedBeat;
  out.mQueued = static_cast<int>(mSyncDataQueue.Size());
  out.mSimStepMs = mSimSpeedSamples.Median();
  out.mTopSpeed = mCurrentSimRate;
  out.mWantedSpeed = mClientManager->GetSimRateRequested();
  out.mRealSpeed = mClientManager->GetSimRate();

  const SClientBottleneckInfo bottleneck = mClientManager->GetBottleneckInfo();
  out.mWaitKind = static_cast<int>(bottleneck.mType);
  out.mWaitBeat = bottleneck.mVal;
  const unsigned int end = bottleneck.mSubobj.Max();
  for (unsigned int value = bottleneck.mSubobj.GetNext(std::numeric_limits<unsigned int>::max()); value != end;
       value = bottleneck.mSubobj.GetNext(value)) {
    out.mWaitFor.push_back(static_cast<int>(value));
  }

  const IClient* const local = mClientManager->GetLocalClient();
  const int count = static_cast<int>(mClientManager->NumberOfClients());
  out.mPeers.reserve(static_cast<std::size_t>(count));
  for (int i = 0; i < count; ++i) {
    IClient* const client = mClientManager->GetClient(i);
    if (client == nullptr) {
      continue;
    }
    if (client == local) {
      out.mLocalClient = i;
    }
    SNetGraphPeer& peer = out.mPeers.emplace_back();
    peer.mClient = i;
    peer.mName = client->GetNickname().c_str();
    peer.mUid = client->GetOwnerId();
    peer.mEjecting = !client->NoEjectionPending();
    if (peer.mEjecting) {
      continue;
    }
    std::uint32_t remoteDispatchedBeat = 0;
    client->GetLatestBeatDispatchedRemote(remoteDispatchedBeat);
    const int remoteDispatched = static_cast<int>(remoteDispatchedBeat);
    peer.mPingMs = client->GetStatusMetricA();
    peer.mMaxSpeed = client->GetSimRate();
    std::uint32_t queuedBeat = 0;
    client->GetQueuedBeat(queuedBeat);
    peer.mData = static_cast<int>(queuedBeat) - lastDispatchedBeat;
    peer.mBehind = lastDispatchedBeat - remoteDispatched;
    std::uint32_t availableBeatRemote = 0;
    client->GetAvailableBeatRemote(availableBeatRemote);
    peer.mAvail = static_cast<int>(availableBeatRemote) - remoteDispatched;
  }
}

namespace
{
  void DrawSimDriverNetworkStats(
    CSimDriver& driver,
    CD3DPrimBatcher* const batcher,
    const float anchorX,
    const float anchorY,
    const float scaleX,
    const float scaleY
  )
  {
    driver.DrawNetworkStatsPanel(batcher, anchorX, anchorY, scaleX, scaleY);
  }

  [[maybe_unused]] const bool gSimDriverNetworkStatsDrawSet =
    (moho::sSimDriverNetworkStatsDraw = &DrawSimDriverNetworkStats, true);

  /**
   * Added in our engine implementation (issue #797 follow-up): a game on our servers' panel, as lines in the lockstep
   * panel's box: the same font, backdrop, border and corner.
   */
  void DrawNetworkStatsLines(
    CD3DPrimBatcher* const batcher,
    const float anchorX,
    const float anchorY,
    const float scaleX,
    const float scaleY,
    const std::vector<moho::SNetworkStatsLine>& lines
  )
  {
    if (batcher == nullptr || lines.empty()) {
      return;
    }
    const int fontPoints = std::max(1, static_cast<int>(std::lround(10.0f * CurrentUiScale())));
    moho::CountedPtr<CD3DFont> fontHandle = CD3DFont::Create(fontPoints, "Courier New");
    CD3DFont* const font = fontHandle.tex;
    if (font == nullptr) {
      return;
    }

    float widest = 0.0f;
    for (const moho::SNetworkStatsLine& line : lines) {
      widest = std::max(widest, font->GetAdvance(line.text.c_str(), -1));
    }
    const float width = widest + 6.0f;
    const auto rows = static_cast<float>(lines.size());
    const float height = font->mHeight * rows + font->mExternalLeading * (rows - 1.0f) + 6.0f;
    const float left = anchorX - std::floor(width * scaleX);
    const float right = left + width;
    const float top = anchorY - std::floor(height * scaleY);
    const float bottom = top + height;

    const std::shared_ptr<CD3DBatchTexture> whiteTex = CD3DBatchTexture::FromSolidColor(0xFFFFFFFFu);
    batcher->SetTexture(whiteTex);
    constexpr std::uint32_t kBackdropColor = 0x80000000u;
    batcher->DrawQuad(
      CD3DPrimBatcher::Vertex{left, top, 0.0f, kBackdropColor, 0.0f, 0.0f},
      CD3DPrimBatcher::Vertex{right, top, 0.0f, kBackdropColor, 0.0f, 0.0f},
      CD3DPrimBatcher::Vertex{right, bottom, 0.0f, kBackdropColor, 0.0f, 0.0f},
      CD3DPrimBatcher::Vertex{left, bottom, 0.0f, kBackdropColor, 0.0f, 0.0f}
    );

    const Vector3f xAxis{1.0f, 0.0f, 0.0f};
    const Vector3f yAxis{0.0f, -1.0f, 0.0f};
    const float rowStep = font->mExternalLeading + font->mHeight;
    float penY = top + font->mAscent + 3.0f;
    for (const moho::SNetworkStatsLine& line : lines) {
      const Vector3f origin{left + 3.0f, penY, 0.0f};
      (void)font->Render(line.text.c_str(), batcher, origin, xAxis, yAxis, line.color, 0.0f, scfa::NaN);
      penY += rowStep;
    }

    batcher->SetTexture(whiteTex);
    constexpr std::uint32_t kBorderColor = 0xFFFFFFFFu;
    const CD3DPrimBatcher::Vertex tl{left, top, 0.0f, kBorderColor, 0.0f, 0.0f};
    const CD3DPrimBatcher::Vertex tr{right, top, 0.0f, kBorderColor, 0.0f, 0.0f};
    const CD3DPrimBatcher::Vertex br{right, bottom, 0.0f, kBorderColor, 0.0f, 0.0f};
    const CD3DPrimBatcher::Vertex bl{left, bottom, 0.0f, kBorderColor, 0.0f, 0.0f};
    batcher->DrawLine(tl, tr);
    batcher->DrawLine(tr, br);
    batcher->DrawLine(br, bl);
    batcher->DrawLine(bl, tl);
  }

  [[maybe_unused]] const bool gNetworkStatsLinesDrawSet = (moho::sNetworkStatsLinesDraw = &DrawNetworkStatsLines, true);
} // namespace
