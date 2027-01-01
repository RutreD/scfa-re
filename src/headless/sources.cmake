# headless, the console replay runner (docs/reference/SWITCHES.md, "headless"). Paths are relative
# to src/.
#
# SCFA_HEADLESS_SOURCES: its own sources only; the simulation comes from scfa_sim
# (src/CMakeLists.txt, cmake/ScfaPosix.cmake). Every Windows build has headless; SCFA_SERVER_MODE adds the
# wire format and the remote client (src/remote), which --wire-stats, --loopback,
# --command-check and --oracle-check use. Without it the build leaves out SCFA_HEADLESS_SERVER_SOURCES and
# those switches (#if SCFA_SERVER_MODE in the rest). The Linux build is always server mode.

set(SCFA_HEADLESS_SOURCES
  headless/BotObservation.cpp
  headless/BotObsText.cpp
  headless/BotTeamView.cpp
  headless/KeyframeFile.cpp
  headless/ReplayBoneStats.cpp
  headless/ReplayChangeSetCheck.cpp
  headless/ReplayCommandCheck.cpp
  headless/ReplayFile.cpp
  headless/ReplayFpuReport.cpp
  headless/ReplayInboundCheck.cpp
  headless/ReplayKeyframes.cpp
  headless/ReplayLaunchCheck.cpp
  headless/ReplayLuaBadCalls.cpp
  headless/ReplayLuaState.cpp
  headless/ReplayModCheck.cpp
  headless/ReplayMoments.cpp
  headless/ReplayOracleCheck.cpp
  headless/ReplaySeats.cpp
  headless/ReplayViewPacketCheck.cpp
  headless/ReplaySyncSpy.cpp
  headless/PredictTrace.cpp
  headless/SessionLoad.cpp
  headless/SimProbe.cpp
  headless/SimProbeCurve.cpp
  headless/SimProbeMeasure.cpp
  headless/SimProbeReplay.cpp
  headless/SimSpeedCompact.cpp
  headless/SimSpeedPredict.cpp
  headless/SimSpeedReport.cpp
  headless/SimSpeedWorker.cpp
  headless/SimProbeLua.cpp
  headless/StateDigest.cpp
  headless/ReplayViewBench.cpp
  headless/ReplayCommandDump.cpp
  headless/ReplayEffectDump.cpp
  headless/ReplayPoseDump.cpp
  headless/ReplayViewFrameStats.cpp
  headless/HeadlessEntry.cpp
  headless/HeadlessMain.cpp
  headless/GameWindow.cpp
  headless/LiveLockstep.cpp
  headless/LiveOptions.cpp
  headless/ReplayRunner.cpp
  headless/ReplaySyncWriters.cpp
  headless/ReplayWireStats.cpp
  headless/ReplayEffectOps.cpp
  # The server's effect-op encoder (plan WP9.1), which --effect-record measures.
  server/EffectOpEncoder.cpp
  server/EffectOpRecorder.cpp
  server/EffectOpRouter.cpp
)

# What reads a .fafreplay. The game has these from scfa_online, which headless does without.
set(SCFA_HEADLESS_RECORDING_SOURCES
  online/FafReplay.cpp
  online/Json.cpp
  update/Utf8Path.cpp
)

set(SCFA_HEADLESS_SERVER_SOURCES
  headless/BotObservation.cpp
  headless/BotObsText.cpp
  headless/BotTeamView.cpp
  headless/ReplayChangeSetCheck.cpp
  headless/ReplayCommandCheck.cpp
  headless/ReplayInboundCheck.cpp
  headless/ReplayOracleCheck.cpp
  headless/ReplaySeats.cpp
  headless/ReplayViewPacketCheck.cpp
  headless/ReplaySyncSpy.cpp
  headless/PredictTrace.cpp
  headless/ReplayViewBench.cpp
  headless/ReplayCommandDump.cpp
  headless/ReplayEffectDump.cpp
  headless/ReplayPoseDump.cpp
  headless/ReplayViewFrameStats.cpp
  headless/ReplayWireStats.cpp
)
