// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Stretch.h"

#include "platform/PlatformDefines.h"

#include "zstd.h"

#include <algorithm>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <numeric>
#include <set>

#if SCFA_PLATFORM_POSIX
#include <csignal>
#include <sys/resource.h>
#endif

namespace scfa::replays
{
  namespace
  {
    constexpr int kFormat = 2;         ///< another one when the digest or a point's file means something else
    constexpr long long kEarlier = 16; ///< beats that a point is asked for before the stretch: the sim runs 10 ahead
    constexpr long long kNear =
      100; ///< a point so many beats before the stretch is as good as one at it, as the start is
    constexpr long long kTail = 20; ///< beats behind the last checksum: at the end of a cut recording the players leave
    constexpr std::int64_t kCopies = 2; ///< a packed point is written here and in the cache
    constexpr const char* kNotSaved = "no point was saved";

    std::string Decimal(
      std::int64_t bytes
    )
    {
      return Megabytes(static_cast<double>(bytes), 1e6);
    }

    /**
     * Of every file at any depth of <root> but those that <without> names: its name there and its content.
     */
    std::string TreeDigest(
      const fs::path& root,
      const std::function<bool(const std::string& name)>& without = {}
    )
    {
      std::set<std::string> lines;
      for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_directory() && (!without || !without(TextOf(entry.path().filename())))) {
          lines.insert(TextOf(entry.path().lexically_relative(root)) + ' ' + FileDigest(entry.path()) + '\n');
        }
      }
      return DigestOf(std::accumulate(lines.begin(), lines.end(), std::string()));
    }

    /**
     * Unpacks a point, no byte more than <size>, whatever the file holds. Throws and leaves nothing when it is not the
     * point that was saved: zstd compares the digest that headless had it write at the end.
     */
    void Unpack(
      const fs::path& path,
      const fs::path& to,
      std::int64_t size
    )
    {
      std::ifstream in(path, std::ios::binary);
      std::ofstream out(to, std::ios::binary | std::ios::trunc);
      const std::unique_ptr<ZSTD_DStream, std::size_t (*)(ZSTD_DStream*)> stream(
        ZSTD_createDStream(), ZSTD_freeDStream
      );
      std::string packed(ZSTD_DStreamInSize(), '\0');
      std::string block(ZSTD_DStreamOutSize(), '\0');
      std::int64_t done = 0;
      std::size_t left = 1; // of the packed data, as zstd says: 0 at the end
      bool damaged = !in;
      while (!damaged && done <= size && out) {
        in.read(packed.data(), static_cast<std::streamsize>(packed.size()));
        ZSTD_inBuffer from{packed.data(), static_cast<std::size_t>(in.gcount()), 0};
        if (from.size == 0) {
          break;
        }
        while (!damaged && done <= size && (from.pos < from.size)) {
          ZSTD_outBuffer into{block.data(), block.size(), 0};
          left = ZSTD_decompressStream(stream.get(), &into, &from);
          damaged = ZSTD_isError(left) != 0;
          done += static_cast<std::int64_t>(into.pos);
          out.write(block.data(), static_cast<std::streamsize>(done <= size ? into.pos : 0));
        }
      }
      out.close();
      std::error_code ignored;
      if (!out) { // the disk may be full: that says nothing about the point
        fs::remove(to, ignored);
        throw Failure(std::format("{} could not be written", TextOf(to)));
      }
      if (damaged || left != 0 || done != size) {
        fs::remove(to, ignored);
        throw Failure(std::format("the saved point {} is damaged", TextOf(path.filename())));
      }
    }
  } // namespace

  // ---- Which beats ----

  Span::Span(
    long long first,
    std::optional<long long> last,
    Checksums recorded
  )
    : first(first)
    , recorded(std::move(recorded))
  {
    // A checksum covers the beats since the one before it, so the first one at or behind `last` ends the stretch.
    whole = !last || this->recorded.lower_bound(*last) == this->recorded.end();
    for (auto one = this->recorded.lower_bound(first); one != this->recorded.end(); ++one) {
      asked.push_back(one->first);
      if (last && one->first >= *last) {
        break;
      }
    }
    needed = std::max(last.value_or(0), asked.empty() ? 0 : asked.back());
  }

  bool Span::Reached(
    const Course& course,
    std::optional<long long> beats
  ) const
  {
    if (!whole) {
      return course.beat >= needed; // and not `the game ended`: a cut recording ends too
    }
    return course.ended || course.over || (beats.value_or(0) != 0 && course.beat >= *beats - 2);
  }

  std::optional<long long> Span::Compare(
    const std::map<long long, std::string>& sims
  )
  {
    std::set<std::string> left; // the players whose own game was another one from some beat on
    for (const long long beat : asked) {
      const auto sim = sims.find(beat);
      if (sim == sims.end()) {
        continue;
      }
      bool some = false;
      bool same = false;
      for (const auto& [checksum, names] : recorded[beat]) {
        if (std::ranges::all_of(names, [&](const std::string& name) {
          return left.contains(name);
        })) {
          continue;
        }
        some = true;
        same = same || checksum == sim->second;
      }
      if (!some) {
        continue;
      }
      if (!same) {
        return beat;
      }
      for (const auto& [checksum, names] : recorded[beat]) {
        if (checksum != sim->second) {
          left.insert(names.begin(), names.end());
        }
      }
      compared.push_back(beat);
    }
    return std::nullopt;
  }

  // ---- The points ----

  std::int64_t FreeDiskAt(
    const fs::path& folder
  )
  {
    return static_cast<std::int64_t>(fs::space(folder).available);
  }

  void LimitFiles(
    [[maybe_unused]] const fs::path& folder
  )
  {
#if SCFA_PLATFORM_POSIX
    // Whatever a fault of theirs may be. The signal that comes with it is ignored here and in headless, which takes
    // that over: its save fails, and the game goes on.
    rlimit limit{};
    if (getrlimit(RLIMIT_FSIZE, &limit) == 0) {
      const auto half = static_cast<rlim_t>(FreeDiskAt(folder) / 2);
      limit.rlim_cur = limit.rlim_max == RLIM_INFINITY ? half : std::min(half, limit.rlim_max);
      (void)std::signal(SIGXFSZ, SIG_IGN);
      (void)setrlimit(RLIMIT_FSIZE, &limit);
    }
#endif
  }

  PointNames::PointNames(
    const fs::path& headless,
    const fs::path& pack,
    const JsonNode& settings
  )
  {
    std::string libraries; // beside the program, which loads them
    for (const std::string& name : NamesIn(headless.parent_path())) {
      if (name.ends_with(".dll") || name.ends_with(".dylib") || name.ends_with(".so") || name.contains(".so.")) {
        libraries += name + ' ' + FileDigest(headless.parent_path() / PathOf(name)) + '\n';
      }
    }
    common_ = std::format(
      "format {}\nprogram {}\n{}game {}\nsettings {}\n",
      kFormat,
      FileDigest(headless),
      libraries,
      // Not the init file of a replay that is made ready now: what it says is in `settings`, but for its own folders.
      TreeDigest(
        pack,
        [](const std::string& name) {
      const std::string whole = "/" + name + "/";
      return Match(whole, "/init_%d.lua/").has_value();
    }
      ),
      Written(settings)
    );
  }

  std::string PointNames::Of(
    const Prepared& prepared
  ) const
  {
    // The replay's own folder has the recording, its map, its mods and its Game.prefs.
    return DigestOf(std::format("{}replay {}\nfiles {}\n", common_, prepared.id, TreeDigest(prepared.run)));
  }

  Stretch::Stretch(
    Settings settings,
    FreeDisk freeDisk
  )
    : settings_(std::move(settings))
    , free_(std::move(freeDisk))
  {
    // What this run may write for its points, all games and every copy: a share of what was free before the first copy.
    // headless packs a point while it saves it, counts, and writes no byte over the limit that it gets, on any system
    // (src/headless/KeyframeFile.h).
    room_ = (free_(settings_.points) + settings_.fetched) * settings_.share / 100;
    left_ = room_ - settings_.fetched;
    const std::string names = Load(settings_.points / "names.txt");
    waiting_ = std::ssize(Lines(names));
  }

  fs::path Stretch::FolderOf(
    long long id
  ) const
  {
    return settings_.points / std::to_string(id);
  }

  std::optional<Stretch::Saved> Stretch::SavedBefore(
    long long id
  ) const
  {
    std::optional<Saved> newest;
    for (const std::string& name : NamesIn(FolderOf(id))) {
      const std::string whole = "/" + name + "/";
      const auto numbers = Match(whole, "/%d-%d.point.zst/"); // the beat and the size unpacked
      // One at the stretch's first beat isn't taken: the first packet after a load publishes everything again, so that
      // beat looks different from outside.
      if (numbers && WholeOf(numbers->front()) < settings_.first) {
        const Saved saved{WholeOf((*numbers)[0]), WholeOf((*numbers)[1]), FolderOf(id) / PathOf(name)};
        if (!newest || saved.beat >= newest->beat) {
          newest = saved;
        }
      }
    }
    return newest;
  }

  std::int64_t Stretch::Offered(
    const fs::path& folder
  ) const
  {
    return std::min(left_, free_(folder) * settings_.share / 100); // others may have filled the disk since it began
  }

  bool Stretch::Take(
    std::int64_t size,
    std::int64_t offered
  )
  {
    // It counts as written before anybody writes it. Who works out <size> from the offer hands over the same number:
    // the free disk may be another one a moment later.
    if (size > offered) {
      return false;
    }
    left_ -= size;
    return true;
  }

  std::string Stretch::WhyNot(
    std::int64_t size
  ) const
  {
    if (size == 0) {
      return std::format("nothing is left of the {} that a run may write for its points", Decimal(room_));
    }
    if (size <= left_) {
      return std::format("it needs {}, more than {}% of what is free on the disk now", Decimal(size), settings_.share);
    }
    return std::format(
      "it needs {}, and of the {} that a run may write for its points {} are left",
      Decimal(size),
      Decimal(room_),
      Decimal(left_)
    );
  }

  void Stretch::NotSaved(
    const StretchedGame& game,
    const std::string& why,
    Words& notes
  )
  {
    notes.push_back(std::format("{}: {}", kNotSaved, why));
    unsaved_.push_back(std::format("game {}: {}", game.id, why));
  }

  // ---- One game ----

  Words Stretch::Begin(
    StretchedGame& game,
    const std::string& stream,
    Words& notes
  )
  {
    game.span.emplace(settings_.first, settings_.last, ChecksumsOf(stream));
    Words options = {"--digests", TextOf(game.run / "sims.txt")};
    if (!game.span->whole && game.span->needed + kTail < game.beats.value_or(0)) {
      Save(game.scfa, CutAt(stream, game.span->needed + kTail));
    }
    if (const std::optional<Saved> saved = SavedBefore(game.id)) {
      if (Take(saved->size, Offered(game.run))) {
        const fs::path raw = game.run / "from.point";
        try {
          Unpack(saved->path, raw, saved->size);
          game.start = saved->beat;
          options.append_range(Words{"--resume-from", TextOf(raw)});
        } catch (const std::exception& why) {
          notes.push_back(std::format("{}, so the game is played from its start", why.what()));
        }
      } else {
        notes.push_back(std::format("no room to unpack the point of beat {}: {}", saved->beat, WhyNot(saved->size)));
      }
    }
    if (settings_.first - game.start > kNear) {
      // An equal part of what is left for each game that has not begun, but no less than the largest known point.
      const std::int64_t offered = Offered(game.run);
      const std::int64_t packed =
        std::max(offered / (kCopies * std::max<std::int64_t>(1, waiting_)), settings_.largest);
      if (packed > 0 && Take(kCopies * packed, offered)) {
        game.reserved = kCopies * packed;
        game.points = game.run / "points";
        options.append_range(
          Words{
            "--keyframe-every",
            "1000000000",
            "--keyframe-first",
            std::to_string(settings_.first - kEarlier),
            "--keyframe-dir",
            TextOf(game.points),
            "--keyframe-limits",
            std::format("{}:{}", room_, packed), // a larger one could not be unpacked
          }
        );
      } else {
        NotSaved(game, WhyNot(kCopies * std::max<std::int64_t>(packed, 0)), notes);
      }
    }
    --waiting_;
    return options;
  }

  void Stretch::Read(
    StretchedGame& game,
    std::string_view line
  )
  {
    if (const auto saved = Match(line, "] keyframe beat %d: %d bytes, packed %d bytes")) {
      game.point = {WholeOf((*saved)[0]), WholeOf((*saved)[1]), WholeOf((*saved)[2])};
    } else if (const auto failed = Match(line, "] KEYFRAME-FAILED beat %d: %s")) {
      game.failed = std::string(Strip((*failed)[1]).substr(0, 120));
    } else if (const auto resumed = Match(line, "] resuming from beat %d,")) {
      game.resumed = WholeOf(resumed->front());
    }
  }

  std::string Stretch::Verdict(
    StretchedGame& game,
    Course& course
  )
  {
    Span& span = *game.span;
    if (game.start != 0 && game.resumed != game.start) {
      course.notes.push_back(std::format("it did not start from the point of beat {}", game.start));
      return "error";
    }
    std::map<long long, std::string> sims;
    if (const std::optional<std::string> written = LoadIfThere(game.run / "sims.txt")) {
      for (const std::string_view line : Lines(*written)) {
        if (const auto one = Match(line, "%d %w")) {
          sims[WholeOf((*one)[0])] = std::string((*one)[1]);
        }
      }
    } else {
      course.notes.emplace_back("headless wrote no checksums");
    }
    course.firstDifference = span.Compare(sims);
    if (course.firstDifference) {
      return "desync";
    }
    if (!span.Reached(course, game.beats)) {
      course.notes.push_back(std::format("stopped at beat {}, before the end of the stretch", course.beat));
      return "incomplete";
    }
    // A game may end before its last checksums. One that it did reach must be there.
    const auto missing = std::ranges::find_if(span.asked, [&](long long beat) {
      return !sims.contains(beat) && (!span.whole || beat < course.beat);
    });
    if (missing != span.asked.end()) {
      course.notes.push_back(std::format("the simulation has no checksum of beat {}", *missing));
      return "incomplete";
    }
    if (span.compared.empty()) {
      course.notes.push_back(std::format("no checksum of a player to compare from beat {} on", span.first));
      return "not-compared";
    }
    return "stretch";
  }

  void Stretch::End(
    StretchedGame& game,
    Course& course
  )
  {
    if (game.reserved == 0) {
      return;
    }
    const Words files = NamesIn(game.points);
    std::int64_t written = 0;
    for (const std::string& file : files) {
      written += static_cast<std::int64_t>(fs::file_size(game.points / PathOf(file)));
    }
    if (!game.failed.empty()) { // headless removed what it had written
      written = game.reserved / kCopies;
    }
    std::string why = Unkept(game, course, files);
    if (why.empty()) {
      const fs::path to =
        FolderOf(game.id) / "new" / std::format("{}-{}.point.zst", game.point->beat, game.point->size);
      try {
        Replace(game.points / PathOf(files.front()), to);
        written *= kCopies;
        ++kept_;
        settings_.largest = std::max<std::int64_t>(settings_.largest, game.point->packed);
      } catch (const fs::filesystem_error& error) {
        why = error.what();
      }
    }
    if (!why.empty()) {
      NotSaved(game, why, course.notes);
    }
    left_ += game.reserved - written;
  }

  std::string Stretch::Unkept(
    const StretchedGame& game,
    const Course& course,
    const Words& files
  ) const
  {
    if (!game.failed.empty()) {
      return game.failed;
    }
    if (!game.point) {
      return "headless ended without a word about it";
    }
    const auto [beat, _, packed] = *game.point;
    if (course.firstDifference && *course.firstDifference <= beat) {
      return std::format("the game differs from its recording before beat {}", beat + 1);
    }
    if (beat >= settings_.first) {
      return std::format("it was saved at beat {}, not before the stretch", beat);
    }
    if (files.size() != 1) {
      return "in its folder is not one file but " + (files.empty() ? "none" : Join(files, " "));
    }
    if (files.front().ends_with(".part")) {
      return "headless has not finished it";
    }
    if (
      const auto size = fs::file_size(game.points / PathOf(files.front())); size != static_cast<std::uintmax_t>(packed)
    ) {
      return std::format("it has {} bytes and not the {} that headless said", size, packed);
    }
    return "";
  }

  // ---- What is said of it ----

  void Stretch::AddTo(
    JsonNode& entry,
    const StretchedGame& game
  ) const
  {
    const std::vector<long long>& compared = game.span->compared;
    Set(entry, "search", online::JsonBool(true));
    Set(entry, "from", Whole(settings_.first));
    Set(entry, "to", settings_.last ? Whole(*settings_.last) : JsonNode{});
    Set(entry, "start", Whole(game.start));
    Set(
      entry,
      "compared",
      compared.empty()
        ? JsonNode{}
        : online::JsonArray({Whole(compared.front()), Whole(compared.back()), Whole(std::ssize(compared))})
    );
  }

  std::string Stretch::Told(
    const JsonNode& entry
  ) const
  {
    Words notes;
    if (const JsonNode* const all = entry.Get("notes"); all != nullptr) {
      std::ranges::transform(all->items, std::back_inserter(notes), &JsonNode::text);
    }
    const std::string since =
      Says(entry.Get("start")) ? std::format("the saved point of beat {}", WholeIn(entry, "start")) : "the start";
    if (entry.String("verdict") == "stretch") {
      const std::vector<JsonNode>& compared = Need(entry, "compared").items;
      const auto number = [&](std::size_t n) {
        return static_cast<long long>(compared.at(n).number);
      };
      const std::string same = number(2) == 1
        ? std::format("the checksum of beat {} matches", number(0))
        : std::format("all {} checksums from beat {} to {} match", number(2), number(0), number(1));
      notes.insert(
        notes.begin(), std::format("{}; played from {} to beat {}", same, since, WholeIn(entry, "last_beat"))
      );
      return Join(notes, "; ");
    }
    if (entry.Get("first_beat") != nullptr) {
      const long long beat = WholeIn(entry, "first_beat");
      return std::format(
        "differs from the recording at beat {}{}; played from {}",
        beat,
        beat < settings_.first ? ", before the stretch" : "",
        since
      );
    }
    return notes.empty() ? entry.String("why") : Join(notes, "; ");
  }

  std::string Stretch::Report() const
  {
    const std::string used = std::format(
      "wrote {} for points, and may write {}, {}% of the free disk", Decimal(Used()), Decimal(room_), settings_.share
    );
    if (kept_ != 0 || unsaved_.empty()) {
      return std::format("Saved points: {} new; this run {}", kept_, used);
    }
    const std::string more = unsaved_.size() > 1 ? std::format("; {} more", unsaved_.size() - 1) : "";
    return std::format("Saved points: none new ({}{}); this run {}", unsaved_.front(), more, used);
  }
} // namespace scfa::replays
