# Threads and memory

> The number of threads and the place of an object change no result.

## Standard

- **Use:** [`CSimWorkerPool`](../../../src/moho/sim/SimWorkerPool.h) and [`CSimJobStream`](../../../src/moho/sim/SimJobStream.h): each job writes what is its own, and the results are taken in the order of the items.
- **Never:** a thread of its own for the simulation, or a comparison with the address of an object that may be gone.
- **Why:** every computer has other cores and other memory, and each run another timing.
- **Check:** [`SharedFields.h`](../../../cmake/gates/SharedFields.h) refuses a direct write to a field that several threads read.

<!-- Below: made by tools/docs/platforms.py from the marks in the code. Change a mark and run `render`, don't edit. -->

## Places

### Locks

A lock lets one thread through at a time.

| | |
|---|---|
| **Place** | [`Mutex.h`](../../../src/legacy/thread/Mutex.h), [`Condition.cpp`](../../../src/legacy/thread/Condition.cpp), [`Condition.h`](../../../src/legacy/thread/Condition.h), [`Mutex.cpp`](../../../src/legacy/thread/Mutex.cpp) |
| **Simulation** | it cannot reach it |
| **Differs** | Windows has the critical section, Linux, macOS and Android have the mutex of pthread. |
| **Right** | the thread that holds a lock may take it again, and a wait gives back all that it holds. |
| **Use** | fa::mutex, fa::recursive\_mutex and fa::condition in what the original game locks, std::mutex elsewhere. |
| **Never** | a CRITICAL\_SECTION or a pthread\_mutex\_t of its own. |
| **Test** | [`LegacyThread.MutexOwnerMayLockAgain`](../../../tests/containers/LegacyThreadTests.cpp), [`LegacyThread.RecursiveWaitReleasesEveryLevelAndRestoresThem`](../../../tests/containers/LegacyThreadTests.cpp). GitHub runs each on Linux x64, Windows x64, macOS ARM64 |

### Memory that comes back

Whether a unit's formation is "the same" as one that is gone does not depend on memory.

| | |
|---|---|
| **Place** | [`SimBlockLane.h`](../../../src/moho/sim/SimBlockLane.h), [`LuaObjectCode.inl`](../../../src/lua/LuaObjectCode.inl), [`CAiFormationInstance.cpp`](../../../src/moho/ai/CAiFormationInstance.cpp), [`CAiReconDBImpl.cpp`](../../../src/moho/ai/CAiReconDBImpl.cpp), [`CAniActor.cpp`](../../../src/moho/animation/CAniActor.cpp), [`CAniPose.cpp`](../../../src/moho/animation/CAniPose.cpp), [`CAniPose.h`](../../../src/moho/animation/CAniPose.h), [`BVIntSet.cpp`](../../../src/moho/containers/BVIntSet.cpp), [`Projectile.cpp`](../../../src/moho/projectile/Projectile.cpp), [`CDecalBuffer.cpp`](../../../src/moho/render/CDecalBuffer.cpp), [`SimKeyframe.cpp`](../../../src/moho/sim/SimKeyframe.cpp), [`SimSyncData.inl`](../../../src/moho/sim/SimSyncData.inl), [`SInfoCacheReflection.cpp`](../../../src/moho/unit/core/SInfoCacheReflection.cpp), [`Unit.h`](../../../src/moho/unit/core/Unit.h), [`UnitBuildQueries.inl`](../../../src/moho/unit/core/UnitBuildQueries.inl), [`UnitFormationOccupy.inl`](../../../src/moho/unit/core/UnitFormationOccupy.inl), [`FastVector.h`](../../../src/scfa/core/containers/FastVector.h) |
| **Differs** | the 32-bit game compares addresses, and its allocator gives a freed one out again. Every other allocator does so in its own way. |
| **Right** | the 32-bit game's answer. |
| **Use** | moho::SimBlockLane's numbers. |
| **Never** | a comparison with the address of an object that may be gone. |
| **Test** | [`BlockLane.TheNextFormationCountsAsTheOneFreedLast`](../../../tests/sim/SimBlockLaneTests.cpp). GitHub runs it on Linux x64, Android x64, ARM64 with Android's C library, Windows x64, macOS ARM64 |

### Work on several threads

The result does not depend on the number of threads.

| | |
|---|---|
| **Place** | [`SimWorkerPool.h`](../../../src/moho/sim/SimWorkerPool.h), [`SimSharedField.h`](../../../src/moho/sim/SimSharedField.h) |
| **Differs** | each computer has another number of cores, and a thread stops at another moment in each run. |
| **Right** | the result of one thread. |
| **Use** | moho::CSimWorkerPool and moho::CSimJobStream: a job writes only what is its own, and the results are taken in the order of the items. |
| **Never** | a std::thread of its own for the simulation. |
| **Test** | [`WorkerPoolCounts.AnyNumberOfHelpersInEitherPoolGivesTheSerialResult`](../../../tests/sim/WorkerPoolStartTests.cpp), [`SimJobStream.EveryJobRunsOnceWithFinishFinishAllAndCloseAmongTheJobs`](../../../tests/sim/JobStreamTests.cpp). GitHub runs `WorkerPoolCounts.AnyNumberOfHelpersInEitherPoolGivesTheSerialResult` on Linux x64, Windows x64, macOS ARM64; `SimJobStream.EveryJobRunsOnceWithFinishFinishAllAndCloseAmongTheJobs` on Linux x64, Android x64, ARM64 with Android's C library, Windows x64, macOS ARM64 |

## Gaps

None known.
