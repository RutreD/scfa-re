// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "MathCalls.h"

#include "scfa/core/algorithms/SHA256.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <unordered_map>
#include <vector>

namespace scfa::gates::math
{
  namespace
  {
    /**
     * Each with the endings f and l too.
     */
    constexpr auto kFunctions = std::to_array<std::string_view>({
      "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "exp", "exp2", "expm1", "log", "log2", "log10", "log1p",
      "logb", "pow", "sinh", "cosh", "tanh", "asinh", "acosh", "atanh", "cbrt", "erf", "erfc", "hypot", "lgamma",
      "tgamma",
      // C23, and exp10 of older libraries.
      "sinpi", "cospi", "tanpi", "asinpi", "acospi", "atanpi", "atan2pi", "exp10", "exp2m1", "exp10m1", "log2p1",
      "log10p1", "logp1", "powr", "pown", "rootn", "compoundn", "j0", "j1", "jn", "y0", "y1", "yn",
      // Apple's own names.
      "__sinpi", "__cospi", "__tanpi", "__exp10",
    });
    /**
     * sin and cos of one argument, which LLVM merges into one call when math functions don't set errno.
     */
    constexpr auto kWhole = std::to_array<std::string_view>({
      "sincos", "sincosf", "sincosl", "__sincos", "__sincosf", "__sincos_stret", "__sincosf_stret",
      "__sincospi_stret", "__sincospif_stret", "lgamma_r", "lgammaf_r", "lgammal_r",
    });
    /**
     * The compiler's own operations (llvm.sin.f64), which become a call of the C library only in the machine code: nm
     * does not list them.
     */
    constexpr auto kOperations = std::to_array<std::string_view>({
      "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "sinh", "cosh", "tanh", "sincos", "exp", "exp2", "exp10",
      "log", "log2", "log10", "pow",
    });

    constexpr std::string_view kInitializer = "_GLOBAL__sub_I_";

    /**
     * What tests/linux/LibmGatePlanted.cpp holds.
     */
    Calls Planted()
    {
      return {
        {"sin", "_GLOBAL__sub_I_LibmGatePlanted.cpp"},
        {"cos", "_GLOBAL__sub_I_LibmGatePlanted.cpp"},
        {"sin", "libm_gate_planted::GuardedSine()"},
        {"sin", std::string(kInData)},
      };
    }

    /**
     * Calls <take> for each line of <text>, without its end.
     */
    template <class Take>
    void EachLine(std::string_view text, Take&& take)
    {
      while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        if (line.ends_with('\r')) { // the tools of a Windows host
          line.remove_suffix(1);
        }
        take(line);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
      }
    }

    std::string_view Trimmed(std::string_view text)
    {
      constexpr std::string_view blank = " \t";
      const std::size_t first = text.find_first_not_of(blank);
      return first == std::string_view::npos ? std::string_view{}
                                             : text.substr(first, text.find_last_not_of(blank) - first + 1);
    }

    /**
     * The last word of <text>, which loses it.
     */
    std::string_view TakeLastWord(std::string_view& text)
    {
      text = Trimmed(text);
      const std::size_t at = text.find_last_of(" \t");
      const std::string_view word = at == std::string_view::npos ? text : text.substr(at + 1);
      text.remove_suffix(word.size());
      return word;
    }

    bool IsHex(std::string_view text)
    {
      return !text.empty() && text.find_first_not_of("0123456789abcdef") == std::string_view::npos;
    }

    /**
     * Mach-O puts a '_' before each name of C, and so does Windows on x86.
     */
    std::string_view NameInC(
      std::string_view symbol,
      Format format
    )
    {
      if (format == Format::Coff) {
        constexpr std::string_view import = "__imp_"; // the address of a function in another module
        symbol.remove_prefix(symbol.starts_with(import) ? import.size() : 0);
        // Some have one of their own there (_hypot), so every '_' goes.
        return symbol.substr(std::min(symbol.find_first_not_of('_'), symbol.size()));
      }
      return format == Format::MachO && symbol.starts_with('_') ? symbol.substr(1) : symbol;
    }

