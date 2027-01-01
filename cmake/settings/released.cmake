# Released: what a game that people download has to be built with. The switches are those behind WHEN in the other files;
# one that a system does without says why. The mode RELEASE demands them (cmake/settings/modes.cmake).
#
# GUARDED(speed): each `yes`.
#   Why: nobody sees that a package is slower than it could be. Until 2026 only Windows x64 had a profile and ThinLTO.
#   Evidence: docs/reference/SWITCHES.md, "What a released game is built with"
#   Guard: cmake/ScfaCheckSettings.cmake stops the build, and OptimizeRules looks at the presets.
#   To change it: a measurement that shows no gain, in the pull request. With a fault both stay, the switch and the
#     right result: docs/rules/every-gain-stays-and-the-cause-is-cured.md

scfa_released(OPTIMIZED "the optimized configuration"
  WINDOWS yes LINUX yes MACOS yes ANDROID yes ANDROID+X64 "-- only emulators run it")
# That a warning stops the build is not demanded here: it changes nothing in the game, and who has a newer compiler can
# switch it off (docs/development/BUILDING.md, "Settings"). `scfa package` demands it (release-base in CMakePresets.json).
scfa_released(PROFILE "optimized for what recorded games ran"
  WINDOWS yes LINUX yes MACOS yes ANDROID yes ANDROID+X64 "-- only emulators run it")
scfa_released(THINLTO "optimized across files"
  WINDOWS yes LINUX yes MACOS yes ANDROID yes ANDROID+X64 "-- only emulators run it")
scfa_released(VTABLES "a virtual call with one target is a direct one"
  WINDOWS yes LINUX yes MACOS yes ANDROID yes ANDROID+X64 "-- only emulators run it")
# Of each pair the games that were played with ThinLTO and direct calls, every checksum equal. One pair's games prove nothing
# for another. A number stands here only when that game was played with this very pair, a trial and a throwaway commit
# included: whoever reads it takes it for a proof, and no program can tell an invented one. Until then the pair says "GAP
# (<page>)": it builds, no release publishes it, and OptimizeRules.EachReleasedPairWasPlayed is red.
scfa_played(THINLTO
  WINDOWS+X86 "28013263 28016454 28063699 (https://github.com/Draiget/scfa-re/pull/863)"
  WINDOWS+X64 "28013263 28016454 28063699 (https://github.com/Draiget/scfa-re/pull/863)"
  LINUX+X64 "28013263 28016454 28063699 (https://github.com/Draiget/scfa-re/pull/863)"
  MACOS+ARM64 "28013263 28016454 28063699 (https://github.com/Draiget/scfa-re/pull/863)"
  ANDROID+ARM64 "28013263 28016454 28063699 (https://github.com/Draiget/scfa-re/pull/863)")
