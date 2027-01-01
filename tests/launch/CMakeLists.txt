# The rules of the launch commands (launch/, cmake/launch/) and of what builds keep for the next one
# (cmake/ScfaCache.cmake, cmake/ScfaCompilerCache.cmake), and what the short output of the commands says of three logs.
# All of it reads and writes nothing; Rules.h says how to add a rule. Added from tests/CMakeLists.txt (Windows) and
# cmake/ScfaPosix.cmake (Linux and macOS).

include("${PROJECT_SOURCE_DIR}/tools/replays/Sources.cmake")
if(SCFA_PLATFORM_WINDOWS)
  set(_scfa_process "${PROJECT_SOURCE_DIR}/src/platform/windows/ProcessWindows.cpp")
else()
  set(_scfa_process "${PROJECT_SOURCE_DIR}/src/platform/posix/ProcessPosix.cpp")
endif()

add_executable(scfa_launch_tests EXCLUDE_FROM_ALL
  "${CMAKE_CURRENT_LIST_DIR}/ActionsCacheRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/CheckRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/CleanRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/ClockRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/CommandRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/CompileProgramTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/CompilerCacheRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/DisplayRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/EffectRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/EntryRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/FailuresTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/FramesToolTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/CodeCompareTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/SamplerTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/GateTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/GuideRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/KeyRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/LinkerCacheRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/LineRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/LintRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/LinuxRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/LogRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/OptimizeRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/PartRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/PingRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/ProgramTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/ReleaseCheckTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/ReleaseNotesTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/ReleaseRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/ReplayRunnerTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/ReplaySaveRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/ReplayToolTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/ScriptRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/SharedCacheRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/SignalRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/SkipRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/ThreadRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/SourceGateTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/ServerGameTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/SyncRulesTests.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/ToolRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/UpdateRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/UploadRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/VersionRules.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/X87RegistersTests.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/FafGameVersion.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/LicenseLine.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/MathCalls.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/NothrowNew.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/PlatformMacros.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/SharedFields.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/SourceLines.cpp"
  "${PROJECT_SOURCE_DIR}/cmake/gates/X87Includes.cpp"
  ${SCFA_REPLAYS_SOURCES}
  "${_scfa_process}"
  "${PROJECT_SOURCE_DIR}/src/headless/SimProbeReplay.cpp"
  "${PROJECT_SOURCE_DIR}/src/online/FafReplay.cpp"
  "${PROJECT_SOURCE_DIR}/src/online/Json.cpp"
  "${PROJECT_SOURCE_DIR}/src/remote/SyncPolicy.cpp"
  "${PROJECT_SOURCE_DIR}/src/scfa/core/algorithms/SHA256.cpp"
  "${PROJECT_SOURCE_DIR}/tools/frames/Frames.cpp"
  "${PROJECT_SOURCE_DIR}/tools/code-compare/Compare.cpp"
  "${PROJECT_SOURCE_DIR}/tools/sampler/Calls.cpp"
  "${PROJECT_SOURCE_DIR}/tools/release/check/EmbeddedData.cpp"
  "${PROJECT_SOURCE_DIR}/tools/release/check/FafNotes.cpp"
  "${PROJECT_SOURCE_DIR}/tools/release/check/GlibcVersions.cpp"
  "${PROJECT_SOURCE_DIR}/tools/release/check/Manifest.cpp"
  "${PROJECT_SOURCE_DIR}/tools/release/check/Notes.cpp"
  "${PROJECT_SOURCE_DIR}/tools/release/check/ParityGate.cpp"
  "${PROJECT_SOURCE_DIR}/tools/release/check/ProgramVersion.cpp"
  "${PROJECT_SOURCE_DIR}/tools/release/check/ReleaseNotes.cpp")
target_link_libraries(scfa_launch_tests PRIVATE gtest_main scfa_zlib scfa_zstd
  $<$<PLATFORM_ID:Windows>:ws2_32> $<$<PLATFORM_ID:Windows>:ole32> $<$<PLATFORM_ID:Windows>:shell32>)
target_include_directories(scfa_launch_tests PRIVATE
  "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/tools" "${PROJECT_SOURCE_DIR}")
target_compile_features(scfa_launch_tests PRIVATE cxx_std_23)

