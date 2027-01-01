// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * The replay player: headless's whole program, and the game's too when started with `/replaykeyframes`,
 * which is how the replay viewer's hidden process writes keyframes this same exe can load.
 */
int HEADLESS_Main(int argc, char** argv);

/**
 * Added in our engine implementation (replay timeline): set in the game's exe (GameEntry.cpp), and read by its WinMain,
 * for `/replaykeyframes`.
 */
extern int (*gGameReplayPlayerMain)(int argc, char** argv);