    /**
     * The symbol that a relocation in a line of objdump names, of whatever kind it is, "" without one.
     */
    std::string_view Referred(
      std::string_view line,
      Format format
    )
    {
      std::string_view symbol = TakeLastWord(line);
      const std::string_view kind = TakeLastWord(line);
      constexpr auto kinds = std::to_array<std::string_view>(
        {"ARM64_RELOC_", "X86_64_RELOC_", "R_X86_64_", "R_AARCH64_", "IMAGE_REL_AMD64_", "IMAGE_REL_I386_"}
      );
      if (std::ranges::none_of(kinds, [kind](std::string_view start) { return kind.starts_with(start); })) {
        return {};
      }
      if (const std::size_t at = symbol.rfind("0x"); at != std::string_view::npos && at > 0 &&
          (symbol[at - 1] == '-' || symbol[at - 1] == '+') && IsHex(symbol.substr(at + 2))) {
        symbol = symbol.substr(0, at - 1);
      }
      return NameInC(symbol, format);
    }

    Format FormatOf(
      std::string_view bytes
    )
    {
      using namespace std::string_view_literals;
      constexpr auto starts = std::to_array<std::pair<std::string_view, Format>>({
        {"\xcf\xfa\xed\xfe"sv, Format::MachO},
        {"\xce\xfa\xed\xfe"sv, Format::MachO},
        {"\x64\x86"sv, Format::Coff},         // x64
        {"\x4c\x01"sv, Format::Coff},         // x86
        {"\x00\x00\xff\xff"sv, Format::Coff}, // of either, with many sections (/bigobj)
      });
      const auto found = std::ranges::find_if(starts, [bytes](const auto& one) {
        return bytes.starts_with(one.first);
      });
      return found == starts.end() ? Format::Elf : found->second;
    }

    /**
     * An object of ThinLTO: LLVM's intermediate code, plain or in Apple's wrapper.
     */
    bool IsBitcode(std::string_view bytes)
    {
      return bytes.starts_with("BC\xc0\xde") || bytes.starts_with("\xde\xc0\x17\x0b");
    }

    bool NamesOperation(std::string_view bytes)
    {
      constexpr std::string_view start = "llvm.";
      for (std::size_t at = bytes.find(start); at != std::string_view::npos; at = bytes.find(start, at + 1)) {
        const std::string_view name = bytes.substr(at + start.size(), 16);
        const std::size_t dot = name.find('.');
        if (dot != std::string_view::npos && dot + 1 < name.size() && (name[dot + 1] == 'f' || name[dot + 1] == 'v') &&
            std::ranges::contains(kOperations, name.substr(0, dot))) {
          return true;
        }
      }
      return false;
    }

    std::string DigestOf(std::string_view bytes)
    {
      SHA256 hash;
      hash.Update(bytes.data(), bytes.size());
      std::string text;
      for (const std::uint8_t byte : hash.Snapshot()) {
        std::format_to(std::back_inserter(text), "{:02x}", byte);
      }
      return text;
    }

    void ReplaceEach(
      std::string& text,
      std::string_view old,
      std::string_view by
    )
    {
      for (std::size_t at = text.find(old); at != std::string::npos; at = text.find(old, at + by.size())) {
        text.replace(at, old.size(), by);
      }
    }

    /**
     * Where the name of a function begins that Windows' demangler wrote: after its result and the way it is called.
     */
    std::size_t NameAfterTheCall(
      std::string_view function
    )
    {
      constexpr auto ways =
        std::to_array<std::string_view>({" __cdecl ", " __thiscall ", " __fastcall ", " __stdcall ", " __vectorcall "});
      int depth = 0;
      for (std::size_t at = 0; at < function.size(); ++at) {
        depth += function[at] == '<' ? 1 : function[at] == '>' ? -1 : 0;
        for (const std::string_view way : ways) {
          if (depth == 0 && function.substr(at).starts_with(way)) {
            return at + way.size();
          }
        }
      }
      return 0;
    }