# Every file here reads the checkout, so none of them has an object that another checkout could use.
target_compile_definitions(scfa_launch_tests PRIVATE "SCFA_SOURCE_DIR=\"${PROJECT_SOURCE_DIR}\""
  "SCFA_TEST_CMAKE=\"${CMAKE_COMMAND}\"" "SCFA_TEST_BUILD=\"${CMAKE_BINARY_DIR}\""
  "SCFA_TEST_HEADLESS=\"$<TARGET_FILE:scfa_test_headless>\""
  "SCFA_SYNC_POLICY_DIR=\"${PROJECT_SOURCE_DIR}/tools/sync-routing/policy\"")

# What ReplayToolTests.cpp and ReplayRunnerTests.cpp start in place of headless.
add_executable(scfa_test_headless EXCLUDE_FROM_ALL "${CMAKE_CURRENT_LIST_DIR}/StandInHeadless.cpp")
target_include_directories(scfa_test_headless PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(scfa_test_headless PRIVATE scfa_codegen # the settings of every program in src and tools
  $<$<PLATFORM_ID:Windows>:shell32>)
target_compile_features(scfa_test_headless PRIVATE cxx_std_23)
set_target_properties(scfa_test_headless PROPERTIES FOLDER "Tests/Toolchain")
add_dependencies(scfa_launch_tests scfa_test_headless)

# The list with which CompilerCacheRules.cpp compiles a few sources as the cache does, also in a build without it.
if(NOT SCFA_PLATFORM_WINDOWS)
  include(ScfaCompileFiles)
  set(_scfa_profile "${SCFA_PGO_PROFILE_USED}") # the commands of a build with a profile name this one
  if(NOT _scfa_profile)
    set(_scfa_profile "${PROJECT_SOURCE_DIR}/cmake/pgo/headless-linux-x64.profdata")
  endif()
  scfa_write_compile_files("${CMAKE_BINARY_DIR}/CMakeFiles/ScfaCompileFilesOfTests.json" "${_scfa_profile}"
    "${CMAKE_BINARY_DIR}/${SCFA_PGO_NAMES_USED}")
  target_compile_definitions(scfa_launch_tests PRIVATE "SCFA_TEST_PROFILE=\"${_scfa_profile}\""
    "SCFA_TEST_COMPILE_FILES=\"${CMAKE_BINARY_DIR}/CMakeFiles/ScfaCompileFilesOfTests.json\"")
endif()

if(SCFA_PLATFORM_WINDOWS)
  target_compile_options(scfa_launch_tests PRIVATE /EHsc)
  target_compile_definitions(scfa_launch_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
set_target_properties(scfa_launch_tests PROPERTIES FOLDER "Tests/Toolchain")
# In a build that looks for wrong memory only these, which run code of this program: the compiler's launcher
# (cmake/ScfaCompile.h), the gates of a build (cmake/gates), the checks and the notes of a release
# (tools/release/check), the reader of x87 registers and that of JSON. The others start CMake's scripts, which a
# sanitizer does not see: 970 s there. OptimizeRules.TheNativeCasesHaveTheirNames compares the names with the sources.
set(_scfa_native
  CompileProgram.KeepsWhatTheScriptKeeps
  CompileProgram.TakesAnObjectFromTheCache
  CompileProgram.KnowsTheListOfEachCMake
  CompileProgram.KeepsNothingWithoutOneCertainList
  CompileProgram.KeepsASourceThatAsksForAFile
  CompileProgram.KeepsNothingWhenAnAnswerChangedForAMoment
  CompileProgram.KeepsNothingWhenAFolderWasSwapped
  CompileProgram.KeepsNothingWhenAFolderCannotBeLookedAt
  CompileProgram.KeepsNothingWhenTheLookAtTheCheckoutFailedOnce
  CompileProgram.KeepsASourceWhenAFolderOfNoHeaderOfItsChanged
  CompileProgram.KeepsNothingWhenAFileOfTheTextAloneWasChanged
  CompileProgram.KeepsASourceOfTheBuildFolder
  CompileProgram.TakesNothingWithAListThatWasCut
  CompileProgram.LooksAtEachFileOnceBeforeAndOnceAfterTheCompile
  CompileProgram.KeepsNothingOfAFileWithoutAState
  CompileProgram.KeepsNothingOfAFileThatOnlyTheCompilerOpens
  CompileProgram.EveryWordAndEveryByteCounts
  CompileProgram.AnOptionThatOnlyTheCompilerGetsCounts
  CompileProgram.KeepsNothingWhenAFileChangedForAMoment
  CompileProgram.AnotherCheckoutFindsTheObject
  CompileProgram.CompilesWithoutTheCacheInTheSameWay
  CompileProgram.KeepsNothingThatDependsOnAFileThatNobodyReads
  CompileProgram.AMistakeIsTheCompilersToTell
  CompileProgram.TakesALongCommandFromAFile
  CompileProgram.TheEndsOfTheLinesCount
  CompileProgram.TheConfigurationFilesCount
  CompileProgram.OneAtATimeWritesAnObject
  CompileProgram.KeepsASourceWithAPrecompiledHeader
  CompileProgram.KeepsNothingWithAHeaderOfOtherFiles
  CompileProgram.KeepsNothingWhenTheHeaderChangedForAMoment
  CompileProgram.KeepsASourceWhileOthersOfItsFolderAreMade
  CompileProgram.NotesNoHeaderWhoseFilesChanged
  CompileProgram.OnlyTheWordEmbedNamesAFile
  MathGate.LooksAtNothingTwice
  MathGate.LooksAtTheChangedObjectAloneAndRefusesItsCall
  MathGate.SeesOtherBytesOfTheSameSize
  MathGate.RefusesAgainWhatNobodyCured
  MathGate.ANewARenamedAndADeletedObject
  MathGate.AChangedListIsComparedWithEveryObjectAndReadsNone
  MathGate.AnotherProgramToolOrTargetLooksAtEverythingAgain
  MathGate.ACheckThatEndedHalfWayLeavesNothingThatCounts
  MathGate.FactsThatSomethingElseChangedCountForNothing
  MathGate.StopsWhenAnObjectChangesWhileItIsRead
  MathGate.APathMayHaveAColonAndABlank
  MathGate.TheListOfObjectsIsWholeOrNothing
  MathGate.StopsWhenItNoLongerSeesWhatIsPlanted
  MathGate.StopsWhenItSeesNoReviewedCallOrAnObjectIsMissing
  MathGate.WindowsOnX86HasTheFunctionsForDoublesAlone
  MathGate.MakesMachineCodeOfIntermediateCodeThatNamesAnOperation
  MathCalls.TheNamesOfTheLibrary
  MathCalls.AFunctionHasOneNameOnEachSystem
  MathCalls.OfAMachOObject
  MathCalls.OfAWindowsObject
  MathCalls.OfAnElfObjectWithAProfile
  PlatformMacros.TheCompilersMacrosAreRefused
  PlatformMacros.ACommentNamesWhatOnlyOneSystemHas
  PlatformMacros.TheNamesOfBeforeAreRefusedWithTheNewOne
  PlatformMacros.OurMacrosAndOtherLinesPass
  PlatformMacros.CoversTheProjectsCodeButTheHeader
  NothrowNew.EachFormIsRefused
  NothrowNew.OtherRequestsNamesAndCommentsPass
  NothrowNew.CoversTheEngineButTheOperators
  SharedFields.DirectWritesAreRefused
  SharedFields.TheHelperReadsAndDeclarationsPass
  SharedFields.CoversTheSimulationButTheHelper
  SourceLines.EveryTrackedFileIsReadAndNamedWithItsLines
  SourceLines.NothingToLookAtIsNoPass
  SourceLines.ARuleThatSeesNothingStopsTheCheck
  SourceLines.OnlyTheAddedLinesOfAChangeCount
  SourceLines.ACommitIsNoOptionAndNoCommand
  SourceLines.AFindIsToldAsACompilerOrGitHubWritesIt
  LicenseLine.StandsAmongTheFirstLines
  LicenseLine.CoversEachCAndCppFileOfTheProject
  LicenseLine.NamesEachFileWithoutIt
  FafGameVersion.ReadsTheRangeAndTheVersion
  FafGameVersion.ABranchAheadOfTheEngineIsRefused
  X87Includes.StayInTheirLayers
  X87Includes.EachSourceIsReadAndNoneMayBeMissing
  X87Registers.OfTheWrongShotAreFound
  X87Registers.AreFoundInEachKindOfRead
  X87Registers.AreFoundAfterEachCalculation
  X87Registers.AreNotAskedForAfterOtherInstructions
  X87Registers.AreRightOnceWritten
  X87Registers.AreFoundInThePartThatWasNotWritten
  X87Registers.AreNotFollowedOverAJump
  X87Registers.OfATextThatIsNoDisassemblyAreNotRead
  OptimizeRules.EachPresetStopsAtAWarningOfCMake

  ReleaseVersion.TheTagItselfPasses
  ReleaseVersion.AnotherOneIsRefusedWhereverItStands
  ReleaseVersion.TheResourceHasItsTextAndItsNumbers
  EmbeddedData.TheResourceIsFoundInAProgramOfEachKind
  EmbeddedData.AFileOfTheCommitThatIsMissingOrOlderIsNamed
  GlibcVersions.ANewerOneIsRefusedUntilItsNeedIsWeak
  GlibcVersions.AFileThatCannotBeReadIsNoPass
  ParityGate.MoreThanFiveNewDesyncsInAHundredStopARelease
  ReleaseList.TheUpdaterFindsOnlyThePackageThatEveryComputerRuns
  ReleaseList.OnlyAReleaseIsMarkedForFafDevelop
  ReleaseList.NothingThatNobodyPlayedGoesOut
  ReleaseList.SaysWhichVersionsOfTheGameItWasTestedWith
  NotesText.ALineEndsWhereUnicodeSaysSo
  NotesText.LettersOfSeveralBytesStayWhole
  NotesText.AWordIsFoundOnlyAsAWordOfItsOwn
  NotesText.TheCommitsOfALogAreReadWhole
  ReleaseHeadings.TheScopeOfACommitPicksOne
  ReleaseHeadings.AreThoseOfTheChangelog
  ReleasePages.EachNoteHasItsAreaAndItsType
  ReleasePages.ASquashMergeGivesEachOfItsNotes
  ReleasePages.TheListOfAVersionHasNewFirstAndRemarksLast
  ReleasePages.AListWithAGapGoesToNobody
  ReleasePages.ThePackagesForNewerProcessorsAreNamed
  ReleasePages.SayWhatAPlayerOfTheMacAppNeeds
  ReleasePages.ThePageSaysWhatWasChecked
  ReleasePages.ThePageStaysShortEnoughForGitHub
  FafNotes.OurLauncherOurServersAndOtherSystemsAreLeftOut
  FafNotes.ACommitToOurCopyOfFafsLuaAloneIsLeftOut
  FafNotes.TheCategoriesAreThoseOfFafsChangelog
  FafNotes.ADraftReadsBack
  FafNotes.ACutSummaryAndAWrappedNoteAreRead
  FafNotes.ALineThatBelongsNowhereIsRefused
  FafNotes.TheFilesForFafSayTheSame
  ReplayTool.AGameThatDiffersIsADesync
  ReplayTool.ASplitOfTheLiveGameIsNoneOfOurs
  ReplayTool.TheChecksOfAServersViewNeedTheirWord
  ReplayTool.AStretchThatMatchesIsNoPass
  ReplayTool.WhoHasLeftIsNotCompared
  ReplayTool.PointsTakeTheirShareOfTheDiskAndNoMore
  ReplayTool.OnlyAWholePointIsKept
  ReplayTool.AGameStartsFromNoDamagedPoint
  ReplayTool.TheSystemLimitsTheFilesOfAStretch
  ReplayTool.ADamagedRecordingIsFetchedAgainOrNamed
  ReplayTool.AProgramHasEndedWhenItIsStopped
  ReplayTool.AGameThatDiffersIsStoppedAndLeavesNothing
  ReplayTool.ARecordingIsReadAndCut
  ReplayTool.ARecordingIsUnpackedForTheOriginalGame
  ReplayTool.ASeedDrawsTheReplaysThatItAlwaysDrew
  ReplayTool.ABinHoldsWhatItsJobHasTimeFor
  ReplayTool.AFailureThatIsExpectedDoesNotCount
  ReplayTool.ATimedRunIsComparedReplayByReplay
  ReplayTool.TheChartsShowEachReplayOfARunOnce
  ReplayTool.ASignInWaitsForItsCodeAndIsKept
  ReplayTool.AnExportRenewsItsKeyAndABuildListsWhatCanBePlayed
  ReplayTool.OptionsForTheEngineAreSplitAsAShellDoes
  ReplayTool.NoNameInAZipLeadsOutOfItsFolder
  ReplayTool.APlaceOfAPatternTakesWhatItNames
  ReplayRunner.TheCoreSetIsPlayedFirstAndNothingTwice
  ReplayRunner.AProgramReadsWhatAnotherWrites
  ReplayRunner.PlaysThePoolAndStopsWhenItIsTold
  ReplayRunner.KeepsWhatAnAnalysisOfADesyncNeeds
  ReplayRunner.PausesWhenNoGameStarts
  ReplayRunner.RecordsAGameOnceWhenItsFilesCannotBeKept
  ReplayRunner.EndsTheGamesOfARunnerThatWasKilled
  ReplayRunner.RunsInANewFolderUntilItIsTold
  ReplayRunner.TheInitFileBringsMapsModAndHook
  ReplayRunner.TakesFromTheVaultWhatCanBePlayed
  ReplayRunner.ALostDownloadIsTriedAgain
  ReplayRunner.TheScreenFitsItsWindow
  SyncRules.OrderOfAListAndAddressesMeanNothing
  SyncRules.ValueIsWrittenAsLuaWould
  SyncRules.DamagedTableIsRefused
  SyncRules.DamagedDumpIsRefused
  SyncRules.IdsOfUnits
  SyncRules.EachKindOfKeyFindsItsRoute
  SyncRules.WhatIsNoUnitGoesToAllWhoGetTheirOwnAndToNoAlly
  SyncRules.AlliesHoldFromTheirBeatOn
  SyncRules.EndOfAUnitStaysWithItsOwner
  SyncRules.KeyOfAPlayersOwnRunIsCountedApart
  SyncRules.SummaryComesBackFromItsFile
  SyncRules.RouteNeedsEnoughGames
  SyncRules.OneCounterexampleIsEnough
  SyncRules.AcceptedRuleChangesOnlyWhenToldTo
  SyncRules.KeyThatWasAlwaysEmptyCountsAsUnseen
  SyncRules.ServersTableAgainstThePlayersOwn
  SyncRules.LabelOfAWreckMayComeLater
  SyncRules.AcceptedPoliciesAreTheCompiledTable
  SyncRules.LinesThatWriteAKey
  SyncRules.FunctionThatALineIsIn
  SyncRules.FunctionIsCoveredByOneThatCallsIt
  SyncRules.RouterSaysWhatItCovers
  SyncRules.FromRunsToAPolicy
  SyncRules.WrongCallSaysWhatIsWrong
)
set(_scfa_only "")
if(SCFA_ASAN)
  list(JOIN _scfa_native ":" _scfa_only)
  set(_scfa_only "--gtest_filter=${_scfa_only}")
endif()
# In parts, so that ctest shares the cases between the processors: GoogleTest gives each case to exactly one of them.
# There are more parts than processors on GitHub's runners, because the cases are not equally long. COST starts the parts
# before the short tests, else the longest ones begin last and everything waits for them.
set(_scfa_parts 8)
foreach(_scfa_part RANGE 1 ${_scfa_parts})
  math(EXPR _scfa_index "${_scfa_part} - 1")
  add_test(NAME launch_${_scfa_part} COMMAND scfa_launch_tests ${_scfa_only})
  set_tests_properties(launch_${_scfa_part} PROPERTIES LABELS "Launch" COST 100
    ENVIRONMENT "GTEST_TOTAL_SHARDS=${_scfa_parts};GTEST_SHARD_INDEX=${_scfa_index}")
endforeach()
# That the parts have every case. Not in a part alone, where it would go with the part that is gone.
add_test(NAME launch_parts COMMAND scfa_launch_tests --gtest_filter=CheckRules.ThePartsOfLaunchHaveEachCase*)
set_tests_properties(launch_parts PROPERTIES LABELS "Launch")

# `scfa ... with <pull requests>` with the real git on small repositories. It writes about 2 MB, into its own folder.
add_test(NAME with_pull_requests COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_BINARY_DIR}/with-test"
  -P "${CMAKE_CURRENT_LIST_DIR}/with.cmake")
set_tests_properties(with_pull_requests PROPERTIES LABELS "Launch" SKIP_REGULAR_EXPRESSION "skipped: ")

# `scfa clean` on a small shared cache of its own. It writes about 30 MB, into its own folder.
add_test(NAME clean_cache COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_BINARY_DIR}/clean-cache-test"
  -P "${CMAKE_CURRENT_LIST_DIR}/clean-cache.cmake")
