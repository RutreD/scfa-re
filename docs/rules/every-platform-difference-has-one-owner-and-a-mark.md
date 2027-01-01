# Every platform difference has one owner and a mark

> Where a system, processor, compiler or library could change a result, **one function** hides it, and a **mark** there says how.

## Why

The sign of a NaN was cured in one function and broken in the next ([#1086](https://github.com/Draiget/scfa-re/issues/1086)). Whoever changes such a place has to see it.

## How

1. Write code without the difference. Else look for its owner in [the list](../platforms/README.md) and call it.
2. A new owner gets the mark below, with a **Test**, or a **Gap** and its issue.
3. Another place that takes part has `GUARDED(sim-parity):` and the same address, or behind an `#if` its end: `#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back`.
4. A faster path of some processors names its switch: `#if SCFA_ARCH_64BIT // sim_TaskSleep`. [The list](../platforms/faster-paths.md) shows them all. Without one: `GUARDED(sim-parity): equal results, shown by <Suite.Test>`.
5. Let [`platforms.py render`](../../tools/docs/platforms.py) write the pages.

A mark stands for the `#if`, function or block behind it; `GUARDED(sim-parity): all of this file:` and the address for a file. A branch that only includes, sets warnings or checks a size needs none.

`GUARDED(platform)` is for what cannot reach the simulation.

## Example

```cpp
/**
 * GUARDED(sim-parity): a minus beside a product keeps the sign of a NaN.
 * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/nan-and-zero.md#minus
 * - **Differs:** ARM64 joins both into one instruction that turns the sign, x86 does not.
 * - **Right:** a NaN keeps its sign.
 * - **Use:** platform::Minus(a) * b
 * - **Never:** -a * b
 * - **Test:** NanSign.MinusTurnsEveryNumber
 */
```

## Guard

[`platforms.py check`](../../tools/docs/platforms.py), in [`check-files.yml`](../../.github/workflows/check-files.yml), refuses

- a mark that is not whole, or a second owner,
- a new `#if` for a platform in the simulation without a mark: the known ones are [counted](../platforms/branches.json), and the count may not rise,
- a new clock, `std::sort`, processor intrinsic or list of files in the simulation without a mark, counted in the same way.

Whether a mark tells the truth is for the reviewer.

## Exception

None. A branch that hides no difference is a faster path, and has its switch or its test.