    /**
     * `public: void __cdecl A::f(struct B *)const ` as the other systems write it, `A::f(B*) const`.
     */
    std::string FromWindows(
      std::string_view function
    )
    {
      const std::size_t start = NameAfterTheCall(function);
      if (start == 0) {
        return std::string(function);
      }
      const std::string_view rest = Trimmed(function.substr(start));
      // Of a lambda in a function: "`void __cdecl f(int)'::`1'::<lambda_10>::operator()(void)const".
      if (const std::size_t lambda = rest.rfind("::<lambda_"); rest.starts_with('`') && lambda != std::string_view::npos) {
        const std::size_t end = rest.rfind("'::`", lambda);
        if (end != std::string_view::npos && rest.find(">::operator()(", lambda) != std::string_view::npos) {
          return FromWindows(rest.substr(1, end - 1));
        }
      }
      std::string name(rest);
      // A namespace without a name, which a type has with a number of its file: "struct 0x5A7AE12D::SkewClock".
      ReplaceEach(name, "`anonymous namespace'", "(anonymous namespace)");
      for (std::size_t at = name.find("0x"); at != std::string::npos; at = name.find("0x", at + 1)) {
        const std::size_t end = name.find_first_not_of("0123456789ABCDEFabcdef", at + 2);
        // the number has no leading zeros, so it can be shorter than eight digits
        if (end > at + 2 && end <= at + 10 && name.compare(end, 2, "::") == 0) {
          name.replace(at, end - at, "(anonymous namespace)");
        }
      }
      for (const std::string_view kind : {"struct ", "class ", "enum ", "union "}) {
        for (std::size_t at = name.find(kind); at != std::string::npos; at = name.find(kind, at)) {
          if (at == 0 || std::string_view("(<, ").contains(name[at - 1])) {
            name.erase(at, kind.size());
          } else {
            ++at; // the end of a longer word
          }
        }
      }
      ReplaceEach(name, "unsigned __int64", "unsigned long");
      ReplaceEach(name, "__int64", "long");
      ReplaceEach(name, " *", "*");
      ReplaceEach(name, " &", "&");
      ReplaceEach(name, "(void)", "()");
      ReplaceEach(name, ")const", ") const");
      return name;
    }

    /**
     * `f(int)::$_10::operator()() const` as `f(int)`: the number counts the lambdas of the whole file.
     */
    void WithoutLambda(
      std::string& name
    )
    {
      constexpr std::string_view mark = "::$_";
      const std::size_t at = name.find(mark);
      if (at == std::string::npos) {
        return;
      }
      const std::string_view before = std::string_view(name).substr(0, at);
      const std::size_t rest = name.find_first_not_of("0123456789", at + mark.size());
      if (
        rest != std::string::npos && name.compare(rest, 13, "::operator()(") == 0 &&
        (before.ends_with(')') || before.ends_with(" const")) && !before.ends_with("(anonymous namespace)") &&
        std::ranges::count(before, '(') == std::ranges::count(before, ')')
      ) {
        name.resize(at);
      }
    }

    std::string Loaded(System& system, const std::string& path)
    {
      std::optional<std::string> bytes = system.Load(path);
      if (!bytes) {
        throw Failure(std::format("{} cannot be read", path));
      }
      return *std::move(bytes);
    }

    Calls Reviewed(std::string_view text)
    {
      Calls allowed;
      EachLine(text, [&](std::string_view line) {
        line = Trimmed(line.substr(0, line.find('#')));
        if (line.empty()) {
          return;
        }
        const std::size_t blank = line.find(' ');
        if (blank == std::string_view::npos) {
          throw Failure(std::format("the list of reviewed calls has a symbol without its function: {}", line));
        }
        allowed.emplace(line.substr(0, blank), Normalized(Trimmed(line.substr(blank))));
      });
      return allowed;
    }

