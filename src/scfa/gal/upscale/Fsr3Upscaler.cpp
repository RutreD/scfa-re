// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/gal/upscale/Fsr3Upscaler.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <utility>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/RenderTarget.hpp"
#include "scfa/gal/RenderTargetContext.hpp"
#include "scfa/gal/upscale/Fsr3Sources.h"
#include "scfa/gal/upscale/Fsr3UpscalerShader.h"
#include "scfa/gal/upscale/MoversShader.h"

namespace scfa::gal
{
  namespace
  {
    enum ProgramName : std::uint8_t
    {
      kPrepareInputs,
      kLumaPyramid,
      kShadingChangePyramid,
      kShadingChange,
      kPrepareReactivity,
      kLumaInstability,
      kAccumulate,
      kClear,
      kClearUint,
      kMotion,
      kFinish,
      kDraw,
      kPrograms,
    };
    constexpr const char* kPasses[] = {
      "prepare_inputs",
      "luma_pyramid",
      "shading_change_pyramid",
      "shading_change",
      "prepare_reactivity",
      "luma_instability",
      "accumulate",
    };
    static_assert(std::size(kPasses) == kClear);

    constexpr std::uint32_t kPyramidLevels = 6U; // the SDK's, of which the later passes read three
    constexpr int kLargestDrawn = 4096;          // what one dispatch of its pyramid passes covers a side
    constexpr int kSmallestSide = 128;           // the pyramid's last level has a pixel
    constexpr float kGlowShare = 0.9f;           // ren_TaaHistory's default
    constexpr float kNothing[4] = {};
    constexpr float kFarthest[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    constexpr float kNoFrameInfo[4] = {-1.0f, 1.0f, 0.0f, 0.0f};

    struct MotionConstants
    {
      Matrix inverseViewProjection;
      Matrix viewProjection;
      Matrix prevViewProjection;
      float size[4];
      float grid[4];
      float eye[4];
    };
    static_assert(sizeof(MotionConstants) % 16U == 0U);

    struct FinishConstants
    {
      float size[4];
      float params[4];
    };

    /**
     * `cbSPD` of the two pyramid passes.
     */
    struct PyramidConstants
    {
      std::uint32_t levels;
      std::uint32_t groups;
      std::uint32_t groupOffset[2];
      std::uint32_t drawn[2];
    };

    [[nodiscard]] std::uint32_t GroupsOf(
      const int pixels,
      const int side = 8
    ) noexcept
    {
      return static_cast<std::uint32_t>((pixels + side - 1) / side);
    }

    [[nodiscard]] std::shared_ptr<GpuProgram> Make(
      Device& device,
      const int program
    )
    {
      std::string source;
      std::string name = "Fsr3";
      GpuProgramDesc desc{};
      desc.manyTextures = true;
      switch (program) {
      case kClear:
      case kClearUint:
        name += program == kClear ? "Clear" : "ClearUint";
        source = std::string(program == kClear ? "" : "#define CLEAR_UINT 1\n") + kFsr3ClearSource;
        desc.computeEntry = "ClearCS";
        break;
      case kMotion:
        name += "Motion";
        source = std::string(kMoversShaderSource) + kFsr3MotionSource;
        desc.computeEntry = "MotionCS";
        desc.manyTextures = false;
        desc.writesTargets = true;
        break;
      case kFinish:
        name += "Finish";
        source = kFsr3FinishSource;
        desc.computeEntry = "FinishCS";
        break;
      case kDraw:
        name += "Draw";
        source = kFsr3DrawSource;
        desc.manyTextures = false;
        desc.vertexEntry = "DrawVS";
        desc.pixelEntry = "DrawPS";
        desc.blend = GpuBlend::Opaque;
        desc.colorWriteMask = 0x0FU; // alpha is the glow amount
        desc.depthTest = false;
        desc.depthWrite = false;
        desc.cullBackFaces = false;
        break;
      default:
        name.append("_").append(kPasses[program]);
        source = Fsr3PassSource(kPasses[program]);
        desc.computeEntry = "CS";
        break;
      }
      desc.name = name.c_str();
      desc.source = source.c_str();
      desc.sourceBytes = source.size();
      return device.CreateGpuProgram(desc);
    }
  } // namespace

  std::uint32_t Fsr3JitterPlaces(
    const float share
  ) noexcept
  {
    const float side = std::clamp(share, 0.25f, 1.0f);
    return static_cast<std::uint32_t>(8.0f / (side * side));
  }

