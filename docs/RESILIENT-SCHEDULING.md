# Recovering from a tensor scheduling stall

A greedy stall is a property of **one execution order**, not necessarily of the
graph. The optional resilient policy first tries the ordinary concurrent tensor
scheduler. If that succeeds, it returns the original placements, transfers and
makespan unchanged. On a greedy memory stall it starts over from tick zero and
looks for a legal **serialized** schedule. It is a recovery policy, not a
makespan optimizer.

```cpp
#include "dag/tensor_resilient.hpp"

auto result = dag::schedule_tensors_resilient(tasks, devices, bandwidth);
```

The CLI equivalents are `dag-tensor greedy` (also the default) and
`dag-tensor resilient`; both take the same input on stdin.

The optional fourth argument is the search budget (default 10,000; zero disables
recovery). The greedy attempt costs no search units; each ready-task extension
attempt costs one, even if it is rejected. See [the tensor model](TENSOR-SIMULATION.md) for units, input
validation, buffer lifetimes and the difference between simulation and hardware.

## A two-device stall you can work out by hand

Both devices have 6 bytes and one slot. All tasks are released at zero and take
one tick. Each root produces 4 bytes destined for the **opposite** device;
bandwidth is 4 bytes/tick.

| Task | Device | Workspace | Input |
| --- | --- | ---: | --- |
| 0 | A | 0 | None |
| 1 | B | 0 | None |
| 2 | B | 2 | 4 bytes from 0 |
| 3 | A | 2 | 4 bytes from 1 |

Greedy starts 0 and 1 together. At tick 1 each device still holds a 4-byte
output, leaving 2 bytes free. Neither 4-byte destination fits, even though both
links and compute slots are idle. Waiting cannot change this state.

One legal order is **0, 2, 1, 3**. Its six one-tick intervals are:

| Tick interval | Action | Bytes on A | Bytes on B |
| --- | --- | ---: | ---: |
| [0,1) | Compute 0 | 4 | 0 |
| [1,2) | Copy 0 → 2 | 4 | 4 |
| [2,3) | Compute 2 | 0 | 6 |
| [3,4) | Compute 1 | 0 | 4 |
| [4,5) | Copy 1 → 3 | 4 | 4 |
| [5,6) | Compute 3 | 6 | 0 |

The source is released at copy **end**, not copy start; the destination remains
live until **consumer end**. Both source and destination buffers count during transfer.
For a single-device example, see [tensor_stall.txt](../examples/tensor_stall.txt).

## What the recovery search knows

At a boundary between two completed tasks in a serialized schedule, no compute
or copy is running. The live allocations are exactly the edges from completed
producers to unfinished consumers, **on their producers' devices**. To try a
ready task, stage its positive remote inputs, retain its local inputs, then
reserve its workspace and all outgoing buffers before computing. Release the
workspace and all inputs at completion. That restores the boundary invariant.
Zero-byte dependencies still constrain task order without reserving memory.

Candidates are tried in descending order of incoming bytes minus outgoing
bytes (incoming sums saturate at the largest representable tick), then by
earliest release and task ID. For up to 64 tasks the search remembers the
earliest serial finish time seen for each completed set: same buffers, same
ready tasks, and an earlier prefix can always wait. This prunes equivalent or
later prefixes. Copies for the next consumer may precede its release; its
computation cannot.

A graph with no dependencies has `n!` topological orders before pruning. A
finite budget bounds attempts, not wall time: committing or undoing a task
updates its incident edges and the ready set. For up to 64 tasks the memo table
can grow to at most one entry per attempted extension and never more than one
entry per distinct completed set. Larger graphs skip that table; they still
obey the attempt budget. Hitting the budget differs from finishing the search
without a witness. Neither proves general infeasibility. A recovered makespan
is feasible, not necessarily shortest.

## Why even exhaustive task-order search can miss a feasible schedule

Take devices A (8 bytes) and B (4 bytes), one slot apiece, bandwidth 4. Task P
on A produces 4 bytes for task C on B. Zero-byte dependencies also require
**P → Q → C**. Q runs on A and needs 7 bytes of workspace. P and C need no
workspace. All tasks are released at zero and take one tick.

There is just one topological task order. If the copy is deferred until just
before C, the 4-byte output remains on A when Q needs 7: **4 + 7 > 8**. But
this graph is feasible. Compute P at [0,1), copy P → C at [1,2), compute Q at
[2,3), then C at [3,4). During Q, the waiting 4 bytes are on B, not A. Greedy
itself succeeds on this example; it illustrates the **fallback's** limitation.
Place it alongside the two-device stall above on a separate pair of devices,
with no edges between the two parts, and neither current policy can find a
schedule, although the two hand schedules can simply run one after the other.

A useful next experiment is to branch on **which ready remote copy to prefetch**,
not only on which task to launch. A candidate copy should reserve destination
space and the directed link before it starts; only its completion may free
source bytes. Compare that policy on the same inputs against both current
policies, replay every returned schedule for capacity/link/precedence violations,
and report new recoveries separately from makespan and search cost. This is a
proposed extension, not a feature of the serialized search.