    /**
     * Windows on x86 has no `sinf` and the like in its library: its headers make `(float)sin((double)x)` of a call. So a
     * function that may call the one may call the other there.
     */
    void AddThoseForDoubles(
      Calls& allowed
    )
    {
      Calls doubles;
      for (const auto& [symbol, function] : allowed) {
        if (symbol.ends_with('f') && IsMathFunction(symbol.substr(0, symbol.size() - 1))) {
          doubles.emplace(symbol.substr(0, symbol.size() - 1), function);
        }
      }
      allowed.merge(doubles);
    }

    // ---- What is kept ----

    using Facts = std::map<std::string, Calls>;

    /**
     * The last line of the facts: what stands before it is as this check wrote it, whole.
     */
    std::string Seal(std::string_view facts)
    {
      return std::format("end {}\n", DigestOf(facts));
    }

    /**
     * The facts of a file that this check wrote whole, for the same <key>; else none.
     */
    Facts FactsIn(std::string_view text, std::string_view key)
    {
      const std::size_t last = text.rfind("\nend ");
      if (last == std::string_view::npos || text.substr(last + 1) != Seal(text.substr(0, last + 1))) {
        return {};
      }
      Facts facts;
      Calls* calls = nullptr;
      bool same = false;
      std::size_t number = 0;
      EachLine(text.substr(0, last + 1), [&](std::string_view line) {
        if (number++ == 0) {
          same = line == key;
        } else if (const std::size_t tab = line.find('\t'); tab == std::string_view::npos) {
          calls = &facts[std::string(line)];
        } else if (calls != nullptr) {
          calls->emplace(line.substr(0, tab), line.substr(tab + 1));
        }
      });
      return same ? facts : Facts{};
    }

    std::string TextOf(const Facts& facts, std::string_view key)
    {
      std::string text = std::format("{}\n", key);
      for (const auto& [digest, calls] : facts) {
        std::format_to(std::back_inserter(text), "{}\n", digest);
        for (const auto& [symbol, function] : calls) {
          std::format_to(std::back_inserter(text), "{}\t{}\n", symbol, function);
        }
      }
      return text + Seal(text);
    }

    // ---- The look at the objects ----

    /**
     * An object that nothing is known of.
     */
    struct Unknown
    {
      const std::string* path = nullptr;
      std::string digest;
      bool bitcode = false;
      Format format = Format::Elf;
      bool suspect = false; ///< it names a math function, so the callers are wanted
      Calls calls;
    };

    class Look
    {
    public:
      Look(System& system, const Question& question)
        : system_(system), question_(question)
      {}

      void At(std::vector<Unknown>& unknown) const
      {
        FindSuspects(unknown);
        std::vector<Unknown*> suspects;
        for (Unknown& one : unknown) {
          if (one.suspect) {
            suspects.push_back(&one);
          }
        }
        system_.ForEach(suspects.size(), [&](std::size_t at) { FindCalls(*suspects[at]); });
      }

