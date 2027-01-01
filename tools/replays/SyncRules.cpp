// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "SyncRules.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <ranges>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace scfa::replays
{
  using namespace lua_bytes;

  namespace
  {
    constexpr std::size_t kExampleLength = 200;

    [[nodiscard]] std::string NameOf(
      ESyncRoute route
    )
    {
      return std::string(remote::SyncRouteName(route));
    }

    /**
     * What one player has of a key.
     */
    struct Side
    {
      bool nothing = true;
      std::uint64_t digest = 0;
    };

    [[nodiscard]] bool Same(
      const Side& one,
      const Side& other
    )
    {
      return one.nothing == other.nothing && (one.nothing || one.digest == other.digest);
    }

    [[nodiscard]] Side SideOf(
      const SyncTable& table,
      std::optional<std::uint32_t> place
    )
    {
      return table.Nothing(place) ? Side{} : Side{false, table.At(*place).digest};
    }

    [[nodiscard]] bool IsTable(
      const SyncTable& table,
      std::optional<std::uint32_t> place
    )
    {
      return place && table.At(*place).tag == kTagTableBegin;
    }

    /**
     * An entry of a key's table, with whose unit it is about.
     */
    struct Entry
    {
      std::uint32_t key = 0;
      std::uint32_t value = 0;
      bool ofEntity = false;
      int owner = -1;
    };

    void EntriesOf(
      const SyncTable& table,
      std::uint32_t place,
      std::vector<Entry>& entries
    )
    {
      entries.clear();
      table.ForEach(place, [&](std::uint32_t key, std::uint32_t value) {
        const std::optional<std::uint32_t> id = EntityIdOf(table.At(key));
        entries.push_back({key, value, id.has_value(), id ? UnitOwner(*id) : -1});
      });
    }

    /**
     * Whether a server sends <army> this entry under <route> (CSyncRouter::RouteById).
     */
    [[nodiscard]] bool Wanted(
      ESyncRoute route,
      const Entry& entry,
      int army,
      const Allies& allies
    )
    {
      if (route == ESyncRoute::Observers) {
        return false;
      }
      if (route == ESyncRoute::Everyone || !entry.ofEntity) {
        return true; // not a unit's, such as `Sync.UnitData.Chat`: every player's
      }
      if (route == ESyncRoute::EntityOwner) {
        return entry.owner < 0 || entry.owner == army;
      }
      return entry.owner >= 0 && (entry.owner == army || allies.Allied(army, entry.owner));
    }

    /**
     * The entries that <keep> lets through, as one table.
     */
    template <class Keep>
    [[nodiscard]] Side SomeOf(
      const SyncTable& table,
      const std::vector<Entry>& entries,
      Keep&& keep
    )
    {
      EntrySum sum;
      for (const Entry& entry : entries) {
        if (keep(entry)) {
          sum.Add(table.At(entry.key), table.At(entry.value));
        }
      }
      return {sum.Empty(), sum.Digest()};
    }

    template <class Keep>
    [[nodiscard]] std::string SomeWritten(
      const SyncTable& table,
      const std::vector<Entry>& entries,
      std::size_t length,
      Keep&& keep
    )
    {
      std::string out = "{";
      for (const Entry& entry : entries) {
        if (out.size() < length && keep(entry)) {
          out += out.size() > 1 ? ", " : "";
          out += std::format("[{}] = {}", table.Written(entry.key, length), table.Written(entry.value, length));
        }
      }
      out += '}';
      out.resize(std::min(out.size(), length));
      return out;
    }

    /**
     * The end of another's unit, which a server doesn't tell of.
     */
    [[nodiscard]] bool EndOfAnothers(
      const SyncTable& table,
      const Entry& entry,
      int army
    )
    {
      return entry.ofEntity && entry.owner != army && table.At(entry.value).tag == kTagBool;
    }

    /**
     * The comparison of one key on one beat. It is used again for the next, with its memory.
     */
    class KeyCheck
    {
    public:
      void Look(
        const SyncTable& nobody,
        std::uint32_t value,
        std::span<SyncDump> armies,
        std::string_view name,
        bool releases,
        const Allies& allies,
        long long beat,
        KeySeen& seen
      )
      {
        const Side whole = SideOf(nobody, value);
        const bool table = IsTable(nobody, value);
        if (table) {
          EntriesOf(nobody, value, entries_);
        }
        places_.clear();
        for (SyncDump& army : armies) {
          places_.push_back(army.Table().Find(name));
        }
        if (releases) {
          own_.clear();
          if (table) {
            for (std::size_t n = 0; n < entries_.size(); ++n) {
              own_.emplace(nobody.At(entries_[n].key).digest, n);
            }
          }
        }

        ++seen.beats;
        for (std::size_t army = 0; army < armies.size(); ++army) {
          if (!Same(SideOf(armies[army].Table(), places_[army]), whole)) {
            ++seen.focusDependent;
            break;
          }
        }
        for (std::size_t n = 0; n < kGenericRoutes.size(); ++n) {
          const ESyncRoute route = kGenericRoutes[n];
          bool against = false;
          bool narrower = false;
          for (std::size_t each = 0; each < armies.size(); ++each) {
            const int army = static_cast<int>(each);
            const SyncTable& own = armies[each].Table();
            const auto wanted = [&](const Entry& entry) {
              return Wanted(route, entry, army, allies);
            };
            const Side routed = route == ESyncRoute::Observers ? Side{}
              : route == ESyncRoute::Everyone || !table        ? whole
                                                               : SomeOf(nobody, entries_, wanted);
            narrower = narrower || (route != ESyncRoute::Everyone && !Same(routed, whole));
            if (against) {
              continue;
            }
            const bool split = releases && IsTable(own, places_[each]);
            const auto kept = [&](const Entry& entry) {
              if (!EndOfAnothers(own, entry, army)) {
                return true;
              }
              const auto sent = own_.find(own.At(entry.key).digest);
              return sent != own_.end() && wanted(entries_[sent->second]);
            };
            if (split) {
              EntriesOf(own, *places_[each], theirs_);
            }
            const Side lockstep = split ? SomeOf(own, theirs_, kept) : SideOf(own, places_[each]);
            if (Same(lockstep, routed)) {
              continue;
            }
            against = true;
            if (!seen.example[n]) {
              seen.example[n] = Counterexample{
                .beat = beat,
                .army = army,
                .lockstep =
                  split ? SomeWritten(own, theirs_, kExampleLength, kept) : own.Written(places_[each], kExampleLength),
                .routed = route == ESyncRoute::Observers ? "nil"
                  : table                                ? SomeWritten(nobody, entries_, kExampleLength, wanted)
                                                         : nobody.Written(value, kExampleLength),
                .game = "",
              };
            }
          }
          seen.against[n] += against ? 1 : 0;
          seen.narrower[n] += narrower ? 1 : 0;
        }
      }

    private:
      std::vector<Entry> entries_;                         ///< of the run for nobody
      std::vector<Entry> theirs_;                          ///< of an army's
      std::vector<std::optional<std::uint32_t>> places_;   ///< of the key, in each army's
      std::unordered_map<std::uint64_t, std::size_t> own_; ///< the entries by the digest of their keys
    };

    /**
     * Goes on to the next beat that all have; false when there is none.
     */
    [[nodiscard]] bool NextTogether(
      SyncDump& nobody,
      std::span<SyncDump> armies
    )
    {
      if (!nobody.Next()) {
        return false;
      }
      long long beat = nobody.Beat();
      for (bool together = false; !together;) {
        together = true;
        const auto reach = [&](SyncDump& dump) {
          if (!dump.Reach(beat)) {
            return false;
          }
          together = together && dump.Beat() == beat;
          beat = dump.Beat();
          return true;
        };
        if (!reach(nobody) || !std::ranges::all_of(armies, reach)) {
          return false;
        }
      }
      return true;
    }

    /**
     * <numbers> by the names of the routes, without the zeros.
     */
    [[nodiscard]] JsonNode ByRoute(
      const std::array<long long, kGenericRoutes.size()>& numbers
    )
    {
      std::map<std::string, long long> sorted;
      for (std::size_t n = 0; n < numbers.size(); ++n) {
        if (numbers[n] != 0) {
          sorted[NameOf(kGenericRoutes[n])] = numbers[n];
        }
      }
      JsonNode json = Object({});
      for (const auto& [name, number] : sorted) {
        Set(json, name, Whole(number));
      }
      return json;
    }

    [[nodiscard]] std::size_t PlaceOf(
      const std::string& route
    )
    {
      const auto found = std::ranges::find(kGenericRoutes, route, NameOf);
      if (found == kGenericRoutes.end()) {
        throw Failure(std::format("no route that is found by comparing is called {}", route));
      }
      return static_cast<std::size_t>(found - kGenericRoutes.begin());
    }

    // ---- Rules ----

    /**
     * What the games say of a key.
     */
    struct Finding
    {
      enum class Because
      {
        Fits,        ///< the route fits, in enough games
        TooFewGames, ///< it fits, and Observers stands for it until enough games show it
        NoRouteFits,
        OnlyForAnArmy, ///< no run for nobody ever wrote it
        AlwaysEmpty,
      };
      SSyncPolicyRule rule;
      Because because = Because::AlwaysEmpty;
      ESyncRoute fits = ESyncRoute::Observers;
    };

    [[nodiscard]] Finding Classify(
      const std::string& key,
      const KeySeen& seen,
      int gamesForARule
    )
    {
      using enum Finding::Because;
      Finding finding;
      finding.rule = {.key = key, .route = ESyncRoute::Observers, .source = "unclassified", .games = 0, .note = ""};
      const int games = static_cast<int>(seen.games.size());
      if (games == 0) {
        if (seen.contextGames.empty()) {
          finding.rule.note = "only ever an empty table";
        } else {
          finding.because = OnlyForAnArmy;
          finding.rule.source = "context";
          finding.rule.note =
            std::format("only ever written under a player's focus ({} games)", seen.contextGames.size());
        }
        return finding;
      }
      finding.rule.games = games;
      for (std::size_t n = 0; n < kGenericRoutes.size(); ++n) {
        const ESyncRoute route = kGenericRoutes[n];
        // One that never differed from a wider route has nothing that speaks for it.
        if (seen.against[n] != 0 || (route != ESyncRoute::Everyone && seen.narrower[n] == 0)) {
          continue;
        }
        finding.fits = route;
        if (games >= gamesForARule) {
          finding.because = Fits;
          finding.rule.route = route;
          finding.rule.source = "generated";
        } else {
          finding.because = TooFewGames;
          finding.rule.note = std::format("{} in {} games, below K={}", NameOf(route), games, gamesForARule);
        }
        return finding;
      }
      finding.because = NoRouteFits;
      finding.rule.note =
        std::format("no generic route explains it (focus-dependent on {} beats)", seen.focusDependent);
      return finding;
    }

    [[nodiscard]] std::string Described(
      const Finding& finding
    )
    {
      return std::format("{} ({}, {} games)", NameOf(finding.rule.route), finding.rule.source, finding.rule.games);
    }

    /**
     * An accepted rule beside what the games say of its key.
     */
    [[nodiscard]] std::pair<SSyncPolicyRule, ReviewLine> Judge(
      const SSyncPolicyRule& accepted,
      const Finding* finding,
      const KeySeen* seen,
      bool accept
    )
    {
      using enum Finding::Because;
      ReviewLine line;
      line.key = accepted.key;
      line.accepted = NameOf(accepted.route);
      if (finding == nullptr || finding->because == AlwaysEmpty) {
        line.status = "UNSEEN";
        line.generated = "-";
        line.note = "kept: no game of the corpus wrote it";
        return {accepted, line};
      }
      const std::string& note = finding->rule.note;
      if (!IsGeneric(accepted.route)) {
        line.status = "SPECIAL";
        line.generated = Described(*finding);
        line.note = "kept: a route of its own; " + (note.empty() ? "generic finding only" : note);
        return {accepted, line};
      }
      const std::size_t place = PlaceOf(NameOf(accepted.route));
      const bool contradicted = seen->against[place] > 0;
      const bool unexplained = finding->because == NoRouteFits || finding->because == OnlyForAnArmy;
      if (finding->because == Fits && finding->rule.route == accepted.route) {
        line.status = "CONFIRMED";
        line.generated = line.accepted;
        line.note = std::format("{} games", finding->rule.games);
        return {finding->rule, line};
      }
      if (unexplained && accepted.route == ESyncRoute::Observers) {
        line.status = "CONFIRMED";
        line.generated = std::format("Observers ({})", finding->rule.source);
        line.note = note;
        return {finding->rule, line};
      }
      if (finding->because == OnlyForAnArmy) {
        line.status = "CONTEXT";
        line.generated = "Observers (context)";
        line.note = "kept: never at focus -1 in the corpus, so the route is unused there; " + note;
        return {accepted, line};
      }
      if (finding->because == TooFewGames && !contradicted) {
        line.status = "BELOW-K";
        line.generated = NameOf(finding->fits);
        line.note = "kept: " + note;
        return {accepted, line};
      }
      line.changes = true;
      line.note = note;
      if (contradicted && seen->example[place]) {
        const Counterexample& example = *seen->example[place];
        line.note += std::format(
          "{}counterexample game {} beat {} army {}: lockstep {}, route {}",
          note.empty() ? "" : "; ",
          example.game,
          example.beat,
          example.army,
          Left(example.lockstep, 80),
          Left(example.routed, 80)
        );
      }
      line.status = std::string(contradicted ? "CONTRADICTED" : "CHANGE") + (accept ? " (applied)" : " (held)");
      line.generated = accept ? NameOf(finding->rule.route)
                              : std::format("{} ({})", NameOf(finding->rule.route), finding->rule.source);
      return {accept ? finding->rule : accepted, line};
    }
  } // namespace

  bool IsGeneric(
    ESyncRoute route
  )
  {
    return std::ranges::contains(kGenericRoutes, route);
  }

  std::optional<std::uint32_t> EntityIdOf(
    const SyncValue& key
  )
  {
    constexpr float kSmallest = 1 << 20; // the first unit of army 1; what is below is the number in a list
    if (key.tag == kTagNumber) {
      const bool id = key.number >= kSmallest && key.number < 4294967296.0f && key.number == std::trunc(key.number);
      return id ? std::optional(static_cast<std::uint32_t>(key.number)) : std::nullopt;
    }
    std::uint32_t id = 0;
    const char* const end = key.text.data() + key.text.size();
    if (key.tag != kTagString || key.text.empty()) {
      return std::nullopt;
    }
    const auto [behind, error] = std::from_chars(key.text.data(), end, id);
    return error == std::errc() && behind == end ? std::optional(id) : std::nullopt;
  }

  int UnitOwner(
    std::uint32_t id
  )
  {
    return id >> 28 == 0 ? static_cast<int>(id >> 20 & 0xFF) : -1;
  }

  Allies::Allies(
    std::string_view text
  )
  {
    for (const std::string_view line : Lines(text)) {
      const std::string_view all = Strip(line);
      if (all.empty()) {
        continue;
      }
      const std::size_t space = all.find(' ');
      const long long beat = WholeOf(all.substr(0, space));
      if (!changes_.empty() && beat <= changes_.back().first) {
        throw Failure(std::format("the allies of beat {} come again", beat));
      }
      Table table;
      for (const std::string& item : Split(space == std::string_view::npos ? "" : all.substr(space + 1), ';')) {
        const std::size_t colon = item.find(':');
        if (colon == std::string::npos) {
          continue;
        }
        std::uint64_t& allies = table[static_cast<int>(WholeOf(std::string_view(item).substr(0, colon)))];
        for (const std::string& other : Split(std::string_view(item).substr(colon + 1), ',')) {
          if (other.empty()) {
            continue;
          }
          const long long army = WholeOf(other);
          if (army < 0 || army >= 64) {
            throw Failure(std::format("beat {}: there is no army {}", beat, army));
          }
          allies |= 1ull << army;
        }
      }
      changes_.emplace_back(beat, std::move(table));
    }
  }

  void Allies::Reach(
    long long beat
  )
  {
    for (; next_ < changes_.size() && changes_[next_].first <= beat; ++next_) {
      now_ = changes_[next_].second;
    }
  }

  bool Allies::Allied(
    int army,
    int other
  ) const
  {
    const auto found = now_.find(army);
    return found != now_.end() && other < 64 && (found->second >> other & 1) != 0;
  }

  GameSeen Observe(
    SyncDump& nobody,
    std::span<SyncDump> armies,
    Allies allies,
    std::span<const std::string> releases
  )
  {
    GameSeen seen;
    seen.armies = static_cast<int>(armies.size());
    KeyCheck check;
    std::vector<std::string_view> names;
    while (NextTogether(nobody, armies)) {
      ++seen.beats;
      const long long beat = nobody.Beat();
      allies.Reach(beat);
      const SyncTable& table = nobody.Table();
      names.clear();
      const auto add = [&](const SyncTable& from) {
        for (const auto& [name, place] : from.Fields()) {
          names.push_back(name);
        }
      };
      add(table);
      for (SyncDump& army : armies) {
        add(army.Table());
      }
      std::ranges::sort(names);
      names.erase(std::ranges::unique(names).begin(), names.end());

      for (const std::string_view name : names) {
        auto key = seen.keys.find(name);
        if (key == seen.keys.end()) {
          key = seen.keys.emplace(name, KeySeen{}).first;
        }
        const std::optional<std::uint32_t> value = table.Find(name);
        if (!table.Nothing(value)) {
          const bool ends = std::ranges::contains(releases, name);
          check.Look(table, *value, armies, name, ends, allies, beat, key->second);
        } else if (std::ranges::any_of(armies, [&](SyncDump& army) {
          return !army.Table().Nothing(army.Table().Find(name));
        })) {
          ++key->second.contextBeats;
        }
      }
    }
    return seen;
  }

  JsonNode ToJson(
    const GameSeen& seen
  )
  {
    JsonNode keys = Object({});
    for (const auto& [name, key] : seen.keys) {
      std::map<std::string, JsonNode> examples;
      for (std::size_t n = 0; n < key.example.size(); ++n) {
        if (const std::optional<Counterexample>& example = key.example[n]) {
          examples[NameOf(kGenericRoutes[n])] = Object(
            {{"army", Whole(example->army)},
             {"beat", Whole(example->beat)},
             {"lockstep", online::JsonString(example->lockstep)},
             {"routed", online::JsonString(example->routed)}}
          );
        }
      }
      JsonNode example = Object({});
      for (auto& [route, node] : examples) {
        Set(example, route, std::move(node));
      }
      Set(
        keys,
        name,
        Object(
          {{"beats", Whole(key.beats)},
           {"context_beats", Whole(key.contextBeats)},
           {"counter", ByRoute(key.against)},
           {"distinct", ByRoute(key.narrower)},
           {"example", std::move(example)},
           {"focus_dependent", Whole(key.focusDependent)}}
        )
      );
    }
    return Object(
      {{"armies", Whole(seen.armies)},
       {"beats", Whole(seen.beats)},
       {"format", Whole(kSummaryFormat)},
       {"game", online::JsonString(seen.game)},
       {"game_version", Whole(seen.gameVersion)},
       {"keys", std::move(keys)}}
    );
  }

  GameSeen GameSeenOf(
    const JsonNode& json
  )
  {
    if (const long long format = WholeIn(json, "format"); format != kSummaryFormat) {
      throw Failure(std::format("a summary of format {}, and this program reads {}", format, kSummaryFormat));
    }
    GameSeen seen;
    seen.game = Need(json, "game").text;
    seen.gameVersion = static_cast<int>(WholeIn(json, "game_version"));
    seen.armies = static_cast<int>(WholeIn(json, "armies"));
    seen.beats = WholeIn(json, "beats");
    if (seen.game.empty()) {
      throw Failure("the game has no name");
    }
    for (const auto& [name, node] : Need(json, "keys").members) {
      KeySeen& key = seen.keys[name];
      key.beats = WholeIn(node, "beats");
      key.contextBeats = WholeIn(node, "context_beats");
      key.focusDependent = WholeIn(node, "focus_dependent");
      for (const auto& [route, count] : Need(node, "counter").members) {
        key.against[PlaceOf(route)] = WholeOf(count.text);
      }
      for (const auto& [route, count] : Need(node, "distinct").members) {
        key.narrower[PlaceOf(route)] = WholeOf(count.text);
      }
      for (const auto& [route, example] : Need(node, "example").members) {
        key.example[PlaceOf(route)] = Counterexample{
          .beat = WholeIn(example, "beat"),
          .army = static_cast<int>(WholeIn(example, "army")),
          .lockstep = Need(example, "lockstep").text,
          .routed = Need(example, "routed").text,
          .game = seen.game,
        };
      }
    }
    return seen;
  }

  Seen Together(
    std::span<const GameSeen> games,
    int version
  )
  {
    Seen all;
    for (const GameSeen& game : games) {
      if (game.gameVersion != version) {
        all.otherVersions.insert(game.gameVersion);
        continue;
      }
      if (!all.games.insert(game.game).second) {
        continue;
      }
      for (const auto& [name, key] : game.keys) {
        KeySeen& sum = all.keys[name];
        sum.beats += key.beats;
        sum.contextBeats += key.contextBeats;
        sum.focusDependent += key.focusDependent;
        for (std::size_t n = 0; n < kGenericRoutes.size(); ++n) {
          sum.against[n] += key.against[n];
          sum.narrower[n] += key.narrower[n];
          if (!sum.example[n] && key.example[n]) {
            sum.example[n] = key.example[n];
            sum.example[n]->game = game.game;
          }
        }
        if (key.beats != 0) {
          sum.games.insert(game.game);
        }
        if (key.contextBeats != 0) {
          sum.contextGames.insert(game.game);
        }
      }
    }
    return all;
  }

  Rules Generate(
    const Seen& seen,
    const SSyncPolicy& accepted,
    int version,
    int gamesForARule,
    bool accept
  )
  {
    std::map<std::string, Finding> findings;
    for (const auto& [name, key] : seen.keys) {
      findings.emplace(name, Classify(name, key, gamesForARule));
    }
    std::map<std::string, const SSyncPolicyRule*> before;
    for (const SSyncPolicyRule& rule : accepted.rules) {
      before.emplace(rule.key, &rule);
    }

    Rules rules;
    rules.generated.gameVersion = rules.merged.gameVersion = version;
    rules.startedFrom = accepted.gameVersion;
    std::set<std::string> names;
    for (const auto& [name, finding] : findings) {
      names.insert(name);
    }
    for (const auto& [name, rule] : before) {
      names.insert(name);
    }
    for (const std::string& name : names) {
      const auto found = findings.find(name);
      const Finding* const finding = found == findings.end() ? nullptr : &found->second;
      const auto old = before.find(name);
      const SSyncPolicyRule* const rule = old == before.end() ? nullptr : old->second;

      // A server can run the generated policy too: the routes with code of their own are the accepted ones.
      if (rule != nullptr && !IsGeneric(rule->route)) {
        rules.generated.rules.push_back(
          {.key = name,
           .route = rule->route,
           .source = "special",
           .games = finding == nullptr ? 0 : finding->rule.games,
           .note = "a route of its own, kept from the accepted policy"}
        );
      } else if (finding != nullptr) {
        rules.generated.rules.push_back(finding->rule);
      }

      if (rule == nullptr) {
        rules.merged.rules.push_back(finding->rule);
        rules.review.push_back({"NEW", name, "-", Described(*finding), finding->rule.note, true});
        continue;
      }
      const auto key = seen.keys.find(name);
      auto [merged, line] = Judge(*rule, finding, key == seen.keys.end() ? nullptr : &key->second, accept);
      rules.held += line.changes && !accept ? 1 : 0;
      rules.merged.rules.push_back(std::move(merged));
      rules.review.push_back(std::move(line));
    }
    return rules;
  }

  std::string ReviewText(
    const Rules& rules,
    const Seen& seen,
    int version,
    int gamesForARule
  )
  {
    std::string text = std::format(
      "Sync routing policy review: FAF game version {}, {} games ({}), K={}\n",
      version,
      seen.games.size(),
      Join({seen.games.begin(), seen.games.end()}, ", "),
      gamesForARule
    );
    const auto join = [](const auto& items, auto&& each) {
      std::string line;
      for (const auto& item : items) {
        line += (line.empty() ? "" : ", ") + each(item);
      }
      return line;
    };
    if (!seen.otherVersions.empty()) {
      text += std::format("ignored summaries of other game versions: {}\n", join(seen.otherVersions, [](int other) {
        return std::to_string(other);
      }));
    }
    if (rules.startedFrom != 0 && rules.startedFrom != version) {
      text += std::format("the accepted rules are those of game version {}\n", rules.startedFrom);
    }
    std::map<std::string, int> totals;
    for (const ReviewLine& line : rules.review) {
      ++totals[line.status.substr(0, line.status.find(' '))];
    }
    text += std::format("totals: {}\n\n", join(totals, [](const auto& total) {
      return std::format("{} {}", total.first, total.second);
    }));
    constexpr std::string_view kLine = "{:<22} {:<28} {:<14} {:<34} {}\n";
    text += std::format(kLine, "status", "key", "accepted", "generated", "note");
    for (const ReviewLine& line : rules.review) {
      text += std::format(kLine, line.status, line.key, line.accepted, line.generated, line.note);
    }
    return text;
  }

  // ---- What a server sent beside what a player's own game had ----

  namespace
  {
    constexpr std::string_view kReclaim = "Reclaim";
    constexpr std::size_t kShownLength = 150;

    struct KeyDifference
    {
      enum Kind : std::size_t
      {
        kSame,
        kMissing,
        kExtra,
        kDiffers,
      };
      std::array<long long, 4> beats{};
      std::array<std::string, 4> examples;
      std::array<std::size_t, 4> shown{};
    };
    constexpr std::array<std::string_view, 4> kKinds = {"same", "missing", "extra", "differs"};
    using Labels = std::unordered_map<std::uint64_t, std::unordered_set<std::uint64_t>>;

    /**
     * Each label of a wreck that a player's own game had by this beat. A server sends a later one only once the player
     * sees the spot, so all that can be asked is that it is one of these.
     */
    void AddLabels(
      const SyncTable& table,
      Labels& labels,
      long long& told
    )
    {
      const std::optional<std::uint32_t> place = table.Find(kReclaim);
      if (IsTable(table, place)) {
        table.ForEach(*place, [&](std::uint32_t key, std::uint32_t value) {
          labels[table.At(key).digest].insert(table.At(value).digest);
          ++told;
        });
      }
    }
  } // namespace

  Difference Compare(
    SyncDump& lockstep,
    SyncDump& routed,
    std::optional<int> army,
    long long from,
    std::size_t examples
  )
  {
    std::map<std::string, KeyDifference, std::less<>> keys;
    Labels labels;
    long long compared = 0;
    long long told = 0;
    long long got = 0;
    std::vector<std::string> strange;
    std::vector<Entry> entries;
    std::vector<std::string_view> names;

    while (lockstep.Next()) {
      const long long beat = lockstep.Beat();
      if (beat < from) {
        long long before = 0;
        AddLabels(lockstep.Table(), labels, before);
        continue;
      }
      if (!routed.Reach(beat) || routed.Beat() != beat) {
        continue;
      }
      ++compared;
      const SyncTable& want = lockstep.Table();
      const SyncTable& have = routed.Table();

      AddLabels(want, labels, told);
      const std::optional<std::uint32_t> sent = have.Find(kReclaim);
      if (IsTable(have, sent)) {
        have.ForEach(*sent, [&](std::uint32_t key, std::uint32_t value) {
          ++got;
          const auto known = labels.find(have.At(key).digest);
          if (known == labels.end() || !known->second.contains(have.At(value).digest)) {
            strange.push_back(
              std::format("beat {}, {}: {}", beat, have.Written(key, kShownLength), have.Written(value, kShownLength))
            );
          }
        });
      }
      if (beat <= 1 && !Same(SideOf(want, want.Find(kReclaim)), SideOf(have, sent))) {
        strange.push_back(std::format("beat {}: the first labels", beat));
      }

      names.clear();
      for (const SyncTable* const table : {&want, &have}) {
        for (const auto& [name, place] : table->Fields()) {
          names.push_back(name);
        }
      }
      std::ranges::sort(names);
      names.erase(std::ranges::unique(names).begin(), names.end());
      for (const std::string_view name : names) {
        if (name == kReclaim) {
          continue;
        }
        const std::optional<std::uint32_t> wanted = want.Find(name);
        const std::optional<std::uint32_t> had = have.Find(name);
        const bool split = army && std::ranges::contains(kReleaseKeys, name) && IsTable(want, wanted);
        const auto kept = [&](const Entry& entry) {
          return entry.owner < 0 || !EndOfAnothers(want, entry, *army); // of no army, as a prop: everyone gets it
        };
        if (split) {
          EntriesOf(want, *wanted, entries);
        }
        const Side one = split ? SomeOf(want, entries, kept) : SideOf(want, wanted);
        const Side other = SideOf(have, had);
        const KeyDifference::Kind kind = Same(one, other) ? KeyDifference::kSame
          : one.nothing                                   ? KeyDifference::kExtra
          : other.nothing                                 ? KeyDifference::kMissing
                                                          : KeyDifference::kDiffers;
        auto key = keys.find(name);
        if (key == keys.end()) {
          key = keys.emplace(name, KeyDifference{}).first;
        }
        ++key->second.beats[kind];
        if (kind != KeyDifference::kSame && key->second.shown[kind] < examples) {
          ++key->second.shown[kind];
          key->second.examples[kind] += std::format(
            "    {0} beat {1}: focused {2}\n    {0} beat {1}: routed  {3}\n",
            kKinds[kind],
            beat,
            split ? SomeWritten(want, entries, kShownLength, kept) : want.Written(wanted, kShownLength),
            have.Written(had, kShownLength)
          );
        }
      }
    }
    while (routed.Next()) {}

    Difference out;
    out.any = !strange.empty();
    out.text = std::format(
      "beats compared {} (reference {}, routed {})\n"
      "Reclaim: lockstep told {}, player got {}, not as lockstep {}\n",
      compared,
      lockstep.Beats(),
      routed.Beats(),
      told,
      got,
      strange.size()
    );
    for (std::size_t n = 0; n < std::min(examples, strange.size()); ++n) {
      out.text += std::format("    {}\n", strange[n]);
    }
    for (const auto& [name, key] : keys) {
      out.text += std::format(
        "{:<28} same {:6}  missing {:5}  extra {:5}  differs {:5}\n",
        name,
        key.beats[KeyDifference::kSame],
        key.beats[KeyDifference::kMissing],
        key.beats[KeyDifference::kExtra],
        key.beats[KeyDifference::kDiffers]
      );
      for (const auto kind : {KeyDifference::kMissing, KeyDifference::kExtra, KeyDifference::kDiffers}) {
        out.any = out.any || key.beats[kind] != 0;
        out.text += key.examples[kind];
      }
    }
    return out;
  }
} // namespace scfa::replays
