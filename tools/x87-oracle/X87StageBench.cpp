// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): what each stage of the software x87 costs - reduction, evaluation, the rounding and its
// decision, the exact model a declined decision falls back to, and the whole routine.
//
//   scfa_x87_stage_bench                     every row
//     --only TEXT                            the rows whose stage or name contains TEXT
//
// Columns, the lowest of many short repetitions each:
//   latency       a call whose operand waits for the previous result, less the chain without the call. A call on
//                 doubles includes moving them from and to the general registers, so stages add up to more than
//                 the routine
//   throughput    a call whose operand is ready, with the loop around it
//   instructions  of the throughput loop, a call
// In cycles and instructions of the processor's own counters on macOS, in nanoseconds elsewhere. A row marked
// `mixed` never had a repetition on the performance cores alone; repeat it on a quieter machine.

#include "legacy/math/X87Float.h"
#include "legacy/math/X87Soft.h"
#include "legacy/math/x87/fast/AnglesAttempt.h"
#include "legacy/math/x87/fast/LogExpAttempt.h"
#include "legacy/math/x87/fast/TrigAttempt.h"
#include "legacy/math/x87/intel/Atan.h"
#include "legacy/math/x87/intel/Exp.h"
#include "legacy/math/x87/intel/Log.h"
#include "legacy/math/x87/intel/MicroOps.h"
#include "legacy/math/x87/intel/Trig.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <limits>
#include <print>
#include <string_view>
#include <vector>

#if SCFA_PLATFORM_MACOS // proc_pid_rusage and pthread_set_qos_class_self_np
#include <libproc.h>
#include <pthread.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace
{
  using fa::x87::detail::u128;
  using fa::x87::detail::u64;
  using fa::x87::detail::microcode::Reg;
  using fa::x87::detail::microcode::Sum;
  namespace fast = fa::x87::fast;
  namespace microcode = fa::x87::detail::microcode;
  namespace exact = fa::x87::testing;

  // ---- The counters ---------------------------------------------------------------------------------

  struct Reading
  {
    double time = 0.0; ///< Cycles, or nanoseconds where the system gives no cycles.
    double instructions = 0.0;
    double fastInstructions = 0.0; ///< Those run on performance cores.
  };

#if SCFA_PLATFORM_MACOS // proc_pid_rusage
  constexpr std::string_view kUnit = "cycles";

  /**
   * The process's counters, which macOS keeps per core class and gives without privileges (`<libproc.h>`). The
   * benchmark has one thread, so they are its own.
   */
  [[nodiscard]] Reading Read() noexcept
  {
    rusage_info_v6 usage{};
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V6, reinterpret_cast<rusage_info_t*>(&usage)) != 0) {
      std::println(stderr, "proc_pid_rusage gives no counters");
      std::exit(1);
    }
    return {
      static_cast<double>(usage.ri_cycles),
      static_cast<double>(usage.ri_instructions),
      static_cast<double>(usage.ri_pinstructions)
    };
  }

  /**
   * Latency is a performance core's: ask the scheduler for one.
   */
  void PreferFastCores() noexcept
  {
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
  }
#else
  constexpr std::string_view kUnit = "ns";

  [[nodiscard]] Reading Read() noexcept
  {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return {std::chrono::duration<double, std::nano>(now).count(), 0.0, 0.0};
  }

  void PreferFastCores() noexcept {}