    private:
      /**
       * One nm reads many objects: to start it takes longer than to read them. A command stays shorter than the shell
       * of a Windows host allows.
       */
      void FindSuspects(std::vector<Unknown>& unknown) const
      {
        constexpr std::size_t longest = 6000;
        std::unordered_map<std::string_view, Unknown*> byPath;
        std::vector<Words> commands;
        std::size_t length = longest;
        for (Unknown& one : unknown) {
          byPath.emplace(*one.path, &one);
          if (length + one.path->size() > longest) {
            commands.push_back({question_.nm, "--quiet", "-A", "-u"});
            length = 0;
          }
          commands.back().push_back(*one.path);
          length += one.path->size() + 3;
        }
        system_.ForEach(commands.size(), [&](std::size_t at) {
          const std::string listing = system_.Run(commands[at]);
          EachLine(listing, [&](std::string_view line) {
            const std::string_view symbol = TakeLastWord(line);
            // "<path>: _sin", and in ELF "<path>:    U sin". A path may have ": " of its own.
            std::size_t end = line.find(": ");
            while (end != std::string_view::npos && !byPath.contains(line.substr(0, end))) {
              end = line.find(": ", end + 1);
            }
            const auto found = byPath.find(line.substr(0, end == std::string_view::npos ? line.rfind(':') : end));
            if (found == byPath.end()) {
              throw Failure(std::format("{} names an object that nobody asked for: {}", question_.nm, line));
            }
            // In intermediate code nothing says which system it is for, so a '_' may be the system's or the name's own.
            if (
              IsMathFunction(symbol) || IsMathFunction(NameInC(symbol, Format::MachO)) ||
              IsMathFunction(NameInC(symbol, Format::Coff))
            ) {
              found->second->suspect = true; // each object is in one command, so no other thread writes here
            }
          });
        });
      }

      void FindCalls(Unknown& one) const
      {
        if (!one.bitcode) {
          one.calls = InMachineCode(*one.path, one.format);
          return;
        }
        // objdump finds no call in intermediate code.
        const std::string code = system_.Beside(std::format("{}.{}.o", question_.facts, one.digest));
        Words command{question_.compiler};
        if (!question_.target.empty()) {
          command.push_back("--target=" + question_.target);
        }
        for (const char* word : {"-c", "-x", "ir"}) {
          command.emplace_back(word);
        }
        command.push_back(*one.path);
        // An empty index: compiled alone, as the link would without other files. It also takes out the marks of virtual
        // calls (-fwhole-program-vtables), which newer LLVMs refuse to make machine code of.
        for (const std::string& word :
             {std::string("-o"), code, std::string("-Wno-override-module"), "-fthinlto-index=" + system_.Empty()}) {
          command.push_back(word);
        }
        try {
          system_.Run(command);
          one.calls = InMachineCode(code, FormatOf(Loaded(system_, code)));
        } catch (...) {
          system_.Remove(code);
          throw;
        }
        system_.Remove(code);
      }

      Calls InMachineCode(
        const std::string& object,
        Format format
      ) const
      {
        std::optional<std::map<std::string, std::string, std::less<>>> names;
        const auto nameAt = [&](std::string_view address) {
          if (!names) {
            names = NamesOf(object);
          }
          const auto found = names->find(address.substr(std::min(address.find_first_not_of('0'), address.size())));
          return found == names->end() ? std::string{} : found->second;
        };
        const std::string disassembly =
          system_.Run({question_.objdump, "-dr", "--no-show-raw-insn", "-C", object});
        const std::string relocations = system_.Run({question_.objdump, "-r", object});
        Calls calls = CallsIn(disassembly, relocations, format, nameAt);

        const std::string listing = system_.Run({question_.nm, "--quiet", "-u", object});
        EachLine(listing, [&](std::string_view line) {
          const std::string symbol(NameInC(TakeLastWord(line), format));
          if (IsMathFunction(symbol) &&
              std::ranges::none_of(calls, [&](const Call& call) { return call.first == symbol; })) {
            calls.emplace(symbol, kUnexplained);
          }
        });
        return calls;
      }

