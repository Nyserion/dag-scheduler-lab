# DAG Scheduler Lab

An experimental C++17 library and command-line simulator for dependency-aware task scheduling with bounded memory and execution slots. It is intended for reproducible scheduler research and education, not as a GPU runtime.

## Features

- Cycle and dependency validation, deterministic non-preemptive scheduling
- Critical-path and release-order baseline policies under identical device constraints
- Heterogeneous device memory capacities and concurrency limits
- Event-driven simulation (including long idle periods), CSV output
- Incremental causal online admission API with immutable started placements
- Fixed-placement tensor simulation, directed-link contention and explicit memory lifetimes
- Optional bounded memory-stall recovery with the original greedy path preserved
- Independent interval/resource validation and paired synthetic benchmark

## Build and run

```sh
make
make test
./build/dag-schedule critical < examples/fork_join.txt
./build/dag-schedule fifo < examples/fork_join.txt
```

Alternatively use CMake 3.16+ and a C++17 compiler:

```sh
cmake -S . -B build
cmake --build build --config Release
cd build && ctest -C Release --output-on-failure
```

## Model and input

In the offline CLI, all tasks and their DAG are known at simulation start; release times constrain when tasks may start. The separate online API accepts batches incrementally and never sees tasks that have not arrived. Each task uses one slot and its stated memory for the half-open interval [start,end). Devices differ in capacity, not task execution speeds. Time and memory are integer units; the original `dag-schedule` and online APIs do not model tensor lifetimes or communication; use the separate tensor simulator for those. Preemption, real hardware execution, deadline guarantees and energy are not modelled.

The input is plain whitespace-separated text: task count and device count; then one memory/slot pair per device; then one row per task containing duration, memory, release, predecessor count and zero-based predecessor IDs. Example:

```
3 1
8 2
2 4 0 0
3 4 0 0
1 8 0 2 0 1
```

Output columns are task, device, start, end. Tasks 0 and 1 can run together; the joining task starts after both finish. Expected makespan: 4.

The baseline chooses eligible tasks in release-time/ID order. Critical-path priority uses the longest downstream duration including the task itself. Both select a fitting device with the smallest remaining memory, breaking ties by device ID. Neither policy promises optimality.

See [two worked examples](docs/POLICY-WALKTHROUGH.md) for a case where each policy wins.

## Causal online admission API

```cpp
#include "dag/online.hpp"

int main() {
    dag::OnlineScheduler scheduler({{8, 1}});
    scheduler.admit(0, {{3, 2, {}}});
    scheduler.admit(1, {{1, 2, {0}}});
    auto result = scheduler.finish();
    return result.makespan == 4 ? 0 : 1;
}
```

Link both `src/online.cpp` and `src/scheduler.cpp`, or the CMake library.
IDs are assigned in admission order. A batch may refer to previously admitted
tasks and tasks in that same batch; references to unknown future batches and
cycles are rejected. Call `admit(t, {})` to advance time without admitting work.
At equal times, completed tasks are released before new dispatch. Separate
admissions at the same time are ordered by call sequence, with already started
placements kept immutable. `finish()` drains admitted tasks and seals the
scheduler. The online policy is release-order only; offline critical-path
analysis has information the online policy does not.

## Tensor and transfer simulation (v0.2)

```sh
./build/dag-tensor < examples/tensor_transfer.txt
./build/dag-tensor < examples/tensor_local.txt
```

The new simulator accepts explicit device assignments and edge tensor sizes.
It tracks producer output buffers, destination buffers during copies, task
workspaces, dependency readiness and serial links. This is separate from the
original scheduler and online API; neither was silently changed. The two
examples have verified makespans of 8 and 6 simulation ticks, respectively.
See [tensor simulation semantics, format and a worked fan-out](docs/TENSOR-SIMULATION.md).

## Recovering resource stalls (v0.3)

```sh
./build/dag-tensor greedy < examples/tensor_stall.txt
./build/dag-tensor resilient < examples/tensor_stall.txt
```

The first command reports a stall; the second schedules the same input in four
simulation ticks. The resilient API first tries the original concurrent
scheduler, preserving every successful result unchanged. On a policy stall it
tries bounded serialized topological orders with exact memory accounting.
See [recovery semantics and counterexamples](docs/RESILIENT-SCHEDULING.md).
This is not a universal feasibility proof or a makespan optimizer.

## Evaluation

`make test` runs deterministic boundary checks and 300 paired synthetic graphs (50 tasks each, fixed seed 20261223), five additional fixed workload families (160 pairs), 192 online differential cases, and independent tensor simulation tests, and 320 paired resilience comparisons. Both policies see exactly the same graphs. The test includes every win, tie and loss, and rejects resource, dependency or timestamp violations. See [BENCHMARK.md](BENCHMARK.md) for the initial measured results and limitations.

## Roadmap

- Frozen, more varied workload families and per-device execution costs
- Placement strategies for the explicit tensor model; shared buffers, spill and multi-hop topology
- More online policies and arrival models
- Documentation and examples for embedded task graphs

See the [maintainer checklist](docs/MAINTAINER-CHECKLIST.md) for evaluation and release checks.

This is a new prototype. No users, production deployments or GPU speedups are claimed.
