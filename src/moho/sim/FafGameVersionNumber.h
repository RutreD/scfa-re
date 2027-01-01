// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Added in our engine implementation: the FAF game versions whose engine patches this engine
// carries, as plain macros so the exe's version resource (moho/app/MohoVersion.rc) and
// tools/release/check/Manifest.cpp can read them. Code uses `moho::kFafGameVersionOldestSupported`
// and `moho::kFafGameVersionLatest` (FafGameVersion.h). Raise the latest with each FAF
// release, also one without engine patches (the CI check `faf-game` asks for it): the launcher and FAF's client
// (tools/setup/FafWrap.h) keep a build out of games on a newer version. FafGameVersion.cpp's fix table has the patches.
#pragma once

#define SCFA_FAF_GAME_VERSION_OLDEST 3835
#define SCFA_FAF_GAME_VERSION_LATEST 3841

#define SCFA_FAF_GAME_VERSION_TEXT_(value) #value
#define SCFA_FAF_GAME_VERSION_TEXT(value) SCFA_FAF_GAME_VERSION_TEXT_(value)
/**
 * "3841": the version resource's FafGameVersion value.
 */
#define SCFA_FAF_GAME_VERSION_LATEST_TEXT SCFA_FAF_GAME_VERSION_TEXT(SCFA_FAF_GAME_VERSION_LATEST)