set_tests_properties(clean_cache PROPERTIES LABELS "Launch")

# A library that the build makes once, with the real Ninja, after a header of it is gone. It writes a few kB.
add_test(NAME lost_files COMMAND "${CMAKE_COMMAND}" "-DBUILD=${CMAKE_BINARY_DIR}"
  "-DWORK=${CMAKE_BINARY_DIR}/lost-files-test" -P "${CMAKE_CURRENT_LIST_DIR}/lost-files.cmake")
set_tests_properties(lost_files PROPERTIES LABELS "Launch")

# A new commit links only the programs that people get again. It asks Ninja, and writes nothing.
add_test(NAME commit_reach COMMAND "${CMAKE_COMMAND}" "-DBUILD=${CMAKE_BINARY_DIR}"
  -P "${CMAKE_CURRENT_LIST_DIR}/commit-reach.cmake")
set_tests_properties(commit_reach PROPERTIES LABELS "Launch")

# A build plan that takes something of this computer alone is refused: cmake/ScfaCheckPlanPaths.cmake.
add_test(NAME plan_paths COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_BINARY_DIR}/plan-paths-test"
  -P "${CMAKE_CURRENT_LIST_DIR}/plan-paths.cmake")
set_tests_properties(plan_paths PROPERTIES LABELS "Launch")