  enum Fsr3Upscaler::TextureName : std::uint8_t
  {
    kAccumulation0,
    kAccumulation1,
    kLuma0,
    kLuma1,
    kLumaHistory0,
    kLumaHistory1,
    kUpscaled0,
    kUpscaled1,
    kGlow0,
    kGlow1,
    kBetween, // the farthest depth, and later in the frame how unsteady the brightness is
    kShadingChangeMask,
    kNewLocks,
    kPyramid,
    kFarthestHalf,
    kPyramidCount,
    kReactive,
    kDilatedMotion,
    kDilatedDepth,
    kDepthBefore,
    kFrameInfo,
    kMotionPicture,
    kPicture,
    kTextureNames,
  };

  /**
   * The programs, which shader workers fill in.
   */
  struct Fsr3Upscaler::Programs
  {
    std::array<std::shared_ptr<GpuProgram>, kPrograms> made;
    std::atomic<int> waiting{kPrograms};
    std::atomic<bool> failed{false};

    [[nodiscard]] bool Ready() const noexcept
    {
      return waiting.load(std::memory_order_acquire) == 0 && !failed.load(std::memory_order_relaxed);
    }
  };

  /**
   * `cbFSR3Upscaler`, which all of its passes read.
   */
  struct Fsr3Upscaler::Constants
  {
    std::int32_t drawn[2];
    std::int32_t lastDrawn[2];
    std::int32_t view[2];
    std::int32_t lastView[2];
    std::int32_t drawnRoom[2];
    std::int32_t viewRoom[2];
    float depthToDistance[4];
    float jitter[2];
    float lastJitter[2];
    float motionScale[2];
    float drawnShare[2];
    float motionJitter[2]; // our motion holds none of the offset
    float halfWidth;       // the tangent of half the angle that the view is wide
    float places;
    float seconds;
    float exposureChange;
    float metres;
    float frame;
    float velocityFactor;
    float reactiveScale;
    float shadingChangeScale;
    float accumulatedPerFrame;
    float leastAccumulated;
    float unused[3];
  };

  Fsr3Upscaler::Fsr3Upscaler()
    : mConstants(std::make_unique<Constants>())
  {
    static_assert(kTextureNames <= kTextures);
    static_assert(sizeof(Constants) == 160);
    static_assert(offsetof(Constants, depthToDistance) == 48 && offsetof(Constants, leastAccumulated) == 144);
  }

  Fsr3Upscaler::~Fsr3Upscaler() = default;

  void Fsr3Upscaler::Prepare(
    Device& device,
    const view::Extent window
  )
  {
    if (window != mWindow) {
      mWindow = window;
      mRefused = false;
    }
    if (&device == mDevice && mPrograms != nullptr) {
      return;
    }
    Free();
    mDevice = &device;
    mPrograms = std::make_shared<Programs>();
    constexpr std::uint32_t kNeeded =
      kGpuFeatureVertexPulling | kGpuFeatureCompute | kGpuFeatureTextureWrites | kGpuFeatureManyTextures;
    if ((device.GetGpuDrivenFeatures() & kNeeded) != kNeeded) {
      mPrograms->failed = true;
      scfa::Logf("FSR 3.1: not on this renderer or graphics card (ren_Upscaler)");
      return;
    }
    for (int program = 0; program < kPrograms; ++program) {
      device.RunInBackground([programs = mPrograms, program](Device& on) {
        std::shared_ptr<GpuProgram> made = Make(on, program);
        if (made == nullptr) {
          programs->failed.store(true, std::memory_order_relaxed);
        }
        programs->made[static_cast<std::size_t>(program)] = std::move(made);
        if (programs->waiting.fetch_sub(1, std::memory_order_acq_rel) == 1) {
          scfa::Logf("FSR 3.1: its programs are %s (ren_Upscaler)", programs->failed ? "not all made, off" : "ready");
        }
      });
    }
  }

  bool Fsr3Upscaler::Usable() const noexcept
  {
    return mPrograms != nullptr && !mRefused && mPrograms->Ready();
  }

  void Fsr3Upscaler::Free() noexcept
  {
    mTextures.fill(nullptr);
    mSizes.fill({});
    mRoom = {};
    mView = {};
    mCleared = false;
    mHistoryValid = false;
    mPictureWritten = false;
  }

