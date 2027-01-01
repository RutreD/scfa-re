# lua-badcalls: engine functions called with bad values

A game mod's script must not be able to end the process: a wrong value has to give a Lua error or a harmless result. This check calls every engine function that a simulation script can reach, in the Lua state of a real game, with values no script means to give: none, nil, other types, NaN, infinities, numbers past every range, empty and odd tables, tables with a wrong `n`, destroyed objects, objects of another class, names of nothing. It looks for calls that crash, never end, or take all the memory, both in the call and in the beats after it.

```
cmake --preset linux-clang-x64-asan
cmake --build --preset linux-clang-x64-asan --target headless
python3 tools/lua-badcalls/badcalls.py plan --out /tmp/bad --jobs 8 > plan.txt
SCFA_SMALLPOOL=0 ASAN_OPTIONS=detect_leaks=0:exitcode=99:detect_stack_use_after_return=0 \
  build/linux-clang-x64-asan/headless --replay some.scfareplay ... --lua-bad-calls plan.txt
python3 tools/lua-badcalls/badcalls.py report /tmp/bad
```

It needs a replay and the game's files, as every headless run does. On Linux each group of calls runs in a copy of the process (`fork`), so a crash costs one copy: the report names the call, and the calls after it run in a new copy. AddressSanitizer also finds reads and writes past an object that crash only sometimes.

| File | What it does |
|---|---|
| `badcalls.py plan` | Writes the plan: the functions of `docs/reference/data/lua-api.json` with the kind of each argument, so that the other arguments of a call are good ones |
| `calls.lua` | Makes the objects (units, projectiles, manipulators, platoons and so on), the bad values and the calls. A new kind of object is a line in `makers`, a new bad value a line in `BAD` |
| `src/headless/ReplayLuaBadCalls.cpp` | Runs the calls in copies of the process, with a time and a memory limit, and finds which call of a group a later beat crashed on |
| `badcalls.py report` | Groups what was found by where it happened. It ends with the functions that never returned without an error, and those of the reference that no script could reach |

Each function is called with 0 to 15 nils first, which tells how many arguments it takes, then for each number of arguments: each argument in turn as every bad value, all of them as the same one, and 160 mixed calls. The same call gets the same values in every run; `plan --seed 1` gives it others.

## Looking at one call

```
python3 tools/lua-badcalls/badcalls.py plan --out /tmp/one --only unit_methods.GetWeapon:57-57 > plan.txt
```

With `--only <function>` or `--only <function>:<first>-<last>` the calls run in the process itself, for a debugger, on Windows too.

## Reading the report

- `alone=yes`: the call does it by itself. `no`: only after the calls before it. `together`: a beat after several calls crashed, and none of them does it alone.
- `stuck` is a call or a beat over the limit (`--seconds`, 10 by default). A script that asks for a million of something gets it, so such a call can take that long and still end; on a busy machine so can a slow one. Run it again with `--only`.
- `never returned without an error`: only the checks of the arguments ran, not what is behind them. Often it needs an object that `calls.lua` can't make.

Interface functions need the game's window and are not covered.