# A changed, added or removed file of data/scfa reaches the built game, with the real Ninja. It writes a few kB.
add_test(NAME data_folder COMMAND "${CMAKE_COMMAND}" "-DBUILD=${CMAKE_BINARY_DIR}"
  "-DWORK=${CMAKE_BINARY_DIR}/data-folder-test" -P "${CMAKE_CURRENT_LIST_DIR}/data-folder.cmake")
set_tests_properties(data_folder PROPERTIES LABELS "Launch")

# The sanitizers of the LLVM that the build has fetched. Elsewhere the build of `scfa test memory` itself shows it.
if(SCFA_PLATFORM_MACOS)
  add_test(NAME sanitizers_start COMMAND "${CMAKE_COMMAND}" "-DCOMPILER=${CMAKE_C_COMPILER}" "-DSDK=${CMAKE_OSX_SYSROOT}"
    "-DWORK=${CMAKE_BINARY_DIR}/sanitizers-test" -P "${CMAKE_CURRENT_LIST_DIR}/sanitizers.cmake")
  set_tests_properties(sanitizers_start PROPERTIES LABELS "Launch")
endif()

# Edits in the folder of a library outlive a new patch or release of it. A library of a few bytes, no download.
add_test(NAME kept_edits COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_BINARY_DIR}/kept-edits-test"
  -P "${CMAKE_CURRENT_LIST_DIR}/kept-edits.cmake")