  void Fsr3Upscaler::MakeTexture(
    const TextureName name,
    const view::Extent size,
    const GpuTargetFormat format,
    const std::uint32_t levels
  )
  {
    mSizes[name] = size;
    if (!mRefused) {
      mTextures[name] = mDevice->CreateWritableTarget(
        static_cast<std::uint32_t>(size.width), static_cast<std::uint32_t>(size.height), format, levels
      );
      mRefused = mTextures[name] == nullptr;
    }
  }

  bool Fsr3Upscaler::MakePicture(
    const view::Extent view
  )
  {
    const view::Extent size{std::max(mWindow.width, view.width), std::max(mWindow.height, view.height)};
    if (mTextures[kPicture] == nullptr || size != mSizes[kPicture]) {
      mPictureWritten = false;
      MakeTexture(kPicture, size, GpuTargetFormat::Rgba8, 1U);
    }
    if (mRefused) {
      Free();
      scfa::Warnf(
        "FSR 3.1: no memory for a view of %dx%d, off until the window has another size", view.width, view.height
      );
      return false;
    }
    return true;
  }

  bool Fsr3Upscaler::MakeRoom(
    const view::Extent drawn,
    const view::Extent view
  )
  {
    if (
      !Usable() || std::min(drawn.width, drawn.height) < kSmallestSide ||
      std::max(drawn.width, drawn.height) > kLargestDrawn || drawn.width > view.width || drawn.height > view.height
    ) {
      return false;
    }
    if (view == mView && drawn.width <= mRoom.width && drawn.height <= mRoom.height) {
      return MakePicture(view);
    }
    // A world whose size changes (Adaptive) gets room for the largest there is, so it starts over once.
    const view::Extent room =
      view == mView ? view::Extent{std::min(view.width, kLargestDrawn), std::min(view.height, kLargestDrawn)} : drawn;
    Free();
    const view::Extent half{room.width / 2, room.height / 2};
    for (const TextureName name : {kAccumulation0, kAccumulation1}) {
      MakeTexture(name, room, GpuTargetFormat::R8);
    }
    for (const TextureName name : {kLuma0, kLuma1, kBetween}) {
      MakeTexture(name, room, GpuTargetFormat::R16Float);
    }
    for (const TextureName name : {kLumaHistory0, kLumaHistory1}) {
      MakeTexture(name, room, GpuTargetFormat::Rgba16Float);
    }
    for (const TextureName name : {kUpscaled0, kUpscaled1}) {
      MakeTexture(name, view, GpuTargetFormat::Rgba16Float);
    }
    for (const TextureName name : {kGlow0, kGlow1}) {
      MakeTexture(name, view, GpuTargetFormat::R16Float);
    }
    MakeTexture(kShadingChangeMask, half, GpuTargetFormat::R8);
    MakeTexture(kNewLocks, view, GpuTargetFormat::R8);
    MakeTexture(kPyramid, half, GpuTargetFormat::Rg16Float, kPyramidLevels);
    MakeTexture(kFarthestHalf, half, GpuTargetFormat::R16Float);
    MakeTexture(kPyramidCount, {1, 1}, GpuTargetFormat::R32Uint);
    MakeTexture(kReactive, room, GpuTargetFormat::Rgba8);
    MakeTexture(kDilatedMotion, room, GpuTargetFormat::Rg16Float);
    MakeTexture(kDilatedDepth, room, GpuTargetFormat::R32Float);
    MakeTexture(kDepthBefore, room, GpuTargetFormat::R32Uint);
    MakeTexture(kFrameInfo, {1, 1}, GpuTargetFormat::Rgba32Float);
    MakeTexture(kMotionPicture, room, GpuTargetFormat::Rg16Float);
    if (!MakePicture(view)) {
      return false;
    }
    mRoom = room;
    mView = view;
    return true;
  }

  void Fsr3Upscaler::Clear(
    const TextureName name,
    const float (&value)[4],
    const std::uint32_t level
  )
  {
    const bool whole = name == kDepthBefore || name == kPyramidCount;
    GpuTextureDispatch dispatch{};
    dispatch.program = mPrograms->made[whole ? kClearUint : kClear].get();
    dispatch.constants[0] = {value, sizeof(value)};
    dispatch.writes[0] = {At(name), level};
    dispatch.groupsX = GroupsOf(std::max(mSizes[name].width >> level, 1));
    dispatch.groupsY = GroupsOf(std::max(mSizes[name].height >> level, 1));
    mDevice->DispatchManyTextures(dispatch);
  }

