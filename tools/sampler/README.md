# scfa_sampler: where the time of a program goes, on Windows

`scfa perf` builds it and starts the game under it. By hand, for a program that already runs or for headless:

```
cmake -P tools/sampler/Build.cmake
build/sampler-tool/scfa_sampler run tmp/perf/a.txt build/clang-x64-release/src/headless_x64.exe <its options>
build/sampler-tool/scfa_sampler attach tmp/perf/b.txt <process id> 60
```

It stops the program's six busiest threads for an instant, about 220 times a second, and notes the calls each is in. The program needs no change, only its symbols (`.pdb`) beside it. Time is the clock's, so a wait counts as well: a thread that waits is seen in `ntdll.dll!NtWaitForSingleObject` or the like.

- **`<report>.txt`** has the frames of each minute, the threads by the processor time they took, how often the main and the sim thread worked at the same time, and the functions of these two: by their own time, and with what each calls.
- **`<report>.folded`** has every chain of calls of every thread, with the times it was seen. Programs that draw flame graphs read it, [speedscope](https://www.speedscope.app) for one, which keeps the file on your computer. scfa_sampler answers questions from it:

```
build/sampler-tool/scfa_sampler threads tmp/perf/a.folded
build/sampler-tool/scfa_sampler top tmp/perf/a.folded sim 60
build/sampler-tool/scfa_sampler under tmp/perf/a.folded sim "moho::Sim::AdvanceBeat"
build/sampler-tool/scfa_sampler callers tmp/perf/a.folded sim "operator new"
```

A share of 5 % from 1,000 samples is 5 ± 0.7 %. To compare two builds, play the same recorded game with both.
