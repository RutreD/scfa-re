// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ui_TexturePrefetch`).
//
// The battle interface reads and decodes its images on the main thread while Lua builds it: in the first game frame
// and the next few, a second or more of main-thread time on a map load. The images it loaded in its first
// kRecordSeconds are kept in `ui-textures.txt` in the local cache folder, in the order it first asked for them; the
// next loading screen hands that list to the resource manager's prefetch worker in that order, so the interface finds
// them read and decoded. The list keeps an image for kKeepGames games without it, so both looks and every faction's
// images stay in it.
//
// Two more lists work the same way: `ui-textures-late.txt` holds what the battle interface loads after its first
// kRecordSeconds (the Options window, the score board, chat), prefetched with the first list and kept until the
// interface goes; `ui-textures-menu.txt` holds what the menus load (launcher, lobby), prefetched as they start and
// kept until a game starts.

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace moho
{
  /**
   * `ui_TexturePrefetch`: 1 (the default) prefetches the interface's images while a game loads, where the backend
   * decodes off the main thread and the process has kMinCpus; 0 doesn't.
   */
  extern bool ui_TexturePrefetch;

  namespace ui_texture_prefetch
  {
    /**
     * How long after the interface is created the images it loads are recorded.
     */
    inline constexpr int kRecordSeconds = 30;

    /**
     * The CPUs the process needs for the prefetch: with two, the worker took time from the loading and main threads
     * and the first game frame got longer.
     */
    inline constexpr unsigned kMinCpus = 4U;

    /**
     * Games an image stays in the list without being loaded again.
     */
    inline constexpr int kKeepGames = 4;

    /**
     * Lists with more images than this drop the ones unused for longest.
     */
    inline constexpr std::size_t kListLimit = 4000U;

    /**
     * The list's entries in the order they are prefetched: an image path and the games since it was last loaded.
     */
    using ImageList = std::vector<std::pair<std::string, int>>;

    /**
     * The list file's `<games> <path>` lines in their order, at most kListLimit; a line that doesn't read so, is
     * kKeepGames games old or repeats an earlier path is left out.
     */
    [[nodiscard]] ImageList ParseList(std::string_view text);

    /**
     * The next list's text: `recorded` (this game's images, in the order it loaded them) at 0 games, then the rest of
     * `previous` a game older, youngest first, until kKeepGames; past `limit` the last lines are dropped.
     */
    [[nodiscard]] std::string
    NextList(const ImageList& previous, const std::vector<std::string>& recorded, std::size_t limit);

    /**
     * A game's loading screen starts: queue the list's images on the prefetch worker (main thread).
     */
    void OnLoadingStarted();

    /**
     * The battle interface is about to be built: start recording the images it loads (main thread).
     */
    void OnInterfaceCreating();

    /**
     * An image file was loaded for the interface (under the batch texture lock).
     */
    void OnImageLoaded(std::string_view path);

    /**
     * Once a frame: ends the recording kRecordSeconds after the interface was created (main thread).
     */
    void OnFrame();

    /**
     * The battle interface is going away: write the list and let go of what was prefetched (main thread).
     */
    void OnInterfaceDestroyed();

    /**
     * The menus are about to be built: queue their list and record what they load (main thread).
     */
    void OnFrontEndStarting();

    /**
     * The menus are going away (a game starts): write their list and let go of what was prefetched (main thread).
     */
    void OnFrontEndEnded();

    /**
     * The game is closing: write the lists still recording now, on this thread (main thread).
     */
    void OnExit();
  } // namespace ui_texture_prefetch
} // namespace moho