  void Fsr3Upscaler::WriteMotion(
    const UpscaleInput& input
  )
  {
    MotionConstants constants{};
    constants.inverseViewProjection = input.inverseViewProjection;
    constants.viewProjection = input.viewProjection;
    constants.prevViewProjection = mHistoryValid ? mLastViewProjection : input.viewProjection;
    constants.size[0] = static_cast<float>(input.drawn.width);
    constants.size[1] = static_cast<float>(input.drawn.height);
    constants.size[2] = static_cast<float>(input.view.width) / constants.size[0];
    constants.size[3] = static_cast<float>(input.view.height) / constants.size[1];
    const UpscaleMovers& movers = input.movers;
    if (mHistoryValid && movers.units != nullptr && movers.tiles != nullptr && movers.columns > 0) {
      constants.grid[0] = static_cast<float>(movers.square);
      constants.grid[1] = static_cast<float>(movers.columns);
      constants.grid[2] = 1.0f;
    }
    std::copy(input.eye, input.eye + 3, constants.eye);

    GpuDispatch dispatch{};
    dispatch.program = mPrograms->made[kMotion].get();
    dispatch.bindings.constants = &constants;
    dispatch.bindings.constantBytes = sizeof(constants);
    dispatch.bindings.readBuffers[2] = movers.units;
    dispatch.bindings.readBuffers[3] = movers.tiles;
    dispatch.bindings.writeTargets[0] = At(kMotionPicture);
    dispatch.bindings.readBoundDepth = true;
    dispatch.groupsX = GroupsOf(input.drawn.width);
    dispatch.groupsY = GroupsOf(input.drawn.height);
    mDevice->DispatchGpuProgram(dispatch);
  }

  bool Fsr3Upscaler::FillConstants(
    const UpscaleInput& input
  )
  {
    // A depth gives a distance along the view as 1 / (slope * depth + start); FSR has it as [1] / (depth - [0]).
    const Matrix& inverse = input.inverseViewProjection;
    const float slope = inverse.r[2].w;
    const float start = inverse.r[3].w;
    if (std::abs(slope) < 1.0e-12f) {
      return false; // no perspective
    }
    Constants& constants = *mConstants;
    std::copy(constants.drawn, constants.drawn + 2, constants.lastDrawn);
    std::copy(constants.view, constants.view + 2, constants.lastView);
    std::copy(constants.jitter, constants.jitter + 2, constants.lastJitter);
    constants.drawn[0] = input.drawn.width;
    constants.drawn[1] = input.drawn.height;
    constants.view[0] = input.view.width;
    constants.view[1] = input.view.height;
    std::copy(input.jitter, input.jitter + 2, constants.jitter);
    constants.drawnRoom[0] = mRoom.width;
    constants.drawnRoom[1] = mRoom.height;
    constants.viewRoom[0] = mView.width;
    constants.viewRoom[1] = mView.height;
    const auto length = [](const auto& row) {
      return std::sqrt(row.x * row.x + row.y * row.y + row.z * row.z);
    };
    constants.depthToDistance[0] = -start / slope;
    constants.depthToDistance[1] = 1.0f / slope;
    constants.depthToDistance[2] = length(inverse.r[0]);
    constants.depthToDistance[3] = length(inverse.r[1]);
    constants.halfWidth = constants.depthToDistance[2];
    constants.motionScale[0] = 1.0f; // the motion is in parts of the view
    constants.motionScale[1] = 1.0f;
    constants.drawnShare[0] = static_cast<float>(input.drawn.width) / static_cast<float>(input.view.width);
    constants.drawnShare[1] = static_cast<float>(input.drawn.height) / static_cast<float>(input.view.height);
    const float wanted = static_cast<float>(Fsr3JitterPlaces(constants.drawnShare[0]));
    const auto now = std::chrono::steady_clock::now();
    if (mHistoryValid) {
      constants.places += std::clamp(wanted - constants.places, -1.0f, 1.0f);
      constants.seconds = std::clamp(std::chrono::duration<float>(now - mLastFrame).count(), 0.0f, 1.0f);
      constants.frame += 1.0f;
    } else {
      std::copy(constants.drawn, constants.drawn + 2, constants.lastDrawn);
      std::copy(constants.view, constants.view + 2, constants.lastView);
      constants.places = wanted;
      constants.seconds = 1.0f / 60.0f;
      constants.frame = 0.0f;
    }
    mLastFrame = now;
    constants.exposureChange = 1.0f;
    constants.metres = 1.0f;
    constants.velocityFactor = 1.0f;
    constants.reactiveScale = 1.0f;
    constants.shadingChangeScale = 1.0f;
    constants.accumulatedPerFrame = 1.0f / 3.0f;
    constants.leastAccumulated = -1.0f / 3.0f;
    return true;
  }

