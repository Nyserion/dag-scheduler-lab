# Two scheduling policies, two different winners

A device with two slots can run two tasks at once. Deciding which two to start matters even when every task fits in memory. These small inputs are intended to explain why, not to measure average performance.

From the repository root, build and try the two examples:

```sh
make
./build/dag-schedule fifo < examples/policy_demo.txt
./build/dag-schedule critical < examples/policy_demo.txt
./build/dag-schedule fifo < examples/balanced_roots.txt
./build/dag-schedule critical < examples/balanced_roots.txt
```

| Input | Release-order (`fifo`) | Longest downstream path (`critical`) |
| --- | ---: | ---: |
| `policy_demo.txt` | 8 ticks | 6 ticks |
| `balanced_roots.txt` | 6 ticks | 7 ticks |

## A chain should start early

In the first input, tasks 0 and 1 each take two ticks. Tasks 2 and 3 each take three, and 3 cannot start until 2 finishes. Every task is released at tick 0. The first two rows after the header in the resulting CSV are not necessarily the first two tasks to start: rows are sorted by **task ID**, not by execution order.

| Task | Needs | Release-order interval | Critical-path interval |
| --- | --- | --- | --- |
| 0 | — | [0, 2) | [0, 2) |
| 1 | — | [0, 2) | [2, 4) |
| 2 | — | [2, 5) | [0, 3) |
| 3 | 2 | [5, 8) | [3, 6) |

The release-order policy sees a tie at tick 0 and picks the lowest IDs. Critical-path priority gives task 2 a rank of 6 (its duration plus that of task 3), so the dependency chain starts immediately. No policy can finish this graph in fewer than six ticks: tasks 2 and 3 must execute one after the other.

## Longest first can leave a hole

The second input contains only independent tasks, with durations `3, 2, 2, 3, 2` in input order. Critical-path priority starts both three-tick tasks first. With three two-tick jobs left, one runs alone at the end. Release order instead fits one three-tick pair into one slot and three two-tick jobs into the other. Twelve ticks of work fill both slots until tick 6.

These are two different legal schedules, not a failure of the validator: it checks constraints, not optimality. For aggregate evidence from a fixed suite, see [the benchmark](../BENCHMARK.md).

## 自己验证

同一份输入，换策略不换设备、任务或编号。第一个例子里，任务 2 → 3 必须连续占用至少六个时间单位；若等前两个短任务结束才启动这条链，总耗时就变成八。第二个例子没有前后依赖，恰好相反：优先安排最长任务反而在结尾空出一个执行槽。

`[0, 2)` 表示从 0 开始，到 2 已结束；因此一个任务可以恰好在前驱结束的那个时刻启动。CSV 输出到标准输出；`makespan` 写到标准错误，单位是模拟时钟，不是程序本身的运行秒数。
