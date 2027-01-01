# The sources of scfa_replays but Main.cpp: its tests are built from them too (tests/launch/CMakeLists.txt).

# Engine addition: https://github.com/Draiget/scfa-re/issues/908
set(SCFA_REPLAYS_SOURCES "")
foreach(_scfa_source Api Charts Corpus Course Export Faf Files Home HomeCommands HomeGame HomePool HomeRunner HomeScreen
  ManifestCommand Measure Options Pack PerfReport Plan Prepare Prewarm Probe Recording Report ServerGame Shard
  ShardCommand Stage Stretch SyncCommand SyncRules SyncTable SyncWriters Text UnpackCommand Views Zip)
  list(APPEND SCFA_REPLAYS_SOURCES "${CMAKE_CURRENT_LIST_DIR}/${_scfa_source}.cpp")
endforeach()
if(SCFA_PLATFORM_WINDOWS)
  list(APPEND SCFA_REPLAYS_SOURCES "${CMAKE_CURRENT_LIST_DIR}/HomeSystemWindows.cpp")
else()
  list(APPEND SCFA_REPLAYS_SOURCES "${CMAKE_CURRENT_LIST_DIR}/HomeSystemPosix.cpp")
endif()