#endif

  // ---- The loops ------------------------------------------------------------------------------------

  constexpr std::size_t kInputs = 1024; ///< With their operands well inside the first-level cache.

  /**
   * A value the compiler knows nothing about: no loop is folded, turned into vector lanes or removed.
   */
  [[gnu::always_inline]] inline u64 Opaque(
    u64 value
  ) noexcept
  {
    asm volatile("" : "+r"(value));
    return value;
  }

  [[nodiscard]] inline u64 Word(
    const u64 value
  ) noexcept
  {
    return value;
  }
  [[nodiscard]] inline u64 Word(
    const float value
  ) noexcept
  {
    return std::bit_cast<std::uint32_t>(value);
  }
  [[nodiscard]] inline u64 Word(
    const double value
  ) noexcept
  {
    return std::bit_cast<u64>(value);
  }
  [[nodiscard]] inline u64 Word(
    const Reg& value
  ) noexcept
  {
    return static_cast<u64>(value.m) ^ static_cast<u64>(value.m >> 64) ^ static_cast<u64>(value.e) ^
      (value.neg ? 1 : 0);
  }

  /**
   * The operand unchanged, but not before `zero` is known.
   */
  [[nodiscard]] inline float After(
    const float value,
    const u64 zero
  ) noexcept
  {
    return std::bit_cast<float>(std::bit_cast<std::uint32_t>(value) ^ static_cast<std::uint32_t>(zero));
  }
  [[nodiscard]] inline double After(
    const double value,
    const u64 zero
  ) noexcept
  {
    return std::bit_cast<double>(std::bit_cast<u64>(value) ^ zero);
  }
  [[nodiscard]] inline Reg After(
    Reg value,
    const u64 zero
  ) noexcept
  {
    value.m ^= zero;
    return value;
  }

  template <class T>
  using Operands = std::array<T, 2>;
  using Floats = Operands<float>;
  using Doubles = Operands<double>;

  struct Cost
  {
    double time = std::numeric_limits<double>::infinity();
    double instructions = std::numeric_limits<double>::infinity();
    bool mixed = true;
  };

  /**
   * The lowest cost of a call over many repetitions, from those on performance cores alone if there are any.
   */
  template <class Loop>
  [[nodiscard]] Cost Measure(
    const Loop& loop
  )
  {
    constexpr int kWanted = 60;
    constexpr int kMost = 1500;
    // Rounds enough that reading the counters, a few thousand cycles, does not show.
    u64 rounds = 1;
    for (;;) {
      const auto start = std::chrono::steady_clock::now();
      loop(rounds);
      if (std::chrono::steady_clock::now() - start > std::chrono::microseconds(300) || rounds > 4096) {
        break;
      }
      rounds *= 2;
    }
    Cost best;
    int found = 0;
    for (int i = 0; i < kMost && found < kWanted; ++i) {
      const Reading before = Read();
      loop(rounds);
      const Reading after = Read();
      const double calls = static_cast<double>(rounds) * kInputs;
      const double instructions = after.instructions - before.instructions;
      const bool mixed = after.fastInstructions - before.fastInstructions < 0.99 * instructions;
      if (mixed && !best.mixed) {
        continue;
      }
      if (!mixed && best.mixed) {
        best = Cost{};
        best.mixed = false;
      }
      found += mixed ? 0 : 1;
      best.time = std::min(best.time, (after.time - before.time) / calls);
      best.instructions = std::min(best.instructions, instructions / calls);
    }
    return best;
  }

  class Table
  {
  public:
    explicit Table(
      const std::string_view only
    )
      : mOnly(only)
    {
      std::println("{:<11} {:<28} {:>9} {:>11} {:>13}", "stage", "function", "latency", "throughput", "instructions");
      std::println("{:<11} {:<28} {:>9} {:>11}", "", "", kUnit, kUnit);
    }

    /**
     * Measures `call` over `inputs`. The first operand of a call is the one that waits in the latency loop.
     */
    template <class T, class Call>
    void Row(
      const std::string_view stage,
      const std::string_view name,
      const std::vector<Operands<T>>& inputs,
      const Call& call
    )
    {
      if (stage.find(mOnly) == std::string_view::npos && name.find(mOnly) == std::string_view::npos) {
        return;
      }
      const auto identity = [](const Operands<T>& in) {
        return in[0];
      };
      const Cost chain = Measure(Latency(inputs, identity));
      const Cost latency = Measure(Latency(inputs, call));
      const Cost throughput = Measure(Throughput(inputs, call));
      std::println(
        "{:<11} {:<28} {:>9.1f} {:>11.1f} {:>13}{}",
        stage,
        name,
        std::max(0.0, latency.time - chain.time),
        throughput.time,
        throughput.instructions > 0.0 ? std::format("{:.1f}", throughput.instructions) : "-",
        kUnit == "cycles" && (chain.mixed || latency.mixed || throughput.mixed) ? "  mixed" : ""
      );
      std::fflush(stdout);
    }

  private:
    template <class T, class Call>
    [[nodiscard]] static auto Latency(
      const std::vector<Operands<T>>& inputs,
      const Call& call
    )
    {
      return [&inputs, &call](const u64 rounds) {
        const u64 zero = Opaque(0);
        u64 last = 0;
        for (u64 round = 0; round < rounds; ++round) {
          for (std::size_t i = 0; i < kInputs; ++i) {
            Operands<T> in = inputs[i];
            in[0] = After(in[0], last & zero);
            last = Word(call(in));
          }
        }
        Opaque(last);
      };
    }

    template <class T, class Call>
    [[nodiscard]] static auto Throughput(
      const std::vector<Operands<T>>& inputs,
      const Call& call
    )
    {
      return [&inputs, &call](const u64 rounds) {
        for (u64 round = 0; round < rounds; ++round) {
          for (std::size_t i = 0; i < kInputs; ++i) {
            Opaque(Word(call(inputs[i])));
          }
        }
      };
    }

    std::string_view mOnly;
  };

  // ---- The operands ---------------------------------------------------------------------------------

  /**
   * A fixed sequence in [0, 1), 24 bits each.
   */
  class Uniform
  {
  public:
    [[nodiscard]] double Next() noexcept
    {
      mState ^= mState << 13;
      mState ^= mState >> 7;
      mState ^= mState << 17;
      return static_cast<double>(mState >> 40) * 0x1p-24;
    }

  private:
    u64 mState = 0x9E3779B97F4A7C15ull;
  };

  /**
   * kInputs calls' operands, make(next) giving each.
   */
  template <class T, class Make>
  [[nodiscard]] std::vector<Operands<T>> Inputs(
    const Make& make
  )
  {
    Uniform uniform;
    const auto next = [&uniform](const double low, const double high) {
      return static_cast<T>(static_cast<float>(low + (high - low) * uniform.Next()));
    };
    std::vector<Operands<T>> all(kInputs);
    for (Operands<T>& one : all) {
      one = make(next);
    }
    return all;
  }

  /**
   * Values at `distance` units from a midpoint of the 24-bit rounding, or farther when it is 0.
   */
  [[nodiscard]] std::vector<Operands<double>> NearMidpoint(
    const u64 distance
  )
  {
    auto all = Inputs<double>([](const auto& next) {
      return Operands<double>{next(0.5, 4.0), 0.0};
    });
    Uniform uniform;
    for (Operands<double>& one : all) {
      const u64 dropped = distance != 0 ? fast::kMidpoint + distance : static_cast<u64>(uniform.Next() * 0x1p27);
      one[0] = std::bit_cast<double>((std::bit_cast<u64>(one[0]) & ~fast::kDropped) | dropped);
      one[1] = one[0] * 0x1p-60;
    }
    return all;
  }

  [[nodiscard]] std::vector<Operands<Reg>> Registers()
  {
    std::vector<Operands<Reg>> all(kInputs);
    Uniform uniform;
    for (Operands<Reg>& one : all) {
      for (Reg& r : one) {
        const auto high = static_cast<u64>(uniform.Next() * 0x1p24) << 40;
        const auto low = static_cast<u64>(uniform.Next() * 0x1p24) << 7;
        r = Reg{uniform.Next() < 0.5, static_cast<int>(uniform.Next() * 20), u128{1} << 66 | u128{high} << 2 | low};
      }
    }
    return all;
  }

  void Run(
    const std::string_view only
  )
  {
    Table table(only);
    const auto angles = Inputs<float>([](const auto& next) {
      return Operands<float>{next(-6.3, 6.3), next(-6.3, 6.3)};
    });
    const auto planes = Inputs<float>([](const auto& next) {
      return Operands<float>{next(-512, 512), next(-512, 512)};
    });
    const auto cosines = Inputs<double>([](const auto& next) {
      return Operands<double>{next(-0.999, 0.999)};
    });
    const auto powers = Inputs<double>([](const auto& next) {
      return Operands<double>{next(0.01, 100), next(-4, 4)};
    });
    const auto exponents = Inputs<float>([](const auto& next) {
      return Operands<float>{next(-10, 10)};
    });
    const auto positives = Inputs<float>([](const auto& next) {
      return Operands<float>{next(0.01, 100)};
    });

    // ---- Reduction and evaluation: the arctangent's, the logarithm's and the exponential's kernels hold both ----
    const auto wideAngles = Inputs<double>([](const auto& next) {
      return Operands<double>{next(-6.3, 6.3)};
    });
    const auto reduced = Inputs<double>([](const auto& next) {
      return Operands<double>{next(-0.78, 0.78), next(-0x1p-55, 0x1p-55)};
    });
    const auto widePlanes = Inputs<double>([](const auto& next) {
      return Operands<double>{next(-512, 512), next(-512, 512)};
    });
    const auto fractions = Inputs<double>([](const auto& next) {
      return Operands<double>{next(-0.5, 0.5)};
    });
    table.Row("reduction", "Reduce", wideAngles, [](const Doubles& in) {
      const fast::ReducedAngle r = fast::Reduce(in[0], fast::Loaded(&fast::kTrig));
      return Word(r.angle) ^ r.quadrant;
    });
    table.Row("evaluation", "EvaluateTrig, a sine", reduced, [](const Doubles& in) {
      return fast::EvaluateTrig(in[0], fast::Loaded(&fast::kTrig)->row[0]);
    });
    table.Row("evaluation", "EvaluateTrig, both", reduced, [](const Doubles& in) {
      const fast::Double2 v = fast::EvaluateTrig(fast::Double2(in[0]), fast::Loaded(&fast::kTrig2)->row[0]);
      return Word(v[0]) ^ Word(v[1]);
    });
    table.Row("evaluation", "SinOrCos, with Reduce", wideAngles, [](const Doubles& in) {
      double out = 0.0;
      return fast::SinOrCos(in[0], fast::Trig::Sine, out) ? out : 0.0;
    });
    table.Row("evaluation", "SinCos, with Reduce", wideAngles, [](const Doubles& in) {
      fast::Double2 out{};
      return fast::SinCos(in[0], out) ? Word(out[0]) ^ Word(out[1]) : 0;
    });
    table.Row("evaluation", "Atan2", planes, [](const Operands<float>& in) {
      double out = 0.0;
      return fast::Atan2(in[0], in[1], out) ? out : 0.0;
    });
    table.Row("evaluation", "Atan2, for a sum", planes, [](const Operands<float>& in) {
      double out = 0.0;
      return fast::Atan2<fast::AngleFor::Sum>(in[0], in[1], out) ? out : 0.0;
    });
    table.Row("evaluation", "Atan2Pair", widePlanes, [](const Doubles& in) {
      const fast::Pair v = fast::Atan2Pair(in[0], in[1]);
      return Word(v.hi) ^ Word(v.lo);
    });
    table.Row("evaluation", "Ln", positives, [](const Operands<float>& in) {
      return fast::Ln(in[0]);
    });
    table.Row("evaluation", "Ln, for a power", powers, [](const Doubles& in) {
      return fast::Ln<fast::LogFor::Power>(in[0]);
    });
    table.Row("evaluation", "Exp2", fractions, [](const Doubles& in) {
      const double steps = fast::Fma(in[0], 128.0, 0x1.8p52);
      return fast::Exp2(Word(steps), fast::Fma(steps - 0x1.8p52, -0x1p-7, in[0]));
    });

    // ---- The rounding and its decision ----
    const auto settled = NearMidpoint(0);
    const auto declined = NearMidpoint(fast::kSineMargin - 1);
    table.Row("rounding", "Round24Even", settled, [](const Doubles& in) {
      return fast::Round24Even(in[0]);
    });
    table.Row("rounding", "Round24Sum", settled, [](const Doubles& in) {
      return fast::Round24Sum(in[0], in[1]);
    });
    table.Row("rounding", "X87Float a * b + c", planes, [](const Floats& in) {
      return static_cast<float>(fa::X87Float(in[0]) * fa::X87Float(in[1]) + fa::X87Float(1.0f));
    });
    const auto decideFloat = [](const Doubles& in) {
      float out = 0.0f;
      return fast::DecideFloat(in[0], fast::kSineMargin, out) ? out : 0.0f;
    };
    table.Row("decision", "DecideFloat, settled", settled, decideFloat);
    table.Row("decision", "DecideFloat, declined", declined, decideFloat);
    table.Row("decision", "DecideFloatWithin", settled, [](const Doubles& in) {
      float out = 0.0f;
      return fast::DecideFloatWithin(in[0], 0x1p-49, out) ? out : 0.0f;
    });
    table.Row("decision", "Decide24", settled, [](const Doubles& in) {
      double out = 0.0;
      return fast::Decide24(in[0], fast::kPowerMargin, out) ? out : 0.0;
    });
    table.Row("decision", "DecideDouble", settled, [](const Doubles& in) {
      double out = 0.0;
      return fast::DecideDouble(in[0], in[1], fast::kArctangent53Relative, out) ? out : 0.0;
    });

    // ---- The exact model: its operations, then its routines, which a declined decision runs ----
    const auto registers = Registers();
    table.Row("model", "AddTruncate", registers, [](const Operands<Reg>& in) {
      return microcode::AddTruncate(in[0], in[1]);
    });
    table.Row("model", "Nearest(Add)", registers, [](const Operands<Reg>& in) {
      return microcode::Nearest(microcode::Add(in[0], in[1]));
    });
    table.Row("model", "Multiply", registers, [](const Operands<Reg>& in) {
      return microcode::Multiply(in[0], in[1]);
    });
    table.Row("model", "Divide", registers, [](const Operands<Reg>& in) {
      return microcode::Divide(in[0], in[1]);
    });
    const auto pair = [&table](const std::string_view name, const auto& inputs, const auto& model, const auto& whole) {
      table.Row("model", name, inputs, model);
      table.Row("routine", name, inputs, whole);
    };
    // clang-format off
    pair("Sinf", angles, [](const Floats& in) { return exact::SinfExact(in[0]); },
      [](const Floats& in) { return fa::x87::Sinf(in[0]); });
    pair("Cosf", angles, [](const Floats& in) { return exact::CosfExact(in[0]); },
      [](const Floats& in) { return fa::x87::Cosf(in[0]); });
    pair("Tanf", angles, [](const Floats& in) { return exact::TanfExact(in[0]); },
      [](const Floats& in) { return fa::x87::Tanf(in[0]); });
    pair("SinTimesCos", angles, [](const Floats& in) { return exact::SinTimesCosExact(in[0], in[1]); },
      [](const Floats& in) { return fa::x87::SinTimesCos(in[0], in[1]); });
    pair("Atan2f", planes, [](const Floats& in) { return exact::Atan2fExact(in[0], in[1]); },
      [](const Floats& in) { return fa::x87::Atan2f(in[0], in[1]); });
    pair("Acos", cosines, [](const Doubles& in) { return exact::AcosExact(in[0]); },
      [](const Doubles& in) { return fa::x87::Acos(in[0]); });
    pair("Asin", cosines, [](const Doubles& in) { return exact::AsinExact(in[0]); },
      [](const Doubles& in) { return fa::x87::Asin(in[0]); });
    pair("Pow", powers, [](const Doubles& in) { return exact::PowExact(in[0], in[1]); },
      [](const Doubles& in) { return fa::x87::Pow(in[0], in[1]); });
    pair("IntrinsicExp", exponents, [](const Floats& in) { return exact::IntrinsicExpExact(in[0]); },
      [](const Floats& in) { return fa::x87::IntrinsicExp(in[0]); });
    pair("IntrinsicLn", positives, [](const Floats& in) { return exact::IntrinsicLnExact(in[0]); },
      [](const Floats& in) { return fa::x87::IntrinsicLn(in[0]); });
    // clang-format on
  }
} // namespace

int main(
  const int argc,
  char** const argv
)
{
  std::string_view only;
  if (argc == 3 && std::string_view(argv[1]) == "--only") {
    only = argv[2];
  } else if (argc != 1) {
    std::println(stderr, "usage: scfa_x87_stage_bench [--only TEXT]");
    return 2;
  }
  PreferFastCores();
  Run(only);
  return 0;
}
