# Initial paired baseline (2026-12-23)

Build: local GCC C++17, -O2 -Wall -Wextra -Wpedantic, Linux.
Workload: 300 deterministic synthetically generated DAGs, 50 tasks each, identical input per policy. See tests/test.cpp for generator and seed. Devices: 10 memory units / 2 slots and 18 units / 3 slots.

| Metric | Release-order baseline | Critical-path |
|---|---:|---:|
| Legal schedules | 300/300 | 300/300 |
| Sum of makespans (simulation units) | 83,677 | 80,703 |

Critical-path outcome: 205 wins, 10 ties, 85 losses. Aggregate makespan reduction: approximately 3.55%. These generated cases are a development suite, not a held-out benchmark and not an official competition score. Both variants have the same device-selection heuristic. No cherry-picked cases or omitted losses. Do not infer real GPU execution-time improvements from simulated makespan.

## Reproduce

Run make test. To compare new policies, freeze the generator and seed first, then additionally use independently defined workload families. Report failed runs, ties, and regressions.

## Additional independent workload families

Separate fixed generator in `tests/validation.cpp`; 32 seeds per family. All
320 generated schedules passed the library and independent validators; 11
malformed input classes were rejected by both policies.

| Family | Baseline sum | Critical-path sum | Wins / ties / losses |
|---|---:|---:|---:|
| Chain | 14,008 | 14,008 | 0 / 32 / 0 |
| Wide | 3,796 | 3,649 | 28 / 0 / 4 |
| Fork/join | 6,287 | 5,916 | 32 / 0 / 0 |
| Memory skew | 5,327 | 5,007 | 24 / 0 / 8 |
| Release waves | 6,714 | 6,501 | 26 / 4 / 2 |
| Total | 36,132 | 35,081 | 110 / 36 / 14 |

Aggregate simulated makespan fell by approximately 2.91%; all losses are
included. This is a synthetic development benchmark, not a representative
hardware or production workload.

## Online API validation

`tests/online_test.cpp` uses 192 fixed seeds, eight increasing-timestamp
batches per seed. After incremental admission, all placements exactly match
the offline release-order reference on these cases and pass the resource and
dependency validator. Targeted tests cover future-reference rejection,
same-timestamp semantics, batch cycles, invalid admission preserving state,
and long idle intervals. This tests causal behavior and validity, not a
performance advantage over offline scheduling.

## Tensor simulation validation (v0.2)

The independent oracle in `tests/tensor_test.cpp` reconstructs resource
intervals from returned traces, checking distinct source and destination
edge allocations, compute slot capacity, directed link serialization,
dependency order and makespan. Eight hand-calculated feasible cases, six
malformed input classes and a time-overflow rejection are covered, including deliberate corruptions of
traces to exercise the validator. On 128 fixed generous-memory workloads
(32 each for one, two, three and four devices), all 128 completed and
passed the independent validator. The cross-device transfer counts were
0, 301, 229 and 417 respectively.

On 64 additional tight-memory workloads with independently constructed
feasible execution witnesses, this greedy policy found 55 legal schedules
and stalled on 9 (seeds 1, 20, 32, 41, 43, 52, 55, 61, 63). Those failures are retained; a policy stall is not a
proof of infeasibility. This is a simulator correctness and limitation
test, not a GPU benchmark.

## Memory-stall recovery (v0.3)

A separate bounded serialized-order search is invoked only when the original
greedy policy reports a memory stall. Compared against the exact same
inputs, using the independent trace oracle and a constructive feasible
witness for each tight-memory graph:

| Family | Cases | Original complete | Recovery complete |
|---|---:|---:|---:|
| Frozen generous memory | 128 | 128 | 128 |
| Frozen tight memory | 64 | 55 | 64 |
| New relabeled reciprocal pairs | 64 | 53 | 64 |
| New diamond fork/join | 64 | 20 | 64 |
| Total | 320 | 256 | 320 |

The restored 64 schedules all passed memory, precedence, duration, and
directed-link constraints. Each was rerun to verify deterministic output.
All 256 jointly successful cases had identical computation and transfer
traces and the same aggregate makespan (9,878 simulation ticks). This is
an improvement in completion coverage (80% to 100% on this suite), not a
speedup. The two new families were defined before evaluating the candidate.
An independently constructed forced-prefetch counterexample remains
uncovered; see [recovery limitations](docs/RESILIENT-SCHEDULING.md).
Reproduce using `make test` and `tests/resilient_test.cpp`.