set_tests_properties(kept_edits PROPERTIES LABELS "Launch")

# What the job of each night makes of the answers of servers.
add_test(NAME tool_updates COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/tool-updates.cmake")
set_tests_properties(tool_updates PROPERTIES LABELS "Launch")

# raise-tools.sh and tool-updates-report.sh with the real git against a bare remote of its own and only gh imitated:
# the two refusals of GitHub, an unknown failure, a master that moved on, rows that stand already, and gh refusing
# the pull request. The launch_ name is chosen by .github/workflows/check-files.yml (-R "^launch_"), so it runs in
# each pull request; without bash it fails, on every system alike.
add_test(NAME launch_raise_tools COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_BINARY_DIR}/raise-tools-test"
  -P "${CMAKE_CURRENT_LIST_DIR}/raise-tools.cmake")
set_tests_properties(launch_raise_tools PROPERTIES LABELS "Launch")

# What a failed job on GitHub keeps, with the real ctest on three small tests. It writes some kB, into its own folder.
add_test(NAME red_job COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_BINARY_DIR}/red-job-test"
  -P "${CMAKE_CURRENT_LIST_DIR}/red-job.cmake")
set_tests_properties(red_job PROPERTIES LABELS "Launch")

# Which entries of GitHub's cache go. It writes some kB, into its own folder.
add_test(NAME cache_entries COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_BINARY_DIR}/cache-entries-test"
  -P "${CMAKE_CURRENT_LIST_DIR}/cache-entries.cmake")
