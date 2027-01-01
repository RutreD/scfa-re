# How the checker grows

Each direction in which the checker can grow has its place and a contract, and a new member joins there without a change of what is there. The members on this page are not made up for it: they are the code of [`tests/architecture-guard/growth`](../../../tests/architecture-guard/growth/), where a test adds each of them from outside; only the store stands beside them, in [`ProjectInMemory.h`](../../../tests/architecture-guard/project-in-memory/ProjectInMemory.h). A last test starts the checker with every choice out of six: the new rule, the new kind of check, the new source, the new output, the new way to start, and the store on the disk instead of the one in memory. What the checker is and how it works: [Architecture guard: draw the border once](README.md).

| What is added | Its place | What it fulfils | Where it is named |
|---|---|---|---|
| [A rule](#a-rule) | a folder below `core/checks` | [`Rule`](../../../tools/architecture-guard/core/rule/contract/Rule.h) | [`AllRules.cpp`](../../../tools/architecture-guard/assembly/rules/AllRules.cpp) |
| [A kind of check](#a-kind-of-check-with-its-language-facts-and-word) beside structure and names | another folder below `core/checks` | the same | the same |
| [A language](#a-kind-of-check-with-its-language-facts-and-word) | a folder below `adapters/outbound/readers` | [`LanguageReader`](../../../tools/architecture-guard/application/ports/outbound/LanguageReader.h) | [`AllReaders.cpp`](../../../tools/architecture-guard/assembly/readers/AllReaders.cpp) |
| [A kind of facts](#a-kind-of-check-with-its-language-facts-and-word) | a folder below `core/facts/kinds` | a struct with `kKind` and `Fields()` | nowhere: its reader and its rules include it |
| [A word of the declaration](#a-kind-of-check-with-its-language-facts-and-word) | the rule that reads it | [`Word`](../../../tools/architecture-guard/core/model/declaration/Declaration.h) | in that rule |
| [A module](README.md#how-a-module-joins) | the module's own folder | a file `architecture.module` | [`Check.cmake`](../../../tools/architecture-guard/Check.cmake), as `--needs` |
| [Another project](#another-project) | nothing here | the names of its files | the command |
| [A source of files](#a-source-of-files) | a folder below `adapters/outbound` | [`SourceTree`](../../../tools/architecture-guard/application/ports/outbound/SourceTree.h) | [`Main.cpp`](../../../tools/architecture-guard/assembly/program/Main.cpp) |
| [A store](#a-store) | a folder below `adapters/outbound` | [`FactStore`](../../../tools/architecture-guard/application/ports/outbound/FactStore.h) | `Main.cpp` |
| [An output](#an-output) | a folder below `adapters/outbound` | [`Report`](../../../tools/architecture-guard/application/ports/outbound/Report.h) | `Main.cpp` |
| [A way to start](#a-way-to-start) | a folder below `adapters/inbound` | it calls [`ProjectCheck`](../../../tools/architecture-guard/application/ports/inbound/ProjectCheck.h) | `Main.cpp` |

## Each new part

A new folder is a new part. Its steps are the same in every direction:

1. Declare it in [the checker's declaration](../../../tools/architecture-guard/architecture.module), below its layer: `part`, `duty`, its `public` header, a `use` for each part and a `header` for each header from outside that its files include and that its layer does not permit already. A part that needs a library of others brings it into the build by a file `libraries/PartLibraries.cmake` in its folder, as [that of the store](../../../tools/architecture-guard/adapters/outbound/store/libraries/PartLibraries.cmake) does, and the declaration names that file by `file`: no other part is compiled with the library.
2. Permit it to the part that names it: `use <the new part>` at `assembly/rules`, `assembly/readers` or `assembly/program`, and there the include and the line in `AllRules.cpp`, `AllReaders.cpp` or `Main.cpp`. The header of a rule or a reader is called like the function or class in it, for by that name the check sees that it is collected.
3. Run `cmake -P tools/architecture-guard/Check.cmake`. It names what is forgotten and what is permitted for nothing. [`CMakeLists.txt`](../../../tools/architecture-guard/CMakeLists.txt) reads the parts from the declaration and needs no line.
4. Run `cmake -P tests/architecture-guard/RunTests.cmake`.

## A rule

A rule is a record: its name, its duty, what it refuses, the words that it reads, a function that judges one module, and its samples. The samples are the proof of the rule, and the checker judges nothing when it fails: at least one for each refusal, with exactly the findings that the rule must write, and one that is judged and passes.

```cpp
constexpr std::array kRepeatedIncludes{Refusal{
  "included-again",
  "`{subject}` includes `{object}` a second time",
  "Whoever takes the first line away believes that the file no longer needs it.",
  "Delete the second line."
}};

inline void JudgeRepeatedIncludes(
  const ModuleEvidence& module,
  Verdict& verdict
)
{
  std::set<std::pair<std::size_t, Name>> seen;
  for (const auto& inclusion : module.inclusions) {
    verdict.Judged();
    if (!seen.insert({inclusion.from, inclusion.path}).second) {
      const auto& file = module.files[inclusion.from].path;
      verdict.Refuse("included-again", file, inclusion.line, file, module.names.Spelled(inclusion.path));
    }
  }
}

inline std::vector<Sample> SamplesOfRepeatedIncludes()
{
  const auto module = [] {
    return SampleModule("module m\npart x").File("x/A.h").With<IncludeFact>("vector", 1);
  };
  return {
    {module().With<IncludeFact>("string", 2)},
    {module().File("x/B.h").With<IncludeFact>("vector", 1)},
    {module().With<IncludeFact>("vector", 2),
     {SampleModule::RefusedIn("x/A.h", 2, "included-again", "sample/x/A.h", "vector")}},
  };
}

inline Rule IncludeIsNotRepeated()
{
  return {
    "include-is-not-repeated",
    "A file includes another one once.",
    kRepeatedIncludes,
    {},
    JudgeRepeatedIncludes,
    SamplesOfRepeatedIncludes
  };
}
```

Steps:

1. Make [the part](#each-new-part) with the samples and an empty function as judge. The check then says which of the samples the rule does not find, and judges nothing else.
2. Write the judge. It gets [`ModuleEvidence`](../../../tools/architecture-guard/core/evidence/ModuleEvidence.h): the files of the module with their parts, what each include reaches, and the facts of each file. `Judged()` counts each thing that it looks at, so that a rule that looks at nothing is not taken for one that found nothing.
3. Write [the page of the rules](RULES.md) anew: `cmake -P tools/architecture-guard/Check.cmake page`.

## A kind of check, with its language, facts and word

A check needs not be about structure. This one holds the steps of a part to a count of work, which is the same on every computer, as a time is not. It brings facts, a reader for the files that have them, and a rule with the word by which a part declares its limit.

```cpp
/**
 * A step whose work somebody counted.
 */
struct WorkFact
{
  static constexpr std::string_view kKind = "work";

  Name step;
  int operations;
  int line;

  auto Fields()
  {
    return std::tie(step, operations, line);
  }
};

inline int NumberIn(
  const std::string_view text
)
{
  int number = 0;
  std::from_chars(text.data(), text.data() + text.size(), number);
  return number;
}

/**
 * Reads files that end in `.counts` and have a line for each step: `sort 12`.
 */
class CountsReader final : public LanguageReader
{
public:
  bool Reads(
    const std::string_view path
  ) const override
  {
    return path.ends_with(".counts");
  }

  void Lay(
    FactShelf& facts
  ) const override
  {
    facts.Table<WorkFact>();
  }

  void Read(
    std::string_view text,
    const FileId file,
    NamePool& names,
    FactShelf& facts
  ) const override
  {
    for (int line = 1; !text.empty(); ++line) {
      const auto end = text.find('\n');
      const auto row = text.substr(0, end);
      if (const auto space = row.find(' '); space != std::string_view::npos) {
        facts.Table<WorkFact>().Add(file, {names.Keep(row.substr(0, space)), NumberIn(row.substr(space + 1)), line});
      }
      text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
    }
  }
};

constexpr std::array kCostlySteps{Refusal{
  "too-much-work",
  "the step `{subject}` does more work than the part `{object}` permits",
  "A count is the same on every computer, so this change made the step do more.",
  "Do less in the step."
}};
constexpr std::array kWorkWords{
  Word{"within", Owner::Part, {}, "The most operations that a step of the part may do."}
};

inline void JudgeSteps(
  const ModuleEvidence& module,
  Verdict& verdict
)
{
  for (const auto& entry : module.declaration.entries) {
    if (entry.owner != Owner::Part || entry.word != "within") {
      continue;
    }
    for (const auto& file : module.files) {
      if (file.part != entry.at) {
        continue;
      }
      for (const auto& step : module.facts.Of<WorkFact>(file.id)) {
        verdict.Judged();
        if (step.operations > NumberIn(entry.value)) {
          const auto& part = module.declaration.parts[entry.at].folder;
          verdict.Refuse("too-much-work", file.path, step.line, module.names.Spelled(step.step), part);
        }
      }
    }
  }
}

inline std::vector<Sample> SamplesOfSteps()
{
  const auto module = [] {
    return SampleModule("module m\npart x\nwithin 10").File("x/a.counts");
  };
  return {
    {module().With<WorkFact>("sort", 10, 1)},
    {module().With<WorkFact>("sort", 11, 1),
     {SampleModule::RefusedIn("x/a.counts", 1, "too-much-work", "sort", "x")}},
  };
}

inline Rule StepStaysInItsCount()
{
  return {
    "step-stays-in-its-count",
    "No step does more work than its part permits.",
    kCostlySteps,
    kWorkWords,
    JudgeSteps,
    SamplesOfSteps
  };
}
```

A kind of facts is a struct of names, whole numbers and yes-or-no; a member of another type does not compile. `Fields()` lists its members once, and with it the store keeps the new kind without knowing it. Two kinds with one name are refused at the start. Readers do not exclude each other: each one that reads a language writes its facts, so a new one for C++ stands beside the one that is there.

Steps:

1. Make three [parts](#each-new-part): the facts below `core/facts/kinds`, which nobody has to collect, the reader below `adapters/outbound/readers`, and the rule with its word below `core/checks`. The last two get `use` for the part of the facts.
2. Write [the page of the rules](RULES.md) anew: `cmake -P tools/architecture-guard/Check.cmake page`.

## Another project

The checker knows nothing of the project around it: which files there are, it is told by names on its input, and which modules there are by `--needs`. `Check.cmake` builds it at `build/architecture-guard`; in a project that uses git it is started like this:

```sh
git ls-files -z --cached --others --exclude-standard | build/architecture-guard/architecture-guard check --project=. --needs=clock
```

## A source of files

The names, the texts and whether a file is still the same come through `SourceTree`. This one lays a change that is not on the disk yet over the files that are:

```cpp
class ChangedTree final : public SourceTree
{
public:
  /**
   * @param change The new text of each file that is written, and nothing for one that is deleted.
   */
  ChangedTree(
    SourceTree& before,
    std::map<std::string, std::optional<std::string>> change
  )
    : before_(before)
    , change_(std::move(change))
  {}

  std::vector<std::string> Names() override
  {
    const auto known = before_.Names();
    std::set<std::string> names(known.begin(), known.end());
    for (const auto& [path, text] : change_) {
      text ? static_cast<void>(names.insert(path)) : static_cast<void>(names.erase(path));
    }
    return {names.begin(), names.end()};
  }

  FileSight Look(
    const std::string& path
  ) override
  {
    return change_.contains(path) ? FileSight{FileKind::Plain, {}} : before_.Look(path); // no state: never kept
  }

  std::optional<std::string> Text(
    const std::string& path
  ) override
  {
    const auto changed = change_.find(path);
    return changed == change_.end() ? before_.Text(path) : changed->second;
  }

private:
  SourceTree& before_;
  std::map<std::string, std::optional<std::string>> change_;
};
```

Only the changed files are read then, because the store answers for the others. `state` is the promise behind that: a file with the same state has the same text. A source that cannot promise it leaves the state empty. [Its part](#each-new-part) is made in `Main.cpp`.

## A store

A store keeps the facts of files until the next run. The one of the tests keeps them in memory:

```cpp
/**
 * The names of a store, kept for the pool of one check when a fact asks for them.
 */
class NamesOfAStore final : public CountedNames
{
public:
  NamesOfAStore(
    const std::vector<std::string>& texts,
    NamePool& pool
  )
    : texts_(texts)
    , pool_(pool)
  {}

  Name Named(
    const FactCell number
  ) override
  {
    return pool_.Keep(texts_[number]);
  }

private:
  const std::vector<std::string>& texts_;
  NamePool& pool_;
};

class StoreInMemory final : public FactStore
{
public:
  std::unique_ptr<FactSession> Open(
    NamePool& names,
    FactShelf& facts
  ) override
  {
    return std::make_unique<Session>(*this, names, facts);
  }

  void Keep(
    const std::span<const KeptFile> files,
    const NamePool& names,
    const FactShelf& facts
  ) override
  {
    kept_.clear();
    texts_.clear();
    for (std::uint32_t name = 0; name < names.Size(); ++name) {
      texts_.emplace_back(names.Spelled(Name{name}));
    }
    for (const auto& file : files) {
      auto& kept = kept_[file.path];
      kept.state = file.state;
      for (std::size_t kind = 0; kind < facts.Kinds(); ++kind) {
        facts.At(kind).Write(file.id, kept.cells.emplace_back());
      }
    }
    ++writings;
  }

  bool Holds(
    const std::string& path
  ) const
  {
    return kept_.contains(path);
  }

  int writings = 0;

private:
  struct Kept
  {
    std::string state;
    std::vector<std::vector<FactCell>> cells; ///< Of each kind on the shelf.
  };

  class Session final : public FactSession
  {
  public:
    Session(
      const StoreInMemory& store,
      NamePool& names,
      FactShelf& facts
    )
      : store_(store)
      , named_(store.texts_, names)
      , facts_(facts)
    {}

    bool Recall(
      const KeptFile& file
    ) override
    {
      const auto kept = store_.kept_.find(file.path);
      if (kept == store_.kept_.end() || kept->second.state != file.state) {
        return false;
      }
      for (std::size_t kind = 0; kind < facts_.Kinds(); ++kind) {
        facts_.At(kind).Take(file.id, kept->second.cells[kind], named_);
      }
      return true;
    }

  private:
    const StoreInMemory& store_;
    NamesOfAStore named_;
    FactShelf& facts_;
  };

  std::vector<std::string> texts_; ///< What a name in the cells counts.
  std::map<std::string, Kept> kept_;
};
```

Each check opens a session of its own, which holds what belongs to that one check: a store can serve many. It may forget, but it must never answer for a file with another state, nor with facts that are not what it was given: a store that lies outside the program looks for that itself, as [`FlatBuffersStore`](../../../tools/architecture-guard/adapters/outbound/store/FlatBuffersStore.h) does. [Its part](#each-new-part) is made in `Main.cpp`. A check without a store reads every file and finds the same.

## An output

The outcome comes as records. This output writes a row for each finding, for a program that reads it:

```cpp
class RowReport final : public Report
{
public:
  explicit RowReport(
    std::ostream& out
  )
    : out_(out)
  {}

  void Tell(
    const Outcome& outcome,
    std::span<const Rule>
  ) override
  {
    for (const auto& [file, line, rule, refusal, subject, object] : outcome.findings) {
      out_ << file << '\t' << line << '\t' << rule << '\t' << refusal << '\t' << subject << '\t' << object << '\n';
    }
    out_ << (ResultOf(outcome) == Result::NotJudged ? "not judged\n" : "judged\n");
  }

  void Explain(
    const std::span<const Rule> rules
  ) override
  {
    for (const auto& rule : rules) {
      out_ << rule.id << '\n';
    }
  }

private:
  std::ostream& out_;
};
```

An output says "not judged" when it was so. A list without findings alone would look like a pass. [Its part](#each-new-part) is made in `Main.cpp`. The page of the rules is written from `Explain` of [`TextReport`](../../../tools/architecture-guard/adapters/outbound/report/TextReport.h), which stays for that.

## A way to start

Whoever starts a check holds a `ProjectCheck` and asks it as often as it likes. This one follows lines from its input, as a program does that stays open beside an editor:

```cpp
/**
 * Follows the lines `check` and `explain` until they end, and returns the result of each check.
 */
inline std::vector<Result> FollowRequests(
  std::istream& requests,
  ProjectCheck& check,
  const std::vector<std::string>& needed
)
{
  std::vector<Result> results;
  for (std::string request; std::getline(requests, request);) {
    if (request == "check") {
      results.push_back(ResultOf(check.Check(needed)));
    } else if (request == "explain") {
      check.Explain();
    } else {
      results.push_back(Result::NotJudged); // a request that nobody understands is no pass
    }
  }
  return results;
}
```

[Its part](#each-new-part) is started in `Main.cpp`.