  void Fsr3Upscaler::RunPasses(
    const UpscaleInput& input
  )
  {
    const auto pair = [](const TextureName first, const int which) {
      return static_cast<TextureName>(first + which);
    };
    const int now = mTurn;
    const int before = 1 - mTurn;
    if (!mCleared) {
      for (const TextureName name : {kAccumulation0, kAccumulation1, kLuma0, kLuma1}) {
        Clear(name, kNothing);
      }
      mCleared = true;
    }
    if (!mHistoryValid) {
      Clear(pair(kAccumulation0, before), kNothing);
      Clear(kFrameInfo, kNoFrameInfo);
    }
    Clear(kDepthBefore, kFarthest);
    Clear(kPyramidCount, kNothing);
    for (std::uint32_t level = 0U; level < kPyramidLevels; ++level) {
      Clear(kPyramid, kNothing, level);
    }

    const int larger = std::max(input.drawn.width, input.drawn.height);
    const PyramidConstants pyramid{
      .levels = std::min(static_cast<std::uint32_t>(std::bit_width(static_cast<unsigned>(larger))) - 1U, 12U),
      .groups = GroupsOf(input.drawn.width, 64) * GroupsOf(input.drawn.height, 64),
      .groupOffset = {0U, 0U},
      .drawn = {static_cast<std::uint32_t>(input.drawn.width), static_cast<std::uint32_t>(input.drawn.height)},
    };
    using Read = GpuTextureDispatch::Read;
    using Write = GpuTextureDispatch::Write;
    const auto run = [&](
                       const ProgramName program,
                       const std::initializer_list<Read> reads,
                       const std::initializer_list<Write> writes,
                       const std::uint32_t groupsX,
                       const std::uint32_t groupsY
                     ) {
      GpuTextureDispatch dispatch{};
      dispatch.program = mPrograms->made[program].get();
      dispatch.constants[0] = {mConstants.get(), sizeof(Constants)};
      dispatch.constants[1] = {&pyramid, sizeof(pyramid)};
      std::ranges::copy(reads, dispatch.reads);
      std::ranges::copy(writes, dispatch.writes);
      dispatch.groupsX = groupsX;
      dispatch.groupsY = groupsY;
      mDevice->DispatchManyTextures(dispatch);
    };
    const auto read = [this](const TextureName name) {
      return Read{.target = At(name)};
    };
    const auto write = [this](const TextureName name, const std::uint32_t level = 0U) {
      return Write{At(name), level};
    };
    const Read depth{.boundDepth = true};
    const Read colour{.target = &input.colour};
    const Read exposure{}; // none reads 0, which its shaders take for 1
    const Read mask{};     // nothing said of transparent things
    const std::uint32_t drawnX = GroupsOf(input.drawn.width);
    const std::uint32_t drawnY = GroupsOf(input.drawn.height);
    const std::uint32_t pyramidX = GroupsOf(input.drawn.width, 64);
    const std::uint32_t pyramidY = GroupsOf(input.drawn.height, 64);
    const TextureName luma = pair(kLuma0, now);

    // The slots are those of each pass's own file in dependencies/fsr3/passes.
    run(
      kPrepareInputs,
      {read(kMotionPicture), depth, colour},
      {write(kDilatedMotion), write(kDilatedDepth), write(kDepthBefore), write(kBetween), write(luma)},
      drawnX,
      drawnY
    );
    run(
      kLumaPyramid,
      {read(luma), read(kBetween)},
      {write(kPyramidCount),
       write(kFrameInfo),
       write(kPyramid, 0U),
       write(kPyramid, 1U),
       write(kPyramid, 2U),
       write(kPyramid, 3U),
       write(kPyramid, 4U),
       write(kPyramid, 5U),
       write(kFarthestHalf)},
      pyramidX,
      pyramidY
    );
    run(
      kShadingChangePyramid,
      {read(luma), read(pair(kLuma0, before)), read(kDilatedMotion), exposure},
      {write(kPyramidCount),
       write(kPyramid, 0U),
       write(kPyramid, 1U),
       write(kPyramid, 2U),
       write(kPyramid, 3U),
       write(kPyramid, 4U),
       write(kPyramid, 5U)},
      pyramidX,
      pyramidY
    );
    run(
      kShadingChange,
      {read(kPyramid)},
      {write(kShadingChangeMask)},
      GroupsOf(input.drawn.width / 2),
      GroupsOf(input.drawn.height / 2)
    );
    run(
      kPrepareReactivity,
      {read(kDepthBefore),
       read(kDilatedMotion),
       read(kDilatedDepth),
       mask,
       mask,
       read(pair(kAccumulation0, before)),
       read(kShadingChangeMask),
       read(luma),
       exposure},
      {write(kReactive), write(kNewLocks), write(pair(kAccumulation0, now))},
      drawnX,
      drawnY
    );
    run(
      kLumaInstability,
      {exposure,
       read(kReactive),
       read(kDilatedMotion),
       read(kFrameInfo),
       read(pair(kLumaHistory0, before)),
       read(kFarthestHalf),
       read(luma)},
      {write(pair(kLumaHistory0, now)), write(kBetween)},
      drawnX,
      drawnY
    );
    run(
      kAccumulate,
      {exposure,
       read(kReactive),
       read(kDilatedMotion),
       read(pair(kUpscaled0, before)),
       Read{}, // the table of a filter that is worked out instead
       read(kFarthestHalf),
       read(luma),
       read(kBetween),
       colour},
      {write(pair(kUpscaled0, now)), Write{}, write(kNewLocks)},
      GroupsOf(input.view.width),
      GroupsOf(input.view.height)
    );
  }