set_tests_properties(cache_entries PROPERTIES LABELS "Launch")

# A build tool that is missing or too old is fetched, from a folder in place of a server.
add_test(NAME bring_tools COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_BINARY_DIR}/bring-tools-test"
  -P "${CMAKE_CURRENT_LIST_DIR}/bring-tools.cmake")
set_tests_properties(bring_tools PROPERTIES LABELS "Launch")

# Which files of a package the checks of a release look at. It writes some kB, and builds the program of the checks once.
add_test(NAME release_files COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_BINARY_DIR}/release-files-test"
  -P "${CMAKE_CURRENT_LIST_DIR}/release-files.cmake")
set_tests_properties(release_files PROPERTIES LABELS "Launch")

# FAF's Java client starts the Mac app and the Linux download through their launchers. Neither test needs a Mac or game files.
if(UNIX)
  add_test(NAME macos_launcher COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_BINARY_DIR}/macos-launcher-test"
    -P "${CMAKE_CURRENT_LIST_DIR}/macos-launcher.cmake")
  add_test(NAME faf_client_linux COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_BINARY_DIR}/faf-client-linux-test"
    -P "${CMAKE_CURRENT_LIST_DIR}/faf-client-linux.cmake")
  set_tests_properties(macos_launcher faf_client_linux PROPERTIES LABELS "Launch")