      /**
       * The defined symbols of a Mach-O object by their address, without its leading zeros and without the
       * assembler's own labels.
       */
      std::map<std::string, std::string, std::less<>> NamesOf(const std::string& object) const
      {
        std::map<std::string, std::string, std::less<>> names;
        const std::string listing = system_.Run({question_.nm, "--quiet", "-n", "--defined-only", "-C", object});
        EachLine(listing, [&](std::string_view line) {
          // "0000000000000014 T f(int)"
          const std::size_t kind = line.find(' ');
          if (kind == std::string_view::npos || kind + 3 >= line.size()) {
            return;
          }
          std::string_view address = line.substr(0, kind);
          std::string_view name = line.substr(kind + 3);
          if (name.starts_with("ltmp")) {
            return;
          }
          if (name.starts_with('_') && !name.starts_with("__")) {
            name.remove_prefix(1);
          }
          names.try_emplace(std::string(address.substr(std::min(address.find_first_not_of('0'), address.size()))), name);
        });
        return names;
      }

      System& system_;
      const Question& question_;
    };
  } // namespace

  bool IsMathFunction(std::string_view symbol)
  {
    const auto known = [](std::string_view name) { return std::ranges::contains(kFunctions, name); };
    return known(symbol) || std::ranges::contains(kWhole, symbol) ||
      ((symbol.ends_with('f') || symbol.ends_with('l')) && known(symbol.substr(0, symbol.size() - 1)));
  }

  std::string Normalized(std::string_view function)
  {
    constexpr std::string_view cold = " (.cold";
    if (const std::size_t at = function.rfind(cold); at != std::string_view::npos) {
      std::string_view rest = function.substr(at + cold.size());
      if (rest.starts_with('.')) {
        rest.remove_prefix(1);
        const std::size_t digits = std::min(rest.find_first_not_of("0123456789"), rest.size());
        rest.remove_prefix(digits);
      }
      if (rest == ")") {
        function = function.substr(0, at);
      }
    }
    std::string name;
    for (const char letter : FromWindows(function)) {
      if (letter == '>') {
        name.erase(name.find_last_not_of(" \t") + 1); // "> >" and ">>"
      }
      name += letter;
    }
    constexpr std::string_view ndk = "std::__ndk1::";
    for (std::size_t at = name.find(ndk); at != std::string::npos; at = name.find(ndk, at)) {
      name.replace(at, ndk.size(), "std::__1::");
    }
    WithoutLambda(name);
    return name;
  }

  Calls CallsIn(
    std::string_view disassembly,
    std::string_view relocations,
    Format format,
    const std::function<std::string(std::string_view address)>& nameAt
  )
  {
    Calls calls;
    std::set<std::string, std::less<>> code;
    std::string function = "?";
    std::string_view section;
    EachLine(disassembly, [&](std::string_view line) {
      constexpr std::string_view heading = "Disassembly of section ";
      if (line.starts_with(heading)) {
        section = line.substr(heading.size());
        section = section.substr(0, section.find_last_not_of(':') + 1);
        const std::size_t comma = section.rfind(','); // "__TEXT,__text" here, "__text" with the relocations
        code.emplace(comma == std::string_view::npos ? section : section.substr(comma + 1));
        return;
      }
      if (const std::size_t open = line.find(" <");
          open != std::string_view::npos && line.ends_with(">:") && IsHex(line.substr(0, open))) {
        function = line.substr(open + 2, line.size() - open - 4);
        if (format == Format::MachO) {
          // Apple's assembler labels the start of each section ltmp<number>. The function there is the symbol at that
          // address, and the static initialisers in __StaticInit have none.
          if (function.starts_with("ltmp")) {
            if (std::string named = nameAt(line.substr(0, open)); !named.empty()) {
              function = std::move(named);
            }
          }
          if (function.starts_with("ltmp") && section.ends_with("__StaticInit")) {
            function = kInitializer;
          }
        }
        if (function.starts_with("__GLOBAL__")) { // the '_' of a name of C, NameInC
          function.erase(0, 1);
        }
        return;
      }
      if (const std::string_view symbol = Referred(line, format); IsMathFunction(symbol)) {
        calls.emplace(symbol, Normalized(function));
      }
    });

    section = {};
    EachLine(relocations, [&](std::string_view line) {
      constexpr std::string_view heading = "RELOCATION RECORDS FOR [";
      if (line.starts_with(heading)) {
        section = line.substr(heading.size());
        section = section.substr(0, section.rfind(']'));
      } else if (
        const std::string_view symbol = Referred(line, format);
        // What a profile counted names each function that was called: .llvm.call-graph-profile.
        IsMathFunction(symbol) && !code.contains(section) && !section.starts_with(".llvm.")
      ) {
        calls.emplace(symbol, kInData);
      }
    });
    return calls;
  }

  Answer Check(System& system, const Question& question)
  {
    Calls allowed = Reviewed(Loaded(system, question.allowed));
    if (question.target.starts_with("i686-") && question.target.contains("-windows-")) {
      AddThoseForDoubles(allowed);
    }
    const std::string key = std::format(
      "{} | {} | {} | {} | {}", DigestOf(Loaded(system, question.program)), system.StateOf(question.nm),
      system.StateOf(question.objdump), system.StateOf(question.compiler), question.target
    );
    const std::string kept = system.Load(question.facts).value_or("");
    const Facts known = FactsIn(kept, key);

    // ---- Which objects have changed ----
    Words objects{question.planted};
    objects.insert(objects.end(), question.objects.begin(), question.objects.end());
    std::vector<Unknown> read(objects.size());
    system.ForEach(objects.size(), [&](std::size_t at) {
      const std::string bytes = Loaded(system, objects[at]);
      Unknown& one = read[at];
      one.path = &objects[at];
      one.digest = DigestOf(bytes);
      if (!known.contains(one.digest)) {
        one.bitcode = IsBitcode(bytes);
        one.format = FormatOf(bytes);
        one.suspect = one.bitcode && NamesOperation(bytes);
      }
    });
    Facts facts; // only those of these objects, so that the file does not grow
    std::vector<Unknown> unknown;
    for (const Unknown& one : read) {
      const auto old = known.find(one.digest);
      if (facts.try_emplace(one.digest, old == known.end() ? Calls{} : old->second).second && old == known.end()) {
        unknown.push_back(one);
      }
    }

    // ---- The look at them ----
    Look(system, question).At(unknown);
    // The tools open an object after its digest was taken, so another build in the same folder can come between.
    system.ForEach(unknown.size(), [&](std::size_t at) {
      if (DigestOf(Loaded(system, *unknown[at].path)) != unknown[at].digest) {
        throw Failure(std::format("{} changed while it was read. Do two builds use this folder?", *unknown[at].path));
      }
    });
    for (Unknown& one : unknown) {
      facts[one.digest] = std::move(one.calls);
    }

    // ---- What it says of all ----
    const Calls& planted = facts[read.front().digest];
    Calls refused;
    std::ranges::set_difference(planted, allowed, std::inserter(refused, refused.end()));
    if (refused != Planted()) {
      std::string seen;
      for (const auto& [symbol, function] : refused) {
        std::format_to(std::back_inserter(seen), "\n  {} {}", symbol, function);
      }
      throw Failure(std::format("in {} it refuses not what is planted there, but:{}", question.planted, seen));
    }
    // Written only here: what a check that is blind has seen must not count tomorrow.
    if (std::string text = TextOf(facts, key); text != kept) {
      system.Replace(question.facts, text);
    }

    Answer answer{.looked = unknown.size(), .refused = {}};
    bool any = false;
    for (std::size_t at = 1; at < read.size(); ++at) {
      for (const Call& call : facts[read[at].digest]) {
        if (allowed.contains(call)) {
          any = true;
        } else {
          answer.refused.push_back(std::format("{} {}    ({})", call.first, call.second, objects[at]));
        }
      }
    }
    if (!any && answer.refused.empty()) {
      throw Failure(
        std::format("not one reviewed call is in these {} objects, so it cannot read them", question.objects.size())
      );
    }
    return answer;
  }
} // namespace scfa::gates::math