  void Fsr3Upscaler::Finish(
    const UpscaleInput& input
  )
  {
    const FinishConstants constants{
      .size =
        {static_cast<float>(input.drawn.width),
         static_cast<float>(input.drawn.height),
         static_cast<float>(input.view.width),
         static_cast<float>(input.view.height)},
      .params = {input.jitter[0], input.jitter[1], mHistoryValid ? kGlowShare : 0.0f, 0.0f},
    };
    GpuTextureDispatch dispatch{};
    dispatch.program = mPrograms->made[kFinish].get();
    dispatch.constants[0] = {&constants, sizeof(constants)};
    dispatch.reads[0].target = mTextures[static_cast<std::size_t>(kUpscaled0 + mTurn)].get();
    dispatch.reads[1].target = &input.colour;
    dispatch.reads[2].target = At(kDilatedMotion);
    dispatch.reads[3].target = mTextures[static_cast<std::size_t>(kGlow0 + 1 - mTurn)].get();
    dispatch.writes[0].target = At(kPicture);
    dispatch.writes[1].target = mTextures[static_cast<std::size_t>(kGlow0 + mTurn)].get();
    dispatch.groupsX = GroupsOf(input.view.width);
    dispatch.groupsY = GroupsOf(input.view.height);
    mDevice->DispatchManyTextures(dispatch);
  }

  bool Fsr3Upscaler::Upscale(
    const UpscaleInput& input
  )
  {
    mPictureWritten = false;
    const auto inCorner = [](const view::Area& area) {
      return area.x == 0 && area.y == 0;
    };
    const RenderProfileScope profile("Fsr3");
    if (
      input.depth != nullptr || !inCorner(input.view) || !inCorner(input.drawn) ||
      !MakeRoom({input.drawn.width, input.drawn.height}, {input.view.width, input.view.height}) || !FillConstants(input)
    ) {
      mHistoryValid = false;
      return false;
    }
    WriteMotion(input);
    RunPasses(input);
    Finish(input);
    mLastViewProjection = input.viewProjection;
    mHistoryValid = true;
    mPictureWritten = true;
    mTurn = 1 - mTurn;
    if (input.draws) {
      Draw(input.view);
    }
    return true;
  }

  RenderTarget* Fsr3Upscaler::Picture() const noexcept
  {
    return mPictureWritten ? At(kPicture) : nullptr;
  }

  void Fsr3Upscaler::Draw(
    const view::Area&
  )
  {
    const float none[4]{};
    GpuDrawCall draw{};
    draw.program = mPrograms->made[kDraw].get();
    draw.bindings.constants = none;
    draw.bindings.constantBytes = sizeof(none);
    draw.bindings.targets[0] = At(kPicture);
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    mDevice->DrawGpuProgram(draw);
  }
} // namespace scfa::gal