endif()

# The program that plays recorded games, built by itself as `scfa test <how> replays` and the jobs at GitHub build it.
add_test(NAME replays_tool COMMAND "${CMAKE_COMMAND}" -P "${PROJECT_SOURCE_DIR}/tools/replays/Build.cmake")
set_tests_properties(replays_tool PROPERTIES LABELS "Launch" COST 90)

# Which commits its notes are made of, with the real git on a small repository. It writes some kB, and uses that program.
add_test(NAME release_notes COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_BINARY_DIR}/release-notes-test"
  -P "${CMAKE_CURRENT_LIST_DIR}/release-notes.cmake")
set_tests_properties(release_notes PROPERTIES LABELS "Launch")

# The tests link the engine from one response file, with the real Ninja and compiler. It writes a few MB.
if(WIN32)
  add_test(NAME engine_objects COMMAND "${CMAKE_COMMAND}" "-DBUILD=${CMAKE_BINARY_DIR}"
    "-DWORK=${CMAKE_BINARY_DIR}/engine-objects-test" -P "${CMAKE_CURRENT_LIST_DIR}/engine-objects.cmake")
  set_tests_properties(engine_objects PROPERTIES LABELS "Launch")
endif()

# The compiler cache with the real ccache and compiler. It writes a few MB, into its own folder.
add_test(NAME compiler_cache COMMAND "${CMAKE_COMMAND}" "-DBUILD=${CMAKE_BINARY_DIR}"
  "-DWORK=${CMAKE_BINARY_DIR}/compiler-cache-test" -P "${CMAKE_CURRENT_LIST_DIR}/compiler-cache.cmake")
set_tests_properties(compiler_cache PROPERTIES LABELS "Launch" SKIP_REGULAR_EXPRESSION "skipped: ")

# When `scfa` leaves CMake out, with the real git and CMake on a small repository in its own folder.
add_test(NAME configured COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_BINARY_DIR}/configured-test"
  "-DNINJA=${CMAKE_MAKE_PROGRAM}" -P "${CMAKE_CURRENT_LIST_DIR}/configured.cmake")
set_tests_properties(configured PROPERTIES LABELS "Launch")
