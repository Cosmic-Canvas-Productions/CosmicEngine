# Reading managed allocation counters

When a script shows a one-off increase of about 8 KiB, keep the trace and check for actual object creation. The number in Cosmic is the change in a .NET thread counter over a particular interval. That number alone cannot identify the allocating function. A zero also says nothing about native memory or other threads.

## A control without the engine

On this Windows x64 machine running .NET 10.0.14, a [test program](../build/core226/Counter/Plain/Program.cs) kept a graph alive, requested a collection and allocated a small array **before** each measurement. The measured region ran integer arithmetic and read a clock for about 12 ms. A [native profiler](../build/core226/Counter/Counter.cpp) watched the calling thread only while the region was active.

In each process the profiler first detected an intentional 8,120-byte allocation and identified its managed call site. The [calibration log](../build/core226/logs/only1.log) records this positive control. Each measured interval began and ended with the same generation 2 collection count.

| Mode | Intervals | Thread counter increased | Allocation events inside the interval |
| --- | ---: | ---: | ---: |
| [Concurrent collection](../build/core226/Counter/Only1/Mode1.csv) | 64 | 64, by 3,688 to 8,136 bytes | 0 |
| [Blocking collection](../build/core226/Counter/Only1/Mode0.csv) | 64 | 0 | 0 |

In 63 of 64 concurrent trials the increase plus the **earlier** array payload was exactly 8,176 bytes. Increasing that payload by 256 bytes usually reduced the subsequent counter change by 256. The remaining trial totaled 3,984 bytes.

The [CoreCLR counter](https://github.com/dotnet/runtime/blob/release/10.0/src/coreclr/vm/comutilnative.cpp#L857-L865) subtracts the unused part of a thread's allocation area. At the [end of background marking](https://github.com/dotnet/runtime/blob/release/10.0/src/coreclr/gc/gc.cpp#L36370-L36373), the collector can [clear the pointers defining that area](https://github.com/dotnet/runtime/blob/release/10.0/src/coreclr/gc/gc.cpp#L7448-L7463). When the unused part disappears, the counter can advance without an allocation event in the measured interval. The results are consistent with that behavior. Sizes and timing are runtime dependent.

## Hierarchy experiment

A [separate driver](../build/core226/Counter/Driver.cs) compared two versions of the outline index. Each process built 16,384-node hierarchies with seven distributions of 64-bit IDs, visited all nodes in shuffled order and inserted and removed an object. Each measured interval began **after** construction. The driver verified IDs and positions after editing. Both versions ran in each configuration.

| Background collection | Allocation probe | Processes | Intervals | Counter increases | Recorded event bytes |
| --- | --- | ---: | ---: | ---: | ---: |
| Default | Off | 8 | 5,376 | 11 | Unmeasured |
| Default | On | 6 | 4,032 | 4 | 0 |
| Explicitly enabled | Off | 6 | 4,032 | 9 | Unmeasured |
| Explicitly enabled | On | 6 | 4,032 | 2 | 0 |
| Disabled | Off | 6 | 4,032 | 0 | Unmeasured |
| Disabled | On | 6 | 4,032 | 0 | 0 |

The [per-process results](../build/core226/Counter/Results.csv), [input hashes](../build/core226/Counter/Inputs.csv) and [audit](../build/core226/Counter/Check.py) retain all counter changes. Across 12,096 intervals with the profiler active, the six counter increases had no corresponding object events. The [first instrumented example](../build/core226/Counter/Trial1/Direct1.log) shows both calibration and an 8,120-byte discrepancy. These are isolated diagnostics. They do not measure frame cost.

## A real first-tick allocation

A different signal appeared when testing Moonwake. One [checkpoint comparison](../build/core240/Options1/Task-0-3.log) reported 12,336 bytes in callbacks. Its summary alone could not identify the cause. The next experiment kept the counter, individual ticks, object events and native and managed stacks.

The [driver](../build/core240/RuntimeCost/Control/Program.cs) loads a packed game and an ordinary, noncollectible copy of its scripts. Every launch plays the same [660 inputs](../build/core238/Moonwake3/Wave1.json), commits a 132-byte checkpoint at tick 625 and checks the restored record. In the stress case the driver also loads and unloads a **separate** copy of the game assembly outside each of 102 selected ticks. It forces collections and checks the old context was released before advancing. These stress runs measure correctness only. The real game never requests those collections.

Each comparison uses the same native libraries, player, profiler and game files. Only the managed Cosmic library changes. Both versions use the same checkpoint code. The revised version prepares the first call to `SpawnBook.Commit` when a game first binds pools. This runs the compiler without calling gameplay. It leaves projects with no pools alone.

| Before a tick | Profiler | Processes per build | First tick with callback bytes before | After |
| --- | --- | ---: | ---: | ---: |
| Ordinary play | Off | 12 | 1 | 0 |
| Ordinary play | On | 12 | 2 | 0 |
| Unload a second assembly | Off | 12 | 12 | 0 |
| Unload a second assembly | On | 12 | 12 | 0 |

An [ordinary launch](../build/core240/RuntimeCost/Study1/Before-r0-t1-2.log) and [a second one](../build/core240/RuntimeCost/Study1/Before-r0-t1-9.log) captured a 12,336-byte `System.Int32[]` at the same offset inside `Dispatcher.InvokeBehaviours`. Both stacks pass through the .NET compiler. The [first call from that method](../build/core240/RuntimeCost/Trial5/Disassembly.txt) dispatches pending spawns. [CoreCLR clears its cast cache on loader cleanup](https://github.com/dotnet/runtime/blob/release/10.0/src/coreclr/vm/loaderallocator.cpp#L565-L580). The [cache uses integer arrays](https://github.com/dotnet/runtime/blob/release/10.0/src/coreclr/vm/castcache.cpp#L15-L48). The stack and the controlled change implicate compilation on the first tick. Neither an array's size alone nor a background collection proves the source of any other report.

The [profiler](../build/core240/RuntimeCost/Counter.cpp) recorded a deliberate 8,120-byte array after gameplay in every instrumented process. The [audit](../build/core240/RuntimeCost/Run.py) kept all 96 processes and 63,360 ticks, including both 6,192-byte and 12,336-byte increases. The [results](../build/core240/RuntimeCost/Study1/Results.csv), [input hashes](../build/core240/RuntimeCost/Study1/Inputs.csv) and [output hashes](../build/core240/RuntimeCost/Study1/Outputs.csv) identify each run. All final world and save digests matched. Treat these numbers as evidence for one workload and .NET 10.0.14 on this machine.

## How to investigate a new report

1. Preserve the failing inputs, mode, worker count, tick, script and component IDs. Record the change in the calling thread's counter separately from the total for script callbacks.
2. Repeat with the ordinary runtime and a scoped object allocation trace. Check a deliberate allocation before relying on an empty trace. An unchanged collection count cannot rule out completion of earlier background work.
3. For diagnosis, repeat in a **separate process** with [background collection disabled](https://learn.microsoft.com/en-us/dotnet/core/runtime-config/garbage-collector#background-gc). In this experiment only the child processes received `DOTNET_gcConcurrent=0`. Keep the normal collection policy for gameplay and for frame measurements.
4. Treat a repeated allocation event as a real allocation until investigated. Never subtract a fixed allowance, discard a sample based on its size, or suppress the allocation check on the basis of these experiments.

The [milestone 199 failure](../build/core199/Fields1/ticks-3.log) combined three conditions in one assertion. A [diagnostic repeat](../build/core199/FieldProbe/Program.cs) did not reproduce it. This control cannot determine which condition failed in that earlier process.
