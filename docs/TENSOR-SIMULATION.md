# When does a tensor stop using device memory?

A producer can finish computing while its output still fills a device. The tensor simulator models that interval explicitly. Use it when you already know which device will execute each task and want to inspect where waiting, copying, and memory overlap affect completion time. It is a discrete-event simulation, not a GPU runtime or a placement optimizer.

## Run the same dependency chain in two placements

```sh
./build/dag-tensor < examples/tensor_transfer.txt
./build/dag-tensor < examples/tensor_local.txt
```

Both inputs describe a chain of three tasks lasting 3, 2, and 1 ticks. In the [cross-device example](../examples/tensor_transfer.txt), the first edge goes from device 0 to device 1. Copying its 4 bytes at 2 bytes/tick adds 2 ticks on the dependency chain: verified simulated makespan **8**. In the [local example](../examples/tensor_local.txt), no transfer is required: verified simulated makespan **6**. The examples also configure slots differently, but a single chain never uses two compute slots at once.

The CLI reads whitespace-separated integers: first `task_count device_count bandwidth`, then one `memory slots` pair per device, then one `duration workspace release device input_count` row per task followed by that task's `producer bytes` pairs. IDs are zero-based. CSV on stdout contains separate `compute` and `transfer` rows; the `task` column on a transfer row names its **consumer**. The makespan goes to stderr.

## Inputs and outputs

`dag::schedule_tensors(tasks, devices, bandwidth)` takes tasks in ID order, device capacities, and a positive bandwidth in bytes per tick. Use the same byte unit for workspaces, edge sizes, and device memory. Task duration and release time are in whole ticks.

- A `TensorTask` specifies its duration, workspace, earliest release time, fixed device ID, and inputs. Each `TensorInput{producer, bytes}` denotes a dependency on that producer and a **separate** allocation of that size. A zero-byte input establishes ordering only, even across devices.
- A device supplies a memory capacity and a compute-slot count. A running task holds one slot and its workspace for its whole execution. A task can start only after its release and after all inputs are ready.
- The returned `TensorSchedule` maps each task ID to a `Placement`, lists cross-device transfers, and records the makespan. A `Transfer` identifies a producer, consumer, source device, destination device, and the time interval for that copy. In all intervals `[a,b)`, resources are released at tick `b`.

At an event tick, the scheduler completes due computation and transfers and releases the corresponding resources. It dispatches fitting compute tasks in ascending task-ID order, then fitting remote copies by consumer ID and then producer ID. An unfittable action does not reserve its place. A copy may prefetch data **before its consumer's release tick**; release times prevent early computation, not early copies. Tie-breaking is visible: renumbering otherwise equivalent tasks can change the schedule.

## Follow one edge

| Edge | On the producing device | On the consuming device |
| --- | --- | --- |
| Same device | Reserved at producer start; released at consumer finish | Same allocation; no copy |
| Different devices | Reserved at producer start; released at transfer finish | Separately reserved at transfer start; released at consumer finish |

A remote copy starts no earlier than producer completion. Its duration is `ceil(bytes / bandwidth)` ticks. Only one copy can occupy a given **directed** link at a time. While that copy is active, the edge consumes memory on **both** devices. This matters on fan-out: two outgoing edges count as two buffers, even if a real program could share the same data. The simulator does not implicitly share, compress, spill, or evict them.

## Worked example: compute and a copy overlap

One tick is one simulation step; the bandwidth is 2 bytes/tick. Device 0 has 7 bytes and one compute slot. Device 1 has 4 bytes and one compute slot. Task 0 produces two independent outputs: 2 bytes for a local consumer and 3 for a remote consumer.

```cpp
std::vector<dag::Device> devices{{7, 1}, {4, 1}};
std::vector<dag::TensorTask> tasks{
    // duration, workspace, release, device, inputs
    {2, 2, 0, 0, {}},         // producer on device 0
    {2, 1, 0, 0, {{0, 2}}},   // local consumer
    {2, 1, 0, 1, {{0, 3}}},   // remote consumer
};
auto result = dag::schedule_tensors(tasks, devices, 2);
```

Expected trace, calculated from the model:

| Interval | Device 0 | Device 1 | Directed link 0 → 1 |
| --- | --- | --- | --- |
| [0,2) | Task 0: 2 workspace + 2 local output + 3 remote output = **7** | **0** | Idle |
| [2,4) | Task 1: 1 workspace + 2 local input + 3 remote source = **6** | 3-byte destination = **3** | Copy task 0 → task 2 |
| [4,6) | **0** | Task 2: 1 workspace + 3 input = **4** | Idle |

The expected placements are task 0 on device 0 at `[0,2)`, task 1 on device 0 at `[2,4)`, and task 2 on device 1 at `[4,6)`. The 3-byte copy takes two ticks, and the expected makespan is **6 ticks**. At tick 2 the producer releases its workspace, **not** its outputs. At tick 4 the copy releases the remote source, **not** the destination: task 2 still needs it.

## How to interpret a stall

The policy is deterministic and greedy. A stall means it could not find a next action from the state it reached. It does **not** prove that the graph has no feasible schedule. Before increasing device memory, inspect every outgoing allocation at the producer's launch, then inspect both ends of any pending remote copy. A different ordering can leave a different amount of free memory. The simulator does not search all orderings or measure hardware bandwidth, execution time, or utilization.

A concrete counterexample is `examples/tensor_stall.txt`. Two roots reserve
4 bytes each on a device with 10 bytes and two slots. The greedy policy starts
both; their child tasks need 6 bytes of workspace each, but only 2 bytes are
free while both outputs remain live. The CLI reports a stall. The graph is
nevertheless feasible: run root 0 and its child 2 serially first (4 + 6 = 10
bytes), then root 1 and its child 3. The four one-tick computations give a
valid 4-tick witness. This example is a regression target for future policies.
